#include "levelup/srtp_guard.hpp"
#include "streaming/av_pacing.hpp"

#include <cassert>
#include <iostream>

using levelup::rtt::SrtpReplayGuard;
using levelup::av::LlReservePolicy;

int main() {
    // 1. Only replay_old (10) / pkt_idx_old (26) count; other SRTP statuses are ignored.
    {
        SrtpReplayGuard g;
        assert(!g.onFailure(0x1234, 7, 1000));   // auth_fail
        assert(!g.onFailure(0x1234, 9, 1000));   // replay_fail
        assert(!g.onFailure(0x1234, 1, 1000));   // fail
        assert(!g.onFailure(0x1234, 10, 1000));  // first replay_old (count=1)
        assert(!g.onFailure(0, 10, 1000));       // ssrc 0 ignored
    }

    // 2. 32 replay_old failures inside 500 ms trigger one reset; cooldown blocks repeats.
    {
        SrtpReplayGuard g;
        int resets = 0;
        for (int i = 0; i < 31; ++i) {
            if (g.onFailure(0xAABBCCDD, 10, 2000 + i)) resets++;
        }
        assert(resets == 0);
        assert(g.onFailure(0xAABBCCDD, 10, 2031));  // 32nd inside window
        resets++;
        assert(resets == 1);
        for (int i = 0; i < 100; ++i) {
            if (g.onFailure(0xAABBCCDD, 26, 2100 + (i % 50))) resets++;
        }
        assert(resets == 1);  // still inside 1000 ms cooldown
        for (int i = 0; i < 32; ++i) {
            if (g.onFailure(0xAABBCCDD, 10, 3100 + i)) resets++;
        }
        assert(resets == 2);  // cooldown elapsed and new 32-failure burst
    }

    // 3. Failures spread across windows do not accumulate into a reset.
    {
        SrtpReplayGuard g;
        int resets = 0;
        for (int w = 0; w < 20; ++w) {
            for (int i = 0; i < 20; ++i) {
                if (g.onFailure(0x5, 10, w * 600 + i)) resets++;
            }
        }
        assert(resets == 0);
    }

    // 4. Per-SSRC tracking and LRU eviction with a full table.
    {
        SrtpReplayGuard g;
        for (uint32_t s = 1; s <= 4; ++s) {
            for (int i = 0; i < 10; ++i) g.onFailure(s, 10, 1000 + i);
        }
        // Touch SSRC 1 so SSRC 2 becomes least recently used, then add SSRC 5.
        g.onFailure(1, 10, 2000);
        assert(!g.onFailure(5, 10, 2100));
        for (int i = 0; i < 30; ++i) g.onFailure(5, 10, 2200 + i);
        assert(g.onFailure(5, 10, 2300));  // SSRC 5 now has its own 32-failure burst
        // SSRC 2's earlier 10 failures were evicted; it starts from zero again.
        int resets = 0;
        for (int i = 0; i < 32; ++i) {
            if (g.onFailure(2, 10, 4000 + i)) resets++;
        }
        assert(resets == 1);
    }

    // 5. Reserve pacing policy transitions.
    {
        LlReservePolicy p;
        assert(p.next(0, false) == LlReservePolicy::Action::Stale);
        assert(p.next(1, false) == LlReservePolicy::Action::Consume);  // first frame
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);
        assert(p.next(1, true) == LlReservePolicy::Action::Consume);  // bounded hold
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);     // counter reset
        assert(p.next(2, true) == LlReservePolicy::Action::Consume);
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);
        assert(p.next(3, true) == LlReservePolicy::Action::Consume);
        assert(p.next(4, true) == LlReservePolicy::Action::Consume);
    }

    // 6. Excess drop threshold and keep count.
    {
        LlReservePolicy p;
        assert(p.excessToDrop(0) == 0);
        assert(p.excessToDrop(1) == 0);
        assert(p.excessToDrop(2) == 0);
        assert(p.excessToDrop(3) == 0);
        assert(p.excessToDrop(4) == 2);
        assert(p.excessToDrop(5) == 3);
    }

    std::cout << "test_rx_9016: ALL PASSED\n";
    return 0;
}
