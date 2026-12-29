#pragma once
// Included by rtc_session.cpp on Switch 1 WebRTC builds. RX profile builds add
// receive, heartbeat and SRTP status probes; release builds keep only the SRTP
// replay-window recovery wrappers. No per-packet logging.
#include <sys/socket.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <switch.h>

#include "levelup/log.hpp"
#include "levelup/srtp_guard.hpp"
#ifdef LEVELUP_RX_PROFILE
#include "levelup/rx_flags.hpp"
#endif

extern "C" {
int __real_srtp_unprotect(void* ctx, void* srtp_hdr, int* len_ptr);
int __real_srtp_unprotect_rtcp(void* ctx, void* srtcp_hdr, int* len_ptr);
int srtp_remove_stream(void* session, uint32_t ssrc);
#ifdef LEVELUP_RX_PROFILE
decltype(recvfrom) __real_recvfrom;
#endif
}

namespace levelup::rtt {
inline constinit SrtpReplayGuard srtpGuard;

inline int64_t monotonicMs() {
    return static_cast<int64_t>(armTicksToNs(armGetSystemTick()) / 1000000ULL);
}

inline uint32_t readBe32(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

#ifdef LEVELUP_RX_PROFILE
inline constinit std::atomic<bool> enabled{false};
inline constinit std::atomic<uint64_t> packets{0}, recvUs{0}, maxRecvUs{0};

inline void peak(std::atomic<uint64_t>& dest, uint64_t value) {
    auto prior = dest.load(std::memory_order_relaxed);
    while (prior < value && !dest.compare_exchange_weak(prior, value, std::memory_order_relaxed)) {}
}

inline uint64_t elapsedUs(uint64_t tick) {
    return armTicksToNs(armGetSystemTick() - tick) / 1000;
}

static std::string clocks() {
    if (!hosversionAtLeast(8, 0, 0) || R_FAILED(clkrstInitialize())) return "unavailable";
    std::string out;
    for (auto id : {PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC}) {
        ClkrstSession session{};
        u32 hz = 0;
        if (R_SUCCEEDED(clkrstOpenSession(&session, id, 3))) {
            if (R_FAILED(clkrstGetClockRate(&session, &hz))) hz = 0;
            clkrstCloseSession(&session);
        }
        if (!out.empty()) out += "/";
        out += hz ? std::to_string(hz / 1000000) : "?";
    }
    clkrstExit();
    return out;
}

struct Window {
    std::atomic<uint64_t> hbMaxUs{0}, hbLagMs{0}, echoMaxMs{0}, echoes{0}, nackCalls{0}, nackUs{0};
    std::atomic<int64_t> lastEcho{-1};
    std::string sample(int64_t now) {
        const auto n = packets.exchange(0);
        const auto total = recvUs.exchange(0);
        const auto last = lastEcho.load();
        return "[RttPath] MHz=" + clocks() + " media=" + std::to_string(n) +
               " recvTotalUs=" + std::to_string(total) +
               " recvAvgUs=" + std::to_string(n ? total / n : 0) +
               " recvMaxUs=" + std::to_string(maxRecvUs.exchange(0)) +
               " hbPreMs=" + std::to_string(hbLagMs.exchange(0)) +
               " hbSendUs=" + std::to_string(hbMaxUs.exchange(0)) +
               " echoes=" + std::to_string(echoes.exchange(0)) +
               " echoMaxMs=" + std::to_string(echoMaxMs.exchange(0)) +
               " echoAgeMs=" + std::to_string(last < 0 ? -1 : std::max<int64_t>(0, now - last)) +
               " nackCalls=" + std::to_string(nackCalls.exchange(0)) +
               " nackUs=" + std::to_string(nackUs.exchange(0));
    }
};

// ---- SRTP inbound probe counters ----
// Counter bucket 31 collects any status outside 1..30. libsrtp2 statuses:
// 7=auth_fail, 9=replay_fail, 10=replay_old, 26=pkt_idx_old.
inline constinit std::atomic<uint32_t> srtpOk{0}, srtcpOk{0};
inline constinit std::atomic<uint32_t> srtpFailTotal{0}, srtcpFailTotal{0};
inline constinit std::atomic<uint32_t> srtpResets{0};
inline std::atomic<uint32_t> srtpFail[32]{};
inline std::atomic<uint32_t> srtcpFail[32]{};
inline std::atomic<bool> srtpStartupLogged{false};

inline bool srtpAutoResetEnabled() {
    // Default on in the RX profile; an empty SD flag disables it for A/B.
    static const bool enabledFlag = !levelup::rx::flagExists("rx-srtp-reset-off.flag");
    return enabledFlag;
}

inline void bumpFail(std::atomic<uint32_t>* table, int status) {
    const unsigned idx = (status > 0 && status < 32) ? static_cast<unsigned>(status) : 31u;
    table[idx].fetch_add(1, std::memory_order_relaxed);
}

inline void logSrtpModeOnce() {
    if (!srtpStartupLogged.exchange(true, std::memory_order_relaxed)) {
        logInfo(std::string("[RX] srtp probe=1 autoReset=") +
                (srtpAutoResetEnabled() ? "1" : "0") + " flag=rx-srtp-reset-off.flag");
    }
}

inline std::string srtpSample() {
    const uint32_t ok = srtpOk.exchange(0, std::memory_order_relaxed);
    const uint32_t cok = srtcpOk.exchange(0, std::memory_order_relaxed);
    const uint32_t ft = srtpFailTotal.exchange(0, std::memory_order_relaxed);
    const uint32_t cft = srtcpFailTotal.exchange(0, std::memory_order_relaxed);
    const uint32_t rs = srtpResets.exchange(0, std::memory_order_relaxed);
    std::string out = "[Srtp] ok=" + std::to_string(ok) + " fail=" + std::to_string(ft) +
                      " rtcpOk=" + std::to_string(cok) + " rtcpFail=" + std::to_string(cft) +
                      " resets=" + std::to_string(rs) +
                      " resetEn=" + std::to_string(srtpAutoResetEnabled() ? 1 : 0);
    for (int i = 1; i < 32; ++i) {
        const uint32_t a = srtpFail[i].exchange(0, std::memory_order_relaxed);
        if (a) out += " rtpE" + std::to_string(i) + "=" + std::to_string(a);
        const uint32_t b = srtcpFail[i].exchange(0, std::memory_order_relaxed);
        if (b) out += " rtcpE" + std::to_string(i) + "=" + std::to_string(b);
    }
    return out;
}
#endif

// ---- SRTP inbound replay-window recovery ----
// When one SSRC keeps failing with replay_old/pkt_idx_old inside a short
// window, remove its cached inbound stream so the next packet is cloned from
// the ssrc_any_inbound template with a fresh replay database (same key, no
// DTLS renegotiation). Active in RX profile and release Switch 1 builds.
inline void recoverSrtp(void* ctx, void* hdr, int* len, int status, uint32_t ssrcOffset,
                        const char* tag) {
#ifdef LEVELUP_RX_PROFILE
    if (!srtpAutoResetEnabled()) {
        return;
    }
#endif
    if (!hdr || !len || *len < static_cast<int>(ssrcOffset + 4)) {
        return;
    }
    const uint32_t ssrc = readBe32(static_cast<const unsigned char*>(hdr) + ssrcOffset);
    if (!srtpGuard.onFailure(ssrc, status, monotonicMs())) {
        return;
    }
    if (srtp_remove_stream(ctx, ssrc) == 0) {
#ifdef LEVELUP_RX_PROFILE
        srtpResets.fetch_add(1, std::memory_order_relaxed);
#endif
        logInfo(std::string("[Srtp] reset ") + tag + " ssrc=" + std::to_string(ssrc) +
                " err=" + std::to_string(status));
    }
}
} // namespace levelup::rtt

extern "C" {
#ifdef LEVELUP_RX_PROFILE
ssize_t __wrap_recvfrom(int fd, void* buf, size_t len, int flags, sockaddr* addr, socklen_t* size) {
    using namespace levelup::rtt;
    if (!enabled.load(std::memory_order_relaxed))
        return __real_recvfrom(fd, buf, len, flags, addr, size);
    const auto tick = armGetSystemTick();
    const auto result = __real_recvfrom(fd, buf, len, flags, addr, size);
    // RTP/RTCP version bits exclude STUN and DTLS. Do not inspect payloads.
    if (result >= 12 && len >= 12 && buf && (static_cast<const unsigned char*>(buf)[0] >> 6) == 2) {
        const auto us = elapsedUs(tick);
        recvUs.fetch_add(us, std::memory_order_relaxed);
        packets.fetch_add(1, std::memory_order_relaxed);
        peak(maxRecvUs, us);
    }
    return result;
}
#endif

int __wrap_srtp_unprotect(void* ctx, void* srtp_hdr, int* len_ptr) {
    const int st = __real_srtp_unprotect(ctx, srtp_hdr, len_ptr);
    if (st == 0) {
#ifdef LEVELUP_RX_PROFILE
        levelup::rtt::srtpOk.fetch_add(1, std::memory_order_relaxed);
#endif
        return 0;
    }
#ifdef LEVELUP_RX_PROFILE
    levelup::rtt::bumpFail(levelup::rtt::srtpFail, st);
    levelup::rtt::srtpFailTotal.fetch_add(1, std::memory_order_relaxed);
#endif
    levelup::rtt::recoverSrtp(ctx, srtp_hdr, len_ptr, st, 8, "rtp");
    return st;
}

int __wrap_srtp_unprotect_rtcp(void* ctx, void* srtcp_hdr, int* len_ptr) {
    const int st = __real_srtp_unprotect_rtcp(ctx, srtcp_hdr, len_ptr);
    if (st == 0) {
#ifdef LEVELUP_RX_PROFILE
        levelup::rtt::srtcpOk.fetch_add(1, std::memory_order_relaxed);
#endif
        return 0;
    }
#ifdef LEVELUP_RX_PROFILE
    levelup::rtt::bumpFail(levelup::rtt::srtcpFail, st);
    levelup::rtt::srtcpFailTotal.fetch_add(1, std::memory_order_relaxed);
#endif
    levelup::rtt::recoverSrtp(ctx, srtcp_hdr, len_ptr, st, 4, "rtcp");
    return st;
}
}
