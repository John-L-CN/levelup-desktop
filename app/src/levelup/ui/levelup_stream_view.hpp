#pragma once

#include "levelup/session_orchestrator.hpp"
#include "levelup/store.hpp"
#include "levelup/ui/virtual_keyboard_overlay.hpp"

#include <borealis.hpp>

#include <array>
#include <atomic>
#include <chrono>
#ifdef LEVELUP_RX_PROFILE
#include "levelup/rx_field.hpp"
#endif
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>

#if defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)
class DKVideoRenderer;
#endif
class IVideoRenderer;

namespace levelup::ui {

class LevelUpStreamView : public brls::Box {
  public:
    using ConfigChangedCallback = std::function<void(const AppConfig&)>;

    LevelUpStreamView(GameEntry game,
                      AppConfig cfg,
                      Store store,
                      ConfigChangedCallback onConfigChanged = nullptr);
    ~LevelUpStreamView() override;

    void onFocusGained() override;
    void onFocusLost() override;
    void draw(NVGcontext* vg,
              float x,
              float y,
              float width,
              float height,
              brls::Style style,
              brls::FrameContext* ctx) override;

    void openPauseOverlay();
    void exitStream();

  private:
    void startSession();
    void fetchSessionConsumeAsync();
    void updateSessionInfoTick();
    void updateLowBalanceNotice();
    void showLowBalanceNotice(int64_t remainSeconds);
    void hideLowBalanceNotice();
    void ensureLowBalanceNotice();
    void handleBalanceDepleted();
    void showRenewalNoticeDialog();
    void startRechargeQrFetch(brls::Image* target,
                              std::shared_ptr<std::atomic<bool>> targetAlive);
    void dismissPauseOverlay(bool requestKeyFrame, bool exitAfter, bool keepPaused = false);
    void setBorealisInputsBlocked(bool block);
    void onWindowFocusChanged(bool focused);
    void showFailureDialog(const std::string& stageText, const std::string& errText);
    void updateHudCache(const SessionStatsSnapshot& snap);
    void updateTouchOverlayControls(float x, float y, float width, float height, bool hudVisible);
    void drawTouchOverlayControls(NVGcontext* vg, float alphaFactor);
    void openVirtualKeyboard();
    void toggleTouchMouseMode();
    void applyTouchMouseMode(int nextMode, bool showToast);
    void drawModeToast(NVGcontext* vg, float x, float y, float width, float height);
    std::pair<int, int> detectTargetResolution() const;
    void pollDockOperationMode();
    void releaseAllDesktopInputs();
    void toggleDesktopPointerLock(bool showToast = true);
    void pollDesktopMouseButtons();
    void updateBorealisPowerHooks();

    GameEntry m_game;
    AppConfig m_cfg;
    Store m_store;
    ConfigChangedCallback m_onConfigChanged;

    SessionOrchestrator m_orchestrator;
    std::unique_ptr<IVideoRenderer> m_renderer;

    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> m_stopping = std::make_shared<std::atomic<bool>>(false);

    bool m_inputsBlocked = false;
    bool m_overlayOpen = false;
    bool m_windowFocused = true;
    bool m_invalidateRendererPending = false;
    bool m_exiting = false;
    bool m_popRequested = false;
    bool m_timeoutDisconnecting = false;
    bool m_errorDialogOpen = false;
    bool m_timeoutDisconnecting = false;
    std::chrono::steady_clock::time_point m_backgroundLostTime{};

    brls::Event<bool>::Subscription m_windowFocusSub;
    brls::Event<>::Subscription m_runLoopSub;
#ifndef __SWITCH__
    brls::Event<brls::Point>::Subscription m_mouseOffsetSub;
    brls::Event<brls::Point>::Subscription m_mouseScrollSub;
    brls::Event<brls::KeyState>::Subscription m_keyStateSub;
    bool m_desktopPointerLocked = true;
    float m_desktopMouseAccumX = 0.0f;
    float m_desktopMouseAccumY = 0.0f;
    float m_lastAbsMouseX = -1.0f;
    float m_lastAbsMouseY = -1.0f;
    bool m_prevMouseLeft = false;
    bool m_prevMouseRight = false;
    bool m_prevMouseMiddle = false;
    std::unordered_set<uint16_t> m_heldDesktopVks;
#endif

    SessionPhase m_uiPhase = SessionPhase::Idle;
    std::string m_uiStageText = "正在初始化云游戏...";
    int m_targetWidth = 1280;
    int m_targetHeight = 720;
    bool m_lastDocked = false;
    std::chrono::steady_clock::time_point m_lastDockPollTime{};

    // 视频实际绘制的像素尺寸（= 内容单位 × Application::windowScale）。底座下 windowScale=1.5
    // 而内容区仍是 1280x720，直接用内容单位当像素会把视频挤到 1920x1080 framebuffer 左上角。
    int m_videoSurfaceW = 0;
    int m_videoSurfaceH = 0;
    int m_lastVideoFrameW = 0;
    int m_lastVideoFrameH = 0;

    struct LossBucket {
        uint64_t lost = 0;
        uint64_t recv = 0;
    };
    static constexpr size_t kLossWindowBuckets = 10; // 10 x 500ms = 5s 实时丢包窗口

#ifdef LEVELUP_RX_PROFILE
    field::DrawWindow m_drawWindow;
#endif
    std::chrono::steady_clock::time_point m_lastHudUpdate{};
    uint64_t m_prevDecodedFrames = 0;
    uint64_t m_prevRtpBytesRecv = 0;
    double m_fpsEstimate = 0.0;
    double m_bitrateKbps = 0.0;
    // 本次串流实际使用的码率档与费率档；1x 费率下下行媒体带宽超过 12 Mbps 时由
    // m_bitrateGuard 逐级降档兜底（见 StandardTierBitrateGuard）。
    int m_effectiveVideoLevel = 2;
    int m_effectiveBillingTier = 0;
    StandardTierBitrateGuard m_bitrateGuard;
    std::array<LossBucket, kLossWindowBuckets> m_lossWindow{};
    size_t m_lossWindowIdx = 0;
    uint64_t m_prevRtpPacketsLost = 0;
    uint64_t m_prevRtpPacketsRecv = 0;
    uint64_t m_recentPacketsLost = 0;
    uint64_t m_recentPacketsRecv = 0;
    std::string m_hudLine;

    // 游戏内设置菜单：本次游戏时长 / 本次游玩消耗（官方 v1/app/game/consumeData 内容）
    std::thread m_consumeThread;
    std::shared_ptr<std::atomic<bool>> m_consumeCancel;
    std::shared_ptr<std::atomic<bool>> m_overlayAlive;
    brls::Label* m_sessionTimeValue = nullptr;
    brls::Label* m_sessionHpValue = nullptr;
    brls::Label* m_sessionMpValue = nullptr;
    int64_t m_sessionBaseDurationSec = 0;
    std::chrono::steady_clock::time_point m_sessionBaseAt{};
    bool m_sessionDurationSynced = false;
    int64_t m_sessionShownTotalSec = -1;

    // 低余额续费提醒（官方游戏内悬浮续费通知 + 续费通知弹窗）
    brls::Box* m_lowBalanceBox = nullptr;
    brls::Image* m_lowBalanceQr = nullptr;
    brls::Label* m_lowBalanceRemainLabel = nullptr;
    int64_t m_lowBalanceTotalSec = 0;
    int64_t m_lowBalanceShownSec = -1;
    std::chrono::steady_clock::time_point m_lowBalanceShownAt{};
    std::chrono::steady_clock::time_point m_lowBalanceHideAt{};
    std::chrono::steady_clock::time_point m_lowBalanceBPressStart{};
    bool m_lowBalanceBPressActive = false;
    bool m_renewalDialogOpen = false;
    std::thread m_rechargeQrThread;
    std::shared_ptr<std::atomic<bool>> m_rechargeQrCancel;

    // 串流界面左上/右上半透明悬浮按钮（点击屏幕显示，3 秒无操作自动隐藏）
    bool m_touchControlsVisible = false;
    bool m_justShownOnTouch = false;
    bool m_swkbdOpen = false;
    VirtualKeyboardOverlay m_virtualKeyboard;
    int m_pressedOverlayBtn = 0; // 0=none, 1=virtual keyboard, 2=mouse mode
    int m_pressedFingerId = -1;
    std::chrono::steady_clock::time_point m_lastTouchActivity{};
    input::TouchHitRect m_kbBtnRect{};
    input::TouchHitRect m_mouseBtnRect{};
    std::string m_modeToastText;
    std::chrono::steady_clock::time_point m_modeToastTime{};
};

} // namespace levelup::ui
