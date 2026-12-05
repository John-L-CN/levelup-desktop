#include "levelup/ui_feedback.hpp"
#include "levelup/store.hpp"

#include <cassert>
#include <climits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace levelup::feedback;

int main() {
    // 1. Exact qlaunch BFSAR sound name mapping for all Borealis Sound IDs
    assert(std::string(qlaunchSoundName(kSoundNone)).empty());
    assert(std::strcmp(qlaunchSoundName(kSoundFocusChange), "SeBtnFocus") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundFocusError), "SeKeyErrorCursor") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundClick), "SeBtnDecide") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundBack), "SeFooterDecideFinish") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundFocusSidebar), "SeNaviFocus") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundClickError), "SeKeyError") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundHonk), "SeUnlockKeyZR") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundClickSidebar), "SeNaviDecide") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundTouchUnfocus), "SeTouchUnfocus") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundTouch), "SeTouch") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundSliderTick), "SeSliderTickOver") == 0);
    assert(std::strcmp(qlaunchSoundName(kSoundSliderRelease), "SeSliderRelease") == 0);
    assert(std::string(qlaunchSoundName(-1)).empty());
    assert(std::string(qlaunchSoundName(kSoundMax)).empty());

    // 2. DSP-ADPCM exact byte sizing (14 samples / 8 bytes; partial frame = 1 + ceil(rem/2))
    assert(dspAdpcmByteSize(0) == 0);
    assert(dspAdpcmByteSize(1) == 2);
    assert(dspAdpcmByteSize(2) == 2);
    assert(dspAdpcmByteSize(3) == 3);
    assert(dspAdpcmByteSize(14) == 8);
    assert(dspAdpcmByteSize(15) == 10);
    assert(dspAdpcmByteSize(28) == 16);
    assert(dspAdpcmByteSize(29) == 18);

    // 3. Slider pitch mapping [0.90, 1.15]
    assert(std::fabs(resolveSliderPitch(0, 0, 100) - 0.90f) < 1e-5f);
    assert(std::fabs(resolveSliderPitch(50, 0, 100) - 1.025f) < 1e-5f);
    assert(std::fabs(resolveSliderPitch(100, 0, 100) - 1.15f) < 1e-5f);
    assert(std::fabs(resolveSliderPitch(-10, 0, 100) - 0.90f) < 1e-5f);
    assert(std::fabs(resolveSliderPitch(500, 0, 100) - 1.15f) < 1e-5f);
    assert(std::fabs(resolveSliderPitch(50, 100, 100) - 1.0f) < 1e-5f);

    // 4. Subtle HD rumble profiles & strength scaling
    {
        const auto zeroStr = hapticProfileForSound(kSoundClick, 1.0f, 0.0f);
        assert(zeroStr.durationMs == 0);

        const auto fullClick = hapticProfileForSound(kSoundClick, 1.0f, 1.0f);
        const auto halfClick = hapticProfileForSound(kSoundClick, 1.0f, 0.5f);
        assert(fullClick.durationMs > 0 && fullClick.durationMs <= 24);
        assert(fullClick.ampHigh > 0.0f && fullClick.ampHigh <= 0.20f);
        assert(fullClick.preempt);
        assert(std::fabs(halfClick.ampHigh - fullClick.ampHigh * 0.5f) < 1e-5f);

        const auto focus = hapticProfileForSound(kSoundFocusChange, 1.0f, 1.0f);
        assert(focus.durationMs > 0 && !focus.preempt);

        const auto unfocus = hapticProfileForSound(kSoundTouchUnfocus, 1.0f, 1.0f);
        assert(unfocus.durationMs == 0);

        const auto tickLo = hapticProfileForSound(kSoundSliderTick, 0.90f, 1.0f);
        const auto tickHi = hapticProfileForSound(kSoundSliderTick, 1.15f, 1.0f);
        assert(tickLo.durationMs > 0 && tickLo.cooldownMs >= 30);
        assert(tickHi.freqHigh > tickLo.freqHigh);
    }

    // 5. Fallback PCM16 synthesis sanity check for all 12 sounds
    for (int id = 1; id < kSoundMax; ++id) {
        const auto pcm = synthFallbackPcm16(id, 48000);
        assert(!pcm.empty());
        assert(pcm.size() <= 4800); // < 100ms
        int peak = 0;
        for (int16_t s : pcm) {
            assert(s >= SHRT_MIN && s <= SHRT_MAX);
            peak = std::max(peak, std::abs(static_cast<int>(s)));
        }
        assert(peak > 100);
    }
    assert(synthFallbackPcm16(kSoundNone, 48000).empty());
    assert(synthFallbackPcm16(kSoundMax, 48000).empty());

    // 6. Store config persistence & backward-compatible defaults for uiSoundEnabled / uiHapticEnabled
    {
        const std::string tmpDir =
            (std::filesystem::temp_directory_path() / "levelup_nx_ui_feedback_store_test").string();
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        ec.clear();
        std::filesystem::create_directories(tmpDir, ec);
        assert(!ec);

        levelup::Store store(tmpDir, "");
        const levelup::AppConfig cDefault = store.loadConfig();
        assert(cDefault.uiSoundEnabled == true);
        assert(cDefault.uiHapticEnabled == true);

        levelup::AppConfig c1 = cDefault;
        c1.uiSoundEnabled = false;
        c1.uiHapticEnabled = false;
        assert(store.saveConfig(c1));

        const levelup::AppConfig c2 = store.loadConfig();
        assert(c2.uiSoundEnabled == false);
        assert(c2.uiHapticEnabled == false);

        {
            std::ofstream out(store.configPath(), std::ios::trunc);
            assert(out.is_open());
            out << "{\"deviceId\":\"0123456789abcdef0123456789abcdef\"}\n";
        }
        const levelup::AppConfig cLegacy = store.loadConfig();
        assert(cLegacy.deviceId == "0123456789abcdef0123456789abcdef");
        assert(cLegacy.uiSoundEnabled == true);
        assert(cLegacy.uiHapticEnabled == true);

        std::filesystem::remove_all(tmpDir, ec);
    }

    std::cout << "test_m11_ui_feedback: ALL PASSED\n";
    return 0;
}
