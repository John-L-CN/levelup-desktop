#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace levelup::video {

/// H.264 stateless V4L2 hardware decoder backed by GStreamer
/// (`v4l2slh264dec`), loaded dynamically so builds without GStreamer headers or
/// libraries still compile and fall back to FFmpeg software decode.
///
/// Target: Rockchip RK3326 / R36S mainline `hantro-vpu` on /dev/video1, whose
/// OUTPUT format is H.264 parsed slice data (S264) and CAPTURE format NV12.
/// Returns tightly packed NV12 (I420 Y plane followed by interleaved UV plane).
class GstH264Decoder {
  public:
    enum class PullResult {
        GotFrame,
        Empty,
        Error,
    };

    GstH264Decoder();
    ~GstH264Decoder();
    GstH264Decoder(const GstH264Decoder&) = delete;
    GstH264Decoder& operator=(const GstH264Decoder&) = delete;

    bool open(int width, int height, std::string* errOut = nullptr);
    void close();
    bool isOpen() const;

    bool pushAccessUnit(const uint8_t* annexb, size_t len, std::string* errOut = nullptr);

    PullResult pullFrame(int& width,
                         int& height,
                         std::vector<uint8_t>& nv12,
                         uint64_t timeoutMs = 0,
                         std::string* errOut = nullptr);

    /// Logs whether the GStreamer core plus `v4l2slh264dec` plugin are usable.
    /// Does not open a device.
    static bool probeAvailability(std::string* errOut = nullptr);

  private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace levelup::video
