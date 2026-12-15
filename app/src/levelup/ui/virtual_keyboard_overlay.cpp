#include "levelup/ui/virtual_keyboard_overlay.hpp"

#include "levelup/input_packet.hpp"
#include "levelup/ui/lobby_theme.hpp"
#include "levelup/ui_feedback.hpp"

#include <algorithm>
#include <cmath>

namespace levelup::ui {

namespace {

constexpr uint16_t kVkBackspace = 0x08;
constexpr uint16_t kVkTab = 0x09;
constexpr uint16_t kVkReturn = 0x0D;
constexpr uint16_t kVkEscape = 0x1B;
constexpr uint16_t kVkSpace = 0x20;
constexpr uint16_t kVkLeft = 0x25;
constexpr uint16_t kVkUp = 0x26;
constexpr uint16_t kVkRight = 0x27;
constexpr uint16_t kVkDown = 0x28;
constexpr uint16_t kVkDelete = 0x2E;

constexpr uint16_t kVkF1 = 0x70;
constexpr uint16_t kVkF2 = 0x71;
constexpr uint16_t kVkF3 = 0x72;
constexpr uint16_t kVkF4 = 0x73;
constexpr uint16_t kVkF5 = 0x74;
constexpr uint16_t kVkF6 = 0x75;
constexpr uint16_t kVkF7 = 0x76;
constexpr uint16_t kVkF8 = 0x77;
constexpr uint16_t kVkF9 = 0x78;
constexpr uint16_t kVkF10 = 0x79;

} // namespace

void VirtualKeyboardOverlay::setCallbacks(SendKeyFn sendKey, CloseFn onClose) {
    m_sendKey = std::move(sendKey);
    m_onClose = std::move(onClose);
    m_textMode = false;
}

void VirtualKeyboardOverlay::setTextCallbacks(TextChangedFn onChanged,
                                              TextConfirmFn onConfirm,
                                              CloseFn onClose) {
    m_onTextChanged = std::move(onChanged);
    m_onTextConfirm = std::move(onConfirm);
    m_onClose = std::move(onClose);
    m_sendKey = nullptr;
}

void VirtualKeyboardOverlay::open() {
    if (m_open) {
        return;
    }
    m_open = true;
    m_textMode = false;
    m_page = Page::Letters;
    m_shiftActive = false;
    m_ctrlActive = false;
    m_altActive = false;
    m_winActive = false;
    m_cnMode = false;
    m_activeFingerId = -1;
    m_pressedRow = -1;
    m_pressedCol = -1;
    m_touchOutsideStarted = false;
    m_heldTouchVk = 0;
    m_heldTouchShift = false;
    m_heldTouchMod = 0;
    m_focusRow = 2;
    m_focusCol = 4;
    m_showFocusRing = true;
    m_navHeldDir = -1;
    m_heldCtrlVk = 0;
    m_heldCtrlShift = false;
    m_heldCtrlRow = -1;
    m_heldCtrlCol = -1;
    m_flashRow = -1;
    m_flashCol = -1;
    std::fill(std::begin(m_prevButtons), std::end(m_prevButtons), false);

    // Match official APK (GamePadManager.showKeyboard): sync cloud IME to EN on open.
    if (m_sendKey) {
        sendStroke(input::kVkImeEn, false);
    }

    // Seed previous controller state so the button that opened the keyboard
    // does not immediately fire on the first frame.
    if (auto* plat = brls::Application::getPlatform()) {
        if (auto* im = plat->getInputManager()) {
            brls::ControllerState st{};
            im->updateUnifiedControllerState(&st);
            if (brls::Application::isSwapInputKeys()) {
                std::swap(st.buttons[brls::BUTTON_A], st.buttons[brls::BUTTON_B]);
                std::swap(st.buttons[brls::BUTTON_X], st.buttons[brls::BUTTON_Y]);
            }
            for (int i = 0; i < brls::_BUTTON_MAX; ++i) {
                m_prevButtons[i] = st.buttons[i];
            }
        }
    }
}

void VirtualKeyboardOverlay::openForText(const std::string& initialText) {
    if (m_open) {
        return;
    }
    m_open = true;
    m_textMode = true;
    m_text = initialText;
    m_page = Page::Letters;
    m_shiftActive = false;
    m_ctrlActive = false;
    m_altActive = false;
    m_winActive = false;
    m_cnMode = false;
    m_activeFingerId = -1;
    m_pressedRow = -1;
    m_pressedCol = -1;
    m_touchOutsideStarted = false;
    m_heldTouchVk = 0;
    m_heldTouchShift = false;
    m_heldTouchMod = 0;
    m_focusRow = 2;
    m_focusCol = 4;
    m_showFocusRing = true;
    m_navHeldDir = -1;
    m_heldCtrlVk = 0;
    m_heldCtrlShift = false;
    m_heldCtrlRow = -1;
    m_heldCtrlCol = -1;
    m_flashRow = -1;
    m_flashCol = -1;
    std::fill(std::begin(m_prevButtons), std::end(m_prevButtons), false);

    if (auto* plat = brls::Application::getPlatform()) {
        if (auto* im = plat->getInputManager()) {
            brls::ControllerState st{};
            im->updateUnifiedControllerState(&st);
            if (brls::Application::isSwapInputKeys()) {
                std::swap(st.buttons[brls::BUTTON_A], st.buttons[brls::BUTTON_B]);
                std::swap(st.buttons[brls::BUTTON_X], st.buttons[brls::BUTTON_Y]);
            }
            for (int i = 0; i < brls::_BUTTON_MAX; ++i) {
                m_prevButtons[i] = st.buttons[i];
            }
        }
    }
}

void VirtualKeyboardOverlay::close() {
    if (!m_open) {
        return;
    }
    releaseAllActiveKeys();
    m_open = false;
    m_activeFingerId = -1;
    m_pressedRow = -1;
    m_pressedCol = -1;
    m_touchOutsideStarted = false;
    if (m_onClose) {
        m_onClose();
    }
}

void VirtualKeyboardOverlay::update(float viewX, float viewY, float viewW, float viewH) {
    if (!m_open) {
        return;
    }
    rebuildLayout(viewX, viewY, viewW, viewH);
    handleTouch(viewX, viewY, viewW, viewH);
    if (!m_open) {
        return;
    }
    handleController();
}

void VirtualKeyboardOverlay::rebuildLayout(float viewX, float viewY, float viewW, float viewH) {
    // Must fit 640x480 R36S: never wider than the screen, and leave the top
    // 100px free for the lobby's search field (or stream HUD).
    const float panelW = std::min(1080.0f, std::max(320.0f, viewW - 32.0f));
    const float panelH = std::min(366.0f, std::max(240.0f, viewH - 100.0f));
    const float panelX = viewX + (viewW - panelW) * 0.5f;
    const float panelY = viewY + viewH - panelH - 8.0f;
    m_panelRect = {panelX, panelY, panelW, panelH};

    // Build key definitions for current page.
    std::vector<std::vector<KeyDef>> defs;
    defs.reserve(6);

    // Row 0: utility & modifier bar. Text mode keeps only what a local search
    // field needs (no Ctrl/Alt/Win or Chinese IME toggles).
    if (m_textMode) {
        defs.push_back({
            {"取消", "", 0, 0, false, false, 0.95f, KeyRole::Close},
            {"清空", "", 0, 0, false, false, 0.95f, KeyRole::Clear},
            {"⇧", "", 0, 0, false, false, 0.85f, KeyRole::Shift},
            {"空格", "", kVkSpace, 0, false, false, 1.5f, KeyRole::Space},
            {"确定", "", 0, 0, false, false, 1.15f, KeyRole::Confirm},
        });
    } else {
        defs.push_back({
            {"Esc", "", kVkEscape, 0, false, false, 0.85f, KeyRole::Function},
            {"Tab", "", kVkTab, 0, false, false, 0.85f, KeyRole::Function},
            {"Ctrl", "", input::kVkCtrl, 0, false, false, 0.85f, KeyRole::Ctrl},
            {"Alt", "", input::kVkAlt, 0, false, false, 0.8f, KeyRole::Alt},
            {"Win+Space", "", 0, 0, false, false, 1.3f, KeyRole::WinSpace},
            {"Ctrl+Shift", "", 0, 0, false, false, 1.25f, KeyRole::CtrlShift},
            {"", "", kVkUp, 0, false, false, 0.8f, KeyRole::ArrowUp},
            {"", "", kVkDown, 0, false, false, 0.8f, KeyRole::ArrowDown},
            {"收起", "", 0, 0, false, false, 1.05f, KeyRole::Close},
        });
    }

    if (m_page == Page::Letters) {
        // Row 1: Numbers + Backspace (critical for Chinese Pinyin candidate selection)
        defs.push_back({
            {"1", "!", '1', '1', false, true, 1.0f, KeyRole::Normal},
            {"2", "@", '2', '2', false, true, 1.0f, KeyRole::Normal},
            {"3", "#", '3', '3', false, true, 1.0f, KeyRole::Normal},
            {"4", "$", '4', '4', false, true, 1.0f, KeyRole::Normal},
            {"5", "%", '5', '5', false, true, 1.0f, KeyRole::Normal},
            {"6", "^", '6', '6', false, true, 1.0f, KeyRole::Normal},
            {"7", "&", '7', '7', false, true, 1.0f, KeyRole::Normal},
            {"8", "*", '8', '8', false, true, 1.0f, KeyRole::Normal},
            {"9", "(", '9', '9', false, true, 1.0f, KeyRole::Normal},
            {"0", ")", '0', '0', false, true, 1.0f, KeyRole::Normal},
            {"⌫", "", kVkBackspace, 0, false, false, 1.45f, KeyRole::Backspace},
        });
        // Row 2: QWERTY
        defs.push_back({
            {"q", "Q", 'Q', 'Q', false, true, 1.0f, KeyRole::Normal},
            {"w", "W", 'W', 'W', false, true, 1.0f, KeyRole::Normal},
            {"e", "E", 'E', 'E', false, true, 1.0f, KeyRole::Normal},
            {"r", "R", 'R', 'R', false, true, 1.0f, KeyRole::Normal},
            {"t", "T", 'T', 'T', false, true, 1.0f, KeyRole::Normal},
            {"y", "Y", 'Y', 'Y', false, true, 1.0f, KeyRole::Normal},
            {"u", "U", 'U', 'U', false, true, 1.0f, KeyRole::Normal},
            {"i", "I", 'I', 'I', false, true, 1.0f, KeyRole::Normal},
            {"o", "O", 'O', 'O', false, true, 1.0f, KeyRole::Normal},
            {"p", "P", 'P', 'P', false, true, 1.0f, KeyRole::Normal},
        });
        // Row 3: ASDF + Enter
        defs.push_back({
            {"a", "A", 'A', 'A', false, true, 1.0f, KeyRole::Normal},
            {"s", "S", 'S', 'S', false, true, 1.0f, KeyRole::Normal},
            {"d", "D", 'D', 'D', false, true, 1.0f, KeyRole::Normal},
            {"f", "F", 'F', 'F', false, true, 1.0f, KeyRole::Normal},
            {"g", "G", 'G', 'G', false, true, 1.0f, KeyRole::Normal},
            {"h", "H", 'H', 'H', false, true, 1.0f, KeyRole::Normal},
            {"j", "J", 'J', 'J', false, true, 1.0f, KeyRole::Normal},
            {"k", "K", 'K', 'K', false, true, 1.0f, KeyRole::Normal},
            {"l", "L", 'L', 'L', false, true, 1.0f, KeyRole::Normal},
            {"⏎", "", kVkReturn, 0, false, false, 1.65f, KeyRole::Enter},
        });
        // Row 4: Shift + ZXCVBNM + , .
        defs.push_back({
            {"⇧", "", 0, 0, false, false, 1.45f, KeyRole::Shift},
            {"z", "Z", 'Z', 'Z', false, true, 1.0f, KeyRole::Normal},
            {"x", "X", 'X', 'X', false, true, 1.0f, KeyRole::Normal},
            {"c", "C", 'C', 'C', false, true, 1.0f, KeyRole::Normal},
            {"v", "V", 'V', 'V', false, true, 1.0f, KeyRole::Normal},
            {"b", "B", 'B', 'B', false, true, 1.0f, KeyRole::Normal},
            {"n", "N", 'N', 'N', false, true, 1.0f, KeyRole::Normal},
            {"m", "M", 'M', 'M', false, true, 1.0f, KeyRole::Normal},
            {",", "<", 0xBC, 0xBC, false, true, 1.0f, KeyRole::Normal},
            {".", ">", 0xBE, 0xBE, false, true, 1.0f, KeyRole::Normal},
        });
        // Row 5: Bottom action bar
        if (m_textMode) {
            defs.push_back({
                {"符号", "", 0, 0, false, false, 1.25f, KeyRole::PageSwitch},
                {"空格", "", kVkSpace, 0, false, false, 2.8f, KeyRole::Space},
                {"⌫", "", kVkBackspace, 0, false, false, 1.4f, KeyRole::Backspace},
                {"确定", "", 0, 0, false, false, 1.5f, KeyRole::Confirm},
            });
        } else {
            defs.push_back({
                {"符号", "", 0, 0, false, false, 1.35f, KeyRole::PageSwitch},
                {"中/英", "", 0, 0, false, false, 1.35f, KeyRole::ImeToggle},
                {"空格", "", kVkSpace, 0, false, false, 4.4f, KeyRole::Space},
                {"", "", kVkLeft, 0, false, false, 1.0f, KeyRole::ArrowLeft},
                {"", "", kVkRight, 0, false, false, 1.0f, KeyRole::ArrowRight},
                {"/", "?", 0xBF, 0xBF, false, true, 1.0f, KeyRole::Normal},
            });
        }
    } else {
        // Symbols & F-keys page
        defs.push_back({
            {"!", "", '1', 0, true, false, 1.0f, KeyRole::Normal},
            {"@", "", '2', 0, true, false, 1.0f, KeyRole::Normal},
            {"#", "", '3', 0, true, false, 1.0f, KeyRole::Normal},
            {"$", "", '4', 0, true, false, 1.0f, KeyRole::Normal},
            {"%", "", '5', 0, true, false, 1.0f, KeyRole::Normal},
            {"^", "", '6', 0, true, false, 1.0f, KeyRole::Normal},
            {"&", "", '7', 0, true, false, 1.0f, KeyRole::Normal},
            {"*", "", '8', 0, true, false, 1.0f, KeyRole::Normal},
            {"(", "", '9', 0, true, false, 1.0f, KeyRole::Normal},
            {")", "", '0', 0, true, false, 1.0f, KeyRole::Normal},
            {"⌫", "", kVkBackspace, 0, false, false, 1.45f, KeyRole::Backspace},
        });
        defs.push_back({
            {"`", "", 0xC0, 0, false, false, 1.0f, KeyRole::Normal},
            {"~", "", 0xC0, 0, true, false, 1.0f, KeyRole::Normal},
            {"-", "", 0xBD, 0, false, false, 1.0f, KeyRole::Normal},
            {"_", "", 0xBD, 0, true, false, 1.0f, KeyRole::Normal},
            {"=", "", 0xBB, 0, false, false, 1.0f, KeyRole::Normal},
            {"+", "", 0xBB, 0, true, false, 1.0f, KeyRole::Normal},
            {"[", "", 0xDB, 0, false, false, 1.0f, KeyRole::Normal},
            {"]", "", 0xDD, 0, false, false, 1.0f, KeyRole::Normal},
            {"{", "", 0xDB, 0, true, false, 1.0f, KeyRole::Normal},
            {"}", "", 0xDD, 0, true, false, 1.0f, KeyRole::Normal},
        });
        defs.push_back({
            {"\\", "", 0xDC, 0, false, false, 1.0f, KeyRole::Normal},
            {"|", "", 0xDC, 0, true, false, 1.0f, KeyRole::Normal},
            {";", "", 0xBA, 0, false, false, 1.0f, KeyRole::Normal},
            {":", "", 0xBA, 0, true, false, 1.0f, KeyRole::Normal},
            {"'", "", 0xDE, 0, false, false, 1.0f, KeyRole::Normal},
            {"\"", "", 0xDE, 0, true, false, 1.0f, KeyRole::Normal},
            {"/", "", 0xBF, 0, false, false, 1.0f, KeyRole::Normal},
            {"?", "", 0xBF, 0, true, false, 1.0f, KeyRole::Normal},
            {"⏎", "", kVkReturn, 0, false, false, 1.65f, KeyRole::Enter},
        });
        defs.push_back({
            {"F1", "", kVkF1, 0, false, false, 1.0f, KeyRole::Function},
            {"F2", "", kVkF2, 0, false, false, 1.0f, KeyRole::Function},
            {"F3", "", kVkF3, 0, false, false, 1.0f, KeyRole::Function},
            {"F4", "", kVkF4, 0, false, false, 1.0f, KeyRole::Function},
            {"F5", "", kVkF5, 0, false, false, 1.0f, KeyRole::Function},
            {"F6", "", kVkF6, 0, false, false, 1.0f, KeyRole::Function},
            {"F7", "", kVkF7, 0, false, false, 1.0f, KeyRole::Function},
            {"F8", "", kVkF8, 0, false, false, 1.0f, KeyRole::Function},
            {"F9", "", kVkF9, 0, false, false, 1.0f, KeyRole::Function},
            {"F10", "", kVkF10, 0, false, false, 1.0f, KeyRole::Function},
        });
        if (m_textMode) {
            defs.push_back({
                {"字母", "", 0, 0, false, false, 1.25f, KeyRole::PageSwitch},
                {"空格", "", kVkSpace, 0, false, false, 2.8f, KeyRole::Space},
                {"⌫", "", kVkBackspace, 0, false, false, 1.4f, KeyRole::Backspace},
                {"确定", "", 0, 0, false, false, 1.5f, KeyRole::Confirm},
            });
        } else {
            defs.push_back({
                {"字母", "", 0, 0, false, false, 1.35f, KeyRole::PageSwitch},
                {"中/英", "", 0, 0, false, false, 1.35f, KeyRole::ImeToggle},
                {"空格", "", kVkSpace, 0, false, false, 4.4f, KeyRole::Space},
                {"", "", kVkLeft, 0, false, false, 1.0f, KeyRole::ArrowLeft},
                {"", "", kVkRight, 0, false, false, 1.0f, KeyRole::ArrowRight},
                {"Del", "", kVkDelete, 0, false, false, 1.0f, KeyRole::Function},
            });
        }
    }

    constexpr float kPadX = 14.0f;
    constexpr float kPadTop = 12.0f;
    constexpr float kPadBottom = 30.0f;
    constexpr float kGapX = 7.0f;
    constexpr float kGapY = 7.0f;
    constexpr float kTopBarH = 38.0f;
    constexpr float kTopBarGap = 9.0f;
    constexpr float kStatusPillW = 118.0f;

    const float mainAreaH = panelH - kPadTop - kPadBottom - kTopBarH - kTopBarGap;
    const int mainRowCount = static_cast<int>(defs.size()) - 1;
    const float keyH = (mainAreaH - kGapY * static_cast<float>(mainRowCount - 1)) /
                       static_cast<float>(mainRowCount);

    m_rows.clear();
    m_rows.resize(defs.size());

    for (size_t r = 0; r < defs.size(); ++r) {
        const auto& rowDefs = defs[r];
        float totalWeight = 0.0f;
        for (const auto& kd : rowDefs) {
            totalWeight += kd.weight;
        }
        const float rowStartX =
            (r == 0) ? (panelX + kPadX + kStatusPillW + 10.0f) : (panelX + kPadX);
        const float rowAvailW =
            (panelX + panelW - kPadX) - rowStartX -
            kGapX * static_cast<float>(rowDefs.size() - 1);
        const float rowY =
            (r == 0)
                ? (panelY + kPadTop)
                : (panelY + kPadTop + kTopBarH + kTopBarGap +
                   static_cast<float>(r - 1) * (keyH + kGapY));
        const float rowH = (r == 0) ? kTopBarH : keyH;

        float curX = rowStartX;
        m_rows[r].reserve(rowDefs.size());
        for (size_t c = 0; c < rowDefs.size(); ++c) {
            const float w = rowAvailW * (rowDefs[c].weight / totalWeight);
            LayoutKey lk;
            lk.def = rowDefs[c];
            lk.rect = {curX, rowY, w, rowH};
            lk.row = static_cast<int>(r);
            lk.col = static_cast<int>(c);
            m_rows[r].push_back(std::move(lk));
            curX += w + kGapX;
        }
    }

    if (m_focusRow < 0) {
        m_focusRow = 0;
    } else if (m_focusRow >= static_cast<int>(m_rows.size())) {
        m_focusRow = static_cast<int>(m_rows.size()) - 1;
    }
    if (!m_rows.empty() && !m_rows[m_focusRow].empty()) {
        m_focusCol = std::clamp(m_focusCol, 0, static_cast<int>(m_rows[m_focusRow].size()) - 1);
    }
}

void VirtualKeyboardOverlay::handleTouch(float viewX, float viewY, float viewW, float viewH) {
    (void)viewX;
    (void)viewY;
    (void)viewW;
    (void)viewH;
    const auto& touches = brls::Application::currentTouchState;

    auto findKeyAt = [this](float px, float py, int& outR, int& outC) -> bool {
        for (size_t r = 0; r < m_rows.size(); ++r) {
            for (size_t c = 0; c < m_rows[r].size(); ++c) {
                if (m_rows[r][c].rect.contains(px, py)) {
                    outR = static_cast<int>(r);
                    outC = static_cast<int>(c);
                    return true;
                }
            }
        }
        return false;
    };

    for (const auto& t : touches) {
        if (t.phase == brls::TouchPhase::START && m_activeFingerId < 0) {
            m_activeFingerId = t.fingerId;
            m_showFocusRing = false;
            if (!m_panelRect.contains(t.position.x, t.position.y)) {
                m_touchOutsideStarted = true;
                m_pressedRow = -1;
                m_pressedCol = -1;
            } else {
                m_touchOutsideStarted = false;
                int r = -1;
                int c = -1;
                if (findKeyAt(t.position.x, t.position.y, r, c)) {
                    m_pressedRow = r;
                    m_pressedCol = c;
                    m_focusRow = r;
                    m_focusCol = c;
                    pressKeyDown(m_rows[r][c].def);
                }
            }
        } else if (t.phase == brls::TouchPhase::END && t.fingerId == m_activeFingerId) {
            const bool wasOutside = m_touchOutsideStarted;
            releaseHeldTouchKey();
            m_activeFingerId = -1;
            m_pressedRow = -1;
            m_pressedCol = -1;
            m_touchOutsideStarted = false;
            if (wasOutside && !m_panelRect.contains(t.position.x, t.position.y)) {
                levelup::feedback::playSound(levelup::feedback::kSoundBack);
                close();
                return;
            }
        } else if (t.phase == brls::TouchPhase::NONE && t.fingerId == m_activeFingerId) {
            releaseHeldTouchKey();
            m_activeFingerId = -1;
            m_pressedRow = -1;
            m_pressedCol = -1;
            m_touchOutsideStarted = false;
        }
    }
}

void VirtualKeyboardOverlay::handleController() {
    auto* plat = brls::Application::getPlatform();
    if (!plat) {
        return;
    }
    auto* im = plat->getInputManager();
    if (!im) {
        return;
    }

    brls::ControllerState st{};
    im->updateUnifiedControllerState(&st);
    if (brls::Application::isSwapInputKeys()) {
        std::swap(st.buttons[brls::BUTTON_A], st.buttons[brls::BUTTON_B]);
        std::swap(st.buttons[brls::BUTTON_X], st.buttons[brls::BUTTON_Y]);
    }

    auto justPressed = [&](int btn) -> bool {
        return st.buttons[btn] && !m_prevButtons[btn];
    };

    const auto now = std::chrono::steady_clock::now();

    int curDir = -1;
    if (st.buttons[brls::BUTTON_NAV_UP] || st.buttons[brls::BUTTON_UP]) {
        curDir = 0;
    } else if (st.buttons[brls::BUTTON_NAV_DOWN] || st.buttons[brls::BUTTON_DOWN]) {
        curDir = 1;
    } else if (st.buttons[brls::BUTTON_NAV_LEFT] || st.buttons[brls::BUTTON_LEFT]) {
        curDir = 2;
    } else if (st.buttons[brls::BUTTON_NAV_RIGHT] || st.buttons[brls::BUTTON_RIGHT]) {
        curDir = 3;
    }

    if (curDir >= 0) {
        bool fireNav = false;
        if (curDir != m_navHeldDir) {
            m_navHeldDir = curDir;
            m_navRepeatNext = now + std::chrono::milliseconds(240);
            fireNav = true;
        } else if (now >= m_navRepeatNext) {
            m_navRepeatNext = now + std::chrono::milliseconds(90);
            fireNav = true;
        }
        if (fireNav) {
            m_showFocusRing = true;
            if (curDir == 0) {
                moveFocus(-1, 0);
            } else if (curDir == 1) {
                moveFocus(1, 0);
            } else if (curDir == 2) {
                moveFocus(0, -1);
            } else {
                moveFocus(0, 1);
            }
            levelup::feedback::playSound(levelup::feedback::kSoundFocusChange);
        }
    } else {
        m_navHeldDir = -1;
    }

    if (justPressed(brls::BUTTON_B)) {
        levelup::feedback::playSound(levelup::feedback::kSoundBack);
        for (int i = 0; i < brls::_BUTTON_MAX; ++i) {
            m_prevButtons[i] = st.buttons[i];
        }
        close();
        return;
    }

    if (justPressed(brls::BUTTON_A)) {
        m_showFocusRing = true;
        if (m_focusRow >= 0 && m_focusRow < static_cast<int>(m_rows.size()) &&
            m_focusCol >= 0 && m_focusCol < static_cast<int>(m_rows[m_focusRow].size())) {
            m_heldCtrlRow = m_focusRow;
            m_heldCtrlCol = m_focusCol;
            pressKeyControllerDown(m_rows[m_focusRow][m_focusCol].def);
        }
    } else if (!st.buttons[brls::BUTTON_A] && m_prevButtons[brls::BUTTON_A]) {
        releaseHeldControllerKey();
    } else if (justPressed(brls::BUTTON_X)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        if (m_textMode) {
            backspaceText();
        } else {
            sendStroke(kVkBackspace, false);
        }
    } else if (justPressed(brls::BUTTON_Y)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        if (m_textMode) {
            appendText(" ");
        } else {
            sendStroke(kVkSpace, false);
        }
    } else if (justPressed(brls::BUTTON_LB)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_shiftActive = !m_shiftActive;
    } else if (justPressed(brls::BUTTON_RB)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        if (m_textMode) {
            m_page = (m_page == Page::Letters) ? Page::Symbols : Page::Letters;
        } else {
            toggleImeMode();
        }
    } else if (justPressed(brls::BUTTON_START)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        if (m_textMode) {
            confirmText();
        } else {
            sendStroke(kVkReturn, false);
        }
    } else if (justPressed(brls::BUTTON_BACK)) {
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_page = (m_page == Page::Letters) ? Page::Symbols : Page::Letters;
    }

    for (int i = 0; i < brls::_BUTTON_MAX; ++i) {
        m_prevButtons[i] = st.buttons[i];
    }
}

void VirtualKeyboardOverlay::moveFocus(int dRow, int dCol) {
    if (m_rows.empty()) {
        return;
    }
    if (dRow != 0) {
        float curCenterX = m_panelRect.x + m_panelRect.w * 0.5f;
        if (m_focusRow >= 0 && m_focusRow < static_cast<int>(m_rows.size()) &&
            m_focusCol >= 0 && m_focusCol < static_cast<int>(m_rows[m_focusRow].size())) {
            const auto& r = m_rows[m_focusRow][m_focusCol].rect;
            curCenterX = r.x + r.w * 0.5f;
        }
        const int rowCount = static_cast<int>(m_rows.size());
        m_focusRow = (m_focusRow + dRow + rowCount) % rowCount;
        // Pick the key horizontally closest to previous center X.
        float bestDist = 1e9f;
        int bestCol = 0;
        for (size_t c = 0; c < m_rows[m_focusRow].size(); ++c) {
            const auto& r = m_rows[m_focusRow][c].rect;
            const float dist = std::fabs((r.x + r.w * 0.5f) - curCenterX);
            if (dist < bestDist) {
                bestDist = dist;
                bestCol = static_cast<int>(c);
            }
        }
        m_focusCol = bestCol;
    }
    if (dCol != 0 && !m_rows[m_focusRow].empty()) {
        const int colCount = static_cast<int>(m_rows[m_focusRow].size());
        m_focusCol = (m_focusCol + dCol + colCount) % colCount;
    }
}

void VirtualKeyboardOverlay::appendText(const std::string& text) {
    if (text.empty()) {
        return;
    }
    if (m_text.size() + text.size() > m_maxTextBytes) {
        return;
    }
    m_text += text;
    if (m_onTextChanged) {
        m_onTextChanged(m_text);
    }
}

void VirtualKeyboardOverlay::backspaceText() {
    if (m_text.empty()) {
        return;
    }
    size_t pos = m_text.size() - 1;
    while (pos > 0 && (static_cast<unsigned char>(m_text[pos]) & 0xC0U) == 0x80U) {
        --pos;
    }
    m_text.erase(pos);
    if (m_onTextChanged) {
        m_onTextChanged(m_text);
    }
}

void VirtualKeyboardOverlay::confirmText() {
    if (!m_textMode) {
        return;
    }
    const std::string result = m_text;
    if (m_onTextConfirm) {
        m_onTextConfirm(result);
    }
    close();
}

bool VirtualKeyboardOverlay::handleTextKey(const KeyDef& def) {
    if (!m_textMode) {
        return false;
    }
    switch (def.role) {
    case KeyRole::Close:
        levelup::feedback::playSound(levelup::feedback::kSoundBack);
        close();
        return true;
    case KeyRole::PageSwitch:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_page = (m_page == Page::Letters) ? Page::Symbols : Page::Letters;
        return true;
    case KeyRole::Shift:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_shiftActive = !m_shiftActive;
        return true;
    case KeyRole::Clear:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        if (!m_text.empty()) {
            m_text.clear();
            if (m_onTextChanged) {
                m_onTextChanged(m_text);
            }
        }
        return true;
    case KeyRole::Confirm:
    case KeyRole::Enter:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        confirmText();
        return true;
    case KeyRole::Backspace:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        backspaceText();
        return true;
    case KeyRole::Space:
        levelup::feedback::playSound(levelup::feedback::kSoundTouch);
        appendText(" ");
        return true;
    case KeyRole::ArrowUp:
    case KeyRole::ArrowDown:
    case KeyRole::ArrowLeft:
    case KeyRole::ArrowRight:
        return true;
    case KeyRole::ImeToggle:
    case KeyRole::Ctrl:
    case KeyRole::Alt:
    case KeyRole::Win:
    case KeyRole::WinSpace:
    case KeyRole::CtrlShift:
    case KeyRole::Function:
        return true;
    case KeyRole::Normal:
    default:
        break;
    }
    const std::string& text =
        (m_shiftActive && !def.shiftLabel.empty()) ? def.shiftLabel : def.label;
    if (text.empty()) {
        return true;
    }
    levelup::feedback::playSound(levelup::feedback::kSoundTouch);
    appendText(text);
    // Shift is one-shot for letters, as on a phone keyboard.
    if (m_shiftActive) {
        m_shiftActive = false;
    }
    return true;
}

void VirtualKeyboardOverlay::pressKeyDown(const KeyDef& def) {
    if (m_textMode) {
        handleTextKey(def);
        return;
    }
    switch (def.role) {
    case KeyRole::Close:
        levelup::feedback::playSound(levelup::feedback::kSoundBack);
        close();
        return;
    case KeyRole::PageSwitch:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_page = (m_page == Page::Letters) ? Page::Symbols : Page::Letters;
        return;
    case KeyRole::ImeToggle:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        toggleImeMode();
        return;
    case KeyRole::CtrlShift:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        sendComboStroke(input::kVkCtrl, input::kVkShift, input::kModCtrl | input::kModShift);
        return;
    case KeyRole::WinSpace:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        sendComboStroke(input::kVkWin, kVkSpace, 0);
        return;
    case KeyRole::Shift:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_shiftActive = !m_shiftActive;
        return;
    case KeyRole::Ctrl:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_ctrlActive = !m_ctrlActive;
        return;
    case KeyRole::Alt:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_altActive = !m_altActive;
        return;
    case KeyRole::Win:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_winActive = !m_winActive;
        return;
    default:
        break;
    }

    levelup::feedback::playSound(levelup::feedback::kSoundTouch);
    const bool useShift = m_shiftActive && (def.shiftVk != 0 || !def.shiftLabel.empty());
    const uint16_t vk = (useShift && def.shiftVk != 0) ? def.shiftVk : def.vk;
    const bool needShift = useShift ? def.shiftAutoShift : def.autoShift;
    if (vk == 0) {
        return;
    }
    m_heldTouchVk = vk;
    m_heldTouchShift = needShift;
    m_heldTouchMod = currentModifierMask(needShift);
    sendModifiersAndKey(vk, true, needShift);
}

void VirtualKeyboardOverlay::releaseHeldTouchKey() {
    if (m_heldTouchVk == 0) {
        return;
    }
    const uint16_t vk = m_heldTouchVk;
    const bool needShift = m_heldTouchShift;
    m_heldTouchVk = 0;
    m_heldTouchShift = false;
    m_heldTouchMod = 0;
    sendModifiersAndKey(vk, false, needShift);

    // Sticky one-shot modifiers (Ctrl/Alt/Win) clear after a non-modifier keystroke.
    m_ctrlActive = false;
    m_altActive = false;
    m_winActive = false;
}

void VirtualKeyboardOverlay::pressKeyControllerDown(const KeyDef& def) {
    if (m_textMode) {
        handleTextKey(def);
        return;
    }
    switch (def.role) {
    case KeyRole::Close:
        levelup::feedback::playSound(levelup::feedback::kSoundBack);
        close();
        return;
    case KeyRole::PageSwitch:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_page = (m_page == Page::Letters) ? Page::Symbols : Page::Letters;
        return;
    case KeyRole::ImeToggle:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        toggleImeMode();
        return;
    case KeyRole::CtrlShift:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        sendComboStroke(input::kVkCtrl, input::kVkShift, input::kModCtrl | input::kModShift);
        return;
    case KeyRole::WinSpace:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        sendComboStroke(input::kVkWin, kVkSpace, 0);
        return;
    case KeyRole::Shift:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_shiftActive = !m_shiftActive;
        return;
    case KeyRole::Ctrl:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_ctrlActive = !m_ctrlActive;
        return;
    case KeyRole::Alt:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_altActive = !m_altActive;
        return;
    case KeyRole::Win:
        levelup::feedback::playSound(levelup::feedback::kSoundClick);
        m_winActive = !m_winActive;
        return;
    default:
        break;
    }

    levelup::feedback::playSound(levelup::feedback::kSoundClick);
    const bool useShift = m_shiftActive && (def.shiftVk != 0 || !def.shiftLabel.empty());
    const uint16_t vk = (useShift && def.shiftVk != 0) ? def.shiftVk : def.vk;
    const bool needShift = useShift ? def.shiftAutoShift : def.autoShift;
    if (vk == 0) {
        return;
    }
    m_heldCtrlVk = vk;
    m_heldCtrlShift = needShift;
    sendModifiersAndKey(vk, true, needShift);
}

void VirtualKeyboardOverlay::releaseHeldControllerKey() {
    m_heldCtrlRow = -1;
    m_heldCtrlCol = -1;
    if (m_heldCtrlVk == 0) {
        return;
    }
    const uint16_t vk = m_heldCtrlVk;
    const bool needShift = m_heldCtrlShift;
    m_heldCtrlVk = 0;
    m_heldCtrlShift = false;
    sendModifiersAndKey(vk, false, needShift);
    m_ctrlActive = false;
    m_altActive = false;
    m_winActive = false;
}

void VirtualKeyboardOverlay::toggleImeMode() {
    // Official APK (KeyboardView.java + VirtualControllerNew.sendPCKeyboardPacket):
    // YTCX cloud streamer switches Windows IME via reserved VK 0x0A (CN) / 0x0B (EN).
    m_cnMode = !m_cnMode;
    sendStroke(m_cnMode ? input::kVkImeCn : input::kVkImeEn, false);
}

void VirtualKeyboardOverlay::sendComboStroke(uint16_t vk1, uint16_t vk2, uint8_t mod) {
    if (!m_sendKey || vk1 == 0 || vk2 == 0) {
        return;
    }
    m_sendKey(vk1, true, mod);
    m_sendKey(vk2, true, mod);
    auto sendFn = m_sendKey;
    brls::delay(40, [sendFn, vk1, vk2]() {
        if (!sendFn) {
            return;
        }
        sendFn(vk2, false, 0);
        sendFn(vk1, false, 0);
    });
}

void VirtualKeyboardOverlay::releaseAllActiveKeys() {
    if (m_heldTouchVk != 0) {
        sendModifiersAndKey(m_heldTouchVk, false, m_heldTouchShift);
        m_heldTouchVk = 0;
        m_heldTouchShift = false;
        m_heldTouchMod = 0;
    }
    if (m_heldCtrlVk != 0) {
        sendModifiersAndKey(m_heldCtrlVk, false, m_heldCtrlShift);
        m_heldCtrlVk = 0;
        m_heldCtrlShift = false;
    }
    m_heldCtrlRow = -1;
    m_heldCtrlCol = -1;
}

uint8_t VirtualKeyboardOverlay::currentModifierMask(bool includeShift) const {
    uint8_t mod = 0;
    if (includeShift || m_shiftActive) {
        mod |= input::kModShift;
    }
    if (m_ctrlActive) {
        mod |= input::kModCtrl;
    }
    if (m_altActive) {
        mod |= input::kModAlt;
    }
    return mod;
}

void VirtualKeyboardOverlay::sendModifiersAndKey(uint16_t vk, bool down, bool needShift) {
    if (!m_sendKey || vk == 0) {
        return;
    }
    const uint8_t mod = currentModifierMask(needShift);
    if (down) {
        if (needShift || m_shiftActive) {
            m_sendKey(input::kVkShift, true, mod);
        }
        if (m_ctrlActive) {
            m_sendKey(input::kVkCtrl, true, mod);
        }
        if (m_altActive) {
            m_sendKey(input::kVkAlt, true, mod);
        }
        if (m_winActive) {
            m_sendKey(input::kVkWin, true, mod);
        }
        m_sendKey(vk, true, mod);
    } else {
        m_sendKey(vk, false, 0);
        if (m_winActive) {
            m_sendKey(input::kVkWin, false, 0);
        }
        if (m_altActive) {
            m_sendKey(input::kVkAlt, false, 0);
        }
        if (m_ctrlActive) {
            m_sendKey(input::kVkCtrl, false, 0);
        }
        if (needShift || m_shiftActive) {
            m_sendKey(input::kVkShift, false, 0);
        }
    }
}

void VirtualKeyboardOverlay::sendStroke(uint16_t vk, bool needShift) {
    if (!m_sendKey || vk == 0) {
        return;
    }
    const bool shift = needShift || m_shiftActive;
    const bool ctrl = m_ctrlActive;
    const bool alt = m_altActive;
    const bool win = m_winActive;
    const uint8_t mod = currentModifierMask(needShift);

    if (shift) {
        m_sendKey(input::kVkShift, true, mod);
    }
    if (ctrl) {
        m_sendKey(input::kVkCtrl, true, mod);
    }
    if (alt) {
        m_sendKey(input::kVkAlt, true, mod);
    }
    if (win) {
        m_sendKey(input::kVkWin, true, mod);
    }
    m_sendKey(vk, true, mod);

    auto sendFn = m_sendKey;
    brls::delay(38, [sendFn, vk, shift, ctrl, alt, win]() {
        if (!sendFn) {
            return;
        }
        sendFn(vk, false, 0);
        if (win) {
            sendFn(input::kVkWin, false, 0);
        }
        if (alt) {
            sendFn(input::kVkAlt, false, 0);
        }
        if (ctrl) {
            sendFn(input::kVkCtrl, false, 0);
        }
        if (shift) {
            sendFn(input::kVkShift, false, 0);
        }
    });
}

void VirtualKeyboardOverlay::draw(NVGcontext* vg, float viewX, float viewY, float viewW, float viewH) {
    if (!m_open || !vg) {
        return;
    }
    if (m_rows.empty()) {
        rebuildLayout(viewX, viewY, viewW, viewH);
    }

    const bool isDark = syncSystemDarkTheme();
    const LobbyPalette& pal = currentLobbyPalette(isDark);
    const int font = brls::Application::getFont(brls::FONT_REGULAR);
    const auto now = std::chrono::steady_clock::now();
    const bool flashActive = (m_flashRow >= 0 && now < m_flashUntil);

    // Subtle dim strip behind the keyboard so keycaps remain legible without hiding the input area
    nvgBeginPath(vg);
    nvgRoundedRect(vg, m_panelRect.x - 4.0f, m_panelRect.y - 4.0f, m_panelRect.w + 8.0f, m_panelRect.h + 8.0f, 22.0f);
    nvgFillColor(vg, isDark ? nvgRGBA(0, 0, 0, 12) : nvgRGBA(15, 23, 42, 8));
    nvgFill(vg);

    // Main Apple-style translucent frosted panel (~30% opacity so underlying game/input stays clearly visible)
    nvgBeginPath(vg);
    nvgRoundedRect(vg, m_panelRect.x, m_panelRect.y, m_panelRect.w, m_panelRect.h, 20.0f);
    nvgFillColor(vg, isDark ? nvgRGBA(18, 20, 26, 72) : nvgRGBA(238, 240, 245, 84));
    nvgFill(vg);
    nvgStrokeWidth(vg, 1.2f);
    nvgStrokeColor(vg, isDark ? nvgRGBA(255, 255, 255, 42) : nvgRGBA(15, 23, 42, 32));
    nvgStroke(vg);

    // Top-left IME status pill
    {
        const float px = m_panelRect.x + 14.0f;
        const float py = m_panelRect.y + 12.0f;
        const float pw = 118.0f;
        const float ph = 38.0f;

        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, pw, ph, 10.0f);
        nvgFillColor(vg, m_cnMode ? pal.accentSoftBg : (isDark ? nvgRGBA(255, 255, 255, 16) : nvgRGBA(15, 23, 42, 12)));
        nvgFill(vg);
        nvgStrokeWidth(vg, 1.0f);
        nvgStrokeColor(vg, m_cnMode ? pal.accent : pal.hairline);
        nvgStroke(vg);

        if (font != brls::FONT_INVALID) {
            nvgFontFaceId(vg, font);
            nvgFontSize(vg, 14.5f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, m_cnMode ? pal.accentText : pal.inkSecondary);
            nvgText(vg,
                    px + pw * 0.5f,
                    py + ph * 0.5f,
                    m_textMode ? "拼音搜索" : (m_cnMode ? "中文输入" : "英文输入"),
                    nullptr);
        }
    }

    // Draw keys
    for (size_t r = 0; r < m_rows.size(); ++r) {
        for (size_t c = 0; c < m_rows[r].size(); ++c) {
            const auto& lk = m_rows[r][c];
            const auto& rect = lk.rect;
            const bool isPressed =
                (static_cast<int>(r) == m_pressedRow && static_cast<int>(c) == m_pressedCol) ||
                (static_cast<int>(r) == m_heldCtrlRow && static_cast<int>(c) == m_heldCtrlCol) ||
                (flashActive && static_cast<int>(r) == m_flashRow && static_cast<int>(c) == m_flashCol);
            const bool isFocused =
                m_showFocusRing && static_cast<int>(r) == m_focusRow && static_cast<int>(c) == m_focusCol;

            bool isToggled = false;
            switch (lk.def.role) {
            case KeyRole::Shift:
                isToggled = m_shiftActive;
                break;
            case KeyRole::Ctrl:
                isToggled = m_ctrlActive;
                break;
            case KeyRole::Alt:
                isToggled = m_altActive;
                break;
            case KeyRole::Win:
                isToggled = m_winActive;
                break;
            case KeyRole::ImeToggle:
                isToggled = m_cnMode;
                break;
            default:
                break;
            }

            const bool isFunc = (lk.def.role != KeyRole::Normal && lk.def.role != KeyRole::Space);
            NVGcolor bg;
            NVGcolor fg = isDark ? nvgRGBA(255, 255, 255, 248) : nvgRGBA(20, 24, 32, 248);

            if (isPressed || isToggled) {
                bg = isDark ? nvgRGBA(10, 132, 255, 205) : nvgRGBA(0, 122, 255, 205);
                fg = nvgRGB(255, 255, 255);
            } else if (lk.def.role == KeyRole::Enter) {
                bg = isDark ? nvgRGBA(10, 132, 255, 58) : nvgRGBA(0, 122, 255, 42);
                fg = pal.accentText;
            } else if (lk.def.role == KeyRole::Close) {
                bg = isDark ? nvgRGBA(255, 69, 58, 48) : nvgRGBA(220, 38, 38, 32);
                fg = pal.dangerText;
            } else if (isFunc) {
                bg = isDark ? nvgRGBA(36, 40, 50, 96) : nvgRGBA(214, 219, 228, 108);
            } else {
                bg = isDark ? nvgRGBA(58, 63, 76, 88) : nvgRGBA(255, 255, 255, 102);
            }

            const float radius = (r == 0) ? 9.0f : 10.0f;

            // Subtle Apple keycap drop bevel
            if (!isPressed) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, rect.x, rect.y + 1.5f, rect.w, rect.h, radius);
                nvgFillColor(vg, isDark ? nvgRGBA(0, 0, 0, 28) : nvgRGBA(15, 23, 42, 14));
                nvgFill(vg);
            }

            nvgBeginPath(vg);
            nvgRoundedRect(vg, rect.x, rect.y, rect.w, rect.h, radius);
            nvgFillColor(vg, bg);
            nvgFill(vg);

            nvgStrokeWidth(vg, isFocused ? 2.4f : 1.0f);
            if (isFocused) {
                nvgStrokeColor(vg, pal.accent);
            } else {
                nvgStrokeColor(vg, isDark ? nvgRGBA(255, 255, 255, 34) : nvgRGBA(15, 23, 42, 28));
            }
            nvgStroke(vg);

            const bool isVectorIcon =
                (lk.def.role == KeyRole::Backspace || lk.def.role == KeyRole::Enter ||
                 lk.def.role == KeyRole::Shift || lk.def.role == KeyRole::ArrowUp ||
                 lk.def.role == KeyRole::ArrowDown || lk.def.role == KeyRole::ArrowLeft ||
                 lk.def.role == KeyRole::ArrowRight);
            if (isVectorIcon) {
                drawKeyIcon(vg, lk.def.role, rect, fg, isToggled);
            } else if (font != brls::FONT_INVALID) {
                const bool compactKey = m_panelRect.w < 700.0f || m_panelRect.h < 320.0f;
                const bool showShift = m_shiftActive && !lk.def.shiftLabel.empty();
                const std::string& text = showShift ? lk.def.shiftLabel : lk.def.label;
                // In streaming mode the narrow top bar's long labels are shortened.
                std::string drawText = text;
                if (compactKey && !m_textMode && r == 0) {
                    if (lk.def.role == KeyRole::WinSpace) drawText = "Win";
                    else if (lk.def.role == KeyRole::CtrlShift) drawText = "C+S";
                }
                float fontPx = (r == 0 || isFunc) ? 16.0f : 20.0f;
                if (compactKey) {
                    fontPx *= 0.82f;
                }
                nvgFontFaceId(vg, font);
                nvgFontSize(vg, fontPx);
                float tb[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                nvgTextBounds(vg, 0.0f, 0.0f, drawText.c_str(), nullptr, tb);
                const float availW = std::max(4.0f, rect.w - 8.0f);
                const float textW = tb[2] - tb[0];
                if (textW > availW && textW > 0.0f) {
                    fontPx = std::max(7.5f, fontPx * availW / textW);
                    nvgFontSize(vg, fontPx);
                }
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, fg);
                nvgText(vg, rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f, drawText.c_str(), nullptr);
            }
        }
    }

    // Bottom controller shortcut legend (dedicated contrast pill so it stays legible over any video frame)
    if (font != brls::FONT_INVALID) {
        const float legendX = m_panelRect.x + 14.0f;
        const float legendW = m_panelRect.w - 28.0f;
        const float legendH = 22.0f;
        const float legendY = m_panelRect.y + m_panelRect.h - legendH - 3.0f;
        const float legendCy = legendY + legendH * 0.5f;

        nvgBeginPath(vg);
        nvgRoundedRect(vg, legendX, legendY, legendW, legendH, 7.0f);
        nvgFillColor(vg, isDark ? nvgRGBA(12, 14, 20, 145) : nvgRGBA(245, 247, 250, 185));
        nvgFill(vg);
        nvgStrokeWidth(vg, 1.0f);
        nvgStrokeColor(vg, isDark ? nvgRGBA(255, 255, 255, 24) : nvgRGBA(15, 23, 42, 20));
        nvgStroke(vg);

        const char* legendText =
            m_textMode
                ? "十字键 移动 · A 输入 · X 退格 · Y 空格 · L 大写 · + 确定 · R 符号 · B 取消"
                : "十字键 移动 · A 按下 · X 退格 · Y 空格 · L 大写 · R 中/英 · + 回车 · - 符号 · B 收起";
        nvgFontFaceId(vg, font);
        float legendFont = 13.5f;
        nvgFontSize(vg, legendFont);
        float legendBounds[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        nvgTextBounds(vg, 0.0f, 0.0f, legendText, nullptr, legendBounds);
        const float legendAvail = std::max(40.0f, legendW - 16.0f);
        const float legendTextW = legendBounds[2] - legendBounds[0];
        if (legendTextW > legendAvail) {
            legendFont = std::max(8.0f, legendFont * legendAvail / legendTextW);
            nvgFontSize(vg, legendFont);
        }
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        if (isDark) {
            nvgFillColor(vg, nvgRGBA(0, 0, 0, 160));
            nvgText(vg, m_panelRect.x + m_panelRect.w * 0.5f, legendCy + 1.0f, legendText, nullptr);
        }
        nvgFillColor(vg, isDark ? nvgRGBA(245, 247, 250, 240) : nvgRGBA(24, 28, 36, 240));
        nvgText(vg, m_panelRect.x + m_panelRect.w * 0.5f, legendCy, legendText, nullptr);
    }
}

void VirtualKeyboardOverlay::drawKeyIcon(
    NVGcontext* vg, KeyRole role, const input::TouchHitRect& rect, NVGcolor color, bool filled) const {
    const float cx = rect.x + rect.w * 0.5f;
    const float cy = rect.y + rect.h * 0.5f;

    nvgSave(vg);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    nvgStrokeColor(vg, color);
    nvgFillColor(vg, color);
    nvgStrokeWidth(vg, 2.0f);

    switch (role) {
    case KeyRole::Backspace: {
        // Pentagon outline pointing left + inner 'X'
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - 12.0f, cy);
        nvgLineTo(vg, cx - 5.0f, cy - 8.0f);
        nvgLineTo(vg, cx + 11.0f, cy - 8.0f);
        nvgLineTo(vg, cx + 11.0f, cy + 8.0f);
        nvgLineTo(vg, cx - 5.0f, cy + 8.0f);
        nvgClosePath(vg);
        nvgStroke(vg);

        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - 1.5f, cy - 3.5f);
        nvgLineTo(vg, cx + 5.5f, cy + 3.5f);
        nvgMoveTo(vg, cx + 5.5f, cy - 3.5f);
        nvgLineTo(vg, cx - 1.5f, cy + 3.5f);
        nvgStroke(vg);
        break;
    }
    case KeyRole::Enter: {
        // Bent return arrow: down from top-right, then left with arrowhead
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx + 9.0f, cy - 6.0f);
        nvgLineTo(vg, cx + 9.0f, cy + 3.0f);
        nvgLineTo(vg, cx - 9.0f, cy + 3.0f);
        nvgStroke(vg);

        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - 4.0f, cy - 2.0f);
        nvgLineTo(vg, cx - 9.5f, cy + 3.0f);
        nvgLineTo(vg, cx - 4.0f, cy + 8.0f);
        nvgStroke(vg);
        break;
    }
    case KeyRole::Shift: {
        // Upward Shift arrow (filled when toggled active)
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy - 9.5f);
        nvgLineTo(vg, cx + 9.0f, cy - 0.5f);
        nvgLineTo(vg, cx + 4.0f, cy - 0.5f);
        nvgLineTo(vg, cx + 4.0f, cy + 8.5f);
        nvgLineTo(vg, cx - 4.0f, cy + 8.5f);
        nvgLineTo(vg, cx - 4.0f, cy - 0.5f);
        nvgLineTo(vg, cx - 9.0f, cy - 0.5f);
        nvgClosePath(vg);
        if (filled) {
            nvgFill(vg);
        } else {
            nvgStroke(vg);
        }
        break;
    }
    case KeyRole::ArrowUp: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy + 6.5f);
        nvgLineTo(vg, cx, cy - 6.5f);
        nvgMoveTo(vg, cx - 5.0f, cy - 1.5f);
        nvgLineTo(vg, cx, cy - 6.5f);
        nvgLineTo(vg, cx + 5.0f, cy - 1.5f);
        nvgStroke(vg);
        break;
    }
    case KeyRole::ArrowDown: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx, cy - 6.5f);
        nvgLineTo(vg, cx, cy + 6.5f);
        nvgMoveTo(vg, cx - 5.0f, cy + 1.5f);
        nvgLineTo(vg, cx, cy + 6.5f);
        nvgLineTo(vg, cx + 5.0f, cy + 1.5f);
        nvgStroke(vg);
        break;
    }
    case KeyRole::ArrowLeft: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx + 7.0f, cy);
        nvgLineTo(vg, cx - 7.0f, cy);
        nvgMoveTo(vg, cx - 2.0f, cy - 5.0f);
        nvgLineTo(vg, cx - 7.0f, cy);
        nvgLineTo(vg, cx - 2.0f, cy + 5.0f);
        nvgStroke(vg);
        break;
    }
    case KeyRole::ArrowRight: {
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - 7.0f, cy);
        nvgLineTo(vg, cx + 7.0f, cy);
        nvgMoveTo(vg, cx + 2.0f, cy - 5.0f);
        nvgLineTo(vg, cx + 7.0f, cy);
        nvgLineTo(vg, cx + 2.0f, cy + 5.0f);
        nvgStroke(vg);
        break;
    }
    default:
        break;
    }

    nvgRestore(vg);
}

} // namespace levelup::ui
