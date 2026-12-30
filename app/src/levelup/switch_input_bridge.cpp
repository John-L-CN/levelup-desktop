#include "levelup/switch_input_bridge.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
#include <switch.h>
#elif !defined(LEVELUP_HOST_TEST)
#if defined(__SDL3__)
#include <SDL3/SDL.h>
#else
#include <SDL.h>
#endif
#endif

namespace levelup::input {
namespace {

bool axisChangedSignificantly(int16_t cur, int16_t prev) {
    if (cur == prev) return false;
    if (cur == 0 || prev == 0) return true;
    return std::abs(static_cast<int32_t>(cur) - static_cast<int32_t>(prev)) >= 64;
}

bool gamepadChangedSignificantly(const GamepadState& cur, const GamepadState& prev) {
    if (cur.buttons != prev.buttons ||
        cur.leftTrigger != prev.leftTrigger ||
        cur.rightTrigger != prev.rightTrigger) {
        return true;
    }
    return axisChangedSignificantly(cur.lx, prev.lx) ||
           axisChangedSignificantly(cur.ly, prev.ly) ||
           axisChangedSignificantly(cur.rx, prev.rx) ||
           axisChangedSignificantly(cur.ry, prev.ry);
}

#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
void configureInputThreadScheduling() {
    s32 preferredCore = -1;
    u64 affinityMask = 0;
    s32 targetCore = -1;
    if (R_SUCCEEDED(svcGetThreadCoreMask(&preferredCore, &affinityMask, CUR_THREAD_HANDLE))) {
        int ordinal = 1; // Prefer Core 1 (isolate from UI/deko3d on Core 0 and NVDEC on Core 2)
        s32 lastAllowed = -1;
        for (s32 core = 0; core < 64; ++core) {
            if ((affinityMask & (1ULL << core)) == 0) {
                continue;
            }
            lastAllowed = core;
            if (ordinal == 0) {
                targetCore = core;
                break;
            }
            ordinal--;
        }
        if (targetCore < 0) {
            targetCore = lastAllowed;
        }
        if (targetCore >= 0) {
            // Pin strictly to targetCore when available, fallback to preferred core with full mask.
            const Result pinRc = svcSetThreadCoreMask(
                CUR_THREAD_HANDLE, targetCore, static_cast<u32>(1ULL << targetCore));
            if (R_FAILED(pinRc)) {
                svcSetThreadCoreMask(CUR_THREAD_HANDLE, targetCore, static_cast<u32>(affinityMask));
            }
        }
    }
    // Raise above Borealis main thread (0x20) so 250Hz HID polling is never starved by UI/render.
    const Result prioRc = svcSetThreadPriority(CUR_THREAD_HANDLE, 0x1F);
    logInfo("[Input] worker thread scheduled: core=" + std::to_string(targetCore) +
            " prio=0x1F rc=0x" + std::to_string(static_cast<unsigned>(prioRc)));
}
#endif

inline int16_t clampAxis16(int32_t v) {
    return static_cast<int16_t>(std::clamp<int32_t>(v, -32768, 32767));
}

inline int16_t invertAxis16(int32_t v) {
    if (v <= -32768) return 32767;
    if (v >= 32767) return -32768;
    return static_cast<int16_t>(-v);
}

inline float applyGyroDeadzone(float rate, float deadzone) {
    const float absR = std::fabs(rate);
    if (absR <= deadzone) {
        return 0.0f;
    }
    return rate > 0.0f ? (absR - deadzone) : -(absR - deadzone);
}

// Convert Switch native SixAxis sample to SDL-aligned Player Space rates:
// - outYawRight:  horizontal turn around world-up (right > 0)
// - outPitchUp:   pitch around local +X (nose up > 0, before invertY)
// - outRollRight: steering-wheel roll around player-forward axis orthogonal to world-up (right > 0)
// Switch native: +X right, +Y top, +Z out of screen; acceleration points down along gravity.
// SDL frame:     +X right, +Y out of screen (up when flat), +Z toward player.
void computePlayerSpaceRates(float cwx,
                             float cwy,
                             float cwz,
                             float upY,
                             float upZ,
                             bool invertX,
                             bool invertY,
                             float& outYawRight,
                             float& outPitchUp,
                             float* outRollRight = nullptr,
                             float* outRawYawRight = nullptr) {
    const float gx = cwx;   // Pitch UP > 0
    const float gy = cwz;   // Flat Yaw LEFT > 0 / Upright Roll LEFT > 0
    const float gz = -cwy;  // Flat Roll LEFT > 0 / Upright Yaw RIGHT > 0

    // Normalize YZ projection of world-up so yaw & roll remain strictly orthogonal at any pitch angle.
    const float upYZ = std::hypot(upY, upZ);
    const float uY = (upYZ > 1e-4f) ? (upY / upYZ) : 0.70710678f;
    const float uZ = (upYZ > 1e-4f) ? (upZ / upYZ) : -0.70710678f;

    // TotK / GyroWiki Player Space projection (zero pitch-to-yaw cross-talk).
    const float worldYawLeft = gy * uY + gz * uZ;
    const float worldYawRight = -worldYawLeft;
    const float localHorizMag = std::hypot(gy, gz);
    constexpr float kYawRelaxFactor = 1.41f;
    const float yawMag = std::min(std::fabs(worldYawRight) * kYawRelaxFactor, localHorizMag);
    const float relaxedYawRight = (worldYawRight >= 0.0f) ? yawMag : -yawMag;

    // Orthogonal roll around player-forward vector (-uZ, uY):
    // flat (uY=1, uZ=0): rollRight = -gz = +cwy; upright (uY=0, uZ=-1): rollRight = -gy = -cwz.
    const float worldRollRight = gy * uZ - gz * uY;

    if (outRawYawRight) {
        *outRawYawRight = worldYawRight;
    }
    if (outRollRight) {
        *outRollRight = invertX ? -worldRollRight : worldRollRight;
    }
    outYawRight = invertX ? -relaxedYawRight : relaxedYawRight;
    outPitchUp = invertY ? -gx : gx;
}

inline bool isStickGyroTarget(GyroTarget target) {
    return target == GyroTarget::RightStick ||
           target == GyroTarget::LeftStick ||
           target == GyroTarget::FlightStick;
}

inline bool isLeftStickGyroTarget(GyroTarget target) {
    return target == GyroTarget::LeftStick || target == GyroTarget::FlightStick;
}

void updateFlightRudder(float rawYawRight,
                        int sensitivityPercent,
                        int8_t* hysteresisState,
                        bool& outLeft,
                        bool& outRight) {
    const int clampedSens = std::clamp(sensitivityPercent, 25, 300);
    const float sens = static_cast<float>(clampedSens) / 100.0f;
    const float effectiveYaw = rawYawRight * sens;
    constexpr float kEngage = 0.06f;  // ~21.6 deg/s at 100% sensitivity
    constexpr float kRelease = 0.03f; // hysteresis release threshold

    int8_t dir = hysteresisState ? *hysteresisState : 0;
    if (effectiveYaw <= -kEngage) {
        dir = -1;
    } else if (effectiveYaw >= kEngage) {
        dir = 1;
    } else if (dir < 0 && effectiveYaw > -kRelease) {
        dir = 0;
    } else if (dir > 0 && effectiveYaw < kRelease) {
        dir = 0;
    }
    if (hysteresisState) {
        *hysteresisState = dir;
    }
    outLeft = (dir < 0);
    outRight = (dir > 0);
}

constexpr float kTwoPi = 6.283185307179586f;

inline float smoothingAlpha(float hz, float dt) {
    const float f = hz * kTwoPi * dt;
    return f / (1.0f + f);
}

inline float smoothStep(float start, float end, float value) {
    const float t = std::clamp((value - start) / (end - start), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Official 2.0.3 GameGyroController.sendGyroInput dual-gain curve (rad/s -> unit circle [-1, 1]).
void mapGyroRadiansToUnitStick(float yawRad,
                               float pitchUpRad,
                               float& outX,
                               float& outY) {
    constexpr float kPrecisionGain = 1.0f;
    constexpr float kFastTurnGain = 3.0f;
    constexpr float kAccelStartRad = 0.25f;
    constexpr float kAccelEndRad = 1.0f;

    const float mag = std::hypot(yawRad, pitchUpRad);
    if (mag <= 0.0f || !std::isfinite(mag)) {
        outX = 0.0f;
        outY = 0.0f;
        return;
    }
    const float t = std::clamp((mag - kAccelStartRad) / (kAccelEndRad - kAccelStartRad), 0.0f, 1.0f);
    float gain = (t * t * (3.0f - 2.0f * t)) * (kFastTurnGain - kPrecisionGain) + kPrecisionGain;
    if (mag * gain > 1.0f) {
        gain = 1.0f / mag;
    }
    outX = yawRad * gain;
    outY = pitchUpRad * gain;
}

GyroAimOutput mapGyroRatesToOutput(float rawYawRight,
                                   float rawPitchUp,
                                   GyroTarget target,
                                   int sensitivityPercent,
                                   float dtSec,
                                   float& mouseAccumX,
                                   float& mouseAccumY,
                                   int antiDeadzonePercent,
                                   GyroSmoothing* stickSmoothing = nullptr,
                                   float* outDeadzonedYaw = nullptr,
                                   float* outDeadzonedPitch = nullptr) {
    GyroAimOutput out{};
    const int clampedSens = std::clamp(sensitivityPercent, 25, 300);
    const float sens = static_cast<float>(clampedSens) / 100.0f;

    // Filter out resting IMU drift (~0.0025 turns/s ≈ 0.9 deg/s).
    constexpr float kDeadzoneTurnsPerSec = 0.0025f;
    const float yawRight = applyGyroDeadzone(rawYawRight, kDeadzoneTurnsPerSec);
    const float pitchUp = applyGyroDeadzone(rawPitchUp, kDeadzoneTurnsPerSec);

    if (outDeadzonedYaw) *outDeadzonedYaw = yawRight;
    if (outDeadzonedPitch) *outDeadzonedPitch = pitchUp;

    if (target == GyroTarget::RelativeMouse) {
        constexpr float kMousePitchScaleRatio = 0.80f;
        if (dtSec > 0.0f && dtSec < 0.25f) {
            constexpr float kMousePixelsPerTurn = 2200.0f;
            mouseAccumX += yawRight * dtSec * kMousePixelsPerTurn * sens;
            mouseAccumY += -pitchUp * kMousePitchScaleRatio * dtSec * kMousePixelsPerTurn * sens;

            const float ix = std::trunc(mouseAccumX);
            const float iy = std::trunc(mouseAccumY);
            mouseAccumX -= ix;
            mouseAccumY -= iy;

            out.mouseDx = static_cast<int16_t>(std::clamp<float>(ix, -32767.0f, 32767.0f));
            out.mouseDy = static_cast<int16_t>(std::clamp<float>(iy, -32767.0f, 32767.0f));
        }
        return out;
    }

    mouseAccumX = 0.0f;
    mouseAccumY = 0.0f;

    // Official 2.0.3 DS4Windows-style RightStick pipeline:
    // 1) Convert Switch turns/s -> rad/s and scale by sensitivity
    // 2) Dual-gain acceleration curve (1.0x precision -> 3.0x fast turn, clamped to unit circle)
    // 3) One-Euro adaptive smoothing with direction-reversal reset
    // 4) Circular anti-deadzone mixing (RightStickMixer)
    const float yawRad = yawRight * kTwoPi * sens;
    const float pitchRad = pitchUp * kTwoPi * sens;
    float normX = 0.0f;
    float normY = 0.0f;
    mapGyroRadiansToUnitStick(yawRad, pitchRad, normX, normY);

    if (stickSmoothing) {
        stickSmoothing->update(dtSec, normX, normY);
        normX = stickSmoothing->x();
        normY = stickSmoothing->y();
    }

    out.stickNormX = normX;
    out.stickNormY = normY;

    RightStickMixer mixer;
    mixer.mix(0.0f, 0.0f, normX, normY, antiDeadzonePercent);
    out.stickDx = static_cast<int32_t>(normalizedAxisToInt16(mixer.x()));
    out.stickDy = static_cast<int32_t>(normalizedAxisToInt16(mixer.y()));
    return out;
}

} // namespace

void GyroSmoothing::reset() {
    m_initialized = false;
    m_rawX = 0.0f;
    m_rawY = 0.0f;
    m_derivativeX = 0.0f;
    m_derivativeY = 0.0f;
    m_x = 0.0f;
    m_y = 0.0f;
}

void GyroSmoothing::update(float dtSec, float inputX, float inputY) {
    const float mag = std::hypot(inputX, inputY);
    if (mag == 0.0f || !std::isfinite(mag)) {
        reset();
        return;
    }
    const float dt = (m_initialized && dtSec > 1e-4f && dtSec < 0.25f) ? dtSec : 0.01f;
    if (m_initialized && (m_x * inputX + m_y * inputY) < 0.0f) {
        reset();
    }
    m_initialized = true;

    const float dAlpha = smoothingAlpha(kDerivativeHz, dt);
    m_derivativeX += (((inputX - m_rawX) / dt) - m_derivativeX) * dAlpha;
    m_derivativeY += (((inputY - m_rawY) / dt) - m_derivativeY) * dAlpha;
    m_rawX = inputX;
    m_rawY = inputY;

    const float cutoffHz = std::hypot(m_derivativeX, m_derivativeY) * kBeta + kMinHz;
    const float baseAlpha = smoothingAlpha(cutoffHz, dt);
    const float finalAlpha = baseAlpha + (1.0f - baseAlpha) * smoothStep(0.04f, 0.20f, mag);
    m_x += (inputX - m_x) * finalAlpha;
    m_y += (inputY - m_y) * finalAlpha;
}

void RightStickMixer::mix(float stickX,
                          float stickY,
                          float gyroX,
                          float gyroY,
                          int antiDeadzonePercent) {
    if (std::hypot(gyroX, gyroY) < kHalfAxisStep) {
        m_x = stickX;
        m_y = stickY;
        return;
    }
    const int clampedAdz = std::clamp(antiDeadzonePercent, 0, 50);
    const float adz = static_cast<float>(clampedAdz) / 100.0f;
    const float rem = 1.0f - adz;
    const float stickMag = std::hypot(stickX, stickY);
    const float stickScale =
        (stickMag <= adz || rem <= 1e-6f)
            ? 0.0f
            : ((std::min(stickMag, 1.0f) - adz) / rem) / stickMag;
    const float sumX = stickX * stickScale + gyroX;
    const float sumY = stickY * stickScale + gyroY;
    const float sumMag = std::hypot(sumX, sumY);
    if (sumMag < kHalfAxisStep) {
        m_x = 0.0f;
        m_y = 0.0f;
    } else {
        const float outScale = (adz + rem * std::min(sumMag, 1.0f)) / sumMag;
        m_x = sumX * outScale;
        m_y = sumY * outScale;
    }
}

int16_t normalizedAxisToInt16(float value) {
    const float clamped = std::clamp(value, -1.0f, 1.0f);
    return static_cast<int16_t>(std::lround(clamped * 32767.0f));
}

void mixRightStickWithGyro(int16_t stickRx,
                           int16_t stickRy,
                           float gyroX,
                           float gyroY,
                           int antiDeadzonePercent,
                           int16_t& outRx,
                           int16_t& outRy) {
    const float sx = std::clamp(static_cast<float>(stickRx) / 32767.0f, -1.0f, 1.0f);
    const float sy = std::clamp(static_cast<float>(stickRy) / 32767.0f, -1.0f, 1.0f);
    RightStickMixer mixer;
    mixer.mix(sx, sy, gyroX, gyroY, antiDeadzonePercent);
    outRx = normalizedAxisToInt16(mixer.x());
    outRy = normalizedAxisToInt16(mixer.y());
}

GyroAimOutput computeGyroAim(const GyroSample& sample,
                             GyroTarget target,
                             int sensitivityPercent,
                             bool invertY,
                             float dtSec,
                             float& mouseAccumX,
                             float& mouseAccumY,
                             int antiDeadzonePercent,
                             bool invertX) {
    // Convert Switch gravity vector to SDL world-up: rawUp = (-ax, -az, +ay).
    const float rawUpX = -sample.ax;
    const float rawUpY = -sample.az;
    const float rawUpZ = sample.ay;
    const float normSq = rawUpX * rawUpX + rawUpY * rawUpY + rawUpZ * rawUpZ;

    float upY = 0.70710678f;
    float upZ = -0.70710678f;
    if (normSq > 0.0625f) { // |a| > 0.25 G
        const float invNorm = 1.0f / std::sqrt(normSq);
        upY = rawUpY * invNorm;
        upZ = rawUpZ * invNorm;
    }

    float yawRight = 0.0f;
    float pitchUp = 0.0f;
    float rollRight = 0.0f;
    float rawYawRight = 0.0f;
    computePlayerSpaceRates(sample.wx, sample.wy, sample.wz, upY, upZ, invertX, invertY,
                            yawRight, pitchUp, &rollRight, &rawYawRight);
    const float horizRate = (target == GyroTarget::FlightStick) ? rollRight : yawRight;
    GyroAimOutput out = mapGyroRatesToOutput(horizRate, pitchUp, target, sensitivityPercent, dtSec,
                                             mouseAccumX, mouseAccumY, antiDeadzonePercent);
    if (target == GyroTarget::FlightStick) {
        updateFlightRudder(rawYawRight, sensitivityPercent, nullptr, out.rudderLeft, out.rudderRight);
    }
    return out;
}

void GyroAimProcessor::resetAim() {
    m_mouseAccumX = 0.0f;
    m_mouseAccumY = 0.0f;
    m_filtYawRight = 0.0f;
    m_filtPitchUp = 0.0f;
    m_stickSmoothing.reset();
    m_rudderDir = 0;
    m_lastYawRight = 0.0f;
    m_lastPitchUp = 0.0f;
}

void GyroAimProcessor::resetAll() {
    m_hasGrav = false;
    m_upX = 0.0f;
    m_upY = 0.70710678f;
    m_upZ = -0.70710678f;
    m_biasWx = 0.0f;
    m_biasWy = 0.0f;
    m_biasWz = 0.0f;
    m_hasPrevRaw = false;
    m_prevWx = 0.0f;
    m_prevWy = 0.0f;
    m_prevWz = 0.0f;
    m_stillAccumSec = 0.0f;
    resetAim();
}

GyroAimOutput GyroAimProcessor::processSample(const GyroSample& sample,
                                              bool active,
                                              GyroTarget target,
                                              int sensitivityPercent,
                                              bool invertY,
                                              float dtSec,
                                              int antiDeadzonePercent,
                                              bool invertX) {
    // 1. Update smoothed gravity-up vector in SDL frame (reject sharp linear-accel spikes).
    const float rawUpX = -sample.ax;
    const float rawUpY = -sample.az;
    const float rawUpZ = sample.ay;
    const float norm = std::sqrt(rawUpX * rawUpX + rawUpY * rawUpY + rawUpZ * rawUpZ);
    if (norm >= 0.70f && norm <= 1.35f) {
        const float invNorm = 1.0f / norm;
        const float nx = rawUpX * invNorm;
        const float ny = rawUpY * invNorm;
        const float nz = rawUpZ * invNorm;
        if (!m_hasGrav) {
            m_upX = nx;
            m_upY = ny;
            m_upZ = nz;
            m_hasGrav = true;
        } else {
            const float alpha = std::clamp(dtSec / 0.15f, 0.02f, 0.5f);
            m_upX += alpha * (nx - m_upX);
            m_upY += alpha * (ny - m_upY);
            m_upZ += alpha * (nz - m_upZ);
            const float uNorm = std::sqrt(m_upX * m_upX + m_upY * m_upY + m_upZ * m_upZ);
            if (uNorm > 1e-4f) {
                const float invU = 1.0f / uNorm;
                m_upX *= invU;
                m_upY *= invU;
                m_upZ *= invU;
            }
        }
    }

    // 2. Stationary zero-bias tracking (runs whether aiming is active or idle).
    const float rawMag = std::sqrt(sample.wx * sample.wx + sample.wy * sample.wy + sample.wz * sample.wz);
    const float dwx = sample.wx - m_prevWx;
    const float dwy = sample.wy - m_prevWy;
    const float dwz = sample.wz - m_prevWz;
    const float deltaMag = std::sqrt(dwx * dwx + dwy * dwy + dwz * dwz);
    const bool hadPrev = m_hasPrevRaw;
    m_prevWx = sample.wx;
    m_prevWy = sample.wy;
    m_prevWz = sample.wz;
    m_hasPrevRaw = true;

    if (hadPrev && rawMag < 0.045f && deltaMag < 0.008f && norm >= 0.85f && norm <= 1.15f) {
        m_stillAccumSec += std::clamp(dtSec, 0.0f, 0.05f);
        if (m_stillAccumSec >= 0.25f) {
            const float bAlpha = std::clamp(dtSec / 0.5f, 0.005f, 0.12f);
            m_biasWx = std::clamp(m_biasWx + bAlpha * (sample.wx - m_biasWx), -0.05f, 0.05f);
            m_biasWy = std::clamp(m_biasWy + bAlpha * (sample.wy - m_biasWy), -0.05f, 0.05f);
            m_biasWz = std::clamp(m_biasWz + bAlpha * (sample.wz - m_biasWz), -0.05f, 0.05f);
        }
    } else {
        m_stillAccumSec = 0.0f;
    }

    if (!active) {
        resetAim();
        return GyroAimOutput{};
    }

    const float cwx = sample.wx - m_biasWx;
    const float cwy = sample.wy - m_biasWy;
    const float cwz = sample.wz - m_biasWz;

    float yawRight = 0.0f;
    float rawPitchUp = 0.0f;
    float rollRight = 0.0f;
    float rawWorldYawRight = 0.0f;
    computePlayerSpaceRates(cwx, cwy, cwz, m_upY, m_upZ, invertX, invertY,
                            yawRight, rawPitchUp, &rollRight, &rawWorldYawRight);

    if (isStickGyroTarget(target)) {
        // RightStick / LeftStick / FlightStick modes use official 2.0.3 DS4Windows-style dual-gain
        // + One-Euro smoothing (with instant reversal reset) directly on Player Space rates.
        const float horizRate = (target == GyroTarget::FlightStick) ? rollRight : yawRight;
        GyroAimOutput out = mapGyroRatesToOutput(horizRate, rawPitchUp, target, sensitivityPercent, dtSec,
                                                 m_mouseAccumX, m_mouseAccumY, antiDeadzonePercent,
                                                 &m_stickSmoothing, &m_lastYawRight, &m_lastPitchUp);
        if (target == GyroTarget::FlightStick) {
            updateFlightRudder(rawWorldYawRight, sensitivityPercent, &m_rudderDir,
                               out.rudderLeft, out.rudderRight);
        } else {
            m_rudderDir = 0;
        }
        return out;
    }

    m_rudderDir = 0;

    // RelativeMouse mode: adaptive velocity low-pass filter.
    const float speed = std::hypot(yawRight, rawPitchUp);
    const float blend = std::clamp((speed - 0.03f) / (0.25f - 0.03f), 0.0f, 1.0f);
    const float tau = 0.026f * (1.0f - blend) + 0.004f * blend;
    const float fAlpha = (dtSec > 0.0f) ? std::clamp(dtSec / (tau + dtSec), 0.05f, 1.0f) : 1.0f;
    m_filtYawRight += fAlpha * (yawRight - m_filtYawRight);
    m_filtPitchUp += fAlpha * (rawPitchUp - m_filtPitchUp);

    return mapGyroRatesToOutput(m_filtYawRight, m_filtPitchUp, target, sensitivityPercent, dtSec,
                                m_mouseAccumX, m_mouseAccumY, antiDeadzonePercent,
                                nullptr, &m_lastYawRight, &m_lastPitchUp);
}

void GyroAimProcessor::debugState(float& upX,
                                  float& upY,
                                  float& upZ,
                                  float& biasWx,
                                  float& biasWy,
                                  float& biasWz,
                                  float& lastYawRight,
                                  float& lastPitchUp) const {
    upX = m_upX;
    upY = m_upY;
    upZ = m_upZ;
    biasWx = m_biasWx;
    biasWy = m_biasWy;
    biasWz = m_biasWz;
    lastYawRight = m_lastYawRight;
    lastPitchUp = m_lastPitchUp;
}

GamepadState mapSwitchHidToGamepad(uint64_t buttons,
                                   int32_t lx,
                                   int32_t ly,
                                   int32_t rx,
                                   int32_t ry,
                                   bool invertStickY,
                                   bool swapAbXy) {
    GamepadState st;
    uint16_t mask = 0;

    if (swapAbXy) {
        // Xbox layout: Switch B -> Xbox A, Switch A -> Xbox B, Switch Y -> Xbox X, Switch X -> Xbox Y
        if (buttons & nxhid::kA) mask |= kPadB;
        if (buttons & nxhid::kB) mask |= kPadA;
        if (buttons & nxhid::kX) mask |= kPadY;
        if (buttons & nxhid::kY) mask |= kPadX;
    } else {
        // Native Nintendo ABXY passthrough
        if (buttons & nxhid::kA) mask |= kPadA;
        if (buttons & nxhid::kB) mask |= kPadB;
        if (buttons & nxhid::kX) mask |= kPadX;
        if (buttons & nxhid::kY) mask |= kPadY;
    }

    if (buttons & nxhid::kUp) mask |= kPadDPadUp;
    if (buttons & nxhid::kDown) mask |= kPadDPadDown;
    if (buttons & nxhid::kLeft) mask |= kPadDPadLeft;
    if (buttons & nxhid::kRight) mask |= kPadDPadRight;

    if (buttons & nxhid::kPlus) mask |= kPadStart;
    if (buttons & nxhid::kMinus) mask |= kPadBack;
    if (buttons & nxhid::kStickL) mask |= kPadL3;
    if (buttons & nxhid::kStickR) mask |= kPadR3;
    if (buttons & nxhid::kL) mask |= kPadLB;
    if (buttons & nxhid::kR) mask |= kPadRB;

    st.buttons = mask;
    st.leftTrigger = (buttons & nxhid::kZL) ? 255 : 0;
    st.rightTrigger = (buttons & nxhid::kZR) ? 255 : 0;
    st.lx = clampAxis16(lx);
    st.ly = invertStickY ? invertAxis16(ly) : clampAxis16(ly);
    st.rx = clampAxis16(rx);
    st.ry = invertStickY ? invertAxis16(ry) : clampAxis16(ry);
    return st;
}

DualPadRouting resolveDualPadRouting(bool handheldActive,
                                     const bool wirelessConnected[4],
                                     bool dualPadAuto,
                                     bool p2VPadReady) {
    DualPadRouting r;
    int w0 = -1;
    int w1 = -1;
    for (int i = 0; i < 4; ++i) {
        if (wirelessConnected && wirelessConnected[i]) {
            if (w0 < 0) {
                w0 = i;
            } else if (w1 < 0) {
                w1 = i;
                break;
            }
        }
    }

    if (!dualPadAuto) {
        r.p1HasHandheld = handheldActive;
        r.p1WirelessSlot = w0;
        r.p2WirelessSlot = -1;
        r.p2HardwarePresent = false;
        return r;
    }

    if (w1 >= 0) {
        r.p1HasHandheld = handheldActive;
        r.p1WirelessSlot = w0;
        r.p2WirelessSlot = w1;
        r.p2HardwarePresent = true;
    } else if (handheldActive && w0 >= 0) {
        r.p2HardwarePresent = true;
        if (p2VPadReady) {
            r.p1HasHandheld = true;
            r.p1WirelessSlot = -1;
            r.p2WirelessSlot = w0;
        } else {
            r.p1HasHandheld = true;
            r.p1WirelessSlot = w0;
            r.p2WirelessSlot = -1;
        }
    } else {
        r.p1HasHandheld = handheldActive;
        r.p1WirelessSlot = w0;
        r.p2WirelessSlot = -1;
        r.p2HardwarePresent = false;
    }
    return r;
}

void TouchMouseProcessor::setOverlayRects(bool visible, TouchHitRect leftBtn, TouchHitRect rightBtn) {
    m_overlayVisible = visible;
    m_leftBtn = leftBtn;
    m_rightBtn = rightBtn;
}

void TouchMouseProcessor::setViewportSize(uint32_t width, uint32_t height) {
    m_viewW = std::max<uint32_t>(1U, width);
    m_viewH = std::max<uint32_t>(1U, height);
}

void TouchMouseProcessor::setVideoRect(float x, float y, float w, float h) {
    if (w > 0.0f && h > 0.0f) {
        m_videoX = x;
        m_videoY = y;
        m_videoW = w;
        m_videoH = h;
    } else {
        m_videoX = 0.0f;
        m_videoY = 0.0f;
        m_videoW = 0.0f;
        m_videoH = 0.0f;
    }
}

void TouchMouseProcessor::reset(int64_t nowMs, const SendPacketFn& sendFn, const NextSeqFn& nextSeq) {
    if (m_clickActive && sendFn && nextSeq) {
        sendFn(buildMouseClickAt(nextSeq(), static_cast<uint64_t>(nowMs),
                                 m_lastClickX, m_lastClickY, kMouseLeft, false));
    }
    m_clickActive = false;
    m_trackpadActive = false;
    m_trackpadMoved = false;
    m_hadTwoFingers = false;
    m_twoFingerScrolled = false;
    m_suppressed = false;
    m_anyTouchDown = false;
    m_accumX = 0.0f;
    m_accumY = 0.0f;
}

void TouchMouseProcessor::setMode(TouchMouseMode mode,
                                  int64_t nowMs,
                                  const SendPacketFn& sendFn,
                                  const NextSeqFn& nextSeq) {
    if (m_mode == mode) {
        return;
    }
    const bool wasTouching = m_clickActive || m_trackpadActive || m_anyTouchDown;
    reset(nowMs, sendFn, nextSeq);
    m_mode = mode;
    if (wasTouching) {
        m_suppressed = true;
    }
}

void TouchMouseProcessor::process(const TouchPoint* touches,
                                  size_t count,
                                  int64_t nowMs,
                                  const SendPacketFn& sendFn,
                                  const NextSeqFn& nextSeq) {
    if (!touches || count == 0) {
        m_anyTouchDown = false;
        if (m_suppressed) {
            m_suppressed = false;
        }
        if (m_clickActive) {
            m_clickActive = false;
            if (sendFn && nextSeq) {
                sendFn(buildMouseClickAt(nextSeq(), static_cast<uint64_t>(nowMs),
                                         m_lastClickX, m_lastClickY, kMouseLeft, false));
            }
        }
        if (m_trackpadActive) {
            if (sendFn && nextSeq) {
                if (m_hadTwoFingers) {
                    if (!m_twoFingerScrolled && (nowMs - m_downTimeMs) <= 350) {
                        sendFn(buildMouseButton(nextSeq(), static_cast<uint64_t>(nowMs), kMouseRight, true));
                        sendFn(buildMouseButton(nextSeq(), static_cast<uint64_t>(nowMs), kMouseRight, false));
                    }
                } else if (!m_trackpadMoved && (nowMs - m_downTimeMs) <= 350) {
                    sendFn(buildMouseButton(nextSeq(), static_cast<uint64_t>(nowMs), kMouseLeft, true));
                    sendFn(buildMouseButton(nextSeq(), static_cast<uint64_t>(nowMs), kMouseLeft, false));
                }
            }
            m_trackpadActive = false;
            m_trackpadMoved = false;
            m_hadTwoFingers = false;
            m_twoFingerScrolled = false;
            m_accumX = 0.0f;
            m_accumY = 0.0f;
        }
        return;
    }

    m_anyTouchDown = true;

    if (m_suppressed) {
        return;
    }

    if (m_mode == TouchMouseMode::Locked) {
        return;
    }

    const uint32_t viewW = std::max<uint32_t>(1U, m_viewW);
    const uint32_t viewH = std::max<uint32_t>(1U, m_viewH);
    const uint32_t x0 = std::clamp<uint32_t>(touches[0].x, 0, viewW);
    const uint32_t y0 = std::clamp<uint32_t>(touches[0].y, 0, viewH);

    if (!m_clickActive && !m_trackpadActive && m_overlayVisible) {
        const float fx = static_cast<float>(x0);
        const float fy = static_cast<float>(y0);
        if (m_leftBtn.contains(fx, fy) || m_rightBtn.contains(fx, fy)) {
            m_suppressed = true;
            return;
        }
    }

    if (m_mode == TouchMouseMode::Click) {
        uint16_t nx = 0;
        uint16_t ny = 0;
        if (m_videoW > 0.0f && m_videoH > 0.0f) {
            const float fx = std::clamp((static_cast<float>(x0) - m_videoX) / m_videoW, 0.0f, 1.0f);
            const float fy = std::clamp((static_cast<float>(y0) - m_videoY) / m_videoH, 0.0f, 1.0f);
            nx = static_cast<uint16_t>(std::lround(fx * 65535.0f));
            ny = static_cast<uint16_t>(std::lround(fy * 65535.0f));
        } else {
            nx = static_cast<uint16_t>((static_cast<uint64_t>(x0) * 65535ULL) / viewW);
            ny = static_cast<uint16_t>((static_cast<uint64_t>(y0) * 65535ULL) / viewH);
        }
        if (!m_clickActive) {
            m_clickActive = true;
            m_lastClickX = nx;
            m_lastClickY = ny;
            if (sendFn && nextSeq) {
                sendFn(buildMouseMoveAbsolute(nextSeq(), static_cast<uint64_t>(nowMs), nx, ny));
                sendFn(buildMouseClickAt(nextSeq(), static_cast<uint64_t>(nowMs),
                                         nx, ny, kMouseLeft, true));
            }
        } else if (std::abs(static_cast<int>(nx) - static_cast<int>(m_lastClickX)) >= 64 ||
                   std::abs(static_cast<int>(ny) - static_cast<int>(m_lastClickY)) >= 64) {
            m_lastClickX = nx;
            m_lastClickY = ny;
            if (sendFn && nextSeq) {
                sendFn(buildMouseMoveAbsolute(nextSeq(), static_cast<uint64_t>(nowMs), nx, ny));
            }
        }
        return;
    }

    // Trackpad mode: single-finger drag = relative move, tap = left click,
    // two-finger tap = right click, two-finger vertical drag = mouse wheel.
    if (count >= 2) {
        const uint32_t y1 = std::clamp<uint32_t>(touches[1].y, 0, viewH);
        const float avgY = (static_cast<float>(y0) + static_cast<float>(y1)) * 0.5f;
        if (!m_trackpadActive) {
            m_trackpadActive = true;
            m_downTimeMs = nowMs;
        }
        if (!m_hadTwoFingers) {
            m_hadTwoFingers = true;
            m_twoFingerScrolled = false;
            m_twoFingerPrevY = avgY;
        } else {
            const float dy = avgY - m_twoFingerPrevY;
            const float scrollThreshold = std::max(16.0f, 28.0f * (static_cast<float>(viewH) / 720.0f));
            if (std::fabs(dy) >= scrollThreshold) {
                m_twoFingerScrolled = true;
                const int dir = (dy > 0.0f) ? -1 : 1;
                if (sendFn && nextSeq) {
                    sendFn(buildMouseScroll(nextSeq(), static_cast<uint64_t>(nowMs), dir));
                }
                m_twoFingerPrevY = avgY;
            }
        }
        return;
    }

    if (m_hadTwoFingers) {
        return;
    }

    if (!m_trackpadActive) {
        m_trackpadActive = true;
        m_trackpadMoved = false;
        m_startX = x0;
        m_startY = y0;
        m_prevX = x0;
        m_prevY = y0;
        m_downTimeMs = nowMs;
        m_accumX = 0.0f;
        m_accumY = 0.0f;
        return;
    }

    const int dxRaw = static_cast<int>(x0) - static_cast<int>(m_prevX);
    const int dyRaw = static_cast<int>(y0) - static_cast<int>(m_prevY);
    m_prevX = x0;
    m_prevY = y0;

    if (!m_trackpadMoved) {
        const int totalDist = std::max(
            std::abs(static_cast<int>(x0) - static_cast<int>(m_startX)),
            std::abs(static_cast<int>(y0) - static_cast<int>(m_startY)));
        const float moveThreshold = std::max(6.0f, 10.0f * (static_cast<float>(viewW) / 1280.0f));
        if (static_cast<float>(totalDist) >= moveThreshold) {
            m_trackpadMoved = true;
        }
    }

    if (m_trackpadMoved && (dxRaw != 0 || dyRaw != 0)) {
        const float sensX = 1.5f * (1280.0f / static_cast<float>(viewW));
        const float sensY = 1.5f * (720.0f / static_cast<float>(viewH));
        m_accumX += static_cast<float>(dxRaw) * sensX;
        m_accumY += static_cast<float>(dyRaw) * sensY;
        int ix = static_cast<int>(std::trunc(m_accumX));
        int iy = static_cast<int>(std::trunc(m_accumY));
        if (ix != 0 || iy != 0) {
            m_accumX -= static_cast<float>(ix);
            m_accumY -= static_cast<float>(iy);
            ix = std::clamp(ix, -32767, 32767);
            iy = std::clamp(iy, -32767, 32767);
            if (sendFn && nextSeq) {
                sendFn(buildMouseMoveRelative(nextSeq(),
                                              static_cast<uint64_t>(nowMs),
                                              static_cast<int16_t>(ix),
                                              static_cast<int16_t>(iy)));
            }
        }
    }
}

SwitchInputBridge::~SwitchInputBridge() {
    stop();
}

void SwitchInputBridge::setSendCallback(SendPacketFn fn) {
    std::lock_guard lock(m_cbMu);
    m_sendFn = std::move(fn);
}

void SwitchInputBridge::setSendBytesCallback(SendBytesFn fn) {
    std::lock_guard lock(m_cbMu);
    m_sendBytesFn = std::move(fn);
}

void SwitchInputBridge::setOverlayComboCallback(OverlayComboFn fn) {
    std::lock_guard lock(m_cbMu);
    m_overlayCb = std::move(fn);
}

void SwitchInputBridge::setPlayer2PresenceCallback(Player2PresenceFn fn) {
    std::lock_guard lock(m_cbMu);
    m_p2PresenceCb = std::move(fn);
}

void SwitchInputBridge::setRoutingChangedCallback(RoutingChangedFn fn) {
    std::lock_guard lock(m_cbMu);
    m_routingCb = std::move(fn);
}

void SwitchInputBridge::start() {
    stop();
    m_paused.store(false);
    m_bgPowerSave.store(false);
    m_overlayRectDirty.store(true, std::memory_order_release);
    // SessionOrchestrator already supplies both slots before start().
    // Keep the preassigned virtual IDs, including non-1 P1 and an absent P2.
    m_p2Connected.store(false);
    m_seq.store(0);
    m_pollIntervalUs.store(0, std::memory_order_relaxed);
    m_inputToSendUs.store(0, std::memory_order_relaxed);
    m_maxPollGapUs.store(0, std::memory_order_relaxed);
    m_packetsSent.store(0, std::memory_order_relaxed);
#ifdef LEVELUP_RX_PROFILE
    m_padRoute = m_padChanges = m_padPressed = 0;
#endif
    m_running.store(true);
    m_thread = std::thread([this]() { workerLoop(); });
}

InputPerfSnapshot SwitchInputBridge::perfStats() const {
    InputPerfSnapshot snap;
    snap.pollIntervalUs = m_pollIntervalUs.load(std::memory_order_relaxed);
    snap.inputToSendUs = m_inputToSendUs.load(std::memory_order_relaxed);
    snap.maxPollGapUs = m_maxPollGapUs.load(std::memory_order_relaxed);
    snap.packetsSent = m_packetsSent.load(std::memory_order_relaxed);
#ifdef LEVELUP_RX_PROFILE
    snap.padRoute = m_padRoute.load(std::memory_order_relaxed);
    snap.padChanges = m_padChanges.load(std::memory_order_relaxed);
    snap.padPressed = m_padPressed.load(std::memory_order_relaxed);
#endif
    return snap;
}

void SwitchInputBridge::stop() {
    {
        std::lock_guard lock(m_cvMu);
        m_running.store(false);
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }

    SendPacketFn fn;
    {
        std::lock_guard lock(m_cbMu);
        fn = m_sendFn;
    }
    if (fn) {
        GamepadState zero;
        const uint64_t ts = static_cast<uint64_t>(unixMillisNow());
        fn(buildGamepadPacket(nextSeq(), ts, m_vpadId.load(), zero, 1));
        const uint16_t vpad2 = m_vpadId2.load();
        if (vpad2 > 0) {
            fn(buildGamepadPacket(nextSeq(), ts, vpad2, zero, 1));
        }
    }
    resetExternalTouches();
}

void SwitchInputBridge::setPaused(bool paused) {
    bool prev = false;
    {
        std::lock_guard lock(m_cvMu);
        prev = m_paused.exchange(paused);
    }
    if (prev != paused) {
        m_cv.notify_all();
    }
    if (!prev && paused) {
        SendPacketFn fn;
        {
            std::lock_guard lock(m_cbMu);
            fn = m_sendFn;
        }
        if (fn) {
            GamepadState zero;
            const uint64_t ts = static_cast<uint64_t>(unixMillisNow());
            const uint16_t vpad2 = m_vpadId2.load();
            // activeGamepadMask bit0=P1, bit1=P2 (single pad 0x0001 matches Go capture).
            const uint16_t activeGamepadMask = (m_p2Connected.load() && vpad2 > 0) ? 3U : 1U;
            fn(buildGamepadPacket(nextSeq(), ts, m_vpadId.load(), zero, activeGamepadMask));
            if (vpad2 > 0 && m_p2Connected.load()) {
                fn(buildGamepadPacket(nextSeq(), ts, vpad2, zero, activeGamepadMask));
            }
        }
        resetExternalTouches();
    }
}

void SwitchInputBridge::setBackgroundPowerSave(bool enabled) {
    bool prev = false;
    {
        std::lock_guard lock(m_cvMu);
        prev = m_bgPowerSave.exchange(enabled);
    }
    if (prev != enabled) {
        m_cv.notify_all();
    }
}

void SwitchInputBridge::setVPadId(uint16_t vpadId) {
    setPlayerVPadId(0, vpadId);
}

void SwitchInputBridge::setPlayerVPadId(size_t playerIndex, uint16_t vpadId) {
    if (playerIndex == 1) {
        m_vpadId2.store(vpadId);
    } else if (vpadId > 0) {
        m_vpadId.store(vpadId);
    }
}

void SwitchInputBridge::setDualPadAuto(bool enabled) {
    m_dualPadAuto.store(enabled);
}

void SwitchInputBridge::setInvertStickY(bool invert) {
    m_invertStickY.store(invert);
}

void SwitchInputBridge::setSwapAbXy(bool swap) {
    m_swapAbXy.store(swap);
}

void SwitchInputBridge::setTouchMouseMode(TouchMouseMode mode) {
    m_touchMouseMode.store(mode);
}

void SwitchInputBridge::setGyroMode(GyroMode mode) {
    m_gyroMode.store(mode);
}

void SwitchInputBridge::setGyroTarget(GyroTarget target) {
    m_gyroTarget.store(target);
}

void SwitchInputBridge::setGyroSensitivityPercent(int percent) {
    m_gyroSensitivityPercent.store(std::clamp(percent, 25, 300));
}

void SwitchInputBridge::setGyroAntiDeadzonePercent(int percent) {
    m_gyroAntiDeadzonePercent.store(std::clamp(percent, 0, 50));
}

void SwitchInputBridge::setGyroInvertX(bool invert) {
    m_gyroInvertX.store(invert);
}

void SwitchInputBridge::setGyroInvertY(bool invert) {
    m_gyroInvertY.store(invert);
}

void SwitchInputBridge::setOverlayButtonRects(bool visible, TouchHitRect leftBtn, TouchHitRect rightBtn) {
    {
        std::lock_guard lock(m_overlayRectMu);
        m_overlayButtonsVisible = visible;
        m_overlayLeftBtn = leftBtn;
        m_overlayRightBtn = rightBtn;
    }
    m_overlayRectDirty.store(true, std::memory_order_release);
}

void SwitchInputBridge::processExternalTouches(const TouchPoint* touches,
                                               size_t count,
                                               uint32_t viewW,
                                               uint32_t viewH,
                                               float videoX,
                                               float videoY,
                                               float videoW,
                                               float videoH) {
    auto sendPkt = [this](const std::vector<uint8_t>& pkt) -> bool {
        SendPacketFn fn;
        {
            std::lock_guard lock(m_cbMu);
            fn = m_sendFn;
        }
        return fn ? fn(pkt) : false;
    };
    auto seqFn = [this]() -> uint32_t { return nextSeq(); };
    const int64_t nowMs = unixMillisNow();

    std::lock_guard extLock(m_extTouchMu);
    if (!m_running.load() || m_paused.load()) {
        m_extTouchProc.reset(nowMs, sendPkt, seqFn);
        return;
    }

    bool ovVisible = false;
    TouchHitRect leftBtn{};
    TouchHitRect rightBtn{};
    {
        std::lock_guard rectLock(m_overlayRectMu);
        ovVisible = m_overlayButtonsVisible;
        leftBtn = m_overlayLeftBtn;
        rightBtn = m_overlayRightBtn;
    }

    m_extTouchProc.setViewportSize(viewW, viewH);
    m_extTouchProc.setVideoRect(videoX, videoY, videoW, videoH);
    m_extTouchProc.setOverlayRects(ovVisible, leftBtn, rightBtn);
    m_extTouchProc.setMode(m_touchMouseMode.load(), nowMs, sendPkt, seqFn);
    m_extTouchProc.process(touches, count, nowMs, sendPkt, seqFn);
}

void SwitchInputBridge::resetExternalTouches() {
    auto sendPkt = [this](const std::vector<uint8_t>& pkt) -> bool {
        SendPacketFn fn;
        {
            std::lock_guard lock(m_cbMu);
            fn = m_sendFn;
        }
        return fn ? fn(pkt) : false;
    };
    auto seqFn = [this]() -> uint32_t { return nextSeq(); };
    const int64_t nowMs = unixMillisNow();

    std::lock_guard extLock(m_extTouchMu);
    m_extTouchProc.reset(nowMs, sendPkt, seqFn);
}

void SwitchInputBridge::workerLoop() {
#if defined(__SWITCH__) && !defined(LEVELUP_HOST_TEST)
    configureInputThreadScheduling();

    PadState padHandheld{};
    PadState padWireless[4]{};
    padInitialize(&padHandheld, HidNpadIdType_Handheld);
    const HidNpadIdType wirelessIds[4] = {
        HidNpadIdType_No1,
        HidNpadIdType_No2,
        HidNpadIdType_No3,
        HidNpadIdType_No4,
    };
    for (int i = 0; i < 4; ++i) {
        padInitialize(&padWireless[i], wirelessIds[i]);
    }
    hidInitializeTouchScreen();

    HidSixAxisSensorHandle gyroHandheldHandle{};
    bool hasGyroHandheld = false;
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(
            &gyroHandheldHandle, 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld))) {
        hasGyroHandheld = true;
    }

    HidSixAxisSensorHandle gyroFullKeyHandle{};
    bool hasGyroFullKey = false;
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(
            &gyroFullKeyHandle, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey))) {
        hasGyroFullKey = true;
    }

    HidSixAxisSensorHandle gyroJoyDualHandles[2]{};
    bool hasGyroJoyDual = false;
    if (R_SUCCEEDED(hidGetSixAxisSensorHandles(
            gyroJoyDualHandles, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual))) {
        hasGyroJoyDual = true;
    }

    bool gyroSensorActive = false;
    HidSixAxisSensorHandle runningGyroHandle{};
    auto syncGyroSensor = [&](bool wantOn, const HidSixAxisSensorHandle& handle) {
        if (wantOn) {
            if (!gyroSensorActive || std::memcmp(&runningGyroHandle, &handle, sizeof(handle)) != 0) {
                if (gyroSensorActive) {
                    hidStopSixAxisSensor(runningGyroHandle);
                }
                hidStartSixAxisSensor(handle);
                runningGyroHandle = handle;
                gyroSensorActive = true;
            }
        } else if (gyroSensorActive) {
            hidStopSixAxisSensor(runningGyroHandle);
            gyroSensorActive = false;
        }
    };

    static_assert(nxhid::kA == HidNpadButton_A, "A bit mismatch");
    static_assert(nxhid::kB == HidNpadButton_B, "B bit mismatch");
    static_assert(nxhid::kX == HidNpadButton_X, "X bit mismatch");
    static_assert(nxhid::kY == HidNpadButton_Y, "Y bit mismatch");
    static_assert(nxhid::kZL == HidNpadButton_ZL, "ZL bit mismatch");
    static_assert(nxhid::kZR == HidNpadButton_ZR, "ZR bit mismatch");
    static_assert(nxhid::kPlus == HidNpadButton_Plus, "Plus bit mismatch");
    static_assert(nxhid::kMinus == HidNpadButton_Minus, "Minus bit mismatch");

    GamepadState lastState{};
    int64_t lastSendMs = 0;
    GamepadState lastState2{};
    int64_t lastSendMs2 = 0;
    bool wasP2Sending = false;
    bool lastNotifiedP2 = false;
    bool hasPrevRouting = false;
    DualPadRouting prevRouting{};
    int64_t lastGyroMs = 0;
    int64_t lastGyroLogMs = 0;
    uint64_t lastGyroSampleNum = 0;
    int missedGyroPolls = 0;
    float lastGyroNormX = 0.0f;
    float lastGyroNormY = 0.0f;
    bool lastRudderLeft = false;
    bool lastRudderRight = false;
    GyroAimProcessor gyroProc;
    int64_t comboStartMs = 0;
    bool comboFired = false;
    int wirelessScanDiv = 0;
    int touchScanDiv = 0;
    bool anyTouchDown = false;
    bool cachedOverlayVisible = false;
    int64_t lastActivityMs = unixMillisNow();

    TouchMouseProcessor touchProc;

    SendPacketFn cachedSendPkt;
    SendBytesFn cachedSendBytes;
    {
        std::lock_guard lock(m_cbMu);
        cachedSendPkt = m_sendFn;
        cachedSendBytes = m_sendBytesFn;
    }

    auto sendBytes = [&](const uint8_t* data, size_t len) -> bool {
        if (cachedSendBytes) {
            return cachedSendBytes(data, len);
        }
        if (!cachedSendPkt) {
            std::lock_guard lock(m_cbMu);
            cachedSendBytes = m_sendBytesFn;
            cachedSendPkt = m_sendFn;
            if (cachedSendBytes) {
                return cachedSendBytes(data, len);
            }
        }
        if (cachedSendPkt) {
            std::vector<uint8_t> tmp(data, data + len);
            return cachedSendPkt(tmp);
        }
        return false;
    };

    auto sendPkt = [&](const std::vector<uint8_t>& pkt) -> bool {
        if (cachedSendBytes) {
            return cachedSendBytes(pkt.data(), pkt.size());
        }
        if (!cachedSendPkt) {
            std::lock_guard lock(m_cbMu);
            cachedSendPkt = m_sendFn;
        }
        return cachedSendPkt ? cachedSendPkt(pkt) : false;
    };

    auto sendGamepad = [&](uint32_t seq,
                           uint64_t tsMs,
                           uint16_t vpadId,
                           const GamepadState& st,
                           uint16_t activeGamepadMask) -> bool {
        uint8_t pkt[kGamepadPacketBytes];
        fillGamepadPacket(pkt, seq, tsMs, vpadId, st, activeGamepadMask);
        const bool sent = sendBytes(pkt, kGamepadPacketBytes);
#ifdef LEVELUP_RX_PROFILE
        if (sent && vpadId == m_vpadId.load()) {
            const uint32_t route = uint32_t(pkt[18]) | (uint32_t(pkt[19]) << 8) |
                (uint32_t(pkt[20]) << 16) | (uint32_t(pkt[21]) << 24);
            m_padRoute.store(route, std::memory_order_relaxed);
        }
#endif
        return sent;
    };
    auto seqFn = [this]() -> uint32_t { return nextSeq(); };

    auto fireOverlay = [&]() {
        OverlayComboFn cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_overlayCb;
        }
        if (cb) cb();
    };

    auto fireP2Presence = [&](bool connected) {
        Player2PresenceFn cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_p2PresenceCb;
        }
        if (cb) cb(connected);
    };

    auto fireRoutingChanged = [&](const DualPadRouting& r) {
        RoutingChangedFn cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_routingCb;
        }
        if (cb) cb(r);
    };

    auto nextTick = std::chrono::steady_clock::now();
    auto prevLoopStart = std::chrono::steady_clock::time_point{};
    uint64_t pollEmaUs = 0;
    uint64_t sendEmaUs = 0;
    uint32_t maxGapWindowUs = 0;
    int64_t maxGapResetMs = unixMillisNow();

    while (m_running.load()) {
        if (m_bgPowerSave.load()) {
            syncGyroSensor(false, {});
            gyroProc.resetAim();
            lastGyroMs = 0;
            lastGyroSampleNum = 0;
            missedGyroPolls = 0;
            lastGyroNormX = 0.0f;
            lastGyroNormY = 0.0f;
            lastRudderLeft = false;
            lastRudderRight = false;
            comboStartMs = 0;
            comboFired = false;
            touchProc.reset(unixMillisNow(), sendPkt, seqFn);
            {
                std::unique_lock lock(m_cvMu);
                m_cv.wait(lock, [this]() { return !m_running.load() || !m_bgPowerSave.load(); });
            }
            nextTick = std::chrono::steady_clock::now();
            prevLoopStart = {};
            continue;
        }

        const auto loopStart = std::chrono::steady_clock::now();
        if (prevLoopStart != std::chrono::steady_clock::time_point{}) {
            const auto gapUs = std::chrono::duration_cast<std::chrono::microseconds>(
                loopStart - prevLoopStart).count();
            const uint64_t clampedGap = static_cast<uint64_t>(std::clamp<int64_t>(gapUs, 0, 999999));
            pollEmaUs = (pollEmaUs == 0) ? clampedGap : ((pollEmaUs * 15ULL + clampedGap) / 16ULL);
            m_pollIntervalUs.store(static_cast<uint32_t>(pollEmaUs), std::memory_order_relaxed);
            if (clampedGap > maxGapWindowUs) {
                maxGapWindowUs = static_cast<uint32_t>(clampedGap);
                m_maxPollGapUs.store(maxGapWindowUs, std::memory_order_relaxed);
            }
        }
        prevLoopStart = loopStart;

        padUpdate(&padHandheld);
        const bool scanIdleWireless = ((wirelessScanDiv++ % 20) == 0);
        bool wirelessConn[4] = {false, false, false, false};
        for (int i = 0; i < 4; ++i) {
            if (i == 0 || padWireless[i].style_set != 0 || scanIdleWireless) {
                padUpdate(&padWireless[i]);
            }
            wirelessConn[i] = (padWireless[i].style_set != 0);
        }
        const auto captureDone = std::chrono::steady_clock::now();

        const bool handheldActive = (padHandheld.active_handheld != 0);
        const uint16_t curVPad2 = m_vpadId2.load();
        const DualPadRouting routing = resolveDualPadRouting(
            handheldActive, wirelessConn, m_dualPadAuto.load(), curVPad2 > 0);

        if (!hasPrevRouting || !(routing == prevRouting)) {
            hasPrevRouting = true;
            prevRouting = routing;
            logInfo("[Input] routing: hh=" + std::to_string(handheldActive ? 1 : 0) +
                    " w=[" + std::to_string(wirelessConn[0] ? 1 : 0) + "," +
                    std::to_string(wirelessConn[1] ? 1 : 0) + "," +
                    std::to_string(wirelessConn[2] ? 1 : 0) + "," +
                    std::to_string(wirelessConn[3] ? 1 : 0) + "]" +
                    " -> p1=(hh=" + std::to_string(routing.p1HasHandheld ? 1 : 0) +
                    ",w=" + std::to_string(routing.p1WirelessSlot) + ")" +
                    " p2=(w=" + std::to_string(routing.p2WirelessSlot) + ")" +
                    " p2Hw=" + std::to_string(routing.p2HardwarePresent ? 1 : 0) +
                    " vpad2=" + std::to_string(curVPad2));
            fireRoutingChanged(routing);
        }

        const bool p2HwNow = routing.p2HardwarePresent;
        m_p2Connected.store(p2HwNow);
        if (p2HwNow != lastNotifiedP2) {
            lastNotifiedP2 = p2HwNow;
            fireP2Presence(p2HwNow);
        }

        // Collect 1P input according to routing
        u64 btns = 0;
        HidAnalogStickState stL{};
        HidAnalogStickState stR{};
        if (routing.p1HasHandheld) {
            btns |= padGetButtons(&padHandheld);
            stL = padGetStickPos(&padHandheld, 0);
            stR = padGetStickPos(&padHandheld, 1);
        }
        if (routing.p1WirelessSlot >= 0 && routing.p1WirelessSlot < 4) {
            PadState& p1w = padWireless[routing.p1WirelessSlot];
            btns |= padGetButtons(&p1w);
            const auto nL = padGetStickPos(&p1w, 0);
            const auto nR = padGetStickPos(&p1w, 1);
            if (std::abs(nL.x) > std::abs(stL.x)) stL.x = nL.x;
            if (std::abs(nL.y) > std::abs(stL.y)) stL.y = nL.y;
            if (std::abs(nR.x) > std::abs(stR.x)) stR.x = nR.x;
            if (std::abs(nR.y) > std::abs(stR.y)) stR.y = nR.y;
        }

        // Collect 2P input according to routing
        u64 btns2 = 0;
        HidAnalogStickState stL2{};
        HidAnalogStickState stR2{};
        if (routing.p2WirelessSlot >= 0 && routing.p2WirelessSlot < 4) {
            PadState& p2w = padWireless[routing.p2WirelessSlot];
            btns2 = padGetButtons(&p2w);
            stL2 = padGetStickPos(&p2w, 0);
            stR2 = padGetStickPos(&p2w, 1);
        }

        const int64_t nowMs = unixMillisNow();

        // Check in-stream menu combo: L+R+Minus+Plus instant OR Minus+Plus hold 400ms
        const u64 kMenuHold = HidNpadButton_Minus | HidNpadButton_Plus;
        const u64 kMenuInstant = kMenuHold | HidNpadButton_L | HidNpadButton_R;
        if ((btns & kMenuHold) == kMenuHold) {
            if (!comboFired) {
                if ((btns & kMenuInstant) == kMenuInstant) {
                    comboFired = true;
                    fireOverlay();
                } else {
                    if (comboStartMs == 0) {
                        comboStartMs = nowMs;
                    } else if ((nowMs - comboStartMs) >= 400) {
                        comboFired = true;
                        fireOverlay();
                    }
                }
            }
            // Suppress Start+Select spam while holding menu combo
            btns &= ~(HidNpadButton_Minus | HidNpadButton_Plus | HidNpadButton_L | HidNpadButton_R);
        } else {
            comboStartMs = 0;
            comboFired = false;
        }

        if (!m_paused.load()) {
            GamepadState cur = mapSwitchHidToGamepad(
                btns, stL.x, stL.y, stR.x, stR.y, m_invertStickY.load(), m_swapAbXy.load());

            const GyroMode gyroMode = m_gyroMode.load();
            const bool gyroActive =
                (gyroMode == GyroMode::Always) ||
                (gyroMode == GyroMode::OnZL && (btns & HidNpadButton_ZL) != 0);

            if (gyroMode != GyroMode::Off) {
                HidSixAxisSensorHandle activeGyro{};
                bool gyroHandleReady = false;
                if (routing.p1HasHandheld && handheldActive && hasGyroHandheld) {
                    activeGyro = gyroHandheldHandle;
                    gyroHandleReady = true;
                } else if (routing.p1WirelessSlot == 0 && padWireless[0].style_set != 0) {
                    if ((padWireless[0].style_set & HidNpadStyleTag_NpadFullKey) != 0 && hasGyroFullKey) {
                        activeGyro = gyroFullKeyHandle;
                        gyroHandleReady = true;
                    } else if ((padWireless[0].style_set & HidNpadStyleTag_NpadJoyDual) != 0 && hasGyroJoyDual) {
                        const u64 attrib = padGetAttributes(&padWireless[0]);
                        if ((attrib & HidNpadAttribute_IsRightConnected) != 0) {
                            activeGyro = gyroJoyDualHandles[1];
                            gyroHandleReady = true;
                        } else if ((attrib & HidNpadAttribute_IsLeftConnected) != 0) {
                            activeGyro = gyroJoyDualHandles[0];
                            gyroHandleReady = true;
                        }
                    }
                }

                syncGyroSensor(gyroHandleReady, activeGyro);

                HidSixAxisSensorState states[16]{};
                const size_t nStates =
                    gyroHandleReady ? hidGetSixAxisSensorStates(activeGyro, states, 16) : 0;

                // Collect new samples (libnx returns states[0] = newest, states[n-1] = oldest).
                size_t newIndices[16]{};
                size_t newCount = 0;
                if (nStates > 0) {
                    if (lastGyroSampleNum == 0) {
                        newIndices[0] = 0;
                        newCount = 1;
                    } else {
                        for (size_t i = nStates; i > 0; --i) {
                            const size_t idx = i - 1;
                            if (states[idx].sampling_number > lastGyroSampleNum) {
                                newIndices[newCount++] = idx;
                            }
                        }
                    }
                    lastGyroSampleNum = states[0].sampling_number;
                }

                if (newCount > 0) {
                    missedGyroPolls = 0;
                    const float batchDtSec =
                        (lastGyroMs > 0)
                            ? std::clamp(static_cast<float>(nowMs - lastGyroMs) / 1000.0f, 0.002f, 0.1f)
                            : 0.008f;
                    lastGyroMs = nowMs;
                    const float perSampleDt = batchDtSec / static_cast<float>(newCount);

                    const GyroTarget target = m_gyroTarget.load();
                    const int sens = m_gyroSensitivityPercent.load();
                    const int antiDeadzone = m_gyroAntiDeadzonePercent.load();
                    const bool invertX = m_gyroInvertX.load();
                    const bool invertY = m_gyroInvertY.load();

                    int32_t sumMouseDx = 0;
                    int32_t sumMouseDy = 0;
                    float lastStepNormX = 0.0f;
                    float lastStepNormY = 0.0f;
                    bool stepRudderLeft = false;
                    bool stepRudderRight = false;
                    GyroSample lastGs{};

                    for (size_t k = 0; k < newCount; ++k) {
                        const auto& s = states[newIndices[k]];
                        const GyroSample gs{
                            s.angular_velocity.x,
                            s.angular_velocity.y,
                            s.angular_velocity.z,
                            s.acceleration.x,
                            s.acceleration.y,
                            s.acceleration.z,
                        };
                        lastGs = gs;
                        const GyroAimOutput step = gyroProc.processSample(
                            gs, gyroActive, target, sens, invertY, perSampleDt, antiDeadzone, invertX);
                        if (gyroActive) {
                            sumMouseDx += step.mouseDx;
                            sumMouseDy += step.mouseDy;
                            lastStepNormX = step.stickNormX;
                            lastStepNormY = step.stickNormY;
                            stepRudderLeft = step.rudderLeft;
                            stepRudderRight = step.rudderRight;
                        }
                    }

                    if (gyroActive) {
                        if (target == GyroTarget::RelativeMouse) {
                            const int16_t dx = static_cast<int16_t>(
                                std::clamp<int32_t>(sumMouseDx, -32767, 32767));
                            const int16_t dy = static_cast<int16_t>(
                                std::clamp<int32_t>(sumMouseDy, -32767, 32767));
                            if (dx != 0 || dy != 0) {
                                sendPkt(buildMouseMoveRelative(
                                    nextSeq(), static_cast<uint64_t>(nowMs), dx, dy));
                            }
                            lastGyroNormX = 0.0f;
                            lastGyroNormY = 0.0f;
                            lastRudderLeft = false;
                            lastRudderRight = false;
                        } else if (isLeftStickGyroTarget(target)) {
                            lastGyroNormX = lastStepNormX;
                            lastGyroNormY = lastStepNormY;
                            mixRightStickWithGyro(cur.lx, cur.ly, lastGyroNormX, lastGyroNormY,
                                                  antiDeadzone, cur.lx, cur.ly);
                            if (target == GyroTarget::FlightStick) {
                                lastRudderLeft = stepRudderLeft;
                                lastRudderRight = stepRudderRight;
                                if (lastRudderLeft) cur.buttons |= kPadLB;
                                if (lastRudderRight) cur.buttons |= kPadRB;
                            } else {
                                lastRudderLeft = false;
                                lastRudderRight = false;
                            }
                        } else {
                            lastGyroNormX = lastStepNormX;
                            lastGyroNormY = lastStepNormY;
                            lastRudderLeft = false;
                            lastRudderRight = false;
                            mixRightStickWithGyro(cur.rx, cur.ry, lastGyroNormX, lastGyroNormY,
                                                  antiDeadzone, cur.rx, cur.ry);
                        }

                        if ((nowMs - lastGyroLogMs) >= 15000) {
                            lastGyroLogMs = nowMs;
                            float ux = 0.0f, uy = 0.0f, uz = 0.0f;
                            float bx = 0.0f, by = 0.0f, bz = 0.0f;
                            float yr = 0.0f, pu = 0.0f;
                            gyroProc.debugState(ux, uy, uz, bx, by, bz, yr, pu);
                            const int logOutX =
                                (target == GyroTarget::RelativeMouse)
                                    ? sumMouseDx
                                    : (isLeftStickGyroTarget(target) ? static_cast<int>(cur.lx)
                                                                     : static_cast<int>(cur.rx));
                            const int logOutY =
                                (target == GyroTarget::RelativeMouse)
                                    ? sumMouseDy
                                    : (isLeftStickGyroTarget(target) ? static_cast<int>(cur.ly)
                                                                     : static_cast<int>(cur.ry));
                            char msg[256];
                            std::snprintf(
                                msg, sizeof(msg),
                                "[Gyro] n=%zu a=(%.2f,%.2f,%.2f) w=(%.3f,%.3f,%.3f) up=(%.2f,%.2f,%.2f) "
                                "bias=(%.3f,%.3f,%.3f) yr=%.3f pu=%.3f adz=%d%% out=(%d,%d)",
                                newCount, lastGs.ax, lastGs.ay, lastGs.az, lastGs.wx, lastGs.wy, lastGs.wz,
                                ux, uy, uz, bx, by, bz, yr, pu, antiDeadzone,
                                logOutX, logOutY);
                            logInfo(msg);
                        }
                    } else {
                        gyroProc.resetAim();
                        lastGyroNormX = 0.0f;
                        lastGyroNormY = 0.0f;
                        lastRudderLeft = false;
                        lastRudderRight = false;
                    }
                } else {
                    ++missedGyroPolls;
                    if (lastGyroMs == 0) {
                        lastGyroMs = nowMs;
                    }
                    const GyroTarget curTarget = m_gyroTarget.load();
                    if (gyroActive && isStickGyroTarget(curTarget)) {
                        // Only decay after >=2 consecutive missed polls to avoid 50Hz phase-jitter sawtooth.
                        if (missedGyroPolls >= 2) {
                            lastGyroNormX *= 0.875f;
                            lastGyroNormY *= 0.875f;
                            if (std::hypot(lastGyroNormX, lastGyroNormY) < RightStickMixer::kHalfAxisStep) {
                                lastGyroNormX = 0.0f;
                                lastGyroNormY = 0.0f;
                            }
                        }
                        if (missedGyroPolls >= 6) {
                            lastRudderLeft = false;
                            lastRudderRight = false;
                            gyroProc.resetAim();
                        }
                        if (isLeftStickGyroTarget(curTarget)) {
                            mixRightStickWithGyro(cur.lx, cur.ly, lastGyroNormX, lastGyroNormY,
                                                  m_gyroAntiDeadzonePercent.load(), cur.lx, cur.ly);
                            if (curTarget == GyroTarget::FlightStick) {
                                if (lastRudderLeft) cur.buttons |= kPadLB;
                                if (lastRudderRight) cur.buttons |= kPadRB;
                            }
                        } else {
                            mixRightStickWithGyro(cur.rx, cur.ry, lastGyroNormX, lastGyroNormY,
                                                  m_gyroAntiDeadzonePercent.load(), cur.rx, cur.ry);
                        }
                    } else if (!gyroActive) {
                        gyroProc.resetAim();
                        lastGyroNormX = 0.0f;
                        lastGyroNormY = 0.0f;
                        lastRudderLeft = false;
                        lastRudderRight = false;
                    }
                }
            } else {
                syncGyroSensor(false, {});
                gyroProc.resetAim();
                lastGyroMs = 0;
                lastGyroSampleNum = 0;
                missedGyroPolls = 0;
                lastGyroNormX = 0.0f;
                lastGyroNormY = 0.0f;
                lastRudderLeft = false;
                lastRudderRight = false;
            }

            const uint16_t vpad1 = m_vpadId.load();
            const uint16_t vpad2 = m_vpadId2.load();
            const bool p2Active = routing.p2Connected() && vpad2 > 0;
            // activeGamepadMask bit0=P1, bit1=P2 (single pad 0x0001 matches Go capture).
            const uint16_t activeGamepadMask = p2Active ? 3U : 1U;

            const bool p1Changed = gamepadChangedSignificantly(cur, lastState);
            if (p1Changed || gyroMode != GyroMode::Off) {
                lastActivityMs = nowMs;
            }
            if (p1Changed || (nowMs - lastSendMs) >= 100) {
                lastState = cur;
                lastSendMs = nowMs;
                if (sendGamepad(nextSeq(), static_cast<uint64_t>(nowMs), vpad1, cur, activeGamepadMask)) {
                    const auto sendUs = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - captureDone).count();
                    const uint64_t clampedSend = static_cast<uint64_t>(std::clamp<int64_t>(sendUs, 1, 999999));
                    sendEmaUs = (sendEmaUs == 0) ? clampedSend : ((sendEmaUs * 7ULL + clampedSend) / 8ULL);
                    m_inputToSendUs.store(static_cast<uint32_t>(sendEmaUs), std::memory_order_relaxed);
                    m_packetsSent.fetch_add(1, std::memory_order_relaxed);
#ifdef LEVELUP_RX_PROFILE
                    if (p1Changed) m_padChanges.fetch_add(1, std::memory_order_relaxed);
                    if (cur.buttons) m_padPressed.fetch_add(1, std::memory_order_relaxed);
#endif
                }
            }

            if (p2Active) {
                const GamepadState cur2 = mapSwitchHidToGamepad(
                    btns2, stL2.x, stL2.y, stR2.x, stR2.y, m_invertStickY.load(), m_swapAbXy.load());
                const bool p2Changed = !wasP2Sending || gamepadChangedSignificantly(cur2, lastState2);
                if (p2Changed) {
                    lastActivityMs = nowMs;
                }
                if (p2Changed || (nowMs - lastSendMs2) >= 100) {
                    lastState2 = cur2;
                    lastSendMs2 = nowMs;
                    wasP2Sending = true;
                    sendGamepad(nextSeq(), static_cast<uint64_t>(nowMs), vpad2, cur2, activeGamepadMask);
                }
            } else if (wasP2Sending) {
                wasP2Sending = false;
                lastState2 = GamepadState{};
                lastSendMs2 = nowMs;
                lastActivityMs = nowMs;
                if (vpad2 > 0) {
                    sendGamepad(nextSeq(), static_cast<uint64_t>(nowMs), vpad2, GamepadState{}, 1);
                }
            }

            if (m_overlayRectDirty.exchange(false, std::memory_order_acq_rel)) {
                std::lock_guard rectLock(m_overlayRectMu);
                cachedOverlayVisible = m_overlayButtonsVisible;
                touchProc.setOverlayRects(m_overlayButtonsVisible, m_overlayLeftBtn, m_overlayRightBtn);
            }
            const TouchMouseMode touchMode = m_touchMouseMode.load();
            touchProc.setMode(touchMode, nowMs, sendPkt, seqFn);

            if (touchMode != TouchMouseMode::Locked || cachedOverlayVisible) {
                if (anyTouchDown || ((touchScanDiv++ % 3) == 0)) {
                    HidTouchScreenState touchState{};
                    TouchPoint pts[2]{};
                    size_t ptCount = 0;
                    if (hidGetTouchScreenStates(&touchState, 1) > 0 && touchState.count > 0) {
                        ptCount = std::min<size_t>(static_cast<size_t>(touchState.count), 2);
                        for (size_t i = 0; i < ptCount; ++i) {
                            pts[i].x = touchState.touches[i].x;
                            pts[i].y = touchState.touches[i].y;
                        }
                    }
                    anyTouchDown = (ptCount > 0);
                    if (anyTouchDown) {
                        lastActivityMs = nowMs;
                    }
                    touchProc.process(pts, ptCount, nowMs, sendPkt, seqFn);
                }
            } else {
                anyTouchDown = false;
            }
        } else {
            syncGyroSensor(false, {});
            gyroProc.resetAim();
            lastGyroMs = 0;
            lastGyroSampleNum = 0;
            missedGyroPolls = 0;
            lastGyroNormX = 0.0f;
            lastGyroNormY = 0.0f;
            lastRudderLeft = false;
            lastRudderRight = false;
            anyTouchDown = false;
            touchProc.reset(nowMs, sendPkt, seqFn);
        }

        if ((nowMs - maxGapResetMs) >= 5000) {
            maxGapResetMs = nowMs;
            maxGapWindowUs = 0;
        }

        // 200Hz (5ms) high-frequency HID polling aligned with Switch IMU native 200Hz cadence;
        // relax to 16ms (~62Hz) when gyro is Off and idle for >= 3000ms (instant wake on any input),
        // or 30ms while pause overlay / virtual keyboard is open.
        const bool pausedNow = m_paused.load();
        const bool idlePowerSave =
            !pausedNow &&
            m_gyroMode.load(std::memory_order_relaxed) == GyroMode::Off &&
            !anyTouchDown &&
            (nowMs - lastActivityMs) >= 3000;
        const auto step = pausedNow
                              ? std::chrono::milliseconds(30)
                              : (idlePowerSave ? std::chrono::milliseconds(16)
                                               : std::chrono::milliseconds(5));
        nextTick += step;
        const auto nowSteady = std::chrono::steady_clock::now();
        if (nextTick + std::chrono::milliseconds(16) < nowSteady) {
            nextTick = nowSteady + step;
        }
        std::unique_lock lock(m_cvMu);
        m_cv.wait_until(lock, nextTick, [this, pausedNow]() {
            return !m_running.load() || m_bgPowerSave.load() || (pausedNow && !m_paused.load());
        });
    }
    syncGyroSensor(false, {});
#else
#if !defined(LEVELUP_HOST_TEST)
    auto sendPkt = [&](const std::vector<uint8_t>& pkt) -> bool {
        SendPacketFn fn;
        {
            std::lock_guard lock(m_cbMu);
            fn = m_sendFn;
        }
        return fn ? fn(pkt) : false;
    };

    // Desktop SDL2/SDL3 Gamepad polling (125Hz, up to 2 players)
    auto readDesktopGamepad = [&](int playerIdx, GamepadState& outState) -> bool {
#if defined(__SDL3__)
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (!ids || playerIdx >= count) {
            if (ids) SDL_free(ids);
            return false;
        }
        SDL_Gamepad* pad = SDL_OpenGamepad(ids[playerIdx]);
        SDL_free(ids);
        if (!pad) return false;

        uint16_t btns = 0;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP))    btns |= kPadDPadUp;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN))  btns |= kPadDPadDown;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT))  btns |= kPadDPadLeft;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) btns |= kPadDPadRight;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START))      btns |= kPadStart;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK))       btns |= kPadBack;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_STICK)) btns |= kPadL3;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK))btns |= kPadR3;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))  btns |= kPadLB;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) btns |= kPadRB;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_GUIDE))      btns |= kPadGuide;

        const bool bA = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
        const bool bB = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
        const bool bX = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST);
        const bool bY = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH);
        if (m_swapAbXy.load()) {
            if (bA) btns |= kPadB;
            if (bB) btns |= kPadA;
            if (bX) btns |= kPadY;
            if (bY) btns |= kPadX;
        } else {
            if (bA) btns |= kPadA;
            if (bB) btns |= kPadB;
            if (bX) btns |= kPadX;
            if (bY) btns |= kPadY;
        }

        const int16_t lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
        const int16_t lyRaw = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
        const int16_t rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
        const int16_t ryRaw = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY);
        const int16_t lt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        const int16_t rt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        SDL_CloseGamepad(pad);

        const bool invY = m_invertStickY.load();
        outState.buttons = btns;
        outState.lx = lx;
        outState.ly = invY ? lyRaw : invertAxis16(lyRaw);
        outState.rx = rx;
        outState.ry = invY ? ryRaw : invertAxis16(ryRaw);
        outState.leftTrigger = static_cast<uint8_t>(std::clamp<int>(lt >> 7, 0, 255));
        outState.rightTrigger = static_cast<uint8_t>(std::clamp<int>(rt >> 7, 0, 255));
        return true;
#else
        int found = 0;
        const int numJoy = SDL_NumJoysticks();
        SDL_GameController* pad = nullptr;
        for (int i = 0; i < numJoy; ++i) {
            if (!SDL_IsGameController(i)) continue;
            if (found == playerIdx) {
                pad = SDL_GameControllerOpen(i);
                break;
            }
            ++found;
        }
        if (!pad) return false;

        uint16_t btns = 0;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP))    btns |= kPadDPadUp;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  btns |= kPadDPadDown;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  btns |= kPadDPadLeft;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) btns |= kPadDPadRight;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START))      btns |= kPadStart;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK))       btns |= kPadBack;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK))  btns |= kPadL3;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) btns |= kPadR3;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  btns |= kPadLB;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) btns |= kPadRB;
        if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_GUIDE))      btns |= kPadGuide;

        const bool bA = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A);
        const bool bB = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B);
        const bool bX = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X);
        const bool bY = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y);
        if (m_swapAbXy.load()) {
            if (bA) btns |= kPadB;
            if (bB) btns |= kPadA;
            if (bX) btns |= kPadY;
            if (bY) btns |= kPadX;
        } else {
            if (bA) btns |= kPadA;
            if (bB) btns |= kPadB;
            if (bX) btns |= kPadX;
            if (bY) btns |= kPadY;
        }

        const int16_t lx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        const int16_t lyRaw = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        const int16_t rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
        const int16_t ryRaw = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
        const int16_t lt = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        const int16_t rt = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        SDL_GameControllerClose(pad);

        const bool invY = m_invertStickY.load();
        outState.buttons = btns;
        outState.lx = lx;
        outState.ly = invY ? lyRaw : invertAxis16(lyRaw);
        outState.rx = rx;
        outState.ry = invY ? ryRaw : invertAxis16(ryRaw);
        outState.leftTrigger = static_cast<uint8_t>(std::clamp<int>(lt >> 7, 0, 255));
        outState.rightTrigger = static_cast<uint8_t>(std::clamp<int>(rt >> 7, 0, 255));
        return true;
#endif
    };

    GamepadState lastState1{};
    GamepadState lastState2{};
    int64_t lastSendMs1 = 0;
    int64_t lastSendMs2 = 0;
    bool wasP2Sending = false;
    int64_t comboStartMs = 0;
    bool comboFired = false;
    auto nextTick = std::chrono::steady_clock::now();

    while (m_running.load()) {
        const int64_t nowMs = unixMillisNow();
        if (!m_paused.load()) {
            GamepadState cur1{};
            readDesktopGamepad(0, cur1);

            const bool backStartHeld =
                (cur1.buttons & (levelup::input::kPadBack | levelup::input::kPadStart)) ==
                (levelup::input::kPadBack | levelup::input::kPadStart);
            const bool allFourHeld =
                backStartHeld &&
                (cur1.buttons & (levelup::input::kPadLB | levelup::input::kPadRB)) ==
                    (levelup::input::kPadLB | levelup::input::kPadRB);

            if (backStartHeld) {
                if (comboStartMs == 0) {
                    comboStartMs = nowMs;
                }
                const bool heldLongEnough = (nowMs - comboStartMs) >= 400;
                if ((allFourHeld || heldLongEnough) && !comboFired) {
                    comboFired = true;
                    OverlayComboFn cb;
                    {
                        std::lock_guard<std::mutex> lk(m_cbMu);
                        cb = m_overlayCb;
                    }
                    if (cb) {
                        cb();
                    }
                }
                if (allFourHeld || comboFired) {
                    cur1.buttons &= ~static_cast<uint16_t>(
                        levelup::input::kPadLB | levelup::input::kPadRB |
                        levelup::input::kPadBack | levelup::input::kPadStart);
                }
            } else {
                comboStartMs = 0;
                comboFired = false;
            }

            GamepadState cur2{};
            const bool p2Connected = m_dualPadAuto.load() && readDesktopGamepad(1, cur2);
            const uint16_t vpad1 = m_vpadId.load();
            const uint16_t vpad2 = m_vpadId2.load();
            const bool p2Active = p2Connected && vpad2 > 0;
            // activeGamepadMask bit0=P1, bit1=P2 (single pad 0x0001 matches Go capture).
            const uint16_t activeGamepadMask = p2Active ? 3U : 1U;

            if (cur1 != lastState1 || (nowMs - lastSendMs1) >= 100) {
                lastState1 = cur1;
                lastSendMs1 = nowMs;
                sendPkt(buildGamepadPacket(nextSeq(), static_cast<uint64_t>(nowMs), vpad1, cur1, activeGamepadMask));
            }
            if (p2Active) {
                if (!wasP2Sending || cur2 != lastState2 || (nowMs - lastSendMs2) >= 100) {
                    lastState2 = cur2;
                    lastSendMs2 = nowMs;
                    wasP2Sending = true;
                    sendPkt(buildGamepadPacket(nextSeq(), static_cast<uint64_t>(nowMs), vpad2, cur2, activeGamepadMask));
                }
            } else if (wasP2Sending) {
                wasP2Sending = false;
                lastState2 = GamepadState{};
                lastSendMs2 = nowMs;
                if (vpad2 > 0) {
                    sendPkt(buildGamepadPacket(nextSeq(), static_cast<uint64_t>(nowMs), vpad2, GamepadState{}, 1));
                }
            }
        }

        nextTick += std::chrono::milliseconds(8);
        const auto nowSteady = std::chrono::steady_clock::now();
        if (nextTick + std::chrono::milliseconds(24) < nowSteady) {
            nextTick = nowSteady + std::chrono::milliseconds(8);
        }
        std::unique_lock lock(m_cvMu);
        m_cv.wait_until(lock, nextTick, [this]() { return !m_running.load(); });
    }
#else
    std::unique_lock lock(m_cvMu);
    m_cv.wait(lock, [this]() { return !m_running.load(); });
#endif
#endif
}

} // namespace levelup::input
