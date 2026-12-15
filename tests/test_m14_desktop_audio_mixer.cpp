// M14: shared desktop audio mixer ring buffer (host, no SDL).
//
// g++ -std=c++20 -DLEVELUP_HOST_TEST -Iapp/src \
//     tests/test_m14_desktop_audio_mixer.cpp \
//     app/src/levelup/desktop_audio_mixer.cpp -pthread -o t_m14 && ./t_m14

#include "levelup/desktop_audio_mixer.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace levelup::audio;

int main() {
    // 1. Basic stereo push/pop preserves interleaving and zero-fills underruns.
    {
        StereoRingBuffer ring(256);
        const std::vector<int16_t> src = {100, -100, 200, -200, 300, -300};
        assert(ring.push(src.data(), 3) == 3);
        assert(ring.size() == 3);
        int16_t out[10] = {};
        assert(ring.popWrite(out, 5) == 3);
        assert(out[0] == 100 && out[1] == -100);
        assert(out[2] == 200 && out[3] == -200);
        assert(out[4] == 300 && out[5] == -300);
        assert(out[6] == 0 && out[7] == 0 && out[8] == 0 && out[9] == 0);
        assert(ring.size() == 0);
    }

    // 2. Game and UI SFX mix into the same device, saturating rather than wrapping.
    {
        StereoRingBuffer game(256);
        StereoRingBuffer sfx(256);
        const std::vector<int16_t> g = {1000, -1000, 30000, -30000};
        const std::vector<int16_t> s = {500, 500, 10000, -10000};
        assert(game.push(g.data(), 2) == 2);
        assert(sfx.push(s.data(), 2) == 2);
        int16_t out[4] = {};
        DesktopAudioMixer::mixInto(game, sfx, out, 2);
        assert(out[0] == 1500 && out[1] == -500);
        assert(out[2] == 32767 && out[3] == -32768);
        assert(game.size() == 0 && sfx.size() == 0);
    }

    // 3. SFX adds on top of a longer game buffer without truncating it.
    {
        StereoRingBuffer game(256);
        StereoRingBuffer sfx(256);
        const std::vector<int16_t> g = {100, 100, 200, 200, 300, 300, 400, 400};
        const std::vector<int16_t> s = {50, -50};
        game.push(g.data(), 4);
        sfx.push(s.data(), 1);
        int16_t out[8] = {};
        DesktopAudioMixer::mixInto(game, sfx, out, 4);
        assert(out[0] == 150 && out[1] == 50);
        assert(out[2] == 200 && out[3] == 200);
        assert(out[6] == 400 && out[7] == 400);
        assert(game.size() == 0 && sfx.size() == 0);
    }

    // 4. Overflow drops new frames, clear discards queued audio, wraparound stays ordered.
    {
        StereoRingBuffer ring(256);
        std::vector<int16_t> big(256 * 2);
        for (size_t i = 0; i < 256; ++i) {
            big[i * 2] = static_cast<int16_t>(i);
            big[i * 2 + 1] = static_cast<int16_t>(i + 1);
        }
        assert(ring.push(big.data(), 256) == 256);
        assert(ring.push(big.data(), 10) == 0);
        int16_t out[512] = {};
        assert(ring.popWrite(out, 256) == 256);
        assert(out[0] == 0 && out[1] == 1);
        assert(out[510] == 255 && out[511] == 256);

        for (int round = 0; round < 1000; ++round) {
            int16_t frame[2] = {static_cast<int16_t>(round), static_cast<int16_t>(-round)};
            int16_t got[2] = {};
            assert(ring.push(frame, 1) == 1);
            assert(ring.popWrite(got, 1) == 1);
            assert(got[0] == frame[0] && got[1] == frame[1]);
        }

        int16_t frame[2] = {7, 8};
        assert(ring.push(frame, 1) == 1);
        ring.clear();
        assert(ring.size() == 0);
        assert(ring.popWrite(out, 1) == 0);
    }

    // 5. A producer trim request drops the oldest frames on the next pop, so a
    // backlogged ring can be trimmed without clearing every buffered sample.
    {
        StereoRingBuffer ring(64);
        std::vector<int16_t> src;
        for (int i = 0; i < 5; ++i) {
            src.push_back(static_cast<int16_t>(i * 10));
            src.push_back(static_cast<int16_t>(-i * 10));
        }
        assert(ring.push(src.data(), 5) == 5);
        ring.requestDiscard(2);
        assert(ring.size() == 5); // applied by the consumer on the next pop
        int16_t out[12] = {};
        assert(ring.popWrite(out, 6) == 3);
        assert(out[0] == 20 && out[1] == -20);
        assert(out[4] == 40 && out[5] == -40);
        assert(out[6] == 0 && out[7] == 0);
        assert(ring.size() == 0);
    }

    // 6. Host-test mixer entry points exist and the singleton starts without SDL.
    {
        auto& mixer = DesktopAudioMixer::instance();
        assert(mixer.ensureStarted());
        const int16_t pcm[4] = {10, 20, 30, 40};
        mixer.queueGame(pcm, 2);
        assert(mixer.gameQueuedFrames() == 2);
        mixer.queueSfx(pcm, 2);
        assert(mixer.sfxQueuedFrames() == 2);
        mixer.clearGame();
        mixer.clearSfx();
        assert(mixer.gameQueuedFrames() == 0 && mixer.sfxQueuedFrames() == 0);
        mixer.shutdown();
    }

    std::cout << "test_m14_desktop_audio_mixer: ALL PASSED\n";
    return 0;
}
