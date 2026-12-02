#include "xiao_recognition_app.hpp"
#include "human_face_detect.hpp"
#include "who_yield2idle.hpp"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "XiaoRecognition";

namespace who
{
    namespace app
    {

        XiaoRecognitionAppTerm::XiaoRecognitionAppTerm(frame_cap::WhoFrameCap *frame_cap)
            : WhoRecognitionAppBase(frame_cap), m_uart(nullptr), m_face_db_reader(nullptr)
        {
            init_led();

            // Use native ESP-WHO HumanFaceRecognizer
            char db_path[64];
#if CONFIG_DB_FATFS_FLASH
            snprintf(db_path, sizeof(db_path), "/spiflash/face.db");
#elif CONFIG_DB_SPIFFS
            snprintf(db_path, sizeof(db_path), "%s/face.db", CONFIG_BSP_SPIFFS_MOUNT_POINT);
#else
            snprintf(db_path, sizeof(db_path), "/spiffs/face.db");
#endif

            // Create native ESP-WHO recognizer
            auto recognizer = new HumanFaceRecognizer(db_path);

            // Set recognizer and model
            m_recognition->set_recognizer(recognizer);
            m_recognition->set_detect_model(new HumanFaceDetect());

            // Set recognition result callback
            auto recognition_task = m_recognition->get_recognition_task();
            recognition_task->set_recognition_result_cb(
                std::bind(&XiaoRecognitionAppTerm::recognition_result_cb, this, std::placeholders::_1));

            // Set detection callback to add LED control
            auto detect_task = m_recognition->get_detect_task();
            detect_task->set_detect_result_cb(
                std::bind(&XiaoRecognitionAppTerm::detect_result_cb, this, std::placeholders::_1));

            // Detection is the biggest CPU user and ran as fast as frames came
            // (~15/s). 8/s is plenty to find a face at the door and for the
            // LCD's face box, and halves that load. Recognition waits on the
            // next detection, so it can start up to ~125 ms later.
            detect_task->set_fps(DETECT_FPS);

            // DON'T create ESP-WHO physical button handler - XIAO doesn't have these buttons
            // and floating GPIO pins cause spurious ENROLL/DELETE events
            // Use UART commands or XiaoRecognitionButton instead
            m_recognition_button = nullptr;
        }

        XiaoRecognitionAppTerm::~XiaoRecognitionAppTerm()
        {
            if (m_recognition_button)
            {
                delete m_recognition_button;
            }
        }

        bool XiaoRecognitionAppTerm::run()
        {
            bool ret = WhoYield2Idle::get_instance()->run();
            for (const auto &frame_cap_node : m_frame_cap->get_all_nodes())
            {
                ret &= frame_cap_node->run(4096, 2, 0);
            }
            ret &= m_recognition->get_detect_task()->run(3584, 2, 1);
            ret &= m_recognition->get_recognition_task()->run(3584, 2, 1);
            return ret;
        }

        void XiaoRecognitionAppTerm::init_led()
        {
            gpio_config_t io_conf = {
                .pin_bit_mask = (1ULL << LED_PIN),
                .mode = GPIO_MODE_OUTPUT,
            };
            gpio_config(&io_conf);
            gpio_set_level(LED_PIN, 1); // LED off (inverted)
            ESP_LOGI(TAG, "LED initialized on GPIO %d", LED_PIN);
        }

        void XiaoRecognitionAppTerm::detect_result_cb(const detect::WhoDetect::result_t &result)
        {
            m_detect_count.fetch_add(1, std::memory_order_relaxed);

            // Detection runs ~15x/s; the LCD only needs the box ~5x/s to look
            // smooth (it keeps a box for 1.5 s). Sending every result used
            // ~17% of the 115200-baud link to the LCD.
            static constexpr int64_t FACE_EVENT_MIN_INTERVAL_US = 200000;
            static int64_t last_face_event_us = 0;
            const int64_t now_us = esp_timer_get_time();
            const bool send_event = (now_us - last_face_event_us) >= FACE_EVENT_MIN_INTERVAL_US;

            // Print detection details
            int i = 0;
            for (const auto &r : result.det_res)
            {
                // ESP_LOGI(TAG, "Face %d: bbox[%.2f, %d, %d, %d, %d]",
                //          i, r.score, r.box[0], r.box[1], r.box[2], r.box[3]);

                // if (!r.keypoint.empty()) {
                //     ESP_LOGI(TAG, "  Keypoints: left_eye[%d,%d] right_eye[%d,%d] nose[%d,%d]",
                //              r.keypoint[0], r.keypoint[1],
                //              r.keypoint[2], r.keypoint[3],
                //              r.keypoint[4], r.keypoint[5]);
                // }

                // Send detection metadata to LCD via UART (face count + bbox for display)
                if (m_uart && i == 0 && send_event)
                { // Only send first face to avoid spam
                    last_face_event_us = now_us;
                    cJSON *det_data = cJSON_CreateObject();
                    cJSON_AddNumberToObject(det_data, "face_count", (int)result.det_res.size());
                    cJSON_AddNumberToObject(det_data, "score", r.score);
                    cJSON_AddNumberToObject(det_data, "bbox_x", r.box[0]);
                    cJSON_AddNumberToObject(det_data, "bbox_y", r.box[1]);
                    cJSON_AddNumberToObject(det_data, "bbox_w", r.box[2]);
                    cJSON_AddNumberToObject(det_data, "bbox_h", r.box[3]);

                    // Just in case we need later
                    // if (!r.keypoint.empty())
                    // {
                    //     cJSON *keypoints = cJSON_CreateObject();
                    //     cJSON_AddNumberToObject(keypoints, "left_eye_x", r.keypoint[0]);
                    //     cJSON_AddNumberToObject(keypoints, "left_eye_y", r.keypoint[1]);
                    //     cJSON_AddNumberToObject(keypoints, "right_eye_x", r.keypoint[2]);
                    //     cJSON_AddNumberToObject(keypoints, "right_eye_y", r.keypoint[3]);
                    //     cJSON_AddNumberToObject(keypoints, "nose_x", r.keypoint[4]);
                    //     cJSON_AddNumberToObject(keypoints, "nose_y", r.keypoint[5]);
                    //     cJSON_AddItemToObject(det_data, "keypoints", keypoints);
                    // }
                    char *json_str = cJSON_PrintUnformatted(det_data);
                    if (json_str)
                    {
                        m_uart->send_event("face_detected", json_str);
                        free(json_str);
                    }
                    cJSON_Delete(det_data);
                }

                i++;
            }

            if (!result.det_res.empty())
            {
                gpio_set_level(LED_PIN, 0); // LED ON
            }
            else
            {
                gpio_set_level(LED_PIN, 1); // LED OFF
            }
        }

        void XiaoRecognitionAppTerm::recognition_result_cb(const std::string &result)
        {
            ESP_LOGI(TAG, "Recognition: %s", result.c_str());

            // Check if this is an enrollment result (format: "id: X enrolled.")
            if (result.find("enrolled") != std::string::npos)
            {
                ESP_LOGI(TAG, "Enrollment callback received: %s", result.c_str());

                // Only an enroll name may be applied here, and taking it clears
                // it whether or not the naming below succeeds.
                std::string pending_name;
                const bool has_pending = take_pending(m_pending_enroll, pending_name);

                // Parse enrolled face ID
                int enrolled_id = -1;
                size_t id_pos = result.find("id:");
                if (id_pos != std::string::npos)
                {
                    size_t start_pos = id_pos + 3;
                    while (start_pos < result.length() && result[start_pos] == ' ')
                    {
                        start_pos++;
                    }

                    size_t end_pos = result.find(" ", start_pos);
                    std::string id_str = result.substr(start_pos, end_pos - start_pos);
                    enrolled_id = std::stoi(id_str);
                }

                // Check if there's a pending enrollment name
                if (has_pending && enrolled_id > 0 && m_face_db_reader)
                {
                    const char *pending = pending_name.c_str();
                    ESP_LOGI(TAG, "Applying pending name '%s' to enrolled face ID %d", pending, enrolled_id);
                    esp_err_t ret = m_face_db_reader->set_name(enrolled_id, pending);
                    if (ret == ESP_OK)
                    {
                        ESP_LOGI(TAG, "Successfully named enrolled face ID %d as '%s'", enrolled_id, pending);
                        if (m_uart)
                        {
                            char success_msg[128];
                            snprintf(success_msg, sizeof(success_msg),
                                    "Face ID %d enrolled and named '%s'", enrolled_id, pending);
                            m_uart->send_status("ok", success_msg);

                            // Send face_enrolled event to trigger camera stop on LCD
                            cJSON *enroll_data = cJSON_CreateObject();
                            cJSON_AddNumberToObject(enroll_data, "id", enrolled_id);
                            cJSON_AddStringToObject(enroll_data, "name", pending);
                            cJSON_AddStringToObject(enroll_data, "event", "enrollment_complete");

                            char *json_str = cJSON_PrintUnformatted(enroll_data);
                            if (json_str)
                            {
                                ESP_LOGI(TAG, "Sending enrollment complete event: %s", json_str);
                                m_uart->send_event("face_enrolled", json_str);
                                free(json_str);
                            }
                            cJSON_Delete(enroll_data);
                        }
                    }
                    else
                    {
                        ESP_LOGE(TAG, "Failed to name enrolled face ID %d", enrolled_id);
                        if (m_uart)
                        {
                            m_uart->send_status("error", "Face enrolled but naming failed");
                        }
                    }
                }
                else if (enrolled_id > 0)
                {
                    // No pending name, just send enrollment success
                    ESP_LOGI(TAG, "Face ID %d enrolled (no pending name)", enrolled_id);
                    if (m_uart)
                    {
                        char msg[64];
                        snprintf(msg, sizeof(msg), "Face ID %d enrolled successfully", enrolled_id);
                        m_uart->send_status("ok", msg);

                        // Send face_enrolled event to trigger camera stop on LCD
                        cJSON *enroll_data = cJSON_CreateObject();
                        cJSON_AddNumberToObject(enroll_data, "id", enrolled_id);
                        cJSON_AddStringToObject(enroll_data, "name", "Unknown");
                        cJSON_AddStringToObject(enroll_data, "event", "enrollment_complete");

                        char *json_str = cJSON_PrintUnformatted(enroll_data);
                        if (json_str)
                        {
                            ESP_LOGI(TAG, "Sending enrollment complete event: %s", json_str);
                            m_uart->send_event("face_enrolled", json_str);
                            free(json_str);
                        }
                        cJSON_Delete(enroll_data);
                    }
                }

                return; // Don't process as recognition result
            }

            // ESP-WHO reports every action through this one callback. Only
            // "id: X, sim: Y" (a match) and "who?" (no match) are recognitions;
            // everything else used to fall through to the code below and was
            // sent to the LCD as face_recognized, which logged a fake visitor
            // for every delete and every failed enroll.
            if (result.find("deleted.") != std::string::npos)
            {
                // delete_last_face_and_name() reports the outcome to the LCD
                ESP_LOGI(TAG, "Delete result: %s", result.c_str());
                return;
            }
            if (result.rfind("Failed to", 0) == 0)
            {
                ESP_LOGW(TAG, "Recognition core reported: %s", result.c_str());
                if (result.find("enroll") != std::string::npos)
                {
                    // The enroll attempt is over; its name must not linger
                    std::string unused;
                    take_pending(m_pending_enroll, unused);
                    if (m_uart)
                    {
                        m_uart->send_status("error", "Enrollment failed - try again");
                    }
                }
                // "Failed to delete." is reported by delete_last_face_and_name()
                return;
            }
            if (result != "who?" && result.find("sim:") == std::string::npos)
            {
                ESP_LOGW(TAG, "Ignoring unexpected recognition result: %s", result.c_str());
                return;
            }

            // Send recognition result via UART
            if (m_uart)
            {
                // Parse ESP-WHO result string format: "id: X, sim: Y.YY"
                // Example: "id: 1, sim: 0.72" or "id: unknown, sim: 0.00"

                int id = -1;
                float confidence = 0.0f;
                std::string name = "Unknown";

                // Try to parse ID (handles both "id:" and "id: " formats)
                size_t id_pos = result.find("id:");
                if (id_pos != std::string::npos)
                {
                    // Skip "id:" and any whitespace
                    size_t start_pos = id_pos + 3;
                    while (start_pos < result.length() && result[start_pos] == ' ')
                    {
                        start_pos++;
                    }

                    size_t comma_pos = result.find(",", start_pos);
                    std::string id_str = result.substr(start_pos, comma_pos - start_pos);

                    // Trim trailing whitespace
                    while (!id_str.empty() && id_str.back() == ' ')
                    {
                        id_str.pop_back();
                    }

                    if (id_str != "unknown")
                    {
                        id = std::stoi(id_str);

                        // Get name from database
                        if (m_face_db_reader && id > 0)
                        {
                            name = m_face_db_reader->get_name(id);
                        }
                    }
                }

                // Try to parse confidence/similarity (handles both "sim:" and "similarity:")
                size_t sim_pos = result.find("sim:");
                if (sim_pos == std::string::npos)
                {
                    sim_pos = result.find("similarity:");
                }

                if (sim_pos != std::string::npos)
                {
                    // Find the position after "sim:" or "similarity:"
                    size_t start_pos = sim_pos;
                    if (result.substr(sim_pos, 4) == "sim:")
                    {
                        start_pos = sim_pos + 4;
                    }
                    else if (result.substr(sim_pos, 11) == "similarity:")
                    {
                        start_pos = sim_pos + 11;
                    }

                    // Skip whitespace
                    while (start_pos < result.length() && result[start_pos] == ' ')
                    {
                        start_pos++;
                    }

                    std::string sim_str = result.substr(start_pos);
                    confidence = std::stof(sim_str);
                }

                // Recognize-and-name: only a recognize name may be applied here.
                // Any recognition result uses up the attempt, so the name is
                // cleared even when the face was unknown and nothing is named.
                std::string pending_name;
                const bool has_pending = take_pending(m_pending_recognize, pending_name);
                if (has_pending && id <= 0)
                {
                    ESP_LOGW(TAG, "Face not recognized - pending name '%s' not applied", pending_name.c_str());
                }
                if (has_pending && id > 0 && m_face_db_reader)
                {
                    const char *pending = pending_name.c_str();
                    ESP_LOGI(TAG, "Applying pending name '%s' to recognized face ID %d", pending, id);
                    esp_err_t ret = m_face_db_reader->set_name(id, pending);
                    if (ret == ESP_OK)
                    {
                        name = pending_name; // Update the name to be sent in the response
                        ESP_LOGI(TAG, "Successfully set name for ID %d", id);

                        // Send success message via UART
                        if (m_uart)
                        {
                            char success_msg[128];
                            snprintf(success_msg, sizeof(success_msg),
                                    "Face ID %d recognized and named '%s'", id, pending);
                            m_uart->send_status("ok", success_msg);
                        }
                    }
                    else
                    {
                        ESP_LOGE(TAG, "Failed to set name for ID %d", id);
                        if (m_uart)
                        {
                            m_uart->send_status("error", "Failed to assign name to recognized face");
                        }
                    }
                }

                // Create JSON event
                cJSON *rec_data = cJSON_CreateObject();
                cJSON_AddNumberToObject(rec_data, "id", id);
                cJSON_AddStringToObject(rec_data, "name", name.c_str());
                cJSON_AddNumberToObject(rec_data, "confidence", confidence);

                char *json_str = cJSON_PrintUnformatted(rec_data);
                if (json_str)
                {
                    // Debug: Print what we're sending to master
                    ESP_LOGI(TAG, "Sending to master: ID=%d Name=%s Confidence=%.2f",
                             id, name.c_str(), confidence);
                    ESP_LOGI(TAG, "UART JSON: %s", json_str);

                    m_uart->send_event("face_recognized", json_str);
                    free(json_str);
                }
                cJSON_Delete(rec_data);
            }
        }

        void XiaoRecognitionAppTerm::set_pending(PendingName &slot, const char* name, const char* kind)
        {
            std::lock_guard<std::mutex> lock(m_pending_mutex);
            if (name && name[0] != '\0')
            {
                slot.name = name;
                slot.set_ms = (uint32_t)(esp_timer_get_time() / 1000);
                slot.active = true;
                ESP_LOGI(TAG, "Pending %s name set to: %s", kind, name);
            }
            else
            {
                if (slot.active)
                {
                    ESP_LOGI(TAG, "Pending %s name '%s' cleared", kind, slot.name.c_str());
                }
                slot.name.clear();
                slot.active = false;
            }
        }

        bool XiaoRecognitionAppTerm::take_pending(PendingName &slot, std::string &out)
        {
            std::lock_guard<std::mutex> lock(m_pending_mutex);
            if (!slot.active)
            {
                return false;
            }

            const uint32_t age_ms = (uint32_t)(esp_timer_get_time() / 1000) - slot.set_ms;
            slot.active = false;
            if (age_ms > PENDING_NAME_TTL_MS)
            {
                ESP_LOGW(TAG, "Pending name '%s' expired (%lu ms old) - not applied",
                         slot.name.c_str(), (unsigned long)age_ms);
                slot.name.clear();
                return false;
            }

            out = std::move(slot.name);
            slot.name.clear();
            return true;
        }

        void XiaoRecognitionAppTerm::set_pending_enroll_name(const char* name)
        {
            set_pending(m_pending_enroll, name, "enroll");
        }

        void XiaoRecognitionAppTerm::set_pending_recognize_name(const char* name)
        {
            set_pending(m_pending_recognize, name, "recognize");
        }

        void XiaoRecognitionAppTerm::restore_detection_callback()
        {
            auto detect_task = m_recognition->get_detect_task();
            detect_task->set_detect_result_cb(
                std::bind(&XiaoRecognitionAppTerm::detect_result_cb, this, std::placeholders::_1));
            ESP_LOGI(TAG, "Detection callback restored");
        }

        void XiaoRecognitionAppTerm::reinitialize_recognizer()
        {
            ESP_LOGI(TAG, "Reinitializing recognizer after database reset");

            // Determine database path based on configuration
            char db_path[64];
#if CONFIG_DB_FATFS_FLASH
            snprintf(db_path, sizeof(db_path), "/spiflash/face.db");
#elif CONFIG_DB_SPIFFS
            snprintf(db_path, sizeof(db_path), "%s/face.db", CONFIG_BSP_SPIFFS_MOUNT_POINT);
#else
            snprintf(db_path, sizeof(db_path), "/spiffs/face.db");
#endif

            // Create fresh recognizer instance
            // This will create a new database file on first enrollment
            auto recognizer = new HumanFaceRecognizer(db_path);

            // Set the new recognizer (this replaces the old one)
            m_recognition->set_recognizer(recognizer);

            ESP_LOGI(TAG, "Recognizer reinitialized successfully");
        }

    } // namespace app
} // namespace who