#include "levelup/input_packet.hpp"

#include <algorithm>
#include <cstring>

namespace levelup::input {
namespace {

inline void putU16LE(uint8_t* dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline void putU32LE(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[3] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
}

inline void putU32BE(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>((v >> 24U) & 0xFFU);
    dst[1] = static_cast<uint8_t>((v >> 16U) & 0xFFU);
    dst[2] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
    dst[3] = static_cast<uint8_t>(v & 0xFFU);
}

inline void putU64LE(uint8_t* dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFULL);
    }
}

inline uint16_t readU16LE(const uint8_t* src) {
    return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8U);
}

inline uint32_t readU32LE(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8U) |
           (static_cast<uint32_t>(src[2]) << 16U) |
           (static_cast<uint32_t>(src[3]) << 24U);
}

inline uint64_t readU64LE(const uint8_t* src) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(src[i]) << (i * 8);
    }
    return v;
}

void appendTail(std::vector<uint8_t>& inner, uint32_t seq, uint64_t tsMs) {
    const size_t old = inner.size();
    inner.resize(old + 12);
    putU32LE(inner.data() + old, seq);
    putU64LE(inner.data() + old + 4, tsMs);
}

} // namespace

std::vector<uint8_t> wrapPacket(const std::vector<uint8_t>& inner, uint16_t ptype) {
    std::vector<uint8_t> out(8 + inner.size());
    putU16LE(out.data() + 0, ptype);
    putU16LE(out.data() + 2, static_cast<uint16_t>(inner.size() + 4));
    putU32LE(out.data() + 4, static_cast<uint32_t>(inner.size()));
    if (!inner.empty()) {
        std::memcpy(out.data() + 8, inner.data(), inner.size());
    }
    return out;
}

std::vector<uint8_t> buildHandshakeSession(std::string_view cSessionId) {
    std::vector<uint8_t> out(4 + cSessionId.size());
    putU16LE(out.data() + 0, 1792);
    putU16LE(out.data() + 2, static_cast<uint16_t>(cSessionId.size()));
    if (!cSessionId.empty()) {
        std::memcpy(out.data() + 4, cSessionId.data(), cSessionId.size());
    }
    return out;
}

std::vector<uint8_t> buildHandshake773() {
    return {0x05, 0x03, 0x02, 0x00, 0x00, 0x00};
}

std::vector<uint8_t> buildHandshake775() {
    return {0x07, 0x03, 0x01, 0x00, 0x00};
}

std::vector<uint8_t> buildBitrateModePacket(bool vqFirst) {
    const uint8_t mode = vqFirst ? 1 : 0;
    return wrapPacket({0x00, 0x00, 0x00, 0x49, mode}, kTypeCursor);
}

std::vector<uint8_t> buildBitrateLevelPacket(uint32_t level) {
    std::vector<uint8_t> inner(8);
    putU32BE(inner.data() + 0, 64);
    putU32BE(inner.data() + 4, level);
    return wrapPacket(inner, kTypeCursor);
}

std::vector<uint8_t> buildCursorPacket(bool show) {
    const uint8_t state = show ? 1 : 2;
    return wrapPacket({0x00, 0x00, 0x00, 0x44, state}, kTypeCursor);
}

std::vector<uint8_t> buildHeartbeatPacket(uint64_t tsMs) {
    std::vector<uint8_t> inner(8);
    putU64LE(inner.data(), tsMs);
    return wrapPacket(inner, kTypeBeat);
}

void fillGamepadPacket(uint8_t out[kGamepadPacketBytes],
                       uint32_t seq,
                       uint64_t tsMs,
                       uint16_t vpadId,
                       const GamepadState& st,
                       uint16_t activeGamepadMask) {
    // 8-byte wrapPacket header (kTypeControl, innerLen=46) + 46-byte inner = 54 bytes total.
    // Layout follows the physical gamepad capture (GameSir-Nova Lite) and the Go reference
    // implementation go-client/internal/input/input.go:
    //   inner[10..11] = vpadId / controller (assigned per pad, e.g. 1..4)
    //   inner[12..13] = activeGamepadMask (bit0=P1: 0x0001 solo, 0x0003 P1+P2)
    putU16LE(out + 0, kTypeControl);
    putU16LE(out + 2, 50U); // inner.size() + 4
    putU32LE(out + 4, 46U); // inner.size()

    uint8_t* inner = out + 8;
    inner[0] = 0x00;
    inner[1] = 0x00;
    inner[2] = 0x00;
    inner[3] = 0x1E;

    inner[4] = 12;
    inner[5] = 0;
    inner[6] = 0;
    inner[7] = 0;

    inner[8] = 26;
    inner[9] = 0;

    putU16LE(inner + 10, vpadId);
    putU16LE(inner + 12, activeGamepadMask);

    inner[14] = 20;
    inner[15] = 0;

    putU16LE(inner + 16, st.buttons);
    inner[18] = st.leftTrigger;
    inner[19] = st.rightTrigger;

    putU16LE(inner + 20, static_cast<uint16_t>(st.lx));
    putU16LE(inner + 22, static_cast<uint16_t>(st.ly));
    putU16LE(inner + 24, static_cast<uint16_t>(st.rx));
    putU16LE(inner + 26, static_cast<uint16_t>(st.ry));

    inner[28] = 156;
    inner[29] = 0;
    inner[30] = 0;
    inner[31] = 0;

    inner[32] = 85;
    inner[33] = 0;

    putU32LE(inner + 34, seq);
    putU64LE(inner + 38, tsMs);
}

std::vector<uint8_t> buildGamepadPacket(uint32_t seq,
                                        uint64_t tsMs,
                                        uint16_t vpadId,
                                        const GamepadState& st,
                                        uint16_t activeGamepadMask) {
    std::vector<uint8_t> out(kGamepadPacketBytes);
    fillGamepadPacket(out.data(), seq, tsMs, vpadId, st, activeGamepadMask);
    return out;
}

std::vector<uint8_t> buildMouseMoveAbsolute(uint32_t seq, uint64_t tsMs, uint16_t x, uint16_t y) {
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x08, kMouseModeAbsolute, 0, 0, 0,
        static_cast<uint8_t>(x >> 8U), static_cast<uint8_t>(x & 0xFFU),
        static_cast<uint8_t>(y >> 8U), static_cast<uint8_t>(y & 0xFFU),
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildMouseMoveRelative(uint32_t seq, uint64_t tsMs, int16_t dx, int16_t dy) {
    const uint16_t ux = static_cast<uint16_t>(dx);
    const uint16_t uy = static_cast<uint16_t>(dy);
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x08, kMouseModeRelative, 0, 0, 0,
        static_cast<uint8_t>(ux >> 8U), static_cast<uint8_t>(ux & 0xFFU),
        static_cast<uint8_t>(uy >> 8U), static_cast<uint8_t>(uy & 0xFFU),
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildMouseButton(uint32_t seq, uint64_t tsMs, uint8_t button, bool down) {
    const uint8_t action = down ? kMouseButtonDown : kMouseButtonUp;
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x05, action, 0x00, 0x00, 0x00, button,
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildMouseScroll(uint32_t seq, uint64_t tsMs, int dir) {
    const uint16_t step = static_cast<uint16_t>(dir > 0 ? int16_t{120} : int16_t{-120});
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x0A, 0x0A, 0x00, 0x00, 0x00,
        static_cast<uint8_t>(step >> 8U), static_cast<uint8_t>(step & 0xFFU),
        0x00, 0x00, 0x00, 0x00,
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildMouseClickAt(uint32_t seq,
                                       uint64_t tsMs,
                                       uint16_t x,
                                       uint16_t y,
                                       uint8_t button,
                                       bool down) {
    const uint8_t stage = down ? 8 : 9;
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x23, 0x01, button, stage, 0x09,
        static_cast<uint8_t>(x >> 8U), static_cast<uint8_t>(x & 0xFFU),
        static_cast<uint8_t>(y >> 8U), static_cast<uint8_t>(y & 0xFFU),
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildKeyboardPacket(uint32_t seq,
                                         uint64_t tsMs,
                                         uint16_t vk,
                                         bool down,
                                         uint8_t mod) {
    const uint8_t action = down ? kKeyDown : kKeyUp;
    std::vector<uint8_t> inner = {
        0x00, 0x00, 0x00, 0x0A, action, 0x00, 0x00, 0x00, 0x00,
        static_cast<uint8_t>(vk & 0xFFU), static_cast<uint8_t>(vk >> 8U), mod, 0x00, 0x00,
    };
    appendTail(inner, seq, tsMs);
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildPasteTextPacket(std::string_view utf8Text) {
    std::vector<uint8_t> inner(4 + utf8Text.size());
    putU32BE(inner.data(), 50U);
    if (!utf8Text.empty()) {
        std::memcpy(inner.data() + 4, utf8Text.data(), utf8Text.size());
    }
    return wrapPacket(inner, kTypeControl);
}

std::vector<uint8_t> buildImeModePacket(bool cloudIme) {
    const uint8_t mode = cloudIme ? 1 : 0;
    return wrapPacket({0x00, 0x00, 0x00, 0x30, mode}, kTypeControl);
}

bool mapAsciiCharToVk(char ch, AsciiKeyStroke& out) {
    const unsigned char u = static_cast<unsigned char>(ch);
    if (u >= 'a' && u <= 'z') {
        out = {static_cast<uint16_t>('A' + (u - 'a')), false};
        return true;
    }
    if (u >= 'A' && u <= 'Z') {
        out = {static_cast<uint16_t>(u), true};
        return true;
    }
    if (u >= '0' && u <= '9') {
        out = {static_cast<uint16_t>(u), false};
        return true;
    }

    struct SymMap {
        char ch;
        uint16_t vk;
        bool shift;
    };
    static constexpr SymMap kSymTable[] = {
        {' ', 0x20, false},  {'\t', 0x09, false}, {'\n', 0x0D, false}, {'\r', 0x0D, false},
        {'!', 0x31, true},   {'@', 0x32, true},   {'#', 0x33, true},   {'$', 0x34, true},
        {'%', 0x35, true},   {'^', 0x36, true},   {'&', 0x37, true},   {'*', 0x38, true},
        {'(', 0x39, true},   {')', 0x30, true},   {';', 0xBA, false},  {':', 0xBA, true},
        {'=', 0xBB, false},  {'+', 0xBB, true},   {',', 0xBC, false},  {'<', 0xBC, true},
        {'-', 0xBD, false},  {'_', 0xBD, true},   {'.', 0xBE, false},  {'>', 0xBE, true},
        {'/', 0xBF, false},  {'?', 0xBF, true},   {'`', 0xC0, false},  {'~', 0xC0, true},
        {'[', 0xDB, false},  {'{', 0xDB, true},   {'\\', 0xDC, false}, {'|', 0xDC, true},
        {']', 0xDD, false},  {'}', 0xDD, true},   {'\'', 0xDE, false}, {'"', 0xDE, true},
    };
    for (const auto& entry : kSymTable) {
        if (entry.ch == ch) {
            out = {entry.vk, entry.shift};
            return true;
        }
    }
    return false;
}

bool isMappableAsciiText(std::string_view utf8Text) {
    if (utf8Text.empty()) {
        return false;
    }
    AsciiKeyStroke stroke;
    for (const char ch : utf8Text) {
        if (!mapAsciiCharToVk(ch, stroke)) {
            return false;
        }
    }
    return true;
}

std::vector<std::vector<uint8_t>> buildAsciiTextKeyboardPackets(
    std::string_view utf8Text,
    const std::function<uint32_t()>& nextSeq,
    uint64_t tsMs) {
    std::vector<std::vector<uint8_t>> packets;
    if (!nextSeq || !isMappableAsciiText(utf8Text)) {
        return packets;
    }
    packets.reserve(utf8Text.size() * 2);
    for (size_t i = 0; i < utf8Text.size(); ++i) {
        const char ch = utf8Text[i];
        // Collapse CRLF into a single Return keystroke.
        if (ch == '\r' && (i + 1) < utf8Text.size() && utf8Text[i + 1] == '\n') {
            continue;
        }
        AsciiKeyStroke stroke;
        if (!mapAsciiCharToVk(ch, stroke)) {
            packets.clear();
            return packets;
        }
        if (stroke.shift) {
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, kVkShift, true, kModShift));
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, stroke.vk, true, kModShift));
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, stroke.vk, false, kModShift));
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, kVkShift, false, 0));
        } else {
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, stroke.vk, true, 0));
            packets.push_back(buildKeyboardPacket(nextSeq(), tsMs, stroke.vk, false, 0));
        }
    }
    return packets;
}

bool isHeartbeatEcho1537(const uint8_t* data, size_t len, uint64_t* sentTsMsOut) {
    if (!data || len != 16 || data[0] != 0x01 || data[1] != 0x06) {
        return false;
    }
    if (sentTsMsOut) {
        *sentTsMsOut = readU64LE(data + 8);
    }
    return true;
}

bool parseRumble(const uint8_t* data, size_t len, RumbleEvent& out) {
    if (!data || len < 14) {
        return false;
    }
    if (readU16LE(data + 0) != kTypeControl) {
        return false;
    }
    if (readU32LE(data + 4) != 31U) {
        return false;
    }
    out.controller = readU16LE(data + 8);
    out.lowFreq = readU16LE(data + 10);
    out.highFreq = readU16LE(data + 12);
    return true;
}

uint16_t scaleMotorTo16(uint16_t raw) {
    if (raw <= 255) {
        return static_cast<uint16_t>(raw * 257U);
    }
    return raw;
}

float scaleMotorNorm(uint16_t raw, float userStrength) {
    const float clampedStrength = std::clamp(userStrength, 0.0f, 1.0f);
    const float base = static_cast<float>(scaleMotorTo16(raw)) / 65535.0f;
    return std::clamp(base * clampedStrength, 0.0f, 1.0f);
}

} // namespace levelup::input
