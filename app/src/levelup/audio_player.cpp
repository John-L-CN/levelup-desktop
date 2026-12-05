#include "levelup/audio_player.hpp"

#include "levelup/audren_hub.hpp"
#include "levelup/audio_jitter.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <thread>

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <malloc.h>
#include <opus/opus.h>
#include <switch.h>
#elif !defined(LEVELUP_HOST_TEST)
#include <opus/opus.h>
#if defined(__SDL3__)
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#include <SDL_audio.h>
#endif
#endif

namespace levelup::audio {

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)

namespace {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;
// Supports up to a 60ms Opus frame @48kHz (WebRTC default is 960 = 20ms,
// the cloud edge used here sends 480 = 10ms).
constexpr int kMaxFrameSamples = 2880;

// Audren ring: 24 slots x 60ms of sample-offset space, far more than the ~40ms we keep queued.
constexpr int kBufferCount = 24;

// Audren 队列深度目标：喂料线程只在低于这个深度时补帧，稳态延迟 ≈ 40ms。
constexpr int kTargetQueuedMs = 40;
// 抽干后重启播放所需的最小队列深度。
constexpr int kPrebufferMs = 20;

constexpr size_t kMaxPayloadBytes = 1500;
constexpr int kFeederQueueFullWaitMs = 6;
constexpr int kFeederEmptyWaitMs = 10;

int64_t steadyMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void applyVolume(s16* buf, size_t sampleCount, int volPercent) {
    if (volPercent >= 100) return;
    const int vol = std::clamp(volPercent, 0, 100);
    for (size_t i = 0; i < sampleCount; ++i) {
        const int scaled = (static_cast<int>(buf[i]) * vol) / 100;
        buf[i] = static_cast<s16>(std::clamp<int>(scaled, SHRT_MIN, SHRT_MAX));
    }
}

} // namespace

struct AudioPlayer::Impl {
    AudioPlayer* owner = nullptr;

    OpusDecoder* decoder = nullptr;
    AudioDriverWaveBuf wavebufs[kBufferCount]{};
    void* mempool = nullptr;
    size_t slotBytes = static_cast<size_t>(kMaxFrameSamples) * kChannels * sizeof(s16);
    std::vector<s16> pcmScratch;
    bool driverOpen = false;

    // Jitter buffer: network thread pushes, feeder thread pulls (see audio_jitter.hpp).
    mutable std::mutex qmu;
    std::condition_variable qcv;
    JitterBuffer jitter;
    uint64_t audrenDrops = 0;

    std::atomic<bool> feederRunning{false};
    std::thread feeder;

    /// caller must hold qmu
    void syncCountersLocked() {
        if (!owner) {
            return;
        }
        owner->m_dropped.store(jitter.dropped() + audrenDrops, std::memory_order_relaxed);
        owner->m_concealed.store(jitter.concealed(), std::memory_order_relaxed);
        owner->m_trimmed.store(jitter.trimmed(), std::memory_order_relaxed);
    }

    int queuedMs() const {
        uint64_t samples = 0;
        for (int i = 0; i < kBufferCount; ++i) {
            const auto st = wavebufs[i].state;
            if (st == AudioDriverWaveBufState_Waiting ||
                st == AudioDriverWaveBufState_Queued ||
                st == AudioDriverWaveBufState_Playing) {
                if (wavebufs[i].end_sample_offset >= wavebufs[i].start_sample_offset) {
                    samples += static_cast<uint64_t>(wavebufs[i].end_sample_offset -
                                                     wavebufs[i].start_sample_offset);
                }
            }
        }
        return static_cast<int>((samples * 1000ULL) / kSampleRate);
    }

    int findFreeWavebuf() const {
        for (int i = 0; i < kBufferCount; ++i) {
            if (wavebufs[i].state == AudioDriverWaveBufState_Free ||
                wavebufs[i].state == AudioDriverWaveBufState_Done) {
                return i;
            }
        }
        return -1;
    }

    /// 解码后的 PCM 交给 Audren 播放。
    void enqueuePcm(s16* pcm, int samples) {
        if (!driverOpen || !pcm || samples <= 0) {
            return;
        }
        if (samples > kMaxFrameSamples) {
            samples = kMaxFrameSamples;
        }

        applyVolume(pcm, static_cast<size_t>(samples) * kChannels, owner ? owner->m_volume.load() : 100);

        auto& hub = SwitchAudrenHub::instance();
        std::lock_guard hubLock(hub.mutex());
        AudioDriver* drv = hub.driverLocked();
        if (!drv) {
            return;
        }

        audrvUpdate(drv);
        const int idx = findFreeWavebuf();
        if (idx < 0) {
            std::lock_guard lock(qmu);
            audrenDrops++;
            syncCountersLocked();
            return;
        }

        const size_t bytes = static_cast<size_t>(samples) * kChannels * sizeof(s16);
        void* dst = static_cast<uint8_t*>(mempool) + static_cast<size_t>(idx) * slotBytes;
        std::memcpy(dst, pcm, bytes);
        armDCacheFlush(dst, bytes);

        AudioDriverWaveBuf* wb = &wavebufs[idx];
        wb->end_sample_offset = wb->start_sample_offset + samples;

        audrvVoiceAddWaveBuf(drv, SwitchAudrenHub::kStreamVoiceId, wb);
        if (!audrvVoiceIsPlaying(drv, SwitchAudrenHub::kStreamVoiceId) && queuedMs() >= kPrebufferMs) {
            audrvVoiceStart(drv, SwitchAudrenHub::kStreamVoiceId);
        }
        audrvUpdate(drv);

        if (owner) owner->m_latencyMs.store(queuedMs(), std::memory_order_relaxed);
    }

    void feederLoop() {
        std::vector<uint8_t> payload;
        payload.reserve(kMaxPayloadBytes);

        while (feederRunning.load(std::memory_order_relaxed)) {
            if (owner && owner->m_paused.load(std::memory_order_relaxed)) {
                std::unique_lock lock(qmu);
                qcv.wait(lock, [this]() {
                    return !feederRunning.load(std::memory_order_relaxed) ||
                           !owner->m_paused.load(std::memory_order_relaxed);
                });
                continue;
            }

            int curQueuedMs = 0;
            {
                auto& hub = SwitchAudrenHub::instance();
                std::lock_guard hubLock(hub.mutex());
                if (AudioDriver* drv = hub.driverLocked()) {
                    audrvUpdate(drv);
                    curQueuedMs = queuedMs();
                }
            }

            // Opportunistic counter mirror for the HUD/perf line.
            {
                std::lock_guard lock(qmu);
                syncCountersLocked();
            }

            if (curQueuedMs >= kTargetQueuedMs) {
                std::unique_lock lock(qmu);
                qcv.wait_for(lock, std::chrono::milliseconds(kFeederQueueFullWaitMs), [this]() {
                    return !feederRunning.load(std::memory_order_relaxed);
                });
                continue;
            }

            JitterBuffer::Take action = JitterBuffer::Take::None;
            {
                std::unique_lock lock(qmu);
                action = jitter.take(steadyMs(), payload);
                if (action == JitterBuffer::Take::None) {
                    qcv.wait_for(lock, std::chrono::milliseconds(kFeederEmptyWaitMs), [this]() {
                        return !feederRunning.load(std::memory_order_relaxed) || jitter.size() > 0;
                    });
                    continue;
                }
            }

            s16* pcm = pcmScratch.data();
            int samples = 0;
            if (action == JitterBuffer::Take::Packet && !payload.empty()) {
                samples = opus_decode(decoder,
                                      payload.data(),
                                      static_cast<opus_int32>(payload.size()),
                                      pcm,
                                      kMaxFrameSamples,
                                      0);
                if (samples <= 0) {
                    // 坏包：用 PLC 顶一帧，保持时间轴连续
                    samples = opus_decode(decoder, nullptr, 0, pcm, kMaxFrameSamples, 0);
                } else if (owner) {
                    owner->m_decoded.fetch_add(1, std::memory_order_relaxed);
                }
            } else {
                samples = opus_decode(decoder, nullptr, 0, pcm, kMaxFrameSamples, 0);
            }

            if (samples > 0) {
                enqueuePcm(pcm, samples);
            }
        }
    }

    void teardown() {
        feederRunning.store(false, std::memory_order_relaxed);
        qcv.notify_all();
        if (feeder.joinable()) {
            feeder.join();
        }
        {
            std::lock_guard lock(qmu);
            jitter.reset();
        }
        if (driverOpen) {
            auto& hub = SwitchAudrenHub::instance();
            std::lock_guard hubLock(hub.mutex());
            if (AudioDriver* drv = hub.driverLocked()) {
                audrvVoiceStop(drv, SwitchAudrenHub::kStreamVoiceId);
                audrvVoiceDrop(drv, SwitchAudrenHub::kStreamVoiceId);
                audrvUpdate(drv);
            }
            driverOpen = false;
        }
        if (decoder) {
            opus_decoder_destroy(decoder);
            decoder = nullptr;
        }
        mempool = nullptr;
    }
};

AudioPlayer::~AudioPlayer() {
    stop();
}

bool AudioPlayer::start() {
    std::lock_guard lock(m_mu);
    if (m_impl) {
        m_impl->teardown();
        delete m_impl;
        m_impl = nullptr;
    }

    auto* impl = new Impl();
    impl->owner = this;
    impl->pcmScratch.resize(static_cast<size_t>(kMaxFrameSamples) * kChannels);

    int opusErr = OPUS_OK;
    impl->decoder = opus_decoder_create(kSampleRate, kChannels, &opusErr);
    if (!impl->decoder || opusErr != OPUS_OK) {
        logError("[Audio] opus_decoder_create failed: " + std::to_string(opusErr));
        impl->teardown();
        delete impl;
        return false;
    }

    auto& hub = SwitchAudrenHub::instance();
    if (!hub.ensureInitialized()) {
        logError("[Audio] SwitchAudrenHub initialization failed");
        impl->teardown();
        delete impl;
        return false;
    }

    const size_t rawPoolBytes = impl->slotBytes * kBufferCount;
    const size_t poolBytes =
        (rawPoolBytes + (AUDREN_MEMPOOL_ALIGNMENT - 1)) & ~(AUDREN_MEMPOOL_ALIGNMENT - 1);

    {
        std::lock_guard hubLock(hub.mutex());
        AudioDriver* drv = hub.driverLocked();
        if (!drv) {
            logError("[Audio] SwitchAudrenHub driver unavailable");
            impl->teardown();
            delete impl;
            return false;
        }

        impl->mempool = hub.acquireStreamMempoolLocked(poolBytes);
        if (!impl->mempool) {
            logError("[Audio] audren stream mempool acquire failed");
            impl->teardown();
            delete impl;
            return false;
        }

        for (int i = 0; i < kBufferCount; ++i) {
            impl->wavebufs[i].data_raw = impl->mempool;
            impl->wavebufs[i].size = poolBytes;
            impl->wavebufs[i].start_sample_offset = i * kMaxFrameSamples;
            impl->wavebufs[i].end_sample_offset = impl->wavebufs[i].start_sample_offset;
            impl->wavebufs[i].state = AudioDriverWaveBufState_Free;
        }

        if (drv->in_voices && drv->in_voices[SwitchAudrenHub::kStreamVoiceId].is_used) {
            audrvVoiceStop(drv, SwitchAudrenHub::kStreamVoiceId);
            audrvVoiceDrop(drv, SwitchAudrenHub::kStreamVoiceId);
            audrvUpdate(drv);
        }

        audrvVoiceInit(drv, SwitchAudrenHub::kStreamVoiceId, kChannels, PcmFormat_Int16, kSampleRate);
        audrvVoiceSetDestinationMix(drv, SwitchAudrenHub::kStreamVoiceId, AUDREN_FINAL_MIX_ID);
        for (int i = 0; i < kChannels; ++i) {
            for (int j = 0; j < kChannels; ++j) {
                audrvVoiceSetMixFactor(
                    drv, SwitchAudrenHub::kStreamVoiceId, i == j ? 1.0f : 0.0f, i, j);
            }
        }
        // 先起 voice（与 Moonlight-Switch 的 AudrenAudioRenderer 一致），缓冲区由 feeder
        // 线程按队列深度陆续补上；抽干后再靠 kPrebufferMs 控制重启。
        audrvVoiceStart(drv, SwitchAudrenHub::kStreamVoiceId);
        audrvUpdate(drv);
        impl->driverOpen = true;
    }

    m_dropped.store(0);
    m_decoded.store(0);
    m_concealed.store(0);
    m_trimmed.store(0);
    m_latencyMs.store(0);

    impl->feederRunning.store(true);
    impl->feeder = std::thread([impl]() { impl->feederLoop(); });

    m_impl = impl;
    m_paused.store(false, std::memory_order_relaxed);
    m_running.store(true);
    logInfo("[Audio] Audren 48kHz stereo Opus player started (jitter 80-140ms, audren target " +
            std::to_string(kTargetQueuedMs) + "ms)");
    return true;
}

void AudioPlayer::stop() {
    m_running.store(false);
    m_paused.store(false, std::memory_order_relaxed);
    std::lock_guard lock(m_mu);
    if (m_impl) {
        m_impl->teardown();
        delete m_impl;
        m_impl = nullptr;
    }
}

void AudioPlayer::setPaused(bool paused) {
    const bool prev = m_paused.exchange(paused, std::memory_order_relaxed);
    if (prev == paused) {
        return;
    }
    std::lock_guard lock(m_mu);
    Impl* impl = m_impl;
    if (!impl) {
        return;
    }
    if (paused) {
        {
            std::lock_guard ringLock(impl->qmu);
            impl->jitter.reset();
            impl->syncCountersLocked();
        }
        if (impl->driverOpen) {
            auto& hub = SwitchAudrenHub::instance();
            std::lock_guard hubLock(hub.mutex());
            if (AudioDriver* drv = hub.driverLocked()) {
                audrvVoiceStop(drv, SwitchAudrenHub::kStreamVoiceId);
                audrvUpdate(drv);
            }
        }
        m_latencyMs.store(0, std::memory_order_relaxed);
        logInfo("[Audio] background power-save: audio paused");
    } else {
        logInfo("[Audio] background power-save: audio resumed");
    }
    impl->qcv.notify_all();
}

void AudioPlayer::setVolume(int volumePercent) {
    m_volume.store(std::clamp(volumePercent, 0, 100));
}

void AudioPlayer::pushOpusPacket(const uint8_t* data, size_t len, uint16_t rtpSeq, uint32_t) {
    if (!m_running.load(std::memory_order_relaxed) ||
        m_paused.load(std::memory_order_relaxed) ||
        !data || len == 0) {
        return;
    }
    // m_mu guards the Impl lifetime against a concurrent stop() (which joins the feeder
    // thread while holding it); the jitter ring itself is guarded by Impl::qmu.
    std::lock_guard lifeLock(m_mu);
    Impl* impl = m_impl;
    if (!impl || !impl->feederRunning.load(std::memory_order_relaxed)) {
        return;
    }
    if (len > kMaxPayloadBytes) {
        return;
    }
    {
        std::lock_guard ringLock(impl->qmu);
        impl->jitter.push(rtpSeq, data, len, steadyMs());
        impl->syncCountersLocked();
    }
    impl->qcv.notify_one();
}

#else

#if !defined(LEVELUP_HOST_TEST)
namespace {
constexpr int kDesktopSampleRate = 48000;
constexpr int kDesktopChannels = 2;
constexpr int kDesktopMaxFrameSamples = 2880;
constexpr size_t kDesktopMaxPayloadBytes = 1500;
constexpr int kDesktopTargetQueuedMs = 45;
constexpr int kDesktopMaxQueuedMs = 120;

int64_t desktopSteadyMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void applyDesktopVolume(int16_t* buf, size_t sampleCount, int volPercent) {
    if (volPercent >= 100) return;
    const int vol = std::clamp(volPercent, 0, 100);
    for (size_t i = 0; i < sampleCount; ++i) {
        const int scaled = (static_cast<int>(buf[i]) * vol) / 100;
        buf[i] = static_cast<int16_t>(std::clamp<int>(scaled, SHRT_MIN, SHRT_MAX));
    }
}
} // namespace

struct AudioPlayer::Impl {
    AudioPlayer* owner = nullptr;
    OpusDecoder* decoder = nullptr;
#if defined(__SDL3__)
    SDL_AudioStream* stream = nullptr;
#else
    SDL_AudioDeviceID dev = 0;
#endif
    std::vector<int16_t> pcmScratch;

    mutable std::mutex qmu;
    std::condition_variable qcv;
    JitterBuffer jitter;

    std::atomic<bool> feederRunning{false};
    std::thread feeder;

    void syncCountersLocked() {
        if (!owner) return;
        owner->m_dropped.store(jitter.dropped(), std::memory_order_relaxed);
        owner->m_concealed.store(jitter.concealed(), std::memory_order_relaxed);
        owner->m_trimmed.store(jitter.trimmed(), std::memory_order_relaxed);
    }

    int queuedMs() const {
        uint32_t queuedBytes = 0;
#if defined(__SDL3__)
        if (stream) {
            const int q = SDL_GetAudioStreamQueued(stream);
            if (q > 0) queuedBytes = static_cast<uint32_t>(q);
        }
#else
        if (dev != 0) {
            queuedBytes = SDL_GetQueuedAudioSize(dev);
        }
#endif
        const uint32_t bytesPerSec = kDesktopSampleRate * kDesktopChannels * sizeof(int16_t);
        return static_cast<int>((static_cast<uint64_t>(queuedBytes) * 1000ULL) / bytesPerSec);
    }

    void feederLoop() {
        std::vector<uint8_t> payload;
        payload.reserve(kDesktopMaxPayloadBytes);

        while (feederRunning.load(std::memory_order_relaxed)) {
            if (owner && owner->m_paused.load(std::memory_order_relaxed)) {
                std::unique_lock lk(qmu);
                qcv.wait_for(lk, std::chrono::milliseconds(25), [&]() {
                    return !feederRunning.load(std::memory_order_relaxed) ||
                           !owner->m_paused.load(std::memory_order_relaxed);
                });
                continue;
            }

            if (queuedMs() > kDesktopMaxQueuedMs) {
#if defined(__SDL3__)
                if (stream) SDL_ClearAudioStream(stream);
#else
                if (dev != 0) SDL_ClearQueuedAudio(dev);
#endif
            }

            JitterBuffer::Take action = JitterBuffer::Take::None;
            {
                std::unique_lock lk(qmu);
                action = jitter.take(desktopSteadyMs(), payload);
                syncCountersLocked();
                if (action == JitterBuffer::Take::None) {
                    qcv.wait_for(lk, std::chrono::milliseconds(8), [&]() {
                        return !feederRunning.load(std::memory_order_relaxed) || jitter.size() > 0;
                    });
                    continue;
                }
            }

            int decodedSamples = 0;
            if (action == JitterBuffer::Take::Packet && !payload.empty()) {
                decodedSamples = opus_decode(decoder, payload.data(),
                                             static_cast<opus_int32>(payload.size()),
                                             pcmScratch.data(), kDesktopMaxFrameSamples, 0);
                if (decodedSamples <= 0) {
                    decodedSamples = opus_decode(decoder, nullptr, 0, pcmScratch.data(), 480, 0);
                } else if (owner) {
                    owner->m_decoded.fetch_add(1, std::memory_order_relaxed);
                }
            } else {
                decodedSamples = opus_decode(decoder, nullptr, 0, pcmScratch.data(), 480, 0);
            }
            if (decodedSamples > 0) {
                const size_t totalSamples = static_cast<size_t>(decodedSamples) * kDesktopChannels;
                const int vol = owner ? owner->m_volume.load(std::memory_order_relaxed) : 100;
                applyDesktopVolume(pcmScratch.data(), totalSamples, vol);
                const int byteLen = static_cast<int>(totalSamples * sizeof(int16_t));
#if defined(__SDL3__)
                if (stream) SDL_PutAudioStreamData(stream, pcmScratch.data(), byteLen);
#else
                if (dev != 0) SDL_QueueAudio(dev, pcmScratch.data(), static_cast<Uint32>(byteLen));
#endif
            }
        }
    }
};

AudioPlayer::~AudioPlayer() {
    stop();
}

bool AudioPlayer::start() {
    stop();
    std::lock_guard lk(m_mu);
    auto* impl = new Impl();
    impl->owner = this;
    impl->pcmScratch.resize(static_cast<size_t>(kDesktopMaxFrameSamples) * kDesktopChannels);

    int err = OPUS_OK;
    impl->decoder = opus_decoder_create(kDesktopSampleRate, kDesktopChannels, &err);
    if (!impl->decoder || err != OPUS_OK) {
        logError("[Audio] opus_decoder_create failed: " + std::to_string(err));
        delete impl;
        return false;
    }

    SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec want{};
    SDL_zero(want);
    want.freq = kDesktopSampleRate;
    want.channels = kDesktopChannels;
#if defined(__SDL3__)
    want.format = SDL_AUDIO_S16LE;
    impl->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (!impl->stream) {
        logError(std::string("[Audio] SDL_OpenAudioDeviceStream failed: ") + SDL_GetError());
        opus_decoder_destroy(impl->decoder);
        delete impl;
        return false;
    }
    SDL_ResumeAudioStreamDevice(impl->stream);
#else
    want.format = AUDIO_S16LSB;
    want.samples = 480;
    SDL_AudioSpec have{};
    impl->dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (impl->dev == 0) {
        logError(std::string("[Audio] SDL_OpenAudioDevice failed: ") + SDL_GetError());
        opus_decoder_destroy(impl->decoder);
        delete impl;
        return false;
    }
    SDL_PauseAudioDevice(impl->dev, 0);
#endif

    m_decoded.store(0);
    m_dropped.store(0);
    m_concealed.store(0);
    m_trimmed.store(0);
    m_paused.store(false, std::memory_order_relaxed);
    m_impl = impl;
    impl->feederRunning.store(true);
    m_running.store(true);
    impl->feeder = std::thread([impl]() { impl->feederLoop(); });
    logInfo("[Audio] Desktop SDL audio started (48kHz stereo Opus)");
    return true;
}

void AudioPlayer::stop() {
    m_running.store(false);
    m_paused.store(false, std::memory_order_relaxed);
    Impl* impl = nullptr;
    {
        std::lock_guard lk(m_mu);
        impl = m_impl;
        if (impl) {
            impl->feederRunning.store(false);
            impl->qcv.notify_all();
        }
    }
    if (impl && impl->feeder.joinable()) {
        impl->feeder.join();
    }
    {
        std::lock_guard lk(m_mu);
        m_impl = nullptr;
    }
    if (impl) {
#if defined(__SDL3__)
        if (impl->stream) SDL_DestroyAudioStream(impl->stream);
#else
        if (impl->dev != 0) SDL_CloseAudioDevice(impl->dev);
#endif
        if (impl->decoder) opus_decoder_destroy(impl->decoder);
        delete impl;
    }
}

void AudioPlayer::setPaused(bool paused) {
    m_paused.store(paused, std::memory_order_relaxed);
    std::lock_guard lk(m_mu);
    if (m_impl) {
        if (paused) {
            std::lock_guard ringLock(m_impl->qmu);
            m_impl->jitter.reset();
#if defined(__SDL3__)
            if (m_impl->stream) SDL_ClearAudioStream(m_impl->stream);
#else
            if (m_impl->dev != 0) SDL_ClearQueuedAudio(m_impl->dev);
#endif
        }
        m_impl->qcv.notify_all();
    }
}

void AudioPlayer::setVolume(int volumePercent) {
    m_volume.store(std::clamp(volumePercent, 0, 100));
}

void AudioPlayer::pushOpusPacket(const uint8_t* data, size_t len, uint16_t rtpSeq, uint32_t) {
    if (!m_running.load(std::memory_order_relaxed) ||
        m_paused.load(std::memory_order_relaxed) ||
        !data || len == 0 || len > kDesktopMaxPayloadBytes) {
        return;
    }
    std::lock_guard lifeLock(m_mu);
    Impl* impl = m_impl;
    if (!impl || !impl->feederRunning.load(std::memory_order_relaxed)) {
        return;
    }
    {
        std::lock_guard ringLock(impl->qmu);
        impl->jitter.push(rtpSeq, data, len, desktopSteadyMs());
        impl->syncCountersLocked();
    }
    impl->qcv.notify_one();
}
#else
struct AudioPlayer::Impl {};

AudioPlayer::~AudioPlayer() = default;

bool AudioPlayer::start() {
    m_paused.store(false, std::memory_order_relaxed);
    m_running.store(true);
    return true;
}

void AudioPlayer::stop() {
    m_running.store(false);
    m_paused.store(false, std::memory_order_relaxed);
}

void AudioPlayer::setPaused(bool paused) {
    m_paused.store(paused, std::memory_order_relaxed);
}

void AudioPlayer::setVolume(int volumePercent) {
    m_volume.store(std::clamp(volumePercent, 0, 100));
}

void AudioPlayer::pushOpusPacket(const uint8_t* data, size_t len, uint16_t, uint32_t) {
    if (m_running.load() && !m_paused.load(std::memory_order_relaxed) && data && len > 0) {
        m_decoded.fetch_add(1);
    }
}
#endif

#endif

} // namespace levelup::audio
