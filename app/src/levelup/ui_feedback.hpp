#pragma once

#include "levelup/rumble_switch.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace levelup::feedback {

/// Matches `brls::Sound` enum range [0, _SOUND_MAX).
inline constexpr int kSoundNone = 0;
inline constexpr int kSoundFocusChange = 1;
inline constexpr int kSoundFocusError = 2;
inline constexpr int kSoundClick = 3;
inline constexpr int kSoundBack = 4;
inline constexpr int kSoundFocusSidebar = 5;
inline constexpr int kSoundClickError = 6;
inline constexpr int kSoundHonk = 7;
inline constexpr int kSoundClickSidebar = 8;
inline constexpr int kSoundTouchUnfocus = 9;
inline constexpr int kSoundTouch = 10;
inline constexpr int kSoundSliderTick = 11;
inline constexpr int kSoundSliderRelease = 12;
inline constexpr int kSoundMax = 13;

/// Returns the Switch `qlaunch.bfsar` sound label for a Borealis `Sound` ID, or "".
const char* qlaunchSoundName(int soundId);

/// Exact byte size of a Switch DSP-ADPCM channel with `sampleCount` samples
/// (14 samples per 8-byte frame; partial trailing frame = 1 header + ceil(rem/2)).
size_t dspAdpcmByteSize(uint32_t sampleCount);

/// Maps a slider value inside [minVal, maxVal] to a subtle pitch factor [0.90, 1.15].
float resolveSliderPitch(int value, int minVal, int maxVal);

/// Returns the subtle HD rumble pulse profile for a given UI sound & rumble strength.
input::UiHapticPulse hapticProfileForSound(int soundId, float pitch, float strength01);

/// Synthesizes a clean short 48kHz mono PCM16 fallback cue if `qlaunch.bfsar` is unavailable.
std::vector<int16_t> synthFallbackPcm16(int soundId, int sampleRate = 48000);

/// Preloads Switch official UI sounds (`qlaunch.bfsar` with per-sound synth fallback)
/// into shared `SwitchAudrenHub` voices and immediately unmounts `qlaunch`.
void init();

/// Marks UI feedback shut down (audren voices/pools are freed by `SwitchAudrenHub::shutdown`).
void shutdown();

/// Synchronizes live UI sound & UI haptic preferences from `AppConfig`.
void applyConfig(bool uiSoundEnabled,
                 bool uiHapticEnabled,
                 bool rumbleEnabled,
                 int rumbleStrengthPercent);

bool loadSound(int soundId);
bool playSound(int soundId, float pitch = 1.0f);

} // namespace levelup::feedback
