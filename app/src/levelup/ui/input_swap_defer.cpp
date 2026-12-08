#include "levelup/ui/input_swap_defer.hpp"

namespace levelup::ui {

namespace {

struct SwapGate {
    bool pending = false;
    bool target = false;
    bool subscribed = false;
};

/// 有意泄漏（不析构）：静态析构可能在 Application 的静态事件对象之后执行，
/// 那时再碰 Subscription 就是悬垂迭代器。
SwapGate& swapGate() {
    static SwapGate* gate = new SwapGate();
    return *gate;
}

/// 交换只影响 A / B / X / Y，所以只要这四个都没按着，切换就不会产生误触边沿。
bool anyFaceButtonDown() {
    const brls::ControllerState& st = brls::Application::getControllerState();
    return st.buttons[brls::BUTTON_A] || st.buttons[brls::BUTTON_B] ||
           st.buttons[brls::BUTTON_X] || st.buttons[brls::BUTTON_Y];
}

void applyPendingIfIdle() {
    SwapGate& gate = swapGate();
    if (!gate.pending) {
        return;
    }
    if (anyFaceButtonDown()) {
        return;
    }
    gate.pending = false;
    if (brls::Application::isSwapInputKeys() != gate.target) {
        brls::Application::setSwapInputKeys(gate.target);
    }
}

void ensureSubscribed() {
    SwapGate& gate = swapGate();
    if (gate.subscribed) {
        return;
    }
    gate.subscribed = true;
    brls::Application::getRunLoopEvent()->subscribe([]() { applyPendingIfIdle(); });
}

} // namespace

void requestSwapInputKeysDeferred(bool swap) {
    if (brls::Application::isSwapInputKeys() == swap) {
        cancelPendingSwapInputKeys();
        return;
    }
    SwapGate& gate = swapGate();
    gate.target = swap;
    gate.pending = true;
    ensureSubscribed();
}

void applySwapInputKeysNow(bool swap) {
    cancelPendingSwapInputKeys();
    if (brls::Application::isSwapInputKeys() != swap) {
        brls::Application::setSwapInputKeys(swap);
    }
}

void cancelPendingSwapInputKeys() {
    swapGate().pending = false;
}

} // namespace levelup::ui
