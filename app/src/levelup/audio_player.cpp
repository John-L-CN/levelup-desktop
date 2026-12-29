#include "levelup/audio_player.hpp"

#include "levelup/audren_hub.hpp"
#include "levelup/audio_jitter.hpp"
#include "levelup/desktop_audio_mixer.hpp"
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
    uint64_t pushSeq = 0;
    uint64_t audrenDrops = 0;

    std::atomic<bool> feederRunning{false};
    std::atomic<bool> feederNeedsWake{false};
    int64_t lastAudrvUpdateMs = 0;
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

        int idx = findFreeWavebuf();
        if (idx < 0) {
            audrvUpdate(drv);
            idx = findFreeWavebuf();
        }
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
        lastAudrvUpdateMs = steadyMs();

        if (owner) owner->m_latencyMs.store(queuedMs(), std::memory_order_relaxed);
    }

    void feederLoop() {
        std::vector<uint8_t> payload;
        payload.reserve(kMaxPayloadBytes);

        while (feederRunning.load(std::memory_order_relaxed)) {
            if (owner && owner->m_paused.load(std::memory_order_relaxed)) {
                std::unique_lock lock(qmu);
                feederNeedsWake.store(true, std::memory_order_release);
                qcv.wait(lock, [this]() {
                    return !feederRunning.load(std::memory_order_relaxed) ||
                           !owner->m_paused.load(std::memory_order_relaxed);
                });
                feederNeedsWake.store(false, std::memory_order_relaxed);
                continue;
            }

            int curQueuedMs = 0;
            {
                auto& hub = SwitchAudrenHub::instance();
                std::lock_guard hubLock(hub.mutex());
                if (AudioDriver* drv = hub.driverLocked()) {
                    const int64_t nowMs = steadyMs();
                    if (lastAudrvUpdateMs == 0 || (nowMs - lastAudrvUpdateMs) >= 8) {
                        audrvUpdate(drv);
                        lastAudrvUpdateMs = nowMs;
                    }
                    curQueuedMs = queuedMs();
                }
            }

            // Opportunistic counter mirror for the HUD/perf line.
            {
                std::lock_guard lock(qmu);
                syncCountersLocked();
            }

            if (curQueuedMs >= kTargetQueuedMs) {
                const int waitMs = std::clamp(curQueuedMs - kTargetQueuedMs + 8, 8, 20);
                std::unique_lock lock(qmu);
                qcv.wait_for(lock, std::chrono::milliseconds(waitMs), [this]() {
                    return !feederRunning.load(std::memory_order_relaxed) ||
                           (owner && owner->m_paused.load(std::memory_order_relaxed));
                });
                continue;
            }

            JitterBuffer::Take action = JitterBuffer::Take::None;
            {
                std::unique_lock lock(qmu);
                const int64_t nowMs = steadyMs();
                action = jitter.take(nowMs, payload);
                if (action == JitterBuffer::Take::None) {
                    const uint64_t seenPush = pushSeq;
                    const int64_t delayMs = jitter.nextActionDelayMs(nowMs);
                    feederNeedsWake.store(true, std::memory_order_release);
                    if (delayMs < 0) {
                        qcv.wait_for(lock, std::chrono::milliseconds(50), [this, seenPush]() {
                            return !feederRunning.load(std::memory_order_relaxed) ||
                                   (owner && owner->m_paused.load(std::memory_order_relaxed)) ||
                                   pushSeq != seenPush;
                        });
                    } else if (delayMs > 0) {
                        qcv.wait_for(
                            lock,
                            std::chrono::milliseconds(std::min<int64_t>(delayMs, 20)),
                            [this, seenPush]() {
                                return !feederRunning.load(std::memory_order_relaxed) ||
                                       (owner && owner->m_paused.load(std::memory_order_relaxed)) ||
                                       pushSeq != seenPush;
                            });
                    }
                    feederNeedsWake.store(false, std::memory_order_relaxed);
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
    bool shouldWake = false;
    {
        std::lock_guard ringLock(impl->qmu);
        if (impl->jitter.push(rtpSeq, data, len, steadyMs())) {
            ++impl->pushSeq;
        }
        impl->syncCountersLocked();
        shouldWake = impl->feederNeedsWake.load(std::memory_order_relaxed);
    }
    if (shouldWake) {
        impl->qcv.notify_one();
    }
}

#else

#if !defined(LEVELUP_HOST_TEST)
namespace {
constexpr int kDesktopSampleRate = 48000;
constexpr int kDesktopChannels = 2;
constexpr int kDesktopMaxFrameSamples = 2880;
constexpr size_t kDesktopMaxPayloadBytes = 1500;
constexpr int kDesktopPrebufferMs = 60;
constexpr int kDesktopTargetQueuedMs = 75;
constexpr int kDesktopMaxQueuedMs = 180;
constexpr int64_t kDesktopGapWaitMs = 28;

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
        const uint64_t frames = DesktopAudioMixer::instance().gameQueuedFrames();
        return static_cast<int>((frames * 1000ULL) / kDesktopSampleRate);
    }

    void feederLoop() {
        std::vector<uint8_t> payload;
        payload.reserve(kDesktopMaxPayloadBytes);
        int lastDecodedSamples = 480;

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
                // Trim back to the target cushion instead of clearing the
                // whole ring (which caused an audible gap / click on bursts).
                const size_t keepFrames = static_cast<size_t>(
                    (static_cast<uint64_t>(kDesktopTargetQueuedMs) * kDesktopSampleRate) / 1000ULL);
                DesktopAudioMixer::instance().trimGameTo(keepFrames);
            }

            JitterBuffer::Take action = JitterBuffer::Take::None;
            {
                std::unique_lock lk(qmu);
                const int64_t nowMs = desktopSteadyMs();
                action = jitter.take(nowMs, payload);
                syncCountersLocked();
                if (action == JitterBuffer::Take::None) {
                    const int64_t waitMs = jitter.nextActionDelayMs(nowMs);
                    if (waitMs < 0) {
                        qcv.wait_for(lk, std::chrono::milliseconds(10), [&]() {
                            return !feederRunning.load(std::memory_order_relaxed) || jitter.size() > 0;
                        });
                    } else {
                        const size_t prevSize = jitter.size();
                        const int64_t sleepMs = std::clamp<int64_t>(waitMs, 1, 10);
                        qcv.wait_for(lk, std::chrono::milliseconds(sleepMs), [&]() {
                            return !feederRunning.load(std::memory_order_relaxed) ||
                                   jitter.size() != prevSize;
                        });
                    }
                    continue;
                }
            }

            int decodedSamples = 0;
            if (action == JitterBuffer::Take::Packet && !payload.empty()) {
                decodedSamples = opus_decode(decoder, payload.data(),
                                             static_cast<opus_int32>(payload.size()),
                                             pcmScratch.data(), kDesktopMaxFrameSamples, 0);
                if (decodedSamples <= 0) {
                    decodedSamples = opus_decode(decoder, nullptr, 0, pcmScratch.data(), lastDecodedSamples, 0);
                } else {
                    if (decodedSamples <= kDesktopMaxFrameSamples) {
                        lastDecodedSamples = decodedSamples;
                    }
                    if (owner) {
                        owner->m_decoded.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            } else {
                decodedSamples = opus_decode(decoder, nullptr, 0, pcmScratch.data(), lastDecodedSamples, 0);
            }
            if (decodedSamples > 0) {
                const size_t totalSamples = static_cast<size_t>(decodedSamples) * kDesktopChannels;
                const int vol = owner ? owner->m_volume.load(std::memory_order_relaxed) : 100;
                applyDesktopVolume(pcmScratch.data(), totalSamples, vol);
                // Mixed into the one shared SDL playback device; UI sounds use
                // the same device, so Gizlet's single-PCM rk817 never clashes.
                DesktopAudioMixer::instance().queueGame(
                    pcmScratch.data(), static_cast<size_t>(decodedSamples));
                if (owner) {
                    owner->m_latencyMs.store(queuedMs(), std::memory_order_relaxed);
                }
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

    if (!DesktopAudioMixer::instance().ensureStarted()) {
        logError("[Audio] shared SDL playback device unavailable");
        opus_decoder_destroy(impl->decoder);
        delete impl;
        return false;
    }

    impl->jitter.setGapWaitMs(kDesktopGapWaitMs);
    impl->jitter.setWatermarks(24, 12);
    impl->jitter.setHardCap(36);

    DesktopAudioMixer::instance().clearGame();
    DesktopAudioMixer::instance().resetGameStats();
    DesktopAudioMixer::instance().setGamePrebufferFrames(
        static_cast<size_t>((static_cast<uint64_t>(kDesktopPrebufferMs) * kDesktopSampleRate) / 1000ULL));

    m_decoded.store(0);
    m_dropped.store(0);
    m_concealed.store(0);
    m_trimmed.store(0);
    m_latencyMs.store(0);
    m_paused.store(false, std::memory_order_relaxed);
    m_impl = impl;
    impl->feederRunning.store(true);
    m_running.store(true);
    impl->feeder = std::thread([impl]() { impl->feederLoop(); });
    logInfo("[Audio] Desktop shared-mixer Opus player started (48kHz stereo, prebuffer " +
            std::to_string(kDesktopPrebufferMs) + "ms, target " +
            std::to_string(kDesktopTargetQueuedMs) + "ms, max " +
            std::to_string(kDesktopMaxQueuedMs) + "ms, gapWait " +
            std::to_string(kDesktopGapWaitMs) + "ms, UI cues mixed on same device)");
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
        DesktopAudioMixer::instance().setGamePrebufferFrames(0);
        DesktopAudioMixer::instance().clearGame();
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
            DesktopAudioMixer::instance().clearGame();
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
