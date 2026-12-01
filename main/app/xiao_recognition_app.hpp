#pragma once
#include "who_recognition_app_base.hpp"
#include "driver/gpio.h"
#include "who_recognition_button.hpp"
#include "uart/uart_comm.hpp"
#include "recognition/face_db_reader.hpp"
#include <atomic>

#define LED_PIN GPIO_NUM_21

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

    // Set pending name to apply after next recognition (for recognize-and-name workflow)
    void set_pending_recognition_name(const char* name);

    // Get pending name (for debugging)
    const char* get_pending_recognition_name() const { return m_pending_name; }

    // Number of face-detection inferences run so far. ESP-WHO calls the detect
    // callback once per inference (faces found or not), so the rate of change
    // of this counter is the detection FPS.
    uint32_t get_detect_count() const { return m_detect_count.load(std::memory_order_relaxed); }

protected:
    void recognition_result_cb(const std::string &result);
    void detect_result_cb(const detect::WhoDetect::result_t &result);

private:
    void init_led();
    button::WhoRecognitionButton* m_recognition_button;
    uart::UartComm* m_uart;
    recognition::FaceDbReader* m_face_db_reader;
    const char* m_pending_name;
    std::atomic<uint32_t> m_detect_count{0};
};

} // namespace app
} // namespace who