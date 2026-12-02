// app_main.cpp for XIAO ESP32-S3 Sense
#include "app/frame_cap_pipeline.hpp"
#include "who_recognition_app_term.hpp"
#include "control/xiao_recognition_button.hpp"
#include "control/xiao_standby_control.hpp"
#include "who_spiflash_fatfs.hpp"
#include "app/xiao_recognition_app.hpp"
#include "network/http_server.h"
#include "uart/uart_comm.hpp"
#include "recognition/face_db_reader.hpp"
// Use Arduino-based I2S microphone for better compatibility
#include "audio/i2s_microphone_arduino.hpp"
#include "backend/backend_stream.hpp"
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include "spi/slave_spi.hpp"
#include "jpeg/JpegEncoder.hpp"
#include "esp_camera.h" // defines PIXFORMAT_JPEG and pixformat_t
#include "lwip/netdb.h" // For DNS resolution (getaddrinfo)
#include "esp_netif.h"  // For checking WiFi connection status

using namespace who::frame_cap;
using namespace who::app;
using namespace who::button;
using namespace who::standby;
using namespace who::recognition;
using namespace who::audio;

static const char *TAG = "Main";

// ============================================================
// Function Declarations
// ============================================================
void create_uart_commands();
bool exit_standby_mode();
bool enter_standby_mode();
void start_camera_task(void *pvParameters);
void pause_face_detection();
// static void stats_task(void *pvParameters);
static void spi_frame_sender_task(void *pvParameters);
static bool stop_spi_sender_task();
static void start_spi_sender_task();
static int delete_last_face_and_name();
static void set_face_detection(bool on);
static void audio_streamer_task(void *pvParameters);
static esp_err_t init_backend_streaming();

// ============================================================
// Global Variables
// ============================================================
static XiaoRecognitionButton *g_button_handler = nullptr;
static XiaoStandbyControl *g_standby_control = nullptr;
who::uart::UartComm *g_uart = nullptr;
static who::app::XiaoRecognitionAppTerm *g_recognition_app = nullptr;
static who::frame_cap::WhoFrameCap *g_frame_cap = nullptr;
static FaceDbReader *g_face_db_reader = nullptr;
static I2SMicrophoneArduino *g_microphone = nullptr;
static bool g_camera_running = false;
static TaskHandle_t g_spi_sender_task_handle = nullptr;
// Cooperative stop for spi_frame_sender_task (see stop_spi_sender_task)
static volatile bool g_spi_sender_stop_requested = false;
static volatile bool g_spi_sender_exited = false;
static TaskHandle_t g_audio_streamer_task_handle = nullptr;
static uint16_t g_frame_id = 0;

// Performance figures for the LCD's debug mode, read by the get_perf UART
// command. spi_frame_sender_task refreshes them once a second while the camera
// runs; camera_stop zeroes them so a stopped camera never reports stale FPS.
static volatile float g_perf_send_fps = 0.0f;   // JPEG frames queued to SPI per second
static volatile float g_perf_detect_fps = 0.0f; // face-detection inferences per second
static volatile uint32_t g_perf_encode_ms = 0;  // mean JPEG encode time over the last window

static void reset_perf_stats()
{
    g_perf_send_fps = 0.0f;
    g_perf_detect_fps = 0.0f;
    g_perf_encode_ms = 0;
}

// ============================================================
// Main Entry Point
// ============================================================
extern "C" void app_main(void)
{
    vTaskPrioritySet(xTaskGetCurrentTaskHandle(), 5);

    // Mount storage for face database
#if CONFIG_DB_FATFS_FLASH
    ESP_ERROR_CHECK(fatfs_flash_mount());
    g_face_db_reader = new FaceDbReader("/spiflash/face.db");
#elif CONFIG_DB_SPIFFS
    ESP_ERROR_CHECK(bsp_spiffs_mount());
    g_face_db_reader = new FaceDbReader("/spiffs/face.db");
#elif CONFIG_DB_FATFS_SDCARD
    ESP_ERROR_CHECK(bsp_sdcard_mount());
    g_face_db_reader = new FaceDbReader("/sdcard/face.db");
#endif

    // Get camera pipeline for ESP32-S3
    g_frame_cap = get_term_dvp_frame_cap_pipeline();

    // Create terminal-based recognition app (no LCD)
    g_recognition_app = new who::app::XiaoRecognitionAppTerm(g_frame_cap);

    // Create standby control for power management
    g_standby_control = new XiaoStandbyControl(
        g_recognition_app->get_recognition(),
        g_frame_cap);

    // Create button handler with ALL components
    auto recognition_task = g_recognition_app->get_recognition()->get_recognition_task();
    auto detect_task = g_recognition_app->get_recognition()->get_detect_task();
    g_button_handler = new XiaoRecognitionButton(
        recognition_task,
        detect_task,
        g_standby_control);

    // Enter standby mode immediately to power OFF camera hardware (prevents heating)
    ESP_LOGI("Main", "Entering standby mode to power down camera...");
    if (enter_standby_mode())
    {
        ESP_LOGI("Main", "Camera hardware powered OFF - no heat generation");
    }
    else
    {
        ESP_LOGW("Main", "Failed to enter standby - camera may be running!");
    }

    g_uart = new who::uart::UartComm();
    if (!g_uart->start())
    { // Start UART tasks
        ESP_LOGE("Main", "Failed to start UART");
    }

    // Connect UART to recognition app for sending detection events
    g_recognition_app->set_uart_comm(g_uart);

    // Connect face DB reader for getting names during recognition
    g_recognition_app->set_face_db_reader(g_face_db_reader);

    create_uart_commands();

    // Backend streaming will be initialized when WiFi connects (via mic_start command)
    // DO NOT initialize here - WebSocket needs WiFi to be ready first!

    // WiFi and HTTP server will be initialized when mic_start is called
    // Set HTTP server references now (will be used when server starts)
    set_http_server_refs(g_standby_control,
                         g_recognition_app->get_recognition(),
                         g_face_db_reader,
                         g_microphone,
                         g_frame_cap);

    // Send immediate status to master on startup
    vTaskDelay(pdMS_TO_TICKS(500)); // Small delay to ensure UART is ready
    g_uart->send_status("ready", "Camera system initialized. Ready for commands.");

    ESP_LOGI("Main", "System ready. Camera is OFF. Send UART command to start.");

    // Initialize SPI slave (creates task on Core 1)
    esp_err_t ret = slave_spi_init();
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "SPI init failed");
        return;
    }

    // // Create statistics task on Core 0 (low priority, won't interfere)
    // xTaskCreatePinnedToCore(
    //     stats_task,
    //     "stats",
    //     2048,
    //     nullptr,
    //     1, // Low priority
    //     nullptr,
    //     0 // Core 0
    // );
}

// Task to run recognition app (blocks forever)
void start_camera_task(void *pvParameters)
{
    g_recognition_app->run();
    vTaskDelete(NULL); // Never reached
}

static esp_err_t init_backend_streaming()
{
    if (backend_stream::is_initialized())
    {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing backend streaming...");
    init_wifi_and_server();

    // Wait for WiFi to actually connect (check for IP address)
    ESP_LOGI(TAG, "Waiting for WiFi connection...");
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");

    int retry_count = 0;
    const int max_retries = 20; // 10 seconds total
    esp_netif_ip_info_t ip_info;

    while (retry_count < max_retries)
    {
        if (netif && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK)
        {
            if (ip_info.ip.addr != 0)
            {
                ESP_LOGI(TAG, "WiFi connected! IP: " IPSTR, IP2STR(&ip_info.ip));
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));
        retry_count++;
    }

    if (retry_count >= max_retries)
    {
        ESP_LOGE(TAG, "WiFi connection timeout - no IP address assigned");
        g_uart->send_status("error", "WiFi connection failed - check SSID/password");
        stop_webserver_and_wifi();
        return ESP_FAIL;
    }

    // Additional delay for DNS to be ready
    vTaskDelay(pdMS_TO_TICKS(500));

    // Test DNS resolution before starting WebSocket
    ESP_LOGI(TAG, "Testing DNS resolution for %s...", BACKEND_SERVER_HOST);
    struct addrinfo hints = {}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    int dns_err = getaddrinfo(BACKEND_SERVER_HOST, NULL, &hints, &res);
    if (dns_err != 0 || res == NULL)
    {
        ESP_LOGE(TAG, "DNS resolution failed for %s (error: %d)", BACKEND_SERVER_HOST, dns_err);
        g_uart->send_status("error", "DNS resolution failed - check network/DNS config");
        stop_webserver_and_wifi();
        return ESP_FAIL;
    }

    struct sockaddr_in *addr = (struct sockaddr_in *)res->ai_addr;
    char ip_str[16];
    inet_ntoa_r(addr->sin_addr, ip_str, sizeof(ip_str));
    ESP_LOGI(TAG, "DNS OK: %s -> %s", BACKEND_SERVER_HOST, ip_str);

    char dns_msg[100];
    snprintf(dns_msg, sizeof(dns_msg), "DNS OK: %s -> %s", BACKEND_SERVER_HOST, ip_str);
    g_uart->send_status("info", dns_msg);

    freeaddrinfo(res);

    esp_err_t stream_ret = backend_stream::init();
    if (stream_ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Failed to initialize backend streaming");
        stop_webserver_and_wifi();
        g_uart->send_status("error", "Failed to initialize backend streaming");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Backend streaming initialized");
    return ESP_OK;
}

void create_uart_commands()
{

    // Camera Start/Stop UART Commands ect...
    g_uart->register_command("camera_control", [](const char *cmd, cJSON *params)
                             {
        if (!params) {
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* name = cJSON_GetObjectItem(params, "name");
        if (!name || !cJSON_IsString(name)) {
            g_uart->send_status("error", "Missing or invalid 'name' parameter");
            return;
        }

        const char* action_str = name->valuestring;

        if (strcmp(action_str, "camera_start") == 0) {
            // Check standby state instead of g_camera_running
            if (!g_standby_control->is_standby()) {
                g_uart->send_status("error", "Camera already running");
                return;
            }

            // Exit standby mode first (this handles camera restart)
            if (!exit_standby_mode()) {
                g_uart->send_status("error", "Failed to exit standby mode");
                return;
            }

            // Start SPI frame sender task on Core 0
            start_spi_sender_task();

            g_camera_running = true;

            g_uart->send_status("ok", "Camera and SPI sender started");

        } else if (strcmp(action_str, "camera_stop") == 0) {
            // Check standby state instead of g_camera_running
            if (g_standby_control->is_standby()) {
                g_uart->send_status("error", "Camera already stopped");
                return;
            }

            // Stop SPI sender task first (waits for it to exit cleanly)
            stop_spi_sender_task();

            // Drop frames already queued for the LCD. Without this the SPI task
            // keeps sending up to FRAME_QUEUE_SIZE stale frames after the stop.
            uint32_t flushed = slave_spi_flush_queue();
            if (flushed > 0) {
                ESP_LOGI(TAG, "Dropped %lu queued SPI frames on camera_stop", (unsigned long)flushed);
            }

            // Enter standby mode (this handles camera shutdown)
            if (!enter_standby_mode()) {
                g_uart->send_status("error", "Failed to enter standby mode");
                return;
            }

            g_camera_running = false;
            reset_perf_stats();
            g_uart->send_status("ok", "Camera and SPI sender stopped");

        } else {
            g_uart->send_status("error", "Unknown camera action");
        } });

    // get status command
    g_uart->register_command("get_status", [](const char *cmd, cJSON *params)
                             {
        const char *msg = g_camera_running ? "1" : "0";
        g_uart->send_status_with_heap("ok", msg); });

    // Performance snapshot for the LCD's debug mode. Polled about once a second
    // while debug mode is on; answers with a "perf" event.
    g_uart->register_command("get_perf", [](const char *cmd, cJSON *params)
                             {
        char data[128];
        snprintf(data, sizeof(data),
                 "{\"running\":%d,\"send_fps\":%.1f,\"detect_fps\":%.1f,\"encode_ms\":%lu}",
                 g_standby_control->is_standby() ? 0 : 1,
                 g_perf_send_fps,
                 g_perf_detect_fps,
                 (unsigned long)g_perf_encode_ms);
        g_uart->send_event("perf", data); });

    // spi stats command
    g_uart->register_command("spi_stats", [](const char *cmd, cJSON *params)
                             {
        char stats_msg[200];
        snprintf(stats_msg, sizeof(stats_msg),
                 "Sent:%lu Failed:%lu Dropped:%lu Heap:%lu",
                 slave_spi_get_frames_sent(),
                 slave_spi_get_frames_failed(),
                 slave_spi_get_frames_dropped(),
                 esp_get_free_heap_size());
        g_uart->send_status("ok", stats_msg); });

    g_uart->register_command("reboot", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "UART reboot command received. Restarting...");
        
        // Send the confirmation message first
        g_uart->send_status("ok", "Rebooting device now...");
        
        // Short delay to ensure the UART message has time to send
        vTaskDelay(pdMS_TO_TICKS(100)); 
        
        // Call the ESP-IDF restart function
        esp_restart(); });

    // test command
    g_uart->register_command("test", [](const char *cmd, cJSON *params)
                             { g_uart->send_status("ok", "UART test successful!"); });

    // ============================================================
    // Face Management Commands
    // ============================================================

    // Enroll face (native ESP-WHO - no name support, just enrolls without naming)
    g_uart->register_command("enroll_face", [](const char *cmd, cJSON *params)
                             {
        if (g_button_handler) {
            // A plain enroll must not pick up a name left by an earlier enroll_and_name
            if (g_recognition_app) {
                g_recognition_app->set_pending_enroll_name(nullptr);
            }
            set_face_detection(true); // may have been paused for a stream
            g_button_handler->trigger_enroll();
            g_uart->send_status("ok", "Enrollment mode activated. Present face within 10 seconds.");
        } else {
            g_uart->send_status("error", "Button handler not available");
        } });

    // Enroll and name face (enrolls new face and applies the provided name to it)
    // Usage: {"cmd": "enroll_and_name", "params": {"name": "John"}}
    g_uart->register_command("enroll_and_name", [](const char *cmd, cJSON *params)
                             {
        if (!g_button_handler || !g_recognition_app || !g_face_db_reader) {
            g_uart->send_status("error", "System not fully initialized");
            return;
        }

        if (!params) {
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* name_obj = cJSON_GetObjectItem(params, "name");
        if (!cJSON_IsString(name_obj)) {
            g_uart->send_status("error", "Missing or invalid 'name' parameter");
            return;
        }

        const char* name = name_obj->valuestring;

        // The app copies the name; it is applied only to the next enrollment
        g_recognition_app->set_pending_enroll_name(name);

        // Trigger enrollment (detection may have been paused for a stream)
        set_face_detection(true);
        g_button_handler->trigger_enroll();

        char msg[128];
        snprintf(msg, sizeof(msg), "Enrollment mode activated. Will name new face as '%s'", name);
        g_uart->send_status("ok", msg); });

    // Recognize face (one-shot recognition)
    g_uart->register_command("recognize_face", [](const char *cmd, cJSON *params)
                             {
        if (g_button_handler) {
            // A plain recognize (doorbell press) must never rename anyone
            if (g_recognition_app) {
                g_recognition_app->set_pending_recognize_name(nullptr);
            }
            set_face_detection(true); // may have been paused for a stream
            g_button_handler->trigger_recognize();
            g_uart->send_status("ok", "Recognition triggered. Present face now.");
        } else {
            g_uart->send_status("error", "Button handler not available");
        } });

    // Recognize and name face (recognizes first person and applies the provided name)
    // Usage: {"cmd": "recognize_and_name", "params": {"name": "John"}}
    g_uart->register_command("recognize_and_name", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "=== recognize_and_name command received ===");

        if (!g_button_handler || !g_recognition_app || !g_face_db_reader) {
            ESP_LOGE(TAG, "System not initialized: button=%p, app=%p, db=%p",
                     g_button_handler, g_recognition_app, g_face_db_reader);
            g_uart->send_status("error", "System not fully initialized");
            return;
        }

        if (!params) {
            ESP_LOGE(TAG, "Missing parameters in recognize_and_name");
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* name_obj = cJSON_GetObjectItem(params, "name");
        if (!cJSON_IsString(name_obj)) {
            ESP_LOGE(TAG, "Invalid or missing 'name' parameter");
            g_uart->send_status("error", "Missing or invalid 'name' parameter");
            return;
        }

        const char* name = name_obj->valuestring;
        ESP_LOGI(TAG, "Name to assign: '%s'", name);

        // The app copies the name; it is applied only to the next recognition
        g_recognition_app->set_pending_recognize_name(name);

        // Trigger recognition (detection may have been paused for a stream)
        set_face_detection(true);
        g_button_handler->trigger_recognize();
        ESP_LOGI(TAG, "Recognition triggered, waiting for face...");

        char msg[128];
        snprintf(msg, sizeof(msg), "Recognition triggered. Will name recognized face as '%s'", name);
        g_uart->send_status("ok", msg);
        ESP_LOGI(TAG, "=== recognize_and_name setup complete ==="); });

    // Delete last enrolled face (native ESP-WHO only supports delete_last)
    // Usage: {"cmd": "delete_last"}
    g_uart->register_command("delete_last", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "=== delete_last command received ===");

        if (!g_button_handler || !g_face_db_reader || !g_recognition_app)
        {
            ESP_LOGE(TAG, "System not initialized for delete operation");
            g_uart->send_status("error", "System not fully initialized");
            return;
        }

        bool was_recognition_active = g_button_handler->is_ready();

        // Ensure recognition system is active before attempting to delete.
        if (!was_recognition_active)
        {
            ESP_LOGI(TAG, "Recognition task not active, restarting it for deletion...");
            if (!g_recognition_app->get_recognition()->restart())
            {
                ESP_LOGE(TAG, "Failed to restart recognition system for deletion.");
                g_uart->send_status("error", "Failed to start recognition for deletion");
                return;
            }
            // Wait for the recognition task to initialize fully.
            vTaskDelay(pdMS_TO_TICKS(500));
            ESP_LOGI(TAG, "Recognition system restarted.");
        }

        ESP_LOGI(TAG, "Triggering deletion of last enrolled face...");

        const int result = delete_last_face_and_name();
        if (result > 0)
        {
            g_uart->send_status("ok", "Deleted last enrolled face and its name.");
        }
        else if (result == 0)
        {
            g_uart->send_status("warning", "No enrolled faces to delete.");
        }
        else
        {
            g_uart->send_status("error", "Delete did not complete - names left unchanged.");
        }

        // If recognition was off before, turn it back off to prevent unwanted recognitions.
        if (!was_recognition_active)
        {
            ESP_LOGI(TAG, "Shutting down recognition system to restore original state...");
            g_recognition_app->get_recognition()->shutdown();
            ESP_LOGI(TAG, "Recognition system shut down.");
        }

        ESP_LOGI(TAG, "Delete operation complete."); });

    // Force reset database (delete database file)
    g_uart->register_command("reset_database", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "=== Database Reset Started ===");

        // Delete database file directly
        int ret1 = remove("/spiflash/face.db");
        int ret2 = remove("/spiffs/face.db");
        ESP_LOGI(TAG, "Delete /spiflash/face.db: %s", ret1 == 0 ? "success" : "file not found");
        ESP_LOGI(TAG, "Delete /spiffs/face.db: %s", ret2 == 0 ? "success" : "file not found");

        // Check if storage directory exists and is writable
        struct stat st;
        if (stat("/spiflash", &st) == 0) {
            ESP_LOGI(TAG, "/spiflash directory exists and is mounted");
        } else {
            ESP_LOGW(TAG, "/spiflash directory NOT FOUND - this will cause problems!");
        }

        // **CRITICAL**: Clear all name mappings first
        if (g_face_db_reader) {
            ESP_LOGI(TAG, "Clearing all name mappings...");
            g_face_db_reader->clear_all_names();
        }

        // **CRITICAL**: Reinitialize the recognition system's recognizer
        // This creates a fresh HumanFaceRecognizer instance with clean state
        if (g_recognition_app) {
            ESP_LOGI(TAG, "Reinitializing recognition app recognizer...");
            g_recognition_app->reinitialize_recognizer();
        }

        // Also reinitialize the FaceDbReader for reading
        if (g_face_db_reader) {
            ESP_LOGI(TAG, "Resetting FaceDbReader...");
            g_face_db_reader->reinitialize();
        }

        ESP_LOGI(TAG, "=== Database Reset Complete ===");
        g_uart->send_status("ok", "Database and names reset complete. System ready for fresh enrollments."); });

    // Resume detection callback (workaround for detection stopping after enroll/recognize)
    g_uart->register_command("resume_detection", [](const char *cmd, cJSON *params)
                             {
        if (!g_recognition_app) {
            g_uart->send_status("error", "Recognition app not initialized");
            return;
        }

        // Sent by the LCD at the start of every face scan / enroll: make sure
        // detection is running too (a stream alone pauses it).
        set_face_detection(true);
        g_recognition_app->restore_detection_callback();
        g_uart->send_status("ok", "Detection callback restored"); });

    g_uart->register_command("pause_detection", [](const char *cmd, cJSON *params)
                             {
        if (!g_recognition_app) {
            g_uart->send_status("error", "Recognition app not initialized");
            return;
        }

        pause_face_detection();
        g_uart->send_status("ok", "Pause detection success "); });

    // ============================================================
    // Face Database Reader Commands
    // ============================================================

    // Get face count from database
    g_uart->register_command("face_count", [](const char *cmd, cJSON *params)
                             {
        if (!g_face_db_reader) {
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        int face_count = g_face_db_reader->get_face_count();
        char msg[64];
        snprintf(msg, sizeof(msg), "Face count: %d", face_count);
        g_uart->send_status("face_count", msg); });

    // Get all faces in database and send as JSON array
    g_uart->register_command("list_faces", [](const char *cmd, cJSON *params)
                             {
        if (!g_face_db_reader) {
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        int face_count = g_face_db_reader->get_face_count();

        if (face_count == 0) {
            g_uart->send_status("list_faces", "[]");  // Empty JSON array
            return;
        }

        // Create JSON array of face objects
        cJSON *faces_array = cJSON_CreateArray();

        for (int i = 1; i <= face_count; i++) {
            std::string name = g_face_db_reader->get_name(i);

            cJSON *face_obj = cJSON_CreateObject();
            cJSON_AddNumberToObject(face_obj, "id", i);
            cJSON_AddStringToObject(face_obj, "name", name.c_str());

            cJSON_AddItemToArray(faces_array, face_obj);
        }

        // Convert to JSON string and send
        char *json_str = cJSON_PrintUnformatted(faces_array);
        if (json_str) {
            g_uart->send_status("list_faces", json_str);
            free(json_str);
        }

        cJSON_Delete(faces_array);

        // Also print detailed info to serial console
        g_face_db_reader->print_all_faces(); });

    // Check if database is valid and accessible
    g_uart->register_command("check_face_db", [](const char *cmd, cJSON *params)
                             {
        if (!g_face_db_reader) {
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        bool is_valid = g_face_db_reader->is_database_valid();
        const char *status = is_valid ? "valid" : "invalid";
        char msg[64];
        snprintf(msg, sizeof(msg), "Database status: %s", status);
        g_uart->send_status("face_db", msg); });

    // ============================================================
    // Name Management Commands
    // ============================================================

    // Set name for a face ID
    // Usage: {"cmd": "set_name", "params": {"id": 1, "name": "John"}}
    g_uart->register_command("set_name", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "=== set_name command received ===");

        if (!g_face_db_reader) {
            ESP_LOGE(TAG, "Face database reader not initialized");
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        if (!params) {
            ESP_LOGE(TAG, "Missing parameters in set_name");
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* id_obj = cJSON_GetObjectItem(params, "id");
        cJSON* name_obj = cJSON_GetObjectItem(params, "name");

        if (!cJSON_IsNumber(id_obj)) {
            ESP_LOGE(TAG, "Missing or invalid 'id' parameter");
            g_uart->send_status("error", "Missing or invalid 'id' parameter");
            return;
        }

        int id = id_obj->valueint;
        const char* name = cJSON_IsString(name_obj) ? name_obj->valuestring : nullptr;

        ESP_LOGI(TAG, "Setting name for ID %d to '%s'", id, name ? name : "(removed)");

        esp_err_t ret = g_face_db_reader->set_name(id, name);
        if (ret == ESP_OK) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Set name for ID %d: %s", id, name ? name : "(removed)");
            ESP_LOGI(TAG, "Success: %s", msg);
            g_uart->send_status("ok", msg);
        } else {
            ESP_LOGE(TAG, "Failed to set name for ID %d", id);
            g_uart->send_status("error", "Failed to set name");
        } });

    // Rename face (alias for set_name - more intuitive name)
    // Usage: {"cmd": "rename_face", "params": {"id": 1, "name": "NewName"}}
    g_uart->register_command("rename_face", [](const char *cmd, cJSON *params)
                             {
        ESP_LOGI(TAG, "=== rename_face command received ===");

        if (!g_face_db_reader) {
            ESP_LOGE(TAG, "Face database reader not initialized");
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        if (!params) {
            ESP_LOGE(TAG, "Missing parameters in rename_face");
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* id_obj = cJSON_GetObjectItem(params, "id");
        cJSON* name_obj = cJSON_GetObjectItem(params, "name");

        if (!cJSON_IsNumber(id_obj)) {
            ESP_LOGE(TAG, "Missing or invalid 'id' parameter");
            g_uart->send_status("error", "Missing or invalid 'id' parameter");
            return;
        }

        if (!cJSON_IsString(name_obj)) {
            ESP_LOGE(TAG, "Missing or invalid 'name' parameter");
            g_uart->send_status("error", "Missing or invalid 'name' parameter");
            return;
        }

        int id = id_obj->valueint;
        const char* name = name_obj->valuestring;

        ESP_LOGI(TAG, "Renaming face ID %d to '%s'", id, name);

        esp_err_t ret = g_face_db_reader->set_name(id, name);
        if (ret == ESP_OK) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Renamed face ID %d to '%s'", id, name);
            ESP_LOGI(TAG, "Success: %s", msg);
            g_uart->send_status("ok", msg);
        } else {
            ESP_LOGE(TAG, "Failed to rename face ID %d", id);
            g_uart->send_status("error", "Failed to rename face");
        } });

    // Get name for a face ID
    g_uart->register_command("get_name", [](const char *cmd, cJSON *params)
                             {
        if (!g_face_db_reader) {
            g_uart->send_status("error", "Face database reader not initialized");
            return;
        }

        if (!params) {
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON* id_obj = cJSON_GetObjectItem(params, "id");
        if (!cJSON_IsNumber(id_obj)) {
            g_uart->send_status("error", "Missing or invalid 'id' parameter");
            return;
        }

        int id = id_obj->valueint;
        std::string name = g_face_db_reader->get_name(id);

        char msg[128];
        snprintf(msg, sizeof(msg), "ID %d: %s", id, name.c_str());
        g_uart->send_status("ok", msg); });

    // ============================================================
    // Backend Streaming Control Commands
    // ============================================================

    // Backend streaming control command with params.name structure
    // Usage: {"cmd": "stream_control", "params": {"name": "camera_start"}}
    //        {"cmd": "stream_control", "params": {"name": "mic_start"}}
    //        {"cmd": "stream_control", "params": {"name": "both_start"}}
    //        {"cmd": "stream_control", "params": {"name": "camera_stop"}}
    //        {"cmd": "stream_control", "params": {"name": "mic_stop"}}
    //        {"cmd": "stream_control", "params": {"name": "stop_stream"}}
    //        {"cmd": "stream_control", "params": {"name": "stream_status"}}
    g_uart->register_command("stream_control", [](const char *cmd, cJSON *params)
                             {
        if (!params)
        {
            g_uart->send_status("error", "Missing parameters");
            return;
        }

        cJSON *name = cJSON_GetObjectItem(params, "name");
        if (!name || !cJSON_IsString(name))
        {
            g_uart->send_status("error", "Missing or invalid 'name' parameter");
            return;
        }

        const char *action_str = name->valuestring;
        int start_params = 0;
        if (strcmp(action_str, "camera_start") == 0)
        {
            start_params = 1;
        }
        else if (strcmp(action_str, "mic_start") == 0)
        {
            start_params = 2;
        }
        else if (strcmp(action_str, "both_start") == 0)
        {
            start_params = 3;
        }
        else if (strcmp(action_str, "camera_stop") == 0)
        {
            backend_stream::stop_camera_streaming();
            g_uart->send_status("stream_event", "Camera streaming stopped");
            return;
        }
        else if (strcmp(action_str, "mic_stop") == 0)
        {
            backend_stream::stop_audio_streaming();
            g_uart->send_status("stream_event", "Audio streaming stopped");
            return;
        }
        else if (strcmp(action_str, "stop_stream") == 0)
        {
            backend_stream::cleanup();
            g_uart->send_status("stream_event", "All streaming stopped");
            return;
        }
        else if (strcmp(action_str, "stream_status") == 0)
        {
            // Get streaming status and statistics
            bool cam_active = backend_stream::is_camera_streaming();
            bool audio_active = backend_stream::is_audio_streaming();
            backend_stream::StreamStats stats = backend_stream::get_stats();

            char msg[256];
            snprintf(msg, sizeof(msg),
                     "Camera:%s Audio:%s | Cam(sent:%lu fail:%lu) Audio(sent:%lu fail:%lu)",
                     cam_active ? "ON" : "OFF",
                     audio_active ? "ON" : "OFF",
                     stats.camera_frames_sent,
                     stats.camera_frames_failed,
                     stats.audio_chunks_sent,
                     stats.audio_chunks_failed);
            g_uart->send_status("stream_event", msg);
            return;
        }
        else
        {
            g_uart->send_status("error", "Unknown stream action");
            return;
        }

        // Start Camera Streaming
        if (start_params == 1 || start_params == 3)
        {
            if (init_backend_streaming() != ESP_OK) return;

            // Auto-start camera if not running
            if (g_standby_control->is_standby())
            {
                ESP_LOGI(TAG, "Camera not running, starting camera first...");

                if (!exit_standby_mode())
                {
                    g_uart->send_status("error", "Failed to start camera");
                    return;
                }

                // Create SPI frame sender task
                start_spi_sender_task();
                g_camera_running = true;

                // A stream alone does not need face detection - it is the
                // biggest CPU user. A face scan started later resumes it.
                // (If a face scan already had the camera on, leave it running.)
                set_face_detection(false);

                // Wait for camera to stabilize
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            backend_stream::start_camera_streaming();
            g_uart->send_status("stream_event", "Camera streaming started (WiFi + Camera)");
        }

        // Mic Streaming
        if (start_params == 2 || start_params == 3)
        {
           if (init_backend_streaming() != ESP_OK) return;

            // Auto-start microphone if not running
            if (!g_microphone || !g_microphone->is_running())
            {
                ESP_LOGI(TAG, "Microphone not running, starting microphone first...");

                // Create microphone if needed
                if (!g_microphone)
                {
                    g_microphone = new I2SMicrophoneArduino();
                    esp_err_t ret = g_microphone->init();
                    if (ret != ESP_OK)
                    {
                        delete g_microphone;
                        g_microphone = nullptr;
                        g_uart->send_status("error", "Failed to initialize microphone");
                        return;
                    }

                    set_http_server_refs(g_standby_control,
                                         g_recognition_app->get_recognition(),
                                         g_face_db_reader,
                                         g_microphone,
                                         g_frame_cap);
                }

                // Start microphone
                if (!g_microphone->start())
                {
                    stop_webserver_and_wifi();
                    g_uart->send_status("error", "Failed to start microphone");
                    return;
                }

                // Create audio streamer task
                if (g_audio_streamer_task_handle == nullptr)
                {
                    xTaskCreatePinnedToCore(
                        audio_streamer_task,
                        "audio_stream",
                        4096,
                        nullptr,
                        3,
                        &g_audio_streamer_task_handle,
                        0);
                }

                // Wait for mic to stabilize
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            backend_stream::start_audio_streaming();
            g_uart->send_status("stream_event", "Audio streaming started");
} });

    // Microphone gain control command
    // Usage: sendUARTCommand("mic_gain", nullptr, 6) -> sets gain to 6x
    //        {"cmd": "mic_gain", "params": {"id": 6}} -> sets gain to 6x
    //        {"cmd": "mic_gain"} -> returns current gain
    g_uart->register_command("mic_gain", [](const char *cmd, cJSON *params)
                             {
        if (!g_microphone)
        {
            g_uart->send_status("error", "Microphone not initialized");
            return;
        }

        if (!params)
        {
            // Return current gain
            float current_gain = g_microphone->get_gain();            char msg[64];
        snprintf(msg, sizeof(msg), "Current gain: %.1fx", current_gain);
            g_uart->send_status("mic_gain", msg);
            return;
        }

        // Try to get gain from "id" field (for sendUARTCommand compatibility)
        cJSON *id_obj = cJSON_GetObjectItem(params, "id");
        if (id_obj && cJSON_IsNumber(id_obj))
        {
            float gain = (float)id_obj->valueint;
            g_microphone->set_gain(gain);

            char msg[64];
            snprintf(msg, sizeof(msg), "Microphone gain set to %.1fx", gain);
            g_uart->send_status("mic_gain", msg);
            return;
        }

        // Fallback: try "gain" field for direct JSON usage
        cJSON *gain_obj = cJSON_GetObjectItem(params, "gain");
        if (gain_obj && cJSON_IsNumber(gain_obj))
        {
            float gain = (float)gain_obj->valuedouble;
            g_microphone->set_gain(gain);

            char msg[64];
            snprintf(msg, sizeof(msg), "Microphone gain set to %.1fx", gain);
            g_uart->send_status("mic_gain", msg);
            return;
        }

        g_uart->send_status("error", "Missing 'id' or 'gain' parameter"); });
}

// ============================================================
// API Function Implementations
// ============================================================

void enroll_new_face()
{
    if (g_button_handler)
    {
        g_button_handler->trigger_enroll();
    }
}

void recognize_face()
{
    if (g_button_handler)
    {
        g_button_handler->trigger_recognize();
    }
}

// Deletes the last enrolled face and the name stored for it. The recognition
// task must be running (it performs the delete).
// Returns 1 = face and name deleted, 0 = no faces enrolled, -1 = delete not seen.
static int delete_last_face_and_name()
{
    if (!g_button_handler || !g_face_db_reader)
    {
        return -1;
    }

    // Count from disk BEFORE deleting. ESP-WHO numbers faces 1..N and only
    // ever removes the last one, so the face that goes is ID count_before.
    // (Counting afterwards from a cached copy picked the wrong ID, so the
    // deleted person's name stayed and was inherited by the next enrollment.)
    const int count_before = g_face_db_reader->get_face_count();
    if (count_before <= 0)
    {
        ESP_LOGW(TAG, "No enrolled faces to delete");
        return 0;
    }

    g_button_handler->trigger_delete();

    // The delete runs on the recognition task; wait until the database file
    // shows it before touching the names.
    for (int attempt = 0; attempt < 5; attempt++)
    {
        vTaskDelay(pdMS_TO_TICKS(200));
        const int count_now = g_face_db_reader->get_face_count();
        if (count_now < count_before)
        {
            g_face_db_reader->set_name(count_before, nullptr); // no-op if it had no name
            ESP_LOGI(TAG, "Deleted face ID %d and its name (%d -> %d faces)",
                     count_before, count_before, count_now);
            return 1;
        }
    }

    ESP_LOGW(TAG, "Face count still %d after delete - names left unchanged", count_before);
    return -1;
}

void delete_last_face()
{
    delete_last_face_and_name();
}

// Face detection only needs to run during a face scan (preview, recognize,
// enroll). A stream on its own (hub / web app) pauses it to save CPU; any
// command that needs it turns it back on first.
static void set_face_detection(bool on)
{
    if (!g_button_handler || !g_standby_control || g_standby_control->is_standby())
    {
        return; // camera off: detection is not running and restarts with the camera
    }

    if (on)
    {
        // WhoTask::resume() gives up if WhoYield2Idle holds the task's lock at
        // that instant, so retry briefly rather than leave a scan with no detection.
        for (int i = 0; i < 20 && !g_button_handler->is_detection_active(); i++)
        {
            if (g_button_handler->resume_detection())
            {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (!g_button_handler->is_detection_active())
        {
            ESP_LOGW(TAG, "Face detection did not resume");
        }
    }
    else if (g_button_handler->is_detection_active())
    {
        g_button_handler->pause_detection();
    }
}

void pause_face_detection()
{
    if (g_button_handler)
    {
        g_button_handler->pause_detection();
    }
}

void resume_face_detection()
{
    if (g_button_handler)
    {
        g_button_handler->resume_detection();
    }
}

bool enter_standby_mode()
{
    if (g_button_handler)
    {
        return g_button_handler->enter_standby();
    }
    ESP_LOGE(TAG, "Button handler not initialized");
    return false;
}

bool exit_standby_mode()
{
    if (g_button_handler)
    {
        return g_button_handler->exit_standby();
    }
    ESP_LOGE(TAG, "Button handler not initialized");
    return false;
}

bool is_in_standby()
{
    if (g_button_handler)
    {
        return g_button_handler->is_standby();
    }
    return false;
}

// Grabs camera frames, encodes to JPEG and queues them for SPI until asked to
// stop. Returning (rather than being vTaskDelete'd from outside) lets the
// encoder's buffers be freed and guarantees the task is not holding the frame
// node's mutex or a heap allocation when it goes away.
static void spi_frame_sender_loop()
{
    auto frame_cap_node = g_frame_cap->get_last_node();
    RawJpegEncoder encoder(50); // JPEG quality 0 - Lower quality for better FPS

    uint32_t frame_start_time = 0;
    uint32_t encode_time = 0;
    uint32_t spi_time = 0;

    // One-second measurement window for get_perf
    uint32_t perf_window_start = esp_timer_get_time() / 1000;
    uint32_t perf_frames = 0;
    uint32_t perf_encode_sum = 0;
    uint32_t perf_detect_start = g_recognition_app->get_detect_count();

    // Capture time of the last frame encoded, to skip encoding it twice
    struct timeval last_encoded_ts = {0, 0};

    while (!g_spi_sender_stop_requested)
    {
        frame_start_time = esp_timer_get_time() / 1000; // Convert to ms

        // Peek at the latest frame
        who::cam::cam_fb_t *frame = frame_cap_node->cam_fb_peek(-1);

        // Frame handling sits in a do/while(false) so a bad frame can `break`
        // out and still reach the pacing delay below. (It used `continue`,
        // which skipped the delay: repeated encode failures then spun this
        // task without ever blocking and tripped the task watchdog.)
        do
        {
        // CPU saving 1: the camera has not captured a new image since the last
        // pass - encoding it again would only produce a duplicate. (A zero
        // timestamp means the driver did not set one; never skip then.)
        if (frame != nullptr &&
            (frame->timestamp.tv_sec != 0 || frame->timestamp.tv_usec != 0) &&
            frame->timestamp.tv_sec == last_encoded_ts.tv_sec &&
            frame->timestamp.tv_usec == last_encoded_ts.tv_usec)
        {
            break;
        }
        // CPU saving 2: the LCD (~9 FPS) has not taken the previous frame yet,
        // so this one would only wait in the queue and be dropped. Not while
        // streaming to the backend, which wants every frame. (Only the encode
        // is skipped; pacing and task priority are unchanged.)
        if (slave_spi_frames_waiting() > 0 && !backend_stream::is_camera_streaming())
        {
            break;
        }
        if (frame != nullptr && frame->buf != nullptr && frame->len > 0)
        {
            last_encoded_ts = frame->timestamp;

            bool encoded = false;
            uint32_t encode_start = esp_timer_get_time() / 1000;

            // Encode to JPEG if not already JPEG
            if (static_cast<pixformat_t>(frame->format) != PIXFORMAT_JPEG)
            {
                // Determine pixel format from camera frame
                RawJpegEncoder::PixelFormat fmt = RawJpegEncoder::PixelFormat::RGB565;
                if (static_cast<pixformat_t>(frame->format) == PIXFORMAT_RGB888)
                {
                    fmt = RawJpegEncoder::PixelFormat::RGB888;
                }
                else if (static_cast<pixformat_t>(frame->format) == PIXFORMAT_YUV422)
                {
                    fmt = RawJpegEncoder::PixelFormat::YUV422;
                }
                else if (static_cast<pixformat_t>(frame->format) == PIXFORMAT_GRAYSCALE)
                {
                    fmt = RawJpegEncoder::PixelFormat::GRAYSCALE;
                }

                encoded = encoder.encode(
                    static_cast<const uint8_t *>(frame->buf),
                    frame->len,
                    frame->width,
                    frame->height,
                    fmt);

                if (!encoded)
                {
                    ESP_LOGW(TAG, "JPEG encoding failed, skipping frame");
                    // frame_cap_node->cam_fb_skip(1); // mark frame consumed
                    break; // leave the do/while; the pacing delay still runs
                }
            }
            else
            {
                // Frame is already JPEG, just copy
                encoded = encoder.encode(
                    static_cast<const uint8_t *>(frame->buf),
                    frame->len,
                    frame->width,
                    frame->height,
                    RawJpegEncoder::PixelFormat::RGB565);

                if (!encoded)
                {
                    ESP_LOGW(TAG, "Copying JPEG frame failed, skipping");
                    // frame_cap_node->cam_fb_skip(1);
                    break; // leave the do/while; the pacing delay still runs
                }
            }

            // Validate JPEG before sending
            const uint8_t *jpeg_data = encoder.data();
            size_t jpeg_size = encoder.size();

            if (jpeg_size < 10)
            {
                ESP_LOGW(TAG, "JPEG too small: %zu bytes", jpeg_size);
                break; // leave the do/while; the pacing delay still runs
            }

            // Check JPEG markers
            bool has_start = (jpeg_data[0] == 0xFF && jpeg_data[1] == 0xD8);
            bool has_end = (jpeg_data[jpeg_size - 2] == 0xFF && jpeg_data[jpeg_size - 1] == 0xD9);

            // Validate but don't log every frame (logging is slow)
            ESP_LOGD(TAG, "JPEG validation: Start=%s End=%s Size=%zu",
                     has_start ? "OK" : "BAD",
                     has_end ? "OK" : "BAD",
                     jpeg_size);

            encode_time = (esp_timer_get_time() / 1000) - encode_start;

            if (!has_start || !has_end)
            {
                ESP_LOGW(TAG, "JPEG validation failed, skipping frame");
                break; // leave the do/while; the pacing delay still runs
            }

            // Send JPEG over SPI
            uint32_t spi_start = esp_timer_get_time() / 1000;
            esp_err_t ret = slave_spi_queue_frame(
                g_frame_id,
                jpeg_data,
                jpeg_size);
            spi_time = (esp_timer_get_time() / 1000) - spi_start;

            // Also queue to backend if streaming is active
            if (backend_stream::is_camera_streaming())
            {
                backend_stream::queue_camera_frame(jpeg_data, jpeg_size, g_frame_id);
            }

            g_frame_id++;

            uint32_t total_time = (esp_timer_get_time() / 1000) - frame_start_time;

            // Log performance every 30 frames
            if (g_frame_id % 30 == 0)
            {
                ESP_LOGI(TAG, "Performance: Encode=%lums, SPI=%lums, Total=%lums, Target FPS=%.1f",
                         encode_time, spi_time, total_time, 1000.0f / total_time);
            }

            if (ret != ESP_OK)
            {
                ESP_LOGW(TAG, "Failed to queue frame %d", g_frame_id - 1);
            }
            else
            {
                perf_frames++;
                perf_encode_sum += encode_time;
            }
        }
        else
        {
            ESP_LOGD(TAG, "No valid frame available");
        }
        } while (false);

        // Close the measurement window once a second
        uint32_t perf_now = esp_timer_get_time() / 1000;
        uint32_t perf_elapsed = perf_now - perf_window_start;
        if (perf_elapsed >= 1000)
        {
            uint32_t detect_now = g_recognition_app->get_detect_count();
            g_perf_send_fps = perf_frames * 1000.0f / perf_elapsed;
            g_perf_detect_fps = (detect_now - perf_detect_start) * 1000.0f / perf_elapsed;
            g_perf_encode_ms = perf_frames ? perf_encode_sum / perf_frames : 0;

            perf_window_start = perf_now;
            perf_frames = 0;
            perf_encode_sum = 0;
            perf_detect_start = detect_now;
        }

        // Pause between frames. Tried 5 ms (with backpressure / lower priority)
        // for a higher frame rate, but it cost face detection rate and hub
        // video streams dropped after a few seconds, so it is back to 33 ms.
        vTaskDelay(pdMS_TO_TICKS(33));
    }
}

static void spi_frame_sender_task(void *pvParameters)
{
    ESP_LOGI(TAG, "SPI frame sender task started on Core %d", xPortGetCoreID());

    spi_frame_sender_loop(); // returns on stop request; encoder freed on return

    ESP_LOGI(TAG, "SPI frame sender task stopped");
    g_spi_sender_exited = true;
    vTaskDelete(NULL);
}

// Asks the sender task to finish its current frame and exit, and waits for it.
// Returns false if it had to be force-deleted.
static bool stop_spi_sender_task()
{
    if (g_spi_sender_task_handle == nullptr)
    {
        return true;
    }

    g_spi_sender_stop_requested = true;

    // One loop pass is an encode (~40 ms) plus the 33 ms pause, so 1 s is plenty
    for (int i = 0; i < 100 && !g_spi_sender_exited; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    const bool clean = g_spi_sender_exited;
    if (!clean)
    {
        ESP_LOGE(TAG, "SPI sender did not stop within 1 s - force deleting it");
        vTaskDelete(g_spi_sender_task_handle);
    }

    g_spi_sender_task_handle = nullptr;
    return clean;
}

// Starts the sender task if it is not already running
static void start_spi_sender_task()
{
    if (g_spi_sender_task_handle != nullptr)
    {
        return;
    }

    g_spi_sender_stop_requested = false;
    g_spi_sender_exited = false;

    // Core 0, priority 4 (below camera/recognition tasks)
    if (xTaskCreatePinnedToCore(spi_frame_sender_task, "spi_sender", 8192, NULL, 4,
                                &g_spi_sender_task_handle, 0) != pdPASS)
    {
        ESP_LOGE(TAG, "Failed to create SPI sender task");
        g_spi_sender_task_handle = nullptr;
    }
}

// Task that continuously reads audio from microphone and queues to backend
static void audio_streamer_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Audio streamer task started on Core %d", xPortGetCoreID());

    const size_t chunk_size = 1024; // 1024 samples = 64ms @ 16kHz
    int16_t *audio_buffer = (int16_t *)malloc(chunk_size * sizeof(int16_t));

    if (!audio_buffer)
    {
        ESP_LOGE(TAG, "Failed to allocate audio buffer");
        vTaskDelete(NULL);
        return;
    }

    uint32_t sequence = 0;
    uint32_t last_debug_time = 0;

    while (true)
    {
        // Only stream if microphone is running AND backend streaming is active
        if (g_microphone && g_microphone->is_running() && backend_stream::is_audio_streaming())
        {
            size_t bytes_read = 0;
            esp_err_t ret = g_microphone->read_audio(audio_buffer, chunk_size * sizeof(int16_t),
                                                     &bytes_read, 100);

            if (ret == ESP_OK && bytes_read > 0)
            {
                size_t samples_read = bytes_read / sizeof(int16_t);

                // NOTE: Gain is now applied in I2SMicrophone::read_audio()
                // No need to apply it again here to avoid double-amplification

                // Queue audio chunk to backend
                backend_stream::queue_audio_chunk(
                    (const uint8_t *)audio_buffer,
                    samples_read * sizeof(int16_t),
                    sequence++);

                // Optional: Print audio levels for debugging (every 5 seconds)
                uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
                if (now - last_debug_time >= 5000)
                {
                    uint32_t rms = g_microphone->get_rms_level();
                    uint32_t peak = g_microphone->get_peak_level();
                    float rms_percent = (rms / 32767.0f) * 100.0f;
                    float peak_percent = (peak / 32767.0f) * 100.0f;

                    ESP_LOGI(TAG, "Audio: RMS=%.1f%% Peak=%.1f%%", rms_percent, peak_percent);

                    last_debug_time = now;
                }
            }
            else if (ret == ESP_ERR_TIMEOUT)
            {
                // Timeout is normal, just wait a bit
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            else if (ret != ESP_OK)
            {
                ESP_LOGW(TAG, "Failed to read audio: %s", esp_err_to_name(ret));
                vTaskDelay(pdMS_TO_TICKS(10));
            }
        }
        else
        {
            // Not streaming, sleep longer to avoid busy waiting
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    free(audio_buffer);
    vTaskDelete(NULL);
}