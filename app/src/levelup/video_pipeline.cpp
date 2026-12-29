#include "levelup/video_pipeline.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/log.hpp"

#if !defined(LEVELUP_HOST_TEST)
#include "Settings.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#if !defined(LEVELUP_HOST_TEST)
#if defined(__SWITCH__)
#include <switch.h>
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#if defined(PLATFORM_ANDROID)
#include <libavcodec/jni.h>
#include <libavutil/mem.h>
#endif
}
#if defined(PLATFORM_ANDROID)
#include <SDL3/SDL.h>
#include <jni.h>
#include <mutex>
#endif
#include "AVFrameHolder.hpp"
#if !defined(__SWITCH__)
#include "FFmpegVideoDecoderPlatformHelpers.hpp"
#if !defined(LEVELUP_HOST_TEST) && defined(PLATFORM_DESKTOP) && defined(__linux__)
#include <unistd.h>
#include "gst_h264_decoder.hpp"
#include "FFmpegVideoDecoderLinuxHelpers.hpp"
#endif
#endif
#endif

#if !defined(LEVELUP_HOST_TEST)
namespace {

int softwareDecodeThreadCount() {
    return std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency()), 2, 4);
}

bool envHwDecodeEnabled() {
    const char* env = std::getenv("LEVELUP_HW_DECODE");
    if (env != nullptr && env[0] != '\0') {
        const char c = env[0];
        return !(c == '0' || c == 'n' || c == 'N' || c == 'f' || c == 'F');
    }
    return true;
}

} // namespace
#endif

#if !defined(LEVELUP_HOST_TEST) && defined(PLATFORM_ANDROID)
namespace {

void ensureAndroidFFmpegJavaVm() {
    static std::once_flag s_once;
    std::call_once(s_once, []() {
        if (av_jni_get_java_vm(nullptr) != nullptr) {
            return;
        }
        if (auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())) {
            JavaVM* vm = nullptr;
            if (env->GetJavaVM(&vm) == JNI_OK && vm != nullptr) {
                av_jni_set_java_vm(vm, nullptr);
            }
        }
    });
}

std::vector<uint8_t> extractAnnexBH264ParamSets(const uint8_t* data, size_t len) {
    std::vector<uint8_t> extradata;
    levelup::video::forEachAnnexBNalu(
        data, len, [&](uint8_t nalType, const uint8_t* nalu, size_t naluLen) {
            if ((nalType == 7 || nalType == 8) && naluLen > 0) {
                static constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};
                extradata.insert(extradata.end(), kStartCode, kStartCode + 4);
                extradata.insert(extradata.end(), nalu, nalu + naluLen);
            }
            return true;
        });
    return extradata;
}

/// H.265 counterpart: VPS(32) / SPS(33) / PPS(34) in Annex-B, used as
/// MediaCodec extradata for hevc_mediacodec.
std::vector<uint8_t> extractAnnexBH265ParamSets(const uint8_t* data, size_t len) {
    std::vector<uint8_t> extradata;
    levelup::video::forEachH265AnnexBNalu(
        data, len, [&](uint8_t nalType, const uint8_t* nalu, size_t naluLen) {
            if ((nalType == 32 || nalType == 33 || nalType == 34) && naluLen > 0) {
                static constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};
                extradata.insert(extradata.end(), kStartCode, kStartCode + 4);
                extradata.insert(extradata.end(), nalu, nalu + naluLen);
            }
            return true;
        });
    return extradata;
}

bool shouldUseAndroidMediaCodec() {    const char* env = std::getenv("LEVELUP_ANDROID_MEDIACODEC");
    if (env != nullptr && env[0] != '\0') {
        const char c = env[0];
        return !(c == '0' || c == 'n' || c == 'N' || c == 'f' || c == 'F');
    }
    return true;
}

// MediaCodec can either hand decoded NV12 back through a ByteBuffer (CPU copy,
// then a GL upload) or render straight into the SurfaceView below the GL layer
// (zero-copy). The surface path removes the per-frame memcpy that punishes 4K /
// high-bitrate streams on TV boxes, but it changes how the picture is composed
// on screen, so it is opt-in until it has been validated on the target device.
//
//   LEVELUP_ANDROID_SURFACE=1    force the surface path on
//   LEVELUP_ANDROID_SURFACE=0    force the ByteBuffer path on
// otherwise the persisted setting (android_surface_direct, default on) decides.
bool shouldUseAndroidSurface() {
    const char* env = std::getenv("LEVELUP_ANDROID_SURFACE");
    if (env != nullptr && env[0] != '\0') {
        const char c = env[0];
        return !(c == '0' || c == 'n' || c == 'N' || c == 'f' || c == 'F');
    }
    return Settings::instance().use_android_surface();
}

} // namespace
#endif

#if !defined(LEVELUP_HOST_TEST) && defined(PLATFORM_DESKTOP) && defined(__linux__)
namespace {

std::string linuxForcedDecoderEnv(bool wantHevc) {
    if (wantHevc) {
        const char* forcedHevc = std::getenv("LEVELUP_HEVC_DECODER");
        if (forcedHevc != nullptr && forcedHevc[0] != '\0') {
            return forcedHevc;
        }
        // Keep the legacy override usable for HEVC too, so one knob can pin any
        // vendor wrapper (hevc_rkmpp, hevc_nvv4l2dec, hevc_v4l2m2m, ...).
        const char* legacy = std::getenv("LEVELUP_H264_DECODER");
        if (legacy != nullptr && legacy[0] != '\0' && std::strstr(legacy, "hevc") != nullptr) {
            return legacy;
        }
        return {};
    }
    const char* forced = std::getenv("LEVELUP_H264_DECODER");
    if (forced != nullptr && forced[0] != '\0') {
        return forced;
    }
    return {};
}

int linuxV4l2OverrideEnv() {
    const char* optOut = std::getenv("LEVELUP_H264_V4L2M2M");
    if (optOut == nullptr || optOut[0] == '\0') {
        return -1;
    }
    const char c = optOut[0];
    return (c == '0' || c == 'n' || c == 'N' || c == 'f' || c == 'F') ? 0 : 1;
}

AVHWDeviceType mapLinuxHwApi(levelup::video::LinuxHwApi api) {
    switch (api) {
    case levelup::video::LinuxHwApi::Vaapi:
        return AV_HWDEVICE_TYPE_VAAPI;
    case levelup::video::LinuxHwApi::Cuda:
        return AV_HWDEVICE_TYPE_CUDA;
    case levelup::video::LinuxHwApi::Vdpau:
        return AV_HWDEVICE_TYPE_VDPAU;
    default:
        return AV_HWDEVICE_TYPE_NONE;
    }
}

AVPixelFormat selectLinuxNamedWrapperFormat(AVCodecContext* ctx, const AVPixelFormat* formats) {
    if (formats == nullptr) {
        return AV_PIX_FMT_NONE;
    }
    for (const AVPixelFormat* p = formats; *p != AV_PIX_FMT_NONE; ++p) {
        if (*p == AV_PIX_FMT_NV12) {
            return *p;
        }
    }
    for (const AVPixelFormat* p = formats; *p != AV_PIX_FMT_NONE; ++p) {
        if (*p == AV_PIX_FMT_YUV420P) {
            return *p;
        }
    }
    for (const AVPixelFormat* p = formats; *p != AV_PIX_FMT_NONE; ++p) {
        const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(*p);
        if (desc != nullptr && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) == 0) {
            return *p;
        }
    }
    return avcodec_default_get_format(ctx, formats);
}

} // namespace
#endif

namespace levelup::video {

std::vector<LinuxDecoderCandidate> buildLinuxDecoderCandidates(const LinuxDecoderProbeOptions& opt) {
    std::vector<LinuxDecoderCandidate> out;
    auto pushNamed = [&](const std::string& name, const std::string& label) {
        if (name.empty()) {
            return;
        }
        for (const auto& existing : out) {
            if (existing.kind == LinuxDecoderKind::NamedWrapper && existing.codecName == name) {
                return;
            }
        }
        out.push_back(LinuxDecoderCandidate{LinuxDecoderKind::NamedWrapper, name, LinuxHwApi::None, label});
    };
    auto pushHwDevice = [&](LinuxHwApi api, const std::string& label) {
        out.push_back(LinuxDecoderCandidate{LinuxDecoderKind::HwDevice, "", api, label});
    };
    auto hasGst = [&]() {
        for (const auto& existing : out) {
            if (existing.kind == LinuxDecoderKind::GStreamerH264) {
                return true;
            }
        }
        return false;
    };
    auto pushGst = [&]() {
        if (opt.isH265 || hasGst()) {
            return;
        }
        // Input format is stateless H.264 slice data (S264), not a full
        // byte-stream; only GStreamer's v4l2slh264dec handles it here.
        out.push_back(LinuxDecoderCandidate{
            LinuxDecoderKind::GStreamerH264, "v4l2slh264dec", LinuxHwApi::None, "V4L2SL"});
    };

    std::string forcedLower;
    for (char c : opt.forcedDecoder) {
        forcedLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (!forcedLower.empty()) {
        if (forcedLower == "software" || forcedLower == "sw" || forcedLower == "ffmpeg") {
            out.push_back(LinuxDecoderCandidate{LinuxDecoderKind::Software, "", LinuxHwApi::None, "SW"});
            return out;
        }
        if (forcedLower == "v4l2sl" || forcedLower == "v4l2slh264dec" || forcedLower == "gstreamer" ||
            forcedLower == "gst") {
            pushGst();
        } else if (forcedLower != "auto" && forcedLower != "hardware") {
            pushNamed(opt.forcedDecoder, opt.forcedDecoder);
        }
    }

    if (opt.hwDecodeEnabled) {
        if (opt.isArm && !opt.isH265 && opt.hasV4l2StatelessH264) {
            // Prefer the stateless GStreamer path on devices like the R36S
            // before trying FFmpeg wrappers that cannot open this node.
            pushGst();
        }
        if (opt.isArm) {
            if (opt.isH265) {
                pushNamed("hevc_nvv4l2dec", "NVV4L2");
                pushNamed("hevc_nvv4l2", "NVV4L2");
                pushNamed("hevc_nvmpi", "NVMPI");
                pushNamed("hevc_rkmpp", "RKMPP");
            } else {
                pushNamed("h264_nvv4l2dec", "NVV4L2");
                pushNamed("h264_nvv4l2", "NVV4L2");
                pushNamed("h264_nvmpi", "NVMPI");
                pushNamed("h264_rkmpp", "RKMPP");
            }
        }

        pushHwDevice(LinuxHwApi::Vaapi, "VAAPI");
        pushHwDevice(LinuxHwApi::Cuda, "CUDA");
        pushHwDevice(LinuxHwApi::Vdpau, "VDPAU");

        const bool wantV4l2 =
            (opt.v4l2Override == 1) ||
            (opt.v4l2Override == -1 && opt.isArm && !opt.hasTegraNvdecNode);
        if (wantV4l2) {
            pushNamed(opt.isH265 ? "hevc_v4l2m2m" : "h264_v4l2m2m", "V4L2");
        }
    }

    out.push_back(LinuxDecoderCandidate{LinuxDecoderKind::Software, "", LinuxHwApi::None, "SW"});
    return out;
}

CroppedUvResult computeCroppedUvTransform(int codedWidth,
                                          int codedHeight,
                                          int cropLeft,
                                          int cropRight,
                                          int cropTop,
                                          int cropBottom,
                                          int screenWidth,
                                          int screenHeight) {
    CroppedUvResult res;
    if (codedWidth <= 0 || codedHeight <= 0 || screenWidth <= 0 || screenHeight <= 0) {
        return res;
    }

    int cl = std::max(0, cropLeft);
    int cr = std::max(0, cropRight);
    int ct = std::max(0, cropTop);
    int cb = std::max(0, cropBottom);
    int visW = codedWidth - cl - cr;
    int visH = codedHeight - ct - cb;
    if (visW <= 0 || visH <= 0) {
        cl = 0;
        ct = 0;
        visW = codedWidth;
        visH = codedHeight;
    }

    // Tegra X1 NVDEC decodes 1080p H.264 to 16-byte aligned 1920x1088 when container omits crop
    if (codedWidth == 1920 && codedHeight == 1088 && ct == 0 && cb == 0) {
        visH = 1080;
    }

    res.srcOffsetX = static_cast<float>(cl);
    res.srcOffsetY = static_cast<float>(ct);
    res.srcWidth = static_cast<float>(visW);
    res.srcHeight = static_cast<float>(visH);

    const float visAspect = static_cast<float>(visH) / static_cast<float>(visW);
    const float screenAspect = static_cast<float>(screenHeight) / static_cast<float>(screenWidth);

    float dstX = 0.0f;
    float dstY = 0.0f;
    float dstW = 1.0f;
    float dstH = 1.0f;
    if (visAspect > screenAspect) {
        dstW = screenAspect / visAspect;
        dstX = 0.5f * (1.0f - dstW);
    } else if (visAspect < screenAspect) {
        dstH = visAspect / screenAspect;
        dstY = 0.5f * (1.0f - dstH);
    }

    // texture_fsh.glsl: uv = (vTextureCoord - uv_data.xy) * uv_data.zw
    res.uvData[2] = (static_cast<float>(visW) / static_cast<float>(codedWidth)) / dstW;
    res.uvData[3] = (static_cast<float>(visH) / static_cast<float>(codedHeight)) / dstH;
    res.uvData[0] = dstX - (static_cast<float>(cl) / static_cast<float>(codedWidth)) / res.uvData[2];
    res.uvData[1] = dstY - (static_cast<float>(ct) / static_cast<float>(codedHeight)) / res.uvData[3];
    return res;
}

namespace {

constexpr size_t kMaxEncodedQueue = 64;
constexpr size_t kAvInputPaddingBytes = 64;

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
static_assert(kAvInputPaddingBytes >= AV_INPUT_BUFFER_PADDING_SIZE,
              "kAvInputPaddingBytes must cover AV_INPUT_BUFFER_PADDING_SIZE");
#endif

int64_t steadyMicrosNow() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
void configureDecodeThreadScheduling() {
    s32 preferredCore = -1;
    u64 affinityMask = 0;
    s32 targetCore = -1;
    if (R_SUCCEEDED(svcGetThreadCoreMask(&preferredCore, &affinityMask, CUR_THREAD_HANDLE))) {
        int ordinal = 2; // Prefer Core 2 (isolate from UI/deko3d on Core 0 and 250Hz HID input on Core 1)
        s32 lastAllowed = -1;
        for (s32 core = 0; core < 64; ++core) {
            if ((affinityMask & (1ULL << core)) == 0) {
                continue;
            }
            lastAllowed = core;
            if (ordinal == 0) {
                targetCore = core;
                break;
            }
            ordinal--;
        }
        if (targetCore < 0) {
            targetCore = lastAllowed;
        }
        if (targetCore >= 0) {
            const Result pinRc = svcSetThreadCoreMask(
                CUR_THREAD_HANDLE, targetCore, static_cast<u32>(1ULL << targetCore));
            if (R_FAILED(pinRc)) {
                svcSetThreadCoreMask(CUR_THREAD_HANDLE, targetCore, static_cast<u32>(affinityMask));
            }
        }
    }
    const Result prioRc = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x24);
    logInfo("[Video] decode thread scheduled: core=" + std::to_string(targetCore) +
            " prio=0x24 rc=0x" + std::to_string(static_cast<unsigned>(prioRc)));
}
#endif

} // namespace

VideoPipeline::VideoPipeline() {
    m_reorderCb.deliver = [this](const uint8_t* pl,
                                 size_t plen,
                                 bool m,
                                 uint32_t rts,
                                 uint16_t rseq,
                                 uint8_t) {
        if (codec() == VideoCodec::H265) {
            m_depack265.push(pl, plen, m, rts, rseq, [this](DepackedFrame&& df) {
                onDepacked(std::move(df));
            });
        } else {
            m_depack.pushUnlocked(pl, plen, m, rts, rseq, [this](DepackedFrame&& df) {
                onDepacked(std::move(df));
            });
        }
    };
    m_reorderCb.onGap = [this](const std::string& reason, uint16_t) {
        m_depack.markLossUnlocked();
        m_depack265.markLoss();
        requestRecoveryKeyFrame(reason);
    };
    m_reorderCb.onNackNeeded = [this](const std::vector<uint16_t>& missingSeqs) {
        NackRequestCallback cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_reqNackCb;
        }
        if (cb) {
            cb(missingSeqs);
        }
    };
}

VideoPipeline::~VideoPipeline() {
    stop();
}

void VideoPipeline::setKeyFrameRequester(KeyFrameRequestCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_reqKeyCb = std::move(cb);
}

void VideoPipeline::setNackRequester(NackRequestCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_reqNackCb = std::move(cb);
}

void VideoPipeline::setFirstFrameCallback(FirstFrameCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_firstFrameCb = std::move(cb);
}

void VideoPipeline::setBeforeCodecCloseCallback(BeforeCodecCloseCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_beforeCodecCloseCb = std::move(cb);
}

void VideoPipeline::start(int initialWidth, int initialHeight, int targetFps, bool lowLatencyMode) {
    stop();

    m_width.store(initialWidth);
    m_height.store(initialHeight);
    m_firstFrameFired.store(false);
    m_depack.reset();
    m_depack265.reset();
    {
        std::lock_guard lock(m_rtpMu);
        m_reorder.reset();
        m_paramPrefix.clear();
    }
    {
        std::lock_guard lock(m_healMu);
        m_heal.reset();
    }
    {
        std::lock_guard lock(m_queueMu);
        m_frameQueue.clear();
    }

    m_framesDepacked.store(0);
    m_lostFrames.store(0);
    m_skippedFrames.store(0);
    m_fedFrames.store(0);
    m_decodedFrames.store(0);
    m_noOutputFrames.store(0);
    m_decodeErrors.store(0);
    m_decoderResets.store(0);
    m_keyRequests.store(0);
    m_queueFullDrops.store(0);
    m_decodeTimeUs.store(0);
    m_androidSurfaceDirect.store(false, std::memory_order_relaxed);
    m_androidReopenHw.store(false, std::memory_order_relaxed);
    setActiveDecoderInfo(false, "");

#if !defined(LEVELUP_HOST_TEST)
    const int fps = targetFps > 0 ? targetFps : 60;
#if defined(PLATFORM_ANDROID)
    if (shouldUseAndroidSurface()) {
        Settings::instance().set_frames_queue_size(1);
        AVFrameHolder::instance().prepare(fps, true, 3, lowLatencyMode, lowLatencyMode ? 1 : 2);
    } else if (lowLatencyMode) {
        Settings::instance().set_frames_queue_size(1);
        AVFrameHolder::instance().prepare(fps, true, 4, true, 1);
    } else {
        Settings::instance().set_frames_queue_size(2);
        AVFrameHolder::instance().prepare(fps, true, 6, false, 2);
    }
#else
    if (lowLatencyMode) {
        Settings::instance().set_frames_queue_size(1);
        AVFrameHolder::instance().prepare(fps, true, 4, true, 1);
    } else {
        Settings::instance().set_frames_queue_size(2);
        AVFrameHolder::instance().prepare(fps, true, 6, false, 2);
    }
#endif
#else
    (void)targetFps;
    (void)lowLatencyMode;
#endif

    m_paused.store(false, std::memory_order_relaxed);
    m_running.store(true);
    m_decodeThread = std::thread([this]() { decodeLoop(); });
    m_watchdogThread = std::thread([this]() { watchdogLoop(); });
}

void VideoPipeline::setLowLatencyMode(bool enabled) {
#if !defined(LEVELUP_HOST_TEST)
    AVFrameHolder::instance().setLowLatencyMode(enabled);
    logInfo("[Video] low-latency render queue = " + std::string(enabled ? "on" : "off"));
#else
    (void)enabled;
#endif
}

void VideoPipeline::stop() {
    m_running.store(false);
    m_paused.store(false, std::memory_order_relaxed);
    m_queueCv.notify_all();
    m_wdCv.notify_all();
    if (m_decodeThread.joinable()) {
        m_decodeThread.join();
    }
    if (m_watchdogThread.joinable()) {
        m_watchdogThread.join();
    }
    {
        std::lock_guard lock(m_queueMu);
        m_frameQueue.clear();
        m_frameBufferPool.clear();
    }
#if !defined(LEVELUP_HOST_TEST)
    AVFrameHolder::instance().cleanup();
#endif
}

void VideoPipeline::triggerKeyFrameRequest() {
    m_keyRequests.fetch_add(1);
    KeyFrameRequestCallback cb;
    {
        std::lock_guard lock(m_cbMu);
        cb = m_reqKeyCb;
    }
    if (cb) {
        cb();
    }
}

void VideoPipeline::requestRecoveryKeyFrame(const std::string& reason) {
    bool entered = false;
    {
        std::lock_guard lock(m_healMu);
        entered = m_heal.enterNeedKey(unixMillisNow());
    }
    if (entered) {
        logWarn("[Video] reference broken (" + reason + "): stopping P-frames until next IDR");
    }
    triggerKeyFrameRequest();
}

void VideoPipeline::setPaused(bool paused) {
    const bool prev = m_paused.exchange(paused, std::memory_order_relaxed);
    if (prev == paused) {
        return;
    }
    if (paused) {
        {
            std::lock_guard lock(m_queueMu);
            m_frameQueue.clear();
        }
#if defined(PLATFORM_ANDROID)
        if (m_androidSurfaceDirect.load(std::memory_order_relaxed)) {
            m_androidReopenHw.store(true, std::memory_order_relaxed);
            m_queueCv.notify_all();
        }
#endif
        logInfo("[Video] background power-save: decoding paused");
    } else {
        {
            std::lock_guard lock(m_rtpMu);
            m_depack.reset();
            m_depack265.reset();
            m_reorder.reset();
            m_paramPrefix.clear();
        }
        {
            std::lock_guard lock(m_queueMu);
            m_frameQueue.clear();
        }
        logInfo("[Video] background power-save: decoding resumed (requesting IDR)");
        requestRecoveryKeyFrame("resume from background");
    }
}

void VideoPipeline::onTransportLoss(int64_t lossDelta) {
    if (m_paused.load(std::memory_order_relaxed)) {
        return;
    }
    bool shouldRequest = false;
    {
        std::lock_guard lock(m_healMu);
        shouldRequest = m_heal.onTransportLoss(lossDelta, unixMillisNow());
    }
    if (shouldRequest) {
        logInfo("[Video] silent Layer-1 keyframe request after transport loss (+" +
                std::to_string(lossDelta) + ")");
        triggerKeyFrameRequest();
    }
}

void VideoPipeline::setCodec(VideoCodec codec) {
    m_codec.store(static_cast<int>(codec), std::memory_order_relaxed);
    m_depack.reset();
    m_depack265.reset();
    const char* name = (codec == VideoCodec::H265) ? "H.265" : "H.264";
    if (m_running.load()) {
        logInfo(std::string("[Video] RTP codec set to ") + name);
    }
}

void VideoPipeline::pushRtp(uint16_t seq,
                            uint8_t pt,
                            const uint8_t* payload,
                            size_t len,
                            bool marker,
                            uint32_t ts) {
    if (!m_running.load()) {
        static std::atomic<bool> loggedStopped{false};
        if (!loggedStopped.exchange(true)) {
            logWarn("[Video] pushRtp dropped: m_running=false seq=" + std::to_string(seq));
        }
        return;
    }
    if (m_paused.load(std::memory_order_relaxed)) {
        return;
    }

    // One-shot safety net: the cloud only encodes HEVC when the capability report
    // asked for it, but an older edge may still send H.264. A SPAP-A / FU-A
    // header is unambiguous, so downgrade instead of mis-parsing every packet.
    if (m_codecDetectPending.exchange(false) && payload != nullptr && len >= 2) {
        const uint8_t h264Type = static_cast<uint8_t>(payload[0] & 0x1FU);
        if (codec() == VideoCodec::H265 && (h264Type == 24 || h264Type == 28)) {
            logWarn("[Video] HEVC requested but the track is H.264 (STAP-A/FU-A); staying on H.264");
            setCodec(VideoCodec::H264);
        } else if (codec() == VideoCodec::H265 && h265LooksLikeRtpPayload(payload, len)) {
            logInfo("[Video] H.265 RTP track confirmed (AP/FU layout)");
        }
    }

    const int64_t nowMs = unixMillisNow();
    std::lock_guard lock(m_rtpMu);
    if (m_reorder.packetsReceived() == 0) {
        logInfo("[Video] first pushRtp entering reorder seq=" + std::to_string(seq) +
                " pt=" + std::to_string(pt) + " len=" + std::to_string(len));
    }
    m_reorder.push(seq, pt, payload, len, marker, ts, nowMs, m_reorderCb);
}

std::vector<uint8_t> VideoPipeline::acquireFrameBuffer(size_t minCap) {
    std::vector<uint8_t> buf;
    {
        std::lock_guard lock(m_queueMu);
        if (!m_frameBufferPool.empty()) {
            buf = std::move(m_frameBufferPool.back());
            m_frameBufferPool.pop_back();
        }
    }
    buf.clear();
    if (buf.capacity() < minCap) {
        buf.reserve(minCap);
    }
    return buf;
}

void VideoPipeline::recycleFrameBuffer(std::vector<uint8_t>&& buf) {
    constexpr size_t kMaxPoolBuffers = 8;
    constexpr size_t kMaxRetainedBytes = 1024 * 1024;
    if (buf.capacity() == 0 || buf.capacity() > kMaxRetainedBytes) {
        return;
    }
    buf.clear();
    std::lock_guard lock(m_queueMu);
    if (m_frameBufferPool.size() < kMaxPoolBuffers) {
        m_frameBufferPool.push_back(std::move(buf));
    }
}

void VideoPipeline::onDepacked(DepackedFrame&& df) {
    m_framesDepacked.fetch_add(1);
    // Donate a pooled pre-allocated buffer back to the depacketizer for the next frame.
    m_depack.donateBufferUnlocked(acquireFrameBuffer(128 * 1024));

    if (df.dropped) {
        m_lostFrames.fetch_add(1);
        m_paramPrefix.clear();
        recycleFrameBuffer(std::move(df.annexb));
        requestRecoveryKeyFrame("RTP/FU-A frame dropped");
        return;
    }

    const bool hasVcl = (codec() == VideoCodec::H265)
                            ? h265HasVclNalu(df.annexb.data(), df.annexb.size())
                            : hasVclNalu(df.annexb.data(), df.annexb.size());
    if (!hasVcl) {
        // Standalone SPS/PPS/SEI access unit: prepend to the next VCL frame rather than feeding alone
        recycleFrameBuffer(std::move(m_paramPrefix));
        m_paramPrefix = std::move(df.annexb);
        return;
    }

    std::vector<uint8_t> frameData;
    size_t dataLen = 0;
    if (!m_paramPrefix.empty()) {
        dataLen = m_paramPrefix.size() + df.annexb.size();
        frameData = acquireFrameBuffer(dataLen + kAvInputPaddingBytes);
        frameData.resize(dataLen + kAvInputPaddingBytes);
        std::memcpy(frameData.data(), m_paramPrefix.data(), m_paramPrefix.size());
        std::memcpy(frameData.data() + m_paramPrefix.size(), df.annexb.data(), df.annexb.size());
        std::memset(frameData.data() + dataLen, 0, kAvInputPaddingBytes);
        recycleFrameBuffer(std::move(m_paramPrefix));
        recycleFrameBuffer(std::move(df.annexb));
    } else {
        frameData = std::move(df.annexb);
        dataLen = frameData.size();
        frameData.resize(dataLen + kAvInputPaddingBytes, 0);
    }

    const int64_t nowMs = unixMillisNow();
    bool needKeyNow = false;
    {
        std::lock_guard lock(m_healMu);
        needKeyNow = m_heal.isNeedKey();
    }

    if (needKeyNow && !df.keyframe) {
        m_skippedFrames.fetch_add(1);
        recycleFrameBuffer(std::move(frameData));
        SelfHealPolicy::WatchdogAction act = SelfHealPolicy::WatchdogAction::None;
        {
            std::lock_guard lock(m_healMu);
            act = m_heal.onWatchdogTick(nowMs, nullptr);
        }
        if (act == SelfHealPolicy::WatchdogAction::RequestKeyFrame) {
            triggerKeyFrameRequest();
        }
        return;
    }

    bool flushBeforeFeed = false;
    {
        std::lock_guard lock(m_healMu);
        flushBeforeFeed = m_heal.onQueuedVclFrame(df.keyframe, nowMs);
    }

    const size_t dataLen = frameData.size();
    frameData.resize(dataLen + kAvInputPaddingBytes, 0);

    bool droppedQueueFull = false;
    {
        std::lock_guard qLock(m_queueMu);
        if (flushBeforeFeed) {
            // Recovery IDR: discard stale pre-recovery queued frames so DPB is never poisoned after Flush
            while (!m_frameQueue.empty()) {
                auto stale = std::move(m_frameQueue.front().annexb);
                m_frameQueue.pop_front();
                if (stale.capacity() > 0 && stale.capacity() <= 1024 * 1024 &&
                    m_frameBufferPool.size() < 8) {
                    stale.clear();
                    m_frameBufferPool.push_back(std::move(stale));
                }
            }
        }
        if (m_frameQueue.size() >= kMaxEncodedQueue) {
            droppedQueueFull = true;
        } else {
            m_frameQueue.push_back(FrameItem{
                std::move(frameData),
                dataLen,
                df.keyframe,
                df.pts,
                flushBeforeFeed,
                steadyMicrosNow(),
            });
        }
    }

    if (droppedQueueFull) {
        recycleFrameBuffer(std::move(frameData));
        m_queueFullDrops.fetch_add(1);
        requestRecoveryKeyFrame("decode queue full");
        return;
    }

    if (flushBeforeFeed) {
        logInfo("[Video] recovery IDR queued (" + std::to_string(m_framesDepacked.load()) + " frames)");
    }
    m_queueCv.notify_one();
}

void VideoPipeline::watchdogLoop() {
    int ticks = 0;
    while (m_running.load()) {
        ticks++;
        if (m_paused.load(std::memory_order_relaxed)) {
            std::unique_lock lock(m_wdMu);
            m_wdCv.wait_for(lock, std::chrono::milliseconds(1000),
                            [this]() { return !m_running.load() || !m_paused.load(std::memory_order_relaxed); });
            continue;
        }
        if (!m_firstFrameFired.load() && (ticks % 3) == 0) {
            const auto st = stats();
            logInfo("[Video] waiting first frame: rtp=" + std::to_string(st.rtpPackets) +
                    " gaps=" + std::to_string(st.rtpGaps) +
                    " depacked=" + std::to_string(st.framesDepacked) +
                    " skipped=" + std::to_string(st.skippedFrames) +
                    " fed=" + std::to_string(st.fedFrames) +
                    " decoded=" + std::to_string(st.decodedFrames) +
                    " err=" + std::to_string(st.decodeErrors) +
                    " needKey=" + std::to_string(st.needKey ? 1 : 0));
        }

        std::string reason;
        SelfHealPolicy::WatchdogAction act = SelfHealPolicy::WatchdogAction::None;
        {
            std::lock_guard lock(m_healMu);
            act = m_heal.onWatchdogTick(unixMillisNow(), &reason);
        }
        if (act == SelfHealPolicy::WatchdogAction::RequestKeyFrame) {
            if (!reason.empty()) {
                logInfo("[Video] watchdog " + reason);
            }
            triggerKeyFrameRequest();
        }

        std::unique_lock lock(m_wdMu);
        m_wdCv.wait_for(lock, std::chrono::milliseconds(1000),
                        [this]() { return !m_running.load(); });
    }
}

void VideoPipeline::setActiveDecoderInfo(bool hw, std::string label) {
    std::lock_guard lock(m_decInfoMu);
    m_hardwareDecode = hw;
    m_decoderLabel = std::move(label);
}

PipelineStatsSnapshot VideoPipeline::stats() const {
    PipelineStatsSnapshot snap;
    {
        std::lock_guard lock(m_rtpMu);
        snap.rtpPackets = m_reorder.packetsReceived();
        snap.rtpOutOfOrder = m_reorder.outOfOrderCount();
        snap.rtpGaps = m_reorder.gapCount();
    }
    {
        std::lock_guard lock(m_healMu);
        snap.needKey = m_heal.isNeedKey();
    }
    snap.framesDepacked = m_framesDepacked.load();
    snap.lostFrames = m_lostFrames.load();
    snap.skippedFrames = m_skippedFrames.load();
    snap.fedFrames = m_fedFrames.load();
    snap.decodedFrames = m_decodedFrames.load();
    snap.noOutputFrames = m_noOutputFrames.load();
    snap.decodeErrors = m_decodeErrors.load();
    snap.decoderResets = m_decoderResets.load();
    snap.keyRequests = m_keyRequests.load();
    snap.queueFullDrops = m_queueFullDrops.load();
    snap.decodeTimeUs = m_decodeTimeUs.load(std::memory_order_relaxed);
    snap.decodeQueueWaitUs = m_decodeQueueWaitUs.load(std::memory_order_relaxed);
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST) && defined(BOREALIS_USE_DEKO3D)
    snap.renderQueueWaitUs = AVFrameHolder::instance().getRenderQueueWaitUs();
    snap.renderQueueSize = static_cast<uint32_t>(AVFrameHolder::instance().getFrameQueueSize());
#endif
    snap.width = m_width.load();
    snap.height = m_height.load();
    snap.androidSurfaceDirect = m_androidSurfaceDirect.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(m_decInfoMu);
        snap.hardwareDecode = m_hardwareDecode;
        snap.decoderLabel = m_decoderLabel;
    }
    return snap;
}

void VideoPipeline::decodeLoop() {
#if defined(LEVELUP_HOST_TEST)
    // Host test path: drain queue without FFmpeg
    uint64_t decodeEmaUs = 0;
    uint64_t decQueueWaitEmaUs = 0;
    while (m_running.load()) {
        FrameItem item;
        {
            std::unique_lock lock(m_queueMu);
            m_queueCv.wait(lock, [this]() { return !m_running.load() || !m_frameQueue.empty(); });
            if (!m_running.load()) break;
            item = std::move(m_frameQueue.front());
            m_frameQueue.pop_front();
        }
        if (item.queuedAtUs > 0) {
            const int64_t qWait = steadyMicrosNow() - item.queuedAtUs;
            const uint64_t sampleQ = static_cast<uint64_t>(std::clamp<int64_t>(qWait, 0, 999999));
            decQueueWaitEmaUs =
                (decQueueWaitEmaUs == 0) ? sampleQ : ((decQueueWaitEmaUs * 7ULL + sampleQ) / 8ULL);
            m_decodeQueueWaitUs.store(static_cast<uint32_t>(decQueueWaitEmaUs), std::memory_order_relaxed);
        }
        const auto decodeStart = std::chrono::steady_clock::now();
        m_fedFrames.fetch_add(1);
        m_decodedFrames.fetch_add(1);
        const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - decodeStart).count();
        const uint64_t sampleUs = static_cast<uint64_t>(std::clamp<int64_t>(elapsedUs, 1, 999999));
        decodeEmaUs = (decodeEmaUs == 0) ? sampleUs : ((decodeEmaUs * 7ULL + sampleUs) / 8ULL);
        m_decodeTimeUs.store(static_cast<uint32_t>(decodeEmaUs), std::memory_order_relaxed);
        if (!m_firstFrameFired.exchange(true)) {
            FirstFrameCallback cb;
            {
                std::lock_guard lock(m_cbMu);
                cb = m_firstFrameCb;
            }
            if (cb) cb();
        }
        recycleFrameBuffer(std::move(item.annexb));
    }
#else
    configureDecodeThreadScheduling();

    AVBufferRef* hwDeviceCtx = nullptr;
    AVCodecContext* codecCtx = nullptr;
    AVPacket* pkt = av_packet_alloc();
    AVFrame* hwTransferScratch = av_frame_alloc();
    std::vector<uint8_t> curSps;
#if defined(PLATFORM_ANDROID)
    std::vector<uint8_t> curExtradata;
#endif
    int64_t ptsCounter = 0;
    uint64_t decodeEmaUs = 0;
#if defined(_WIN32) && defined(USE_D3D11_RENDERER)
    ffmpeg::decoder::D3D11State d3d11State{};
    bool zeroCopyActive = false;
    bool d3d11Failed = false;
    bool d3d11LabelResolved = false;
    bool d3d11RuntimeFallbackNeeded = false;
#elif defined(__linux__) && defined(PLATFORM_DESKTOP)
    ffmpeg::decoder::LinuxHardwareState linuxHwState{};
    std::vector<LinuxDecoderCandidate> linuxCandidates;
    bool linuxCandidatesBuilt = false;
    bool linuxCandidatesH265 = false;
    size_t linuxCandidateIdx = 0;
    LinuxDecoderCandidate activeLinuxCand{};
    bool linuxRuntimeFallbackNeeded = false;
    int linuxHwRebuilds = 0;
    bool gstDirectNv12Failed = false;
    std::unique_ptr<GstH264Decoder> gstDecoder;
    std::vector<uint8_t> gstNv12Scratch;
#elif defined(PLATFORM_ANDROID)
    bool androidMediaCodecFailed = false;
    bool androidMediaCodecNoLowDelay = false;
    bool usingAndroidMediaCodec = false;
    ffmpeg::decoder::AndroidMediaCodecState androidMediaCodecState{};
    const bool androidSurfaceWanted = shouldUseAndroidSurface();
    bool androidSurfaceFailed = false;
    bool androidSurfaceDirect = false;
    int androidWaitParamFrames = 0;
    int lastAndroidSurfaceW = 0;
    int lastAndroidSurfaceH = 0;
#endif
    uint64_t decQueueWaitEmaUs = 0;

    auto closeCodec = [&]() {
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        if (gstDecoder) {
            gstDecoder->close();
            gstDecoder.reset();
        }
#endif
        if (codecCtx) {
            if (m_running.load()) {
                BeforeCodecCloseCallback cb;
                {
                    std::lock_guard lock(m_cbMu);
                    cb = m_beforeCodecCloseCb;
                }
                if (cb) {
                    cb();
                }
            } else {
                // Stopping path: LevelUpStreamView already invalidated/destroyed DKVideoRenderer
                // and stopped draw(), so cleaning AVFrameHolder here before freeing NVDEC is safe.
                AVFrameHolder::instance().cleanup();
            }
#if defined(PLATFORM_ANDROID)
            // Ensure no AVFrame holding AVMediaCodecBuffer* outlives codecCtx.
            AVFrameHolder::instance().cleanup();
#endif
            avcodec_free_context(&codecCtx);
            codecCtx = nullptr;
        }
    };
    auto closeHw = [&]() {
        closeCodec();
        if (hwDeviceCtx) {
            av_buffer_unref(&hwDeviceCtx);
            hwDeviceCtx = nullptr;
        }
#if defined(_WIN32) && defined(USE_D3D11_RENDERER)
        ffmpeg::decoder::resetD3D11State(d3d11State);
        zeroCopyActive = false;
        d3d11LabelResolved = false;
#elif defined(__linux__) && defined(PLATFORM_DESKTOP)
        ffmpeg::decoder::resetLinuxHardwareState(linuxHwState);
        activeLinuxCand = {};
#elif defined(PLATFORM_ANDROID)
        ffmpeg::decoder::cleanupAndroidMediaCodecState(androidMediaCodecState);
        androidSurfaceDirect = false;
        lastAndroidSurfaceW = 0;
        lastAndroidSurfaceH = 0;
        m_androidSurfaceDirect.store(false, std::memory_order_relaxed);
#endif
    };

#if defined(__linux__) && defined(PLATFORM_DESKTOP)
    auto ensureLinuxCandidates = [&](bool wantHevc) {
        if (linuxCandidatesBuilt && linuxCandidatesH265 == wantHevc) {
            return;
        }
        if (linuxCandidatesBuilt && linuxCandidatesH265 != wantHevc) {
            closeHw();
        }
        LinuxDecoderProbeOptions probe;
        probe.isH265 = wantHevc;
#if defined(__aarch64__) || defined(__arm__)
        probe.isArm = true;
#else
        probe.isArm = false;
#endif
        probe.hwDecodeEnabled = envHwDecodeEnabled() && Settings::instance().use_hw_decoding();
        probe.hasTegraNvdecNode = (::access("/dev/nvhost-nvdec", F_OK) == 0);
        probe.hasV4l2StatelessH264 =
            (::access("/dev/video1", F_OK) == 0) || (::access("/dev/video0", F_OK) == 0);
        probe.forcedDecoder = linuxForcedDecoderEnv(wantHevc);
        probe.v4l2Override = linuxV4l2OverrideEnv();
        linuxCandidates = buildLinuxDecoderCandidates(probe);
        linuxCandidatesBuilt = true;
        linuxCandidatesH265 = wantHevc;
        linuxCandidateIdx = 0;
        linuxRuntimeFallbackNeeded = false;
        linuxHwRebuilds = 0;
        gstDirectNv12Failed = false;
    };
#endif

    std::function<bool(int, int)> openCodec = [&](int w, int h) -> bool {
        const bool isH265 = (this->codec() == VideoCodec::H265);
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        ensureLinuxCandidates(isH265);
        auto tryOpenLinuxCandidate = [&](const LinuxDecoderCandidate& cand) -> bool {
            closeCodec();
#if !defined(LEVELUP_HOST_TEST)
            if (cand.kind == LinuxDecoderKind::GStreamerH264) {
                if (isH265) {
                    return false;
                }
                auto decoder = std::make_unique<GstH264Decoder>();
                std::string gstErr;
                if (!decoder->open(w, h, &gstErr, !gstDirectNv12Failed)) {
                    logWarn("[Video] GStreamer v4l2slh264dec unavailable: " + gstErr);
                    return false;
                }
                const bool direct = decoder->usingDirectNv12();
                gstDecoder = std::move(decoder);
                activeLinuxCand = cand;
                m_width.store(w);
                m_height.store(h);
                setActiveDecoderInfo(true, "V4L2SL(Gst)");
                logInfo(std::string("[Video] Linux hardware decoder active: V4L2SL ") +
                        (direct ? "(GStreamer v4l2slh264dec, direct NV12 /dev/video)"
                                : "(GStreamer v4l2slh264dec, videoconvert NV12 fallback)"));
                logInfo("[Video] H.264 decoder opened " + std::to_string(w) + "x" + std::to_string(h));
                return true;
            }
#endif
            const AVCodec* candidateCodec = nullptr;
            if (cand.kind == LinuxDecoderKind::NamedWrapper) {
                candidateCodec = avcodec_find_decoder_by_name(cand.codecName.c_str());
                if (!candidateCodec) {
                    logInfo("[Video] Linux decoder '" + cand.codecName +
                            "' is not present in this FFmpeg build");
                    return false;
                }
            } else {
                candidateCodec = avcodec_find_decoder(isH265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
                if (!candidateCodec) {
                    logError(isH265 ? "[Video] AV_CODEC_ID_HEVC decoder not found"
                                    : "[Video] AV_CODEC_ID_H264 decoder not found");
                    return false;
                }
            }

            if (cand.kind != LinuxDecoderKind::HwDevice && hwDeviceCtx) {
                av_buffer_unref(&hwDeviceCtx);
                hwDeviceCtx = nullptr;
                ffmpeg::decoder::resetLinuxHardwareState(linuxHwState);
            }

            if (cand.kind == LinuxDecoderKind::HwDevice) {
                const AVHWDeviceType wantType = mapLinuxHwApi(cand.hwApi);
                if (!hwDeviceCtx || linuxHwState.deviceType != wantType) {
                    const int err = ffmpeg::decoder::initializeLinuxHardwareDeviceByType(
                        linuxHwState, candidateCodec, wantType, hwDeviceCtx);
                    if (err < 0 || !hwDeviceCtx) {
                        return false;
                    }
                }
            }

            codecCtx = avcodec_alloc_context3(candidateCodec);
            if (!codecCtx) {
                return false;
            }
            codecCtx->flags |= AV_CODEC_FLAG_OUTPUT_CORRUPT;
            codecCtx->flags2 |= AV_CODEC_FLAG2_SHOW_ALL | AV_CODEC_FLAG2_FAST;
            codecCtx->width = w;
            codecCtx->height = h;

            if (cand.kind == LinuxDecoderKind::NamedWrapper) {
                codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
                codecCtx->thread_type = FF_THREAD_SLICE;
                codecCtx->thread_count = 1;
                codecCtx->get_format = &selectLinuxNamedWrapperFormat;
            } else if (cand.kind == LinuxDecoderKind::HwDevice) {
                codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
                codecCtx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
                ffmpeg::decoder::configureLinuxDecoderContext(linuxHwState, codecCtx);
                codecCtx->thread_type = FF_THREAD_FRAME;
                codecCtx->thread_count = 1;
            } else {
                // Software fallback: leave AV_CODEC_FLAG_LOW_DELAY unset so FF_THREAD_FRAME stays active.
                codecCtx->thread_type = FF_THREAD_FRAME;
                codecCtx->thread_count = softwareDecodeThreadCount();
            }

            const int openErr = avcodec_open2(codecCtx, candidateCodec, nullptr);
            if (openErr < 0) {
                char ebuf[128]{};
                av_strerror(openErr, ebuf, sizeof(ebuf));
                logWarn("[Video] " + cand.label +
                        (cand.codecName.empty() ? std::string("") : (" (" + cand.codecName + ")")) +
                        " avcodec_open2 failed: " + ebuf);
                if (cand.kind == LinuxDecoderKind::HwDevice) {
                    closeHw();
                } else {
                    closeCodec();
                }
                return false;
            }

            activeLinuxCand = cand;
            if (cand.kind == LinuxDecoderKind::Software) {
                setActiveDecoderInfo(false, "SW(" + std::to_string(codecCtx->thread_count) + "T)");
                logInfo(std::string("[Video] Linux software decoder active: ") +
                        (isH265 ? "H.265" : "H.264") + " (FF_THREAD_FRAME, threads=" +
                        std::to_string(codecCtx->thread_count) + ")");
            } else {
                setActiveDecoderInfo(true, cand.label);
                logInfo("[Video] Linux hardware decoder active: " + cand.label +
                        (cand.codecName.empty() ? std::string("") : (" (" + cand.codecName + ")")));
            }
            logInfo(std::string("[Video] ") + (isH265 ? "H.265" : "H.264") + " decoder opened " +
                    std::to_string(w) + "x" + std::to_string(h));
            return true;
        };

        while (linuxCandidateIdx < linuxCandidates.size()) {
            if (tryOpenLinuxCandidate(linuxCandidates[linuxCandidateIdx])) {
                return true;
            }
            linuxCandidateIdx++;
        }
        return false;
#else
        closeCodec();
        const AVCodec* codec = nullptr;
#if defined(PLATFORM_ANDROID)
        usingAndroidMediaCodec = false;
        if (!androidMediaCodecFailed && shouldUseAndroidMediaCodec() && envHwDecodeEnabled()) {
            ensureAndroidFFmpegJavaVm();
            codec = avcodec_find_decoder_by_name(isH265 ? "hevc_mediacodec" : "h264_mediacodec");
            usingAndroidMediaCodec = (codec != nullptr);
            if (!usingAndroidMediaCodec) {
                logWarn(isH265 ? "[Video] hevc_mediacodec is not present in this FFmpeg build; falling back to software HEVC"
                               : "[Video] h264_mediacodec is not present in this FFmpeg build; falling back to software H.264");
                androidMediaCodecFailed = true;
            }
        }
#endif
        if (codec == nullptr) {
            codec = avcodec_find_decoder(isH265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264);
        }
        if (!codec) {
            logError(isH265 ? "[Video] AV_CODEC_ID_HEVC decoder not found"
                            : "[Video] AV_CODEC_ID_H264 decoder not found");
            return false;
        }
        codecCtx = avcodec_alloc_context3(codec);
        if (!codecCtx) {
            return false;
        }
        codecCtx->flags |= AV_CODEC_FLAG_OUTPUT_CORRUPT;
        codecCtx->flags2 |= AV_CODEC_FLAG2_SHOW_ALL | AV_CODEC_FLAG2_FAST;
        codecCtx->width = w;
        codecCtx->height = h;

#if defined(__SWITCH__)
        if (!hwDeviceCtx) {
            const int err = av_hwdevice_ctx_create(&hwDeviceCtx, AV_HWDEVICE_TYPE_NVTEGRA, nullptr, nullptr, 0);
            if (err < 0) {
                char ebuf[128]{};
                av_strerror(err, ebuf, sizeof(ebuf));
                logError(std::string("[NVDEC] av_hwdevice_ctx_create failed: ") + ebuf);
                closeCodec();
                return false;
            }
        }
        codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        codecCtx->thread_type = FF_THREAD_FRAME;
        codecCtx->thread_count = 1;
        codecCtx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
        codecCtx->pix_fmt = AV_PIX_FMT_NVTEGRA;
#elif defined(_WIN32) && defined(USE_D3D11_RENDERER)
        ffmpeg::decoder::resetD3D11State(d3d11State);
        ffmpeg::decoder::prepareD3D11Setup(d3d11State, 0);
        if (!d3d11Failed && envHwDecodeEnabled()) {
            if (!hwDeviceCtx) {
                const int err = ffmpeg::decoder::initializeD3D11HardwareDevice(d3d11State, hwDeviceCtx);
                if (err < 0) {
                    logWarn("[Video] D3D11VA hardware device unavailable; falling back to software decode");
                    d3d11Failed = true;
                    hwDeviceCtx = nullptr;
                }
            }
        } else if (hwDeviceCtx) {
            av_buffer_unref(&hwDeviceCtx);
            hwDeviceCtx = nullptr;
        }
        if (hwDeviceCtx && !d3d11Failed) {
            codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
            codecCtx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
            ffmpeg::decoder::configureD3D11DecoderContext(d3d11State, codecCtx);
            codecCtx->thread_type = FF_THREAD_FRAME;
            codecCtx->thread_count = 1;
        } else {
            // Software fallback: keep AV_CODEC_FLAG_LOW_DELAY unset so FF_THREAD_FRAME works.
            codecCtx->thread_type = FF_THREAD_FRAME;
            codecCtx->thread_count = softwareDecodeThreadCount();
        }
#elif defined(PLATFORM_ANDROID)
        if (usingAndroidMediaCodec) {
            if (!androidMediaCodecNoLowDelay) {
                codecCtx->flags |= AV_CODEC_FLAG_LOW_DELAY;
            }
            if (!curExtradata.empty()) {
                codecCtx->extradata = static_cast<uint8_t*>(
                    av_mallocz(curExtradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
                if (codecCtx->extradata != nullptr) {
                    std::memcpy(codecCtx->extradata, curExtradata.data(), curExtradata.size());
                    codecCtx->extradata_size = static_cast<int>(curExtradata.size());
                }
            }
            codecCtx->thread_type = FF_THREAD_FRAME;
            codecCtx->thread_count = 1;
            // Zero-copy: MediaCodec renders into the SurfaceView that SDLActivity
            // installs below the translucent GL layer, so decoded frames never
            // touch the CPU. Falls back to ByteBuffer mode when no surface exists.
            if (androidSurfaceWanted && !androidSurfaceFailed) {
                if (!hwDeviceCtx) {
                    const int hwErr =
                        ffmpeg::decoder::initializeAndroidMediaCodecHardwareDevice(
                            androidMediaCodecState, hwDeviceCtx, w, h);
                    if (hwErr < 0) {
                        logWarn("[Video] Android MediaCodec surface unavailable; keeping "
                                "ByteBuffer mode (CPU NV12 -> GL)");
                        androidSurfaceFailed = true;
                        hwDeviceCtx = nullptr;
                    }
                }
                if (hwDeviceCtx) {
                    codecCtx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
                    androidSurfaceDirect = true;
                }
            }
        } else {
            // Software fallback on Android: frame threading scales across cores on 1-slice streams.
            codecCtx->thread_type = FF_THREAD_FRAME;
            codecCtx->thread_count = softwareDecodeThreadCount();
        }
#else
        codecCtx->thread_type = FF_THREAD_FRAME;
        codecCtx->thread_count = softwareDecodeThreadCount();
#endif

        const int openErr = avcodec_open2(codecCtx, codec, nullptr);
        if (openErr < 0) {
            char ebuf[128]{};
            av_strerror(openErr, ebuf, sizeof(ebuf));
            logError(std::string("[Video] avcodec_open2 failed: ") + ebuf);
            closeCodec();
#if defined(PLATFORM_ANDROID)
            if (usingAndroidMediaCodec && !androidMediaCodecNoLowDelay) {
                logWarn(std::string("[Video] ") + (isH265 ? "hevc_mediacodec" : "h264_mediacodec") +
                        " open failed with LOW_DELAY; retrying without LOW_DELAY");
                androidMediaCodecNoLowDelay = true;
                return openCodec(w, h);
            }
            if (androidSurfaceDirect && !androidSurfaceFailed) {
                logWarn(std::string("[Video] ") + (isH265 ? "hevc_mediacodec" : "h264_mediacodec") +
                        " surface (zero-copy) open failed; retrying with ByteBuffer mode");
                androidSurfaceFailed = true;
                androidSurfaceDirect = false;
                androidMediaCodecNoLowDelay = false;
                ffmpeg::decoder::cleanupAndroidMediaCodecState(androidMediaCodecState);
                if (hwDeviceCtx) {
                    av_buffer_unref(&hwDeviceCtx);
                    hwDeviceCtx = nullptr;
                }
                return openCodec(w, h);
            }
            if (usingAndroidMediaCodec && !androidMediaCodecFailed) {
                logWarn(std::string("[Video] ") + (isH265 ? "hevc_mediacodec" : "h264_mediacodec") +
                        " could not be opened; falling back to software decode");
                androidMediaCodecFailed = true;
                usingAndroidMediaCodec = false;
                return openCodec(w, h);
            }
#elif defined(_WIN32) && defined(USE_D3D11_RENDERER)
            if (hwDeviceCtx && !d3d11Failed) {
                logWarn("[Video] D3D11VA avcodec_open2 failed; falling back to software decode");
                d3d11Failed = true;
                closeHw();
                return openCodec(w, h);
            }
#endif
            return false;
        }
#if defined(__SWITCH__)
        setActiveDecoderInfo(true, "NVDEC");
#elif defined(_WIN32) && defined(USE_D3D11_RENDERER)
        zeroCopyActive = ffmpeg::decoder::useD3D11ZeroCopyHolder(d3d11State);
        d3d11LabelResolved = false;
        if (hwDeviceCtx && !d3d11Failed) {
            setActiveDecoderInfo(true, zeroCopyActive ? "D3D11" : "D3D11(Copy)");
        } else {
            setActiveDecoderInfo(false, "SW(" + std::to_string(codecCtx->thread_count) + "T)");
        }
#elif defined(PLATFORM_ANDROID)
        if (usingAndroidMediaCodec) {
            if (androidSurfaceDirect) {
                logInfo(std::string("[Video] Android hardware decoder active: ") +
                        (isH265 ? "hevc_mediacodec (Surface zero-copy)" : "h264_mediacodec (Surface zero-copy)"));
            } else {
                logInfo(std::string("[Video] Android hardware decoder active: ") +
                        (isH265 ? "hevc_mediacodec (ByteBuffer)" : "h264_mediacodec (ByteBuffer)"));
            }
            setActiveDecoderInfo(true, androidSurfaceDirect ? "MediaCodec(Surface)" : "MediaCodec(Buf)");
        } else {
            logInfo(std::string("[Video] Android software decoder active: ") +
                    (isH265 ? "HEVC" : "H.264") + " (FF_THREAD_FRAME, threads=" +
                    std::to_string(codecCtx->thread_count) + ")");
            setActiveDecoderInfo(false, "SW(" + std::to_string(codecCtx->thread_count) + "T)");
        }
        m_androidSurfaceDirect.store(androidSurfaceDirect, std::memory_order_relaxed);
#else
        setActiveDecoderInfo(false, "SW(" + std::to_string(codecCtx->thread_count) + "T)");
#endif
        logInfo(std::string("[Video] ") + (isH265 ? "H.265" : "H.264") + " decoder opened " +
                std::to_string(w) + "x" + std::to_string(h));
        return true;
#endif
    };

    while (m_running.load()) {
        FrameItem item;
        {
            std::unique_lock lock(m_queueMu);
            m_queueCv.wait(lock, [this]() {
                return !m_running.load() || !m_frameQueue.empty() ||
                       m_androidReopenHw.load(std::memory_order_relaxed);
            });
            if (!m_running.load()) break;
            if (!m_frameQueue.empty()) {
                item = std::move(m_frameQueue.front());
                m_frameQueue.pop_front();
            }
        }
        if (m_androidReopenHw.exchange(false, std::memory_order_relaxed)) {
            closeHw();
        }
        if (item.annexb.empty()) {
            continue;
        }
        if (item.queuedAtUs > 0) {
            const int64_t qWait = steadyMicrosNow() - item.queuedAtUs;
            const uint64_t sampleQ = static_cast<uint64_t>(std::clamp<int64_t>(qWait, 0, 999999));
            decQueueWaitEmaUs =
                (decQueueWaitEmaUs == 0) ? sampleQ : ((decQueueWaitEmaUs * 7ULL + sampleQ) / 8ULL);
            m_decodeQueueWaitUs.store(static_cast<uint32_t>(decQueueWaitEmaUs), std::memory_order_relaxed);
        }

        bool needKeyNow = false;
        {
            std::lock_guard lock(m_healMu);
            needKeyNow = m_heal.isNeedKey();
        }
        if (needKeyNow && !item.isKey) {
            m_skippedFrames.fetch_add(1);
            recycleFrameBuffer(std::move(item.annexb));
            continue;
        }

        const bool isH265Frame = (this->codec() == VideoCodec::H265);
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        ensureLinuxCandidates(isH265Frame);
#endif
        std::vector<uint8_t> sps;
        // H.265 dimension parsing is intentionally not implemented: the decoder
        // reads VPS/SPS itself and the pipeline falls back to the negotiated
        // resolution, so only H.264 drives the SPS-change reopen path.
        const bool hasSps = !isH265Frame && (item.isKey || !codecCtx) &&
                            findFirstSpsNalu(item.annexb.data(), item.dataLen, sps);
#if defined(PLATFORM_ANDROID)
        if (isH265Frame) {
            auto paramSets = extractAnnexBH265ParamSets(item.annexb.data(), item.dataLen);
            if (!paramSets.empty()) {
                curExtradata = std::move(paramSets);
            }
        } else if (hasSps) {
            auto paramSets = extractAnnexBH264ParamSets(item.annexb.data(), item.dataLen);
            if (!paramSets.empty()) {
                curExtradata = std::move(paramSets);
            }
        }
#endif
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        if ((codecCtx || gstDecoder) && hasSps && !curSps.empty() && sps != curSps) {
            logInfo("[NVDEC] SPS changed; reopening decoder");
            curSps = sps;
            closeCodec();
        }
#else
        if (codecCtx && hasSps && !curSps.empty() && sps != curSps) {
            logInfo("[NVDEC] SPS changed; reopening decoder");
            curSps = sps;
            closeCodec();
        }
#endif

#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        if (!codecCtx && !gstDecoder) {
#else
        if (!codecCtx) {
#endif
#if defined(PLATFORM_ANDROID)
            if (!androidMediaCodecFailed && shouldUseAndroidMediaCodec() && envHwDecodeEnabled() &&
                curExtradata.empty() && androidWaitParamFrames < 60) {
                if (androidWaitParamFrames == 0) {
                    logInfo("[Video] Android MediaCodec waiting for SPS/PPS extradata before opening");
                    requestRecoveryKeyFrame("awaiting Android MediaCodec extradata");
                }
                ++androidWaitParamFrames;
                continue;
            }
#endif
            int initW = m_width.load() > 0 ? m_width.load() : 1280;
            int initH = m_height.load() > 0 ? m_height.load() : 720;
            if (hasSps) {
                int pw = 0, ph = 0;
                if (parseH264SpsDimensions(sps.data(), sps.size(), pw, ph)) {
                    initW = pw;
                    initH = ph;
                }
                curSps = sps;
            }
            if (!openCodec(initW, initH)) {
                recycleFrameBuffer(std::move(item.annexb));
                requestRecoveryKeyFrame("NVDEC init failed");
                continue;
            }
            m_width.store(initW);
            m_height.store(initH);
        } else if (item.flushBeforeFeed) {
            logInfo("[NVDEC] recovery IDR arriving (" + std::to_string(m_framesDepacked.load()) + " frames)");
            // Do not invoke avcodec_flush_buffers(): on Tegra NVDEC hardware, H.264 IDR resets the DPB
            // natively according to spec without destroying active frame buffers or racing with deko3d.
            m_decoderResets.fetch_add(1);
        }

#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        if (gstDecoder) {
            m_fedFrames.fetch_add(1);
            const auto decodeStart = std::chrono::steady_clock::now();
            bool decodeErr = false;
            std::string gstErr;
            if (!gstDecoder->pushAccessUnit(item.annexb.data(), item.dataLen, &gstErr)) {
                decodeErr = true;
                logWarn("[Video] GStreamer v4l2slh264dec push failed: " + gstErr);
            }
            int totalOut = 0;
            if (!decodeErr) {
                for (;;) {
                    int fw = 0;
                    int fh = 0;
                    uint64_t waitMs = 0;
                    if (totalOut == 0) {
                        if (m_decodedFrames.load(std::memory_order_relaxed) == 0) {
                            waitMs = 120;
                        } else {
                            std::lock_guard qLock(m_queueMu);
                            waitMs = m_frameQueue.empty() ? 12 : 0;
                        }
                    }
                    const auto pull = gstDecoder->pullFrame(fw, fh, gstNv12Scratch, waitMs, &gstErr);
                    if (pull == GstH264Decoder::PullResult::Empty) {
                        break;
                    }
                    if (pull == GstH264Decoder::PullResult::Error) {
                        decodeErr = true;
                        logWarn("[Video] GStreamer v4l2slh264dec output error: " + gstErr);
                        break;
                    }
                    AVFrame* frame = AVFrameHolder::instance().acquireWriteFrame();
                    if (!frame) {
                        break; // display queue full: let appsink drop instead of blocking
                    }
                    frame->format = AV_PIX_FMT_NV12;
                    frame->width = fw;
                    frame->height = fh;
                    if (av_frame_get_buffer(frame, 32) < 0) {
                        AVFrameHolder::instance().recycleWriteFrame(frame);
                        decodeErr = true;
                        break;
                    }
                    const uint8_t* ySrc = gstNv12Scratch.data();
                    const uint8_t* uvSrc =
                        gstNv12Scratch.data() + static_cast<size_t>(fw) * static_cast<size_t>(fh);
                    for (int row = 0; row < fh; ++row) {
                        std::memcpy(frame->data[0] + static_cast<size_t>(row) * frame->linesize[0],
                                    ySrc + static_cast<size_t>(row) * fw,
                                    static_cast<size_t>(fw));
                    }
                    for (int row = 0; row < fh / 2; ++row) {
                        std::memcpy(frame->data[1] + static_cast<size_t>(row) * frame->linesize[1],
                                    uvSrc + static_cast<size_t>(row) * fw,
                                    static_cast<size_t>(fw));
                    }
                    frame->pts = ++ptsCounter;
                    AVFrameHolder::instance().pushTransferred(frame);
                    if (fw > 0 && fh > 0) {
                        m_width.store(fw);
                        m_height.store(fh);
                    }
                    ++totalOut;
                }
            }

            if (decodeErr) {
                m_decodeErrors.fetch_add(1);
                if (!m_firstFrameFired.load() && gstDecoder->usingDirectNv12() && !gstDirectNv12Failed) {
                    logWarn("[Video] GStreamer direct NV12 failed before first frame; "
                            "retrying with videoconvert fallback");
                    gstDirectNv12Failed = true;
                    {
                        std::lock_guard lock(m_healMu);
                        m_heal.enterNeedKey(unixMillisNow());
                    }
                    closeHw();
                    {
                        std::lock_guard rtpLock(m_rtpMu);
                        m_depack.markLoss();
                        m_depack265.markLoss();
                    }
                    triggerKeyFrameRequest();
                    continue;
                }
            } else if (totalOut == 0) {
                m_noOutputFrames.fetch_add(1);
            } else {
                const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - decodeStart).count();
                const uint64_t sampleUs = static_cast<uint64_t>(
                    std::clamp<int64_t>(elapsedUs / std::max(1, totalOut), 0, 999999));
                decodeEmaUs = (decodeEmaUs == 0) ? sampleUs : ((decodeEmaUs * 7ULL + sampleUs) / 8ULL);
                m_decodeTimeUs.store(static_cast<uint32_t>(decodeEmaUs), std::memory_order_relaxed);
                m_decodedFrames.fetch_add(static_cast<uint64_t>(totalOut));
                if (!m_firstFrameFired.exchange(true)) {
                    logInfo("[Video] GStreamer v4l2slh264dec first decoded frame delivered!");
                    FirstFrameCallback cb;
                    {
                        std::lock_guard lock(m_cbMu);
                        cb = m_firstFrameCb;
                    }
                    if (cb) cb();
                }
            }

            SelfHealPolicy::WatchdogAction act = SelfHealPolicy::WatchdogAction::None;
            {
                std::lock_guard lock(m_healMu);
                act = m_heal.onDecodeResult(totalOut > 0, decodeErr, unixMillisNow());
            }
            if (act == SelfHealPolicy::WatchdogAction::FlushAndRequestKey) {
                logWarn("[Video] GStreamer v4l2slh264dec no-output/error; rebuilding decoder and requesting IDR");
                m_decoderResets.fetch_add(1);
                closeHw();
                {
                    std::lock_guard rtpLock(m_rtpMu);
                    m_depack.markLoss();
                    m_depack265.markLoss();
                }
                triggerKeyFrameRequest();
            } else if (act == SelfHealPolicy::WatchdogAction::RebuildAndRequestKey) {
                if (!m_firstFrameFired.load() && gstDecoder->usingDirectNv12() && !gstDirectNv12Failed) {
                    logWarn("[Video] GStreamer direct NV12 yielded no frames before first frame; "
                            "retrying with videoconvert fallback");
                    gstDirectNv12Failed = true;
                    closeHw();
                } else if (linuxCandidateIdx + 1 < linuxCandidates.size() && !m_firstFrameFired.load()) {
                    logWarn("[Video] GStreamer v4l2slh264dec failed before first frame; advancing to next candidate");
                    linuxCandidateIdx++;
                    linuxHwRebuilds = 0;
                    closeHw();
                } else if (linuxCandidateIdx + 1 < linuxCandidates.size()) {
                    linuxHwRebuilds++;
                    if (linuxHwRebuilds >= 2) {
                        logWarn("[Video] GStreamer v4l2slh264dec failed repeatedly; advancing to next candidate");
                        linuxCandidateIdx++;
                        linuxHwRebuilds = 0;
                    }
                    closeHw();
                } else {
                    closeHw();
                }
                {
                    std::lock_guard rtpLock(m_rtpMu);
                    m_depack.markLoss();
                    m_depack265.markLoss();
                }
                triggerKeyFrameRequest();
            }
            continue;
        }
#endif

        pkt->data = item.annexb.data();
        pkt->size = static_cast<int>(item.dataLen);
        pkt->pts = ++ptsCounter;

        m_fedFrames.fetch_add(1);

        auto drain = [&]() -> int {
            int outCount = 0;
            while (true) {
                AVFrame* frame = AVFrameHolder::instance().acquireWriteFrame();
                if (!frame) {
                    return outCount;
                }
                const int r = avcodec_receive_frame(codecCtx, frame);
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
                    AVFrameHolder::instance().recycleWriteFrame(frame);
                    return outCount;
                }
                if (r < 0) {
                    AVFrameHolder::instance().recycleWriteFrame(frame);
                    return r;
                }
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
                if (activeLinuxCand.kind == LinuxDecoderKind::HwDevice &&
                    linuxHwState.softwareFallbackSelected) {
                    logWarn("[Video] Linux " + activeLinuxCand.label +
                            " fell back to single-thread software format; switching to next candidate");
                    AVFrameHolder::instance().recycleWriteFrame(frame);
                    linuxRuntimeFallbackNeeded = true;
                    return AVERROR(ENOSYS);
                }
#endif
#if defined(_WIN32) && defined(USE_D3D11_RENDERER)
                const bool frameWasD3D11Hw = (frame->format == AV_PIX_FMT_D3D11 && frame->hw_frames_ctx != nullptr);
                if (hwDeviceCtx && !d3d11Failed && !frameWasD3D11Hw) {
                    logWarn("[Video] D3D11VA fell back to single-thread software format; reopening multi-threaded software decoder");
                    AVFrameHolder::instance().recycleWriteFrame(frame);
                    d3d11Failed = true;
                    d3d11RuntimeFallbackNeeded = true;
                    return AVERROR(ENOSYS);
                }
#endif
#if !defined(__SWITCH__)
                bool needsCpuTransfer = false;
                if (frame->hw_frames_ctx != nullptr) {
#if defined(_WIN32) && defined(USE_D3D11_RENDERER)
                    needsCpuTransfer = !ffmpeg::decoder::useD3D11ZeroCopyHolder(d3d11State);
#elif defined(PLATFORM_ANDROID)
                    needsCpuTransfer = (frame->format != AV_PIX_FMT_MEDIACODEC);
#else
                    needsCpuTransfer = true;
#endif
                }
                if (needsCpuTransfer && hwTransferScratch) {
                    av_frame_unref(hwTransferScratch);
                    int txErr = 0;
#if defined(__linux__) && defined(PLATFORM_DESKTOP)
                    txErr = ffmpeg::decoder::prepareLinuxHardwareTransfer(
                        linuxHwState, hwTransferScratch, frame, 0);
                    if (txErr >= 0) {
                        txErr = av_hwframe_transfer_data(hwTransferScratch, frame, 0);
                    }
                    if (txErr < 0) {
                        AVFrameHolder::instance().recycleWriteFrame(frame);
                        linuxRuntimeFallbackNeeded = true;
                        return txErr;
                    }
#else
                    txErr = av_hwframe_transfer_data(hwTransferScratch, frame, 0);
                    if (txErr < 0) {
                        AVFrameHolder::instance().recycleWriteFrame(frame);
                        return txErr;
                    }
#endif
                    av_frame_copy_props(hwTransferScratch, frame);
                    av_frame_unref(frame);
                    av_frame_move_ref(frame, hwTransferScratch);
                }
#endif
#if defined(_WIN32) && defined(USE_D3D11_RENDERER)
                if (!d3d11LabelResolved) {
                    d3d11LabelResolved = true;
                    zeroCopyActive = ffmpeg::decoder::useD3D11ZeroCopyHolder(d3d11State);
                    if (frameWasD3D11Hw) {
                        setActiveDecoderInfo(true, zeroCopyActive ? "D3D11" : "D3D11(Copy)");
                    } else {
                        setActiveDecoderInfo(false, "SW(" + std::to_string(codecCtx->thread_count) + "T)");
                    }
                }
#elif defined(__linux__) && defined(PLATFORM_DESKTOP)
                if (frame->format != AV_PIX_FMT_NV12 &&
                    frame->format != AV_PIX_FMT_YUV420P &&
                    frame->format != AV_PIX_FMT_P010) {
                    const char* fmtName = av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format));
                    logWarn(std::string("[Video] Linux decoder output unsupported pixel format: ") +
                            (fmtName ? fmtName : std::to_string(frame->format)));
                    AVFrameHolder::instance().recycleWriteFrame(frame);
                    linuxRuntimeFallbackNeeded = true;
                    return AVERROR(ENOSYS);
                }
#elif defined(PLATFORM_ANDROID)
                if (androidSurfaceDirect && frame->format == AV_PIX_FMT_MEDIACODEC) {
                    if (frame->width > 0 && frame->height > 0 &&
                        (frame->width != lastAndroidSurfaceW || frame->height != lastAndroidSurfaceH)) {
                        lastAndroidSurfaceW = frame->width;
                        lastAndroidSurfaceH = frame->height;
                        ffmpeg::decoder::updateAndroidMediaCodecSurfaceSize(frame->width, frame->height);
                    }
                }
#endif
                if (frame->width > 0 && frame->height > 0) {
                    m_width.store(frame->width);
                    m_height.store(frame->height);
                }
                AVFrameHolder::instance().pushTransferred(frame);
                outCount++;
            }
        };

        const auto decodeStart = std::chrono::steady_clock::now();
        int drained = 0;
        int sendErr = avcodec_send_packet(codecCtx, pkt);
        for (int eagainRetry = 0; sendErr == AVERROR(EAGAIN) && eagainRetry < 5; ++eagainRetry) {
            const int d = drain();
            if (d < 0) {
                drained = d;
                break;
            }
            drained += d;
#if defined(PLATFORM_ANDROID)
            if (d == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
#endif
            sendErr = avcodec_send_packet(codecCtx, pkt);
        }
        int drained2 = 0;
        bool decodeErr = false;
        if (sendErr < 0 || drained < 0) {
            decodeErr = true;
        } else {
            drained2 = drain();
            if (drained2 < 0) {
                decodeErr = true;
            }
        }

#if defined(__linux__) && defined(PLATFORM_DESKTOP)
        if (linuxRuntimeFallbackNeeded && linuxCandidateIdx + 1 < linuxCandidates.size()) {
            logWarn("[Video] Linux decoder '" + activeLinuxCand.label +
                    "' failed at runtime; advancing to next candidate");
            linuxCandidateIdx++;
            linuxRuntimeFallbackNeeded = false;
            linuxHwRebuilds = 0;
            closeHw();
            m_decoderResets.fetch_add(1);
            {
                std::lock_guard rtpLock(m_rtpMu);
                m_depack.markLoss();
                m_depack265.markLoss();
            }
            requestRecoveryKeyFrame("Linux HW decoder fallback");
            continue;
        }
#elif defined(_WIN32) && defined(USE_D3D11_RENDERER)
        if (d3d11RuntimeFallbackNeeded) {
            d3d11RuntimeFallbackNeeded = false;
            closeHw();
            m_decoderResets.fetch_add(1);
            {
                std::lock_guard rtpLock(m_rtpMu);
                m_depack.markLoss();
                m_depack265.markLoss();
            }
            requestRecoveryKeyFrame("D3D11VA runtime fallback");
            continue;
        }
#endif

        const int totalOut = std::max(0, drained) + std::max(0, drained2);
        recycleFrameBuffer(std::move(item.annexb));
        if (decodeErr) {
            m_decodeErrors.fetch_add(1);
        } else if (totalOut == 0) {
            m_noOutputFrames.fetch_add(1);
        } else {
            const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - decodeStart).count();
            const uint64_t sampleUs = static_cast<uint64_t>(
                std::clamp<int64_t>(elapsedUs / std::max(1, totalOut), 0, 999999));
            decodeEmaUs = (decodeEmaUs == 0) ? sampleUs : ((decodeEmaUs * 7ULL + sampleUs) / 8ULL);
            m_decodeTimeUs.store(static_cast<uint32_t>(decodeEmaUs), std::memory_order_relaxed);
            m_decodedFrames.fetch_add(static_cast<uint64_t>(totalOut));
            if (!m_firstFrameFired.exchange(true)) {
                logInfo("[NVDEC] first decoded frame delivered!");
                FirstFrameCallback cb;
                {
                    std::lock_guard lock(m_cbMu);
                    cb = m_firstFrameCb;
                }
                if (cb) cb();
            }
        }

        SelfHealPolicy::WatchdogAction act = SelfHealPolicy::WatchdogAction::None;
        {
            std::lock_guard lock(m_healMu);
            act = m_heal.onDecodeResult(totalOut > 0, decodeErr, unixMillisNow());
        }
        if (act == SelfHealPolicy::WatchdogAction::FlushAndRequestKey) {
            logWarn("[NVDEC] requesting IDR after no-output/error");
            // Do not call avcodec_flush_buffers(codecCtx); Tegra NVDEC clears reference frames on next IDR
            m_decoderResets.fetch_add(1);
            {
                std::lock_guard rtpLock(m_rtpMu);
                m_depack.markLoss();
                m_depack265.markLoss();
            }
            triggerKeyFrameRequest();
        } else if (act == SelfHealPolicy::WatchdogAction::RebuildAndRequestKey) {
            logError("[NVDEC] rebuilding hardware decoder & requesting IDR after repeated failure");
#if defined(PLATFORM_ANDROID)
            if (androidSurfaceDirect && !m_firstFrameFired.load()) {
                logWarn(std::string("[Video] ") +
                        (isH265Frame ? "hevc_mediacodec" : "h264_mediacodec") +
                        " Surface failed before first frame; falling back to ByteBuffer mode");
                androidSurfaceFailed = true;
                androidSurfaceDirect = false;
                androidMediaCodecNoLowDelay = false;
                closeHw();
            } else if (usingAndroidMediaCodec && !m_firstFrameFired.load()) {
                logWarn(std::string("[Video] ") +
                        (isH265Frame ? "hevc_mediacodec" : "h264_mediacodec") +
                        " failed before first frame; switching to software " +
                        (isH265Frame ? "H.265" : "H.264"));
                androidMediaCodecFailed = true;
                usingAndroidMediaCodec = false;
                closeHw();
            } else {
                closeCodec();
            }
#elif defined(__linux__) && defined(PLATFORM_DESKTOP)
            if (linuxCandidateIdx + 1 < linuxCandidates.size()) {
                linuxHwRebuilds++;
                if (!m_firstFrameFired.load() || linuxHwRebuilds >= 2) {
                    logWarn("[Video] Linux decoder '" + activeLinuxCand.label +
                            "' failed repeatedly; advancing to next candidate");
                    linuxCandidateIdx++;
                    linuxHwRebuilds = 0;
                    closeHw();
                } else {
                    closeCodec();
                }
            } else {
                closeCodec();
            }
#elif defined(_WIN32) && defined(USE_D3D11_RENDERER)
            if (hwDeviceCtx && !d3d11Failed && !m_firstFrameFired.load()) {
                logWarn("[Video] D3D11VA failed before first frame; falling back to software decode");
                d3d11Failed = true;
                closeHw();
            } else {
                closeCodec();
            }
#else
            closeCodec();
#endif
            m_decoderResets.fetch_add(1);
            {
                std::lock_guard rtpLock(m_rtpMu);
                m_depack.markLoss();
                m_depack265.markLoss();
            }
            triggerKeyFrameRequest();
        }
    }

    av_frame_free(&hwTransferScratch);
    av_packet_free(&pkt);
    closeHw();
#endif
}

} // namespace levelup::video
