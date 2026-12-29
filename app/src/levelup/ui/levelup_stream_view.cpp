#include "levelup/ui/levelup_stream_view.hpp"

#include "levelup/api_client.hpp"
#include "levelup/crypto_util.hpp"
#include "levelup/exit_guard.hpp"
#include "levelup/log.hpp"
#include "levelup/rumble_switch.hpp"
#include "levelup/ui/image_utils.hpp"
#include "levelup/ui/input_swap_defer.hpp"
#include "levelup/ui/lobby_theme.hpp"
#include "levelup/ui_feedback.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#else
#include <borealis/core/video.hpp>
#include "InputManager.hpp"
#endif

#if defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)
#include "AVFrameHolder.hpp"
#include "DKVideoRenderer.hpp"
#else
#include "AVFrameHolder.hpp"
#include "IVideoRenderer.hpp"
#if defined(PLATFORM_ANDROID)
#include "AndroidMediaCodecVideoRenderer.hpp"
#include "Settings.hpp"
#elif defined(USE_D3D11_RENDERER)
#include "D3D11VideoRenderer.hpp"
#elif defined(USE_GL_RENDERER)
#include "GLVideoRenderer.hpp"
#endif
#endif

#if defined(_WIN32) && defined(ABSOLUTE)
// <wingdi.h> defines ABSOLUTE as a macro, which breaks
// brls::PositionType::ABSOLUTE in this translation unit.
#undef ABSOLUTE
#endif

namespace {

std::atomic<bool> g_fastStreamingInput{false};
std::atomic<bool> g_skipBackgroundClear{false};
std::atomic<bool> g_pureVideoFrame{false};
std::atomic<bool> g_lowLatencyVsync{false};

} // namespace

extern "C" {

bool levelupSwitchUseOnDemandSensors() {
    return true;
}

bool levelupSwitchDisableSystemButtonThread() {
    return true;
}

bool levelupSwitchFastStreamingInput() {
    return g_fastStreamingInput.load(std::memory_order_relaxed);
}

bool levelupSwitchSkipBackgroundClear() {
    return g_skipBackgroundClear.load(std::memory_order_relaxed);
}

bool levelupSwitchPureVideoFrame() {
    return g_pureVideoFrame.load(std::memory_order_relaxed);
}

bool levelupSwitchLowLatencyVsync() {
    return g_lowLatencyVsync.load(std::memory_order_relaxed);
}

} // extern "C"

namespace levelup::ui {

namespace {

class TranslucentOverlayActivity : public brls::Activity {
  public:
    explicit TranslucentOverlayActivity(brls::View* view) : brls::Activity(view) {}

    bool isTranslucent() override {
        return true;
    }

    float getShowAnimationDuration(brls::TransitionAnimation) override {
        return 0.0f;
    }
};

std::string formatCompactHud(const SessionStatsSnapshot& snap,
                             int w,
                             int h,
                             double fps,
                             double bitrateKbps,
                             uint64_t recentLost,
                             uint64_t recentRecv) {
    char bwBuf[32];
    const double safeKbps = std::max(0.0, bitrateKbps);
    if (safeKbps < 1000.0) {
        std::snprintf(bwBuf, sizeof(bwBuf), "%.0fKbps", safeKbps);
    } else {
        std::snprintf(bwBuf, sizeof(bwBuf), "%.1fMbps", safeKbps / 1000.0);
    }

    char netBuf[32];
    if (snap.rtc.rttMs >= 0) {
        std::snprintf(netBuf, sizeof(netBuf), "RTT %lldms", static_cast<long long>(snap.rtc.rttMs));
    } else {
        std::snprintf(netBuf, sizeof(netBuf), "RTT --");
    }

    char decBuf[64];
    if (snap.video.decodedFrames > 0) {
        std::string backend;
        if (snap.video.hardwareDecode) {
            backend = "硬解";
            std::string label = snap.video.decoderLabel;
            if (label == "V4L2SL(Gst)") {
                label = "V4L2SL";
            }
            if (!label.empty()) {
                backend += " " + label;
            }
        } else {
            backend = "软解";
            const std::string& label = snap.video.decoderLabel;
            if (label.rfind("SW(", 0) == 0 && label.back() == ')' && label.size() > 4) {
                backend += " " + label.substr(3, label.size() - 4);
            }
        }
        std::snprintf(decBuf,
                      sizeof(decBuf),
                      "%s %.1fms",
                      backend.c_str(),
                      static_cast<double>(snap.video.decodeTimeUs) / 1000.0);
    } else {
        std::snprintf(decBuf, sizeof(decBuf), "解码 --");
    }

    char lossBuf[48];
    if (recentLost == 0) {
        std::snprintf(lossBuf, sizeof(lossBuf), "丢包 0");
    } else {
        const double total = static_cast<double>(recentRecv + recentLost);
        const double pct =
            total > 0.0 ? (100.0 * static_cast<double>(recentLost) / total) : 100.0;
        std::snprintf(lossBuf,
                      sizeof(lossBuf),
                      "丢包 %llu(%.1f%%)",
                      static_cast<unsigned long long>(recentLost),
                      pct);
    }

    char buf[256];
    std::snprintf(buf,
                  sizeof(buf),
                  "%dx%d | %.1ffps | %s | %s | %s | %s",
                  w,
                  h,
                  std::max(0.0, fps),
                  bwBuf,
                  netBuf,
                  decBuf,
                  lossBuf);
    std::string out(buf);
    // Decoder backend is logged by VideoPipeline and shown in the pause menu;
    // appending "软解 4T / 硬解 ..." here made the 640px HUD line overflow.
    return out;
}

input::TouchMouseMode toInputTouchMouseMode(int cfgMode) {
    switch (normalizeTouchMouseMode(cfgMode)) {
    case AppConfig::kTouchMouseTrackpad:
        return input::TouchMouseMode::Trackpad;
    case AppConfig::kTouchMouseLocked:
        return input::TouchMouseMode::Locked;
    default:
        return input::TouchMouseMode::Click;
    }
}

const char* touchMouseModeShortLabel(int cfgMode) {
    switch (normalizeTouchMouseMode(cfgMode)) {
    case AppConfig::kTouchMouseTrackpad:
        return "触控板模式";
    case AppConfig::kTouchMouseLocked:
        return "鼠标锁定";
    default:
        return "点击模式";
    }
}

const char* touchMouseModeToastText(int cfgMode) {
    switch (normalizeTouchMouseMode(cfgMode)) {
    case AppConfig::kTouchMouseTrackpad:
        return "触控板模式 · 滑动移动 · 轻点左键 · 双指右键/滚轮";
    case AppConfig::kTouchMouseLocked:
        return "鼠标锁定 · 触屏不传递到游戏，仅响应悬浮按钮";
    default:
        return "点击模式 · 触屏直接点击";
    }
}

const char* abxyLayoutShortLabel(int cfgMode) {
    switch (normalizeAbxyLayoutMode(cfgMode)) {
    case AppConfig::kAbxyGameXbox:
        return "游戏 Xbox / 软件 NS";
    case AppConfig::kAbxyBothXbox:
        return "游戏与软件均 Xbox";
    default:
        return "NS 布局";
    }
}

input::GyroMode toInputGyroMode(int cfgMode) {
    switch (normalizeGyroMode(cfgMode)) {
    case AppConfig::kGyroOnZL:
        return input::GyroMode::OnZL;
    case AppConfig::kGyroAlways:
        return input::GyroMode::Always;
    default:
        return input::GyroMode::Off;
    }
}

input::GyroTarget toInputGyroTarget(int cfgTarget) {
    switch (normalizeGyroTarget(cfgTarget)) {
    case AppConfig::kGyroTargetMouse:
        return input::GyroTarget::RelativeMouse;
    case AppConfig::kGyroTargetLeftStick:
        return input::GyroTarget::LeftStick;
    case AppConfig::kGyroTargetFlight:
        return input::GyroTarget::FlightStick;
    default:
        return input::GyroTarget::RightStick;
    }
}

const char* gyroModeShortLabel(int cfgMode) {
    switch (normalizeGyroMode(cfgMode)) {
    case AppConfig::kGyroOnZL:
        return "按ZL开启";
    case AppConfig::kGyroAlways:
        return "常开";
    default:
        return "关闭";
    }
}

const char* gyroTargetShortLabel(int cfgTarget) {
    switch (normalizeGyroTarget(cfgTarget)) {
    case AppConfig::kGyroTargetMouse:
        return "鼠标";
    case AppConfig::kGyroTargetLeftStick:
        return "左摇杆";
    case AppConfig::kGyroTargetFlight:
        return "皇牌空战";
    default:
        return "右摇杆";
    }
}

int nextGyroSensitivityPreset(int current) {
    constexpr int kPresets[] = {50, 75, 100, 125, 150, 200, 250, 300};
    for (size_t i = 0; i < sizeof(kPresets) / sizeof(kPresets[0]); ++i) {
        if (current < kPresets[i]) {
            return kPresets[i];
        }
        if (current == kPresets[i]) {
            return kPresets[(i + 1) % (sizeof(kPresets) / sizeof(kPresets[0]))];
        }
    }
    return kPresets[0];
}

// 官方 GoldGameUtilsKt.time2Str 同款：HH:MM:SS（小时超过 99 也照常显示）。
std::string formatHms(int64_t seconds) {
    if (seconds < 0) {
        seconds = 0;
    }
    const int64_t h = seconds / 3600;
    const int64_t m = (seconds % 3600) / 60;
    const int64_t s = seconds % 60;
    char buf[48];
    std::snprintf(buf,
                  sizeof(buf),
                  "%02lld:%02lld:%02lld",
                  static_cast<long long>(h),
                  static_cast<long long>(m),
                  static_cast<long long>(s));
    return buf;
}

bool isBalanceInsufficientError(const std::string& err) {
    return err.find("16001") != std::string::npos ||
           err.find("剩余游戏时长不足") != std::string::npos ||
           err.find("余额不足") != std::string::npos;
}

struct FailureAdvice {
    std::string cause;
    std::string solution;
};

bool containsAny(const std::string& haystack, std::initializer_list<const char*> needles) {
    for (const char* needle : needles) {
        if (haystack.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

FailureAdvice classifyFailureAdvice(const std::string& stageText, const std::string& errText) {
    if (containsAny(errText, {"WebRTC PeerConnection closed"})) {
        return {
            "云端游戏崩溃退出、容器重启或被平台回收（含闲置/异常回收）；也可能是本机 Wi-Fi 瞬断、休眠唤醒后网络未恢复、路由器 UDP 超时或限制 UDP，少数为时长耗尽或会话到期断开。",
            "先点「重试」。反复出现时重连 5GHz Wi-Fi 并靠近路由器，检查剩余时长；若每次固定玩一段时间就断，多为平台单局时长或闲置策略限制。"};
    }
    if (containsAny(errText, {"WebRTC PeerConnection disconnected", "WebRTC PeerConnection failed"})) {
        return {
            "网络链路中断或 NAT 打洞失败，常见于 Wi-Fi 信号弱、隔墙干扰大、路由器 UDP 会话超时、切换网络或休眠唤醒之后。",
            "靠近路由器并优先用 5GHz Wi-Fi，避免复杂的校园网/公司网；在 Switch「设置 → 互联网」重连网络后再点「重试」。"};
    }
    if (containsAny(errText, {"无 RTP"}) || containsAny(stageText, {"视频流已中断"})) {
        return {
            "连接还没完全断开，但连续十几秒收不到云端画面数据，常见于网络丢包严重、下载占满带宽或云端渲染进程卡死。",
            "暂停本机和其它设备的下载/大流量视频，改善 Wi-Fi 信号后重试；仍频繁出现可在设置中心降低一档画质。"};
    }
    if (containsAny(errText, {"边缘信令 WebSocket 已断开"})) {
        return {
            "画面建立之前的信令通道断开，多为连接初期网络抖动或边缘节点繁忙主动断开。",
            "直接点「重试」；连续失败可切换手机热点测试，判断是否为当前宽带线路问题。"};
    }
    if (containsAny(stageText, {"网络未连接"}) || containsAny(errText, {"网络尚未恢复"})) {
        return {
            "Switch 未连接 Wi-Fi，或从休眠唤醒后系统网络模块还没就绪，也可能伴随 DNS 异常。",
            "在 Switch「设置 → 互联网」确认 Wi-Fi 已连接；刚唤醒机器可在大厅等十几秒再启动；仍不行可重启路由器或更换 DNS。"};
    }
    if (containsAny(stageText, {"画质配置同步失败"})) {
        return {
            "启动前把画质档位同步到账号的接口请求失败，通常是网络瞬断或接口超时，不是画质文件损坏。",
            "确认网络稳定后点「重试」；只在固定某档画质出现，可回大厅在设置中心换一档画质再启动。"};
    }
    if (containsAny(stageText, {"申请实例失败"})) {
        if (containsAny(errText, {"1001", "运行中", "running", "another game running"})) {
            return {
                "平台同一账号只允许一个客户端游玩：另一台设备正在连接/游玩时，第二个客户端会被拒绝进入；若没人在玩，则是上次异常退出残留的云端实例未释放。",
                "若是第二台设备被拦属于正常限制，请在正在玩的那台继续；若是无人在玩的残留占用，等 1–2 分钟让平台回收旧实例后再启动。"};
        }
        if (containsAny(errText, {"resolve", "timed out", "Timeout", "timeout", "connect", "reset", "SSL", "curl", "HTTP 5"})) {
            return {
                "访问平台实例接口超时或连接失败，多为本地网络/DNS 波动或平台接口短暂繁忙。",
                "确认 Switch 网络正常后点「重试」；可重启路由器或切换手机热点对比，热点正常则多为宽带或 DNS 线路问题。"};
        }
        return {
            "平台返回申请实例失败，可能是账号状态/资格限制、接口返回的业务错误或网络波动。",
            "参考上方原始报错：若提示登录/鉴权失效，回大厅快捷菜单「账号管理」重新扫码登录；其它情况稍后重试或换个游戏测试。"};
    }
    if (containsAny(stageText, {"调度申请失败"})) {
        return {
            "区域调度接口返回失败，常见于目标机房满载、排队人数较多或调度服务短暂繁忙。",
            "稍后几分钟再点「重试」，避开晚间高峰，或切到较低画质档位试试。"};
    }
    if (containsAny(stageText, {"BE 连接失败", "发送 LaunchGame 失败", "等待边缘资源失败"})) {
        return {
            "连不上机房接入网关（超时或连接被关），或分配后 40 秒内没拿到边缘机器（机房资源紧张排队、网关维护或旧实例占用）。",
            "等 1–2 分钟再点「重试」，重试会重新走调度；若长时间所有游戏都卡在这步，可能区域机房维护或满载，留意平台公告。"};
    }
    if (containsAny(stageText, {"边缘容器启动失败"})) {
        return {
            "已分到机器，但云端游戏容器/桌面启动超时或返回错误，常见于该台机器负载过高或个别节点故障。",
            "直接点「重试」，通常会换一台边缘容器；连续多次失败建议隔 10–15 分钟再试，或换别的游戏测试是否为单个游戏故障。"};
    }
    if (containsAny(stageText, {"WebRTC 信令连接失败"}) ||
        containsAny(errText, {"signaling WebSocket"})) {
        return {
            "容器已启动，但 Switch 连不上它的 WebRTC 信令端口，多为路由器 NAT 过严、安全过滤/防火墙拦截或边缘节点刚启动尚未就绪。",
            "先点「重试」；若家里路由器开了严格 NAT、家长控制或安全过滤可尝试关闭，或用手机热点验证是否为宽带网络限制。"};
    }
    if (containsAny(stageText, {"连接中断"})) {
        return {
            "与云端的实时连接断开，多为网络抖动、运营商路由波动或云端实例异常结束。",
            "点「重试」重新连接；反复出现可改善 Wi-Fi 信号、检查剩余时长，或切换手机热点对比测试。"};
    }
    return {
        "多为本地网络波动、云端资源繁忙或实例状态异常，少数与登录态或画质档位有关。",
        "先点「重试」；持续失败可重连 5GHz Wi-Fi、切换手机热点、检查剩余时长，或回大厅重新登录后再启动。"};
}

} // namespace

LevelUpStreamView::LevelUpStreamView(GameEntry game,
                                     AppConfig cfg,
                                     Store store,
                                     ConfigChangedCallback onConfigChanged)
    : m_game(std::move(game)),
      m_cfg(std::move(cfg)),
      m_store(std::move(store)),
      m_onConfigChanged(std::move(onConfigChanged)) {
    setFocusable(true);
    setHideHighlight(true);
    // Keep background transparent: Borealis flushes View::drawBackground() via NanoVG at
    // nvgEndFrame() AFTER DKVideoRenderer::draw() flushes deko3d, which would cover live video.

    brls::Application::getPlatform()->disableScreenDimming(true);
    levelup::setBackgroundSuspendAllowed(false);
#ifdef __SWITCH__
    appletSetMediaPlaybackState(true);
#endif

    auto [tw, th] = detectTargetResolution();
    m_targetWidth = tw;
    m_targetHeight = th;

    m_windowFocusSub = brls::Application::getWindowFocusChangedEvent()->subscribe(
        [this](bool focused) { onWindowFocusChanged(focused); });

    m_runLoopSub = brls::Application::getRunLoopEvent()->subscribe([this]() {
        pollDockOperationMode();
        pollDesktopMouseButtons();
        if (m_windowFocused && !m_exiting && !m_popRequested) {
            updateSessionInfoTick();
            updateLowBalanceNotice();
        }
        updateBorealisPowerHooks();
        if (m_windowFocused || m_exiting || m_popRequested) {
            return;
        }
        if (m_backgroundLostTime.time_since_epoch().count() == 0) {
            return;
        }
        constexpr auto kBackgroundKeepaliveTimeout = std::chrono::minutes(5);
        const auto elapsed = std::chrono::steady_clock::now() - m_backgroundLostTime;
        if (elapsed < kBackgroundKeepaliveTimeout) {
            return;
        }
        m_backgroundLostTime = {};
        if (m_timeoutDisconnecting) {
            return;
        }
        m_timeoutDisconnecting = true;
        logInfo("[StreamView] background keepalive timeout (5m): disconnecting back to lobby");
        // Defer popActivity/exitStream outside runLoopEvent.fire() so ~LevelUpStreamView()
        // never unsubscribes m_runLoopSub while brls::Event::fire() iterates its std::list.
        std::shared_ptr<std::atomic<bool>> alive = m_alive;
        brls::sync([this, alive]() {
            if (!alive->load() || m_exiting || m_popRequested) {
                return;
            }
            if (m_overlayOpen || m_errorDialogOpen || m_renewalDialogOpen) {
                if (m_overlayOpen) {
                    if (m_overlayAlive) {
                        m_overlayAlive->store(false);
                    }
                    if (m_consumeCancel) {
                        m_consumeCancel->store(true);
                    }
                    m_sessionTimeValue = nullptr;
                    m_sessionHpValue = nullptr;
                    m_sessionMpValue = nullptr;
                    m_sessionDurationSynced = false;
                    m_sessionShownTotalSec = -1;
                }
                m_overlayOpen = false;
                m_errorDialogOpen = false;
                m_renewalDialogOpen = false;
                brls::Application::popActivity(brls::TransitionAnimation::NONE);
            }
            exitStream();
        });
    });

    registerAction(
        "取消连接",
        brls::BUTTON_B,
        [this](brls::View*) {
            if (m_exiting || m_overlayOpen || m_errorDialogOpen) {
                return false;
            }
            if (m_uiPhase != SessionPhase::Streaming) {
                exitStream();
                return true;
            }
            return false;
        },
        true,
        false,
        brls::SOUND_BACK);

    std::shared_ptr<std::atomic<bool>> alive = m_alive;
    std::shared_ptr<std::atomic<bool>> stopping = m_stopping;
#if (defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)) || defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    m_orchestrator.setBeforeVideoCodecCloseCallback([this, alive, stopping]() {
        if (!alive->load() || stopping->load()) {
            return;
        }
        struct SyncState {
            std::mutex mu;
            std::condition_variable cv;
            bool done = false;
        };
        auto st = std::make_shared<SyncState>();
        brls::sync([this, alive, stopping, st]() {
            if (alive->load() && !stopping->load()) {
                if (m_renderer) {
                    m_renderer->invalidateHardwareResources();
                }
                AVFrameHolder::instance().cleanup();
            }
            {
                std::lock_guard lk(st->mu);
                st->done = true;
            }
            st->cv.notify_all();
        });
        std::unique_lock lk(st->mu);
        for (int i = 0; i < 30; ++i) {
            if (st->done || !alive->load() || stopping->load()) {
                break;
            }
            st->cv.wait_for(lk, std::chrono::milliseconds(10));
        }
    });
#endif
    m_orchestrator.setPhaseCallback([this, alive](SessionPhase phase, const std::string& text) {
        brls::sync([this, alive, phase, text]() {
            if (!alive->load() || m_exiting) {
                return;
            }
            m_uiPhase = phase;
            m_uiStageText = text;
            if (phase == SessionPhase::Streaming) {
                if (!m_overlayOpen && m_windowFocused && isFocused()) {
                    setBorealisInputsBlocked(true);
                }
            } else if (phase == SessionPhase::Failed && !m_errorDialogOpen) {
                const auto snap = m_orchestrator.stats();
                if (isBalanceInsufficientError(snap.errorText)) {
                    // 官方 startGame 返回 16001（剩余游戏时长不足）时弹出「续费通知」，而非通用错误弹窗
                    showRenewalNoticeDialog();
                } else {
                    showFailureDialog(text, snap.errorText);
                }
            }
        });
    });

    m_orchestrator.setChargeCallback([this, alive](const ytcx::GameChargeNotify& notify) {
        if (notify.chargeEvent != 0) {
            return;
        }
        brls::sync([this, alive, notify]() {
            if (!alive->load() || m_exiting) {
                return;
            }
            if (notify.leftDuration > 0) {
                showLowBalanceNotice(notify.leftDuration);
            } else {
                handleBalanceDepleted();
            }
        });
    });

    m_orchestrator.setOverlayComboCallback([this, alive]() {
        brls::sync([this, alive]() {
            if (!alive->load() || m_exiting || m_overlayOpen || m_errorDialogOpen ||
                m_renewalDialogOpen) {
                return;
            }
            openPauseOverlay();
        });
    });

    // union 选址学到的 LP uuid / pkgName 落盘：大厅预热测速（/v1/speed/dialpoints）需要它们
    m_orchestrator.setLearnedUnionCallback([this, alive](const std::string& lpUuid, int64_t pkg) {
        brls::sync([this, alive, lpUuid, pkg]() {
            if (!alive->load()) {
                return;
            }
            if (m_cfg.lpUuid == lpUuid && m_cfg.lastPkgName == pkg) {
                return;
            }
            m_cfg.lpUuid = lpUuid;
            m_cfg.lastPkgName = pkg;
            m_store.saveConfig(m_cfg);
            if (m_onConfigChanged) {
                m_onConfigChanged(m_cfg);
            }
            logInfo("[StreamView] learned union ids lpUuid=" + lpUuid +
                    " pkg=" + std::to_string(pkg));
        });
    });

#ifndef __SWITCH__
    if (auto* inputMgr = brls::Application::getPlatform()->getInputManager()) {
        m_mouseOffsetSub = inputMgr->getMouseCusorOffsetChanged()->subscribe([this](brls::Point offset) {
            if (m_exiting || m_overlayOpen || m_errorDialogOpen || !m_windowFocused ||
                m_uiPhase != SessionPhase::Streaming || !m_desktopPointerLocked) {
                return;
            }
            if (offset.x == 0.0f && offset.y == 0.0f) {
                return;
            }
            m_desktopMouseAccumX += offset.x;
            m_desktopMouseAccumY += offset.y;
            const int16_t dx = static_cast<int16_t>(std::clamp<float>(std::trunc(m_desktopMouseAccumX), -32767.0f, 32767.0f));
            const int16_t dy = static_cast<int16_t>(std::clamp<float>(std::trunc(m_desktopMouseAccumY), -32767.0f, 32767.0f));
            m_desktopMouseAccumX -= static_cast<float>(dx);
            m_desktopMouseAccumY -= static_cast<float>(dy);
            if (dx != 0 || dy != 0) {
                m_orchestrator.sendMouseMoveRelative(dx, dy);
            }
        });

        m_mouseScrollSub = inputMgr->getMouseScrollOffsetChanged()->subscribe([this](brls::Point scroll) {
            if (m_exiting || m_overlayOpen || m_errorDialogOpen || !m_windowFocused ||
                m_uiPhase != SessionPhase::Streaming) {
                return;
            }
            if (scroll.y != 0.0f) {
                m_orchestrator.sendMouseScroll(scroll.y > 0.0f ? 1 : -1);
            }
        });

        m_keyStateSub = inputMgr->getKeyboardKeyStateChanged()->subscribe([this](brls::KeyState state) {
            if (m_exiting || m_errorDialogOpen) {
                return;
            }
            const bool hasCtrl = (state.mods & brls::BRLS_KBD_MODIFIER_CTRL) != 0;
            const bool hasAlt = (state.mods & brls::BRLS_KBD_MODIFIER_ALT) != 0;
            const bool hasShift = (state.mods & brls::BRLS_KBD_MODIFIER_SHIFT) != 0;
            const bool combo = hasCtrl && hasAlt && hasShift;

            if (state.pressed) {
                if (state.key == brls::BRLS_KBD_KEY_F8 || (combo && state.key == brls::BRLS_KBD_KEY_M)) {
                    releaseAllDesktopInputs();
                    toggleDesktopPointerLock(true);
                    return;
                }
                if (state.key == brls::BRLS_KBD_KEY_F9 || (combo && state.key == brls::BRLS_KBD_KEY_P)) {
                    if (!m_overlayOpen) {
                        releaseAllDesktopInputs();
                        openPauseOverlay();
                    }
                    return;
                }
                if (state.key == brls::BRLS_KBD_KEY_F10 || (combo && state.key == brls::BRLS_KBD_KEY_S)) {
                    m_cfg.showStatsHud = !m_cfg.showStatsHud;
                    m_store.saveConfig(m_cfg);
                    if (m_onConfigChanged) m_onConfigChanged(m_cfg);
                    m_modeToastText = m_cfg.showStatsHud ? "性能浮窗: 已开启" : "性能浮窗: 已关闭";
                    m_modeToastTime = std::chrono::steady_clock::now();
                    return;
                }
                if (state.key == brls::BRLS_KBD_KEY_F11 || (hasAlt && !hasCtrl && state.key == brls::BRLS_KBD_KEY_ENTER)) {
                    if (auto* vc = brls::Application::getPlatform()->getVideoContext()) {
                        const bool nextFs = !VideoContext::FULLSCREEN;
                        vc->fullScreen(nextFs);
                        m_modeToastText = nextFs ? "已切换全屏 (F11)" : "已切换窗口 (F11)";
                        m_modeToastTime = std::chrono::steady_clock::now();
                    }
                    return;
                }
                if (combo && state.key == brls::BRLS_KBD_KEY_Q) {
                    releaseAllDesktopInputs();
                    exitStream();
                    return;
                }
            }

            if (m_overlayOpen || !m_windowFocused || m_uiPhase != SessionPhase::Streaming) {
                return;
            }
            const int vk = MoonlightInputManager::glfwKeyToVKKey(state.key);
            if (vk <= 0) {
                return;
            }
            const uint16_t vk16 = static_cast<uint16_t>(vk);
            if (state.pressed) {
                m_heldDesktopVks.insert(vk16);
            } else {
                m_heldDesktopVks.erase(vk16);
            }
            uint8_t mod = 0;
            if (hasShift) mod |= 0x01;
            if (hasCtrl) mod |= 0x02;
            if (hasAlt) mod |= 0x04;
            m_orchestrator.sendKeyEvent(vk16, state.pressed, mod);
        });
    }
#endif

    startSession();
}

LevelUpStreamView::~LevelUpStreamView() {
    g_fastStreamingInput.store(false, std::memory_order_relaxed);
    g_skipBackgroundClear.store(false, std::memory_order_relaxed);
    g_pureVideoFrame.store(false, std::memory_order_relaxed);
    g_lowLatencyVsync.store(false, std::memory_order_relaxed);
    m_alive->store(false);
    m_exiting = true;
    m_stopping->store(true);
    if (m_consumeCancel) {
        m_consumeCancel->store(true);
    }
    if (m_rechargeQrCancel) {
        m_rechargeQrCancel->store(true);
    }
    if (m_consumeThread.joinable()) {
        m_consumeThread.join();
    }
    if (m_rechargeQrThread.joinable()) {
        m_rechargeQrThread.join();
    }

    brls::Application::getWindowFocusChangedEvent()->unsubscribe(m_windowFocusSub);
    brls::Application::getRunLoopEvent()->unsubscribe(m_runLoopSub);
#ifndef __SWITCH__
    if (auto* inputMgr = brls::Application::getPlatform()->getInputManager()) {
        inputMgr->getMouseCusorOffsetChanged()->unsubscribe(m_mouseOffsetSub);
        inputMgr->getMouseScrollOffsetChanged()->unsubscribe(m_mouseScrollSub);
        inputMgr->getKeyboardKeyStateChanged()->unsubscribe(m_keyStateSub);
    }
    releaseAllDesktopInputs();
#endif
    setBorealisInputsBlocked(false);

    try {
        m_orchestrator.stop();
    } catch (const std::exception& e) {
        logWarn(std::string("[StreamView] ~LevelUpStreamView: stop threw: ") + e.what());
    } catch (...) {
        logWarn("[StreamView] ~LevelUpStreamView: stop threw (unknown)");
    }

#if (defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)) || defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    if (m_renderer) {
        m_renderer->invalidateHardwareResources();
        m_renderer.reset();
    }
    AVFrameHolder::instance().cleanup();
#endif

    brls::Application::getPlatform()->disableScreenDimming(false);
    // 退出串流后把震动彻底归零：云端震动包可能在收尾阶段还在路上，
    // 且 borealis 的 clearVibration() 在 style 变化时会把满幅写进手柄。
    input::zeroAllVibrationDevices("stream-exit");
#ifdef __SWITCH__
    appletSetMediaPlaybackState(false);
#endif
    levelup::setBackgroundSuspendAllowed(true);
}

std::pair<int, int> LevelUpStreamView::detectTargetResolution() const {
    bool docked = false;
#ifdef __SWITCH__
    docked = (appletGetOperationMode() == AppletOperationMode_Console);
#endif
    // 「自动」档按设备实际分辨率申请实例：用 Borealis 的物理窗口像素（而非逻辑宽），
    // 这样 640×480 / 800×600 / 1366×768 这些非标准尺寸都能照实报给云端。
    return resolveTargetResolution(docked,
                                   m_cfg.videoProfile,
                                   brls::Application::windowWidth,
                                   brls::Application::windowHeight);
}

void LevelUpStreamView::pollDockOperationMode() {
#ifdef __SWITCH__
    if (m_exiting || m_popRequested) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (m_lastDockPollTime != std::chrono::steady_clock::time_point{} &&
        now - m_lastDockPollTime < std::chrono::milliseconds(500)) {
        return;
    }
    m_lastDockPollTime = now;
    const bool docked = (appletGetOperationMode() == AppletOperationMode_Console);
    if (docked == m_lastDocked) {
        return;
    }
    m_lastDocked = docked;
    auto [tw, th] = resolveTargetResolution(docked, m_cfg.videoProfile);
    m_targetWidth = tw;
    m_targetHeight = th;
    const int lv = videoProfileVideoLevel(m_cfg.videoProfile);
    m_effectiveVideoLevel = lv;
    m_orchestrator.setVideoLevel(lv);
    logInfo("[StreamView] operation mode changed -> " +
            std::string(docked ? "docked " : "handheld ") +
            std::to_string(tw) + "x" + std::to_string(th) +
            " (level=" + std::to_string(lv) + ")");
#endif
}

void LevelUpStreamView::startSession() {
    m_orchestrator.stop();

#if (defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)) || defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    if (m_renderer) {
        m_renderer->invalidateHardwareResources();
        m_renderer.reset();
    }
    AVFrameHolder::instance().cleanup();
#endif

    auto [tw, th] = detectTargetResolution();
    m_targetWidth = tw;
    m_targetHeight = th;
#ifdef __SWITCH__
    const bool isDocked = (appletGetOperationMode() == AppletOperationMode_Console);
#else
    const bool isDocked = false;
#endif
    m_lastDocked = isDocked;
    logInfo("[StreamView] target resolution " + std::to_string(m_targetWidth) + "x" +
            std::to_string(m_targetHeight) + " (mode=" + (isDocked ? "docked" : "handheld") +
            ", profile=" + std::to_string(normalizeVideoProfile(m_cfg.videoProfile)) + ")");

    m_uiPhase = SessionPhase::Idle;
    m_uiStageText = "正在启动云游戏连接...";
    m_errorDialogOpen = false;
    m_renewalDialogOpen = false;
    m_timeoutDisconnecting = false;
    hideLowBalanceNotice();
    m_lastHudUpdate = {};
    m_prevDecodedFrames = 0;
    m_prevRtpBytesRecv = 0;
    m_fpsEstimate = 0.0;
    m_bitrateKbps = 0.0;
    m_effectiveVideoLevel = 2;
    m_effectiveBillingTier = 0;
    m_bitrateGuard.reset();
    m_lossWindow.fill({});
    m_lossWindowIdx = 0;
    m_prevRtpPacketsLost = 0;
    m_prevRtpPacketsRecv = 0;
    m_recentPacketsLost = 0;
    m_recentPacketsRecv = 0;
    m_hudLine.clear();
    m_renewalDialogOpen = false;
    m_sessionDurationSynced = false;
    m_sessionBaseDurationSec = 0;
    m_sessionBaseAt = {};
    m_sessionShownTotalSec = -1;
    hideLowBalanceNotice();
    setBorealisInputsBlocked(false);

    SessionLaunchConfig lcfg;
    lcfg.deviceId = m_cfg.deviceId;
    lcfg.cred = m_cfg.cred;
    lcfg.gameId = m_game.gameId;
    lcfg.gameName = m_game.name;
    lcfg.width = m_targetWidth;
    lcfg.height = m_targetHeight;
    // 设备本体的显示尺寸（物理像素），设备档案上报用；与「本次申请的编码尺寸」分开。
    lcfg.displayWidth = brls::Application::windowWidth;
    lcfg.displayHeight = brls::Application::windowHeight;
    lcfg.maxFps = 60;
    // 自动档：≤ 720p（含 1280×720）的设备默认用码率档 3（准原生），否则用 2（超清）。
    lcfg.videoLevel = videoLevelForProfile(m_cfg.videoProfile,
                                           brls::Application::windowWidth,
                                           brls::Application::windowHeight);
    lcfg.billingTier = videoProfileBillingTier(m_cfg.videoProfile);
    m_effectiveVideoLevel = lcfg.videoLevel;
    m_effectiveBillingTier = lcfg.billingTier;
    lcfg.vqFirst = m_cfg.vqFirst;
    lcfg.lowLatencyMode = m_cfg.lowLatencyMode;
    lcfg.rumbleEnabled = m_cfg.rumbleEnabled;
    lcfg.rumbleStrengthPercent = m_cfg.rumbleStrength;
#ifdef __SWITCH__
    lcfg.invertStickY = m_cfg.invertStickY;
    lcfg.swapAbXy = isGameXboxAbxy(m_cfg.abxyLayoutMode);
#else
    lcfg.invertStickY = false;
    lcfg.swapAbXy = (m_cfg.abxyLayoutMode == AppConfig::kAbxyBothXbox);
#endif
    lcfg.audioVolumePercent = m_cfg.audioVolume;
    lcfg.touchMouseMode = toInputTouchMouseMode(m_cfg.touchMouseMode);
    lcfg.gyroMode = toInputGyroMode(m_cfg.gyroMode);
    lcfg.gyroTarget = toInputGyroTarget(m_cfg.gyroTarget);
    lcfg.gyroSensitivityPercent = normalizeGyroSensitivity(m_cfg.gyroSensitivity);
    lcfg.gyroAntiDeadzonePercent = normalizeGyroAntiDeadzone(m_cfg.gyroAntiDeadzone);
    lcfg.gyroInvertX = m_cfg.gyroInvertX;
    lcfg.gyroInvertY = m_cfg.gyroInvertY;
    lcfg.dualPadAuto = m_cfg.dualPadAuto;

    m_virtualKeyboard.close();
    m_touchControlsVisible = false;
    m_justShownOnTouch = false;
    m_swkbdOpen = false;
    m_pressedOverlayBtn = 0;
    m_pressedFingerId = -1;
    m_modeToastText.clear();
    m_modeToastTime = {};
    m_orchestrator.setOverlayButtonRects(false, {}, {});

#ifdef LEVELUP_RX_PROFILE
    m_drawWindow = {};
#endif
    m_orchestrator.start(lcfg);
}

void LevelUpStreamView::setBorealisInputsBlocked(bool block) {
    if (block == m_inputsBlocked) {
        return;
    }
    m_inputsBlocked = block;
    if (block) {
        brls::Application::blockInputs(true);
    } else {
        brls::Application::unblockInputs();
#ifndef __SWITCH__
        releaseAllDesktopInputs();
#endif
    }
#ifndef __SWITCH__
    if (auto* inputMgr = brls::Application::getPlatform()->getInputManager()) {
        inputMgr->setPointerLock(block && m_desktopPointerLocked);
    }
#endif
}

void LevelUpStreamView::releaseAllDesktopInputs() {
#ifndef __SWITCH__
    for (uint16_t vk : m_heldDesktopVks) {
        m_orchestrator.sendKeyEvent(vk, false, 0);
    }
    m_heldDesktopVks.clear();
    if (m_prevMouseLeft) {
        m_orchestrator.sendMouseButton(input::kMouseLeft, false);
        m_prevMouseLeft = false;
    }
    if (m_prevMouseRight) {
        m_orchestrator.sendMouseButton(input::kMouseRight, false);
        m_prevMouseRight = false;
    }
    if (m_prevMouseMiddle) {
        m_orchestrator.sendMouseButton(input::kMouseMiddle, false);
        m_prevMouseMiddle = false;
    }
    m_desktopMouseAccumX = 0.0f;
    m_desktopMouseAccumY = 0.0f;
#endif
}

void LevelUpStreamView::toggleDesktopPointerLock(bool showToast) {
#ifndef __SWITCH__
    m_desktopPointerLocked = !m_desktopPointerLocked;
    m_desktopMouseAccumX = 0.0f;
    m_desktopMouseAccumY = 0.0f;
    if (auto* inputMgr = brls::Application::getPlatform()->getInputManager()) {
        inputMgr->setPointerLock(m_inputsBlocked && m_desktopPointerLocked);
    }
    if (showToast) {
        m_modeToastText = m_desktopPointerLocked ? "已锁定鼠标 (F8 释放)" : "已释放鼠标 (F8 锁定)";
        m_modeToastTime = std::chrono::steady_clock::now();
    }
#else
    (void)showToast;
#endif
}

void LevelUpStreamView::pollDesktopMouseButtons() {
#ifndef __SWITCH__
    if (m_exiting || m_overlayOpen || m_errorDialogOpen || !m_windowFocused ||
        m_uiPhase != SessionPhase::Streaming) {
        return;
    }
    auto* inputMgr = brls::Application::getPlatform()->getInputManager();
    if (!inputMgr) {
        return;
    }
    brls::RawMouseState raw{};
    inputMgr->updateMouseStates(&raw);

    if (!m_desktopPointerLocked) {
        const float w = getWidth();
        const float h = getHeight();
        if (w > 1.0f && h > 1.0f &&
            (raw.position.x != m_lastAbsMouseX || raw.position.y != m_lastAbsMouseY)) {
            m_lastAbsMouseX = raw.position.x;
            m_lastAbsMouseY = raw.position.y;
            const float nx = std::clamp((raw.position.x - getX()) / w, 0.0f, 1.0f);
            const float ny = std::clamp((raw.position.y - getY()) / h, 0.0f, 1.0f);
            const uint16_t ax = static_cast<uint16_t>(std::lround(nx * 65535.0f));
            const uint16_t ay = static_cast<uint16_t>(std::lround(ny * 65535.0f));
            m_orchestrator.sendMouseMoveAbsolute(ax, ay);
        }
    }

    if (raw.leftButton != m_prevMouseLeft) {
        m_prevMouseLeft = raw.leftButton;
        m_orchestrator.sendMouseButton(input::kMouseLeft, raw.leftButton);
    }
    if (raw.rightButton != m_prevMouseRight) {
        m_prevMouseRight = raw.rightButton;
        m_orchestrator.sendMouseButton(input::kMouseRight, raw.rightButton);
    }
    if (raw.middleButton != m_prevMouseMiddle) {
        m_prevMouseMiddle = raw.middleButton;
        m_orchestrator.sendMouseButton(input::kMouseMiddle, raw.middleButton);
    }
#endif
}

void LevelUpStreamView::onFocusGained() {
    Box::onFocusGained();
    if (!m_exiting && !m_overlayOpen && !m_errorDialogOpen && m_windowFocused &&
        m_uiPhase == SessionPhase::Streaming) {
        setBorealisInputsBlocked(true);
    }
}

void LevelUpStreamView::onFocusLost() {
    Box::onFocusLost();
    setBorealisInputsBlocked(false);
}

void LevelUpStreamView::updateBorealisPowerHooks() {
    const bool lowBalanceVisible =
        m_lowBalanceBox && m_lowBalanceBox->getVisibility() == brls::Visibility::VISIBLE;
    const bool fastInput =
        !m_exiting && !m_popRequested && m_windowFocused &&
        m_uiPhase == SessionPhase::Streaming &&
        !m_overlayOpen && !m_errorDialogOpen && !m_renewalDialogOpen &&
        !m_swkbdOpen && !m_virtualKeyboard.isOpen() && !lowBalanceVisible;
    g_fastStreamingInput.store(fastInput, std::memory_order_relaxed);

    const bool firstFrameDecoded = m_orchestrator.hasFirstFrameDecoded();
    const int vw = m_lastVideoFrameW > 0 ? m_lastVideoFrameW : m_targetWidth;
    int vh = m_lastVideoFrameH > 0 ? m_lastVideoFrameH : m_targetHeight;
    if (vw == 1920 && vh == 1088) {
        vh = 1080;
    }
    const int sw = m_videoSurfaceW > 0 ? m_videoSurfaceW : 1280;
    const int sh = m_videoSurfaceH > 0 ? m_videoSurfaceH : 720;
    const float visAspect =
        (vw > 0 && vh > 0) ? (static_cast<float>(vh) / static_cast<float>(vw)) : 0.0f;
    const float screenAspect =
        (sw > 0 && sh > 0) ? (static_cast<float>(sh) / static_cast<float>(sw)) : 0.0f;
    const bool fullScreenVideoCoversViewport =
        visAspect > 0.0f && screenAspect > 0.0f &&
        std::fabs(visAspect - screenAspect) < 0.005f;
    const bool skipClear =
        firstFrameDecoded && m_uiPhase == SessionPhase::Streaming &&
        m_windowFocused && !m_exiting && !m_popRequested && fullScreenVideoCoversViewport;
    g_skipBackgroundClear.store(skipClear, std::memory_order_relaxed);

    const bool modeToastVisible =
        !m_modeToastText.empty() &&
        m_modeToastTime != std::chrono::steady_clock::time_point{} &&
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - m_modeToastTime).count() < 1900;
    const bool pureVideoFrame =
        skipClear &&
        !m_cfg.showStatsHud &&
        !m_touchControlsVisible &&
        !m_virtualKeyboard.isOpen() &&
        !m_overlayOpen && !m_errorDialogOpen && !m_renewalDialogOpen &&
        !m_swkbdOpen && !lowBalanceVisible &&
        !modeToastVisible;
    g_pureVideoFrame.store(pureVideoFrame, std::memory_order_relaxed);

    const bool lowLatencyVsync =
        m_cfg.lowLatencyMode && firstFrameDecoded &&
        m_uiPhase == SessionPhase::Streaming &&
        m_windowFocused && !m_exiting && !m_popRequested &&
        !m_overlayOpen && !m_errorDialogOpen && !m_renewalDialogOpen &&
        !m_swkbdOpen && !m_virtualKeyboard.isOpen();
    g_lowLatencyVsync.store(lowLatencyVsync, std::memory_order_relaxed);
}

void LevelUpStreamView::onWindowFocusChanged(bool focused) {
    if (m_windowFocused == focused) {
        return;
    }
    m_windowFocused = focused;
    updateBorealisPowerHooks();
    logInfo(std::string("[StreamView] window focus ") + (focused ? "gained" : "lost"));

    if (!focused) {
        m_backgroundLostTime = std::chrono::steady_clock::now();
#ifndef __SWITCH__
        m_orchestrator.resetExternalTouches();
#endif
        m_orchestrator.setPausedForOverlay(true);
        m_orchestrator.setBackgroundPowerSave(true);
#ifdef __SWITCH__
        appletSetMediaPlaybackState(false);
#endif
    } else {
        m_backgroundLostTime = {};
        m_invalidateRendererPending = true;
#ifdef __SWITCH__
        appletSetMediaPlaybackState(true);
#endif
        m_orchestrator.setBackgroundPowerSave(false);
        if (!m_overlayOpen && !m_errorDialogOpen && !m_exiting) {
            m_orchestrator.setPausedForOverlay(false);
        }
    }
}

void LevelUpStreamView::updateHudCache(const SessionStatsSnapshot& snap) {
    const auto now = std::chrono::steady_clock::now();
    if (m_lastHudUpdate != std::chrono::steady_clock::time_point{} &&
        now - m_lastHudUpdate < std::chrono::milliseconds(500)) {
        return;
    }

    if (m_lastHudUpdate != std::chrono::steady_clock::time_point{}) {
        const double dt = std::chrono::duration<double>(now - m_lastHudUpdate).count();
        if (dt > 0.05) {
            if (snap.video.decodedFrames >= m_prevDecodedFrames) {
                m_fpsEstimate =
                    static_cast<double>(snap.video.decodedFrames - m_prevDecodedFrames) / dt;
            }
            if (snap.rtc.rtpBytesRecv >= m_prevRtpBytesRecv) {
                const double instKbps =
                    static_cast<double>(snap.rtc.rtpBytesRecv - m_prevRtpBytesRecv) * 8.0 /
                    (dt * 1000.0);
                m_bitrateKbps = (m_bitrateKbps <= 0.0)
                                    ? instKbps
                                    : (m_bitrateKbps * 0.4 + instKbps * 0.6);
            }
        }
        const uint64_t dLost = (snap.rtc.rtpPacketsLost >= m_prevRtpPacketsLost)
                                   ? (snap.rtc.rtpPacketsLost - m_prevRtpPacketsLost)
                                   : 0;
        const uint64_t dRecv = (snap.rtc.rtpPacketsRecv >= m_prevRtpPacketsRecv)
                                   ? (snap.rtc.rtpPacketsRecv - m_prevRtpPacketsRecv)
                                   : 0;
        m_lossWindow[m_lossWindowIdx] = LossBucket{dLost, dRecv};
        m_lossWindowIdx = (m_lossWindowIdx + 1) % kLossWindowBuckets;

        uint64_t sumLost = 0;
        uint64_t sumRecv = 0;
        for (const auto& b : m_lossWindow) {
            sumLost += b.lost;
            sumRecv += b.recv;
        }
        m_recentPacketsLost = sumLost;
        m_recentPacketsRecv = sumRecv;
    }
    m_prevDecodedFrames = snap.video.decodedFrames;
    m_prevRtpBytesRecv = snap.rtc.rtpBytesRecv;
    m_prevRtpPacketsLost = snap.rtc.rtpPacketsLost;
    m_prevRtpPacketsRecv = snap.rtc.rtpPacketsRecv;
    m_lastHudUpdate = now;

    const int w = snap.video.width > 0 ? snap.video.width : m_targetWidth;
    const int h = snap.video.height > 0 ? snap.video.height : m_targetHeight;
    m_hudLine = formatCompactHud(
        snap, w, h, m_fpsEstimate, m_bitrateKbps, m_recentPacketsLost, m_recentPacketsRecv);

    if (m_uiPhase == SessionPhase::Streaming && snap.firstFrameDecoded) {
        // 一倍费率（billingTier=0）的下行媒体带宽需 ≤12 Mbps：平滑后的实测码率持续超标时
        // 把 3 档（30M/s）拉回 2 档（12M/s）兜底，避免云端不严格遵循 REMB 导致成本超支。
        const int nextLevel = m_bitrateGuard.observe(m_effectiveBillingTier,
                                                     m_effectiveVideoLevel,
                                                     m_bitrateKbps);
        if (nextLevel >= 0 && nextLevel != m_effectiveVideoLevel) {
            logInfo("[StreamView] 1x rate bandwidth cap exceeded (" +
                    std::to_string(static_cast<int>(m_bitrateKbps)) + " kbps) -> videoLevel " +
                    std::to_string(m_effectiveVideoLevel) + " -> " + std::to_string(nextLevel));
            m_effectiveVideoLevel = nextLevel;
            m_orchestrator.setVideoLevel(nextLevel);
        }

        static auto s_lastPerfLog = std::chrono::steady_clock::time_point{};
        if (s_lastPerfLog.time_since_epoch().count() == 0 ||
            now - s_lastPerfLog >= std::chrono::seconds(2)) {
            s_lastPerfLog = now;
            logInfo("[Perf] stream: " + m_hudLine);
        }
    }
}

void LevelUpStreamView::draw(NVGcontext* vg,
                             float x,
                             float y,
                             float width,
                             float height,
                             brls::Style style,
                             brls::FrameContext* ctx) {
    if (!m_windowFocused || m_exiting) {
        return;
    }
#ifndef __SWITCH__
    if (m_uiPhase == SessionPhase::Streaming) {
        brls::Application::setActiveEvent(true);
    }
#endif

#if defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)
    if (m_invalidateRendererPending) {
        m_invalidateRendererPending = false;
        if (m_renderer) {
            m_renderer->invalidateHardwareResources();
        }
    }
    if (!m_renderer) {
        m_renderer = std::make_unique<DKVideoRenderer>();
    }
#elif defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    if (m_invalidateRendererPending) {
        m_invalidateRendererPending = false;
        if (m_renderer) {
            m_renderer->invalidateHardwareResources();
        }
    }
    if (!m_renderer) {
#if defined(PLATFORM_ANDROID)
        m_renderer = std::make_unique<AndroidMediaCodecVideoRenderer>();
#elif defined(USE_D3D11_RENDERER)
        m_renderer = std::make_unique<D3D11VideoRenderer>();
#elif defined(USE_GL_RENDERER)
        m_renderer = std::make_unique<GLVideoRenderer>();
#endif
    }
#endif

#if (defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)) || defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    // NOTE (docked fullscreen fix): draw() 收到的 width/height 是 Borealis 的**内容单位**，
    // 不是像素。底座/高DPI模式下 Application::windowScale > 1.0，必须乘以 windowScale 得到真实像素视口。
    const float uiScale = brls::Application::windowScale > 0.0f ? brls::Application::windowScale : 1.0f;
    const int surfaceW = std::max(1, static_cast<int>(std::lround(width * uiScale)));
    const int surfaceH = std::max(1, static_cast<int>(std::lround(height * uiScale)));
    if (surfaceW != m_videoSurfaceW || surfaceH != m_videoSurfaceH) {
        m_videoSurfaceW = surfaceW;
        m_videoSurfaceH = surfaceH;
        logInfo("[StreamView] video surface " + std::to_string(surfaceW) + "x" +
                std::to_string(surfaceH) + " px (content " +
                std::to_string(static_cast<int>(width)) + "x" +
                std::to_string(static_cast<int>(height)) + ", uiScale " +
                std::to_string(uiScale) + ")");
    }

    const int surfaceWidth = m_videoSurfaceW;
    const int surfaceHeight = m_videoSurfaceH;
#if defined(PLATFORM_ANDROID)
    // MediaCodec zero-copy: the picture is rendered by the SurfaceView sitting
    // below this GL layer, so clear to fully transparent. We still pump
    // AVFrameHolder so AndroidMediaCodecVideoRenderer calls
    // av_mediacodec_release_buffer(buffer, 1) to present each Surface frame.
    if (m_orchestrator.stats().video.androidSurfaceDirect) {
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
#endif
    bool freshFrame = false;
    AVFrameHolder::instance().get([this, vg, surfaceWidth, surfaceHeight](AVFrame* frame) {
        if (frame && frame->width > 0 && frame->height > 0) {
            m_lastVideoFrameW = frame->width;
            m_lastVideoFrameH = frame->height;
        }
        if (m_renderer) {
            m_renderer->draw(vg, surfaceWidth, surfaceHeight, frame, 0);
        }
    }, &freshFrame);
#ifdef LEVELUP_RX_PROFILE
    const auto drawUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (m_drawWindow.record(drawUs, freshFrame)) {
        logInfo("[Draw] ms=" + std::to_string((drawUs - m_drawWindow.start) / 1000) +
                " fresh=" + std::to_string(m_drawWindow.fresh) +
                " draws=" + std::to_string(m_drawWindow.draws) +
                " maxGapUs=" + std::to_string(m_drawWindow.maxGap) +
                " gaps100ms=" + std::to_string(m_drawWindow.stalls));
        m_drawWindow.advance(drawUs);
    }
#endif
#endif

    updateBorealisPowerHooks();

    const bool firstFrameDecoded = m_orchestrator.hasFirstFrameDecoded();
    if (m_uiPhase == SessionPhase::Streaming && firstFrameDecoded) {
        static auto s_lastDraw = std::chrono::steady_clock::time_point{};
        static auto s_lastWarn = std::chrono::steady_clock::time_point{};
        const auto now = std::chrono::steady_clock::now();
        if (s_lastDraw.time_since_epoch().count() != 0) {
            const auto gapMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastDraw).count();
            if (gapMs >= 45 && gapMs < 5000 &&
                (s_lastWarn.time_since_epoch().count() == 0 ||
                 now - s_lastWarn >= std::chrono::seconds(2))) {
                s_lastWarn = now;
                logWarn("[Perf] UI draw stall " + std::to_string(gapMs) + "ms");
            }
        }
        s_lastDraw = now;
    }
    const int font = brls::Application::getFont(brls::FONT_REGULAR);

    if (!firstFrameDecoded || m_uiPhase != SessionPhase::Streaming) {
        nvgBeginPath(vg);
        nvgRect(vg, x, y, width, height);
        nvgFillColor(vg, nvgRGBA(20, 21, 26, 255));
        nvgFill(vg);

        if (font != brls::FONT_INVALID) {
            const float compact =
                (width < 760.0f) ? 0.78f : ((width < 1000.0f) ? 0.88f : 1.0f);
            nvgFontFaceId(vg, font);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);

            nvgFontSize(vg, 34.0f * compact);
            nvgFillColor(vg, nvgRGB(245, 245, 247));
            nvgText(vg, x + width * 0.5f, y + height * 0.40f, m_game.name.c_str(), nullptr);

            nvgFontSize(vg, 22.0f * compact);
            nvgFillColor(vg, nvgRGB(96, 182, 255));
            nvgText(vg, x + width * 0.5f, y + height * 0.50f, m_uiStageText.c_str(), nullptr);

            char infoBuf[128];
            std::snprintf(infoBuf,
                          sizeof(infoBuf),
                          "目标分辨率 %dx%d@60fps  |  按 B 取消",
                          m_targetWidth,
                          m_targetHeight);
            nvgFontSize(vg, 18.0f * compact);
            nvgFillColor(vg, nvgRGB(165, 170, 182));
            nvgText(vg, x + width * 0.5f, y + height * 0.58f, infoBuf, nullptr);

            nvgFillColor(vg, nvgRGB(116, 122, 135));
            nvgText(vg,
                    x + width * 0.5f,
                    y + height * 0.66f,
#ifdef __SWITCH__
                    "提示：游戏中长按 - + + (或同时按 L+R+-++) 可呼出串流菜单",
#else
                    "提示：游戏中按 F9 或长按 Select + Start 呼出串流菜单",
#endif
                    nullptr);
        }
    } else {
        // 流媒体统计每 500ms 采样一次（不依赖性能浮窗是否显示）：码率守护与 HUD 共用。
        const auto hudNow = std::chrono::steady_clock::now();
        if (m_lastHudUpdate == std::chrono::steady_clock::time_point{} ||
            hudNow - m_lastHudUpdate >= std::chrono::milliseconds(500)) {
            updateHudCache(m_orchestrator.stats());
        }
        if (m_cfg.showStatsHud && font != brls::FONT_INVALID && !m_hudLine.empty()) {
            nvgFontFaceId(vg, font);
            float hudFontSize = 15.5f;
            nvgFontSize(vg, hudFontSize);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            float bounds[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            nvgTextBounds(vg, 0.0f, 0.0f, m_hudLine.c_str(), nullptr, bounds);
            float textW = std::max(0.0f, bounds[2] - bounds[0]);
            const float maxBoxW = std::max(180.0f, width - 196.0f);
            if (textW + 24.0f > maxBoxW && textW > 0.0f) {
                hudFontSize = std::max(10.5f, hudFontSize * ((maxBoxW - 24.0f) / textW));
                nvgFontSize(vg, hudFontSize);
                nvgTextBounds(vg, 0.0f, 0.0f, m_hudLine.c_str(), nullptr, bounds);
                textW = std::max(0.0f, bounds[2] - bounds[0]);
            }
            const float boxX = x + 16.0f;
            const float boxY = y + 14.0f;
            const float boxW = std::clamp(textW + 24.0f, 180.0f, maxBoxW);
            const float boxH = 34.0f;

            nvgBeginPath(vg);
            nvgRoundedRect(vg, boxX, boxY, boxW, boxH, 10.0f);
            nvgFillColor(vg, nvgRGBA(24, 26, 32, 198));
            nvgFill(vg);
            nvgStrokeWidth(vg, 1.0f);
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 28));
            nvgStroke(vg);

            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, nvgRGB(245, 245, 247));
            nvgText(vg, boxX + 12.0f, boxY + boxH * 0.5f, m_hudLine.c_str(), nullptr);
        }
    }

    if (firstFrameDecoded && m_uiPhase == SessionPhase::Streaming) {
        updateTouchOverlayControls(x, y, width, height, m_cfg.showStatsHud);
        if (m_touchControlsVisible) {
            const auto now = std::chrono::steady_clock::now();
            const auto elapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastTouchActivity).count();
            float alphaFactor = 1.0f;
            if (elapsedMs > 2750) {
                alphaFactor = std::clamp(1.0f - static_cast<float>(elapsedMs - 2750) / 250.0f, 0.0f, 1.0f);
            }
            drawTouchOverlayControls(vg, alphaFactor);
        }
        if (!m_overlayOpen && !m_errorDialogOpen && !m_swkbdOpen) {
            drawModeToast(vg, x, y, width, height);
        }
        if (m_virtualKeyboard.isOpen()) {
            m_virtualKeyboard.update(x, y, width, height);
            m_virtualKeyboard.draw(vg, x, y, width, height);
        }
    } else {
        if (m_virtualKeyboard.isOpen()) {
            m_virtualKeyboard.close();
        }
        if (m_touchControlsVisible) {
            m_touchControlsVisible = false;
            m_orchestrator.setOverlayButtonRects(false, {}, {});
        }
#ifndef __SWITCH__
        m_orchestrator.resetExternalTouches();
#endif
    }

    Box::draw(vg, x, y, width, height, style, ctx);
}

void LevelUpStreamView::updateTouchOverlayControls(
    float x, float y, float width, float height, bool hudVisible) {
    if (m_overlayOpen || m_errorDialogOpen || m_exiting || m_swkbdOpen) {
        if (m_touchControlsVisible) {
            m_touchControlsVisible = false;
            m_pressedOverlayBtn = 0;
            m_pressedFingerId = -1;
            m_orchestrator.setOverlayButtonRects(false, {}, {});
        }
#ifndef __SWITCH__
        m_orchestrator.resetExternalTouches();
#endif
        return;
    }

    m_kbBtnRect = input::TouchHitRect{
        x + 16.0f,
        y + (hudVisible ? 56.0f : 16.0f),
        136.0f,
        44.0f,
    };
    m_mouseBtnRect = input::TouchHitRect{
        x + width - 16.0f - 156.0f,
        y + 16.0f,
        156.0f,
        44.0f,
    };

    const auto now = std::chrono::steady_clock::now();
    const auto& touches = brls::Application::currentTouchState;

    bool anyTouchDown = false;
    bool triggerKeyboard = false;
    bool triggerMouseToggle = false;

    for (const auto& t : touches) {
        if (t.phase == brls::TouchPhase::START || t.phase == brls::TouchPhase::STAY) {
            anyTouchDown = true;
            m_lastTouchActivity = now;
        }
        if (t.phase == brls::TouchPhase::START) {
            if (!m_touchControlsVisible) {
                m_touchControlsVisible = true;
                m_justShownOnTouch = true;
                m_pressedOverlayBtn = 0;
                m_pressedFingerId = -1;
            } else if (!m_justShownOnTouch && m_pressedOverlayBtn == 0) {
                if (m_kbBtnRect.contains(t.position.x, t.position.y)) {
                    m_pressedOverlayBtn = 1;
                    m_pressedFingerId = t.fingerId;
                } else if (m_mouseBtnRect.contains(t.position.x, t.position.y)) {
                    m_pressedOverlayBtn = 2;
                    m_pressedFingerId = t.fingerId;
                }
            }
        } else if (t.phase == brls::TouchPhase::END) {
            m_lastTouchActivity = now;
            if (m_pressedOverlayBtn != 0 && t.fingerId == m_pressedFingerId) {
                constexpr float kSlop = 12.0f;
                auto inWithSlop = [kSlop](const input::TouchHitRect& r, float px, float py) {
                    return px >= (r.x - kSlop) && px <= (r.x + r.w + kSlop) &&
                           py >= (r.y - kSlop) && py <= (r.y + r.h + kSlop);
                };
                if (m_pressedOverlayBtn == 1 && inWithSlop(m_kbBtnRect, t.position.x, t.position.y)) {
                    triggerKeyboard = true;
                } else if (m_pressedOverlayBtn == 2 &&
                           inWithSlop(m_mouseBtnRect, t.position.x, t.position.y)) {
                    triggerMouseToggle = true;
                }
                m_pressedOverlayBtn = 0;
                m_pressedFingerId = -1;
            }
        } else if (t.phase == brls::TouchPhase::NONE) {
            if (m_pressedOverlayBtn != 0 && t.fingerId == m_pressedFingerId) {
                m_pressedOverlayBtn = 0;
                m_pressedFingerId = -1;
            }
        }
    }

    if (!anyTouchDown) {
        m_justShownOnTouch = false;
        if (m_touchControlsVisible &&
            (now - m_lastTouchActivity) >= std::chrono::seconds(3)) {
            m_touchControlsVisible = false;
            m_pressedOverlayBtn = 0;
            m_pressedFingerId = -1;
        }
    }

#ifdef __SWITCH__
    m_orchestrator.setOverlayButtonRects(m_touchControlsVisible, m_kbBtnRect, m_mouseBtnRect);
#else
    const input::TouchHitRect localKbRect{
        m_kbBtnRect.x - x, m_kbBtnRect.y - y, m_kbBtnRect.w, m_kbBtnRect.h};
    const input::TouchHitRect localMouseRect{
        m_mouseBtnRect.x - x, m_mouseBtnRect.y - y, m_mouseBtnRect.w, m_mouseBtnRect.h};
    const bool overlayVisibleForTouch =
        m_touchControlsVisible && (!m_justShownOnTouch || m_pressedOverlayBtn != 0);
    m_orchestrator.setOverlayButtonRects(overlayVisibleForTouch, localKbRect, localMouseRect);

    if (m_pressedOverlayBtn != 0 || triggerKeyboard || triggerMouseToggle || m_virtualKeyboard.isOpen()) {
        m_orchestrator.resetExternalTouches();
    } else {
        input::TouchPoint pts[2]{};
        size_t ptCount = 0;
        for (const auto& t : touches) {
            if (t.phase == brls::TouchPhase::START || t.phase == brls::TouchPhase::STAY) {
                if (ptCount < 2) {
                    const float lx = std::max(0.0f, t.position.x - x);
                    const float ly = std::max(0.0f, t.position.y - y);
                    pts[ptCount].x = static_cast<uint32_t>(std::lround(lx));
                    pts[ptCount].y = static_cast<uint32_t>(std::lround(ly));
                    ++ptCount;
                }
            }
        }
        const uint32_t viewW = static_cast<uint32_t>(std::max<int>(1, static_cast<int>(std::lround(width))));
        const uint32_t viewH = static_cast<uint32_t>(std::max<int>(1, static_cast<int>(std::lround(height))));
        const auto st = m_orchestrator.stats();
        const int fw = st.video.width > 0 ? st.video.width : m_targetWidth;
        const int fh = st.video.height > 0 ? st.video.height : m_targetHeight;
        float vidX = 0.0f;
        float vidY = 0.0f;
        float vidW = static_cast<float>(viewW);
        float vidH = static_cast<float>(viewH);
        if (fw > 0 && fh > 0) {
            const float videoAspect = static_cast<float>(fw) / static_cast<float>(fh);
            const float viewAspect = static_cast<float>(viewW) / static_cast<float>(viewH);
            if (videoAspect > viewAspect) {
                vidW = static_cast<float>(viewW);
                vidH = static_cast<float>(viewW) / videoAspect;
                vidX = 0.0f;
                vidY = 0.5f * (static_cast<float>(viewH) - vidH);
            } else {
                vidH = static_cast<float>(viewH);
                vidW = static_cast<float>(viewH) * videoAspect;
                vidX = 0.5f * (static_cast<float>(viewW) - vidW);
                vidY = 0.0f;
            }
        }
        m_orchestrator.processExternalTouches(pts, ptCount, viewW, viewH, vidX, vidY, vidW, vidH);
    }
#endif

    if (triggerKeyboard) {
        std::shared_ptr<std::atomic<bool>> alive = m_alive;
        brls::sync([this, alive]() {
            if (alive->load() && !m_exiting) {
                openVirtualKeyboard();
            }
        });
    } else if (triggerMouseToggle) {
        toggleTouchMouseMode();
    }
}

void LevelUpStreamView::drawTouchOverlayControls(NVGcontext* vg, float alphaFactor) {
    if (alphaFactor <= 0.01f) {
        return;
    }
    const auto scaleAlpha = [alphaFactor](int a) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(static_cast<int>(a * alphaFactor), 0, 255));
    };

    const int font = brls::Application::getFont(brls::FONT_REGULAR);
    const int mouseMode = normalizeTouchMouseMode(m_cfg.touchMouseMode);
    const bool trackpadMode = (mouseMode == AppConfig::kTouchMouseTrackpad);
    const bool lockedMode = (mouseMode == AppConfig::kTouchMouseLocked);

    // 1. 左上角：虚拟键盘半透明按钮
    {
        const auto& r = m_kbBtnRect;
        const bool pressed = (m_pressedOverlayBtn == 1);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, r.x, r.y, r.w, r.h, 12.0f);
        nvgFillColor(vg, nvgRGBA(28, 30, 36, scaleAlpha(pressed ? 225 : 185)));
        nvgFill(vg);
        nvgStrokeWidth(vg, 1.0f);
        nvgStrokeColor(vg, nvgRGBA(255, 255, 255, scaleAlpha(pressed ? 96 : 44)));
        nvgStroke(vg);

        // 矢量键盘图标
        const float ix = r.x + 14.0f;
        const float iy = r.y + 12.0f;
        const float iw = 26.0f;
        const float ih = 20.0f;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, ix, iy, iw, ih, 3.0f);
        nvgStrokeWidth(vg, 1.6f);
        nvgStrokeColor(vg, nvgRGBA(245, 245, 247, scaleAlpha(235)));
        nvgStroke(vg);

        nvgFillColor(vg, nvgRGBA(245, 245, 247, scaleAlpha(235)));
        for (int col = 0; col < 4; ++col) {
            nvgBeginPath(vg);
            nvgRect(vg, ix + 4.0f + col * 5.0f, iy + 4.5f, 3.2f, 3.2f);
            nvgRect(vg, ix + 4.0f + col * 5.0f, iy + 9.5f, 3.2f, 3.2f);
            nvgFill(vg);
        }
        nvgBeginPath(vg);
        nvgRect(vg, ix + 6.5f, iy + 14.5f, 13.0f, 2.5f);
        nvgFill(vg);

        if (font != brls::FONT_INVALID) {
            nvgFontFaceId(vg, font);
            nvgFontSize(vg, 16.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, nvgRGBA(245, 245, 247, scaleAlpha(245)));
            nvgText(vg, r.x + 48.0f, r.y + r.h * 0.5f, "虚拟键盘", nullptr);
        }
    }

    // 2. 右上角：鼠标模式切换半透明按钮（点击模式 / 触控板模式 / 鼠标锁定）
    {
        const auto& r = m_mouseBtnRect;
        const bool pressed = (m_pressedOverlayBtn == 2);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, r.x, r.y, r.w, r.h, 12.0f);
        nvgFillColor(vg, nvgRGBA(28, 30, 36, scaleAlpha(pressed ? 225 : 185)));
        nvgFill(vg);
        nvgStrokeWidth(vg, 1.0f);
        NVGcolor borderCol = nvgRGBA(255, 255, 255, scaleAlpha(pressed ? 96 : 44));
        if (lockedMode) {
            borderCol = nvgRGBA(255, 159, 10, scaleAlpha(pressed ? 235 : 175));
        } else if (trackpadMode) {
            borderCol = nvgRGBA(10, 132, 255, scaleAlpha(pressed ? 235 : 175));
        }
        nvgStrokeColor(vg, borderCol);
        nvgStroke(vg);

        const float ix = r.x + 14.0f;
        const float iy = r.y + 11.0f;
        nvgStrokeWidth(vg, 1.6f);
        if (lockedMode) {
            // 挂锁图标：U 形锁梁 + 圆角锁体 + 锁孔点
            const NVGcolor lockCol = nvgRGBA(255, 214, 10, scaleAlpha(245));
            nvgBeginPath(vg);
            nvgMoveTo(vg, ix + 7.0f, iy + 11.0f);
            nvgLineTo(vg, ix + 7.0f, iy + 7.5f);
            nvgArc(vg, ix + 12.0f, iy + 7.5f, 5.0f, 3.14159265f, 0.0f, NVG_CW);
            nvgLineTo(vg, ix + 17.0f, iy + 11.0f);
            nvgStrokeColor(vg, lockCol);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgRoundedRect(vg, ix + 5.0f, iy + 11.0f, 14.0f, 11.0f, 2.5f);
            nvgStrokeColor(vg, lockCol);
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgCircle(vg, ix + 12.0f, iy + 16.5f, 1.8f);
            nvgFillColor(vg, lockCol);
            nvgFill(vg);
        } else if (trackpadMode) {
            // 触控板图标：矩形板 + 底部左右按键分隔线
            nvgBeginPath(vg);
            nvgRoundedRect(vg, ix, iy, 24.0f, 22.0f, 3.5f);
            nvgMoveTo(vg, ix, iy + 15.0f);
            nvgLineTo(vg, ix + 24.0f, iy + 15.0f);
            nvgMoveTo(vg, ix + 12.0f, iy + 15.0f);
            nvgLineTo(vg, ix + 12.0f, iy + 22.0f);
            nvgStrokeColor(vg, nvgRGBA(96, 182, 255, scaleAlpha(245)));
            nvgStroke(vg);
        } else {
            // 点击模式图标：准心圆环 + 中心点
            const float cx = ix + 12.0f;
            const float cy = iy + 11.0f;
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, 8.5f);
            nvgStrokeColor(vg, nvgRGBA(245, 245, 247, scaleAlpha(235)));
            nvgStroke(vg);

            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, 3.0f);
            nvgFillColor(vg, nvgRGBA(245, 245, 247, scaleAlpha(235)));
            nvgFill(vg);
        }

        if (font != brls::FONT_INVALID) {
            nvgFontFaceId(vg, font);
            nvgFontSize(vg, 16.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            NVGcolor textCol = nvgRGBA(245, 245, 247, scaleAlpha(245));
            if (lockedMode) {
                textCol = nvgRGBA(255, 214, 10, scaleAlpha(245));
            } else if (trackpadMode) {
                textCol = nvgRGBA(96, 182, 255, scaleAlpha(245));
            }
            nvgFillColor(vg, textCol);
            nvgText(vg,
                    r.x + 46.0f,
                    r.y + r.h * 0.5f,
                    touchMouseModeShortLabel(mouseMode),
                    nullptr);
        }
    }
}

void LevelUpStreamView::openVirtualKeyboard() {
    if (m_swkbdOpen || m_exiting || m_overlayOpen || m_errorDialogOpen) {
        return;
    }

    m_swkbdOpen = true;
    m_touchControlsVisible = false;
    m_orchestrator.setOverlayButtonRects(false, {}, {});
    m_orchestrator.setPausedForOverlay(true);
    if (m_uiPhase == SessionPhase::Streaming) {
        setBorealisInputsBlocked(true);
    }

    std::shared_ptr<std::atomic<bool>> alive = m_alive;
    m_virtualKeyboard.setCallbacks(
        [this, alive](uint16_t vk, bool down, uint8_t mod) -> bool {
            if (!alive->load() || m_exiting) {
                return false;
            }
            return m_orchestrator.sendKeyboardKey(vk, down, mod);
        },
        [this, alive]() {
            m_swkbdOpen = false;
            if (!alive->load() || m_exiting) {
                return;
            }
            if (!m_overlayOpen && !m_errorDialogOpen && m_windowFocused) {
                brls::delay(120, [this, alive]() {
                    if (alive->load() && !m_exiting && !m_swkbdOpen && !m_overlayOpen &&
                        !m_errorDialogOpen && m_windowFocused) {
                        m_orchestrator.setPausedForOverlay(false);
                        if (m_uiPhase == SessionPhase::Streaming) {
                            setBorealisInputsBlocked(true);
                        }
                    }
                });
            }
            m_lastTouchActivity = std::chrono::steady_clock::now();
            m_touchControlsVisible = true;
            m_orchestrator.setOverlayButtonRects(true, m_kbBtnRect, m_mouseBtnRect);
        });
    m_virtualKeyboard.open();
}

void LevelUpStreamView::drawModeToast(
    NVGcontext* vg, float x, float y, float width, float height) {
    if (m_modeToastText.empty() || m_modeToastTime == std::chrono::steady_clock::time_point{}) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - m_modeToastTime).count();
    if (elapsedMs >= 1900) {
        m_modeToastText.clear();
        m_modeToastTime = {};
        return;
    }

    const int font = brls::Application::getFont(brls::FONT_REGULAR);
    if (font == brls::FONT_INVALID) {
        return;
    }

    float alphaFactor = 1.0f;
    if (elapsedMs > 1600) {
        alphaFactor = std::clamp(1.0f - static_cast<float>(elapsedMs - 1600) / 300.0f, 0.0f, 1.0f);
    }
    if (alphaFactor <= 0.01f) {
        return;
    }

    const auto scaleAlpha = [alphaFactor](int a) -> unsigned char {
        return static_cast<unsigned char>(std::clamp(static_cast<int>(a * alphaFactor), 0, 255));
    };

    nvgFontFaceId(vg, font);
    nvgFontSize(vg, 16.0f);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    float bounds[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    nvgTextBounds(vg, 0.0f, 0.0f, m_modeToastText.c_str(), nullptr, bounds);
    const float textW = std::max(0.0f, bounds[2] - bounds[0]);
    const float maxPillW = std::max(180.0f, width - 48.0f);
    const float pillW = std::clamp(textW + 40.0f, 180.0f, maxPillW);
    const float pillH = 38.0f;
    const float pillX = x + (width - pillW) * 0.5f;
    const float pillY = y + height - 58.0f;

    const int mouseMode = normalizeTouchMouseMode(m_cfg.touchMouseMode);
    NVGcolor borderCol = nvgRGBA(255, 255, 255, scaleAlpha(48));
    NVGcolor textCol = nvgRGBA(245, 245, 247, scaleAlpha(245));
    if (mouseMode == AppConfig::kTouchMouseLocked) {
        borderCol = nvgRGBA(255, 159, 10, scaleAlpha(185));
        textCol = nvgRGBA(255, 214, 10, scaleAlpha(245));
    } else if (mouseMode == AppConfig::kTouchMouseTrackpad) {
        borderCol = nvgRGBA(10, 132, 255, scaleAlpha(185));
        textCol = nvgRGBA(96, 182, 255, scaleAlpha(245));
    }

    nvgBeginPath(vg);
    nvgRoundedRect(vg, pillX, pillY, pillW, pillH, 19.0f);
    nvgFillColor(vg, nvgRGBA(28, 30, 36, scaleAlpha(218)));
    nvgFill(vg);
    nvgStrokeWidth(vg, 1.0f);
    nvgStrokeColor(vg, borderCol);
    nvgStroke(vg);

    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, textCol);
    nvgText(vg, pillX + pillW * 0.5f, pillY + pillH * 0.5f, m_modeToastText.c_str(), nullptr);
}

void LevelUpStreamView::applyTouchMouseMode(int nextMode, bool showToast) {
    const int normalized = normalizeTouchMouseMode(nextMode);
    m_cfg.touchMouseMode = normalized;
    m_store.saveConfig(m_cfg);
    if (m_onConfigChanged) {
        m_onConfigChanged(m_cfg);
    }
    m_orchestrator.setTouchMouseMode(toInputTouchMouseMode(normalized));

    const char* logName = "click";
    if (normalized == AppConfig::kTouchMouseTrackpad) {
        logName = "trackpad";
    } else if (normalized == AppConfig::kTouchMouseLocked) {
        logName = "locked";
    }
    logInfo(std::string("[StreamView] touch mouse mode -> ") + logName);

    if (showToast) {
        m_modeToastText = touchMouseModeToastText(normalized);
        m_modeToastTime = std::chrono::steady_clock::now();
    }
}

void LevelUpStreamView::toggleTouchMouseMode() {
    const int cur = normalizeTouchMouseMode(m_cfg.touchMouseMode);
    const int nextMode = (cur + 1) % 3;
    applyTouchMouseMode(nextMode, true);
    m_lastTouchActivity = std::chrono::steady_clock::now();
    m_touchControlsVisible = true;
}

void LevelUpStreamView::openPauseOverlay() {
    if (m_overlayOpen || m_exiting || m_errorDialogOpen || m_renewalDialogOpen) {
        return;
    }
    if (m_virtualKeyboard.isOpen()) {
        m_virtualKeyboard.close();
    }

    m_overlayOpen = true;
    m_orchestrator.setPausedForOverlay(true);
    setBorealisInputsBlocked(false);
    brls::Application::getAudioPlayer()->play(brls::SOUND_CLICK_SIDEBAR);

    const bool isDark = syncSystemDarkTheme();
    const LobbyPalette& pal = currentLobbyPalette(isDark);

    auto* backdrop = new brls::Box(brls::Axis::COLUMN);
    backdrop->setJustifyContent(brls::JustifyContent::CENTER);
    backdrop->setAlignItems(brls::AlignItems::CENTER);
    backdrop->setBackgroundColor(pal.modalBackdrop);

    const float cw =
        brls::Application::contentWidth > 0.0f ? brls::Application::contentWidth : 1280.0f;
    const float ch =
        brls::Application::contentHeight > 0.0f ? brls::Application::contentHeight : 720.0f;
    auto* panel = new StyledSurfaceBox(brls::Axis::COLUMN);
    panel->setWidth(std::min(580.0f, cw * 0.94f));
    panel->setHeight(std::min(620.0f, ch * 0.92f));
    panel->setPadding(22.0f, 24.0f, 20.0f, 24.0f);
    panel->setSurfaceRadius(22.0f);
    panel->setSurfaceColors(pal.modalBg, pal.modalBorder);
    panel->setSurfaceBorderWidth(1.0f);
    panel->setSurfaceShadow(true, pal.modalShadowInner, nvgRGBA(0, 0, 0, 0), 12.0f, 32.0f, 2.0f);
    panel->setAlignItems(brls::AlignItems::STRETCH);

    auto* titleRow = new brls::Box(brls::Axis::ROW);
    titleRow->setAlignItems(brls::AlignItems::CENTER);
    titleRow->setJustifyContent(brls::JustifyContent::CENTER);
    titleRow->setMarginBottom(10.0f);

    auto* menuIcon = new VectorIconView(VectorIconKind::Menu, 19.0f, pal.accent);
    menuIcon->setMarginRight(9.0f);
    titleRow->addView(menuIcon);

    auto* title = new brls::Label();
    title->setText(m_game.name + " · 串流菜单");
    title->setFontSize(22.0f);
    title->setSingleLine(true);
    title->setTextColor(pal.inkPrimary);
    titleRow->addView(title);
    panel->addView(titleRow);

    m_overlayAlive = std::make_shared<std::atomic<bool>>(true);
    m_sessionDurationSynced = false;
    m_sessionBaseDurationSec = 0;
    m_sessionBaseAt = {};
    m_sessionShownTotalSec = -1;

    const auto snap = m_orchestrator.stats();
    const int subW = snap.video.width > 0 ? snap.video.width : m_targetWidth;
    const int subH = snap.video.height > 0 ? snap.video.height : m_targetHeight;

    auto* statsCard = new StyledSurfaceBox(brls::Axis::COLUMN);
    statsCard->setPadding(8.0f, 12.0f, 8.0f, 12.0f);
    statsCard->setMarginBottom(14.0f);
    statsCard->setAlignItems(brls::AlignItems::STRETCH);
    statsCard->setSurfaceRadius(11.0f);
    statsCard->setSurfaceColors(pal.modalSurface, pal.hairline);
    statsCard->setSurfaceBorderWidth(1.0f);

    std::string padStatus = "1P=#" + std::to_string(snap.vpadId);
    if (snap.vpadId2 > 0) {
        padStatus += "  ·  2P=#" + std::to_string(snap.vpadId2);
    } else if (snap.player2Denied || (snap.maxVpadNum > 0 && snap.maxVpadNum < 2 && snap.player2Connected)) {
        padStatus += "  ·  2P 不可用(限单手柄)";
    } else if (snap.player2Connected) {
        padStatus += "  ·  2P 申请中...";
    } else {
        padStatus += "  ·  2P 未连接";
    }

    auto* netLabel = new brls::Label();
    netLabel->setText(formatCompactHud(
        snap, subW, subH, m_fpsEstimate, m_bitrateKbps, m_recentPacketsLost, m_recentPacketsRecv));
    netLabel->setFontSize(13.0f);
    netLabel->setSingleLine(false);
    netLabel->setTextColor(pal.inkSecondary);
    netLabel->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    statsCard->addView(netLabel);

    auto* padLabel = new brls::Label();
    padLabel->setText(padStatus);
    padLabel->setFontSize(13.0f);
    padLabel->setSingleLine(false);
    padLabel->setTextColor(pal.inkSecondary);
    padLabel->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    padLabel->setMarginTop(4.0f);
    statsCard->addView(padLabel);
    panel->addView(statsCard);

    LevelUpStreamView* self = this;
    std::shared_ptr<std::atomic<bool>> alive = m_alive;

    auto* resumeBtn = new ApplePillButton("继续游戏", AppleButtonTone::Primary, pal, 44.0f, 13.0f);
    resumeBtn->setMarginBottom(10.0f);
    resumeBtn->registerClickAction([self, alive](brls::View*) {
        brls::sync([self, alive]() {
            if (alive->load()) {
                self->dismissPauseOverlay(false, false);
            }
        });
        return true;
    });
    panel->addView(resumeBtn);

    auto* scroll = new AppleScrollingFrame(isDark);
    scroll->setGrow(1.0f);
    scroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    auto* list = new brls::Box(brls::Axis::COLUMN);
    list->setHeight(brls::View::AUTO);
    list->setPadding(6.0f, 12.0f, 6.0f, 12.0f);
    list->setAlignItems(brls::AlignItems::STRETCH);

    auto* quickRow = new brls::Box(brls::Axis::ROW);
    quickRow->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
    quickRow->setMarginBottom(8.0f);

    auto* idrBtn = new ApplePillButton("刷新关键帧", AppleButtonTone::Secondary, pal, 42.0f, 12.0f);
    idrBtn->setWidthPercentage(48.8f);
    idrBtn->registerClickAction([self, alive](brls::View*) {
        brls::sync([self, alive]() {
            if (alive->load()) {
                self->dismissPauseOverlay(true, false);
            }
        });
        return true;
    });
    quickRow->addView(idrBtn);

    auto* kbBtn = new ApplePillButton("虚拟键盘", AppleButtonTone::Secondary, pal, 42.0f, 12.0f);
    kbBtn->setWidthPercentage(48.8f);
    kbBtn->registerClickAction([self, alive](brls::View*) {
        brls::sync([self, alive]() {
            if (alive->load()) {
                self->dismissPauseOverlay(false, false, /*keepPaused=*/true);
                brls::delay(50, [self, alive]() {
                    if (alive->load() && !self->m_exiting) {
                        self->openVirtualKeyboard();
                    }
                });
            }
        });
        return true;
    });
    quickRow->addView(kbBtn);
    list->addView(quickRow);

    auto* lowLatencyRow = new AppleToggleRow(
        "低延迟渲染",
        m_cfg.lowLatencyMode,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.lowLatencyMode = on;
            self->m_orchestrator.setLowLatencyMode(on);
            self->updateBorealisPowerHooks();
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(lowLatencyRow);

    auto* hudRow = new AppleToggleRow(
        "性能 HUD",
        m_cfg.showStatsHud,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.showStatsHud = on;
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(hudRow);

    auto* rumbleRow = new AppleToggleRow(
#ifdef __SWITCH__
        "HD 手柄震动",
#else
        "手柄震动",
#endif
        m_cfg.rumbleEnabled,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.rumbleEnabled = on;
            self->m_orchestrator.setRumbleEnabled(on);
            levelup::feedback::applyConfig(
                self->m_cfg.uiSoundEnabled,
                self->m_cfg.uiHapticEnabled,
                self->m_cfg.rumbleEnabled,
                self->m_cfg.rumbleStrength);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(rumbleRow);

    auto* rumbleStrengthRow = new AppleSliderRow(
#ifdef __SWITCH__
        "HD 震动强度",
#else
        "震动强度",
#endif
        0,
        100,
        5,
        std::clamp(m_cfg.rumbleStrength, 0, 100),
        "%",
        pal,
        [self, alive](int val) {
            if (!alive->load()) {
                return;
            }
            const int clamped = std::clamp(val, 0, 100);
            self->m_cfg.rumbleStrength = clamped;
            self->m_orchestrator.setRumbleStrengthPercent(clamped);
            levelup::feedback::applyConfig(
                self->m_cfg.uiSoundEnabled,
                self->m_cfg.uiHapticEnabled,
                self->m_cfg.rumbleEnabled,
                self->m_cfg.rumbleStrength);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        62.0f);
    list->addView(rumbleStrengthRow);

#ifdef __SWITCH__
    auto* layoutRow = new AppleSelectorRow(
        "按键布局",
        {"NS 原生", "游戏 Xbox / 软件 NS", "全 Xbox"},
        normalizeAbxyLayoutMode(m_cfg.abxyLayoutMode),
        pal,
        [self, alive](int idx) {
            if (!alive->load()) {
                return;
            }
            const int nextMode = normalizeAbxyLayoutMode(idx);
            self->m_cfg.abxyLayoutMode = nextMode;
            self->m_orchestrator.setSwapAbXy(isGameXboxAbxy(nextMode));
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
            const bool swapUi = isUiXboxAbxy(nextMode);
            // 延迟到动作键松开后再切映射：固定 250ms 的定时器在长按时仍会把确认键
            // 当成返回、把串流菜单关掉（见 input_swap_defer.hpp）。
            requestSwapInputKeysDeferred(swapUi);
        },
        46.0f);
    list->addView(layoutRow);
#else
    auto* swapAbxyRow = new AppleToggleRow(
        "按键翻转 (A-B / X-Y 互换)",
        m_cfg.abxyLayoutMode == AppConfig::kAbxyBothXbox,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.abxyLayoutMode =
                on ? AppConfig::kAbxyBothXbox : AppConfig::kAbxySwitch;
            self->m_orchestrator.setSwapAbXy(on);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
            requestSwapInputKeysDeferred(on);
        },
        46.0f);
    list->addView(swapAbxyRow);
#endif

    auto* dualPadRow = new AppleToggleRow(
#ifdef __SWITCH__
        "双手柄自动模式（支持双人）",
#else
        "双人手柄支持",
#endif
        m_cfg.dualPadAuto,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.dualPadAuto = on;
            self->m_orchestrator.setDualPadAuto(on);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(dualPadRow);

    auto* mouseModeRow = new AppleSelectorRow(
        "触屏鼠标",
        {"点击模式", "触控板模式", "鼠标锁定"},
        normalizeTouchMouseMode(m_cfg.touchMouseMode),
        pal,
        [self, alive](int idx) {
            if (!alive->load()) {
                return;
            }
            self->applyTouchMouseMode(normalizeTouchMouseMode(idx), false);
        },
        46.0f);
    list->addView(mouseModeRow);

#ifdef __SWITCH__
    auto* gyroModeRow = new AppleSelectorRow(
        "陀螺仪辅助瞄准",
        {"关闭", "仅按住 ZL 开启", "常开"},
        normalizeGyroMode(m_cfg.gyroMode),
        pal,
        [self, alive](int idx) {
            if (!alive->load()) {
                return;
            }
            const int nextMode = normalizeGyroMode(idx);
            self->m_cfg.gyroMode = nextMode;
            self->m_orchestrator.setGyroMode(toInputGyroMode(nextMode));
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(gyroModeRow);

    auto* gyroTargetRow = new AppleSelectorRow(
        "陀螺仪映射",
        {"右摇杆", "相对鼠标", "左摇杆", "皇牌空战"},
        normalizeGyroTarget(m_cfg.gyroTarget),
        pal,
        [self, alive](int idx) {
            if (!alive->load()) {
                return;
            }
            const int nextTarget = normalizeGyroTarget(idx);
            self->m_cfg.gyroTarget = nextTarget;
            self->m_orchestrator.setGyroTarget(toInputGyroTarget(nextTarget));
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(gyroTargetRow);

    auto* gyroSensRow = new AppleSliderRow(
        "陀螺仪灵敏度",
        50,
        300,
        10,
        normalizeGyroSensitivity(m_cfg.gyroSensitivity),
        "%",
        pal,
        [self, alive](int val) {
            if (!alive->load()) {
                return;
            }
            const int clamped = std::clamp(val, 50, 300);
            self->m_cfg.gyroSensitivity = clamped;
            self->m_orchestrator.setGyroSensitivityPercent(clamped);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        62.0f);
    list->addView(gyroSensRow);

    auto* gyroAntiDeadzoneRow = new AppleSliderRow(
        "陀螺仪去死区",
        0,
        AppConfig::kGyroAntiDeadzoneMax,
        5,
        normalizeGyroAntiDeadzone(m_cfg.gyroAntiDeadzone),
        "%",
        pal,
        [self, alive](int val) {
            if (!alive->load()) {
                return;
            }
            const int clamped = normalizeGyroAntiDeadzone(val);
            self->m_cfg.gyroAntiDeadzone = clamped;
            self->m_orchestrator.setGyroAntiDeadzonePercent(clamped);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        62.0f);
    list->addView(gyroAntiDeadzoneRow);

    auto* gyroInvertXRow = new AppleToggleRow(
        "陀螺仪 X 轴反转",
        m_cfg.gyroInvertX,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.gyroInvertX = on;
            self->m_orchestrator.setGyroInvertX(on);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(gyroInvertXRow);

    auto* gyroInvertRow = new AppleToggleRow(
        "陀螺仪 Y 轴反转",
        m_cfg.gyroInvertY,
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            self->m_cfg.gyroInvertY = on;
            self->m_orchestrator.setGyroInvertY(on);
            self->m_store.saveConfig(self->m_cfg);
            if (self->m_onConfigChanged) {
                self->m_onConfigChanged(self->m_cfg);
            }
        },
        46.0f);
    list->addView(gyroInvertRow);
#endif
#if defined(PLATFORM_ANDROID)
    auto* androidSurfaceRow = new AppleToggleRow(
        "MediaCodec 零拷贝渲染 (Surface)",
        Settings::instance().use_android_surface(),
        pal,
        [self, alive](bool on) {
            if (!alive->load()) {
                return;
            }
            Settings::instance().set_use_android_surface(on);
            Settings::instance().save();
            self->m_modeToastText = "已切换安卓硬解输出，重新进入游戏生效";
            self->m_modeToastTime = std::chrono::steady_clock::now();
        },
        46.0f);
    list->addView(androidSurfaceRow);
#endif

    scroll->setContentView(list);
    panel->addView(scroll);

    auto* exitBtn = new ApplePillButton(
        "退出云游戏（安全释放实例）", AppleButtonTone::Destructive, pal, 44.0f, 13.0f);
    exitBtn->setMarginTop(10.0f);
    exitBtn->registerClickAction([self, alive](brls::View*) {
        brls::sync([self, alive]() {
            if (alive->load()) {
                self->dismissPauseOverlay(false, true);
            }
        });
        return true;
    });
    panel->addView(exitBtn);

    backdrop->addView(panel);

    // 官方 2.0.3 同款左下角游玩时长/消耗胶囊（固定显示在左下角）
    m_overlayAlive = std::make_shared<std::atomic<bool>>(true);
    m_sessionDurationSynced = false;
    m_sessionBaseDurationSec = 0;
    m_sessionBaseAt = {};
    m_sessionShownTotalSec = -1;

    const bool narrowOverlay = brls::Application::contentWidth < 760.0f;
    const NVGcolor limeAccent = nvgRGB(204, 255, 0); // @color/color_ccff00
    const NVGcolor pillWhite = nvgRGB(255, 255, 255);
    auto* playSummaryPill = new StyledSurfaceBox(brls::Axis::ROW);
    playSummaryPill->setPositionType(brls::PositionType::ABSOLUTE);
    playSummaryPill->setPositionLeft(narrowOverlay ? 12.0f : 24.0f);
    playSummaryPill->setPositionBottom(narrowOverlay ? 10.0f : 16.0f);
    playSummaryPill->setHeight(narrowOverlay ? 28.0f : 34.0f);
    playSummaryPill->setPadding(0.0f, narrowOverlay ? 10.0f : 14.0f, 0.0f, narrowOverlay ? 10.0f : 14.0f);
    playSummaryPill->setAlignItems(brls::AlignItems::CENTER);
    playSummaryPill->setSurfaceRadius(narrowOverlay ? 14.0f : 17.0f);
    playSummaryPill->setSurfaceColors(nvgRGBA(53, 53, 53, 232), nvgRGBA(255, 255, 255, 41));
    playSummaryPill->setSurfaceBorderWidth(1.0f);
    playSummaryPill->setHideHighlight(true);
    playSummaryPill->setFocusable(false);

    auto* timerIcon = new VectorIconView(VectorIconKind::Timer, narrowOverlay ? 13.0f : 16.0f, limeAccent);
    timerIcon->setMarginRight(narrowOverlay ? 5.0f : 8.0f);
    playSummaryPill->addView(timerIcon);

    auto makePillLabel = [narrowOverlay](const std::string& text, NVGcolor color, float marginRight = 0.0f) {
        auto* lbl = new brls::Label();
        lbl->setText(text);
        lbl->setFontSize(narrowOverlay ? 11.5f : 13.0f);
        lbl->setSingleLine(true);
        lbl->setTextColor(color);
        if (marginRight > 0.0f) {
            lbl->setMarginRight(narrowOverlay ? (marginRight * 0.65f) : marginRight);
        }
        return lbl;
    };

    playSummaryPill->addView(makePillLabel("游玩时长", pillWhite, 6.0f));
    m_sessionTimeValue = makePillLabel("--:--:--", pillWhite, 16.0f);
    playSummaryPill->addView(m_sessionTimeValue);
    playSummaryPill->addView(makePillLabel("游玩消耗", pillWhite, 6.0f));
    playSummaryPill->addView(makePillLabel("HP", limeAccent, 4.0f));
    m_sessionHpValue = makePillLabel("--", pillWhite, 10.0f);
    playSummaryPill->addView(m_sessionHpValue);
    playSummaryPill->addView(makePillLabel("MP", limeAccent, 4.0f));
    m_sessionMpValue = makePillLabel("--", pillWhite, 0.0f);
    playSummaryPill->addView(m_sessionMpValue);
    backdrop->addView(playSummaryPill);

    backdrop->registerAction(
        "返回游戏",
        brls::BUTTON_B,
        [self, alive](brls::View*) {
            brls::sync([self, alive]() {
                if (alive->load()) {
                    self->dismissPauseOverlay(false, false);
                }
            });
            return true;
        },
        false,
        false,
        brls::SOUND_BACK);

    brls::Application::pushActivity(new TranslucentOverlayActivity(backdrop),
                                    brls::TransitionAnimation::NONE);
    brls::Application::giveFocus(resumeBtn);
    fetchSessionConsumeAsync();
}

void LevelUpStreamView::dismissPauseOverlay(bool requestKeyFrame, bool exitAfter, bool keepPaused) {
    if (!m_overlayOpen) {
        return;
    }
    m_overlayOpen = false;
    if (m_overlayAlive) {
        m_overlayAlive->store(false);
    }
    if (m_consumeCancel) {
        m_consumeCancel->store(true);
    }
    m_sessionTimeValue = nullptr;
    m_sessionHpValue = nullptr;
    m_sessionMpValue = nullptr;
    m_sessionDurationSynced = false;
    m_sessionShownTotalSec = -1;

    if (requestKeyFrame && !m_exiting) {
        m_orchestrator.requestKeyFrame();
        brls::Application::notify("已请求云端发送恢复关键帧");
    }

    if (exitAfter) {
        logInfo("[StreamView] dismissPauseOverlay: exitAfter=true");
        m_exiting = true;
        m_stopping->store(true);
        setBorealisInputsBlocked(false);
        std::shared_ptr<std::atomic<bool>> alive = m_alive;
        LevelUpStreamView* self = this;
        brls::Application::popActivity(brls::TransitionAnimation::NONE, [self, alive]() {
            brls::sync([self, alive]() {
                if (alive->load()) {
                    self->exitStream();
                }
            });
        });
        return;
    }

    brls::Application::popActivity(brls::TransitionAnimation::NONE);
    if (!m_exiting && !keepPaused) {
        m_orchestrator.setPausedForOverlay(false);
        if (m_uiPhase == SessionPhase::Streaming && m_windowFocused) {
            setBorealisInputsBlocked(true);
        }
    }
}

void LevelUpStreamView::fetchSessionConsumeAsync() {
    if (m_consumeCancel) {
        m_consumeCancel->store(true);
    }
    if (m_consumeThread.joinable()) {
        m_consumeThread.join();
    }
    const std::string tid = m_orchestrator.sessionTid();
    auto overlayAlive = m_overlayAlive;
    if (tid.empty()) {
        if (m_sessionTimeValue) m_sessionTimeValue->setText("--:--:--");
        if (m_sessionHpValue) m_sessionHpValue->setText("--");
        if (m_sessionMpValue) m_sessionMpValue->setText("--");
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_consumeCancel = cancel;
    auto alive = m_alive;
    const std::string deviceId = m_cfg.deviceId;
    const api::Credentials cred = m_cfg.cred;
    m_consumeThread = std::thread([this, alive, cancel, overlayAlive, tid, deviceId, cred]() {
        api::Client client(deviceId, cred);
        api::ConsumeDataInfo info;
        std::string err;
        const bool ok = client.getConsumeData(tid, info, &err, cancel.get(), 10L);
        if (!ok) {
            logWarn("[StreamView] consumeData failed: " + err);
        }
        brls::sync([this, alive, overlayAlive, cancel, ok, info]() {
            if (!alive->load() || !overlayAlive || !overlayAlive->load() || cancel->load()) {
                return;
            }
            if (!m_overlayOpen) {
                return;
            }
            if (m_sessionTimeValue) {
                m_sessionTimeValue->setText(ok ? formatHms(info.duration) : "--:--:--");
            }
            if (m_sessionHpValue) {
                m_sessionHpValue->setText(ok ? std::to_string(info.hpPower) : "--");
            }
            if (m_sessionMpValue) {
                m_sessionMpValue->setText(ok ? std::to_string(info.mpPower) : "--");
            }
            if (ok) {
                m_sessionBaseDurationSec = info.duration;
                m_sessionBaseAt = std::chrono::steady_clock::now();
                m_sessionDurationSynced = true;
                m_sessionShownTotalSec = info.duration;
            }
        });
    });
}

void LevelUpStreamView::updateSessionInfoTick() {
    if (!m_overlayOpen || !m_sessionDurationSynced || !m_sessionTimeValue) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const int64_t elapsed =
        std::chrono::duration_cast<std::chrono::seconds>(now - m_sessionBaseAt).count();
    const int64_t total = m_sessionBaseDurationSec + std::max<int64_t>(0, elapsed);
    if (total != m_sessionShownTotalSec) {
        m_sessionShownTotalSec = total;
        m_sessionTimeValue->setText(formatHms(total));
    }
}

void LevelUpStreamView::ensureLowBalanceNotice() {
    if (m_lowBalanceBox) {
        return;
    }
    const bool isDark = syncSystemDarkTheme();
    const LobbyPalette& pal = currentLobbyPalette(isDark);

    auto* box = new StyledSurfaceBox(brls::Axis::ROW);
    box->setPositionType(brls::PositionType::ABSOLUTE);
    box->setPositionLeft(16.0f);
    box->setPositionBottom(16.0f);
    box->setWidthPercentage(46.0f);
    box->setPadding(8.0f);
    box->setAlignItems(brls::AlignItems::CENTER);
    box->setSurfaceRadius(12.0f);
    box->setSurfaceColors(pal.modalBg, pal.hairline);
    box->setSurfaceBorderWidth(1.0f);
    box->setHideHighlight(true);
    box->setFocusable(false);

    auto* qrFrame = new StyledSurfaceBox(brls::Axis::COLUMN);
    qrFrame->setDimensions(100.0f, 100.0f);
    qrFrame->setPadding(6.0f);
    qrFrame->setJustifyContent(brls::JustifyContent::CENTER);
    qrFrame->setAlignItems(brls::AlignItems::CENTER);
    qrFrame->setSurfaceRadius(8.0f);
    qrFrame->setSurfaceColors(nvgRGB(255, 255, 255), nvgRGB(255, 255, 255));
    qrFrame->setSurfaceBorderWidth(0.0f);
    m_lowBalanceQr = new brls::Image();
    m_lowBalanceQr->setDimensions(88.0f, 88.0f);
    m_lowBalanceQr->setScalingType(brls::ImageScalingType::FIT);
    qrFrame->addView(m_lowBalanceQr);
    box->addView(qrFrame);

    auto* infoCol = new brls::Box(brls::Axis::COLUMN);
    infoCol->setGrow(1.0f);
    infoCol->setMarginLeft(10.0f);
    infoCol->setAlignItems(brls::AlignItems::STRETCH);

    auto* title = new brls::Label();
    title->setText("续费通知");
    title->setFontSize(15.0f);
    title->setTextColor(pal.inkPrimary);
    infoCol->addView(title);

    auto* remainRow = new brls::Box(brls::Axis::ROW);
    remainRow->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
    remainRow->setAlignItems(brls::AlignItems::CENTER);
    remainRow->setMarginTop(4.0f);
    auto* remainTitle = new brls::Label();
    remainTitle->setText("剩余时长");
    remainTitle->setFontSize(13.0f);
    remainTitle->setTextColor(pal.inkSecondary);
    remainRow->addView(remainTitle);
    m_lowBalanceRemainLabel = new brls::Label();
    m_lowBalanceRemainLabel->setText("00:00:00");
    m_lowBalanceRemainLabel->setFontSize(13.0f);
    m_lowBalanceRemainLabel->setTextColor(pal.inkPrimary);
    remainRow->addView(m_lowBalanceRemainLabel);
    infoCol->addView(remainRow);

    auto* hint = new brls::Label();
    hint->setText("长按 B 取消显示");
    hint->setFontSize(11.0f);
    hint->setTextColor(pal.inkTertiary);
    hint->setMarginTop(4.0f);
    infoCol->addView(hint);
    box->addView(infoCol);

    box->setVisibility(brls::Visibility::GONE);
    addView(box);
    m_lowBalanceBox = box;
}

void LevelUpStreamView::showLowBalanceNotice(int64_t remainSeconds) {
    if (remainSeconds <= 0 || m_exiting || m_renewalDialogOpen || m_errorDialogOpen) {
        return;
    }
    ensureLowBalanceNotice();
    if (!m_lowBalanceBox) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    m_lowBalanceTotalSec = remainSeconds;
    m_lowBalanceShownSec = remainSeconds;
    m_lowBalanceShownAt = now;
    const int64_t visibleSeconds = std::min<int64_t>(60, remainSeconds);
    m_lowBalanceHideAt = now + std::chrono::seconds(visibleSeconds);
    m_lowBalanceBPressActive = false;
    if (m_lowBalanceRemainLabel) {
        m_lowBalanceRemainLabel->setText(formatHms(remainSeconds));
    }
    m_lowBalanceBox->setVisibility(brls::Visibility::VISIBLE);
    startRechargeQrFetch(m_lowBalanceQr, nullptr);
}

void LevelUpStreamView::hideLowBalanceNotice() {
    if (m_lowBalanceBox) {
        m_lowBalanceBox->setVisibility(brls::Visibility::GONE);
    }
    m_lowBalanceTotalSec = 0;
    m_lowBalanceShownSec = -1;
    m_lowBalanceShownAt = {};
    m_lowBalanceHideAt = {};
    m_lowBalanceBPressActive = false;
}

void LevelUpStreamView::updateLowBalanceNotice() {
    if (!m_lowBalanceBox || m_lowBalanceBox->getVisibility() != brls::Visibility::VISIBLE) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= m_lowBalanceHideAt) {
        hideLowBalanceNotice();
        return;
    }
    const int64_t elapsed =
        std::chrono::duration_cast<std::chrono::seconds>(now - m_lowBalanceShownAt).count();
    const int64_t remaining = std::max<int64_t>(0, m_lowBalanceTotalSec - elapsed);
    if (m_lowBalanceRemainLabel && remaining != m_lowBalanceShownSec) {
        m_lowBalanceShownSec = remaining;
        m_lowBalanceRemainLabel->setText(formatHms(remaining));
    }
    if (!m_overlayOpen && !m_errorDialogOpen && !m_renewalDialogOpen && m_windowFocused) {
        const bool bDown = brls::Application::getControllerState().buttons[brls::BUTTON_B];
        if (bDown) {
            if (!m_lowBalanceBPressActive) {
                m_lowBalanceBPressActive = true;
                m_lowBalanceBPressStart = now;
            } else if (now - m_lowBalanceBPressStart >= std::chrono::seconds(1)) {
                hideLowBalanceNotice();
            }
        } else {
            m_lowBalanceBPressActive = false;
        }
    } else {
        m_lowBalanceBPressActive = false;
    }
}

void LevelUpStreamView::startRechargeQrFetch(brls::Image* target,
                                             std::shared_ptr<std::atomic<bool>> targetAlive) {
    if (!target) {
        return;
    }
    if (m_rechargeQrCancel) {
        m_rechargeQrCancel->store(true);
    }
    if (m_rechargeQrThread.joinable()) {
        m_rechargeQrThread.join();
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_rechargeQrCancel = cancel;
    auto alive = m_alive;
    const std::string deviceId = m_cfg.deviceId;
    const api::Credentials cred = m_cfg.cred;
    m_rechargeQrThread =
        std::thread([this, alive, cancel, target, targetAlive, deviceId, cred]() {
            api::Client client(deviceId, cred);
            api::RechargeQRCodeResult qr;
            std::string err;
            bool ok = client.getRechargeQRCode(qr, &err, cancel.get(), 10L);
            std::vector<uint8_t> rgba;
            int w = 0;
            int h = 0;
            if (ok) {
                std::vector<uint8_t> bytes = base64Decode(qr.buffer);
                ok = !bytes.empty() &&
                     decodeDownscaleToRgba(bytes.data(), bytes.size(), 240, 240, rgba, w, h);
                if (!ok && err.empty()) {
                    err = "二维码解码失败";
                }
            }
            if (!ok) {
                logWarn("[StreamView] rechargeQRCode failed: " + err);
            }
            brls::sync([alive, targetAlive, target, ok, w, h,
                        rgba = std::move(rgba)]() {
                if (!alive->load() || (targetAlive && !targetAlive->load())) {
                    return;
                }
                if (ok) {
                    applyRgbaTexture(target, rgba, w, h);
                }
            });
        });
}

void LevelUpStreamView::handleBalanceDepleted() {
    if (m_renewalDialogOpen || m_exiting) {
        return;
    }
    hideLowBalanceNotice();
    setBorealisInputsBlocked(false);
    m_stopping->store(true);
    try {
        m_orchestrator.stop();
    } catch (const std::exception& e) {
        logWarn(std::string("[StreamView] balance depleted stop threw: ") + e.what());
    } catch (...) {
        logWarn("[StreamView] balance depleted stop threw (unknown)");
    }
    showRenewalNoticeDialog();
}

void LevelUpStreamView::showRenewalNoticeDialog() {
    if (m_renewalDialogOpen || m_exiting) {
        return;
    }
    if (m_overlayOpen) {
        // 暂停菜单本身是一个 Activity，必须先收起，否则关闭续费弹窗后 exitStream 会只弹掉暂停菜单。
        dismissPauseOverlay(false, false, /*keepPaused=*/true);
    }
    hideLowBalanceNotice();
    m_renewalDialogOpen = true;
    m_orchestrator.setPausedForOverlay(true);
    setBorealisInputsBlocked(false);

    const bool isDark = syncSystemDarkTheme();
    const LobbyPalette& pal = currentLobbyPalette(isDark);

    auto* backdrop = new brls::Box(brls::Axis::COLUMN);
    backdrop->setJustifyContent(brls::JustifyContent::CENTER);
    backdrop->setAlignItems(brls::AlignItems::CENTER);
    backdrop->setBackgroundColor(pal.modalBackdrop);

    auto* panel = new StyledSurfaceBox(brls::Axis::COLUMN);
    panel->setWidth(std::min(520.0f, std::max(340.0f, brls::Application::contentWidth - 48.0f)));
    panel->setPadding(24.0f, 26.0f, 20.0f, 26.0f);
    panel->setSurfaceRadius(20.0f);
    panel->setSurfaceColors(pal.modalBg, pal.modalBorder);
    panel->setSurfaceBorderWidth(1.0f);
    panel->setSurfaceShadow(
        true, pal.modalShadowInner, nvgRGBA(0, 0, 0, 0), 12.0f, 30.0f, 2.0f);
    panel->setAlignItems(brls::AlignItems::CENTER);

    auto* title = new brls::Label();
    title->setText("续费通知");
    title->setFontSize(22.0f);
    title->setTextColor(pal.inkPrimary);
    title->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    title->setMarginBottom(14.0f);
    panel->addView(title);

    auto* qrFrame = new StyledSurfaceBox(brls::Axis::COLUMN);
    qrFrame->setDimensions(228.0f, 228.0f);
    qrFrame->setPadding(8.0f);
    qrFrame->setJustifyContent(brls::JustifyContent::CENTER);
    qrFrame->setAlignItems(brls::AlignItems::CENTER);
    qrFrame->setSurfaceRadius(14.0f);
    qrFrame->setSurfaceColors(nvgRGB(255, 255, 255), pal.hairline);
    qrFrame->setSurfaceBorderWidth(1.0f);
    qrFrame->setMarginBottom(10.0f);

    auto* qrImg = new brls::Image();
    qrImg->setDimensions(212.0f, 212.0f);
    qrImg->setScalingType(brls::ImageScalingType::FIT);
    qrFrame->addView(qrImg);
    panel->addView(qrFrame);

    auto* desc = new brls::Label();
    desc->setText("您的时长点数已用完，为避免影响您的正常使用，请及时充值");
    desc->setFontSize(15.0f);
    desc->setSingleLine(false);
    desc->setTextColor(pal.inkSecondary);
    desc->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    desc->setMarginBottom(18.0f);
    panel->addView(desc);

    LevelUpStreamView* self = this;
    std::shared_ptr<std::atomic<bool>> alive = m_alive;
    auto closed = std::make_shared<std::atomic<bool>>(false);
    auto dialogAlive = std::make_shared<std::atomic<bool>>(true);

    auto closeDialog = [self, alive, closed, dialogAlive]() {
        if (closed->exchange(true)) {
            return;
        }
        dialogAlive->store(false);
        if (!alive->load()) {
            return;
        }
        brls::Application::popActivity(brls::TransitionAnimation::NONE, [self, alive]() {
            brls::sync([self, alive]() {
                if (!alive->load()) {
                    return;
                }
                self->m_renewalDialogOpen = false;
                self->exitStream();
            });
        });
    };

    auto* exitBtn = new ApplePillButton("退出游戏", AppleButtonTone::Primary, pal, 46.0f, 13.0f);
    exitBtn->setMinWidth(200.0f);
    exitBtn->registerClickAction([closeDialog](brls::View*) {
        closeDialog();
        return true;
    });
    panel->addView(exitBtn);

    backdrop->addView(panel);

    // 官方 2.0.3 同款左下角游玩时长/消耗胶囊（从菜单移出，固定显示在左下角）
    const NVGcolor limeAccent = nvgRGB(204, 255, 0); // @color/color_ccff00
    const NVGcolor pillWhite = nvgRGB(255, 255, 255);
    auto* playSummaryPill = new StyledSurfaceBox(brls::Axis::ROW);
    playSummaryPill->setPositionType(brls::PositionType::ABSOLUTE);
    playSummaryPill->setPositionLeft(24.0f);
    playSummaryPill->setPositionBottom(16.0f);
    playSummaryPill->setHeight(34.0f);
    playSummaryPill->setPadding(0.0f, 14.0f, 0.0f, 14.0f);
    playSummaryPill->setAlignItems(brls::AlignItems::CENTER);
    playSummaryPill->setSurfaceRadius(17.0f);
    playSummaryPill->setSurfaceColors(nvgRGBA(53, 53, 53, 232), nvgRGBA(255, 255, 255, 41));
    playSummaryPill->setSurfaceBorderWidth(1.0f);
    playSummaryPill->setHideHighlight(true);
    playSummaryPill->setFocusable(false);

    auto* timerIcon = new VectorIconView(VectorIconKind::Timer, 16.0f, limeAccent);
    timerIcon->setMarginRight(8.0f);
    playSummaryPill->addView(timerIcon);

    auto makePillLabel = [](const std::string& text, NVGcolor color, float marginRight = 0.0f) {
        auto* lbl = new brls::Label();
        lbl->setText(text);
        lbl->setFontSize(13.0f);
        lbl->setSingleLine(true);
        lbl->setTextColor(color);
        if (marginRight > 0.0f) {
            lbl->setMarginRight(marginRight);
        }
        return lbl;
    };

    playSummaryPill->addView(makePillLabel("游玩时长", pillWhite, 6.0f));
    m_sessionTimeValue = makePillLabel("--:--:--", pillWhite, 16.0f);
    playSummaryPill->addView(m_sessionTimeValue);
    playSummaryPill->addView(makePillLabel("游玩消耗", pillWhite, 6.0f));
    playSummaryPill->addView(makePillLabel("HP", limeAccent, 4.0f));
    m_sessionHpValue = makePillLabel("--", pillWhite, 10.0f);
    playSummaryPill->addView(m_sessionHpValue);
    playSummaryPill->addView(makePillLabel("MP", limeAccent, 4.0f));
    m_sessionMpValue = makePillLabel("--", pillWhite, 0.0f);
    playSummaryPill->addView(m_sessionMpValue);
    backdrop->addView(playSummaryPill);

    backdrop->registerAction(
        "返回",
        brls::BUTTON_B,
        [](brls::View*) { return true; },
        false,
        false,
        brls::SOUND_NONE);

    brls::Application::pushActivity(new TranslucentOverlayActivity(backdrop),
                                    brls::TransitionAnimation::NONE);
    brls::Application::giveFocus(exitBtn);
    startRechargeQrFetch(qrImg, dialogAlive);
    brls::delay(60000, [closeDialog]() { closeDialog(); });
}

void LevelUpStreamView::showFailureDialog(const std::string& stageText, const std::string& errText) {
    if (m_errorDialogOpen || m_exiting) {
        return;
    }
    m_errorDialogOpen = true;
    m_orchestrator.setPausedForOverlay(true);
    setBorealisInputsBlocked(false);

    std::string msg = stageText;
    if (!errText.empty()) {
        msg += "\n" + errText;
    }
    const FailureAdvice advice = classifyFailureAdvice(stageText, errText);

    const bool isDark = syncSystemDarkTheme();
    const LobbyPalette& pal = currentLobbyPalette(isDark);

    auto* backdrop = new brls::Box(brls::Axis::COLUMN);
    backdrop->setJustifyContent(brls::JustifyContent::CENTER);
    backdrop->setAlignItems(brls::AlignItems::CENTER);
    backdrop->setBackgroundColor(pal.modalBackdrop);

    const float cw =
        brls::Application::contentWidth > 0.0f ? brls::Application::contentWidth : 1280.0f;
    const float ch =
        brls::Application::contentHeight > 0.0f ? brls::Application::contentHeight : 720.0f;
    auto* panel = new StyledSurfaceBox(brls::Axis::COLUMN);
    panel->setWidth(std::min(640.0f, cw * 0.94f));
    panel->setHeight(std::min(600.0f, ch * 0.92f));
    panel->setPadding(20.0f, 26.0f, 20.0f, 26.0f);
    panel->setSurfaceRadius(20.0f);
    panel->setSurfaceColors(pal.modalBg, pal.modalBorder);
    panel->setSurfaceBorderWidth(1.0f);
    panel->setSurfaceShadow(true, pal.modalShadowInner, nvgRGBA(0, 0, 0, 0), 10.0f, 28.0f, 2.0f);
    panel->setAlignItems(brls::AlignItems::STRETCH);

    auto* title = new brls::Label();
    title->setText("云游戏连接异常");
    title->setFontSize(22.0f);
    title->setTextColor(pal.dangerText);
    title->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    title->setMarginBottom(12.0f);
    panel->addView(title);

    auto* scroll = new AppleScrollingFrame(isDark);
    scroll->setGrow(1.0f);
    scroll->setShrink(1.0f);
    scroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setHeight(brls::View::AUTO);
    content->setPadding(2.0f, 8.0f, 4.0f, 4.0f);
    content->setAlignItems(brls::AlignItems::STRETCH);

    auto addInfoCard = [&](const char* cardTitle,
                           const std::string& bodyText,
                           float fontSize,
                           NVGcolor bodyColor,
                           bool isLast) {
        auto* card = new StyledSurfaceBox(brls::Axis::COLUMN);
        card->setPadding(10.0f, 14.0f, 10.0f, 14.0f);
        card->setMarginBottom(isLast ? 0.0f : 10.0f);
        card->setAlignItems(brls::AlignItems::STRETCH);
        card->setSurfaceRadius(12.0f);
        card->setSurfaceColors(pal.modalSurface, pal.hairline, pal.cardBorderFocused);
        card->setFocusBackgroundColor(isDark ? nvgRGB(54, 58, 69) : nvgRGB(255, 255, 255));
        card->setSurfaceBorderWidth(1.0f);
        card->setFocusable(true);
        card->setHideHighlight(true);
        card->setFocusElevation(true, 0.0f, 1.0f, 1.2f, nvgRGBA(0, 0, 0, 0));

        auto* headLbl = new brls::Label();
        headLbl->setText(cardTitle);
        headLbl->setFontSize(14.0f);
        headLbl->setTextColor(pal.accentText);
        headLbl->setMarginBottom(4.0f);
        card->addView(headLbl);

        auto* bodyLbl = new brls::Label();
        bodyLbl->setText(bodyText);
        bodyLbl->setFontSize(fontSize);
        bodyLbl->setSingleLine(false);
        bodyLbl->setTextColor(bodyColor);
        card->addView(bodyLbl);

        content->addView(card);
    };

    addInfoCard("错误信息", msg, 14.5f, pal.inkSecondary, false);
    addInfoCard("可能原因", advice.cause, 14.5f, pal.inkSecondary, false);
    addInfoCard("解决方法", advice.solution, 14.5f, pal.inkPrimary, true);

    scroll->setContentView(content);
    panel->addView(scroll);

    LevelUpStreamView* self = this;
    std::shared_ptr<std::atomic<bool>> alive = m_alive;
    auto closed = std::make_shared<std::atomic<bool>>(false);

    auto closeFailureOverlay = [closed](std::function<void()> after) {
        if (!closed->exchange(true)) {
            brls::Application::popActivity(brls::TransitionAnimation::NONE, [fn = std::move(after)]() {
                brls::sync([fn2 = std::move(fn)]() {
                    if (fn2) fn2();
                });
            });
        }
    };

    auto* retryBtn = new ApplePillButton("重试", AppleButtonTone::Primary, pal, 46.0f, 13.0f);
    retryBtn->setMarginTop(14.0f);
    retryBtn->setMarginBottom(8.0f);
    retryBtn->registerClickAction([self, alive, closeFailureOverlay](brls::View*) {
        closeFailureOverlay([self, alive]() {
            if (!alive->load() || self->m_exiting) {
                return;
            }
            self->m_errorDialogOpen = false;
            self->startSession();
        });
        return true;
    });
    panel->addView(retryBtn);

    auto* backBtn = new ApplePillButton("返回大厅", AppleButtonTone::Secondary, pal, 46.0f, 13.0f);
    backBtn->registerClickAction([self, alive, closeFailureOverlay](brls::View*) {
        self->m_exiting = true;
        self->m_stopping->store(true);
        closeFailureOverlay([self, alive]() {
            if (!alive->load()) {
                return;
            }
            self->m_errorDialogOpen = false;
            self->exitStream();
        });
        return true;
    });
    panel->addView(backBtn);

    backdrop->addView(panel);

    // 官方 2.0.3 同款左下角游玩时长/消耗胶囊（从菜单移出，固定显示在左下角）
    const NVGcolor limeAccent = nvgRGB(204, 255, 0); // @color/color_ccff00
    const NVGcolor pillWhite = nvgRGB(255, 255, 255);
    auto* playSummaryPill = new StyledSurfaceBox(brls::Axis::ROW);
    playSummaryPill->setPositionType(brls::PositionType::ABSOLUTE);
    playSummaryPill->setPositionLeft(24.0f);
    playSummaryPill->setPositionBottom(16.0f);
    playSummaryPill->setHeight(34.0f);
    playSummaryPill->setPadding(0.0f, 14.0f, 0.0f, 14.0f);
    playSummaryPill->setAlignItems(brls::AlignItems::CENTER);
    playSummaryPill->setSurfaceRadius(17.0f);
    playSummaryPill->setSurfaceColors(nvgRGBA(53, 53, 53, 232), nvgRGBA(255, 255, 255, 41));
    playSummaryPill->setSurfaceBorderWidth(1.0f);
    playSummaryPill->setHideHighlight(true);
    playSummaryPill->setFocusable(false);

    auto* timerIcon = new VectorIconView(VectorIconKind::Timer, 16.0f, limeAccent);
    timerIcon->setMarginRight(8.0f);
    playSummaryPill->addView(timerIcon);

    auto makePillLabel = [](const std::string& text, NVGcolor color, float marginRight = 0.0f) {
        auto* lbl = new brls::Label();
        lbl->setText(text);
        lbl->setFontSize(13.0f);
        lbl->setSingleLine(true);
        lbl->setTextColor(color);
        if (marginRight > 0.0f) {
            lbl->setMarginRight(marginRight);
        }
        return lbl;
    };

    playSummaryPill->addView(makePillLabel("游玩时长", pillWhite, 6.0f));
    m_sessionTimeValue = makePillLabel("--:--:--", pillWhite, 16.0f);
    playSummaryPill->addView(m_sessionTimeValue);
    playSummaryPill->addView(makePillLabel("游玩消耗", pillWhite, 6.0f));
    playSummaryPill->addView(makePillLabel("HP", limeAccent, 4.0f));
    m_sessionHpValue = makePillLabel("--", pillWhite, 10.0f);
    playSummaryPill->addView(m_sessionHpValue);
    playSummaryPill->addView(makePillLabel("MP", limeAccent, 4.0f));
    m_sessionMpValue = makePillLabel("--", pillWhite, 0.0f);
    playSummaryPill->addView(m_sessionMpValue);
    backdrop->addView(playSummaryPill);

    backdrop->registerAction(
        "返回大厅",
        brls::BUTTON_B,
        [self, alive, closeFailureOverlay](brls::View*) {
            self->m_exiting = true;
            self->m_stopping->store(true);
            closeFailureOverlay([self, alive]() {
                if (!alive->load()) {
                    return;
                }
                self->m_errorDialogOpen = false;
                self->exitStream();
            });
            return true;
        },
        false,
        false,
        brls::SOUND_BACK);

    brls::Application::pushActivity(new TranslucentOverlayActivity(backdrop),
                                    brls::TransitionAnimation::NONE);
    brls::Application::giveFocus(retryBtn);
}

void LevelUpStreamView::exitStream() {
    if (m_popRequested) {
        return;
    }
    logInfo("[StreamView] exitStream: stopping orchestrator");
    m_popRequested = true;
    m_exiting = true;
    if (m_virtualKeyboard.isOpen()) {
        m_virtualKeyboard.close();
    }
    m_stopping->store(true);
    setBorealisInputsBlocked(false);

    try {
        m_orchestrator.stop();
    } catch (const std::exception& e) {
        logWarn(std::string("[StreamView] exitStream: stop threw: ") + e.what());
    } catch (...) {
        logWarn("[StreamView] exitStream: stop threw (unknown)");
    }
    logInfo("[StreamView] exitStream: orchestrator stopped, releasing renderer");

#if (defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)) || defined(USE_D3D11_RENDERER) || defined(USE_GL_RENDERER)
    if (m_renderer) {
        m_renderer->invalidateHardwareResources();
        m_renderer.reset();
    }
    AVFrameHolder::instance().cleanup();
#endif

    logInfo("[StreamView] exitStream: popping StreamActivity");
#ifndef __SWITCH__
    brls::Application::setActiveEvent(false);
#endif
    levelup::setBackgroundSuspendAllowed(true);
    brls::Application::popActivity(brls::TransitionAnimation::NONE);
}

} // namespace levelup::ui
