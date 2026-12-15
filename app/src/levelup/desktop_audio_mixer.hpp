#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <vector>

#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#if defined(__SDL3__)
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#endif
#endif

namespace levelup::audio {

/// Lock-free single-producer / single-consumer ring of interleaved stereo S16
/// frames. Producers (Opus feeder / UI thread) push, one SDL audio callback pops.
/// The capacity is rounded up to a power of two.
class StereoRingBuffer {
  public:
    static constexpr size_t kNoTrim = std::numeric_limits<size_t>::max();

    explicit StereoRingBuffer(size_t requestedFrames = 48000);

    /// Copies as many frames as fit and returns the number written.
    size_t push(const int16_t* interleaved, size_t frames);

    /// Writes up to `frames` frames, zero-filling the rest. Returns frames copied.
    size_t popWrite(int16_t* dst, size_t frames);

    /// Saturating-mixes up to `frames` frames on top of `dst`. Returns frames mixed.
    size_t popAdd(int16_t* dst, size_t frames);

    /// Asks the consumer side to discard up to `frames` oldest queued frames.
    /// Only the audio callback touches m_read, so producers use this request
    /// instead of mutating the consumer index directly.
    void requestDiscard(size_t frames);

    /// Idempotent trim target: asks the consumer to discard oldest frames so
    /// no more than `keepFrames` remain queued before the next pop. Repeated
    /// producer calls before the next audio callback overwrite rather than sum.
    void requestTrimTo(size_t keepFrames);

    void clear();
    size_t size() const;
    size_t capacity() const { return m_capacity; }

  private:
    void applyPendingDiscard();
    std::vector<int16_t> m_samples; // frames * 2
    size_t m_capacity = 0;
    std::atomic<size_t> m_read{0};
    std::atomic<size_t> m_write{0};
    std::atomic<size_t> m_discardRequest{0};
    std::atomic<size_t> m_trimToFrames{kNoTrim};
};

/// One process-wide SDL playback device shared by game audio and UI sounds.
///
/// Gizlet OS exposes a single hardware PCM (rk817, one playback subdevice) and
/// has no PulseAudio/PipeWire. Opening a second SDL device overflows/fails, so
/// both streams are mixed here in software before reaching the one device.
class DesktopAudioMixer {
  public:
    static DesktopAudioMixer& instance();

    /// Opens the playback device on first use (idempotent).
    bool ensureStarted();
    void shutdown();

    void queueGame(const int16_t* interleaved, size_t frames);
    void queueSfx(const int16_t* interleaved, size_t frames);
    void clearGame();
    void trimGameTo(size_t keepFrames);
    void setGamePrebufferFrames(size_t frames);
    void resetGameStats();
    void clearSfx();

    size_t gameQueuedFrames() const { return m_game.size(); }
    size_t sfxQueuedFrames() const { return m_sfx.size(); }
    bool isStarted() const { return m_started; }
    uint64_t underrunFrames() const { return m_underrunFrames.load(std::memory_order_relaxed); }

    /// Exposed for host tests: mixes into `dst` without touching SDL.
    static void mixInto(StereoRingBuffer& game, StereoRingBuffer& sfx, int16_t* dst, size_t frames);
    /// Exposed for host tests: exercises prebuffering, fades, and re-priming.
    void renderFramesForTest(int16_t* dst, size_t frames) { renderFrames(dst, frames); }

  private:
    DesktopAudioMixer();
    ~DesktopAudioMixer();
    DesktopAudioMixer(const DesktopAudioMixer&) = delete;
    DesktopAudioMixer& operator=(const DesktopAudioMixer&) = delete;

    void renderFrames(int16_t* dst, size_t frames);

#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#if defined(__SDL3__)
    static void SDLCALL audioStreamCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount);
    SDL_AudioStream* m_stream = nullptr;
#else
    static void SDLCALL audioCallback(void* userdata, Uint8* stream, int len);
    SDL_AudioDeviceID m_device = 0;
#endif
#endif

    StereoRingBuffer m_game;
    StereoRingBuffer m_sfx;
    std::mutex m_deviceMu;
    std::atomic<bool> m_started{false};
    std::atomic<size_t> m_gamePrebufferFrames{0};
    std::atomic<bool> m_gamePriming{false};
    bool m_fadeInNext = false;
    std::atomic<uint64_t> m_underrunFrames{0};
};

} // namespace levelup::audio
