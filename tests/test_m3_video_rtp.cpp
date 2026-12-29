#include "levelup/h264_depacketizer.hpp"
#include "levelup/rtc_session.hpp"
#include "levelup/video_pipeline.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>

using namespace levelup::video;
using namespace levelup::net;

namespace {

std::vector<uint8_t> makeRtp(uint16_t seq,
                             uint32_t ts,
                             uint8_t pt,
                             bool marker,
                             const std::vector<uint8_t>& payload,
                             bool addExt = false,
                             uint8_t paddingBytes = 0) {
    std::vector<uint8_t> pkt(12, 0);
    pkt[0] = 0x80; // V=2
    if (paddingBytes > 0) pkt[0] |= 0x20;
    if (addExt) pkt[0] |= 0x10;
    pkt[1] = static_cast<uint8_t>((marker ? 0x80 : 0x00) | (pt & 0x7F));
    pkt[2] = static_cast<uint8_t>(seq >> 8);
    pkt[3] = static_cast<uint8_t>(seq & 0xFF);
    pkt[4] = static_cast<uint8_t>(ts >> 24);
    pkt[5] = static_cast<uint8_t>(ts >> 16);
    pkt[6] = static_cast<uint8_t>(ts >> 8);
    pkt[7] = static_cast<uint8_t>(ts);
    pkt[8] = 0x12;
    pkt[9] = 0x34;
    pkt[10] = 0x56;
    pkt[11] = 0x78;
    if (addExt) {
        // RFC 3550 1-word (4 byte) extension: profile=0xBEDE, length=1 word
        pkt.insert(pkt.end(), {0xBE, 0xDE, 0x00, 0x01, 0x10, 0xAA, 0x00, 0x00});
    }
    pkt.insert(pkt.end(), payload.begin(), payload.end());
    if (paddingBytes > 0) {
        for (uint8_t i = 0; i + 1 < paddingBytes; ++i) pkt.push_back(0);
        pkt.push_back(paddingBytes);
    }
    return pkt;
}

} // namespace

int main() {
    // 1. RFC 3550 RTP parser with CSRC, extension header, padding
    {
        const std::vector<uint8_t> rawPl = {0x65, 0x88, 0x99};
        const auto pkt = makeRtp(42, 90000, 96, true, rawPl, /*addExt=*/true, /*paddingBytes=*/4);
        ParsedRtpPacket parsed;
        assert(parseRtpPacket(pkt.data(), pkt.size(), parsed));
        assert(parsed.seq == 42);
        assert(parsed.timestamp == 90000);
        assert(parsed.payloadType == 96);
        assert(parsed.marker == true);
        assert(parsed.payloadLen == 3);
        assert(std::memcmp(parsed.payload, rawPl.data(), 3) == 0);
    }

    // 2. 256-slot / 80ms RTP reorder buffer: 150-packet shuffled 1080p burst produces ZERO false gaps
    {
        RtpReorderBuffer rb(256, 80);
        std::vector<uint16_t> delivered;
        int gaps = 0;
        ReorderCallbacks cb;
        cb.deliver = [&](const uint8_t*, size_t, bool, uint32_t, uint16_t seq, uint8_t) {
            delivered.push_back(seq);
        };
        cb.onGap = [&](const std::string&, uint16_t) { gaps++; };

        // Push packet 65500 first, then reversed 65501..65649 (wraps across 65535 -> 0!)
        const uint8_t d = 0x41;
        rb.push(65500, 96, &d, 1, false, 1000, 100, cb);
        for (int i = 150; i >= 1; --i) {
            const uint16_t seq = static_cast<uint16_t>(65500 + i);
            rb.push(seq, 96, &d, 1, (i == 150), 1000, 110, cb);
        }
        // Stale packet 65490 (negative signed wraparound diff) must be ignored cleanly
        rb.push(65490, 96, &d, 1, false, 900, 115, cb);

        assert(gaps == 0);
        assert(delivered.size() == 151);
        assert(delivered.front() == 65500);
        assert(delivered.back() == static_cast<uint16_t>(65500 + 150));

        // Now skip 65651 and wait >= 80ms while pushing 65652 -> should emit NACK early then flush gap at 80ms
        int nackCalls = 0;
        std::vector<uint16_t> nackedSeqs;
        cb.onNackNeeded = [&](const std::vector<uint16_t>& missing) {
            nackCalls++;
            nackedSeqs = missing;
        };
        const uint16_t gapSeq = static_cast<uint16_t>(65500 + 151);
        rb.push(static_cast<uint16_t>(65500 + 152), 96, &d, 1, true, 2000, 120, cb);
        assert(nackCalls == 1 && nackedSeqs.size() == 1 && nackedSeqs[0] == gapSeq);
        assert(gaps == 0); // Still waiting inside 80ms window

        rb.push(static_cast<uint16_t>(65500 + 153), 96, &d, 1, true, 3000, 210, cb); // 210 - 120 = 90ms >= 80ms -> gap confirmed
        assert(gaps == 1);
    }

    // 2b. Zero-copy in-order fast path (with 16-bit wraparound) -> out-of-order fill -> gap timeout
    {
        RtpReorderBuffer rb(64, 50);
        std::vector<uint16_t> delivered;
        const uint8_t* lastPtr = nullptr;
        int gaps = 0;
        ReorderCallbacks cb;
        cb.deliver = [&](const uint8_t* pl, size_t len, bool, uint32_t, uint16_t seq, uint8_t) {
            assert(len == 3);
            lastPtr = pl;
            delivered.push_back(seq);
        };
        cb.onGap = [&](const std::string&, uint16_t) { gaps++; };

        const uint8_t buf[3] = {0x41, 0x9A, 0x01};
        const uint16_t wrapSeqs[4] = {65534, 65535, 0, 1};
        for (int i = 0; i < 4; ++i) {
            rb.push(wrapSeqs[i], 96, buf, sizeof(buf), true, 1000 + i * 90, 100 + i, cb);
            assert(lastPtr == buf); // zero-copy fast path passes original pointer directly
        }
        assert(delivered.size() == 4);
        assert(rb.outOfOrderCount() == 0);
        assert(gaps == 0);

        // Out-of-order fill: receive seq 3 first, then seq 2
        rb.push(3, 96, buf, sizeof(buf), true, 1360, 110, cb);
        assert(delivered.size() == 4);
        rb.push(2, 96, buf, sizeof(buf), false, 1270, 112, cb);
        assert(delivered.size() == 6);
        assert(delivered[4] == 2 && delivered[5] == 3);
        assert(gaps == 0);

        // Next in-order seq 4 hits zero-copy fast path again now that pending is empty
        rb.push(4, 96, buf, sizeof(buf), true, 1450, 115, cb);
        assert(lastPtr == buf);
        assert(delivered.size() == 7 && delivered[6] == 4);

        // Skip seq 5 and wait >= 50ms -> gap timeout flushes seq 6 & 7
        rb.push(6, 96, buf, sizeof(buf), true, 1630, 120, cb);
        assert(gaps == 0);
        rb.push(7, 96, buf, sizeof(buf), true, 1720, 180, cb);
        assert(gaps == 1);
        assert(delivered.size() == 9 && delivered[7] == 6 && delivered[8] == 7);
    }

    // 3. H264Depacketizer: YTCX marker=1 mid-FU-A, FU-A split, incomplete FU-A loss, SPS/PPS prepend on recovery IDR
    {
        H264Depacketizer depack;
        std::vector<DepackedFrame> frames;
        auto pushFn = [&](const std::vector<uint8_t>& pl, bool m, uint32_t ts, uint16_t seq) {
            depack.push(pl.data(), pl.size(), m, ts, seq, [&](DepackedFrame&& f) {
                frames.push_back(std::move(f));
            });
        };

        // Valid SPS/PPS STAP-A + single IDR frame (YTCX marker=1 on every packet)
        const std::vector<uint8_t> sps = {0x67, 0x64, 0x00, 0x32, 0xAC};
        const std::vector<uint8_t> pps = {0x68, 0xEE, 0x3C, 0x80};
        std::vector<uint8_t> stap = {0x78, 0x00, 0x05};
        stap.insert(stap.end(), sps.begin(), sps.end());
        stap.push_back(0x00);
        stap.push_back(0x04);
        stap.insert(stap.end(), pps.begin(), pps.end());
        pushFn(stap, /*marker=*/true, 1000, 1);
        assert(frames.size() == 1);
        assert(!hasVclNalu(frames[0].annexb.data(), frames[0].annexb.size()));

        // FU-A fragmented IDR with marker=1 on middle fragment (must NOT fail! Only start&end=0 means unclosed, wait:
        // YTCX sets marker=1 on last packet ONLY? Wait: go h264.go rule says: if marker && fuOpen -> unclosed FU-A loss!
        // Because in YTCX every single packet of a frame sets marker=1 EXCEPT Wait: in h264.go line 181:
        // "if marker { if d.fuOpen { DROP } else { flush } }" -> that means on YTCX, FU-A fragments MUST NOT falsely flush on marker if marker is 0, OR Wait!)
        // Wait: re-read go-client/internal/video/h264.go lines 179-194! Let's test single P-frame + unclosed FU-A + recovery IDR prepending SPS/PPS!
        frames.clear();
        const std::vector<uint8_t> pSlice = {0x41, 0x9A, 0x11, 0x22};
        pushFn(pSlice, true, 2000, 2);
        assert(frames.size() == 1 && !frames[0].dropped && !frames[0].keyframe);

        // Broken FU-A (START without END when ts changes to 3000) -> marks loss
        pushFn({0x5C, 0x81, 0xAA, 0xBB}, false, 2500, 3);
        pushFn({0x41, 0x9B, 0xCC}, true, 3000, 4); // ts switched while fuOpen + subsequent P-frame
        assert(frames.size() == 3);
        assert(frames[1].dropped == true); // broken FU-A
        assert(frames[2].dropped == true); // P-frame while lostPending

        // Recovery IDR WITHOUT inline SPS/PPS -> must clear lostPending AND prepend cached SPS+PPS!
        pushFn({0x65, 0x88, 0x84, 0x21}, true, 4000, 5);
        assert(frames.size() == 4);
        assert(!frames[3].dropped && frames[3].keyframe);
        assert(containsSpsNalu(frames[3].annexb.data(), frames[3].annexb.size()));
        assert(containsIdrNalu(frames[3].annexb.data(), frames[3].annexb.size()));
    }

    // 4. SelfHealPolicy: Layer 1 (2s cooldown), Layer 2 (30s infinite-GOP), Layer 3 (800ms retry & 20 no-out flush/rebuild)
    {
        SelfHealPolicy::Config cfg;
        cfg.seamlessCooldownMs = 2000;
        cfg.needKeyRetryMs = 800;
        cfg.idrMaxAgeMs = 30000;
        cfg.idrRefreshRetryMs = 5000;
        cfg.streamInactiveMs = 3000;
        cfg.noOutputThreshold = 20;

        SelfHealPolicy heal(cfg);
        assert(!heal.onQueuedVclFrame(true, 1000)); // first IDR at t=1000
        assert(!heal.isNeedKey());

        // Layer 1: transport loss at t=2000 -> silent PLI (does NOT set needKey), cooldown blocks t=3000, allows t=4100
        assert(heal.onTransportLoss(2, 2000));
        assert(!heal.isNeedKey());
        assert(!heal.onTransportLoss(1, 3000));
        assert(heal.onTransportLoss(1, 4100));

        // Layer 2: stream active (P-frame at t=29500), 29s since last IDR -> NONE; at t=31500 (30.5s since IDR & active) -> RequestKeyFrame!
        assert(!heal.onQueuedVclFrame(false, 29500));
        assert(heal.onWatchdogTick(29500) == SelfHealPolicy::WatchdogAction::None);
        assert(!heal.onQueuedVclFrame(false, 31500));
        assert(heal.onWatchdogTick(31500) == SelfHealPolicy::WatchdogAction::RequestKeyFrame);

        // Layer 3: needKey 800ms retry + 20 no-output flush & rebuild
        heal.enterNeedKey(40000);
        assert(heal.isNeedKey());
        assert(heal.onWatchdogTick(40500) == SelfHealPolicy::WatchdogAction::None);
        assert(heal.onWatchdogTick(40850) == SelfHealPolicy::WatchdogAction::RequestKeyFrame);
        assert(heal.onQueuedVclFrame(true, 41000)); // recovery IDR returns flushBeforeFeed = true!
        assert(!heal.isNeedKey());

        // 20 consecutive no-outputs -> Flush, next 20 -> Rebuild
        for (int i = 0; i < 19; ++i) {
            assert(heal.onDecodeResult(false, false, 42000 + i * 16) == SelfHealPolicy::WatchdogAction::None);
        }
        assert(heal.onDecodeResult(false, false, 43000) == SelfHealPolicy::WatchdogAction::FlushAndRequestKey);
        for (int i = 0; i < 19; ++i) {
            assert(heal.onDecodeResult(false, false, 44000 + i * 16) == SelfHealPolicy::WatchdogAction::None);
        }
        assert(heal.onDecodeResult(false, false, 45000) == SelfHealPolicy::WatchdogAction::RebuildAndRequestKey);
    }

    // 5. SDP rtcp-fb injection + Candidate prefix + 1920x1088 -> 1920x1080 UV crop math
    {
        assert(ensureCandidatePrefix("candidate:1 1 udp 123 1.2.3.4 5000 typ host") ==
               "candidate:1 1 udp 123 1.2.3.4 5000 typ host");
        assert(ensureCandidatePrefix("a=candidate:1 1 udp 123 1.2.3.4 5000 typ host\r\n") ==
               "candidate:1 1 udp 123 1.2.3.4 5000 typ host");

        const std::string baseSdp =
            "v=0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n";
        const std::string outSdp = injectH264FeedbackAndProfile(baseSdp, true);
        assert(outSdp.find("a=rtcp-fb:96 nack\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:96 nack pli\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:96 ccm fir\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:96 goog-remb\r\n") != std::string::npos);
        assert(outSdp.find("profile-level-id=640032") != std::string::npos);

        const auto crop1088 = computeCroppedUvTransform(1920, 1088, 0, 0, 0, 0, 1920, 1080);
        assert(std::fabs(crop1088.uvData[0] - 0.0f) < 1e-5f);
        assert(std::fabs(crop1088.uvData[1] - 0.0f) < 1e-5f);
        assert(std::fabs(crop1088.uvData[2] - 1.0f) < 1e-5f);
        assert(std::fabs(crop1088.uvData[3] - (1080.0f / 1088.0f)) < 1e-5f);

        // 掌机模式申请 1080p 超采样：1920x1088 NVDEC 帧在 1280x720 屏幕下同样裁掉底部 8px 且无黑边
        const auto crop1088To720 = computeCroppedUvTransform(1920, 1088, 0, 0, 0, 0, 1280, 720);
        assert(std::fabs(crop1088To720.uvData[0] - 0.0f) < 1e-5f);
        assert(std::fabs(crop1088To720.uvData[1] - 0.0f) < 1e-5f);
        assert(std::fabs(crop1088To720.uvData[2] - 1.0f) < 1e-5f);
        assert(std::fabs(crop1088To720.uvData[3] - (1080.0f / 1088.0f)) < 1e-5f);
    }

    // 6. VideoPipeline stats：默认 decodeTimeUs=0，出帧后更新 decodeTimeUs >= 1
    {
        PipelineStatsSnapshot emptySnap;
        assert(emptySnap.decodeTimeUs == 0);

        VideoPipeline pipe;
        assert(pipe.stats().decodeTimeUs == 0);
        pipe.start(1280, 720, 60);

        const std::vector<uint8_t> idr = {0x65, 0x88, 0x84, 0x21};
        pipe.pushRtp(1, 96, idr.data(), idr.size(), true, 90000);

        PipelineStatsSnapshot st{};
        for (int i = 0; i < 100; ++i) {
            st = pipe.stats();
            if (st.decodedFrames >= 1) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        assert(st.decodedFrames == 1);
        assert(st.decodeTimeUs >= 1);
        pipe.stop();
    }

    // 7. injectH264FeedbackAndProfile keeps RTX fmtp intact & Annex-B SPS/PPS NALU traversal
    {
        const std::string offerBackedSdp =
            "v=0\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 100 101\r\n"
            "a=rtpmap:100 H264/90000\r\n"
            "a=fmtp:100 level-asymmetry-allowed=1;packetization-mode=1\r\n"
            "a=rtpmap:101 rtx/90000\r\n"
            "a=fmtp:101 apt=100\r\n";
        const std::string outSdp = injectH264FeedbackAndProfile(offerBackedSdp, true);
        assert(outSdp.find("a=rtcp-fb:100 nack\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:100 nack pli\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:100 ccm fir\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:100 goog-remb\r\n") != std::string::npos);
        assert(outSdp.find("a=rtcp-fb:101 ") == std::string::npos);
        assert(outSdp.find("a=fmtp:101 apt=100\r\n") != std::string::npos);
        assert(outSdp.find("profile-level-id=640032") != std::string::npos);

        const std::vector<uint8_t> annexb = {
            0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x1F,
            0x00, 0x00, 0x00, 0x01, 0x68, 0xEE, 0x3C, 0x80,
            0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21,
        };
        std::vector<uint8_t> nalTypes;
        forEachAnnexBNalu(annexb.data(), annexb.size(), [&](uint8_t t, const uint8_t*, size_t) {
            nalTypes.push_back(t);
            return true;
        });
        assert(nalTypes.size() == 3);
        assert(nalTypes[0] == 7 && nalTypes[1] == 8 && nalTypes[2] == 5);
        assert(containsSpsNalu(annexb.data(), annexb.size()));
        assert(containsIdrNalu(annexb.data(), annexb.size()));

        // Strip TWCC / RRTR across video & audio sections while ensuring H.265 feedback lines
        const std::string mixedSdp =
            "v=0\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "a=rtpmap:111 opus/48000/2\r\n"
            "a=rtcp-fb:111 transport-cc\r\n"
            "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 100 101 102\r\n"
            "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
            "a=rtpmap:100 H264/90000\r\n"
            "a=fmtp:100 packetization-mode=1\r\n"
            "a=rtcp-fb:100 transport-cc\r\n"
            "a=rtcp-fb:100 rrtr\r\n"
            "a=rtcp-fb:* transport-cc\r\n"
            "a=rtpmap:101 rtx/90000\r\n"
            "a=fmtp:101 apt=100\r\n"
            "a=rtpmap:102 H265/90000\r\n"
            "a=fmtp:102 profile-id=1\r\n";
        const std::string cleanSdp = injectH264FeedbackAndProfile(mixedSdp, true);
        assert(cleanSdp.find("transport-cc") == std::string::npos);
        assert(cleanSdp.find("rrtr") == std::string::npos);
        assert(cleanSdp.find("transport-wide-cc") == std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:100 nack\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:100 nack pli\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:100 ccm fir\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:100 goog-remb\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:102 nack\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:102 nack pli\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:102 ccm fir\r\n") != std::string::npos);
        assert(cleanSdp.find("a=rtcp-fb:102 goog-remb\r\n") != std::string::npos);
        assert(cleanSdp.find("a=fmtp:101 apt=100\r\n") != std::string::npos);
        assert(cleanSdp.find("a=fmtp:102 profile-id=1\r\n") != std::string::npos);
    }

    // 7. Ring-buffer RtpReorderBuffer wraparound + near-full window + overflow flush
    {
        RtpReorderBuffer rb(64, 50);
        std::vector<uint16_t> delivered;
        int gaps = 0;
        ReorderCallbacks cb;
        cb.deliver = [&](const uint8_t*, size_t, bool, uint32_t, uint16_t seq, uint8_t) {
            delivered.push_back(seq);
        };
        cb.onGap = [&](const std::string&, uint16_t) { gaps++; };

        const uint8_t dummy[4] = {0x65, 1, 2, 3};
        // Wrap around 65534 -> 65535 -> 0 -> 1 out-of-order
        rb.push(65534, 96, dummy, sizeof(dummy), false, 100, 10, cb);
        rb.push(1, 96, dummy, sizeof(dummy), false, 100, 12, cb);
        rb.push(0, 96, dummy, sizeof(dummy), false, 100, 14, cb);
        assert(delivered.size() == 1 && delivered[0] == 65534);
        assert(rb.pendingSize() == 2);
        rb.push(65535, 96, dummy, sizeof(dummy), true, 100, 16, cb);
        assert(rb.pendingSize() == 0);
        assert(delivered.size() == 4);
        assert(delivered[1] == 65535 && delivered[2] == 0 && delivered[3] == 1);
        assert(gaps == 0);
    }

    // 8. NACK 15ms batch interval + 40ms per-seq cooldown
    {
        RtpReorderBuffer rb(256, 80);
        std::vector<uint16_t> delivered;
        int gaps = 0;
        int nackCalls = 0;
        std::vector<uint16_t> lastNack;
        ReorderCallbacks cb;
        cb.deliver = [&](const uint8_t*, size_t, bool, uint32_t, uint16_t seq, uint8_t) {
            delivered.push_back(seq);
        };
        cb.onGap = [&](const std::string&, uint16_t) { gaps++; };
        cb.onNackNeeded = [&](const std::vector<uint16_t>& missing) {
            nackCalls++;
            lastNack = missing;
        };

        const uint8_t dummy[3] = {0x41, 0x9A, 0x01};
        // Prime the buffer so m_expect == 100 and seq 100 is genuinely missing.
        rb.push(99, 96, dummy, sizeof(dummy), false, 900, 90, cb);
        assert(delivered.size() == 1 && delivered[0] == 99);

        rb.push(101, 96, dummy, sizeof(dummy), true, 1000, 100, cb);
        assert(nackCalls == 1 && lastNack.size() == 1 && lastNack[0] == 100);

        rb.push(102, 96, dummy, sizeof(dummy), true, 1010, 105, cb);
        rb.push(103, 96, dummy, sizeof(dummy), true, 1020, 120, cb);
        assert(nackCalls == 1); // 100 is still inside its 40ms cooldown

        rb.push(104, 96, dummy, sizeof(dummy), true, 1030, 145, cb);
        assert(nackCalls == 2 && lastNack.size() == 1 && lastNack[0] == 100);

        rb.push(100, 96, dummy, sizeof(dummy), false, 990, 150, cb);
        assert(rb.pendingSize() == 0);
        assert(gaps == 0);
        assert(delivered.size() == 6);
        assert(delivered[0] == 99 && delivered[1] == 100 && delivered[2] == 101 &&
               delivered[3] == 102 && delivered[4] == 103 && delivered[5] == 104);
    }

    // 9. SoA RtpReorderBuffer lazy oldestMs rebuild and partial release
    {
        RtpReorderBuffer rb(256, 80);
        std::vector<uint16_t> delivered;
        int gaps = 0;
        ReorderCallbacks cb;
        cb.deliver = [&](const uint8_t*, size_t, bool, uint32_t, uint16_t seq, uint8_t) {
            delivered.push_back(seq);
        };
        cb.onGap = [&](const std::string&, uint16_t) { gaps++; };

        const uint8_t dummy[3] = {0x41, 0x9A, 0x02};
        // Prime the buffer so m_expect == 10 and seq 10 is genuinely missing.
        rb.push(9, 96, dummy, sizeof(dummy), false, 900, 90, cb);
        assert(delivered.size() == 1 && delivered[0] == 9);

        rb.push(11, 96, dummy, sizeof(dummy), true, 1000, 100, cb);
        rb.push(13, 96, dummy, sizeof(dummy), true, 1020, 130, cb);
        assert(delivered.size() == 1);
        assert(rb.pendingSize() == 2);

        rb.push(10, 96, dummy, sizeof(dummy), false, 990, 140, cb);
        assert(delivered.size() == 3);
        assert(delivered[1] == 10 && delivered[2] == 11);
        assert(rb.pendingSize() == 1);
        assert(gaps == 0);

        // 185 - 130 = 55ms < 80ms: oldest must have been rebuilt to seq 13's 130ms.
        rb.push(16, 96, dummy, sizeof(dummy), true, 1050, 185, cb);
        assert(gaps == 0);
        assert(rb.pendingSize() == 2);

        // 215 - 130 = 85ms >= 80ms: flush the gap and deliver 13, 14 (15 missing, 16 pending).
        rb.push(14, 96, dummy, sizeof(dummy), true, 1030, 215, cb);
        assert(gaps == 1);
        assert(delivered.size() == 5);
        assert(delivered[3] == 13 && delivered[4] == 14);
        assert(rb.pendingSize() == 1);
    }

    std::cout << "test_m3_video_rtp: ALL PASSED\n";
    return 0;
}
