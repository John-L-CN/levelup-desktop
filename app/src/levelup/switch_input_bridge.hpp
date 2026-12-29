#pragma once

#include "levelup/input_packet.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace levelup::input {

// Pure Switch HID -> GamepadState mapper (host-testable; Nintendo ABXY or Xbox layout swap)
GamepadState mapSwitchHidToGamepad(uint64_t buttons,
                                   int32_t lx,
                                   int32_t ly,
                                   int32_t rx,
                                   int32_t ry,
                                   bool invertStickY = false,
                                   bool swapAbXy = false);

struct DualPadRouting {
    bool p1HasHandheld = false;
    int p1WirelessSlot = -1; // 0..3 -> HidNpadIdType_No1..No4
    int p2WirelessSlot = -1; // 0..3 -> HidNpadIdType_No1..No4 (active P2 input source)
    bool p2HardwarePresent = false; // true when a 2nd controller exists and dualPadAuto is enabled

    bool p1Connected() const { return p1HasHandheld || p1WirelessSlot >= 0; }
    bool p2Connected() const { return p2WirelessSlot >= 0; }
    bool operator==(const DualPadRouting&) const = default;
};

/// Resolve how Switch Handheld + No1..No4 slots map to 1P and 2P.
/// - When dualPadAuto is false: 1P merges Handheld + first wireless pad; 2P is disabled.
/// - When 2+ wireless pads are connected: 1P gets Handheld + wireless[0], 2P gets wireless[1].
/// - When Handheld + 1 wireless pad are connected:
///   reports p2HardwarePresent = true; once p2VPadReady is true, 1P gets Handheld and 2P gets wireless[0].
///   Before p2VPadReady (or if server only allows 1 vPad), Handheld + wireless[0] stay merged as 1P.
DualPadRouting resolveDualPadRouting(bool handheldActive,
                                     const bool wirelessConnected[4],
                                     bool dualPadAuto,
                                     bool p2VPadReady);

// Helper bit constants matching libnx HidNpadButton bits for cross-platform testing
namespace nxhid {
constexpr uint64_t kA = 1ULL << 0;
constexpr uint64_t kB = 1ULL << 1;
constexpr uint64_t kX = 1ULL << 2;
constexpr uint64_t kY = 1ULL << 3;
constexpr uint64_t kStickL = 1ULL << 4;
constexpr uint64_t kStickR = 1ULL << 5;
constexpr uint64_t kL = 1ULL << 6;
constexpr uint64_t kR = 1ULL << 7;
constexpr uint64_t kZL = 1ULL << 8;
constexpr uint64_t kZR = 1ULL << 9;
constexpr uint64_t kPlus = 1ULL << 10;
constexpr uint64_t kMinus = 1ULL << 11;
constexpr uint64_t kLeft = 1ULL << 12;
constexpr uint64_t kUp = 1ULL << 13;
constexpr uint64_t kRight = 1ULL << 14;
constexpr uint64_t kDown = 1ULL << 15;
} // namespace nxhid

enum class TouchMouseMode : uint8_t {
    Click = 0,
    Trackpad = 1,
    Locked = 2,
};

enum class GyroMode : uint8_t {
    Off = 0,
    OnZL = 1,
    Always = 2,
};

enum class GyroTarget : uint8_t {
    RightStick = 0,
    RelativeMouse = 1,
    LeftStick = 2,
    FlightStick = 3, // Roll+Pitch -> LeftStick, Yaw left/right -> LB/RB
};

struct GyroSample {
    float wx = 0.0f; // angular velocity X (turns/s)
    float wy = 0.0f;
    float wz = 0.0f;
    float ax = 0.0f; // acceleration X (G)
    float ay = 0.0f;
    float az = 0.0f;
};

struct GyroAimOutput {
    int32_t stickDx = 0;
    int32_t stickDy = 0;
    float stickNormX = 0.0f; // pre-anti-deadzone normalized stick vector [-1, 1]
    float stickNormY = 0.0f;
    int16_t mouseDx = 0;
    int16_t mouseDy = 0;
    bool rudderLeft = false;  // FlightStick yaw left -> LB
    bool rudderRight = false; // FlightStick yaw right -> RB
};

/// Official 2.0.3 / DS4Windows-style One-Euro adaptive gyro smoother with reversal reset.
class GyroSmoothing {
  public:
    static constexpr float kMinHz = 8.0f;
    static constexpr float kDerivativeHz = 4.0f;
    static constexpr float kBeta = 6.0f;

    void reset();
    void update(float dtSec, float inputX, float inputY);

    float x() const { return m_x; }
    float y() const { return m_y; }

  private:
    bool m_initialized = false;
    float m_rawX = 0.0f;
    float m_rawY = 0.0f;
    float m_derivativeX = 0.0f;
    float m_derivativeY = 0.0f;
    float m_x = 0.0f;
    float m_y = 0.0f;
};

/// Official 2.0.3 / DS4Windows-style circular anti-deadzone right-stick + gyro mixer.
class RightStickMixer {
  public:
    static constexpr float kHalfAxisStep = 1.5259255e-5f; // 0.5 / 32767

    void mix(float stickX, float stickY, float gyroX, float gyroY, int antiDeadzonePercent);

    float x() const { return m_x; }
    float y() const { return m_y; }

  private:
    float m_x = 0.0f;
    float m_y = 0.0f;
};

/// Convert normalized [-1, 1] axis to int16_t matching GameControllerInput.toAxis().
int16_t normalizedAxisToInt16(float value);

/// Mix physical right stick (int16) with normalized gyro vector [-1, 1] and circular anti-deadzone.
void mixRightStickWithGyro(int16_t stickRx,
                           int16_t stickRy,
                           float gyroX,
                           float gyroY,
                           int antiDeadzonePercent,
                           int16_t& outRx,
                           int16_t& outRy);

/// Compute gyro aim delta for stick, relative mouse, or flight mode from Switch six-axis sample.
GyroAimOutput computeGyroAim(const GyroSample& sample,
                             GyroTarget target,
                             int sensitivityPercent,
                             bool invertY,
                             float dtSec,
                             float& mouseAccumX,
                             float& mouseAccumY,
                             int antiDeadzonePercent = 40,
                             bool invertX = false);

/// Stateful TotK-style World/Player Space gyro processor with gravity LPF,
/// stationary bias tracking, and official 2.0.3 DS4Windows-style stick smoothing.
class GyroAimProcessor {
  public:
    void resetAim();
    void resetAll();

    GyroAimOutput processSample(const GyroSample& sample,
                                bool active,
                                GyroTarget target,
                                int sensitivityPercent,
                                bool invertY,
                                float dtSec,
                                int antiDeadzonePercent = 40,
                                bool invertX = false);

    void debugState(float& upX,
                    float& upY,
                    float& upZ,
                    float& biasWx,
                    float& biasWy,
                    float& biasWz,
                    float& lastYawRight,
                    float& lastPitchUp) const;

  private:
    // Smoothed world-up vector in SDL frame (+X right, +Y out of screen/face, +Z toward player).
    bool m_hasGrav = false;
    float m_upX = 0.0f;
    float m_upY = 0.70710678f;
    float m_upZ = -0.70710678f;

    // Stationary gyroscope zero-bias estimator in Switch native frame (turns/s).
    float m_biasWx = 0.0f;
    float m_biasWy = 0.0f;
    float m_biasWz = 0.0f;
    bool m_hasPrevRaw = false;
    float m_prevWx = 0.0f;
    float m_prevWy = 0.0f;
    float m_prevWz = 0.0f;
    float m_stillAccumSec = 0.0f;

    // Fractional relative-mouse accumulators.
    float m_mouseAccumX = 0.0f;
    float m_mouseAccumY = 0.0f;

    // Adaptive velocity low-pass filter state (RelativeMouse mode).
    float m_filtYawRight = 0.0f;
    float m_filtPitchUp = 0.0f;

    // Official 2.0.3 One-Euro smoother (stick modes).
    GyroSmoothing m_stickSmoothing;

    // FlightStick rudder hysteresis state (-1 = LB, 0 = neutral, +1 = RB).
    int8_t m_rudderDir = 0;

    // Latest filtered angular rates for diagnostics.
    float m_lastYawRight = 0.0f;
    float m_lastPitchUp = 0.0f;
};

struct TouchPoint {
    uint32_t x = 0;
    uint32_t y = 0;
};

struct TouchHitRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    bool contains(float px, float py) const {
        return w > 0.0f && h > 0.0f && px >= x && px <= (x + w) && py >= y && py <= (y + h);
    }
};

class TouchMouseProcessor {
  public:
    using SendPacketFn = std::function<bool(const std::vector<uint8_t>& pkt)>;
    using NextSeqFn = std::function<uint32_t()>;

    void setMode(TouchMouseMode mode,
                 int64_t nowMs,
                 const SendPacketFn& sendFn,
                 const NextSeqFn& nextSeq);
    TouchMouseMode mode() const { return m_mode; }

    void setOverlayRects(bool visible, TouchHitRect leftBtn, TouchHitRect rightBtn);
    void setViewportSize(uint32_t width, uint32_t height);
    void setVideoRect(float x, float y, float w, float h);
    void reset(int64_t nowMs, const SendPacketFn& sendFn, const NextSeqFn& nextSeq);

    void process(const TouchPoint* touches,
                 size_t count,
                 int64_t nowMs,
                 const SendPacketFn& sendFn,
                 const NextSeqFn& nextSeq);

  private:
    TouchMouseMode m_mode = TouchMouseMode::Click;
    uint32_t m_viewW = 1280;
    uint32_t m_viewH = 720;
    float m_videoX = 0.0f;
    float m_videoY = 0.0f;
    float m_videoW = 0.0f;
    float m_videoH = 0.0f;
    bool m_overlayVisible = false;
    TouchHitRect m_leftBtn{};
    TouchHitRect m_rightBtn{};
    bool m_suppressed = false;
    bool m_anyTouchDown = false;

    // Click mode state
    bool m_clickActive = false;
    uint16_t m_lastClickX = 0;
    uint16_t m_lastClickY = 0;

    // Trackpad mode state
    bool m_trackpadActive = false;
    bool m_trackpadMoved = false;
    bool m_hadTwoFingers = false;
    bool m_twoFingerScrolled = false;
    uint32_t m_startX = 0;
    uint32_t m_startY = 0;
    uint32_t m_prevX = 0;
    uint32_t m_prevY = 0;
    float m_twoFingerPrevY = 0.0f;
    float m_accumX = 0.0f;
    float m_accumY = 0.0f;
    int64_t m_downTimeMs = 0;
};

struct InputPerfSnapshot {
    uint32_t pollIntervalUs = 0;
    uint32_t inputToSendUs = 0;
    uint32_t maxPollGapUs = 0;
    uint64_t packetsSent = 0;
#ifdef LEVELUP_RX_PROFILE
    uint32_t padRoute = 0, padChanges = 0, padPressed = 0;
#endif
};

class SwitchInputBridge {
  public:
    using SendPacketFn = std::function<bool(const std::vector<uint8_t>& pkt)>;
    using SendBytesFn = std::function<bool(const uint8_t* data, size_t len)>;
    using OverlayComboFn = std::function<void()>;
    using Player2PresenceFn = std::function<void(bool connected)>;
    using RoutingChangedFn = std::function<void(const DualPadRouting& routing)>;

    SwitchInputBridge() = default;
    ~SwitchInputBridge();

    SwitchInputBridge(const SwitchInputBridge&) = delete;
    SwitchInputBridge& operator=(const SwitchInputBridge&) = delete;

    void setSendCallback(SendPacketFn fn);
    void setSendBytesCallback(SendBytesFn fn);
    void setOverlayComboCallback(OverlayComboFn fn);
    void setPlayer2PresenceCallback(Player2PresenceFn fn);
    void setRoutingChangedCallback(RoutingChangedFn fn);

    void start();
    void stop();

    void setPaused(bool paused);
    void setBackgroundPowerSave(bool enabled);
    void setVPadId(uint16_t vpadId);
    void setPlayerVPadId(size_t playerIndex, uint16_t vpadId);
    void setDualPadAuto(bool enabled);
    void setInvertStickY(bool invert);
    void setSwapAbXy(bool swap);
    void setTouchMouseMode(TouchMouseMode mode);
    void setGyroMode(GyroMode mode);
    void setGyroTarget(GyroTarget target);
    void setGyroSensitivityPercent(int percent);
    void setGyroAntiDeadzonePercent(int percent);
    void setGyroInvertX(bool invert);
    void setGyroInvertY(bool invert);
    void setOverlayButtonRects(bool visible, TouchHitRect leftBtn, TouchHitRect rightBtn);
    void processExternalTouches(const TouchPoint* touches,
                                size_t count,
                                uint32_t viewW,
                                uint32_t viewH,
                                float videoX = 0.0f,
                                float videoY = 0.0f,
                                float videoW = 0.0f,
                                float videoH = 0.0f);
    void resetExternalTouches();

    uint16_t vpadId() const { return m_vpadId.load(); }
    uint16_t playerVPadId(size_t playerIndex) const {
        return playerIndex == 1 ? m_vpadId2.load() : m_vpadId.load();
    }
    bool dualPadAuto() const { return m_dualPadAuto.load(); }
    bool isPlayer2Connected() const { return m_p2Connected.load(); }
    bool swapAbXy() const { return m_swapAbXy.load(); }
    TouchMouseMode touchMouseMode() const { return m_touchMouseMode.load(); }
    uint32_t nextSeq() { return m_seq.fetch_add(1) + 1; }
    InputPerfSnapshot perfStats() const;

  private:
    void workerLoop();

    mutable std::mutex m_cbMu;
    SendPacketFn m_sendFn;
    SendBytesFn m_sendBytesFn;
    OverlayComboFn m_overlayCb;
    Player2PresenceFn m_p2PresenceCb;
    RoutingChangedFn m_routingCb;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_bgPowerSave{false};
    std::atomic<uint16_t> m_vpadId{1};  // P1 controller (default 1 until assigned)
    std::atomic<uint16_t> m_vpadId2{0}; // P2 controller (0 until 2nd vPad is allocated)
    std::atomic<bool> m_p2Connected{false};
    std::atomic<bool> m_dualPadAuto{true};
    std::atomic<bool> m_invertStickY{false};
    std::atomic<bool> m_swapAbXy{false};
    std::atomic<TouchMouseMode> m_touchMouseMode{TouchMouseMode::Click};
    std::atomic<GyroMode> m_gyroMode{GyroMode::Off};
    std::atomic<GyroTarget> m_gyroTarget{GyroTarget::RightStick};
    std::atomic<int> m_gyroSensitivityPercent{100};
    std::atomic<int> m_gyroAntiDeadzonePercent{40};
    std::atomic<bool> m_gyroInvertX{false};
    std::atomic<bool> m_gyroInvertY{false};
    std::atomic<uint32_t> m_seq{0};
    std::atomic<uint32_t> m_pollIntervalUs{0};
    std::atomic<uint32_t> m_inputToSendUs{0};
    std::atomic<uint32_t> m_maxPollGapUs{0};
    std::atomic<uint64_t> m_packetsSent{0};
#ifdef LEVELUP_RX_PROFILE
    std::atomic<uint32_t> m_padRoute{0}, m_padChanges{0}, m_padPressed{0};
#endif

    std::mutex m_overlayRectMu;
    std::atomic<bool> m_overlayRectDirty{true};
    bool m_overlayButtonsVisible = false;
    TouchHitRect m_overlayLeftBtn{};
    TouchHitRect m_overlayRightBtn{};

    std::mutex m_extTouchMu;
    TouchMouseProcessor m_extTouchProc;

    std::mutex m_cvMu;
    std::condition_variable m_cv;
    std::thread m_thread;
};

} // namespace levelup::input
