#include "levelup/ui_feedback.hpp"

#include "levelup/audren_hub.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <malloc.h>
#include <pulsar.h>
#include <switch.h>
#elif !defined(LEVELUP_HOST_TEST)
#include <borealis/core/audio.hpp>
#if defined(__SDL3__)
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#include <SDL_audio.h>
#endif
extern "C" bool levelupSwitchAudioLoad(int sound);
extern "C" bool levelupSwitchAudioPlay(int sound, float pitch);
#endif

namespace levelup::feedback {

const char* qlaunchSoundName(int soundId) {
    switch (soundId) {
    case kSoundFocusChange:
        return "SeBtnFocus";
    case kSoundFocusError:
        return "SeKeyErrorCursor";
    case kSoundClick:
        return "SeBtnDecide";
    case kSoundBack:
        return "SeFooterDecideFinish";
    case kSoundFocusSidebar:
        return "SeNaviFocus";
    case kSoundClickError:
        return "SeKeyError";
    case kSoundHonk:
        return "SeUnlockKeyZR";
    case kSoundClickSidebar:
        return "SeNaviDecide";
    case kSoundTouchUnfocus:
        return "SeTouchUnfocus";
    case kSoundTouch:
        return "SeTouch";
    case kSoundSliderTick:
        return "SeSliderTickOver";
    case kSoundSliderRelease:
        return "SeSliderRelease";
    default:
        return "";
    }
}

size_t dspAdpcmByteSize(uint32_t sampleCount) {
    if (sampleCount == 0) {
        return 0;
    }
    const size_t fullFrames = sampleCount / 14U;
    const size_t rem = sampleCount % 14U;
    return fullFrames * 8U + (rem > 0 ? (1U + (rem + 1U) / 2U) : 0U);
}

float resolveSliderPitch(int value, int minVal, int maxVal) {
    if (maxVal <= minVal) {
        return 1.0f;
    }
    const float frac = std::clamp(
        static_cast<float>(value - minVal) / static_cast<float>(maxVal - minVal),
        0.0f,
        1.0f);
    return std::clamp(0.90f + 0.25f * frac, 0.85f, 1.25f);
}

input::UiHapticPulse hapticProfileForSound(int soundId, float pitch, float strength01) {
    const float s = std::clamp(strength01, 0.0f, 1.0f);
    if (s <= 0.001f) {
        return {};
    }

    switch (soundId) {
    case kSoundFocusChange:
        return {0.04f * s, 150.0f, 0.08f * s, 280.0f, 12, 28, false};
    case kSoundFocusError:
        return {0.14f * s, 120.0f, 0.10f * s, 210.0f, 22, 90, true};
    case kSoundClick:
        return {0.07f * s, 165.0f, 0.14f * s, 330.0f, 16, 25, true};
    case kSoundBack:
        return {0.08f * s, 140.0f, 0.09f * s, 240.0f, 14, 35, true};
    case kSoundFocusSidebar:
        return {0.05f * s, 155.0f, 0.10f * s, 300.0f, 13, 30, false};
    case kSoundClickError:
        return {0.16f * s, 115.0f, 0.12f * s, 200.0f, 24, 90, true};
    case kSoundHonk:
        return {0.12f * s, 155.0f, 0.15f * s, 310.0f, 20, 60, true};
    case kSoundClickSidebar:
        return {0.08f * s, 160.0f, 0.15f * s, 340.0f, 16, 30, true};
    case kSoundTouch:
        return {0.03f * s, 160.0f, 0.06f * s, 310.0f, 10, 30, false};
    case kSoundSliderTick: {
        const float p = std::clamp(pitch, 0.75f, 1.50f);
        return {0.05f * s, 150.0f * p, 0.11f * s, 300.0f * p, 11, 32, false};
    }
    case kSoundSliderRelease:
        return {0.06f * s, 165.0f, 0.12f * s, 350.0f, 14, 40, true};
    case kSoundTouchUnfocus:
    case kSoundNone:
    default:
        return {};
    }
}

std::vector<int16_t> synthFallbackPcm16(int soundId, int sampleRate) {
    if (sampleRate <= 0 || soundId <= kSoundNone || soundId >= kSoundMax) {
        return {};
    }

    struct ToneSpec {
        float f0;
        float f1;
        int durationMs;
        float amp;
        bool twoStep;
    };

    ToneSpec spec{};
    switch (soundId) {
    case kSoundFocusChange:
        spec = {720.0f, 960.0f, 24, 0.14f, false};
        break;
    case kSoundFocusError:
        spec = {240.0f, 180.0f, 52, 0.18f, false};
        break;
    case kSoundClick:
        spec = {880.0f, 1320.0f, 38, 0.20f, true};
        break;
    case kSoundBack:
        spec = {920.0f, 560.0f, 42, 0.18f, true};
        break;
    case kSoundFocusSidebar:
        spec = {640.0f, 880.0f, 26, 0.15f, false};
        break;
    case kSoundClickError:
        spec = {210.0f, 150.0f, 60, 0.20f, false};
        break;
    case kSoundHonk:
        spec = {520.0f, 780.0f, 50, 0.18f, true};
        break;
    case kSoundClickSidebar:
        spec = {760.0f, 1180.0f, 36, 0.19f, true};
        break;
    case kSoundTouchUnfocus:
        spec = {480.0f, 380.0f, 18, 0.08f, false};
        break;
    case kSoundTouch:
        spec = {820.0f, 1020.0f, 18, 0.12f, false};
        break;
    case kSoundSliderTick:
        spec = {1050.0f, 1260.0f, 16, 0.14f, false};
        break;
    case kSoundSliderRelease:
        spec = {940.0f, 1400.0f, 28, 0.16f, true};
        break;
    default:
        return {};
    }

    const size_t count = static_cast<size_t>((sampleRate * spec.durationMs) / 1000);
    if (count == 0) {
        return {};
    }

    std::vector<int16_t> pcm(count, 0);
    constexpr float kTwoPi = 6.28318530718f;
    const size_t attackSamples = std::max<size_t>(1, static_cast<size_t>(sampleRate / 500)); // 2ms
    const size_t splitSample = count / 2;
    float phase = 0.0f;

    for (size_t i = 0; i < count; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(count);
        const float freq = spec.twoStep
                               ? ((i < splitSample) ? spec.f0 : spec.f1)
                               : (spec.f0 + (spec.f1 - spec.f0) * t);
        phase += kTwoPi * freq / static_cast<float>(sampleRate);
        if (phase > kTwoPi) {
            phase -= kTwoPi;
        }

        const float attack = (i < attackSamples)
                                 ? (static_cast<float>(i) / static_cast<float>(attackSamples))
                                 : 1.0f;
        const float decay = std::exp(-5.0f * t);
        const float wave = 0.78f * std::sin(phase) + 0.22f * std::sin(2.0f * phase);
        const float sampleF = wave * attack * decay * spec.amp * 32767.0f;
        pcm[i] = static_cast<int16_t>(std::clamp<int>(
            static_cast<int>(std::lround(sampleF)), SHRT_MIN, SHRT_MAX));
    }
    return pcm;
}

namespace {

std::atomic<bool> g_uiSoundEnabled{true};
std::atomic<bool> g_uiHapticEnabled{true};
std::atomic<bool> g_rumbleEnabled{true};
std::atomic<int> g_rumbleStrength{100};

std::mutex g_feedbackMu;
bool g_initialized = false;
int64_t g_lastSliderTickMs = 0;

int64_t steadyMillisNow() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)

float soundGainForId(int soundId) {
    switch (soundId) {
    case kSoundFocusChange:
    case kSoundTouch:
    case kSoundSliderTick:
    case kSoundTouchUnfocus:
        return 0.78f;
    case kSoundFocusError:
    case kSoundClickError:
        return 0.85f;
    default:
        return 0.88f;
    }
}

std::string formatHexU32(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%x", static_cast<unsigned>(v));
    return std::string(buf);
}

constexpr u64 kQlaunchProgramId = 0x0100000000001000ULL;
constexpr const char* kQlaunchMount = "qlaunch";
constexpr const char* kQlaunchBfsarRelPath = "/sound/qlaunch.bfsar";
constexpr const char* kOverrideBfsarPath = "sdmc:/switch/levelup-nx/qlaunch.bfsar";

struct LoadedChannel {
    int voiceId = -1;
    AudioDriverWaveBuf wavebuf{};
};

struct LoadedSound {
    bool loaded = false;
    bool fromQlaunch = false;
    unsigned int channelCount = 0;
    std::array<LoadedChannel, 2> channels{};
};

std::array<LoadedSound, kSoundMax> g_sounds{};

size_t align64(size_t n) {
    return (n + 63U) & ~size_t{63};
}

size_t alignPool(size_t n) {
    if (n == 0) {
        return AUDREN_MEMPOOL_ALIGNMENT;
    }
    return (n + (AUDREN_MEMPOOL_ALIGNMENT - 1)) & ~(AUDREN_MEMPOOL_ALIGNMENT - 1);
}

std::string resolveExternalAssetPath(const std::string& bfsarDir, const char* rawPath) {
    if (!rawPath || rawPath[0] == '\0') {
        return {};
    }
    std::string path(rawPath);
    if (path.find(':') != std::string::npos) {
        return path;
    }
    if (bfsarDir.empty()) {
        return path;
    }
    if (!path.empty() && path.front() == '/') {
        return bfsarDir + path;
    }
    return bfsarDir + "/" + path;
}

bool fileExists(const char* path) {
    if (!path) {
        return false;
    }
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        return false;
    }
    std::fclose(f);
    return true;
}

bool uploadSingleChannelToHubLocked(audio::SwitchAudrenHub& hub,
                                    AudioDriver* drv,
                                    int totalChannels,
                                    unsigned int chIdx,
                                    PcmFormat pcmFormat,
                                    u32 sampleRate,
                                    u32 sampleCount,
                                    const void* sampleBytes,
                                    size_t dataSize,
                                    const PLSR_BFWAVAdpcmInfo* adpcmInfo,
                                    float volume,
                                    LoadedChannel& outCh) {
    constexpr size_t kMaxUiSoundBytes = 16u * 1024u * 1024u;
    if (!drv || !sampleBytes || dataSize == 0 || dataSize > kMaxUiSoundBytes ||
        sampleCount == 0 || sampleRate == 0) {
        return false;
    }

    const int voiceId = hub.allocateSfxVoiceLocked();
    if (voiceId < 0) {
        logWarn("[UiFeedback] no free SFX voices in SwitchAudrenHub");
        return false;
    }

    const bool isAdpcm = (pcmFormat == PcmFormat_Adpcm && adpcmInfo != nullptr);
    const size_t paramsOffset = align64(dataSize);
    const size_t ctxOffset =
        isAdpcm ? align64(paramsOffset + sizeof(AudioRendererAdpcmParameters)) : paramsOffset;
    const size_t totalBytes =
        isAdpcm ? (ctxOffset + sizeof(AudioRendererAdpcmContext)) : paramsOffset;
    const size_t mempoolSize = alignPool(totalBytes);

    void* mempool = memalign(AUDREN_MEMPOOL_ALIGNMENT, mempoolSize);
    if (!mempool) {
        return false;
    }
    std::memset(mempool, 0, mempoolSize);
    std::memcpy(mempool, sampleBytes, dataSize);

    auto* base = static_cast<uint8_t*>(mempool);
    AudioRendererAdpcmParameters* adpcmParams = nullptr;
    AudioRendererAdpcmContext* adpcmCtx = nullptr;
    if (isAdpcm) {
        adpcmParams = reinterpret_cast<AudioRendererAdpcmParameters*>(base + paramsOffset);
        adpcmCtx = reinterpret_cast<AudioRendererAdpcmContext*>(base + ctxOffset);
        std::memcpy(adpcmParams->coefficients, adpcmInfo->coeffs, sizeof(adpcmParams->coefficients));
        adpcmCtx->index = adpcmInfo->main.header;
        adpcmCtx->history0 = adpcmInfo->main.yn1;
        adpcmCtx->history1 = adpcmInfo->main.yn2;
    }

    armDCacheFlush(mempool, mempoolSize);
    const int mpid = audrvMemPoolAdd(drv, mempool, mempoolSize);
    if (mpid < 0) {
        std::free(mempool);
        return false;
    }
    audrvMemPoolAttach(drv, mpid);
    hub.registerOwnedMempoolLocked(mempool);

    if (!audrvVoiceInit(drv, voiceId, 1, pcmFormat, static_cast<int>(sampleRate))) {
        return false;
    }
    audrvVoiceSetDestinationMix(drv, voiceId, AUDREN_FINAL_MIX_ID);
    audrvVoiceSetVolume(drv, voiceId, volume);

    if (totalChannels == 1) {
        audrvVoiceSetMixFactor(drv, voiceId, 0.5f, 0, 0);
        audrvVoiceSetMixFactor(drv, voiceId, 0.5f, 0, 1);
    } else {
        audrvVoiceSetMixFactor(drv, voiceId, chIdx == 0 ? 0.5f : 0.0f, 0, 0);
        audrvVoiceSetMixFactor(drv, voiceId, chIdx == 1 ? 0.5f : 0.0f, 0, 1);
    }

    std::memset(&outCh.wavebuf, 0, sizeof(outCh.wavebuf));
    outCh.wavebuf.data_raw = mempool;
    outCh.wavebuf.size = dataSize;
    outCh.wavebuf.start_sample_offset = 0;
    outCh.wavebuf.end_sample_offset = static_cast<s32>(sampleCount);
    outCh.wavebuf.is_looping = false;
    outCh.wavebuf.state = AudioDriverWaveBufState_Free;

    if (isAdpcm) {
        outCh.wavebuf.context_addr = adpcmCtx;
        outCh.wavebuf.context_sz = sizeof(AudioRendererAdpcmContext);
        audrvVoiceSetExtraParams(drv, voiceId, adpcmParams, sizeof(AudioRendererAdpcmParameters));
    }

    audrvUpdate(drv);
    outCh.voiceId = voiceId;
    return true;
}

bool loadBfwavIntoSound(const PLSR_BFWAV* bfwav, float volume, LoadedSound& outSound) {
    if (!bfwav) {
        return false;
    }
    PLSR_BFWAVInfo waveInfo{};
    if (PLSR_RC_FAILED(plsrBFWAVReadInfo(bfwav, &waveInfo))) {
        return false;
    }

    const unsigned int chCount = waveInfo.channelInfoTable.info.count;
    if (chCount == 0 || chCount > 2 || waveInfo.sampleRate == 0 || waveInfo.sampleCount == 0) {
        return false;
    }

    PcmFormat pcmFormat = PcmFormat_Invalid;
    size_t dataSize = 0;
    switch (waveInfo.format) {
    case PLSR_BFWAVFormat_PCM_8:
        pcmFormat = PcmFormat_Int8;
        dataSize = waveInfo.sampleCount;
        break;
    case PLSR_BFWAVFormat_PCM_16:
        pcmFormat = PcmFormat_Int16;
        dataSize = static_cast<size_t>(waveInfo.sampleCount) * 2U;
        break;
    case PLSR_BFWAVFormat_DSP_ADPCM:
        pcmFormat = PcmFormat_Adpcm;
        dataSize = dspAdpcmByteSize(waveInfo.sampleCount);
        break;
    default:
        return false;
    }

    if (dataSize == 0) {
        return false;
    }

    struct ChannelPayload {
        PLSR_BFWAVChannelInfo info{};
        std::vector<uint8_t> bytes;
    };
    std::array<ChannelPayload, 2> payloads;
    for (unsigned int ch = 0; ch < chCount; ++ch) {
        if (PLSR_RC_FAILED(plsrBFWAVReadChannelInfo(bfwav, &waveInfo.channelInfoTable, ch, &payloads[ch].info))) {
            return false;
        }
        payloads[ch].bytes.resize(dataSize);
        if (PLSR_RC_FAILED(plsrArchiveReadAt(
                &bfwav->ar, payloads[ch].info.dataOffset, payloads[ch].bytes.data(), dataSize))) {
            return false;
        }
    }

    auto& hub = audio::SwitchAudrenHub::instance();
    std::lock_guard hubLock(hub.mutex());
    AudioDriver* drv = hub.driverLocked();
    if (!drv) {
        return false;
    }

    LoadedSound tmp;
    tmp.channelCount = chCount;
    for (unsigned int ch = 0; ch < chCount; ++ch) {
        const PLSR_BFWAVAdpcmInfo* adpcmPtr =
            (waveInfo.format == PLSR_BFWAVFormat_DSP_ADPCM) ? &payloads[ch].info.adpcmInfo : nullptr;
        if (!uploadSingleChannelToHubLocked(hub,
                                            drv,
                                            static_cast<int>(chCount),
                                            ch,
                                            pcmFormat,
                                            waveInfo.sampleRate,
                                            waveInfo.sampleCount,
                                            payloads[ch].bytes.data(),
                                            dataSize,
                                            adpcmPtr,
                                            volume,
                                            tmp.channels[ch])) {
            return false;
        }
    }

    tmp.loaded = true;
    tmp.fromQlaunch = true;
    outSound = tmp;
    return true;
}

bool loadSoundFromBfsar(const PLSR_BFSAR* bfsar,
                        const std::string& bfsarDir,
                        int soundId,
                        LoadedSound& outSound) {
    const char* name = qlaunchSoundName(soundId);
    if (!bfsar || !name || name[0] == '\0') {
        return false;
    }

    PLSR_BFSARStringSearchInfo searchInfo{};
    if (PLSR_RC_FAILED(plsrBFSARStringSearch(bfsar, name, &searchInfo))) {
        return false;
    }
    if (searchInfo.itemId.type != PLSR_BFSARItemType_Sound) {
        return false;
    }

    PLSR_BFSARSoundInfo soundInfo{};
    if (PLSR_RC_FAILED(plsrBFSARSoundGet(bfsar, searchInfo.itemId.index, &soundInfo))) {
        return false;
    }
    if (soundInfo.type != PLSR_BFSARSoundType_Wave) {
        return false;
    }

    PLSR_BFSARFileInfo soundFileInfo{};
    if (PLSR_RC_FAILED(plsrBFSARFileScan(bfsar, soundInfo.fileIndex, &soundFileInfo))) {
        return false;
    }

    PLSR_BFWSD bfwsd{};
    PLSR_RC rc = PLSR_ResultType_Unsupported;
    if (soundFileInfo.type == PLSR_BFSARFileInfoType_Internal) {
        rc = plsrBFWSDOpenInside(&bfsar->ar, soundFileInfo.internal.offset, &bfwsd);
    } else if (soundFileInfo.type == PLSR_BFSARFileInfoType_External) {
        const std::string extPath = resolveExternalAssetPath(bfsarDir, soundFileInfo.external.path);
        rc = plsrBFWSDOpen(extPath.c_str(), &bfwsd);
    }
    if (PLSR_RC_FAILED(rc)) {
        return false;
    }

    bool ok = false;
    PLSR_BFWSDSoundDataInfo soundDataInfo{};
    PLSR_BFWSDNoteInfo noteInfo{};
    PLSR_BFWSDWaveId waveId{};
    if (PLSR_RC_SUCCEEDED(plsrBFWSDSoundDataGet(&bfwsd, soundInfo.wave.index, &soundDataInfo)) &&
        PLSR_RC_SUCCEEDED(plsrBFWSDSoundDataNoteGet(&bfwsd, &soundDataInfo.noteInfoTable, 0, &noteInfo)) &&
        PLSR_RC_SUCCEEDED(plsrBFWSDWaveIdListGetEntry(&bfwsd, noteInfo.waveIdIndex, &waveId)) &&
        waveId.archiveItemId.type == PLSR_BFSARItemType_WaveArchive) {
        PLSR_BFSARWaveArchiveInfo warInfo{};
        if (PLSR_RC_SUCCEEDED(plsrBFSARWaveArchiveGet(bfsar, waveId.archiveItemId.index, &warInfo))) {
            PLSR_BFSARFileInfo warFileInfo{};
            if (PLSR_RC_SUCCEEDED(plsrBFSARFileScan(bfsar, warInfo.fileIndex, &warFileInfo))) {
                PLSR_BFWAR bfwar{};
                PLSR_RC warRc = PLSR_ResultType_Unsupported;
                if (warFileInfo.type == PLSR_BFSARFileInfoType_Internal) {
                    warRc = plsrBFWAROpenInside(&bfsar->ar, warFileInfo.internal.offset, &bfwar);
                } else if (warFileInfo.type == PLSR_BFSARFileInfoType_External) {
                    const std::string warPath =
                        resolveExternalAssetPath(bfsarDir, warFileInfo.external.path);
                    warRc = plsrBFWAROpen(warPath.c_str(), &bfwar);
                }
                if (PLSR_RC_SUCCEEDED(warRc)) {
                    PLSR_BFWARFileInfo waveFileInfo{};
                    if (PLSR_RC_SUCCEEDED(plsrBFWARFileGet(&bfwar, waveId.index, &waveFileInfo))) {
                        PLSR_BFWAV bfwav{};
                        if (PLSR_RC_SUCCEEDED(plsrBFWAVOpenInside(&bfwar.ar, waveFileInfo.offset, &bfwav))) {
                            ok = loadBfwavIntoSound(&bfwav, soundGainForId(soundId), outSound);
                            plsrBFWAVClose(&bfwav);
                        }
                    }
                    plsrBFWARClose(&bfwar);
                }
            }
        }
    }

    plsrBFWSDClose(&bfwsd);
    return ok;
}

bool loadSynthFallbackIntoSound(int soundId, LoadedSound& outSound) {
    const std::vector<int16_t> pcm =
        synthFallbackPcm16(soundId, audio::SwitchAudrenHub::kSampleRate);
    if (pcm.empty()) {
        return false;
    }

    auto& hub = audio::SwitchAudrenHub::instance();
    std::lock_guard hubLock(hub.mutex());
    AudioDriver* drv = hub.driverLocked();
    if (!drv) {
        return false;
    }

    LoadedSound tmp;
    tmp.channelCount = 1;
    if (!uploadSingleChannelToHubLocked(hub,
                                        drv,
                                        1,
                                        0,
                                        PcmFormat_Int16,
                                        audio::SwitchAudrenHub::kSampleRate,
                                        static_cast<u32>(pcm.size()),
                                        pcm.data(),
                                        pcm.size() * sizeof(int16_t),
                                        nullptr,
                                        soundGainForId(soundId),
                                        tmp.channels[0])) {
        return false;
    }
    tmp.loaded = true;
    tmp.fromQlaunch = false;
    outSound = tmp;
    return true;
}

#endif // __SWITCH__ && !LEVELUP_HOST_TEST

#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
std::array<std::vector<int16_t>, kSoundMax> g_desktopSounds{};
#if defined(__SDL3__)
SDL_AudioStream* g_desktopSfxStream = nullptr;
#else
SDL_AudioDeviceID g_desktopSfxDev = 0;
#endif

void initDesktopSfxAudio() {
    for (int id = 1; id < kSoundMax; ++id) {
        const auto mono = synthFallbackPcm16(id, 48000);
        auto& stereo = g_desktopSounds[static_cast<size_t>(id)];
        stereo.resize(mono.size() * 2);
        for (size_t i = 0; i < mono.size(); ++i) {
            const int16_t s = static_cast<int16_t>((static_cast<int>(mono[i]) * 35) / 100);
            stereo[i * 2] = s;
            stereo[i * 2 + 1] = s;
        }
    }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec want{};
    SDL_zero(want);
    want.freq = 48000;
    want.channels = 2;
#if defined(__SDL3__)
    want.format = SDL_AUDIO_S16LE;
    g_desktopSfxStream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (g_desktopSfxStream) {
        SDL_ResumeAudioStreamDevice(g_desktopSfxStream);
    }
#else
    want.format = AUDIO_S16LSB;
    want.samples = 512;
    SDL_AudioSpec have{};
    g_desktopSfxDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_desktopSfxDev != 0) {
        SDL_PauseAudioDevice(g_desktopSfxDev, 0);
    }
#endif
    brls::NullAudioPlayer::onLoadHook = levelupSwitchAudioLoad;
    brls::NullAudioPlayer::onPlayHook = levelupSwitchAudioPlay;
}

void shutdownDesktopSfxAudio() {
    brls::NullAudioPlayer::onLoadHook = nullptr;
    brls::NullAudioPlayer::onPlayHook = nullptr;
#if defined(__SDL3__)
    if (g_desktopSfxStream) {
        SDL_DestroyAudioStream(g_desktopSfxStream);
        g_desktopSfxStream = nullptr;
    }
#else
    if (g_desktopSfxDev != 0) {
        SDL_CloseAudioDevice(g_desktopSfxDev);
        g_desktopSfxDev = 0;
    }
#endif
    for (auto& s : g_desktopSounds) {
        s.clear();
    }
}

void playDesktopSfx(int soundId, float pitch) {
    if (soundId <= kSoundNone || soundId >= kSoundMax) {
        return;
    }
    const auto& src = g_desktopSounds[static_cast<size_t>(soundId)];
    if (src.empty()) {
        return;
    }
    std::vector<int16_t> resampled;
    const int16_t* dataPtr = src.data();
    size_t sampleCount = src.size();
    if (std::fabs(pitch - 1.0f) >= 0.01f) {
        const size_t srcFrames = src.size() / 2;
        const size_t dstFrames = std::max<size_t>(1, static_cast<size_t>(static_cast<float>(srcFrames) / pitch));
        resampled.resize(dstFrames * 2);
        for (size_t i = 0; i < dstFrames; ++i) {
            const float pos = static_cast<float>(i) * pitch;
            const size_t idx0 = std::min<size_t>(static_cast<size_t>(pos), srcFrames - 1);
            const size_t idx1 = std::min<size_t>(idx0 + 1, srcFrames - 1);
            const float t = pos - static_cast<float>(idx0);
            for (int c = 0; c < 2; ++c) {
                const float v0 = static_cast<float>(src[idx0 * 2 + c]);
                const float v1 = static_cast<float>(src[idx1 * 2 + c]);
                resampled[i * 2 + c] = static_cast<int16_t>(v0 + (v1 - v0) * t);
            }
        }
        dataPtr = resampled.data();
        sampleCount = resampled.size();
    }
    const int byteLen = static_cast<int>(sampleCount * sizeof(int16_t));
#if defined(__SDL3__)
    if (g_desktopSfxStream) {
        if (SDL_GetAudioStreamQueued(g_desktopSfxStream) > 4800) {
            SDL_ClearAudioStream(g_desktopSfxStream);
        }
        SDL_PutAudioStreamData(g_desktopSfxStream, dataPtr, byteLen);
    }
#else
    if (g_desktopSfxDev != 0) {
        if (SDL_GetQueuedAudioSize(g_desktopSfxDev) > 4800) {
            SDL_ClearQueuedAudio(g_desktopSfxDev);
        }
        SDL_QueueAudio(g_desktopSfxDev, dataPtr, static_cast<Uint32>(byteLen));
    }
#endif
}
#endif

} // namespace

void init() {
    std::lock_guard lock(g_feedbackMu);
    if (g_initialized) {
        return;
    }

    auto& hub = audio::SwitchAudrenHub::instance();
    if (!hub.ensureInitialized()) {
        logWarn("[UiFeedback] SwitchAudrenHub init failed; UI sounds disabled");
        return;
    }

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    bool mountedQlaunch = false;
    std::string bfsarPath;
    std::string bfsarDir;

    if (fileExists(kOverrideBfsarPath)) {
        bfsarPath = kOverrideBfsarPath;
        bfsarDir = "sdmc:/switch/levelup-nx";
    } else {
        u64 programId = 0;
        svcGetInfo(&programId, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
        if (programId == kQlaunchProgramId) {
            bfsarPath = std::string("romfs:") + kQlaunchBfsarRelPath;
            bfsarDir = "romfs:/sound";
        } else {
            const Result mountRc = romfsMountDataStorageFromProgram(kQlaunchProgramId, kQlaunchMount);
            if (R_SUCCEEDED(mountRc)) {
                mountedQlaunch = true;
                bfsarPath = std::string(kQlaunchMount) + ":" + kQlaunchBfsarRelPath;
                bfsarDir = std::string(kQlaunchMount) + ":/sound";
            } else {
                logWarn("[UiFeedback] romfsMountDataStorageFromProgram(qlaunch) failed rc=" +
                        formatHexU32(static_cast<uint32_t>(mountRc)) +
                        "; using synthesized Switch UI fallback");
            }
        }
    }

    PLSR_BFSAR qlaunchBfsar{};
    bool bfsarOpened = false;
    if (!bfsarPath.empty()) {
        const PLSR_RC openRc = plsrBFSAROpen(bfsarPath.c_str(), &qlaunchBfsar);
        if (PLSR_RC_SUCCEEDED(openRc)) {
            bfsarOpened = true;
        } else {
            logWarn("[UiFeedback] plsrBFSAROpen(" + bfsarPath + ") failed rc=" +
                    formatHexU32(static_cast<uint32_t>(openRc)) +
                    "; using synthesized Switch UI fallback");
        }
    }

    int qlaunchCount = 0;
    int synthCount = 0;
    for (int id = 1; id < kSoundMax; ++id) {
        LoadedSound slot{};
        if (bfsarOpened && loadSoundFromBfsar(&qlaunchBfsar, bfsarDir, id, slot)) {
            g_sounds[static_cast<size_t>(id)] = slot;
            ++qlaunchCount;
        } else if (loadSynthFallbackIntoSound(id, slot)) {
            g_sounds[static_cast<size_t>(id)] = slot;
            ++synthCount;
        }
    }

    if (bfsarOpened) {
        plsrBFSARClose(&qlaunchBfsar);
    }
    if (mountedQlaunch) {
        romfsUnmount(kQlaunchMount);
    }

    g_initialized = true;
    logInfo("[UiFeedback] ready: qlaunch=" + std::to_string(qlaunchCount) + "/12 synth=" +
            std::to_string(synthCount) + "/12");
#elif !defined(LEVELUP_HOST_TEST)
    initDesktopSfxAudio();
    g_initialized = true;
    logInfo("[UiFeedback] desktop SDL UI SFX ready (12 synthesized tones)");
#else
    g_initialized = true;
#endif
}

void shutdown() {
    std::lock_guard lock(g_feedbackMu);
    g_initialized = false;
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    auto& hub = audio::SwitchAudrenHub::instance();
    std::lock_guard hubLock(hub.mutex());
    if (AudioDriver* drv = hub.driverLocked()) {
        for (int id = 1; id < kSoundMax; ++id) {
            auto& snd = g_sounds[static_cast<size_t>(id)];
            if (!snd.loaded) {
                continue;
            }
            for (unsigned int ch = 0; ch < snd.channelCount; ++ch) {
                if (snd.channels[ch].voiceId >= 0) {
                    audrvVoiceStop(drv, snd.channels[ch].voiceId);
                    audrvVoiceDrop(drv, snd.channels[ch].voiceId);
                }
            }
        }
        audrvUpdate(drv);
    }
    g_sounds.fill(LoadedSound{});
#elif !defined(LEVELUP_HOST_TEST)
    shutdownDesktopSfxAudio();
#endif
}

void applyConfig(bool uiSoundEnabled,
                 bool uiHapticEnabled,
                 bool rumbleEnabled,
                 int rumbleStrengthPercent) {
    g_uiSoundEnabled.store(uiSoundEnabled, std::memory_order_relaxed);
    g_uiHapticEnabled.store(uiHapticEnabled, std::memory_order_relaxed);
    g_rumbleEnabled.store(rumbleEnabled, std::memory_order_relaxed);
    g_rumbleStrength.store(std::clamp(rumbleStrengthPercent, 0, 100), std::memory_order_relaxed);
}

bool loadSound(int soundId) {
    if (soundId <= kSoundNone || soundId >= kSoundMax) {
        return soundId == kSoundNone;
    }
    std::lock_guard lock(g_feedbackMu);
    if (!g_initialized) {
        return false;
    }
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    return g_sounds[static_cast<size_t>(soundId)].loaded;
#else
    return true;
#endif
}

bool playSound(int soundId, float pitch) {
    if (soundId <= kSoundNone || soundId >= kSoundMax) {
        return soundId == kSoundNone;
    }

    const float clampedPitch = std::clamp(pitch, 0.5f, 2.0f);

    {
        std::lock_guard lock(g_feedbackMu);
        if (!g_initialized) {
            return false;
        }
        if (soundId == kSoundSliderTick) {
            const int64_t nowMs = steadyMillisNow();
            if (g_lastSliderTickMs > 0 && (nowMs - g_lastSliderTickMs) < 32) {
                return true;
            }
            g_lastSliderTickMs = nowMs;
        }
    }

    bool playedAudio = false;
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    if (g_uiSoundEnabled.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_feedbackMu);
        auto& snd = g_sounds[static_cast<size_t>(soundId)];
        if (g_initialized && snd.loaded && snd.channelCount > 0) {
            auto& hub = audio::SwitchAudrenHub::instance();
            std::lock_guard hubLock(hub.mutex());
            if (AudioDriver* drv = hub.driverLocked()) {
                for (unsigned int ch = 0; ch < snd.channelCount; ++ch) {
                    const int vid = snd.channels[ch].voiceId;
                    if (vid < 0) {
                        continue;
                    }
                    audrvVoiceStop(drv, vid);
                    audrvVoiceSetPitch(drv, vid, clampedPitch);
                    audrvVoiceAddWaveBuf(drv, vid, &snd.channels[ch].wavebuf);
                    audrvVoiceStart(drv, vid);
                }
                audrvUpdate(drv);
                playedAudio = true;
            }
        }
    }
#elif !defined(LEVELUP_HOST_TEST)
    if (g_uiSoundEnabled.load(std::memory_order_relaxed)) {
        std::lock_guard lock(g_feedbackMu);
        if (g_initialized) {
            playDesktopSfx(soundId, clampedPitch);
            playedAudio = true;
        }
    }
#endif

    if (g_uiHapticEnabled.load(std::memory_order_relaxed) &&
        g_rumbleEnabled.load(std::memory_order_relaxed)) {
        const int strength = g_rumbleStrength.load(std::memory_order_relaxed);
        if (strength > 0) {
            const float strength01 = static_cast<float>(strength) / 100.0f;
            const input::UiHapticPulse pulse =
                hapticProfileForSound(soundId, clampedPitch, strength01);
            if (pulse.durationMs > 0) {
                input::triggerUiHaptic(pulse);
            }
        }
    }

    return playedAudio || !g_uiSoundEnabled.load(std::memory_order_relaxed);
}

#if !defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
std::array<std::vector<int16_t>, kSoundMax> g_desktopSounds{};
#if defined(__SDL3__)
SDL_AudioStream* g_desktopSfxStream = nullptr;
#else
SDL_AudioDeviceID g_desktopSfxDev = 0;
#endif

void initDesktopSfxAudio() {
    for (int id = 1; id < kSoundMax; ++id) {
        const auto mono = synthFallbackPcm16(id, 48000);
        auto& stereo = g_desktopSounds[static_cast<size_t>(id)];
        stereo.resize(mono.size() * 2);
        for (size_t i = 0; i < mono.size(); ++i) {
            const int16_t s = static_cast<int16_t>((static_cast<int>(mono[i]) * 35) / 100);
            stereo[i * 2] = s;
            stereo[i * 2 + 1] = s;
        }
    }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec want{};
    SDL_zero(want);
    want.freq = 48000;
    want.channels = 2;
#if defined(__SDL3__)
    want.format = SDL_AUDIO_S16LE;
    g_desktopSfxStream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (g_desktopSfxStream) {
        SDL_ResumeAudioStreamDevice(g_desktopSfxStream);
    }
#else
    want.format = AUDIO_S16LSB;
    want.samples = 512;
    SDL_AudioSpec have{};
    g_desktopSfxDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_desktopSfxDev != 0) {
        SDL_PauseAudioDevice(g_desktopSfxDev, 0);
    }
#endif
    brls::NullAudioPlayer::onLoadHook = levelupSwitchAudioLoad;
    brls::NullAudioPlayer::onPlayHook = levelupSwitchAudioPlay;
}

void shutdownDesktopSfxAudio() {
    brls::NullAudioPlayer::onLoadHook = nullptr;
    brls::NullAudioPlayer::onPlayHook = nullptr;
#if defined(__SDL3__)
    if (g_desktopSfxStream) {
        SDL_DestroyAudioStream(g_desktopSfxStream);
        g_desktopSfxStream = nullptr;
    }
#else
    if (g_desktopSfxDev != 0) {
        SDL_CloseAudioDevice(g_desktopSfxDev);
        g_desktopSfxDev = 0;
    }
#endif
    for (auto& s : g_desktopSounds) {
        s.clear();
    }
}

void playDesktopSfx(int soundId, float pitch) {
    if (soundId <= kSoundNone || soundId >= kSoundMax) {
        return;
    }
    const auto& src = g_desktopSounds[static_cast<size_t>(soundId)];
    if (src.empty()) {
        return;
    }
    std::vector<int16_t> resampled;
    const int16_t* dataPtr = src.data();
    size_t sampleCount = src.size();
    if (std::fabs(pitch - 1.0f) >= 0.01f) {
        const size_t srcFrames = src.size() / 2;
        const size_t dstFrames = std::max<size_t>(1, static_cast<size_t>(static_cast<float>(srcFrames) / pitch));
        resampled.resize(dstFrames * 2);
        for (size_t i = 0; i < dstFrames; ++i) {
            const float pos = static_cast<float>(i) * pitch;
            const size_t idx0 = std::min<size_t>(static_cast<size_t>(pos), srcFrames - 1);
            const size_t idx1 = std::min<size_t>(idx0 + 1, srcFrames - 1);
            const float t = pos - static_cast<float>(idx0);
            for (int c = 0; c < 2; ++c) {
                const float v0 = static_cast<float>(src[idx0 * 2 + c]);
                const float v1 = static_cast<float>(src[idx1 * 2 + c]);
                resampled[i * 2 + c] = static_cast<int16_t>(v0 + (v1 - v0) * t);
            }
        }
        dataPtr = resampled.data();
        sampleCount = resampled.size();
    }
    const int byteLen = static_cast<int>(sampleCount * sizeof(int16_t));
#if defined(__SDL3__)
    if (g_desktopSfxStream) {
        if (SDL_GetAudioStreamQueued(g_desktopSfxStream) > 4800) {
            SDL_ClearAudioStream(g_desktopSfxStream);
        }
        SDL_PutAudioStreamData(g_desktopSfxStream, dataPtr, byteLen);
    }
#else
    if (g_desktopSfxDev != 0) {
        if (SDL_GetQueuedAudioSize(g_desktopSfxDev) > 4800) {
            SDL_ClearQueuedAudio(g_desktopSfxDev);
        }
        SDL_QueueAudio(g_desktopSfxDev, dataPtr, static_cast<Uint32>(byteLen));
    }
#endif
}
#endif

} // namespace levelup::feedback

#ifndef LEVELUP_HOST_TEST
extern "C" bool levelupSwitchAudioLoad(int sound) {
    return levelup::feedback::loadSound(sound);
}

extern "C" bool levelupSwitchAudioPlay(int sound, float pitch) {
    return levelup::feedback::playSound(sound, pitch);
}
#endif
