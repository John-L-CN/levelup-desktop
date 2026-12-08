#pragma once

#include "levelup/h264_depacketizer.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace levelup::video {

/// RFC 7798 H.265 (HEVC) NAL unit type helpers (ITU-T H.265 Table 7-1).
/// NAL type lives in bits 6..1 of the first header byte.
bool h265IsIrapNaluType(uint8_t type);
bool h265IsVclNaluType(uint8_t type);

/// Annex-B scan helpers (H.265 NAL types are 6 bits wide, so the H.264 helpers
/// cannot be reused).
void forEachH265AnnexBNalu(const uint8_t* data,
                           size_t len,
                           const std::function<bool(uint8_t type, const uint8_t* nalu, size_t naluLen)>& cb);
bool h265ContainsIrap(const uint8_t* annexb, size_t len);
bool h265ContainsParamSet(const uint8_t* annexb, size_t len);

/// True when the Annex-B buffer carries at least one VCL (slice) NAL.
bool h265HasVclNalu(const uint8_t* annexb, size_t len);

/// Heuristic: does this RTP payload look like RFC 7798 H.265 rather than
/// RFC 6184 H.264? Deterministic for AP/FU (48/49 vs 24/28); for single NAL
/// packets it relies on the H.265 two-byte header having a non-zero TID plus a
/// sane aggregation layout. Used only when the client asked for HEVC output.
bool h265LooksLikeRtpPayload(const uint8_t* payload, size_t len);

/// RFC 7798 H.265 RTP depacketizer: Single NAL / AP (type 48) / FU (type 49),
/// with VPS/SPS/PPS caching and the same YTCX marker=1 AU semantics as
/// H264Depacketizer (marker is set on every packet, so an open FU still wins).
class H265Depacketizer {
  public:
    using FrameCallback = std::function<void(DepackedFrame&& frame)>;

    void reset();
    void markLoss();

    void push(const uint8_t* payload,
              size_t len,
              bool marker,
              uint32_t ts,
              uint16_t seq,
              const FrameCallback& onFrame);

    std::vector<uint8_t> vps() const;
    std::vector<uint8_t> sps() const;
    std::vector<uint8_t> pps() const;

    int naluCount() const;
    int frameCount() const;
    int keyFrameCount() const;
    int droppedCount() const;

  private:
    void startNaluLocked(uint8_t header0, uint8_t header1);
    void appendNaluLocked(const uint8_t* nalu, size_t len);
    void resetFrameLocked();
    void flushLocked(const FrameCallback& onFrame);
    std::vector<uint8_t> prependParamsLocked(const std::vector<uint8_t>& frame) const;

    mutable std::mutex m_mu;
    uint32_t m_curTs = 0;
    std::vector<uint8_t> m_frame;
    bool m_started = false;
    bool m_fuOpen = false;
    bool m_frameDropped = false;
    bool m_lostPending = false;
    uint16_t m_frameSeq = 0;
    bool m_frameSeqOk = false;

    bool m_frameKey = false;
    bool m_frameVcl = false;
    bool m_hasParam = false;

    std::vector<uint8_t> m_vps;
    std::vector<uint8_t> m_sps;
    std::vector<uint8_t> m_pps;

    int m_naluCount = 0;
    int m_frameCount = 0;
    int m_keyFrames = 0;
    int m_dropped = 0;
};

} // namespace levelup::video
