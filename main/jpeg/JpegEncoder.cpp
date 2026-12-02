#include "JpegEncoder.hpp"
#include "esp_heap_caps.h"
#include <cstdlib>

RawJpegEncoder::RawJpegEncoder(int quality) : quality_(quality)
{
    ESP_LOGI(TAG, "JPEG encoder ready (quality=%d)", quality);
}

RawJpegEncoder::~RawJpegEncoder()
{
    closeEncoder();
    free(rgb888_buf_);
    free(out_buf_);
}

jpeg_pixel_format_t RawJpegEncoder::toJpegPixFormat(PixelFormat fmt) const
{
    switch (fmt) {
        case PixelFormat::RGB888:    return JPEG_PIXEL_FORMAT_RGB888;
        case PixelFormat::GRAYSCALE: return JPEG_PIXEL_FORMAT_GRAY;
        case PixelFormat::YUV422:    return JPEG_PIXEL_FORMAT_YCbYCr;
        // RGB565 is converted to RGB888 before it gets here: esp_new_jpeg
        // 0.6.x supports RGB565 for decoding only.
        default:                     return JPEG_PIXEL_FORMAT_RGB888;
    }
}

// Grows buf to at least `need` bytes. Prefers PSRAM (these buffers are large),
// falls back to any 8-bit memory. Never zero-fills.
bool RawJpegEncoder::ensureBuffer(uint8_t *&buf, size_t &cap, size_t need)
{
    if (cap >= need && buf != nullptr) {
        return true;
    }

    free(buf);
    buf = static_cast<uint8_t *>(heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (buf == nullptr) {
        buf = static_cast<uint8_t *>(malloc(need));
    }
    cap = buf ? need : 0;
    return buf != nullptr;
}

void RawJpegEncoder::closeEncoder()
{
    if (encoder_handle_ != nullptr) {
        jpeg_enc_close(encoder_handle_);
        encoder_handle_ = nullptr;
    }
}

bool RawJpegEncoder::ensureEncoder(int width, int height, jpeg_pixel_format_t src_type)
{
    if (encoder_handle_ != nullptr && width == enc_width_ && height == enc_height_ &&
        src_type == enc_src_type_) {
        return true;
    }

    closeEncoder();

    jpeg_enc_config_t enc_config = DEFAULT_JPEG_ENC_CONFIG();
    enc_config.width = width;
    enc_config.height = height;
    enc_config.src_type = src_type;
    enc_config.subsampling = (src_type == JPEG_PIXEL_FORMAT_GRAY) ? JPEG_SUBSAMPLE_GRAY : JPEG_SUBSAMPLE_420;
    enc_config.quality = quality_;
    enc_config.rotate = JPEG_ROTATE_0D;
    enc_config.task_enable = false;

    jpeg_error_t ret = jpeg_enc_open(&enc_config, &encoder_handle_);
    if (ret != JPEG_ERR_OK) {
        ESP_LOGE(TAG, "Failed to open JPEG encoder: %d", ret);
        encoder_handle_ = nullptr;
        return false;
    }

    enc_width_ = width;
    enc_height_ = height;
    enc_src_type_ = src_type;
    ESP_LOGI(TAG, "JPEG encoder opened for %dx%d (src type %d)", width, height, (int)src_type);
    return true;
}

bool RawJpegEncoder::encode(const uint8_t *src, size_t src_len, int width, int height, PixelFormat fmt)
{
    out_size_ = 0;
    if (!src || width <= 0 || height <= 0) {
        return false;
    }

    const size_t pixels = static_cast<size_t>(width) * height;

    // RGB565 -> RGB888 into the reusable buffer
    if (fmt == PixelFormat::RGB565) {
        if (!ensureBuffer(rgb888_buf_, rgb888_cap_, pixels * 3)) {
            ESP_LOGE(TAG, "Failed to allocate RGB888 buffer (%u bytes)", (unsigned)(pixels * 3));
            return false;
        }
        if (!fmt2rgb888(const_cast<uint8_t *>(src), src_len, PIXFORMAT_RGB565, rgb888_buf_)) {
            ESP_LOGE(TAG, "RGB565->RGB888 conversion failed");
            return false;
        }
        src = rgb888_buf_;
        src_len = pixels * 3;
        fmt = PixelFormat::RGB888;
    }

    if (!ensureEncoder(width, height, toJpegPixFormat(fmt))) {
        return false;
    }

    // A JPEG at these quality settings is far smaller than 2 bytes/pixel
    const size_t max_output_size = pixels * 2;
    if (!ensureBuffer(out_buf_, out_cap_, max_output_size)) {
        ESP_LOGE(TAG, "Failed to allocate JPEG output buffer (%u bytes)", (unsigned)max_output_size);
        return false;
    }

    int output_size = 0;
    jpeg_error_t ret = jpeg_enc_process(encoder_handle_, src, src_len, out_buf_,
                                        static_cast<int>(out_cap_), &output_size);
    if (ret != JPEG_ERR_OK || output_size <= 0) {
        ESP_LOGE(TAG, "JPEG encode failed: %d", ret);
        // Reopen next time in case the handle is left in a bad state
        closeEncoder();
        return false;
    }

    out_size_ = static_cast<size_t>(output_size);
    return true;
}
