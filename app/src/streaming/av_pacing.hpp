#pragma once

#include <cstddef>

namespace levelup::av {

enum class LlMode { Legacy = 0, Reserve = 1, Eager = 2 };

// RX ON defaults to Eager (consume any available frame immediately, drop only
// on deep backlog) which keeps latency near legacy while avoiding legacy's
// aggressive drop rules. rx-pace-hold.flag restores the 9016 Reserve policy;
// rx-pace-legacy.flag restores the 9015 zero-buffer Legacy policy.
inline LlMode selectLlMode(bool legacyFlag, bool holdFlag) {
    if (legacyFlag) return LlMode::Legacy;
    if (holdFlag) return LlMode::Reserve;
    return LlMode::Eager;
}

inline const char* llModeName(LlMode mode) {
    switch (mode) {
        case LlMode::Legacy: return "legacy";
        case LlMode::Reserve: return "hold";
        default: return "eager";
    }
}

struct EagerDropPolicy {
    static constexpr size_t kDropThreshold = 4;
    static constexpr size_t kKeepBeforePop = 2;

    size_t excessToDrop(size_t queueSize) const {
        return queueSize >= kDropThreshold ? (queueSize - kKeepBeforePop) : 0;
    }
};

// Pure decision logic for the experimental 1-frame jitter reserve in the
// low-latency latest-wins frame queue. Header-only so host tests can cover it
// without FFmpeg or AVFrame.
//
// Legacy latest-wins keeps depth 0: a single late decode output empties the
// queue (stale draw) and the following decoder burst is dropped to latest,
// which losses ~30% of fresh draws at 1020 MHz. The reserve mode keeps one
// frame in hand: present only when a second frame is already queued, hold the
// previous frame for at most kMaxHoldPops draws when the source is slower than
// the draw loop, and only drop when depth reaches kDropThreshold.
struct LlReservePolicy {
    static constexpr unsigned kMaxHoldPops = 2;
    static constexpr size_t kDropThreshold = 4;
    static constexpr size_t kKeepBeforePop = 2;

    enum class Action { Stale, Hold, Consume };

    unsigned holdPops = 0;

    void reset() { holdPops = 0; }

    Action next(size_t queueSize, bool hasBufferFrame) {
        if (queueSize == 0) {
            holdPops = 0;
            return Action::Stale;
        }
        if (!hasBufferFrame) {
            holdPops = 0;
            return Action::Consume;
        }
        if (queueSize >= 2) {
            holdPops = 0;
            return Action::Consume;
        }
        if (holdPops < kMaxHoldPops) {
            ++holdPops;
            return Action::Hold;
        }
        holdPops = 0;
        return Action::Consume;
    }

    size_t excessToDrop(size_t queueSize) const {
        return queueSize >= kDropThreshold ? (queueSize - kKeepBeforePop) : 0;
    }
};

} // namespace levelup::av
