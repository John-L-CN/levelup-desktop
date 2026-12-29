#pragma once

#include "levelup/api_client.hpp"
#include "levelup/audio_player.hpp"
#include "levelup/rtc_session.hpp"
#include "levelup/rumble_switch.hpp"
#include "levelup/switch_input_bridge.hpp"
#include "levelup/video_pipeline.hpp"
#include "levelup/ytcx_client.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace levelup {

struct SessionLaunchConfig {
    std::string deviceId;
    api::Credentials cred;
    std::string gameId;
    std::string gameName;
    int width = 1280;
    int height = 720;
    /// 设备自身的显示尺寸（物理像素）。「按设备分辨率申请实例」时它才是设备真相，
    /// width/height 只是本次要申请的编码尺寸（可能是用户手动选的 720p/1080p）。
    /// 0 表示未知，报文里回落到 width/height。
    int displayWidth = 0;
    int displayHeight = 0;
    int maxFps = 60;
    int videoLevel = 3;
    int billingTier = 0;
    bool vqFirst = true;
    bool lowLatencyMode = true;
    bool rumbleEnabled = true;
    int rumbleStrengthPercent = 100;
    bool invertStickY = false;
    bool swapAbXy = false;
    int audioVolumePercent = 100;
    input::TouchMouseMode touchMouseMode = input::TouchMouseMode::Click;
    input::GyroMode gyroMode = input::GyroMode::Off;
    input::GyroTarget gyroTarget = input::GyroTarget::RightStick;
    int gyroSensitivityPercent = 100;
    int gyroAntiDeadzonePercent = 40;
    bool gyroInvertX = false;
    bool gyroInvertY = false;
    bool dualPadAuto = true;
};

enum class SessionPhase {
    Idle,
    WaitingNetwork,
    StoppingPrevious,
    StartingGame,
    ApplyingUnion,
    WaitingBE,
    LaunchingEdge,
    ConnectingWebRTC,
    WaitingFirstFrame,
    Streaming,
    Failed,
    Stopped,
};

struct SessionStatsSnapshot {
    SessionPhase phase = SessionPhase::Idle;
    std::string stageText;
    std::string errorText;
    bool firstFrameDecoded = false;
    bool controlReady = false;
    bool rumbleActive = false;
    uint16_t vpadId = 1;
    uint16_t vpadId2 = 0;
    bool player2Connected = false;
    bool player2Denied = false;
    int maxVpadNum = 0;
    video::PipelineStatsSnapshot video{};
    net::RtcStatsSnapshot rtc{};
    input::InputPerfSnapshot inputPerf{};
    uint64_t audioDecoded = 0;
    uint64_t audioDropped = 0;
    uint64_t audioConcealed = 0;
    int audioLatencyMs = 0;
};

class SessionOrchestrator {
  public:
    using PhaseCallback = std::function<void(SessionPhase phase, const std::string& text)>;
    using OverlayComboCallback = std::function<void()>;
    using ChargeCallback = std::function<void(const ytcx::GameChargeNotify& notify)>;
    // union 选址学到的持久化信息（LP uuid / 游戏 pkgName），由上层写入 config.json
    using LearnedUnionCallback = std::function<void(const std::string& lpUuid, int64_t pkgName)>;

    SessionOrchestrator() = default;
    ~SessionOrchestrator();

    SessionOrchestrator(const SessionOrchestrator&) = delete;
    SessionOrchestrator& operator=(const SessionOrchestrator&) = delete;

    void setPhaseCallback(PhaseCallback cb);
    void setOverlayComboCallback(OverlayComboCallback cb);
    void setLearnedUnionCallback(LearnedUnionCallback cb);
    void setChargeCallback(ChargeCallback cb);
    void setBeforeVideoCodecCloseCallback(video::VideoPipeline::BeforeCodecCloseCallback cb);

    void start(const SessionLaunchConfig& cfg);
    void stop();

    void requestKeyFrame();
    void setPausedForOverlay(bool paused);
    void setBackgroundPowerSave(bool enabled);
    void setLowLatencyMode(bool enabled);
    void setRumbleEnabled(bool enabled);
    void setRumbleStrengthPercent(int percent);
    void setInvertStickY(bool invert);
    void setSwapAbXy(bool swap);
    void setAudioVolumePercent(int percent);
    void setTouchMouseMode(input::TouchMouseMode mode);
    void setGyroMode(input::GyroMode mode);
    void setGyroTarget(input::GyroTarget target);
    void setGyroSensitivityPercent(int percent);
    void setGyroAntiDeadzonePercent(int percent);
    void setGyroInvertX(bool invert);
    void setGyroInvertY(bool invert);
    void setDualPadAuto(bool enabled);
    void setOverlayButtonRects(bool visible, input::TouchHitRect leftBtn, input::TouchHitRect rightBtn);
    void processExternalTouches(const input::TouchPoint* touches,
                                size_t count,
                                uint32_t viewW,
                                uint32_t viewH,
                                float videoX = 0.0f,
                                float videoY = 0.0f,
                                float videoW = 0.0f,
                                float videoH = 0.0f);
    void resetExternalTouches();
    bool sendTextInput(std::string_view utf8Text);
    bool sendMouseMoveRelative(int16_t dx, int16_t dy);
    bool sendMouseMoveAbsolute(uint16_t x, uint16_t y);
    bool sendMouseButton(uint8_t button, bool down);
    bool sendMouseScroll(int dir);
    bool sendKeyEvent(uint16_t vk, bool down, uint8_t mod = 0);
    bool sendKeyboardKey(uint16_t vk, bool down, uint8_t mod = 0);
    bool setVideoLevel(int level);

    SessionStatsSnapshot stats() const;
    bool hasFirstFrameDecoded() const { return m_firstFrame.load(std::memory_order_relaxed); }
    /// 当前 startGame 返回的 tid（`v1/app/game/consumeData` 查询本次消耗需要）。
    std::string sessionTid() const;
    bool isRunning() const { return m_active.load(); }

  private:
    void setPhase(SessionPhase phase, const std::string& text, const std::string& err = {});
    void runLifecycle(SessionLaunchConfig cfg);

    mutable std::mutex m_stateMu;
    std::condition_variable m_stopCv;
    SessionPhase m_phase = SessionPhase::Idle;
    std::string m_stageText = "准备就绪";
    std::string m_errorText;

    std::mutex m_cbMu;
    PhaseCallback m_phaseCb;
    OverlayComboCallback m_overlayCb;
    LearnedUnionCallback m_learnedUnionCb;
    ChargeCallback m_chargeCb;

    mutable std::mutex m_tidMu;
    std::string m_tid;

    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_gameStarted{false};
    std::atomic<bool> m_firstFrame{false};
    std::atomic<int32_t> m_vpadId{1};
    std::atomic<bool> m_allocatedVPad{false};
    std::atomic<int32_t> m_dpadId1{0};
    std::atomic<bool> m_vpad1FromLs{false};
    std::atomic<int32_t> m_vpadId2{0};
    std::atomic<bool> m_allocatedVPad2{false};
    std::atomic<int32_t> m_dpadId2{0};
    std::atomic<bool> m_vpad2FromLs{false};
    std::atomic<bool> m_vpad2Denied{false};
    std::atomic<int> m_vpadCapability{0};
    std::atomic<int> m_maxVpadNum{0};
    std::atomic<int64_t> m_pkgName{0};
    std::atomic<int> m_desiredVideoLevel{3};

    std::thread m_workerThread;
    std::thread m_vpadAllocThread;
    std::thread m_dialThread;

    // union flow 记账：退出时用于 /v3/union/release（官方会显式释放 flow）
    std::mutex m_unionMu;
    std::string m_deviceId;
    std::string m_flowId;
    std::string m_lpUuid;
    std::string m_currentDialWsUrl;
    std::string m_clientIp;
    int64_t m_unionPkg = 0;
    int m_areaType = 0;
    int m_areaIdc = 0;
    int m_stickyAreaType = 0;
    std::atomic<int64_t> m_applyOkMs{0};
    std::atomic<int64_t> m_firstFrameMs{-1};

    // Edge /addVPad2 / /removeVPad2 会话信息
    std::mutex m_edgeMu;
    std::string m_edgeIp;
    int m_edgeBasePort = 0;
    std::string m_edgeFlowId;
    std::string m_cSessionId;

    // Owned streaming components
    std::shared_ptr<api::Client> m_api;
    std::unique_ptr<ytcx::BEClient> m_be;
    std::unique_ptr<net::RtcSession> m_rtc;
    video::VideoPipeline m_video;
    audio::AudioPlayer m_audio;
    input::RumbleSwitch m_rumble;
    input::SwitchInputBridge m_input;

    mutable std::mutex m_compMu;
    std::string m_gameId;
};

} // namespace levelup
