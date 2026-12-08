#include "levelup/h265_depacketizer.hpp"

#include <algorithm>
#include <cstring>

namespace levelup::video {

namespace {

constexpr uint8_t kH265NalAp = 48;
constexpr uint8_t kH265NalFu = 49;
constexpr uint8_t kH265NalVps = 32;
constexpr uint8_t kH265NalSps = 33;
constexpr uint8_t kH265NalPps = 34;

inline uint8_t naluType(const uint8_t* nalu) {
    // F(1) Type(6) LayerId高位(1) in the first byte.
    return static_cast<uint8_t>((nalu[0] >> 1) & 0x3FU);
}

inline uint16_t readU16BE(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

void appendStartCode(std::vector<uint8_t>& out) {
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x01);
}

} // namespace

bool h265IsIrapNaluType(uint8_t type) {
    // BLA_W_LP(16) .. CRA(21): all IRAP pictures restart the reference chain.
    return type >= 16 && type <= 21;
}

bool h265IsVclNaluType(uint8_t type) {
    return type <= 31;
}

void forEachH265AnnexBNalu(const uint8_t* data,
                           size_t len,
                           const std::function<bool(uint8_t type, const uint8_t* nalu, size_t naluLen)>& cb) {
    if (data == nullptr || len == 0 || !cb) {
        return;
    }

    size_t i = 0;
    size_t naluStart = SIZE_MAX;

    while (i + 2 < len) {
        const bool fourByte = (i + 3 < len) && data[i] == 0x00 && data[i + 1] == 0x00 &&
                              data[i + 2] == 0x00 && data[i + 3] == 0x01;
        const bool threeByte = data[i] == 0x00 && data[i + 1] == 0x00 && data[i + 2] == 0x01;

        if (fourByte || threeByte) {
            if (naluStart != SIZE_MAX) {
                const size_t end = i;
                while (end > naluStart && data[end - 1] == 0x00) {
                    // Trailing zero bytes belong to the next start code.
                    break;
                }
                const size_t naluLen = end - naluStart;
                if (naluLen >= 2) {
                    if (!cb(naluType(data + naluStart), data + naluStart, naluLen)) {
                        return;
                    }
                }
            }
            i += fourByte ? 4 : 3;
            naluStart = i;
            continue;
        }
        i++;
    }

    if (naluStart != SIZE_MAX && naluStart + 2 <= len) {
        const size_t naluLen = len - naluStart;
        if (naluLen >= 2) {
            cb(naluType(data + naluStart), data + naluStart, naluLen);
        }
    }
}

bool h265ContainsIrap(const uint8_t* annexb, size_t len) {
    bool found = false;
    forEachH265AnnexBNalu(annexb, len, [&](uint8_t type, const uint8_t*, size_t) {
        if (h265IsIrapNaluType(type)) {
            found = true;
            return false;
        }
        return true;
    });
    return found;
}

bool h265ContainsParamSet(const uint8_t* annexb, size_t len) {
    bool found = false;
    forEachH265AnnexBNalu(annexb, len, [&](uint8_t type, const uint8_t*, size_t) {
        if (type == kH265NalVps || type == kH265NalSps || type == kH265NalPps) {
            found = true;
            return false;
        }
        return true;
    });
    return found;
}

bool h265HasVclNalu(const uint8_t* annexb, size_t len) {
    bool found = false;
    forEachH265AnnexBNalu(annexb, len, [&](uint8_t type, const uint8_t*, size_t) {
        if (h265IsVclNaluType(type)) {
            found = true;
            return false;
        }
        return true;
    });
    return found;
}

bool h265LooksLikeRtpPayload(const uint8_t* payload, size_t len) {
    if (payload == nullptr || len < 2) {
        return false;
    }

    const uint8_t h264Type = static_cast<uint8_t>(payload[0] & 0x1FU);
    const uint8_t h265Type = static_cast<uint8_t>((payload[0] >> 1) & 0x3FU);

    // Aggregation / fragmentation headers are unambiguous between the two specs.
    if (h264Type == 24 || h264Type == 25 || h264Type == 28 || h264Type == 29) {
        return false;
    }
    if (h265Type == kH265NalAp) {
        // AP needs at least one intact [size][NAL] entry to be believed.
        if (len < 5) {
            return false;
        }
        const uint16_t sz = readU16BE(payload + 2);
        return sz >= 2 && (static_cast<size_t>(sz) + 4) <= len;
    }
    if (h265Type == kH265NalFu) {
        if (len < 4) {
            return false;
        }
        const uint8_t fu = payload[2];
        const uint8_t origType = static_cast<uint8_t>(fu & 0x3FU);
        return h265IsVclNaluType(origType) || h265IsIrapNaluType(origType);
    }

    // Single NAL: H.265 keeps LayerId/TID in the second header byte, and real
    // streams use TID >= 1. H.264 has no such byte, so this only fires when the
    // type is a plausible H.265 NAL and the TID looks sane.
    if (h265Type <= 31 && (payload[1] & 0x07U) != 0) {
        return true;
    }
    return false;
}

void H265Depacketizer::reset() {
    std::lock_guard lock(m_mu);
    m_frame.clear();
    m_started = false;
    m_fuOpen = false;
    m_frameDropped = false;
    m_lostPending = false;
    m_frameSeqOk = false;
    m_frameKey = false;
    m_frameVcl = false;
    m_hasParam = false;
}

void H265Depacketizer::markLoss() {
    std::lock_guard lock(m_mu);
    m_frameDropped = true;
    m_lostPending = true;
}

void H265Depacketizer::push(const uint8_t* payload,
                            size_t len,
                            bool marker,
                            uint32_t ts,
                            uint16_t seq,
                            const FrameCallback& onFrame) {
    std::lock_guard lock(m_mu);

    if (!m_started) {
        m_started = true;
        m_curTs = ts;
    }

    if (ts != m_curTs) {
        if (m_fuOpen) {
            m_fuOpen = false;
            m_dropped++;
            m_lostPending = true;
            const uint32_t prevTs = m_curTs;
            resetFrameLocked();
            if (onFrame) {
                DepackedFrame df;
                df.pts = prevTs;
                df.keyframe = false;
                df.dropped = true;
                onFrame(std::move(df));
            }
        } else {
            flushLocked(onFrame);
        }
        m_curTs = ts;
        m_frameSeqOk = false;
    }

    if (m_frameSeqOk && seq != static_cast<uint16_t>(m_frameSeq + 1U)) {
        m_frameDropped = true;
        m_lostPending = true;
    }
    m_frameSeq = seq;
    m_frameSeqOk = true;

    if (payload == nullptr || len < 2) {
        return;
    }

    const uint8_t type = static_cast<uint8_t>((payload[0] >> 1) & 0x3FU);

    if (type == kH265NalAp) {
        size_t off = 2;
        while (off + 2 <= len) {
            const uint16_t sz = readU16BE(payload + off);
            off += 2;
            if (sz < 2 || off + sz > len) {
                m_frameDropped = true;
                m_lostPending = true;
                break;
            }
            appendNaluLocked(payload + off, sz);
            off += sz;
        }
    } else if (type == kH265NalFu) {
        if (len < 3) {
            return;
        }
        const uint8_t fu = payload[2];
        const bool startBit = (fu & 0x80U) != 0;
        const bool endBit = (fu & 0x40U) != 0;
        const uint8_t origType = static_cast<uint8_t>(fu & 0x3FU);

        if (startBit) {
            if (m_fuOpen) {
                m_frameDropped = true;
                m_lostPending = true;
            }
            m_fuOpen = true;
            // Rebuild the original NAL header from the FU payload header.
            const uint8_t header0 = static_cast<uint8_t>((payload[0] & 0x81U) | (origType << 1));
            startNaluLocked(header0, payload[1]);
            if (len > 3) {
                m_frame.insert(m_frame.end(), payload + 3, payload + len);
            }
            if (h265IsIrapNaluType(origType)) {
                m_frameKey = true;
                m_keyFrames++;
            }
            if (h265IsVclNaluType(origType)) {
                m_frameVcl = true;
            }
        } else if (m_fuOpen) {
            if (len > 3) {
                m_frame.insert(m_frame.end(), payload + 3, payload + len);
            }
        } else {
            m_frameDropped = true;
            m_lostPending = true;
        }

        if (endBit) {
            m_fuOpen = false;
            m_naluCount++;
        }
    } else {
        appendNaluLocked(payload, len);
    }

    // YTCX marks every RTP packet with marker=1: only end the AU when no FU is open.
    if (marker) {
        if (m_fuOpen) {
            m_fuOpen = false;
            m_dropped++;
            m_lostPending = true;
            resetFrameLocked();
            if (onFrame) {
                DepackedFrame df;
                df.pts = m_curTs;
                df.keyframe = false;
                df.dropped = true;
                onFrame(std::move(df));
            }
        } else {
            flushLocked(onFrame);
        }
    }
}

void H265Depacketizer::startNaluLocked(uint8_t header0, uint8_t header1) {
    appendStartCode(m_frame);
    m_frame.push_back(header0);
    m_frame.push_back(header1);
}

void H265Depacketizer::appendNaluLocked(const uint8_t* nalu, size_t len) {
    if (nalu == nullptr || len < 2) {
        return;
    }

    const uint8_t type = naluType(nalu);
    if (type == kH265NalVps) {
        m_vps.assign(nalu, nalu + len);
        m_hasParam = true;
    } else if (type == kH265NalSps) {
        m_sps.assign(nalu, nalu + len);
        m_hasParam = true;
    } else if (type == kH265NalPps) {
        m_pps.assign(nalu, nalu + len);
        m_hasParam = true;
    } else if (h265IsIrapNaluType(type)) {
        m_keyFrames++;
        m_frameKey = true;
    }
    if (h265IsVclNaluType(type)) {
        m_frameVcl = true;
    }

    m_naluCount++;
    appendStartCode(m_frame);
    m_frame.insert(m_frame.end(), nalu, nalu + len);
}

void H265Depacketizer::resetFrameLocked() {
    m_frame.clear();
    m_frameKey = false;
    m_frameVcl = false;
    m_hasParam = false;
}

std::vector<uint8_t> H265Depacketizer::prependParamsLocked(const std::vector<uint8_t>& frame) const {
    std::vector<uint8_t> out;
    out.reserve(m_vps.size() + m_sps.size() + m_pps.size() + frame.size() + 16);

    const std::vector<uint8_t>* params[3] = {&m_vps, &m_sps, &m_pps};
    for (const auto* param : params) {
        if (!param->empty()) {
            appendStartCode(out);
            out.insert(out.end(), param->begin(), param->end());
        }
    }
    out.insert(out.end(), frame.begin(), frame.end());
    return out;
}

void H265Depacketizer::flushLocked(const FrameCallback& onFrame) {
    if (m_frame.empty()) {
        return;
    }

    std::vector<uint8_t> outFrame = std::move(m_frame);
    const bool isParamOnly = !m_frameVcl && m_hasParam;
    const bool dropped = m_frameDropped || (m_lostPending && !m_frameKey && !isParamOnly);

    if (m_frameKey && !m_frameDropped) {
        m_lostPending = false;
        if (!h265ContainsParamSet(outFrame.data(), outFrame.size()) &&
            (!m_vps.empty() || !m_sps.empty() || !m_pps.empty())) {
            outFrame = prependParamsLocked(outFrame);
        }
    } else if (dropped) {
        m_lostPending = true;
    }

    m_frameCount++;
    if (onFrame) {
        DepackedFrame df;
        df.pts = m_curTs;
        df.keyframe = m_frameKey;
        df.dropped = dropped;
        df.annexb = std::move(outFrame);
        onFrame(std::move(df));
    }

    m_frame.clear();
    m_frameDropped = false;
    m_frameKey = false;
    m_frameVcl = false;
    m_hasParam = false;
}

std::vector<uint8_t> H265Depacketizer::vps() const {
    std::lock_guard lock(m_mu);
    return m_vps;
}

std::vector<uint8_t> H265Depacketizer::sps() const {
    std::lock_guard lock(m_mu);
    return m_sps;
}

std::vector<uint8_t> H265Depacketizer::pps() const {
    std::lock_guard lock(m_mu);
    return m_pps;
}

int H265Depacketizer::naluCount() const {
    std::lock_guard lock(m_mu);
    return m_naluCount;
}

int H265Depacketizer::frameCount() const {
    std::lock_guard lock(m_mu);
    return m_frameCount;
}

int H265Depacketizer::keyFrameCount() const {
    std::lock_guard lock(m_mu);
    return m_keyFrames;
}

int H265Depacketizer::droppedCount() const {
    std::lock_guard lock(m_mu);
    return m_dropped;
}

} // namespace levelup::video
