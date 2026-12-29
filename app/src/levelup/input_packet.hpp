#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace levelup::input {

constexpr uint16_t kTypeControl = 518;
constexpr uint16_t kTypeCursor = 1025;
constexpr uint16_t kTypeBeat = 1537;

constexpr uint8_t kMouseModeRelative = 6;
constexpr uint8_t kMouseModeAbsolute = 9;
constexpr uint8_t kMouseButtonDown = 8;
constexpr uint8_t kMouseButtonUp = 9;
constexpr uint8_t kKeyDown = 3;
constexpr uint8_t kKeyUp = 4;
constexpr uint8_t kModShift = 0x01;
constexpr uint8_t kModCtrl = 0x02;
constexpr uint8_t kModAlt = 0x04;
constexpr uint16_t kVkShift = 0x10;
constexpr uint16_t kVkCtrl = 0x11;
constexpr uint16_t kVkAlt = 0x12;
constexpr uint16_t kVkWin = 0x5B;
// YTCX cloud streamer reserves 0x0A / 0x0B for explicit CN / EN IME switching
constexpr uint16_t kVkImeCn = 0x0A;
constexpr uint16_t kVkImeEn = 0x0B;
constexpr uint8_t kMouseLeft = 1;
constexpr uint8_t kMouseMiddle = 2;
constexpr uint8_t kMouseRight = 3;

// Native Nintendo / Switch XInput-compatible button bitmask (matches cloud switch-handheld semantics; DO NOT swap ABXY)
constexpr uint16_t kPadDPadUp = 0x0001;
constexpr uint16_t kPadDPadDown = 0x0002;
constexpr uint16_t kPadDPadLeft = 0x0004;
constexpr uint16_t kPadDPadRight = 0x0008;
constexpr uint16_t kPadStart = 0x0010;
constexpr uint16_t kPadBack = 0x0020;
constexpr uint16_t kPadL3 = 0x0040;
constexpr uint16_t kPadR3 = 0x0080;
constexpr uint16_t kPadLB = 0x0100;
constexpr uint16_t kPadRB = 0x0200;
constexpr uint16_t kPadGuide = 0x0400;
constexpr uint16_t kPadA = 0x1000;
constexpr uint16_t kPadB = 0x2000;
constexpr uint16_t kPadX = 0x4000;
constexpr uint16_t kPadY = 0x8000;

struct GamepadState {
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0;
    uint8_t rightTrigger = 0;
    int16_t lx = 0;
    int16_t ly = 0;
    int16_t rx = 0;
    int16_t ry = 0;

    bool operator==(const GamepadState&) const = default;
};

struct RumbleEvent {
    uint16_t controller = 0;
    uint16_t lowFreq = 0;
    uint16_t highFreq = 0;

    bool operator==(const RumbleEvent&) const = default;
};

std::vector<uint8_t> wrapPacket(const std::vector<uint8_t>& inner, uint16_t ptype);

std::vector<uint8_t> buildHandshakeSession(std::string_view cSessionId);
std::vector<uint8_t> buildHandshake773();
std::vector<uint8_t> buildHandshake775();
std::vector<uint8_t> buildBitrateModePacket(bool vqFirst);
std::vector<uint8_t> buildBitrateLevelPacket(uint32_t level);
std::vector<uint8_t> buildCursorPacket(bool show);
std::vector<uint8_t> buildImeModePacket(bool cloudIme);
std::vector<uint8_t> buildHeartbeatPacket(uint64_t tsMs);

constexpr size_t kGamepadPacketBytes = 54;

void fillGamepadPacket(uint8_t out[kGamepadPacketBytes],
                       uint32_t seq,
                       uint64_t tsMs,
                       uint16_t vpadId,
                       const GamepadState& st,
                       uint16_t activeControllerCount = 1);

std::vector<uint8_t> buildGamepadPacket(uint32_t seq,
                                        uint64_t tsMs,
                                        uint16_t vpadId,
                                        const GamepadState& st,
                                        uint16_t activeControllerCount = 1);

std::vector<uint8_t> buildMouseMoveAbsolute(uint32_t seq, uint64_t tsMs, uint16_t x, uint16_t y);
std::vector<uint8_t> buildMouseMoveRelative(uint32_t seq, uint64_t tsMs, int16_t dx, int16_t dy);
std::vector<uint8_t> buildMouseButton(uint32_t seq, uint64_t tsMs, uint8_t button, bool down);
std::vector<uint8_t> buildMouseScroll(uint32_t seq, uint64_t tsMs, int dir);
std::vector<uint8_t> buildMouseClickAt(uint32_t seq,
                                       uint64_t tsMs,
                                       uint16_t x,
                                       uint16_t y,
                                       uint8_t button,
                                       bool down);
std::vector<uint8_t> buildKeyboardPacket(uint32_t seq,
                                         uint64_t tsMs,
                                         uint16_t vk,
                                         bool down,
                                         uint8_t mod = 0);
std::vector<uint8_t> buildPasteTextPacket(std::string_view utf8Text);

struct AsciiKeyStroke {
    uint16_t vk = 0;
    bool shift = false;
};

/// Map a single ASCII character (0x20..0x7E, '\t', '\n', '\r') to Windows VK + Shift state.
bool mapAsciiCharToVk(char ch, AsciiKeyStroke& out);

/// Return true if utf8Text is non-empty and every character can be mapped to a Windows VK keystroke.
bool isMappableAsciiText(std::string_view utf8Text);

/// Build ordered keyboard down/up packets for pure mappable ASCII text.
/// Returns empty if utf8Text is empty or contains non-mappable/non-ASCII characters.
std::vector<std::vector<uint8_t>> buildAsciiTextKeyboardPackets(
    std::string_view utf8Text,
    const std::function<uint32_t()>& nextSeq,
    uint64_t tsMs);

bool isHeartbeatEcho1537(const uint8_t* data, size_t len, uint64_t* sentTsMsOut = nullptr);
bool parseRumble(const uint8_t* data, size_t len, RumbleEvent& out);

uint16_t scaleMotorTo16(uint16_t raw);
float scaleMotorNorm(uint16_t raw, float userStrength = 1.0f);

} // namespace levelup::input
