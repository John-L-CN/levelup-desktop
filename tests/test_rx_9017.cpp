#include "levelup/srtp_guard.hpp"
#include "streaming/av_pacing.hpp"

#include <cassert>
#include <iostream>
#include <string>

using levelup::av::EagerDropPolicy;
using levelup::av::LlMode;
using levelup::av::LlReservePolicy;

int main() {
    // 1. Flag selection: legacy wins over hold; default is Eager.
    {
        assert(levelup::av::selectLlMode(false, false) == LlMode::Eager);
        assert(levelup::av::selectLlMode(false, true) == LlMode::Reserve);
        assert(levelup::av::selectLlMode(true, false) == LlMode::Legacy);
        assert(levelup::av::selectLlMode(true, true) == LlMode::Legacy);
        assert(std::string(levelup::av::llModeName(LlMode::Eager)) == "eager");
        assert(std::string(levelup::av::llModeName(LlMode::Reserve)) == "hold");
        assert(std::string(levelup::av::llModeName(LlMode::Legacy)) == "legacy");
    }

    // 2. Eager policy consumes immediately; drops only on depth >= 4 down to 2.
    {
        EagerDropPolicy p;
        assert(p.excessToDrop(0) == 0);
        assert(p.excessToDrop(1) == 0);
        assert(p.excessToDrop(2) == 0);
        assert(p.excessToDrop(3) == 0);
        assert(p.excessToDrop(4) == 2);
        assert(p.excessToDrop(5) == 3);
        assert(p.excessToDrop(6) == 4);
    }

    // 3. 9016 hold policy still reachable through rx-pace-hold.flag.
    {
        LlReservePolicy p;
        assert(p.next(0, true) == LlReservePolicy::Action::Stale);
        assert(p.next(1, false) == LlReservePolicy::Action::Consume);
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);
        assert(p.next(1, true) == LlReservePolicy::Action::Hold);
        assert(p.next(1, true) == LlReservePolicy::Action::Consume);
        assert(p.next(2, true) == LlReservePolicy::Action::Consume);
    }

    // 4. Replay guard unaffected by pacing mode change.
    {
        levelup::rtt::SrtpReplayGuard g;
        assert(!g.onFailure(0x1234, 10, 1000));
        for (int i = 0; i < 30; ++i) g.onFailure(0x1234, 10, 1000 + i);
        assert(g.onFailure(0x1234, 10, 1031));
    }

    std::cout << "test_rx_9017: ALL PASSED\n";
    return 0;
}
