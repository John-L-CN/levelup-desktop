#pragma once

#include "levelup/h264_depacketizer.hpp"
#include "levelup/h265_depacketizer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace levelup::video {

/// Payload codec of an RTP video track. The cloud picks H.264 or HEVC from the
/// clientSupportHevc capability report, so the receive path must follow it.
enum class VideoCodec {
    H264 = 0,
    H265 = 1,
};

enum class LinuxDecoderKind {
    NamedWrapper,
    HwDevice,
    /// GStreamer `v4l2slh264dec` stateless V4L2 decoder (R36S / Hantro).
    GStreamerH264,
    Software,
};

enum class LinuxHwApi {
    None,
    Vaapi,
    Cuda,
    Vdpau,
};

struct LinuxDecoderCandidate {
    LinuxDecoderKind kind = LinuxDecoderKind::Software;
    std::string codecName;
    LinuxHwApi hwApi = LinuxHwApi::None;
    std::string label;
};

struct LinuxDecoderProbeOptions {
    bool isH265 = false;
    bool isArm = false;
    bool hwDecodeEnabled = true;
    bool hasTegraNvdecNode = false;
    /// True when a V4L2 video node exists on a non-Tegra ARM device (e.g. R36S
    /// Hantro /dev/video1); enables the GStreamer stateless H.264 candidate.
    bool hasV4l2StatelessH264 = false;
    std::string forcedDecoder;
    int v4l2Override = -1; // -1=auto, 0=off, 1=on
};

/// Builds the ordered Linux FFmpeg decoder fallback chain (vendor wrappers ->
/// VAAPI/CUDA/VDPAU -> mainline v4l2m2m when appropriate -> multi-threaded SW).
std::vector<LinuxDecoderCandidate> buildLinuxDecoderCandidates(const LinuxDecoderProbeOptions& opt);

struct CroppedUvResult {
    float uvData[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float srcOffsetX = 0.0f;
    float srcOffsetY = 0.0f;
    float srcWidth = 0.0f;
    float srcHeight = 0.0f;
};

/// Computes visible cropped region & UV transform matching texture_fsh.glsl:
///   uv = (vTextureCoord - uv_data.xy) * uv_data.zw
CroppedUvResult computeCroppedUvTransform(int codedWidth,
                                          int codedHeight,
                                          int cropLeft,
                                          int cropRight,
                                          int cropTop,
                                          int cropBottom,
                                          int screenWidth,
                                          int screenHeight);

struct PipelineStatsSnapshot {
    uint64_t rtpPackets = 0;
    uint64_t rtpOutOfOrder = 0;
    uint64_t rtpGaps = 0;
    uint64_t framesDepacked = 0;
    uint64_t lostFrames = 0;
    uint64_t skippedFrames = 0;
    uint64_t fedFrames = 0;
    uint64_t decodedFrames = 0;
    uint64_t noOutputFrames = 0;
    uint64_t decodeErrors = 0;
    uint64_t decoderResets = 0;
    uint64_t keyRequests = 0;
    uint64_t queueFullDrops = 0;
    uint32_t decodeTimeUs = 0;
    uint32_t decodeQueueWaitUs = 0;
    uint32_t renderQueueWaitUs = 0;
    uint32_t renderQueueSize = 0;
    int width = 0;
    int height = 0;
    bool needKey = false;
    /// Android only: decoded frames go straight into the platform surface
    /// (MediaCodec zero-copy), so the GL uploader must not draw them.
    bool androidSurfaceDirect = false;
    bool hardwareDecode = false;
    std::string decoderLabel;
};

class VideoPipeline {
  public:
    using KeyFrameRequestCallback = std::function<void()>;
    using NackRequestCallback = std::function<void(const std::vector<uint16_t>& missingSeqs)>;
    using FirstFrameCallback = std::function<void()>;
    using BeforeCodecCloseCallback = std::function<void()>;

    VideoPipeline();
    ~VideoPipeline();

    VideoPipeline(const VideoPipeline&) = delete;
    VideoPipeline& operator=(const VideoPipeline&) = delete;

    void setKeyFrameRequester(KeyFrameRequestCallback cb);
    void setNackRequester(NackRequestCallback cb);
    void setFirstFrameCallback(FirstFrameCallback cb);
    void setBeforeCodecCloseCallback(BeforeCodecCloseCallback cb);

    void start(int initialWidth = 1280,
               int initialHeight = 720,
               int targetFps = 60,
               bool lowLatencyMode = true);
    void stop();
    void setLowLatencyMode(bool enabled);

    void pushRtp(uint16_t seq, uint8_t pt, const uint8_t* payload, size_t len, bool marker, uint32_t ts);
    void onTransportLoss(int64_t lossDelta);
    void requestRecoveryKeyFrame(const std::string& reason);
    void setPaused(bool paused);
    bool isPaused() const { return m_paused.load(std::memory_order_relaxed); }

    /// Selects the RTP depacketizer + decoder family. Defaults to H.264.
    void setCodec(VideoCodec codec);
    [[nodiscard]] VideoCodec codec() const {
        return static_cast<VideoCodec>(m_codec.load(std::memory_order_relaxed));
    }

    /// When enabled, the first usable RTP payload decides the codec (H.265 AP/FU
    /// vs H.264 STAP-A/FU-A) and the choice stays sticky afterwards. Turned on
    /// only when the client reports HEVC support, so a cloud that ignores the
    /// capability report still lands on H.264.
    void setCodecAutoDetect(bool enabled) {
        m_codecAutoDetect.store(enabled, std::memory_order_relaxed);
        m_codecDetectPending.store(enabled, std::memory_order_relaxed);
    }

    PipelineStatsSnapshot stats() const;

  private:
    struct FrameItem {
        std::vector<uint8_t> annexb;
        size_t dataLen = 0;
        bool isKey = false;
        uint32_t pts = 0;
        bool flushBeforeFeed = false;
        int64_t queuedAtUs = 0;
    };

    void onDepacked(DepackedFrame&& frame);
    std::vector<uint8_t> acquireFrameBuffer(size_t minCap = 128 * 1024);
    void recycleFrameBuffer(std::vector<uint8_t>&& buf);
    void triggerKeyFrameRequest();
    void setActiveDecoderInfo(bool hw, std::string label);
    void decodeLoop();
    void watchdogLoop();

    H264Depacketizer m_depack;
    H265Depacketizer m_depack265;
    RtpReorderBuffer m_reorder{RtpReorderBuffer::kDefaultLimit, RtpReorderBuffer::kDefaultWaitMs};
    ReorderCallbacks m_reorderCb;
    mutable std::mutex m_rtpMu;

    SelfHealPolicy m_heal;
    mutable std::mutex m_healMu;

    std::vector<uint8_t> m_paramPrefix;

    std::mutex m_queueMu;
    std::condition_variable m_queueCv;
    std::deque<FrameItem> m_frameQueue;
    std::vector<std::vector<uint8_t>> m_frameBufferPool;

    std::mutex m_cbMu;
    KeyFrameRequestCallback m_reqKeyCb;
    NackRequestCallback m_reqNackCb;
    FirstFrameCallback m_firstFrameCb;
    BeforeCodecCloseCallback m_beforeCodecCloseCb;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_firstFrameFired{false};
    std::thread m_decodeThread;
    std::thread m_watchdogThread;
    std::mutex m_wdMu;
    std::condition_variable m_wdCv;

    // Stats
    std::atomic<uint64_t> m_framesDepacked{0};
    std::atomic<uint64_t> m_lostFrames{0};
    std::atomic<uint64_t> m_skippedFrames{0};
    std::atomic<uint64_t> m_fedFrames{0};
    std::atomic<uint64_t> m_decodedFrames{0};
    std::atomic<uint64_t> m_noOutputFrames{0};
    std::atomic<uint64_t> m_decodeErrors{0};
    std::atomic<uint64_t> m_decoderResets{0};
    std::atomic<uint64_t> m_keyRequests{0};
    std::atomic<uint64_t> m_queueFullDrops{0};
    std::atomic<uint32_t> m_decodeTimeUs{0};
    std::atomic<uint32_t> m_decodeQueueWaitUs{0};
    std::atomic<int> m_width{0};
    std::atomic<int> m_height{0};
    /// Android: MediaCodec renders into the platform surface, no CPU frames.
    std::atomic<bool> m_androidSurfaceDirect{false};
    std::atomic<bool> m_androidReopenHw{false};
    mutable std::mutex m_decInfoMu;
    bool m_hardwareDecode = false;
    std::string m_decoderLabel;
    /// RTP video codec (VideoCodec) and its auto-detect state.
    std::atomic<int> m_codec{0};
    std::atomic<bool> m_codecAutoDetect{false};
    std::atomic<bool> m_codecDetectPending{false};
};

} // namespace levelup::video
