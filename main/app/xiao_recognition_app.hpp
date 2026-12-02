#pragma once
#include "who_recognition_app_base.hpp"
#include "driver/gpio.h"
#include "who_recognition_button.hpp"
#include "uart/uart_comm.hpp"
#include "recognition/face_db_reader.hpp"
#include <atomic>
#include <mutex>
#include <string>

#define LED_PIN GPIO_NUM_21

// Face-detection inferences per second (WhoDetect::set_fps)
#define DETECT_FPS 8

namespace who {
namespace app {

class XiaoRecognitionAppTerm : public WhoRecognitionAppBase {
public:
    XiaoRecognitionAppTerm(frame_cap::WhoFrameCap *frame_cap);
    ~XiaoRecognitionAppTerm();
    bool run() override;

    // Restore detection callback (public wrapper for fixing detection after enroll/recognize)
    void restore_detection_callback();

    // Reinitialize the recognizer (use after database deletion)
    void reinitialize_recognizer();

    // Set UART comm for sending detection events
    void set_uart_comm(uart::UartComm* uart) { m_uart = uart; }

    // Set face DB reader for getting names
    void set_face_db_reader(recognition::FaceDbReader* reader) { m_face_db_reader = reader; }

    // Names waiting to be applied by the next enroll / recognize result. They are
    // kept apart so an enroll name can never be applied to a recognized face
    // (and the reverse). Each is copied, consumed by the first result of its
    // kind, and ignored once older than PENDING_NAME_TTL_MS. Pass nullptr to
    // clear - the plain enroll_face / recognize_face commands do this.
    void set_pending_enroll_name(const char* name);
    void set_pending_recognize_name(const char* name);

    // Number of face-detection inferences run so far. ESP-WHO calls the detect
    // callback once per inference (faces found or not), so the rate of change
    // of this counter is the detection FPS.
    uint32_t get_detect_count() const { return m_detect_count.load(std::memory_order_relaxed); }

protected:
    void recognition_result_cb(const std::string &result);
    void detect_result_cb(const detect::WhoDetect::result_t &result);

private:
    // Enrollment window on the camera is 10 s; allow some slack
    static constexpr uint32_t PENDING_NAME_TTL_MS = 15000;

    struct PendingName {
        std::string name;
        uint32_t set_ms = 0;
        bool active = false;
    };

    void init_led();
    void set_pending(PendingName &slot, const char* name, const char* kind);
    // Returns the pending name (and clears the slot) if one is set and fresh
    bool take_pending(PendingName &slot, std::string &out);

    button::WhoRecognitionButton* m_recognition_button;
    uart::UartComm* m_uart;
    recognition::FaceDbReader* m_face_db_reader;
    std::mutex m_pending_mutex;
    PendingName m_pending_enroll;
    PendingName m_pending_recognize;
    std::atomic<uint32_t> m_detect_count{0};
};

} // namespace app
} // namespace who