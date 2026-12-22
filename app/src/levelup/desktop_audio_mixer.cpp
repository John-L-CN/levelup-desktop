#include "levelup/desktop_audio_mixer.hpp"

#include "levelup/log.hpp"

#include <algorithm>
#include <climits>
#include <cstring>

namespace levelup::audio {
namespace {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;
constexpr size_t kFrameBytes = static_cast<size_t>(kChannels) * sizeof(int16_t);

size_t nextPowerOfTwo(size_t value) {
    size_t cap = 1;
    while (cap < value) {
        cap <<= 1U;
    }
    return cap;
}

inline int16_t saturatingAdd(int a, int b) {
    const int sum = a + b;
    if (sum > SHRT_MAX) return SHRT_MAX;
    if (sum < SHRT_MIN) return SHRT_MIN;
    return static_cast<int16_t>(sum);
}

} // namespace

StereoRingBuffer::StereoRingBuffer(size_t requestedFrames) {
    m_capacity = nextPowerOfTwo(std::max<size_t>(requestedFrames, 256));
    m_samples.assign(m_capacity * kChannels, 0);
}

size_t StereoRingBuffer::push(const int16_t* interleaved, size_t frames) {
    if (interleaved == nullptr || frames == 0) {
        return 0;
    }
    const size_t write = m_write.load(std::memory_order_relaxed);
    const size_t read = m_read.load(std::memory_order_acquire);
    const size_t used = write - read;
    if (used >= m_capacity) {
        return 0;
    }
    const size_t count = std::min(frames, m_capacity - used);
    for (size_t i = 0; i < count; ++i) {
        const size_t dst = ((write + i) & (m_capacity - 1U)) * kChannels;
        m_samples[dst] = interleaved[i * kChannels];
        m_samples[dst + 1] = interleaved[i * kChannels + 1];
    }
    m_write.store(write + count, std::memory_order_release);
    return count;
}

void StereoRingBuffer::applyPendingDiscard() {
    const size_t requested = m_discardRequest.exchange(0, std::memory_order_acq_rel);
    const size_t trimTarget = m_trimToFrames.exchange(kNoTrim, std::memory_order_acq_rel);
    if (requested == 0 && trimTarget == kNoTrim) {
        return;
    }
    size_t read = m_read.load(std::memory_order_relaxed);
    const size_t write = m_write.load(std::memory_order_acquire);
    size_t available = write - read;
    if (requested > 0) {
        const size_t drop = std::min(requested, available);
        read += drop;
        available -= drop;
    }
    if (trimTarget != kNoTrim && available > trimTarget) {
        read += (available - trimTarget);
    }
    m_read.store(read, std::memory_order_release);
}

void StereoRingBuffer::requestDiscard(size_t frames) {
    if (frames > 0) {
        m_discardRequest.fetch_add(frames, std::memory_order_relaxed);
    }
}

void StereoRingBuffer::requestTrimTo(size_t keepFrames) {
    m_trimToFrames.store(keepFrames, std::memory_order_release);
}

size_t StereoRingBuffer::popWrite(int16_t* dst, size_t frames) {
    if (dst == nullptr || frames == 0) {
        return 0;
    }
    applyPendingDiscard();
    const size_t read = m_read.load(std::memory_order_relaxed);
    const size_t write = m_write.load(std::memory_order_acquire);
    const size_t available = write - read;
    const size_t count = std::min(frames, available);
    for (size_t i = 0; i < count; ++i) {
        const size_t src = ((read + i) & (m_capacity - 1U)) * kChannels;
        dst[i * kChannels] = m_samples[src];
        dst[i * kChannels + 1] = m_samples[src + 1];
    }
    if (count < frames) {
        std::memset(dst + count * kChannels, 0, (frames - count) * kFrameBytes);
    }
    if (count > 0) {
        m_read.store(read + count, std::memory_order_release);
    }
    return count;
}

size_t StereoRingBuffer::popAdd(int16_t* dst, size_t frames) {
    if (dst == nullptr || frames == 0) {
        return 0;
    }
    applyPendingDiscard();
    const size_t read = m_read.load(std::memory_order_relaxed);
    const size_t write = m_write.load(std::memory_order_acquire);
    const size_t available = write - read;
    const size_t count = std::min(frames, available);
    for (size_t i = 0; i < count; ++i) {
        const size_t src = ((read + i) & (m_capacity - 1U)) * kChannels;
        dst[i * kChannels] = saturatingAdd(dst[i * kChannels], m_samples[src]);
        dst[i * kChannels + 1] = saturatingAdd(dst[i * kChannels + 1], m_samples[src + 1]);
    }
    if (count > 0) {
        m_read.store(read + count, std::memory_order_release);
    }
    return count;
}

void StereoRingBuffer::clear() {
    m_discardRequest.store(0, std::memory_order_relaxed);
    m_trimToFrames.store(kNoTrim, std::memory_order_relaxed);
    const size_t write = m_write.load(std::memory_order_acquire);
    m_read.store(write, std::memory_order_release);
}

size_t StereoRingBuffer::size() const {
    const size_t write = m_write.load(std::memory_order_acquire);
    const size_t read = m_read.load(std::memory_order_acquire);
    return write - read;
}

void DesktopAudioMixer::mixInto(StereoRingBuffer& game,
                                StereoRingBuffer& sfx,
                                int16_t* dst,
                                size_t frames) {
    game.popWrite(dst, frames);
    sfx.popAdd(dst, frames);
}

DesktopAudioMixer::DesktopAudioMixer() : m_game(48000), m_sfx(48000) {}

DesktopAudioMixer::~DesktopAudioMixer() {
    shutdown();
}

DesktopAudioMixer& DesktopAudioMixer::instance() {
    static DesktopAudioMixer mixer;
    return mixer;
}

void DesktopAudioMixer::queueGame(const int16_t* interleaved, size_t frames) {
    if (interleaved != nullptr && frames > 0) {
        const size_t written = m_game.push(interleaved, frames);
        if (written < frames) {
            logWarn("[AudioMixer] game ring full, dropped " + std::to_string(frames - written) + " frames");
        }
    }
}

void DesktopAudioMixer::queueSfx(const int16_t* interleaved, size_t frames) {
    if (interleaved != nullptr && frames > 0) {
        // UI cues are short and disposable: never let a full ring build latency.
        m_sfx.push(interleaved, frames);
    }
}

void DesktopAudioMixer::clearGame() {
    m_game.clear();
    if (m_gamePrebufferFrames.load(std::memory_order_relaxed) > 0) {
        m_gamePriming.store(true, std::memory_order_release);
    }
}

void DesktopAudioMixer::trimGameTo(size_t keepFrames) {
    m_game.requestTrimTo(keepFrames);
}

void DesktopAudioMixer::setGamePrebufferFrames(size_t frames) {
    m_gamePrebufferFrames.store(frames, std::memory_order_release);
    m_gamePriming.store(frames > 0, std::memory_order_release);
}

void DesktopAudioMixer::resetGameStats() {
    m_underrunFrames.store(0, std::memory_order_relaxed);
}

void DesktopAudioMixer::clearSfx() {
    m_sfx.clear();
}

void DesktopAudioMixer::renderFrames(int16_t* dst, size_t frames) {
    if (dst == nullptr || frames == 0) {
        return;
    }
    const size_t prebuf = m_gamePrebufferFrames.load(std::memory_order_acquire);
    if (prebuf > 0 && m_gamePriming.load(std::memory_order_acquire)) {
        if (m_game.size() >= prebuf) {
            m_gamePriming.store(false, std::memory_order_release);
            m_fadeInNext = true;
        } else {
            // Keep UI feedback snappy while the game audio buffer builds its cushion.
            std::memset(dst, 0, frames * kFrameBytes);
            m_sfx.popAdd(dst, frames);
            return;
        }
    }

    const size_t got = m_game.popWrite(dst, frames);
    if (m_fadeInNext && got > 0) {
        const size_t fadeLen = std::min(got, size_t{64});
        for (size_t i = 0; i < fadeLen; ++i) {
            const float scale = static_cast<float>(i) / static_cast<float>(fadeLen);
            dst[i * kChannels] = static_cast<int16_t>(static_cast<float>(dst[i * kChannels]) * scale);
            dst[i * kChannels + 1] =
                static_cast<int16_t>(static_cast<float>(dst[i * kChannels + 1]) * scale);
        }
        m_fadeInNext = false;
    }
    if (got < frames) {
        if (got > 0) {
            const size_t fadeLen = std::min(got, size_t{64});
            const size_t start = got - fadeLen;
            for (size_t i = 0; i < fadeLen; ++i) {
                const float scale = static_cast<float>(fadeLen - 1 - i) / static_cast<float>(fadeLen);
                const size_t idx = (start + i) * kChannels;
                dst[idx] = static_cast<int16_t>(static_cast<float>(dst[idx]) * scale);
                dst[idx + 1] = static_cast<int16_t>(static_cast<float>(dst[idx + 1]) * scale);
            }
        }
        m_underrunFrames.fetch_add(frames - got, std::memory_order_relaxed);
        if (prebuf > 0) {
            // Re-prime a fresh cushion on underrun rather than popping every 21ms at 0ms.
            m_gamePriming.store(true, std::memory_order_release);
        }
    }
    m_sfx.popAdd(dst, frames);
}

bool DesktopAudioMixer::ensureStarted() {
#if defined(__SWITCH__) || defined(LEVELUP_HOST_TEST)
    m_started.store(true, std::memory_order_release);
    return true;
#else
    std::lock_guard lock(m_deviceMu);
    if (m_started.load(std::memory_order_acquire)) {
        return true;
    }

#if defined(__SDL3__)
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        logError(std::string("[AudioMixer] SDL_InitSubSystem(SDL_INIT_AUDIO) failed: ") + SDL_GetError());
        return false;
    }
#else
    const int initRc = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (initRc != 0) {
        logError(std::string("[AudioMixer] SDL_InitSubSystem(SDL_INIT_AUDIO) failed: ") + SDL_GetError());
        return false;
    }
#endif

    SDL_AudioSpec want{};
    SDL_zero(want);
    want.freq = kSampleRate;
    want.channels = kChannels;

#if defined(__SDL3__)
    want.format = SDL_AUDIO_S16LE;
    m_stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, &DesktopAudioMixer::audioStreamCallback, this);
    if (m_stream == nullptr) {
        logError(std::string("[AudioMixer] SDL_OpenAudioDeviceStream failed: ") + SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(m_stream);
    const char* driver = SDL_GetCurrentAudioDriver();
    const int activeFreq = kSampleRate;
    const int activeSamples = 1024;
#else
    want.format = AUDIO_S16SYS;
    want.samples = 1024;
    want.callback = &DesktopAudioMixer::audioCallback;
    want.userdata = this;
    SDL_AudioSpec have{};
    m_device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (m_device == 0) {
        logError(std::string("[AudioMixer] SDL_OpenAudioDevice failed: ") + SDL_GetError());
        return false;
    }
    SDL_PauseAudioDevice(m_device, 0);
    const char* driver = SDL_GetCurrentAudioDriver();
    const int activeFreq = have.freq > 0 ? have.freq : kSampleRate;
    const int activeSamples = have.samples > 0 ? have.samples : want.samples;
#endif

    m_started.store(true, std::memory_order_release);
    logInfo(std::string("[AudioMixer] shared SDL playback ready (") + std::to_string(activeFreq) +
            " Hz stereo S16, samples=" + std::to_string(activeSamples) +
            ", driver=" + (driver ? driver : "unknown") +
            ", game + UI SFX in one device)");
    return true;
#endif
}

void DesktopAudioMixer::shutdown() {
#if defined(__SWITCH__) || defined(LEVELUP_HOST_TEST)
    m_started.store(false, std::memory_order_release);
    setGamePrebufferFrames(0);
    clearGame();
    clearSfx();
#else
    std::lock_guard lock(m_deviceMu);
    if (!m_started.exchange(false, std::memory_order_acq_rel)) {
#if defined(__SDL3__)
        if (m_stream) {
            SDL_DestroyAudioStream(m_stream);
            m_stream = nullptr;
        }
#else
        if (m_device != 0) {
            SDL_CloseAudioDevice(m_device);
            m_device = 0;
        }
#endif
        return;
    }
#if defined(__SDL3__)
    if (m_stream) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
#else
    if (m_device != 0) {
        SDL_CloseAudioDevice(m_device);
        m_device = 0;
    }
#endif
    setGamePrebufferFrames(0);
    clearGame();
    clearSfx();
    logInfo("[AudioMixer] shared SDL playback stopped");
#endif
}

#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST) && !defined(__SDL3__)
void SDLCALL DesktopAudioMixer::audioCallback(void* userdata, Uint8* stream, int len) {
    auto* mixer = static_cast<DesktopAudioMixer*>(userdata);
    if (mixer == nullptr || stream == nullptr || len <= 0) {
        return;
    }
    const size_t frames = static_cast<size_t>(len) / kFrameBytes;
    mixer->renderFrames(reinterpret_cast<int16_t*>(stream), frames);
}
#elif !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST) && defined(__SDL3__)
void SDLCALL DesktopAudioMixer::audioStreamCallback(void* userdata,
                                                   SDL_AudioStream* stream,
                                                   int additionalAmount,
                                                   int totalAmount) {
    (void)totalAmount;
    auto* mixer = static_cast<DesktopAudioMixer*>(userdata);
    if (mixer == nullptr || stream == nullptr || additionalAmount <= 0) {
        return;
    }
    constexpr size_t kChunkFrames = 1024;
    int16_t scratch[kChunkFrames * kChannels];
    size_t remainingFrames = static_cast<size_t>(additionalAmount) / kFrameBytes;
    while (remainingFrames > 0) {
        const size_t chunk = std::min(remainingFrames, kChunkFrames);
        mixer->renderFrames(scratch, chunk);
        SDL_PutAudioStreamData(stream, scratch, static_cast<int>(chunk * kFrameBytes));
        remainingFrames -= chunk;
    }
}
#endif

} // namespace levelup::audio
