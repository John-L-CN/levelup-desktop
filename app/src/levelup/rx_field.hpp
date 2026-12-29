#pragma once

#include <cstdint>

namespace levelup::field {

// UI-thread only. Count fresh frame draws, not redraws of the previous frame.
// Retain lastFresh across windows so a freeze crossing a boundary stays visible.
struct DrawWindow {
    int64_t start = -1, lastFresh = -1, maxGap = 0;
    unsigned fresh = 0, draws = 0, stalls = 0;

    bool record(int64_t now, bool consumed) {
        if (start < 0) {
            if (!consumed) return false;
            start = now;
        }
        ++draws;
        if (lastFresh >= 0 && now - lastFresh > maxGap) maxGap = now - lastFresh;
        if (consumed) {
            if (lastFresh >= 0 && now - lastFresh >= 100000) ++stalls;
            lastFresh = now;
            ++fresh;
        }
        return now - start >= 5000000;
    }

    void advance(int64_t now) {
        start = now;
        fresh = draws = stalls = 0;
        maxGap = 0;
    }
};

} // namespace levelup::field
