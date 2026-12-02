#pragma once
#include "esp_camera.h"       // PIXFORMAT_*, pixformat_t
#include "esp_jpeg_enc.h"     // JPEG encoder from esp_new_jpeg
#include "img_converters.h"   // fmt2rgb888
#include "esp_log.h"
#include <cstdint>
#include <cstring>

// Encodes raw camera frames to JPEG. Built to be called once per frame: the
// encoder handle and both working buffers are kept between calls and only
// rebuilt when the frame size or format changes, so a steady stream does no
// per-frame allocation, zero-filling or encoder setup.
class RawJpegEncoder {
public:
    enum class PixelFormat {
        RGB565,
        RGB888,
        GRAYSCALE,
        YUV422,
    };

    explicit RawJpegEncoder(int quality = 80);
    ~RawJpegEncoder();

    RawJpegEncoder(const RawJpegEncoder &) = delete;
    RawJpegEncoder &operator=(const RawJpegEncoder &) = delete;

    // Encode raw frame data to JPEG. Returns true on success; the result is in
    // data()/size() and stays valid until the next encode() call.
    bool encode(const uint8_t *src, size_t src_len, int width, int height, PixelFormat fmt);

    const uint8_t* data() const { return out_buf_; }
    size_t size() const { return out_size_; }

private:
    int quality_;
    static constexpr const char *TAG = "RawJpegEncoder";

    // Encoder handle, valid for the size/format it was opened with
    jpeg_enc_handle_t encoder_handle_ = nullptr;
    int enc_width_ = 0;
    int enc_height_ = 0;
    jpeg_pixel_format_t enc_src_type_ = JPEG_PIXEL_FORMAT_RGB888;

    // RGB565 -> RGB888 conversion buffer (the encoder cannot take RGB565)
    uint8_t *rgb888_buf_ = nullptr;
    size_t rgb888_cap_ = 0;

    // JPEG output
    uint8_t *out_buf_ = nullptr;
    size_t out_cap_ = 0;
    size_t out_size_ = 0;

    jpeg_pixel_format_t toJpegPixFormat(PixelFormat fmt) const;
    bool ensureEncoder(int width, int height, jpeg_pixel_format_t src_type);
    void closeEncoder();
    static bool ensureBuffer(uint8_t *&buf, size_t &cap, size_t need);
};
