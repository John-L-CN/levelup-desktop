#pragma once

#include <array>
#include <cstddef>
#include <mutex>
#include <vector>

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <switch.h>
#endif

namespace levelup::audio {

/// Single shared Switch `audren` + `AudioDriver` hub for the entire process.
///
/// Horizon OS restricts each application process to a single audio renderer session
/// (`audrenInitialize` / `audrvCreate`). Voice 0 is reserved for the WebRTC Opus
/// game audio stream (`AudioPlayer`), while voices 1..47 are used for preloaded
/// Switch system UI sound effects (`levelup::feedback`).
class SwitchAudrenHub {
  public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kSinkChannels = 2;
    static constexpr int kNumVoices = 48;
    static constexpr int kStreamVoiceId = 0;
    static constexpr int kFirstSfxVoiceId = 1;

    static SwitchAudrenHub& instance();

    SwitchAudrenHub(const SwitchAudrenHub&) = delete;
    SwitchAudrenHub& operator=(const SwitchAudrenHub&) = delete;

    /// Idempotently initializes `audren` + `AudioDriver` and starts the audio renderer.
    bool ensureInitialized();

    /// Stops all voices, closes the driver, exits `audren`, and frees owned mempools.
    void shutdown();

    bool isInitialized() const;

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    std::mutex& mutex() { return m_mu; }

    /// Caller must hold `mutex()` and have ensured `isInitialized()`.
    AudioDriver* driverLocked();

    /// Returns a reusable `AUDREN_MEMPOOL_ALIGNMENT`-aligned, already-attached
    /// stream mempool for voice 0. Caller must hold `mutex()`.
    void* acquireStreamMempoolLocked(size_t poolBytes);

    /// Allocates an unused SFX voice index in [1, kNumVoices - 1], or -1 if none.
    /// Caller must hold `mutex()`.
    int allocateSfxVoiceLocked();

    /// Registers a mempool buffer to be freed during `shutdown()` after `audrvClose`.
    /// Caller must hold `mutex()`.
    void registerOwnedMempoolLocked(void* ptr);
#endif

  private:
    SwitchAudrenHub() = default;
    ~SwitchAudrenHub();

    mutable std::mutex m_mu;
    bool m_initialized = false;

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    bool m_audrenInited = false;
    bool m_driverOpen = false;
    AudioDriver m_driver{};
    void* m_streamMempool = nullptr;
    size_t m_streamMempoolBytes = 0;
    std::array<bool, kNumVoices> m_sfxVoiceUsed{};
    std::vector<void*> m_ownedMempools;
#endif
};

} // namespace levelup::audio
