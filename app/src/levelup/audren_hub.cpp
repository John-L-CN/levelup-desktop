#include "levelup/audren_hub.hpp"

#include "levelup/log.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <malloc.h>
#endif

namespace levelup::audio {

SwitchAudrenHub& SwitchAudrenHub::instance() {
    static SwitchAudrenHub hub;
    return hub;
}

SwitchAudrenHub::~SwitchAudrenHub() {
    shutdown();
}

bool SwitchAudrenHub::isInitialized() const {
    std::lock_guard lock(m_mu);
    return m_initialized;
}

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)

namespace {

constexpr uint8_t kSinkChannelIds[SwitchAudrenHub::kSinkChannels] = {0, 1};

const AudioRendererConfig kHubAudioConfig = {
    .output_rate = AudioRendererOutputRate_48kHz,
    .num_voices = SwitchAudrenHub::kNumVoices,
    .num_effects = 0,
    .num_sinks = 1,
    .num_mix_objs = 1,
    .num_mix_buffers = SwitchAudrenHub::kSinkChannels,
};

size_t alignToMempool(size_t bytes) {
    if (bytes == 0) {
        return AUDREN_MEMPOOL_ALIGNMENT;
    }
    return (bytes + (AUDREN_MEMPOOL_ALIGNMENT - 1)) & ~(AUDREN_MEMPOOL_ALIGNMENT - 1);
}

} // namespace

bool SwitchAudrenHub::ensureInitialized() {
    std::lock_guard lock(m_mu);
    if (m_initialized) {
        return true;
    }

    Result rc = audrenInitialize(&kHubAudioConfig);
    if (R_FAILED(rc)) {
        logError("[AudrenHub] audrenInitialize failed: " + std::to_string(rc));
        return false;
    }
    m_audrenInited = true;

    std::memset(&m_driver, 0, sizeof(m_driver));
    rc = audrvCreate(&m_driver, &kHubAudioConfig, kSinkChannels);
    if (R_FAILED(rc)) {
        logError("[AudrenHub] audrvCreate failed: " + std::to_string(rc));
        audrenExit();
        m_audrenInited = false;
        return false;
    }
    m_driverOpen = true;

    audrvDeviceSinkAdd(&m_driver, AUDREN_DEFAULT_DEVICE_NAME, kSinkChannels, kSinkChannelIds);
    audrvUpdate(&m_driver);

    rc = audrenStartAudioRenderer();
    if (R_FAILED(rc)) {
        logError("[AudrenHub] audrenStartAudioRenderer failed: " + std::to_string(rc));
        audrvClose(&m_driver);
        m_driverOpen = false;
        audrenExit();
        m_audrenInited = false;
        return false;
    }

    m_sfxVoiceUsed.fill(false);
    m_initialized = true;
    logInfo("[AudrenHub] initialized 48kHz stereo renderer (voices=" +
            std::to_string(kNumVoices) + ")");
    return true;
}

void SwitchAudrenHub::shutdown() {
    std::lock_guard lock(m_mu);
    if (m_driverOpen) {
        for (int i = 0; i < kNumVoices; ++i) {
            if (m_driver.in_voices && m_driver.in_voices[i].is_used) {
                audrvVoiceStop(&m_driver, i);
                audrvVoiceDrop(&m_driver, i);
            }
        }
        audrvUpdate(&m_driver);
        audrvClose(&m_driver);
        m_driverOpen = false;
    }
    if (m_audrenInited) {
        audrenExit();
        m_audrenInited = false;
    }
    for (void* ptr : m_ownedMempools) {
        std::free(ptr);
    }
    m_ownedMempools.clear();
    m_streamMempool = nullptr;
    m_streamMempoolBytes = 0;
    m_sfxVoiceUsed.fill(false);
    m_initialized = false;
}

AudioDriver* SwitchAudrenHub::driverLocked() {
    return (m_initialized && m_driverOpen) ? &m_driver : nullptr;
}

void* SwitchAudrenHub::acquireStreamMempoolLocked(size_t poolBytes) {
    if (!m_initialized || !m_driverOpen) {
        return nullptr;
    }
    const size_t alignedBytes = alignToMempool(poolBytes);
    if (m_streamMempool != nullptr) {
        if (alignedBytes > m_streamMempoolBytes) {
            logError("[AudrenHub] stream mempool grow unsupported: requested=" +
                     std::to_string(alignedBytes) + " cached=" +
                     std::to_string(m_streamMempoolBytes));
            return nullptr;
        }
        std::memset(m_streamMempool, 0, m_streamMempoolBytes);
        armDCacheFlush(m_streamMempool, m_streamMempoolBytes);
        return m_streamMempool;
    }

    void* ptr = memalign(AUDREN_MEMPOOL_ALIGNMENT, alignedBytes);
    if (!ptr) {
        logError("[AudrenHub] stream mempool allocation failed bytes=" +
                 std::to_string(alignedBytes));
        return nullptr;
    }
    std::memset(ptr, 0, alignedBytes);
    armDCacheFlush(ptr, alignedBytes);

    const int mpid = audrvMemPoolAdd(&m_driver, ptr, alignedBytes);
    if (mpid < 0) {
        logError("[AudrenHub] audrvMemPoolAdd failed for stream mempool");
        std::free(ptr);
        return nullptr;
    }
    audrvMemPoolAttach(&m_driver, mpid);
    audrvUpdate(&m_driver);

    m_streamMempool = ptr;
    m_streamMempoolBytes = alignedBytes;
    m_ownedMempools.push_back(ptr);
    return m_streamMempool;
}

int SwitchAudrenHub::allocateSfxVoiceLocked() {
    if (!m_initialized || !m_driverOpen) {
        return -1;
    }
    for (int id = kFirstSfxVoiceId; id < kNumVoices; ++id) {
        if (!m_sfxVoiceUsed[static_cast<size_t>(id)] &&
            (!m_driver.in_voices || !m_driver.in_voices[id].is_used)) {
            m_sfxVoiceUsed[static_cast<size_t>(id)] = true;
            return id;
        }
    }
    return -1;
}

void SwitchAudrenHub::registerOwnedMempoolLocked(void* ptr) {
    if (ptr) {
        m_ownedMempools.push_back(ptr);
    }
}

#else

bool SwitchAudrenHub::ensureInitialized() {
    std::lock_guard lock(m_mu);
    m_initialized = true;
    return true;
}

void SwitchAudrenHub::shutdown() {
    std::lock_guard lock(m_mu);
    m_initialized = false;
}

#endif

} // namespace levelup::audio
