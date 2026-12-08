#include "levelup/input_packet.hpp"
#include "levelup/rumble_switch.hpp"
#include "levelup/switch_input_bridge.hpp"

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

using namespace levelup::input;

namespace {

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) |
           (static_cast<uint32_t>(p[3]) << 24U);
}

uint64_t readU64LE(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (i * 8);
    }
    return v;
}

} // namespace

int main() {
    // 1. ParseRumble valid cases matching go-client/internal/input/input_test.go byte-for-byte
    {
        const uint8_t p1[] = {0x06, 0x02, 0x0A, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x01, 0x00, 0xCC, 0x00, 0xCC, 0x00};
        RumbleEvent ev;
        assert(parseRumble(p1, sizeof(p1), ev));
        assert(ev.controller == 1 && ev.lowFreq == 204 && ev.highFreq == 204);

        const uint8_t pStop[] = {0x06, 0x02, 0x0A, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
        assert(parseRumble(pStop, sizeof(pStop), ev));
        assert(ev.controller == 1 && ev.lowFreq == 0 && ev.highFreq == 0);

        const uint8_t pAsym[] = {0x06, 0x02, 0x0A, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x02, 0x00, 0xFF, 0x00, 0x80, 0x00};
        assert(parseRumble(pAsym, sizeof(pAsym), ev));
        assert(ev.controller == 2 && ev.lowFreq == 255 && ev.highFreq == 128);
    }

    // 2. ParseRumble reject cases matching Go tests
    {
        RumbleEvent ev;
        const uint8_t cShort[] = {0x06, 0x02, 0x0A, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x01};
        const uint8_t cEcho1537[] = {0x01, 0x06, 0x0C, 0x00, 0x08, 0x00, 0x00, 0x00, 0x01, 0x00, 0, 0, 0, 0, 0, 0};
        const uint8_t cSub30[] = {0x06, 0x02, 0x0A, 0x00, 0x1E, 0x00, 0x00, 0x00, 0x01, 0x00, 0xCC, 0x00, 0xCC, 0x00};
        const uint8_t cType7[] = {0x07, 0x02, 0x0A, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x01, 0x00, 0xCC, 0x00, 0xCC, 0x00};
        assert(!parseRumble(cShort, sizeof(cShort), ev));
        assert(!parseRumble(cEcho1537, sizeof(cEcho1537), ev));
        assert(!parseRumble(cSub30, sizeof(cSub30), ev));
        assert(!parseRumble(cType7, sizeof(cType7), ev));

        uint64_t echoTs = 0;
        assert(isHeartbeatEcho1537(cEcho1537, sizeof(cEcho1537), &echoTs));
    }

    // 3. ScaleMotorTo16 + ScaleMotorNorm proportional [0..1]
    {
        assert(scaleMotorTo16(0) == 0);
        assert(scaleMotorTo16(1) == 257);
        assert(scaleMotorTo16(128) == 32896);
        assert(scaleMotorTo16(204) == 52428);
        assert(scaleMotorTo16(255) == 65535);
        assert(scaleMotorTo16(40000) == 40000);

        assert(std::fabs(scaleMotorNorm(0, 1.0f) - 0.0f) < 1e-6f);
        assert(std::fabs(scaleMotorNorm(255, 1.0f) - 1.0f) < 1e-5f);
        assert(std::fabs(scaleMotorNorm(255, 0.5f) - 0.5f) < 1e-5f);
        assert(std::fabs(scaleMotorNorm(204, 1.0f) - 0.8f) < 1e-3f);
    }

    // 4. Control DC handshakes & exact 46-byte inner (54-byte wrapped) gamepad layout
    {
        const auto hs = buildHandshakeSession("csess-xyz");
        assert(readU16LE(hs.data()) == 1792);
        assert(readU16LE(hs.data() + 2) == 9);
        assert(std::memcmp(hs.data() + 4, "csess-xyz", 9) == 0);

        const auto vq = buildBitrateModePacket(true);
        assert(vq.size() == 13);
        assert(readU16LE(vq.data()) == 1025);
        assert(vq[11] == 0x49 && vq[12] == 0x01);

        const GamepadState st = mapSwitchHidToGamepad(
            nxhid::kA | nxhid::kR | nxhid::kZR | nxhid::kPlus,
            1234, 5678, -4321, -8765, false, false);
        // Nintendo ABXY direct passthrough (A stays 0x1000, NO Xbox swap)
        assert((st.buttons & kPadA) != 0);
        assert((st.buttons & kPadB) == 0);
        assert((st.buttons & kPadRB) != 0);
        assert((st.buttons & kPadStart) != 0);
        assert(st.leftTrigger == 0 && st.rightTrigger == 255);
        assert(st.lx == 1234 && st.ly == 5678 && st.rx == -4321 && st.ry == -8765);

        // Xbox layout swap (A<->B, X<->Y)
        const GamepadState stXbox = mapSwitchHidToGamepad(
            nxhid::kA | nxhid::kX, 0, 0, 0, 0, false, true);
        assert((stXbox.buttons & kPadB) != 0); // Switch A -> Xbox B
        assert((stXbox.buttons & kPadA) == 0);
        assert((stXbox.buttons & kPadY) != 0); // Switch X -> Xbox Y
        assert((stXbox.buttons & kPadX) == 0);

        const auto pkt = buildGamepadPacket(77, 1700000000123ULL, 2, st);
        assert(pkt.size() == 54); // 8-byte wrapper + 46-byte inner
        assert(readU16LE(pkt.data() + 0) == kTypeControl);
        assert(readU16LE(pkt.data() + 2) == 50); // innerLen + 4
        assert(readU32LE(pkt.data() + 4) == 46); // innerLen
        // Verify inner layout offsets from Android lp-sdk PacketCreator.a
        assert(pkt[8] == 0x00 && pkt[11] == 0x1E);
        assert(readU16LE(pkt.data() + 18) == 1);          // activeControllerCount = 1
        assert(readU16LE(pkt.data() + 20) == 2);          // vpadId = 2
        assert(readU16LE(pkt.data() + 24) == st.buttons); // buttons
        assert(pkt[26] == 0 && pkt[27] == 255);           // LT/RT
        assert(readU32LE(pkt.data() + 42) == 77);         // seq LE
        assert(readU64LE(pkt.data() + 46) == 1700000000123ULL);
    }

    // 5. RumbleCoalescer: start edge, 16ms coalesce, dedup, stop edge, 3s idle watchdog
    {
        RumbleCoalescer rc;
        float low = -1.0f, high = -1.0f;

        // Start edge -> immediate urgent=true and tick emits at t=100
        assert(rc.submit(204, 102, 100) == true);
        assert(rc.tick(100, low, high) == true);
        assert(std::fabs(low - (204.0f / 255.0f)) < 1e-3f);
        assert(std::fabs(high - (102.0f / 255.0f)) < 1e-3f);

        // Coalesce burst 5ms later -> NOT emitted yet until 16ms elapsed
        assert(rc.submit(255, 255, 105) == false);
        assert(rc.tick(108, low, high) == false);
        assert(rc.submit(128, 64, 112) == false);
        assert(rc.tick(116, low, high) == true); // 116 - 100 = 16ms -> emits coalesced latest!
        assert(std::fabs(low - (128.0f / 255.0f)) < 1e-3f);

        // Dedup: identical active state emits nothing
        assert(rc.tick(150, low, high) == false);

        // Stop edge (0/0) -> immediate wakeup and emits 0 even if <16ms since last
        assert(rc.submit(0, 0, 120) == true);
        assert(rc.tick(120, low, high) == true);
        assert(low == 0.0f && high == 0.0f);

        // Failsafe 3000ms idle watchdog: start at 1000, no stop packet arrives -> auto-zeros at 4000
        assert(rc.submit(200, 200, 1000) == true);
        assert(rc.tick(1000, low, high) == true && low > 0.5f);
        assert(rc.tick(3999, low, high) == false);
        assert(rc.tick(4000, low, high) == true && low == 0.0f && high == 0.0f);
    }

    // 6. Mouse relative/button/scroll, keyboard & UTF-8 paste packets
    {
        // MouseMoveRelative(-12, 34) -> type 518, inner 24: [00 00 00 08][06 00 00 00][FF F4][00 22][seq][ts]
        const auto rel = buildMouseMoveRelative(5, 1700000000001ULL, -12, 34);
        assert(rel.size() == 32);
        assert(readU16LE(rel.data()) == kTypeControl);
        assert(readU32LE(rel.data() + 4) == 24);
        assert(rel[11] == 0x08 && rel[12] == kMouseModeRelative);
        assert(rel[16] == 0xFF && rel[17] == 0xF4); // -12 BE
        assert(rel[18] == 0x00 && rel[19] == 0x22); // +34 BE
        assert(readU32LE(rel.data() + 20) == 5);

        // MouseButton(Right, down=true) -> type 518, inner 21: [00 00 00 05][08][00 00 00][03][seq][ts]
        const auto btn = buildMouseButton(6, 1700000000002ULL, kMouseRight, true);
        assert(btn.size() == 29);
        assert(readU32LE(btn.data() + 4) == 21);
        assert(btn[11] == 0x05 && btn[12] == kMouseButtonDown && btn[16] == kMouseRight);

        // MouseScroll(+1) -> type 518, inner 26: [00 00 00 0A][0A][00 00 00][00 78][00 00 00 00][seq][ts]
        const auto scr = buildMouseScroll(7, 1700000000003ULL, 1);
        assert(scr.size() == 34);
        assert(readU32LE(scr.data() + 4) == 26);
        assert(scr[11] == 0x0A && scr[12] == 0x0A);
        assert(scr[16] == 0x00 && scr[17] == 0x78); // +120 BE

        // Keyboard(0x41='A', down=true, mod=1) -> type 518, inner 26
        const auto kb = buildKeyboardPacket(8, 1700000000004ULL, 0x41, true, 1);
        assert(kb.size() == 34);
        assert(readU32LE(kb.data() + 4) == 26);
        assert(kb[11] == 0x0A && kb[12] == kKeyDown);
        assert(readU16LE(kb.data() + 17) == 0x41);
        assert(kb[19] == 1);

        // PasteText("你好") -> type 518, inner 4 + 6 = 10: [00 00 00 32]["你好" UTF-8]
        const std::string utf8 = "\xE4\xBD\xA0\xE5\xA5\xBD";
        const auto paste = buildPasteTextPacket(utf8);
        assert(paste.size() == 8 + 4 + utf8.size());
        assert(readU16LE(paste.data()) == kTypeControl);
        assert(readU32LE(paste.data() + 4) == 4 + utf8.size());
        assert(paste[8] == 0x00 && paste[9] == 0x00 && paste[10] == 0x00 && paste[11] == 0x32);
        assert(std::memcmp(paste.data() + 12, utf8.data(), utf8.size()) == 0);
    }

    // 7. TouchMouseProcessor: Click mode, Trackpad mode, and overlay button suppression
    {
        std::vector<std::vector<uint8_t>> sent;
        uint32_t seq = 0;
        auto sendFn = [&sent](const std::vector<uint8_t>& pkt) {
            sent.push_back(pkt);
            return true;
        };
        auto seqFn = [&seq]() { return ++seq; };

        TouchMouseProcessor proc;
        proc.setOverlayRects(true,
                             TouchHitRect{16.0f, 16.0f, 136.0f, 44.0f},
                             TouchHitRect{1108.0f, 16.0f, 156.0f, 44.0f});

        // Touch inside visible overlay button is suppressed
        TouchPoint btnTouch{30, 30};
        proc.process(&btnTouch, 1, 1000, sendFn, seqFn);
        proc.process(&btnTouch, 1, 1020, sendFn, seqFn);
        proc.process(nullptr, 0, 1050, sendFn, seqFn);
        assert(sent.empty());

        // Click mode: down -> moveAbs + clickAt(down), up -> clickAt(up)
        TouchPoint p1{640, 360};
        proc.process(&p1, 1, 1100, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][12] == kMouseModeAbsolute);
        assert(sent[1][11] == 0x23 && sent[1][14] == kMouseButtonDown);
        proc.process(nullptr, 0, 1150, sendFn, seqFn);
        assert(sent.size() == 3);
        assert(sent[2][11] == 0x23 && sent[2][14] == kMouseButtonUp);

        // Trackpad mode: single-finger drag emits relative move, no click
        sent.clear();
        proc.setMode(TouchMouseMode::Trackpad, 1200, sendFn, seqFn);
        TouchPoint tpStart{500, 400};
        TouchPoint tpMove{520, 410};
        proc.process(&tpStart, 1, 1210, sendFn, seqFn);
        assert(sent.empty());
        proc.process(&tpMove, 1, 1230, sendFn, seqFn);
        assert(sent.size() == 1);
        assert(sent[0][12] == kMouseModeRelative);
        proc.process(nullptr, 0, 1250, sendFn, seqFn);
        assert(sent.size() == 1); // dragged -> no left click on release

        // Trackpad mode: single-finger quick tap -> left click down + up
        sent.clear();
        TouchPoint tapPt{600, 400};
        proc.process(&tapPt, 1, 1300, sendFn, seqFn);
        proc.process(nullptr, 0, 1380, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][11] == 0x05 && sent[0][12] == kMouseButtonDown && sent[0][16] == kMouseLeft);
        assert(sent[1][11] == 0x05 && sent[1][12] == kMouseButtonUp && sent[1][16] == kMouseLeft);

        // Trackpad mode: two-finger tap -> right click down + up
        sent.clear();
        TouchPoint twoPts[2] = {{600, 400}, {650, 400}};
        proc.process(twoPts, 2, 1500, sendFn, seqFn);
        proc.process(nullptr, 0, 1580, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][11] == 0x05 && sent[0][12] == kMouseButtonDown && sent[0][16] == kMouseRight);
        assert(sent[1][11] == 0x05 && sent[1][12] == kMouseButtonUp && sent[1][16] == kMouseRight);

        // Locked mode: single tap, drag, two-finger tap/scroll emit nothing
        sent.clear();
        proc.setMode(TouchMouseMode::Locked, 1600, sendFn, seqFn);
        proc.process(&tapPt, 1, 1610, sendFn, seqFn);
        proc.process(&tpMove, 1, 1630, sendFn, seqFn);
        proc.process(nullptr, 0, 1660, sendFn, seqFn);
        TouchPoint twoScroll[2] = {{600, 460}, {650, 460}};
        proc.process(twoPts, 2, 1700, sendFn, seqFn);
        proc.process(twoScroll, 2, 1720, sendFn, seqFn);
        proc.process(nullptr, 0, 1760, sendFn, seqFn);
        assert(sent.empty());

        // Switching Locked -> Click mid-touch suppresses stray clicks until lift
        proc.process(&tapPt, 1, 1800, sendFn, seqFn);
        proc.setMode(TouchMouseMode::Click, 1810, sendFn, seqFn);
        proc.process(&tapPt, 1, 1820, sendFn, seqFn);
        assert(sent.empty());
        proc.process(nullptr, 0, 1840, sendFn, seqFn);
        assert(sent.empty());
        proc.process(&p1, 1, 1860, sendFn, seqFn);
        assert(sent.size() == 2);

        // Switching Click -> Locked mid-touch cleanly releases left mouse button
        sent.clear();
        proc.setMode(TouchMouseMode::Locked, 1900, sendFn, seqFn);
        assert(sent.size() == 1);
        assert(sent[0][11] == 0x23 && sent[0][14] == kMouseButtonUp);
        proc.process(&p1, 1, 1910, sendFn, seqFn);
        assert(sent.size() == 1);
        proc.process(nullptr, 0, 1930, sendFn, seqFn);
        assert(sent.size() == 1);
    }

    // 8. Pure ASCII -> buildKeyboardPacket sequence; non-ASCII rejected for fallback to PasteText
    {
        AsciiKeyStroke st;
        assert(mapAsciiCharToVk('a', st) && st.vk == 'A' && !st.shift);
        assert(mapAsciiCharToVk('Z', st) && st.vk == 'Z' && st.shift);
        assert(mapAsciiCharToVk('5', st) && st.vk == '5' && !st.shift);
        assert(mapAsciiCharToVk('!', st) && st.vk == '1' && st.shift);
        assert(mapAsciiCharToVk('_', st) && st.vk == 0xBD && st.shift);
        assert(mapAsciiCharToVk('\n', st) && st.vk == 0x0D && !st.shift);
        assert(!mapAsciiCharToVk('\xE4', st));

        // Every printable ASCII 0x20..0x7E must be mappable
        for (int c = 0x20; c <= 0x7E; ++c) {
            assert(mapAsciiCharToVk(static_cast<char>(c), st));
        }

        assert(!isMappableAsciiText(""));
        assert(isMappableAsciiText("Ab1! \r\n"));
        assert(!isMappableAsciiText("hi你好"));

        uint32_t seq = 100;
        auto nextSeq = [&seq]() { return ++seq; };

        // "aB\r\n" -> 'a'(2) + 'B'(4 with Shift) + '\n'(2, CRLF collapsed) = 8 packets
        const auto pkts = buildAsciiTextKeyboardPackets("aB\r\n", nextSeq, 1700000000123ULL);
        assert(pkts.size() == 8);
        assert(seq == 108);

        // 'a': VK 'A' down/up, mod=0
        assert(pkts[0][12] == kKeyDown && readU16LE(pkts[0].data() + 17) == 'A' && pkts[0][19] == 0);
        assert(pkts[1][12] == kKeyUp && readU16LE(pkts[1].data() + 17) == 'A' && pkts[1][19] == 0);

        // 'B': Shift down, 'B' down, 'B' up, Shift up
        assert(pkts[2][12] == kKeyDown && readU16LE(pkts[2].data() + 17) == kVkShift && pkts[2][19] == kModShift);
        assert(pkts[3][12] == kKeyDown && readU16LE(pkts[3].data() + 17) == 'B' && pkts[3][19] == kModShift);
        assert(pkts[4][12] == kKeyUp && readU16LE(pkts[4].data() + 17) == 'B' && pkts[4][19] == kModShift);
        assert(pkts[5][12] == kKeyUp && readU16LE(pkts[5].data() + 17) == kVkShift && pkts[5][19] == 0);

        // '\n': VK_RETURN down/up
        assert(pkts[6][12] == kKeyDown && readU16LE(pkts[6].data() + 17) == 0x0D && pkts[6][19] == 0);
        assert(pkts[7][12] == kKeyUp && readU16LE(pkts[7].data() + 17) == 0x0D && pkts[7][19] == 0);

        // Non-ASCII returns empty so caller falls back to buildPasteTextPacket
        assert(buildAsciiTextKeyboardPackets("你好", nextSeq, 1700000000123ULL).empty());
        assert(buildAsciiTextKeyboardPackets("abc中文", nextSeq, 1700000000123ULL).empty());
    }

    // 9. TotK-style World/Player Space gyro aiming + bias calibration
    {
        auto runStateless = [](const GyroSample& s, GyroTarget target, bool invertY = false) {
            float ax = 0.0f;
            float ay = 0.0f;
            return computeGyroAim(s, target, 100, invertY, 0.016f, ax, ay);
        };

        // 9a. Flat face-up (accel = (0, 0, -1)): turn right -> wz < 0, turn left -> wz > 0
        {
            const GyroSample flatRight{0.0f, 0.0f, -0.2f, 0.0f, 0.0f, -1.0f};
            const GyroSample flatLeft{0.0f, 0.0f, 0.2f, 0.0f, 0.0f, -1.0f};
            const auto sr = runStateless(flatRight, GyroTarget::RightStick);
            const auto sl = runStateless(flatLeft, GyroTarget::RightStick);
            const auto mr = runStateless(flatRight, GyroTarget::RelativeMouse);
            const auto ml = runStateless(flatLeft, GyroTarget::RelativeMouse);
            assert(sr.stickDx > 0 && sl.stickDx < 0);
            assert(sr.stickDx == -sl.stickDx);
            assert(sr.stickDy == 0 && sl.stickDy == 0);
            assert(mr.mouseDx > 0 && ml.mouseDx < 0);
            assert(mr.mouseDx == -ml.mouseDx);
            assert(mr.mouseDy == 0 && ml.mouseDy == 0);
        }

        // 9b. Upright facing player (accel = (0, -1, 0)): turn right -> wy < 0, turn left -> wy > 0
        {
            const GyroSample upRight{0.0f, -0.2f, 0.0f, 0.0f, -1.0f, 0.0f};
            const GyroSample upLeft{0.0f, 0.2f, 0.0f, 0.0f, -1.0f, 0.0f};
            const auto sr = runStateless(upRight, GyroTarget::RightStick);
            const auto sl = runStateless(upLeft, GyroTarget::RightStick);
            const auto mr = runStateless(upRight, GyroTarget::RelativeMouse);
            const auto ml = runStateless(upLeft, GyroTarget::RelativeMouse);
            assert(sr.stickDx > 0 && sl.stickDx < 0);
            assert(sr.stickDx == -sl.stickDx);
            assert(mr.mouseDx > 0 && ml.mouseDx < 0);
            assert(mr.mouseDx == -ml.mouseDx);
        }

        // 9c. Handheld 45 deg (accel = (0, -0.7071, -0.7071)): world-vertical turn right/left
        {
            const float invSqrt2 = 0.70710678f;
            const GyroSample hhRight{0.0f, -0.14142136f, -0.14142136f, 0.0f, -invSqrt2, -invSqrt2};
            const GyroSample hhLeft{0.0f, 0.14142136f, 0.14142136f, 0.0f, -invSqrt2, -invSqrt2};
            const auto sr = runStateless(hhRight, GyroTarget::RightStick);
            const auto sl = runStateless(hhLeft, GyroTarget::RightStick);
            const auto mr = runStateless(hhRight, GyroTarget::RelativeMouse);
            const auto ml = runStateless(hhLeft, GyroTarget::RelativeMouse);
            assert(sr.stickDx > 0 && sl.stickDx < 0);
            assert(sr.stickDx == -sl.stickDx);
            assert(mr.mouseDx > 0 && ml.mouseDx < 0);
            assert(mr.mouseDx == -ml.mouseDx);
        }

        // 9d. Pitch up/down & invertY & zero pitch-to-yaw cross-talk even when side-tilted
        {
            const GyroSample pitchUpTilted{0.2f, 0.0f, 0.0f, 0.3f, -0.65f, -0.65f};
            const GyroSample pitchDownTilted{-0.2f, 0.0f, 0.0f, 0.3f, -0.65f, -0.65f};
            const auto su = runStateless(pitchUpTilted, GyroTarget::RightStick, false);
            const auto sd = runStateless(pitchDownTilted, GyroTarget::RightStick, false);
            const auto mu = runStateless(pitchUpTilted, GyroTarget::RelativeMouse, false);
            const auto md = runStateless(pitchDownTilted, GyroTarget::RelativeMouse, false);
            assert(su.stickDy > 0 && sd.stickDy < 0 && su.stickDx == 0 && sd.stickDx == 0);
            assert(mu.mouseDy < 0 && md.mouseDy > 0 && mu.mouseDx == 0 && md.mouseDx == 0);

            const auto suInv = runStateless(pitchUpTilted, GyroTarget::RightStick, true);
            const auto muInv = runStateless(pitchUpTilted, GyroTarget::RelativeMouse, true);
            assert(suInv.stickDy == sd.stickDy && muInv.mouseDy == md.mouseDy);
        }

        // 9e. Player Space relaxation at 45 deg handheld vs perpendicular roll
        {
            const float invSqrt2 = 0.70710678f;
            const float wMag = 0.2f;
            // Pure world-vertical right turn at 45 deg: (wy, wz) = (-w/sqrt2, -w/sqrt2)
            const GyroSample pureWorldRight{0.0f, -wMag * invSqrt2, -wMag * invSqrt2, 0.0f, -invSqrt2, -invSqrt2};
            // Wrist turn 35 deg off world-vertical (in the wy/wz plane): cos(35°) ≈ 0.81915, sin(35°) ≈ 0.57358
            // SDL (gy, gz) = (wz, -wy) -> up=(0, +0.7071, -0.7071), perp=(0, +0.7071, +0.7071)
            // right-turn dir in (gy, gz) is (-0.7071, +0.7071); rotated 35 deg gives:
            const float c35 = 0.819152f;
            const float s35 = 0.573576f;
            const float gy35 = wMag * (-invSqrt2 * c35 + invSqrt2 * s35);
            const float gz35 = wMag * (invSqrt2 * c35 + invSqrt2 * s35);
            const GyroSample wrist35Right{0.0f, -gz35, gy35, 0.0f, -invSqrt2, -invSqrt2};

            const auto sPure = runStateless(pureWorldRight, GyroTarget::RightStick);
            const auto sWrist35 = runStateless(wrist35Right, GyroTarget::RightStick);
            const auto mPure = runStateless(pureWorldRight, GyroTarget::RelativeMouse);
            const auto mWrist35 = runStateless(wrist35Right, GyroTarget::RelativeMouse);
            // Because 1.41 * cos(35°) ≈ 1.155 > 1.0, Player Space preserves full magnitude!
            assert(sWrist35.stickDx == sPure.stickDx);
            assert(mWrist35.mouseDx == mPure.mouseDx);

            // Pure perpendicular roll at 45 deg (worldYaw == 0): wy = +0.15, wz = -0.15 -> gy=-0.15, gz=-0.15
            const GyroSample purePerpRoll{0.0f, 0.15f, -0.15f, 0.0f, -invSqrt2, -invSqrt2};
            const auto sPerp = runStateless(purePerpRoll, GyroTarget::RightStick);
            const auto mPerp = runStateless(purePerpRoll, GyroTarget::RelativeMouse);
            assert(sPerp.stickDx == 0 && mPerp.mouseDx == 0);
        }

        // 9f. GyroAimProcessor stationary zero-bias calibration & symmetric left/right response
        {
            GyroAimProcessor proc;
            const float biasZ = 0.025f; // constant resting bias on Z
            const GyroSample idleSample{0.0f, 0.0f, biasZ, 0.0f, 0.0f, -1.0f};
            for (int i = 0; i < 120; ++i) {
                (void)proc.processSample(idleSample, false, GyroTarget::RightStick, 100, false, 0.016f);
            }

            // Active while resting should output 0, 0
            const auto atRestStick = proc.processSample(idleSample, true, GyroTarget::RightStick, 100, false, 0.016f);
            const auto atRestMouse = proc.processSample(idleSample, true, GyroTarget::RelativeMouse, 100, false, 0.016f);
            assert(atRestStick.stickDx == 0 && atRestStick.stickDy == 0);
            assert(atRestMouse.mouseDx == 0 && atRestMouse.mouseDy == 0);

            // Symmetric +/-0.15 turns/s around the resting bias should yield symmetric left/right output
            const GyroSample turnRight{0.0f, 0.0f, biasZ - 0.15f, 0.0f, 0.0f, -1.0f};
            const GyroSample turnLeft{0.0f, 0.0f, biasZ + 0.15f, 0.0f, 0.0f, -1.0f};
            proc.resetAim();
            const auto sRight = proc.processSample(turnRight, true, GyroTarget::RightStick, 100, false, 0.016f);
            proc.resetAim();
            const auto sLeft = proc.processSample(turnLeft, true, GyroTarget::RightStick, 100, false, 0.016f);
            assert(sRight.stickDx > 0 && sLeft.stickDx < 0);
            assert(std::abs(sRight.stickDx + sLeft.stickDx) <= 250);

            proc.resetAim();
            const auto mRight = proc.processSample(turnRight, true, GyroTarget::RelativeMouse, 100, false, 0.016f);
            proc.resetAim();
            const auto mLeft = proc.processSample(turnLeft, true, GyroTarget::RelativeMouse, 100, false, 0.016f);
            assert(mRight.mouseDx > 0 && mLeft.mouseDx < 0);
            assert(std::abs(mRight.mouseDx + mLeft.mouseDx) <= 1);
        }

        // 9g. RightStick sensitivity scaling & adaptive velocity LPF continuity
        {
            const GyroSample panSlow{0.0f, 0.0f, -0.06f, 0.0f, 0.0f, -1.0f};
            const GyroSample pitchSlow{0.06f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f};
            float ax = 0.0f, ay = 0.0f;
            const auto s50 = computeGyroAim(panSlow, GyroTarget::RightStick, 50, false, 0.008f, ax, ay);
            const auto s100 = computeGyroAim(panSlow, GyroTarget::RightStick, 100, false, 0.008f, ax, ay);
            const auto s200 = computeGyroAim(panSlow, GyroTarget::RightStick, 200, false, 0.008f, ax, ay);
            const auto p100 = computeGyroAim(pitchSlow, GyroTarget::RightStick, 100, false, 0.008f, ax, ay);
            assert(s100.stickDx >= 12000);
            assert(p100.stickDy >= s100.stickDx);
            assert(s50.stickDx < s100.stickDx && s100.stickDx < s200.stickDx);

            GyroAimProcessor smoothProc;
            for (int i = 0; i < 40; ++i) {
                const float jitter = (i % 2 == 0) ? 0.01f : -0.01f;
                const GyroSample s{0.0f, 0.0f, -(0.03f + jitter), 0.0f, 0.0f, -1.0f};
                const auto out = smoothProc.processSample(s, true, GyroTarget::RightStick, 100, false, 0.008f);
                if (i >= 6) {
                    assert(out.stickDx > 5000);
                }
            }
        }
    }

    // 10. Dual-gamepad packet activeControllerCount/vpadId & Switch multi-slot routing
    {
        GamepadState st;
        st.buttons = kPadA;
        const auto pkt2 = buildGamepadPacket(88, 1700000000456ULL, 2, st, 2);
        assert(pkt2.size() == 54);
        assert(readU16LE(pkt2.data() + 8 + 10) == 2); // activeControllerCount = 2
        assert(readU16LE(pkt2.data() + 8 + 12) == 2); // vpadId = 2

        const bool w12[4] = {true, true, false, false};
        const auto dockedDual = resolveDualPadRouting(false, w12, true, true);
        assert(!dockedDual.p1HasHandheld && dockedDual.p1WirelessSlot == 0);
        assert(dockedDual.p2WirelessSlot == 1 && dockedDual.p2HardwarePresent);
        assert(dockedDual.p1Connected() && dockedDual.p2Connected());

        // Non-adjacent wireless slots (e.g. No2 + No4 after Pro/Joy-Con re-pairing)
        const bool w24[4] = {false, true, false, true};
        const auto sparseDual = resolveDualPadRouting(false, w24, true, false);
        assert(sparseDual.p1WirelessSlot == 1 && sparseDual.p2WirelessSlot == 3);
        assert(sparseDual.p2HardwarePresent && sparseDual.p2Connected());

        // Handheld + 1 wireless: merged as 1P until P2 vPad is ready, then splits cleanly
        const bool w1[4] = {true, false, false, false};
        const auto hhPending = resolveDualPadRouting(true, w1, true, false);
        assert(hhPending.p1HasHandheld && hhPending.p1WirelessSlot == 0);
        assert(hhPending.p2WirelessSlot == -1 && hhPending.p2HardwarePresent);

        const auto hhReady = resolveDualPadRouting(true, w1, true, true);
        assert(hhReady.p1HasHandheld && hhReady.p1WirelessSlot == -1);
        assert(hhReady.p2WirelessSlot == 0 && hhReady.p2HardwarePresent && hhReady.p2Connected());

        // Manual single-player merge disables 2P even when two wireless controllers exist
        const auto forcedSingle = resolveDualPadRouting(false, w12, false, true);
        assert(forcedSingle.p1WirelessSlot == 0 && forcedSingle.p2WirelessSlot == -1);
        assert(!forcedSingle.p2HardwarePresent && !forcedSingle.p2Connected());

        // Handheld + 2 wireless pads: Handheld + first wireless on 1P, second wireless on 2P
        const auto hhDual = resolveDualPadRouting(true, w12, true, true);
        assert(hhDual.p1HasHandheld && hhDual.p1WirelessSlot == 0 && hhDual.p2WirelessSlot == 1);
    }

    // 11. UiHapticScheduler: expiration, cooldown coalescing, preempt, cancel
    {
        UiHapticScheduler sched;
        UiHapticPulse out{};

        // Zero duration or zero amplitude rejected
        assert(!sched.trigger({0.0f, 160.0f, 0.0f, 320.0f, 16, 0, false}, 100));
        assert(!sched.trigger({0.1f, 160.0f, 0.1f, 320.0f, 0, 0, false}, 100));
        assert(sched.evaluate(100, out) == UiHapticScheduler::Action::None);

        // Focus tick: drive at t=100, active for 12ms, stops at t=112
        const UiHapticPulse focus{0.04f, 150.0f, 0.08f, 280.0f, 12, 28, false};
        assert(sched.trigger(focus, 100));
        assert(sched.evaluate(100, out) == UiHapticScheduler::Action::Drive);
        assert(sched.isDriving());
        assert(std::fabs(out.ampHigh - 0.08f) < 1e-5f);
        assert(sched.remainingMs(105) == 7);
        assert(sched.evaluate(105, out) == UiHapticScheduler::Action::None);
        assert(sched.evaluate(112, out) == UiHapticScheduler::Action::Stop);
        assert(!sched.isDriving());
        assert(sched.evaluate(120, out) == UiHapticScheduler::Action::None);

        // Cooldown: another focus pulse within 28ms of t=100 (at t=120) is rejected, at t=128 accepted
        assert(!sched.trigger(focus, 120));
        assert(sched.trigger(focus, 128));
        assert(sched.evaluate(128, out) == UiHapticScheduler::Action::Drive);

        // Preempt pulse overrides active focus immediately & blocks lower-priority pulse until expiry
        const UiHapticPulse click{0.07f, 165.0f, 0.14f, 330.0f, 16, 25, true};
        assert(sched.trigger(click, 130));
        assert(sched.evaluate(130, out) == UiHapticScheduler::Action::Drive);
        assert(std::fabs(out.ampHigh - 0.14f) < 1e-5f);
        assert(!sched.trigger(focus, 135));
        assert(sched.evaluate(146, out) == UiHapticScheduler::Action::Stop);

        // Cancel while driving emits Stop; cancel while idle emits None
        assert(sched.trigger(click, 200));
        assert(sched.evaluate(200, out) == UiHapticScheduler::Action::Drive);
        sched.cancel();
        assert(sched.evaluate(204, out) == UiHapticScheduler::Action::Stop);
        assert(!sched.isDriving());
        sched.cancel();
        assert(sched.evaluate(205, out) == UiHapticScheduler::Action::None);
    }

    // 12. RumbleSwitch overlay pause + forceZero clears active vibration state
    {
        RumbleSwitch rumble;
        rumble.start();
        rumble.setEnabled(true);
        rumble.setStrengthPercent(100);
        rumble.submit(RumbleEvent{1, 200, 200});
        rumble.setOverlayPaused(true);
        assert(!rumble.isActive());
        rumble.forceZero();
        assert(!rumble.isActive());
        rumble.setOverlayPaused(false);
        rumble.stop();
    }

    // 13. TouchMouseProcessor: custom viewport + aspect-ratio video rect mapping
    {
        std::vector<std::vector<uint8_t>> sent;
        uint32_t seq = 0;
        auto sendFn = [&sent](const std::vector<uint8_t>& pkt) {
            sent.push_back(pkt);
            return true;
        };
        auto seqFn = [&seq]() { return ++seq; };

        TouchMouseProcessor proc;
        proc.setViewportSize(1600, 720);
        proc.setVideoRect(160.0f, 0.0f, 1280.0f, 720.0f);

        // Center of 1600x720 viewport sits at center of 16:9 video rect -> (32768, 32768)
        TouchPoint center{800, 360};
        proc.process(&center, 1, 2000, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][12] == kMouseModeAbsolute);
        const uint16_t absX = static_cast<uint16_t>((static_cast<uint16_t>(sent[0][16]) << 8U) | sent[0][17]);
        const uint16_t absY = static_cast<uint16_t>((static_cast<uint16_t>(sent[0][18]) << 8U) | sent[0][19]);
        assert(absX == 32768 && absY == 32768);
        assert(sent[1][11] == 0x23 && sent[1][14] == kMouseButtonDown);
        proc.process(nullptr, 0, 2040, sendFn, seqFn);
        assert(sent.size() == 3);
        assert(sent[2][11] == 0x23 && sent[2][14] == kMouseButtonUp);

        // Left pillarbox (x=80 < 160) clamps to x=0 while y=720 maps to 65535
        sent.clear();
        TouchPoint pillarLeft{80, 720};
        proc.process(&pillarLeft, 1, 2100, sendFn, seqFn);
        const uint16_t clampX = static_cast<uint16_t>((static_cast<uint16_t>(sent[0][16]) << 8U) | sent[0][17]);
        const uint16_t maxY = static_cast<uint16_t>((static_cast<uint16_t>(sent[0][18]) << 8U) | sent[0][19]);
        assert(clampX == 0 && maxY == 65535);
        proc.process(nullptr, 0, 2120, sendFn, seqFn);

        // Trackpad mode on custom viewport: drag moves relatively, single tap left-clicks, 2-finger tap right-clicks
        sent.clear();
        proc.setMode(TouchMouseMode::Trackpad, 2200, sendFn, seqFn);
        TouchPoint tpStart{800, 360};
        TouchPoint tpMove{830, 380};
        proc.process(&tpStart, 1, 2210, sendFn, seqFn);
        assert(sent.empty());
        proc.process(&tpMove, 1, 2230, sendFn, seqFn);
        assert(sent.size() == 1);
        assert(sent[0][12] == kMouseModeRelative);
        proc.process(nullptr, 0, 2250, sendFn, seqFn);

        sent.clear();
        proc.process(&tpStart, 1, 2300, sendFn, seqFn);
        proc.process(nullptr, 0, 2360, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][12] == kMouseButtonDown && sent[0][16] == kMouseLeft);

        sent.clear();
        TouchPoint twoPts[2] = {{780, 360}, {840, 360}};
        proc.process(twoPts, 2, 2400, sendFn, seqFn);
        proc.process(nullptr, 0, 2460, sendFn, seqFn);
        assert(sent.size() == 2);
        assert(sent[0][12] == kMouseButtonDown && sent[0][16] == kMouseRight);

        // Locked mode emits nothing on custom viewport
        sent.clear();
        proc.setMode(TouchMouseMode::Locked, 2500, sendFn, seqFn);
        proc.process(&center, 1, 2510, sendFn, seqFn);
        proc.process(nullptr, 0, 2540, sendFn, seqFn);
        assert(sent.empty());
    }

    std::cout << "test_m4_input_rumble: ALL PASSED\n";
    return 0;
}
