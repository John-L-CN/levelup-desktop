// M12: RFC 7798 H.265 RTP depacketizer (single NAL / AP / FU), parameter-set
// cache and the YTCX marker=1 semantics that H264Depacketizer also implements.
//
// Build (host, no borealis/FFmpeg needed):
//   g++ -std=c++20 -Iapp/src tests/test_m12_h265_rtp.cpp \
//       app/src/levelup/h265_depacketizer.cpp -o t_m12 && ./t_m12

#include "levelup/h265_depacketizer.hpp"

#include <cstdint>
#include <iostream>
#include <vector>

using namespace levelup::video;

namespace {

int g_failures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        std::cout << "  FAIL: " << what << "\n";
        g_failures++;
    }
}

/// Builds a minimal H.265 NAL of the given type with `bodyBytes` payload bytes.
std::vector<uint8_t> makeNal(uint8_t type, size_t bodyBytes, uint8_t fill = 0xA5) {
    std::vector<uint8_t> nal;
    nal.push_back(static_cast<uint8_t>((type & 0x3F) << 1)); // F=0, Type, LayerId hi=0
    nal.push_back(0x01);                                     // LayerId lo=0, TID=1
    nal.insert(nal.end(), bodyBytes, fill);
    return nal;
}

std::vector<uint8_t> withStartCode(const std::vector<uint8_t>& nal) {
    std::vector<uint8_t> out{0x00, 0x00, 0x00, 0x01};
    out.insert(out.end(), nal.begin(), nal.end());
    return out;
}

struct Collected {
    std::vector<DepackedFrame> frames;
};

H265Depacketizer::FrameCallback collector(Collected& sink) {
    return [&sink](DepackedFrame&& f) { sink.frames.push_back(std::move(f)); };
}

/// FU payload: [payload header(2)][FU header(1)][chunk of the NAL body].
/// RFC 7798: the payload header carries the FU NAL type (49); the original NAL
/// type travels in the FU header.
std::vector<uint8_t> fuPacket(uint8_t type, bool start, bool end,
                              const std::vector<uint8_t>& chunk) {
    std::vector<uint8_t> p;
    p.push_back(static_cast<uint8_t>(49 << 1)); // F=0, Type=49 (FU), LayerId hi=0
    p.push_back(0x01);
    p.push_back(static_cast<uint8_t>((start ? 0x80 : 0x00) | (end ? 0x40 : 0x00) | (type & 0x3F)));
    p.insert(p.end(), chunk.begin(), chunk.end());
    return p;
}

void testSingleNalWithParamSets() {
    std::cout << "single NAL: VPS/SPS/PPS + IDR\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto vps = makeNal(32, 4, 0x11);
    const auto sps = makeNal(33, 6, 0x22);
    const auto pps = makeNal(34, 3, 0x33);
    const auto idr = makeNal(19, 12, 0x44);

    dep.push(vps.data(), vps.size(), false, 100, 1, cb);
    dep.push(sps.data(), sps.size(), false, 100, 2, cb);
    dep.push(pps.data(), pps.size(), false, 100, 3, cb);
    dep.push(idr.data(), idr.size(), true, 100, 4, cb);

    check(sink.frames.size() == 1, "one frame flushed");
    if (sink.frames.size() == 1) {
        const auto& f = sink.frames[0];
        check(f.keyframe, "IDR frame is flagged keyframe");
        check(!f.dropped, "IDR frame is not dropped");
        check(f.annexb.size() == vps.size() + sps.size() + pps.size() + idr.size() + 4 * 4,
              "frame carries all three parameter sets inline");
        check(h265ContainsParamSet(f.annexb.data(), f.annexb.size()), "param sets present");
        check(h265ContainsIrap(f.annexb.data(), f.annexb.size()), "IRAP present");
    }
    check(dep.vps().size() == vps.size(), "VPS cached");
    check(dep.sps().size() == sps.size(), "SPS cached");
    check(dep.pps().size() == pps.size(), "PPS cached");
    check(dep.keyFrameCount() == 1, "one key frame counted");
}

void testParamSetPrependOnLaterKeyframe() {
    std::cout << "later IRAP without inline param sets gets them prepended\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto vps = makeNal(32, 4, 0x11);
    const auto sps = makeNal(33, 6, 0x22);
    const auto pps = makeNal(34, 3, 0x33);
    dep.push(vps.data(), vps.size(), false, 10, 1, cb);
    dep.push(sps.data(), sps.size(), false, 10, 2, cb);
    dep.push(pps.data(), pps.size(), false, 10, 3, cb);
    check(sink.frames.empty(), "parameter-set packets alone produce no frame");

    const auto cra = makeNal(21, 10, 0x55); // CRA, an IRAP type
    dep.push(cra.data(), cra.size(), true, 20, 4, cb);

    // The parameter-set packets form their own AU, which the ts change flushes
    // first (same as H264Depacketizer).
    check(sink.frames.size() == 2, "parameter-set AU then the CRA AU");
    if (sink.frames.size() == 2) {
        check(!sink.frames[0].keyframe, "parameter-set AU is not a keyframe");
        check(sink.frames[1].keyframe, "CRA flagged keyframe");
        check(sink.frames[1].annexb.size() == cra.size() + vps.size() + sps.size() + pps.size() + 16,
              "cached parameter sets prepended");
    }
}

void testFuReassembly() {
    std::cout << "FU: three fragments rebuild the original NAL\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto idr = makeNal(19, 30, 0x66); // 2-byte header + 30 body bytes
    const std::vector<uint8_t> body(idr.begin() + 2, idr.end());
    const size_t part = (body.size() + 2) / 3;

    const auto p1 = fuPacket(19, true, false, std::vector<uint8_t>(body.begin(), body.begin() + part));
    const auto p2 = fuPacket(19, false, false,
                             std::vector<uint8_t>(body.begin() + part, body.begin() + 2 * part));
    const auto p3 = fuPacket(19, false, true, std::vector<uint8_t>(body.begin() + 2 * part, body.end()));

    dep.push(p1.data(), p1.size(), false, 7, 1, cb);
    dep.push(p2.data(), p2.size(), false, 7, 2, cb);
    dep.push(p3.data(), p3.size(), true, 7, 3, cb);

    check(sink.frames.size() == 1, "one frame from FU");
    if (sink.frames.size() == 1) {
        check(sink.frames[0].annexb == withStartCode(idr),
              "reassembled bytes match single-delivery bytes");
        check(sink.frames[0].keyframe, "FU IRAP flagged keyframe");
        check(!sink.frames[0].dropped, "complete FU is not dropped");
    }
    check(dep.naluCount() == 1, "one NAL counted for the FU");
}

void testApAggregation() {
    std::cout << "AP: two aggregated NALs in one packet\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto vps = makeNal(32, 3, 0x77);
    const auto idr = makeNal(20, 8, 0x88); // IDR_N_LP

    std::vector<uint8_t> ap;
    ap.push_back(static_cast<uint8_t>(48 << 1)); // AP payload header
    ap.push_back(0x01);
    auto pushNal = [&ap](const std::vector<uint8_t>& nal) {
        ap.push_back(static_cast<uint8_t>(nal.size() >> 8));
        ap.push_back(static_cast<uint8_t>(nal.size() & 0xFF));
        ap.insert(ap.end(), nal.begin(), nal.end());
    };
    pushNal(vps);
    pushNal(idr);

    dep.push(ap.data(), ap.size(), true, 30, 1, cb);
    check(sink.frames.size() == 1, "one frame from AP");
    if (sink.frames.size() == 1) {
        check(sink.frames[0].keyframe, "AP with IDR_N_LP flagged keyframe");
        check(sink.frames[0].annexb.size() == vps.size() + idr.size() + 8, "both NALs present");
    }
    check(dep.naluCount() == 2, "two NALs counted");
}

void testFuInterruptedByTimestampChange() {
    std::cout << "FU cut by a new timestamp yields a dropped frame\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto p1 = fuPacket(19, true, false, std::vector<uint8_t>(10, 0x01));
    dep.push(p1.data(), p1.size(), false, 100, 1, cb);
    const auto other = makeNal(1, 4, 0x02); // TRAIL_R
    dep.push(other.data(), other.size(), true, 200, 2, cb);

    check(sink.frames.size() == 2, "dropped frame reported, then the new frame");
    if (sink.frames.size() == 2) {
        check(sink.frames[0].dropped, "first frame marked dropped");
        check(!sink.frames[0].keyframe, "dropped frame is not a keyframe");
        // Reference chain is broken: non-key frames stay dropped until an IRAP
        // arrives, otherwise the decoder would paint garbage.
        check(sink.frames[1].dropped, "non-key frame after the gap stays dropped");
        check(!sink.frames[1].keyframe, "the follow-up frame is not a keyframe");
    }
    check(dep.droppedCount() == 1, "dropped counter incremented");
}

void testMarkLossDropsNonKeyFrame() {
    std::cout << "markLoss drops the next non-key frame\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    dep.markLoss();
    const auto trail = makeNal(1, 6, 0x03);
    dep.push(trail.data(), trail.size(), true, 5, 1, cb);
    check(sink.frames.size() == 1, "frame flushed");
    if (sink.frames.size() == 1) {
        check(sink.frames[0].dropped, "non-key frame after loss is dropped");
    }
}

void testEarlyMarkerWithOpenFu() {
    std::cout << "marker=1 while a FU is open is treated as a broken AU\n";
    H265Depacketizer dep;
    Collected sink;
    auto cb = collector(sink);
    const auto idr = makeNal(19, 16, 0x09);
    const std::vector<uint8_t> body(idr.begin() + 2, idr.end());
    const auto p1 = fuPacket(19, true, false, std::vector<uint8_t>(body.begin(), body.begin() + 4));

    // YTCX stamps marker=1 on every packet, so a mid-FU marker means the AU is lost.
    dep.push(p1.data(), p1.size(), true, 42, 1, cb);
    check(sink.frames.size() == 1, "broken AU flushed");
    if (sink.frames.size() == 1) {
        check(sink.frames[0].dropped, "broken AU marked dropped");
        check(sink.frames[0].annexb.empty(), "no partial NAL leaked to the decoder");
    }
    check(dep.droppedCount() == 1, "dropped counter incremented");
}

void testHelpers() {
    std::cout << "type helpers\n";
    check(h265IsIrapNaluType(16) && h265IsIrapNaluType(19) && h265IsIrapNaluType(21), "IRAP range");
    check(!h265IsIrapNaluType(15) && !h265IsIrapNaluType(22), "outside IRAP range");
    check(h265IsVclNaluType(0) && h265IsVclNaluType(31), "VCL range");
    check(!h265IsVclNaluType(32) && !h265IsVclNaluType(34), "parameter sets are not VCL");

    const auto sps = makeNal(33, 5, 0x10);
    const auto buf = withStartCode(sps);
    check(h265ContainsParamSet(buf.data(), buf.size()), "SPS recognised");
    check(!h265ContainsIrap(buf.data(), buf.size()), "SPS is not IRAP");

    const auto idr = makeNal(19, 5, 0x10);
    const auto idrBuf = withStartCode(idr);
    check(h265ContainsIrap(idrBuf.data(), idrBuf.size()), "IDR recognised");
}

void testPayloadSniffing() {
    std::cout << "RTP payload sniffing (H.265 vs H.264)\n";
    // H.264 FU-A (type 28) and STAP-A (type 24) must never be taken for H.265.
    const std::vector<uint8_t> h264Fua{0x7C, 0x85, 0x11, 0x22, 0x33, 0x44};
    const std::vector<uint8_t> h264StapA{0x78, 0x00, 0x05, 0x65, 0x11, 0x22, 0x33, 0x44};
    check(!h265LooksLikeRtpPayload(h264Fua.data(), h264Fua.size()), "H.264 FU-A rejected");
    check(!h265LooksLikeRtpPayload(h264StapA.data(), h264StapA.size()), "H.264 STAP-A rejected");

    // H.264 IDR single NAL: NRI=3, type=5 -> 0x65, second byte is slice data.
    const std::vector<uint8_t> h264Idr{0x65, 0x88, 0x84, 0x00};
    check(!h265LooksLikeRtpPayload(h264Idr.data(), h264Idr.size()), "H.264 IDR single NAL rejected");

    // H.265 single NAL IDR: header 0x26 0x01 (TID=1).
    const std::vector<uint8_t> h265Idr{0x26, 0x01, 0xAF, 0x01};
    check(h265LooksLikeRtpPayload(h265Idr.data(), h265Idr.size()), "H.265 single NAL accepted");

    // H.265 FU with S bit set and a legal NAL type.
    const std::vector<uint8_t> h265Fu{0x62, 0x01, 0x93, 0xAA, 0xBB};
    check(h265LooksLikeRtpPayload(h265Fu.data(), h265Fu.size()), "H.265 FU accepted");

    // H.265 AP with one plausible [size][NAL] entry.
    const std::vector<uint8_t> h265Ap{0x60, 0x01, 0x00, 0x04, 0x40, 0x01, 0x22, 0x33};
    check(h265LooksLikeRtpPayload(h265Ap.data(), h265Ap.size()), "H.265 AP accepted");
    // Truncated AP must be rejected.
    const std::vector<uint8_t> h265ApShort{0x60, 0x01, 0x00, 0x40, 0x01};
    check(!h265LooksLikeRtpPayload(h265ApShort.data(), h265ApShort.size()), "truncated AP rejected");

    const auto idrAnnexB = withStartCode(makeNal(19, 4, 0x01));
    check(h265HasVclNalu(idrAnnexB.data(), idrAnnexB.size()), "Annex-B IDR carries a VCL NAL");
    const auto spsAnnexB = withStartCode(makeNal(33, 4, 0x01));
    check(!h265HasVclNalu(spsAnnexB.data(), spsAnnexB.size()), "Annex-B SPS carries no VCL NAL");
}

} // namespace

int main() {
    std::cout << "== M12 H.265 RTP depacketizer ==\n";
    testSingleNalWithParamSets();
    testParamSetPrependOnLaterKeyframe();
    testFuReassembly();
    testApAggregation();
    testFuInterruptedByTimestampChange();
    testMarkLossDropsNonKeyFrame();
    testEarlyMarkerWithOpenFu();
    testPayloadSniffing();
    testHelpers();

    if (g_failures == 0) {
        std::cout << "M12 OK\n";
        return 0;
    }
    std::cout << "M12 FAILED (" << g_failures << " checks)\n";
    return 1;
}
