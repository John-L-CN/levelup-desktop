#pragma once

#include <cstdint>

namespace levelup::rtt {

// Pure per-SSRC burst detector for libsrtp inbound replay-window failures.
// srtp_unprotect() returns replay_old (10) or pkt_idx_old (26) when a packet
// index is older than the configured window; libdatachannel does not label
// those separately, so they land in its "unknown libSRTP failure" counter.
// When one SSRC keeps failing within a short window the caller removes the
// cached SSRC stream so the next packet is cloned from the inbound template
// with a fresh replay database (same key, no DTLS renegotiation).
struct SrtpReplayGuard {
    static constexpr int kReplayOld = 10;
    static constexpr int kPktIdxOld = 26;
    static constexpr uint32_t kResetFails = 32;
    static constexpr int64_t kWindowMs = 500;
    static constexpr int64_t kMinResetIntervalMs = 1000;
    static constexpr int kSlots = 4;

    struct Slot {
        uint32_t ssrc = 0;
        int64_t windowStartMs = 0;
        uint32_t fails = 0;
        int64_t lastResetMs = -1;
        int64_t lastUsedMs = -1;
    };

    Slot slots[kSlots]{};

    static bool isReplayStatus(int status) {
        return status == kReplayOld || status == kPktIdxOld;
    }

    // Returns true when the caller should remove the SRTP stream for ssrc.
    bool onFailure(uint32_t ssrc, int status, int64_t nowMs) {
        if (!isReplayStatus(status) || ssrc == 0) {
            return false;
        }
        Slot* slot = nullptr;
        Slot* victim = &slots[0];
        for (auto& s : slots) {
            if (s.ssrc == ssrc) {
                slot = &s;
                break;
            }
            if (s.ssrc == 0) {
                slot = &s;
                break;
            }
            if (s.lastUsedMs < victim->lastUsedMs) {
                victim = &s;
            }
        }
        if (!slot) {
            slot = victim;
            *slot = Slot{};
        }
        if (slot->ssrc == 0) {
            slot->ssrc = ssrc;
        }
        slot->lastUsedMs = nowMs;
        if (slot->windowStartMs == 0 || nowMs - slot->windowStartMs >= kWindowMs) {
            slot->windowStartMs = nowMs;
            slot->fails = 0;
        }
        slot->fails++;
        if (slot->fails >= kResetFails &&
            (slot->lastResetMs < 0 || nowMs - slot->lastResetMs >= kMinResetIntervalMs)) {
            slot->lastResetMs = nowMs;
            slot->fails = 0;
            slot->windowStartMs = nowMs;
            return true;
        }
        return false;
    }

    void reset() {
        for (auto& s : slots) {
            s = Slot{};
        }
    }
};

} // namespace levelup::rtt
