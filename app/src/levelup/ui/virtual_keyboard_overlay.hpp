#pragma once

#include "levelup/switch_input_bridge.hpp"

#include <borealis.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace levelup::ui {

/// Apple-style translucent on-screen virtual keyboard for Switch cloud streaming.
/// Sends real Windows VK keystrokes (including YTCX 0x0A/0x0B CN/EN IME toggle)
/// and supports both direct touch and controller D-pad/stick navigation.
class VirtualKeyboardOverlay {
  public:
    using SendKeyFn = std::function<bool(uint16_t vk, bool down, uint8_t mod)>;
    using CloseFn = std::function<void()>;
    using TextChangedFn = std::function<void(const std::string&)>;
    using TextConfirmFn = std::function<void(const std::string&)>;

    void setCallbacks(SendKeyFn sendKey, CloseFn onClose);
    void setTextCallbacks(TextChangedFn onChanged, TextConfirmFn onConfirm, CloseFn onClose);

    /// Streaming mode: sends real VK keystrokes to the remote PC.
    void open();
    /// Local text-input mode (lobby search): edits m_text, no VK keys are sent.
    void openForText(const std::string& initialText);
    void close();
    bool isOpen() const { return m_open; }
    bool isTextMode() const { return m_textMode; }
    const std::string& text() const { return m_text; }

    void update(float viewX, float viewY, float viewW, float viewH);
    void draw(NVGcontext* vg, float viewX, float viewY, float viewW, float viewH);

  private:
    enum class Page {
        Letters,
        Symbols,
    };

    enum class KeyRole {
        Normal,
        Function,
        ImeToggle,
        Shift,
        Ctrl,
        Alt,
        Win,
        PageSwitch,
        Close,
        Space,
        Enter,
        Confirm,
        Clear,
        Backspace,
        ArrowUp,
        ArrowDown,
        ArrowLeft,
        ArrowRight,
        CtrlShift,
        WinSpace,
    };

    struct KeyDef {
        std::string label;
        std::string shiftLabel;
        uint16_t vk = 0;
        uint16_t shiftVk = 0;
        bool autoShift = false;
        bool shiftAutoShift = false;
        float weight = 1.0f;
        KeyRole role = KeyRole::Normal;
    };

    struct LayoutKey {
        KeyDef def;
        input::TouchHitRect rect{};
        int row = 0;
        int col = 0;
    };

    void rebuildLayout(float viewX, float viewY, float viewW, float viewH);
    void handleTouch(float viewX, float viewY, float viewW, float viewH);
    void handleController();

    void pressKeyDown(const KeyDef& def);
    void releaseHeldTouchKey();
    void pressKeyControllerDown(const KeyDef& def);
    void releaseHeldControllerKey();
    void toggleImeMode();
    void moveFocus(int dRow, int dCol);
    void releaseAllActiveKeys();
    void appendText(const std::string& text);
    void backspaceText();
    void confirmText();
    bool handleTextKey(const KeyDef& def);

    void sendStroke(uint16_t vk, bool needShift);
    void sendComboStroke(uint16_t vk1, uint16_t vk2, uint8_t mod);
    void sendModifiersAndKey(uint16_t vk, bool down, bool needShift);
    void drawKeyIcon(NVGcontext* vg, KeyRole role, const input::TouchHitRect& rect, NVGcolor color, bool filled) const;
    uint8_t currentModifierMask(bool includeShift) const;

    bool m_open = false;
    bool m_textMode = false;
    Page m_page = Page::Letters;
    bool m_shiftActive = false;
    bool m_ctrlActive = false;
    bool m_altActive = false;
    bool m_winActive = false;
    bool m_cnMode = false;

    SendKeyFn m_sendKey;
    CloseFn m_onClose;
    TextChangedFn m_onTextChanged;
    TextConfirmFn m_onTextConfirm;
    std::string m_text;
    size_t m_maxTextBytes = 96;

    input::TouchHitRect m_panelRect{};
    std::vector<std::vector<LayoutKey>> m_rows;

    // Touch state
    int m_activeFingerId = -1;
    int m_pressedRow = -1;
    int m_pressedCol = -1;
    bool m_touchOutsideStarted = false;
    uint16_t m_heldTouchVk = 0;
    bool m_heldTouchShift = false;
    uint8_t m_heldTouchMod = 0;

    // Controller navigation state
    int m_focusRow = 2; // Start near home row ('a'..'l')
    int m_focusCol = 4;
    bool m_showFocusRing = true;
    bool m_prevButtons[brls::_BUTTON_MAX]{};
    std::chrono::steady_clock::time_point m_navRepeatNext{};
    int m_navHeldDir = -1; // 0=up, 1=down, 2=left, 3=right
    uint16_t m_heldCtrlVk = 0;
    bool m_heldCtrlShift = false;
    int m_heldCtrlRow = -1;
    int m_heldCtrlCol = -1;

    // Visual pulse for controller A-tap
    int m_flashRow = -1;
    int m_flashCol = -1;
    std::chrono::steady_clock::time_point m_flashUntil{};
};

} // namespace levelup::ui
