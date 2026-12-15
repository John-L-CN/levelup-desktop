// M13: Cross-platform Linux hardware decoder candidate ordering & policy tests.
//
// Build (host, no borealis/FFmpeg needed):
//   g++ -std=c++20 -DLEVELUP_HOST_TEST -DLEVELUP_TEST_DYNAMIC_GSTREAMER -Iapp/src -pthread \
//       tests/test_m13_hw_decoder_policy.cpp \
//       app/src/levelup/video_pipeline.cpp \
//       app/src/levelup/gst_h264_decoder.cpp \
//       app/src/levelup/crypto_util.cpp \
//       app/src/levelup/h264_depacketizer.cpp \
//       app/src/levelup/h265_depacketizer.cpp \
//       -ldl -o t_m13 && ./t_m13

#include "levelup/gst_h264_decoder.hpp"
#include "levelup/video_pipeline.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#if defined(__linux__) && defined(LEVELUP_TEST_DYNAMIC_GSTREAMER)
#include <dlfcn.h>
#endif

using namespace levelup::video;

namespace {

bool hasCodecName(const std::vector<LinuxDecoderCandidate>& cands, const std::string& name) {
    for (const auto& c : cands) {
        if (c.kind == LinuxDecoderKind::NamedWrapper && c.codecName == name) {
            return true;
        }
    }
    return false;
}

int countCodecName(const std::vector<LinuxDecoderCandidate>& cands, const std::string& name) {
    int n = 0;
    for (const auto& c : cands) {
        if (c.kind == LinuxDecoderKind::NamedWrapper && c.codecName == name) {
            ++n;
        }
    }
    return n;
}

} // namespace

int main() {
    // 1. Tegra ARM64 (Switch L4T Ubuntu): nvv4l2dec/rkmpp -> VAAPI/CUDA/VDPAU -> SW; NO generic v4l2m2m
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.hasTegraNvdecNode = true;
        opt.v4l2Override = -1;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 8);
        assert(cands[0].kind == LinuxDecoderKind::NamedWrapper && cands[0].codecName == "h264_nvv4l2dec");
        assert(cands[1].kind == LinuxDecoderKind::NamedWrapper && cands[1].codecName == "h264_nvv4l2");
        assert(cands[2].kind == LinuxDecoderKind::NamedWrapper && cands[2].codecName == "h264_nvmpi");
        assert(cands[3].kind == LinuxDecoderKind::NamedWrapper && cands[3].codecName == "h264_rkmpp");
        assert(cands[4].kind == LinuxDecoderKind::HwDevice && cands[4].hwApi == LinuxHwApi::Vaapi);
        assert(cands[5].kind == LinuxDecoderKind::HwDevice && cands[5].hwApi == LinuxHwApi::Cuda);
        assert(cands[6].kind == LinuxDecoderKind::HwDevice && cands[6].hwApi == LinuxHwApi::Vdpau);
        assert(cands[7].kind == LinuxDecoderKind::Software);
        assert(!hasCodecName(cands, "h264_v4l2m2m"));
    }

    // 2. Non-Tegra ARM64 (RK3566/Pi): includes h264_v4l2m2m before SW fallback
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.hasTegraNvdecNode = false;
        opt.v4l2Override = -1;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 9);
        assert(cands[0].codecName == "h264_nvv4l2dec");
        assert(cands[3].codecName == "h264_rkmpp");
        assert(cands[4].hwApi == LinuxHwApi::Vaapi);
        assert(cands[7].kind == LinuxDecoderKind::NamedWrapper && cands[7].codecName == "h264_v4l2m2m");
        assert(cands[8].kind == LinuxDecoderKind::Software);
    }

    // 3. HEVC ARM64: uses hevc_* wrappers
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.isH265 = true;
        opt.hwDecodeEnabled = true;
        opt.hasTegraNvdecNode = false;
        opt.v4l2Override = -1;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 9);
        assert(cands[0].codecName == "hevc_nvv4l2dec");
        assert(cands[1].codecName == "hevc_nvv4l2");
        assert(cands[2].codecName == "hevc_nvmpi");
        assert(cands[3].codecName == "hevc_rkmpp");
        assert(cands[7].codecName == "hevc_v4l2m2m");
        assert(cands[8].kind == LinuxDecoderKind::Software);
    }

    // 4. x86_64: VAAPI -> CUDA -> VDPAU -> SW
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = false;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.hasTegraNvdecNode = false;
        opt.v4l2Override = -1;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 4);
        assert(cands[0].kind == LinuxDecoderKind::HwDevice && cands[0].hwApi == LinuxHwApi::Vaapi);
        assert(cands[1].kind == LinuxDecoderKind::HwDevice && cands[1].hwApi == LinuxHwApi::Cuda);
        assert(cands[2].kind == LinuxDecoderKind::HwDevice && cands[2].hwApi == LinuxHwApi::Vdpau);
        assert(cands[3].kind == LinuxDecoderKind::Software);
    }

    // 5. Explicit forcedDecoder override is prioritized and deduplicated
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.forcedDecoder = "h264_rkmpp";

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands[0].kind == LinuxDecoderKind::NamedWrapper && cands[0].codecName == "h264_rkmpp");
        assert(countCodecName(cands, "h264_rkmpp") == 1);
    }
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = false;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.forcedDecoder = "h264_v4l2m2m";

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands[0].kind == LinuxDecoderKind::NamedWrapper && cands[0].codecName == "h264_v4l2m2m");
        assert(cands[1].hwApi == LinuxHwApi::Vaapi);
    }

    // 6. v4l2Override=0 suppresses v4l2m2m on non-Tegra ARM64
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.hasTegraNvdecNode = false;
        opt.hwDecodeEnabled = true;
        opt.v4l2Override = 0;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(!hasCodecName(cands, "h264_v4l2m2m"));
    }

    // 7. v4l2Override=1 enables v4l2m2m even when Tegra node is present
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.hasTegraNvdecNode = true;
        opt.hwDecodeEnabled = true;
        opt.v4l2Override = 1;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(hasCodecName(cands, "h264_v4l2m2m"));
        assert(cands[cands.size() - 2].codecName == "h264_v4l2m2m");
        assert(cands.back().kind == LinuxDecoderKind::Software);
    }

    // 8. hwDecodeEnabled=false yields software-only when no forced decoder is specified
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.hwDecodeEnabled = false;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 1);
        assert(cands[0].kind == LinuxDecoderKind::Software);
    }

    // 9. R36S / Hantro: stateless V4L2 node enables the GStreamer candidate first
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.isH265 = false;
        opt.hwDecodeEnabled = true;
        opt.hasTegraNvdecNode = false;
        opt.hasV4l2StatelessH264 = true;

        const auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands[0].kind == LinuxDecoderKind::GStreamerH264);
        assert(cands[0].codecName == "v4l2slh264dec");
        assert(cands[1].kind == LinuxDecoderKind::NamedWrapper && cands[1].codecName == "h264_nvv4l2dec");
        assert(cands.back().kind == LinuxDecoderKind::Software);

        // H.265 has no stateless GStreamer path in this backend.
        opt.isH265 = true;
        const auto hevc = buildLinuxDecoderCandidates(opt);
        for (const auto& c : hevc) {
            assert(c.kind != LinuxDecoderKind::GStreamerH264);
        }
    }

    // 10. Explicit R36S decoder selection + software spelling
    {
        LinuxDecoderProbeOptions opt;
        opt.isArm = true;
        opt.hwDecodeEnabled = true;
        opt.forcedDecoder = "v4l2sl";
        auto cands = buildLinuxDecoderCandidates(opt);
        assert(cands[0].kind == LinuxDecoderKind::GStreamerH264);

        opt.forcedDecoder = "software";
        cands = buildLinuxDecoderCandidates(opt);
        assert(cands.size() == 1);
        assert(cands[0].kind == LinuxDecoderKind::Software);
    }

    // 11. PipelineStatsSnapshot defaults for decoder telemetry
    {
        VideoPipeline pipe;
        const auto st0 = pipe.stats();
        assert(!st0.hardwareDecode);
        assert(st0.decoderLabel.empty());
        pipe.start(1280, 720, 60);
        const auto st1 = pipe.stats();
        assert(!st1.hardwareDecode);
        assert(st1.decoderLabel.empty());
        pipe.stop();
    }

    // 12. GStreamer GstStateChangeReturn: 0 is FAILURE; 1/2/3 (SUCCESS/ASYNC/NO_PREROLL) succeed.
    {
        assert(!gstStateChangeSucceeded(0));
        assert(gstStateChangeSucceeded(1));
        assert(gstStateChangeSucceeded(2));
        assert(gstStateChangeSucceeded(3));
    }

#if defined(__linux__) && defined(LEVELUP_TEST_DYNAMIC_GSTREAMER)
    // 13. Dynamic GStreamer symbol resolution must succeed against real shared
    // libraries on Linux without failing on nonexistent symbols such as
    // gst_app_src_set_do_timestamp, and missing host libraries must fail safely
    // without crashing on dlerror().
    {
        std::string gstErr;
        const bool ok = GstH264Decoder::probeAvailability(&gstErr);
        assert(gstErr.find("missing GStreamer symbol") == std::string::npos);
        if (!ok) {
            std::cerr << "GstH264Decoder::probeAvailability failed: " << gstErr << "\n";
            assert(!gstErr.empty());
            void* hCore = dlopen("libgstreamer-1.0.so.0", RTLD_LAZY);
            void* hApp = dlopen("libgstapp-1.0.so.0", RTLD_LAZY);
            void* hGlib = dlopen("libglib-2.0.so.0", RTLD_LAZY);
            const bool hasAllHostGst = (hCore != nullptr && hApp != nullptr && hGlib != nullptr);
            assert(!hasAllHostGst);
        }
    }
#endif

    std::cout << "test_m13_hw_decoder_policy: ALL PASSED\n";
    return 0;
}
