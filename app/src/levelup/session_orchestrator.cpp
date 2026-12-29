#include "levelup/session_orchestrator.hpp"

#include "levelup/crypto_util.hpp"
#include "levelup/exit_guard.hpp"
#include "levelup/log.hpp"
#include "levelup/net_readiness.hpp"
#include "levelup/store.hpp"

#include "Settings.hpp"

#if defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)
#include "AVFrameHolder.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <pthread.h>
#include <string>
#include <vector>

namespace levelup {

namespace {

// 云端残留实例的落地标记：进入游戏拿到 startGame 后立刻写盘，释放成功后清除。
// 进程被强杀/崩溃后下一次启动仍能凭它把上一次的实例收掉（startGame 否则会报 1001
// 「其他游戏运行中」）。
std::string pendingReleasePath() {
#if defined(__SWITCH__)
    return "sdmc:/switch/levelup-nx/pending-release.txt";
#else
    return Store::defaultDataDir() + "/pending-release.txt";
#endif
}

// 多区域测速缓存（官方 lp-sdk 的 rtt cache 同构：最多 10 条，key = ip-area_type-idc）。
// 官方时序是「流起来之后后台测其它区域 → 落盘 → 下一次 apply 时作为 dialtest_history_data 上报」。
constexpr int kDialAttemptsPerPoint = ytcx::kDialAttemptsDefault;  // 3 次采样（p95≈最大值）
constexpr int kDialStartDelayMs = 10000;   // 首帧之后再等 10s，避免和首帧抢 Wi-Fi 队列
constexpr int kDialWarmupWaitFirstFrameMs = 60000;  // 最多等首帧 60s，超时也照测

struct PendingRelease {
    std::string gameId;
    int64_t pkgName = 0;
    bool valid() const { return !gameId.empty(); }
};

PendingRelease readPendingRelease() {
    PendingRelease out;
    const std::string path = pendingReleasePath();
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return out;
    }
    char buf[256] = {0};
    const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    if (n == 0) {
        return out;
    }
    const std::string s(buf, n);
    const auto bar = s.find('|');
    if (bar == std::string::npos) {
        out.gameId = s;
    } else {
        out.gameId = s.substr(0, bar);
        out.pkgName = std::strtoll(s.c_str() + static_cast<long>(bar) + 1, nullptr, 10);
    }
    while (!out.gameId.empty() && (out.gameId.back() == '\n' || out.gameId.back() == '\r' ||
                                   out.gameId.back() == ' ')) {
        out.gameId.pop_back();
    }
    return out;
}

void writePendingRelease(const std::string& gameId, int64_t pkgName) {
    if (gameId.empty()) {
        return;
    }
    const std::string path = pendingReleasePath();
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return;
    }
    const std::string line = gameId + "|" + std::to_string(pkgName) + "\n";
    std::fwrite(line.data(), 1, line.size(), f);
    std::fclose(f);
}

void clearPendingRelease() {
    std::remove(pendingReleasePath().c_str());
}

} // namespace

SessionOrchestrator::~SessionOrchestrator() {
    stop();
}

void SessionOrchestrator::setPhaseCallback(PhaseCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_phaseCb = std::move(cb);
}

void SessionOrchestrator::setOverlayComboCallback(OverlayComboCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_overlayCb = std::move(cb);
}

void SessionOrchestrator::setLearnedUnionCallback(LearnedUnionCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_learnedUnionCb = std::move(cb);
}

void SessionOrchestrator::setChargeCallback(ChargeCallback cb) {
    std::lock_guard lock(m_cbMu);
    m_chargeCb = std::move(cb);
}

std::string SessionOrchestrator::sessionTid() const {
    std::lock_guard lock(m_tidMu);
    return m_tid;
}

void SessionOrchestrator::setBeforeVideoCodecCloseCallback(
    video::VideoPipeline::BeforeCodecCloseCallback cb) {
    m_video.setBeforeCodecCloseCallback(std::move(cb));
}

void SessionOrchestrator::setPhase(SessionPhase phase, const std::string& text, const std::string& err) {
    {
        std::lock_guard lock(m_stateMu);
        m_phase = phase;
        m_stageText = text;
        if (!err.empty()) {
            m_errorText = err;
        }
    }
    PhaseCallback cb;
    {
        std::lock_guard lock(m_cbMu);
        cb = m_phaseCb;
    }
    if (cb) {
        cb(phase, text);
    }
}

void SessionOrchestrator::start(const SessionLaunchConfig& cfg) {
    stop();

    m_stopRequested.store(false);
    m_active.store(true);
    m_gameStarted.store(false);
    m_firstFrame.store(false);
    m_vpadId.store(1);
    m_allocatedVPad.store(false);
    m_dpadId1.store(0);
    m_vpad1FromLs.store(false);
    m_vpadId2.store(0);
    m_allocatedVPad2.store(false);
    m_dpadId2.store(0);
    m_vpad2FromLs.store(false);
    m_vpad2Denied.store(false);
    m_vpadCapability.store(0);
    m_maxVpadNum.store(0);
    m_pkgName.store(0);
    m_desiredVideoLevel.store(cfg.videoLevel);
    {
        std::lock_guard lock(m_edgeMu);
        m_edgeIp.clear();
        m_edgeBasePort = 0;
        m_edgeFlowId.clear();
        m_cSessionId.clear();
    }
    {
        std::lock_guard lock(m_stateMu);
        m_errorText.clear();
    }
    {
        std::lock_guard lock(m_compMu);
        m_gameId = cfg.gameId;
    }
    {
        std::lock_guard lock(m_tidMu);
        m_tid.clear();
    }
    {
        std::lock_guard lock(m_unionMu);
        m_deviceId = cfg.deviceId;
        m_flowId.clear();
        m_lpUuid.clear();
        m_currentDialWsUrl.clear();
        m_clientIp.clear();
        m_unionPkg = 0;
        m_areaType = 0;
        m_areaIdc = 0;
        m_stickyAreaType = 0;
    }
    m_applyOkMs.store(0);
    m_firstFrameMs.store(-1);

    m_workerThread = std::thread([this, cfg]() { runLifecycle(cfg); });
}

void SessionOrchestrator::stop() {
    {
        std::lock_guard lock(m_stateMu);
        m_stopRequested.store(true);
    }
    m_stopCv.notify_all();

    // Immediately cut rumble motors and game inputs before waiting on network teardown
    m_rumble.stop();
    m_input.stop();

    // 后台测速线程：每轮都检查 m_stopRequested，这里 join 最多等一次探测（~200ms）
    if (m_dialThread.joinable()) {
        m_dialThread.join();
    }
    if (m_vpadAllocThread.joinable()) {
        m_vpadAllocThread.join();
    }
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }

    std::unique_ptr<net::RtcSession> rtc;
    std::unique_ptr<ytcx::BEClient> be;
    std::shared_ptr<api::Client> api;
    std::string gid;
    {
        std::lock_guard lock(m_compMu);
        rtc = std::move(m_rtc);
        be = std::move(m_be);
        api = std::move(m_api);
        gid = m_gameId;
    }

    // Teardown order matters: media stops first, then the *cloud instance* is released,
    // and only then do we run the heavy libdatachannel teardown. Previously the RTC
    // teardown ran first, so any hiccup there aborted the process before stopGame/BE
    // exit were ever sent and the cloud instance stayed alive.
    try {
        logInfo("[Session] stop(): closing video/audio before rtc");
        m_video.stop();
        m_audio.stop();
        logInfo("[Session] stop(): video/audio stopped, stopping rtc delivery");
        if (rtc) {
            rtc->beginShutdown();
        }
        logInfo("[Session] stop(): rtc delivery stopped (tid=" +
                std::to_string(static_cast<unsigned long long>(
                    (uintptr_t)pthread_self())) +
                ")");
    } catch (const std::exception& e) {
        logWarn(std::string("[Session] stop(): media teardown threw: ") + e.what());
    } catch (...) {
        logWarn("[Session] stop(): media teardown threw (unknown)");
    }

    const bool wasStarted = m_gameStarted.exchange(false);
    const bool netOnline = isNetworkReady();
    const bool hadVPad = m_allocatedVPad.exchange(false);
    const int32_t vid = m_vpadId.exchange(0);
    const int32_t did1 = m_dpadId1.exchange(0);
    const bool vpad1FromLs = m_vpad1FromLs.exchange(false);
    const bool hadVPad2 = m_allocatedVPad2.exchange(false);
    const int32_t vid2 = m_vpadId2.exchange(0);
    const int32_t did2 = m_dpadId2.exchange(0);
    const bool vpad2FromLs = m_vpad2FromLs.exchange(false);
    m_vpad2Denied.store(false);
    const uint32_t pkg = static_cast<uint32_t>(m_pkgName.load());

    std::string edgeIp;
    int edgeBasePort = 0;
    std::string edgeFlowId;
    std::string edgeCSessionId;
    {
        std::lock_guard lock(m_edgeMu);
        edgeIp = std::move(m_edgeIp);
        edgeBasePort = m_edgeBasePort;
        edgeFlowId = std::move(m_edgeFlowId);
        edgeCSessionId = std::move(m_cSessionId);
        m_edgeIp.clear();
        m_edgeBasePort = 0;
        m_edgeFlowId.clear();
        m_cSessionId.clear();
    }

    auto removeVPadIfNeeded = [&](bool had, int32_t vpad, int32_t dpad, bool fromLs, const char* tag) {
        if (!had || vpad <= 0) {
            return;
        }
        if (fromLs && !edgeIp.empty() && edgeBasePort > 0 && !edgeFlowId.empty() && !edgeCSessionId.empty()) {
            if (!netOnline) {
                logWarn(std::string("[Session] stop(): network offline, skipping edge /removeVPad2 ") +
                        tag);
                return;
            }
            std::string remErr;
            if (ytcx::edgeRemoveVPad(edgeIp, edgeBasePort, edgeFlowId, edgeCSessionId,
                                     vpad, dpad, &remErr, 2L)) {
                logInfo(std::string("[Session] stop(): edge /removeVPad2 ") + tag +
                        " OK vpad=" + std::to_string(vpad) + " dpad=" + std::to_string(dpad));
            } else {
                logWarn(std::string("[Session] stop(): edge /removeVPad2 ") + tag +
                        " failed: " + remErr);
            }
            return;
        }
        if (be && be->isConnected()) {
            be->freeVPad(vpad, dpad);
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }
    };

    try {
        removeVPadIfNeeded(hadVPad2, vid2, did2, vpad2FromLs, "P2");
        removeVPadIfNeeded(hadVPad, vid, did1, vpad1FromLs, "P1");
        if (be && be->isConnected()) {
            logInfo("[Session] stop(): closing BE");
            be->sendExit(pkg);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            be->close();
            logInfo("[Session] stop(): BE closed");
        }
    } catch (const std::exception& e) {
        logWarn(std::string("[Session] stop(): BE teardown threw: ") + e.what());
    } catch (...) {
        logWarn("[Session] stop(): BE teardown threw (unknown)");
    }

    bool released = false;
    if (!wasStarted) {
        logInfo("[Session] stop(): cloud instance not started, skipping stopGame");
    } else if (!netOnline) {
        logWarn("[Session] stop(): network offline, skipping stopGame (kept pending marker for next launch)");
    } else {
        try {
            if (api && !gid.empty() && !api->credentials().sessionKey.empty()) {
                logInfo("[Session] stop(): calling api->stopGame");
                std::string stopErr;
                released = api->stopGame(gid, &stopErr, nullptr, 6L, true);
                if (released) {
                    logInfo("[Session] stop(): api->stopGame OK, cloud instance released");
                } else {
                    logWarn("[Session] stop(): api->stopGame failed: " + stopErr +
                            " (kept pending marker for next launch)");
                }
            }
        } catch (...) {
            logWarn("[Session] stop(): stopGame threw (unknown)");
        }
    }
    if (released && api && !gid.empty()) {
        const PendingRelease pending = readPendingRelease();
        if (!pending.valid() || pending.gameId == gid) {
            clearPendingRelease();
        }
    }

    // 官方在退出时还会显式释放 union flow（/v3/union/release）。这里尽力而为：
    // 云实例已由 stopGame 释放，release 只是把 flow 从调度侧收干净，失败不影响退出。
    {
        std::string flowId;
        std::string lpUuid;
        std::string devId;
        int64_t unionPkg = 0;
        {
            std::lock_guard lock(m_unionMu);
            flowId = m_flowId;
            lpUuid = m_lpUuid;
            devId = m_deviceId;
            unionPkg = m_unionPkg;
            m_flowId.clear();
        }
        if (!flowId.empty()) {
            if (!netOnline) {
                logWarn("[Session] stop(): network offline, skipping union release flow=" + flowId);
            } else {
                std::string relErr;
                if (ytcx::unionRelease(flowId, lpUuid, devId, unionPkg, false, &relErr, nullptr, 3L)) {
                    logInfo("[Session] stop(): union release OK flow=" + flowId);
                } else {
                    logWarn("[Session] stop(): union release failed: " + relErr);
                }
            }
        }
    }

    try {
        logInfo("[Session] stop(): closing rtc transports");
        if (rtc) {
            rtc->close();
        }
        rtc.reset();
        be.reset();
        api.reset();
        logInfo("[Session] stop(): rtc transports closed");
    } catch (const std::exception& e) {
        logWarn(std::string("[Session] stop(): rtc teardown threw: ") + e.what());
    } catch (...) {
        logWarn("[Session] stop(): rtc teardown threw (unknown)");
    }

    // The video pipeline holds lambdas that reference the RtcSession by reference.
    m_video.setKeyFrameRequester(nullptr);
    m_video.setNackRequester(nullptr);
    m_video.setFirstFrameCallback(nullptr);
    m_input.setSendCallback(nullptr);
    m_input.setSendBytesCallback(nullptr);

    m_active.store(false);
    SessionPhase curPhase;
    {
        std::lock_guard lock(m_stateMu);
        curPhase = m_phase;
    }
    if (curPhase != SessionPhase::Failed) {
        setPhase(SessionPhase::Stopped, "已退出云游戏");
    }
    logInfo("[Session] stop(): done");
}

void SessionOrchestrator::runLifecycle(SessionLaunchConfig cfg) {
    auto aborted = [this]() -> bool { return m_stopRequested.load() || isExiting(); };

    auto localApi = std::make_shared<api::Client>(cfg.deviceId, cfg.cred);
    {
        std::lock_guard lock(m_compMu);
        m_api = localApi;
    }

    auto sleepInterruptible = [this](int ms) -> bool {
        std::unique_lock lock(m_stateMu);
        return !m_stopCv.wait_for(lock, std::chrono::milliseconds(ms),
                                  [this]() { return m_stopRequested.load() || isExiting(); });
    };

    // 0. Network readiness gate: after long Switch sleep Wi-Fi / nifm needs 1-5s to re-associate.
    {
        const int64_t sinceRes = msSinceLastResume(steadyMillisNow());
        const NetSnapshot initialNet = queryNetworkStatus();
        logInfo("[Session] launch start gameId=" + cfg.gameId +
                " resumeEpoch=" + std::to_string(resumeEpoch()) +
                " sinceResumeMs=" + std::to_string(sinceRes) +
                " net=" + describeNetworkSnapshot(initialNet));

        WaitNetworkPolicy netPolicy;
        bool loggedWait = false;
        NetSnapshot lastWaitSnap = initialNet;
        const WaitNetworkStatus netWait = waitForNetworkReady(
            netPolicy,
            &m_stopRequested,
            [&](const NetSnapshot& snap, int elapsedMs) {
                if (!loggedWait) {
                    loggedWait = true;
                    setPhase(SessionPhase::WaitingNetwork, "等待 Switch 网络恢复...");
                    logInfo("[NET] waiting for network recovery: " +
                            describeNetworkSnapshot(snap));
                } else if ((elapsedMs % 2000) < netPolicy.pollIntervalMs) {
                    logInfo("[NET] still waiting (" + std::to_string(elapsedMs) + "ms): " +
                            describeNetworkSnapshot(snap));
                }
            },
            &lastWaitSnap);
        if (netWait == WaitNetworkStatus::Cancelled || aborted()) {
            logInfo("[Session] cancelled while waiting for network");
            return;
        }
        if (netWait == WaitNetworkStatus::TimedOut) {
            logWarn("[NET] waitForNetworkReady timed out: " +
                    describeNetworkSnapshot(lastWaitSnap));
            setPhase(SessionPhase::Failed,
                     "网络未连接",
                     "Switch 网络尚未恢复 (" + describeNetworkSnapshot(lastWaitSnap) +
                         ")，请等待 Wi-Fi 重连后重试");
            return;
        }
        if (loggedWait) {
            logInfo("[NET] network ready for launch: " + describeNetworkSnapshot(lastWaitSnap));
        }
    }

    // 1. Pre-cleanup stale cloud session
    setPhase(SessionPhase::StoppingPrevious, "清理上次残留云端实例...");
    {
        const PendingRelease pending = readPendingRelease();
        if (pending.valid()) {
            logInfo("[Session] pending release marker found: gameId=" + pending.gameId +
                    " pkg=" + std::to_string(pending.pkgName));
        }
        std::vector<std::string> targets;
        if (pending.valid()) {
            targets.push_back(pending.gameId);
        }
        if (!cfg.gameId.empty() &&
            (targets.empty() || targets.front() != cfg.gameId)) {
            targets.push_back(cfg.gameId);
        }

        bool pendingCleared = !pending.valid();
        for (const auto& gid : targets) {
            if (aborted()) {
                return;
            }
            std::string tmpErr;
            bool ok = localApi->stopGame(gid, &tmpErr, &m_stopRequested, 10L, false);
            if (!ok && !aborted()) {
                logWarn("[Session] pre-cleanup stopGame(" + gid + ") failed: " + tmpErr +
                        ", retrying once");
                if (sleepInterruptible(700) && !aborted()) {
                    tmpErr.clear();
                    ok = localApi->stopGame(gid, &tmpErr, &m_stopRequested, 10L, false);
                }
            }
            if (aborted()) {
                return;
            }
            logInfo(std::string("[Session] pre-cleanup stopGame(") + gid + ") " +
                    (ok ? "OK" : ("FAILED: " + tmpErr)));
            if (ok && pending.valid() && gid == pending.gameId) {
                pendingCleared = true;
            }
        }
        if (pendingCleared && pending.valid()) {
            clearPendingRelease();
            logInfo("[Session] pending release marker cleared");
        }
    }
    if (!sleepInterruptible(400) || aborted()) {
        return;
    }

    // 2. 先写入账号档位，startGame 返回的 resolution 才是本局实际生效的档位。
    setPhase(SessionPhase::StartingGame, "同步画质配置...");
    std::string err;
    {
        bool transportErr = false;
        bool synced = localApi->setUserConfig(
            0, cfg.billingTier, &err, &m_stopRequested, &transportErr);
        if (!synced && !aborted() &&
            (transportErr || isLikelyTransientNetworkError(err))) {
            logWarn("[Session] account config sync transient error (" + err +
                    "), retrying once");
            WaitNetworkPolicy retryNetPolicy;
            retryNetPolicy.maxWaitMs = 5000;
            retryNetPolicy.postResumeGuardWindowMs = 0;
            if (waitForNetworkReady(retryNetPolicy, &m_stopRequested) == WaitNetworkStatus::Ready &&
                sleepInterruptible(700) && !aborted()) {
                err.clear();
                transportErr = false;
                synced = localApi->setUserConfig(
                    0, cfg.billingTier, &err, &m_stopRequested, &transportErr);
            }
        }
        if (aborted()) {
            return;
        }
        if (!synced) {
            setPhase(SessionPhase::Failed, "画质配置同步失败", err);
            return;
        }
    }
    if (!sleepInterruptible(250) || aborted()) {
        return;
    }

    // 3. startGame -> proData + pkgName (never hold m_compMu across network I/O!)
    setPhase(SessionPhase::StartingGame, "申请云端游戏实例 (startGame)...");
    api::GameStartInfo startInfo;
    {
        bool transportErr = false;
        bool started = localApi->startGame(
            cfg.gameId, startInfo, &err, &m_stopRequested, &transportErr);
        if (!started && !aborted() &&
            (transportErr || isLikelyTransientNetworkError(err))) {
            logWarn("[Session] startGame transient network error (" + err +
                    "), re-checking network and retrying once");
            WaitNetworkPolicy retryNetPolicy;
            retryNetPolicy.maxWaitMs = 6000;
            retryNetPolicy.postResumeGuardWindowMs = 0;
            if (waitForNetworkReady(retryNetPolicy, &m_stopRequested) == WaitNetworkStatus::Ready &&
                sleepInterruptible(800) && !aborted()) {
                err.clear();
                transportErr = false;
                started = localApi->startGame(
                    cfg.gameId, startInfo, &err, &m_stopRequested, &transportErr);
            }
        }
        if (!started && !aborted() &&
            (err.find("1001") != std::string::npos || err.find("运行中") != std::string::npos ||
             err.find("running") != std::string::npos)) {
            // Another instance (usually a session orphaned by a crash) still holds the
            // account; release everything and retry once.
            logWarn("[Session] startGame blocked by a running instance: " + err +
                    " -> forced release + retry");
            std::string tmpErr;
            localApi->stopGame(cfg.gameId, &tmpErr, &m_stopRequested, 10L, false);
            if (sleepInterruptible(900) && !aborted()) {
                err.clear();
                transportErr = false;
                started = localApi->startGame(
                    cfg.gameId, startInfo, &err, &m_stopRequested, &transportErr);
            }
        }
        if (aborted()) {
            return;
        }
        if (!started) {
            setPhase(SessionPhase::Failed, "申请实例失败", err);
            return;
        }
    }
    m_gameStarted.store(true);
    m_pkgName.store(startInfo.pkgName);
    {
        std::lock_guard lock(m_tidMu);
        m_tid = startInfo.tid;
    }
    writePendingRelease(cfg.gameId, startInfo.pkgName);
    // startGame's `resolution` is an informational server-side marker, not the
    // user's billing choice: 720p 准原生 (1x) can report 1 as well. The account
    // config was already synced through setUserConfig above, so never abort the
    // session solely because this marker differs from billingTier.
    const int actualTier = startInfo.resolution == 1 ? 1 : 0;
    if (actualTier != (cfg.billingTier == 1 ? 1 : 0)) {
        logWarn("[Session] startGame resolution marker differs expected=" +
                std::to_string(cfg.billingTier) + " got=" + std::to_string(actualTier) +
                " resolution=" + std::to_string(startInfo.resolution) + " (continuing)");
    }
    logInfo("[Session] startGame OK pkg=" + std::to_string(startInfo.pkgName) +
            " user=" + startInfo.userId + " tier=" + std::to_string(actualTier) +
            " videoLevel=" + std::to_string(cfg.videoLevel));
    if (aborted()) return;

    // deviceInfo 报的是「设备本体的显示尺寸」，不是本次申请的编码尺寸：
    // 设置了 720p/1080p 时二者会不同，云端拿到的设备档案应该仍是真实屏幕。
    const int devW = cfg.displayWidth > 0 ? cfg.displayWidth : cfg.width;
    const int devH = cfg.displayHeight > 0 ? cfg.displayHeight : cfg.height;
    const std::string devInfo = ytcx::buildDeviceInfoJson(devW, devH);
    const std::string streamInfo = ytcx::buildStreamInfoJson(
        cfg.width, cfg.height, cfg.maxFps, startInfo.pkgName, cfg.videoLevel, true);
    const auto pbLaunch = ytcx::buildLaunchGameProto(
        startInfo.proData, startInfo.pkgName, devInfo, streamInfo);

    // 3. unionApply —— 严格对齐官方 lp-sdk 策略：客户端不强行指定 area_type（恒为 0），
    //    仅把清洗后的多区域测速历史（dialtest_history_data）上报给服务端调度器决定，
    //    try_area_type 仅回显本次服务端曾经返回过的非零 area_type。
    setPhase(SessionPhase::ApplyingUnion, "申请调度网关 (/v3/union/apply)...");
    const auto rawDialCache = ytcx::loadDialCache(ytcx::dialCachePath());
    const auto dialHistory = ytcx::prepareDialHistoryForApply(rawDialCache, unixMillisNow() / 1000);
    int reqAreaType = 0;
    int reqTryAreaType = 0;
    {
        std::lock_guard lock(m_unionMu);
        reqTryAreaType = m_stickyAreaType;
    }
    logInfo("[Session] dial history=" + std::to_string(dialHistory.size()) +
            " (raw=" + std::to_string(rawDialCache.size()) + ")" +
            " area=" + std::to_string(reqAreaType) +
            " tryArea=" + std::to_string(reqTryAreaType));
    ytcx::ApplyResult applyRes;
    {
        bool applyTransportErr = false;
        bool applied = ytcx::unionApply(
            startInfo.proData, startInfo.pkgName, cfg.deviceId, startInfo.userId,
            cfg.width, cfg.height, pbLaunch, applyRes, &err, dialHistory,
            reqAreaType, reqTryAreaType, &m_stopRequested, &applyTransportErr);
        if (!applied && !aborted() &&
            (applyTransportErr || isLikelyTransientNetworkError(err))) {
            logWarn("[Session] unionApply transient error (" + err + "), retrying once");
            WaitNetworkPolicy retryNetPolicy;
            retryNetPolicy.maxWaitMs = 5000;
            retryNetPolicy.postResumeGuardWindowMs = 0;
            if (waitForNetworkReady(retryNetPolicy, &m_stopRequested) == WaitNetworkStatus::Ready &&
                sleepInterruptible(800) && !aborted()) {
                err.clear();
                applyTransportErr = false;
                applied = ytcx::unionApply(
                    startInfo.proData, startInfo.pkgName, cfg.deviceId, startInfo.userId,
                    cfg.width, cfg.height, pbLaunch, applyRes, &err, dialHistory,
                    reqAreaType, reqTryAreaType, &m_stopRequested, &applyTransportErr);
            }
        }
        if (aborted()) {
            return;
        }
        if (!applied) {
            setPhase(SessionPhase::Failed, "调度申请失败", err);
            return;
        }
    }
    m_applyOkMs.store(unixMillisNow());
    const std::string realUserId = ytcx::extractRealUserIdFromToken(applyRes.token);
    logInfo("[Session] unionApply OK gw=" + applyRes.accessIp + ":" +
            std::to_string(applyRes.accessPort) + " uid=" + realUserId +
            " area=" + std::to_string(applyRes.areaType) +
            " idc=" + std::to_string(applyRes.idc) +
            " spare=" + std::to_string(applyRes.spareAddresses.size()) +
            " queue=" + std::to_string(applyRes.queueRank) + "/" +
            std::to_string(applyRes.queueTotal));
    if (applyRes.areaType == 0) {
        const std::string schema = ytcx::describeApplySchema(applyRes.rawJson);
        if (!schema.empty()) {
            logInfo("[Session] unionApply area=0 schema: " + schema);
        }
    }
    {
        std::lock_guard lock(m_unionMu);
        m_flowId = applyRes.flowId;
        m_lpUuid = applyRes.lpUuid;
        m_currentDialWsUrl = applyRes.currentDialWsUrl;
        m_clientIp = applyRes.clientAddress;
        m_unionPkg = startInfo.pkgName;
        m_areaType = applyRes.areaType;
        m_areaIdc = applyRes.idc;
        if (applyRes.areaType > 0) {
            m_stickyAreaType = applyRes.areaType;
        }
    }
    // 把学到的 LP uuid / pkgName 交给上层落盘（大厅预热要用，缺一个就跳过预热）
    if (!applyRes.lpUuid.empty()) {
        LearnedUnionCallback learned;
        {
            std::lock_guard lock(m_cbMu);
            learned = m_learnedUnionCb;
        }
        if (learned) learned(applyRes.lpUuid, startInfo.pkgName);
    }
    if (applyRes.queueRank > 0) {
        logWarn("[Session] area " + std::to_string(applyRes.areaType) + " queued rank=" +
                std::to_string(applyRes.queueRank) + "/" + std::to_string(applyRes.queueTotal));
    }
    if (aborted()) return;

    // 4. BE WebSocket connect + cmd=7 + heartbeat + wait cmd=17
    setPhase(SessionPhase::WaitingBE, "连接 BE 网关等待分配边缘节点...");
    auto beClient = std::make_unique<ytcx::BEClient>();
    beClient->setChargeCallback([this](const ytcx::GameChargeNotify& notify) {
        ChargeCallback cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_chargeCb;
        }
        if (cb) {
            cb(notify);
        }
    });
    beClient->setVPadCallback([this](int vpadId, int dpadId, int errcode) {
        if (errcode == 0 && vpadId > 0) {
            if (!m_allocatedVPad.exchange(true)) {
                m_vpadId.store(vpadId);
                m_dpadId1.store(dpadId);
                m_vpad1FromLs.store(false);
                m_input.setPlayerVPadId(0, static_cast<uint16_t>(vpadId));
                m_rumble.setPlayerVPadIds(static_cast<uint16_t>(vpadId),
                                          static_cast<uint16_t>(m_vpadId2.load()));
                logInfo("[Session] BE vPad P1 allocated: id=" + std::to_string(vpadId) +
                        " dpad=" + std::to_string(dpadId));
            } else if (!m_allocatedVPad2.load() && vpadId != m_vpadId.load()) {
                m_vpadId2.store(vpadId);
                m_dpadId2.store(dpadId);
                m_vpad2FromLs.store(false);
                m_allocatedVPad2.store(true);
                m_vpad2Denied.store(false);
                m_input.setPlayerVPadId(1, static_cast<uint16_t>(vpadId));
                m_rumble.setPlayerVPadIds(static_cast<uint16_t>(m_vpadId.load()),
                                          static_cast<uint16_t>(vpadId));
                logInfo("[Session] BE vPad P2 allocated: id=" + std::to_string(vpadId) +
                        " dpad=" + std::to_string(dpadId));
            } else {
                logInfo("[Session] BE vPad extra rsp ignored: id=" + std::to_string(vpadId) +
                        " dpad=" + std::to_string(dpadId));
            }
            m_stopCv.notify_all();
        } else {
            logWarn("[Session] BE vPad alloc failed errcode=" + std::to_string(errcode) +
                    " dpad=" + std::to_string(dpadId));
            if (m_allocatedVPad.load() && !m_allocatedVPad2.load() && dpadId >= 1) {
                m_vpad2Denied.store(true);
                m_stopCv.notify_all();
            }
        }
    });

    bool beConnected = beClient->connect(applyRes.accessIp, applyRes.accessPort, applyRes.token,
                                        cfg.deviceId, 15000, &err, &m_stopRequested);
    if (!beConnected && !aborted()) {
        // access_info.spare_address：同一区域机房的备用接入地址，官方在主地址连不上时逐个尝试
        for (const auto& [spareIp, sparePort] : applyRes.spareAddresses) {
            if (aborted()) break;
            logWarn("[Session] BE connect failed on " + applyRes.accessIp + " (" + err +
                    "), trying spare " + spareIp + ":" + std::to_string(sparePort));
            err.clear();
            if (beClient->connect(spareIp, sparePort, applyRes.token, cfg.deviceId, 10000, &err,
                                  &m_stopRequested)) {
                beConnected = true;
                logInfo("[Session] BE connected via spare " + spareIp + ":" +
                        std::to_string(sparePort));
                break;
            }
        }
    }
    if (aborted()) {
        return;
    }
    if (!beConnected) {
        setPhase(SessionPhase::Failed, "BE 连接失败", err);
        return;
    }
    if (!beClient->sendLaunch(pbLaunch, &err)) {
        beClient->close();
        setPhase(SessionPhase::Failed, "发送 LaunchGame 失败", err);
        return;
    }
    beClient->startHeartbeat();

    {
        std::lock_guard lock(m_compMu);
        m_be = std::move(beClient);
    }

    ytcx::GameResource res;
    if (!m_be->waitResource(40000, res, &err, &m_stopRequested)) {
        if (aborted()) {
            return;
        }
        setPhase(SessionPhase::Failed, "等待边缘资源失败", err);
        return;
    }
    logInfo("[Session] Edge resource: " + res.ipv4 + " basePort=" + std::to_string(res.basePort) +
            (res.region.empty() ? std::string() : (" region=" + res.region)) +
            " spare=" + std::to_string(res.spareAddresses.size()) +
            " vpadTotal=" + std::to_string(res.vpadTotal) +
            " prealloc=" + std::to_string(res.vpadInfo.size()));
    if (!res.vpadInfo.empty()) {
        if (res.vpadInfo[0].vpadId > 0) {
            m_vpadId.store(res.vpadInfo[0].vpadId);
            m_dpadId1.store(res.vpadInfo[0].dpadId);
            m_vpad1FromLs.store(false);
            m_allocatedVPad.store(true);
            logInfo("[Session] GameResource pre-allocated P1 vPad id=" +
                    std::to_string(res.vpadInfo[0].vpadId) +
                    " dpad=" + std::to_string(res.vpadInfo[0].dpadId));
        }
        if (res.vpadInfo.size() >= 2 && res.vpadInfo[1].vpadId > 0 &&
            res.vpadInfo[1].vpadId != m_vpadId.load()) {
            m_vpadId2.store(res.vpadInfo[1].vpadId);
            m_dpadId2.store(res.vpadInfo[1].dpadId);
            m_vpad2FromLs.store(false);
            m_allocatedVPad2.store(true);
            logInfo("[Session] GameResource pre-allocated P2 vPad id=" +
                    std::to_string(res.vpadInfo[1].vpadId) +
                    " dpad=" + std::to_string(res.vpadInfo[1].dpadId));
        }
    }
    if (aborted()) return;

    // 5. Edge /launch（主线路失败时自动尝试 GameResource.spareAddresses 备用线路）
    setPhase(SessionPhase::LaunchingEdge, "拉起边缘渲染容器 (/launch)...");
    std::string activeEdgeIp = res.ipv4;
    int activeBasePort = res.basePort;
    ytcx::EdgeLaunchParams lp;
    lp.edgeIp = activeEdgeIp;
    lp.basePort = activeBasePort;
    lp.flowId = applyRes.flowId;
    lp.userId = realUserId;
    lp.pkgName = startInfo.pkgName;
    lp.deviceId = cfg.deviceId;
    lp.aSessionId = res.aSessionId;
    lp.vSessionId = res.vSessionId;
    lp.cSessionId = res.cSessionId;
    const int desiredLv = m_desiredVideoLevel.load();
    const int launchWidth = (desiredLv != cfg.videoLevel) ? (desiredLv == 2 ? 1920 : 1280) : cfg.width;
    const int launchHeight = (desiredLv != cfg.videoLevel) ? (desiredLv == 2 ? 1080 : 720) : cfg.height;
    lp.width = launchWidth;
    lp.height = launchHeight;
    lp.maxFps = cfg.maxFps;
    lp.clientId = unixMillisNow();
    lp.videoLevel = desiredLv;
    lp.vqFirst = cfg.vqFirst;
    lp.vibration = true;

    ytcx::EdgeLaunchResult launchRes;
    {
        bool edgeTransportErr = false;
        bool launched = ytcx::edgeLaunch(lp, launchRes, &err, &m_stopRequested, &edgeTransportErr);
        if (!launched && !aborted() &&
            (edgeTransportErr || isLikelyTransientNetworkError(err))) {
            logWarn("[Session] edge /launch transient error (" + err + "), retrying once");
            if (sleepInterruptible(600) && !aborted()) {
                err.clear();
                edgeTransportErr = false;
                launched = ytcx::edgeLaunch(lp, launchRes, &err, &m_stopRequested, &edgeTransportErr);
            }
        }
        if (!launched && !aborted()) {
            for (const auto& spare : res.spareAddresses) {
                if (aborted()) break;
                if (spare.ipv4.empty() || spare.basePort <= 0) continue;
                if (spare.ipv4 == res.ipv4 && spare.basePort == res.basePort) continue;
                logWarn("[Session] edge /launch failed on primary " + activeEdgeIp + ":" +
                        std::to_string(activeBasePort) + " (" + err + "), trying spare " +
                        spare.ipv4 + ":" + std::to_string(spare.basePort) +
                        (spare.domain.empty() ? std::string() : (" (" + spare.domain + ")")));
                lp.edgeIp = spare.ipv4;
                lp.basePort = spare.basePort;
                lp.clientId = unixMillisNow();
                err.clear();
                edgeTransportErr = false;
                if (ytcx::edgeLaunch(lp, launchRes, &err, &m_stopRequested, &edgeTransportErr)) {
                    activeEdgeIp = spare.ipv4;
                    activeBasePort = spare.basePort;
                    launched = true;
                    logInfo("[Session] edge /launch OK via spare " + activeEdgeIp + ":" +
                            std::to_string(activeBasePort));
                    break;
                }
            }
        }
        if (aborted()) {
            return;
        }
        if (!launched) {
            setPhase(SessionPhase::Failed, "边缘容器启动失败", err);
            return;
        }
    }
    const std::string effectiveCSessionId =
        launchRes.cSessionId.empty() ? res.cSessionId : launchRes.cSessionId;
    const int effectiveMaxVpad =
        (launchRes.maxVpadNum > 0) ? launchRes.maxVpadNum : res.vpadTotal;
    m_vpadCapability.store(launchRes.vpadCapability);
    m_maxVpadNum.store(effectiveMaxVpad);
    {
        std::lock_guard lock(m_edgeMu);
        m_edgeIp = activeEdgeIp;
        m_edgeBasePort = activeBasePort;
        m_edgeFlowId = applyRes.flowId;
        m_cSessionId = effectiveCSessionId;
    }

    logInfo("[Session] /launch OK sigPort=" + std::to_string(launchRes.signalingPort) +
            " enc=" + std::to_string(launchRes.encodedWidth) + "x" +
            std::to_string(launchRes.encodedHeight) +
            " vpadCap=" + std::to_string(launchRes.vpadCapability) +
            " maxVpad=" + std::to_string(effectiveMaxVpad));
    if (aborted()) return;

    // 6. Media, Rumble, Input & WebRTC Setup
    setPhase(SessionPhase::ConnectingWebRTC, "建立 WebRTC P2P 与硬解管线...");

    net::RtcConfig rcfg;
    rcfg.edgeIp = activeEdgeIp;
    rcfg.signalingPort = launchRes.signalingPort;
    rcfg.uid = realUserId + "_" + res.aSessionId + "_" + res.vSessionId + "_" + effectiveCSessionId;
    rcfg.aSessionId = res.aSessionId;
    rcfg.vSessionId = res.vSessionId;
    rcfg.cSessionId = effectiveCSessionId;
    rcfg.noTlsVerify = true;
    rcfg.vqFirst = cfg.vqFirst;
    rcfg.videoLevel = m_desiredVideoLevel.load();
    // 1x 费率档（billingTier=0）把 REMB 上报上限压到 12 Mbps，避免 level 3 在 1x 费率下
    // 吃掉超过 12 Mbps 的带宽而亏损；1.5x 档保持原有 20 Mbps 上限。
    rcfg.rembBitrateBps = rembBitrateBpsForBillingTier(cfg.billingTier);
    // 官方按 access_info 下发的区域专用 STUN 打洞；拿不到就用内置公共 STUN
    rcfg.areaStunHost = applyRes.areaStunAddress;
    rcfg.areaStunPort = applyRes.areaStunPort;
    if (!rcfg.areaStunHost.empty()) {
        logInfo("[Session] area STUN " + rcfg.areaStunHost + ":" +
                std::to_string(rcfg.areaStunPort));
    }

    auto rtcSess = std::make_unique<net::RtcSession>(rcfg);

    m_video.setKeyFrameRequester([&rtcPtr = *rtcSess]() { rtcPtr.requestKeyFrame(); });
    m_video.setNackRequester([&rtcPtr = *rtcSess](const std::vector<uint16_t>& missing) {
        rtcPtr.sendNack(missing);
    });
    m_video.setFirstFrameCallback([this, &rtcPtr = *rtcSess]() {
        rtcPtr.notifyVideoFrameDecoded();
        m_firstFrame.store(true);
        const int64_t applyMs = m_applyOkMs.load();
        if (applyMs > 0) {
            const int64_t ff = unixMillisNow() - applyMs;
            m_firstFrameMs.store(ff);
            logInfo("[Perf] first frame after apply " + std::to_string(ff) + "ms");
        }
        setPhase(SessionPhase::Streaming, "串流中");
        std::lock_guard lock(m_compMu);
        if (m_be && m_be->isConnected()) {
            m_be->sendStreamStatus(true);
            logInfo("[Session] sent BE cmd=37 CGCNtfStreamStatus(playing=1)");
        }
    });

    // The cloud only encodes HEVC when the capability report asked for it, so
    // the decode side follows the same switch. Auto-detect downgrades back to
    // H.264 if an older edge ignores the report.
    const bool wantHevc = Settings::instance().use_hevc();
    m_video.setCodec(wantHevc ? video::VideoCodec::H265 : video::VideoCodec::H264);
    m_video.setCodecAutoDetect(wantHevc);
    m_video.start(cfg.width, cfg.height, cfg.maxFps, cfg.lowLatencyMode);

    m_audio.setVolume(cfg.audioVolumePercent);
    m_audio.start();

    m_rumble.setEnabled(cfg.rumbleEnabled);
    m_rumble.setStrengthPercent(cfg.rumbleStrengthPercent);
    m_rumble.setPlayerVPadIds(static_cast<uint16_t>(m_vpadId.load()),
                              static_cast<uint16_t>(m_vpadId2.load()));
    m_rumble.start();

    m_input.setInvertStickY(cfg.invertStickY);
    m_input.setSwapAbXy(cfg.swapAbXy);
    m_input.setDualPadAuto(cfg.dualPadAuto);
    m_input.setPlayerVPadId(0, static_cast<uint16_t>(m_vpadId.load()));
    m_input.setPlayerVPadId(1, static_cast<uint16_t>(m_vpadId2.load()));
    m_input.setTouchMouseMode(cfg.touchMouseMode);
    m_input.setGyroMode(cfg.gyroMode);
    m_input.setGyroTarget(cfg.gyroTarget);
    m_input.setGyroSensitivityPercent(cfg.gyroSensitivityPercent);
    m_input.setGyroAntiDeadzonePercent(cfg.gyroAntiDeadzonePercent);
    m_input.setGyroInvertX(cfg.gyroInvertX);
    m_input.setGyroInvertY(cfg.gyroInvertY);
    m_input.setRoutingChangedCallback([this](const input::DualPadRouting& routing) {
        m_rumble.setPadRouting(routing.p1HasHandheld, routing.p1WirelessSlot, routing.p2WirelessSlot);
    });
    m_input.setPlayer2PresenceCallback([this](bool connected) {
        logInfo(std::string("[Input] P2 controller ") + (connected ? "connected" : "disconnected"));
        {
            std::lock_guard lock(m_stateMu);
        }
        m_stopCv.notify_all();
    });
    m_input.setSendCallback([&rtcPtr = *rtcSess](const std::vector<uint8_t>& pkt) {
        return rtcPtr.sendControlPacket(pkt);
    });
    m_input.setSendBytesCallback([&rtcPtr = *rtcSess](const uint8_t* data, size_t len) {
        return rtcPtr.sendControlPacket(data, len);
    });
    m_input.setOverlayComboCallback([this]() {
        OverlayComboCallback cb;
        {
            std::lock_guard lock(m_cbMu);
            cb = m_overlayCb;
        }
        if (cb) cb();
    });
    m_input.start();

    rtcSess->setVideoRtpCallback([this](uint16_t seq, uint8_t pt, const uint8_t* pl, size_t len, bool m, uint32_t ts) {
        m_video.pushRtp(seq, pt, pl, len, m, ts);
    });
    rtcSess->setAudioOpusCallback([this](uint8_t, const uint8_t* pl, size_t len, uint16_t seq, uint32_t ts) {
        m_audio.pushOpusPacket(pl, len, seq, ts);
    });
    rtcSess->setPacketLossCallback([this](int64_t delta) {
        m_video.onTransportLoss(delta);
    });
    rtcSess->setRumbleCallback([this](const input::RumbleEvent& ev) {
        m_rumble.submit(ev);
    });

    if (!rtcSess->start(15000, &err, &m_stopRequested)) {
        m_input.stop();
        m_rumble.stop();
        m_video.stop();
        m_audio.stop();
        if (!aborted()) {
            setPhase(SessionPhase::Failed, "WebRTC 信令连接失败", err);
        }
        return;
    }

    {
        std::lock_guard lock(m_compMu);
        m_rtc = std::move(rtcSess);
    }

    setPhase(SessionPhase::WaitingFirstFrame, "等待云端首帧 H.264 解码...");

    // 8. 后台多区域测速（官方 muti_area_rtt 等价实现）：开流稳定后探测「除当前节点外」的
    //    各个区域机房，算 p95 落盘，供下一次 union apply 的 dialtest_history_data 上报。
    {
        const std::string lpUuid = applyRes.lpUuid;
        const std::string flowId = applyRes.flowId;
        const std::string currentWs = applyRes.currentDialWsUrl;
        const int64_t dialPkg = startInfo.pkgName;
        m_dialThread = std::thread([this, lpUuid, flowId, currentWs, dialPkg]() {
            auto waitMs = [this](int ms) -> bool {
                std::unique_lock lock(m_stateMu);
                return !m_stopCv.wait_for(lock, std::chrono::milliseconds(ms),
                                          [this]() { return m_stopRequested.load(); });
            };
            // 先等首帧（最多 60s），再等 10s —— 探测绝不与首帧抢 Wi-Fi 队列
            for (int i = 0; i < kDialWarmupWaitFirstFrameMs / 500 && !m_firstFrame.load(); ++i) {
                if (!waitMs(500) || m_stopRequested.load()) return;
            }
            if (!waitMs(kDialStartDelayMs) || m_stopRequested.load()) {
                return;
            }
            std::string clientIp;
            std::string dialErr;
            std::vector<ytcx::DialSample> points;
            if (!ytcx::dialFetchPoints(lpUuid, dialPkg, flowId, points, &clientIp, &dialErr,
                                       &m_stopRequested)) {
                logWarn("[Dial] fetch dialpoints failed: " + dialErr);
                return;
            }
            logInfo("[Dial] dialpoints=" + std::to_string(points.size()) +
                    " clientIp=" + clientIp);
            if (!currentWs.empty()) {
                points.erase(std::remove_if(points.begin(), points.end(),
                                            [&currentWs](const ytcx::DialSample& s) {
                                                return s.rttWsUrl == currentWs;
                                            }),
                             points.end());
            }
            auto existingCache = ytcx::loadDialCache(ytcx::dialCachePath());
            if (ytcx::shouldSkipDialProbe(existingCache, points, clientIp, unixMillisNow() / 1000)) {
                logInfo("[Dial] probe skipped (cooldown active for " + clientIp +
                        ", all " + std::to_string(points.size()) + " points failed recently)");
                return;
            }
            auto probed = ytcx::dialProbe(std::move(points), kDialAttemptsPerPoint,
                                          ytcx::kDialTimeoutMs, &m_stopRequested, 1);
            if (m_stopRequested.load()) {
                return;
            }
            auto cache = ytcx::mergeDialCache(std::move(existingCache), probed);
            if (ytcx::saveDialCache(ytcx::dialCachePath(), cache)) {
                logInfo("[Dial] cache saved entries=" + std::to_string(cache.size()));
            } else {
                logWarn(std::string("[Dial] cache save failed: ") + ytcx::dialCachePath());
            }
            int bestIdx = -1;
            for (size_t i = 0; i < probed.size(); ++i) {
                if (probed[i].rtt95 >= ytcx::kDialFailMs) continue;
                if (bestIdx < 0 || probed[i].rtt95 < probed[static_cast<size_t>(bestIdx)].rtt95) {
                    bestIdx = static_cast<int>(i);
                }
            }
            if (bestIdx >= 0) {
                const auto& best = probed[static_cast<size_t>(bestIdx)];
                logInfo("[Dial] best area=" + std::to_string(best.areaType) +
                        " idc=" + std::to_string(best.idc) +
                        " p95=" + std::to_string(best.rtt95) + "ms");
            }
        });
    }

    // 7. vPad lifecycle thread: wait for control channel open (or fallback window),
    //    allocate P1 and on-demand P2 via Edge /addVPad2 (vpadCapability == 1) or BE cmd=33.
    m_vpadAllocThread = std::thread([this]() {
        auto waitMs = [this](int ms) -> bool {
            std::unique_lock lock(m_stateMu);
            return !m_stopCv.wait_for(lock, std::chrono::milliseconds(ms),
                                      [this]() { return m_stopRequested.load(); });
        };
        auto isControlOpen = [this]() -> bool {
            std::lock_guard lock(m_compMu);
            return m_rtc && m_rtc->stats().controlOpen;
        };
        auto allocVPad = [this](int playerIdx, const char* reason) -> bool {
            const int dpadId = playerIdx;
            if (m_vpadCapability.load() == 1) {
                std::string edgeIp;
                int edgeBasePort = 0;
                std::string flowId;
                std::string cSessionId;
                {
                    std::lock_guard lock(m_edgeMu);
                    edgeIp = m_edgeIp;
                    edgeBasePort = m_edgeBasePort;
                    flowId = m_edgeFlowId;
                    cSessionId = m_cSessionId;
                }
                if (edgeIp.empty() || edgeBasePort <= 0 || flowId.empty() || cSessionId.empty()) {
                    return false;
                }
                ytcx::EdgeVPadResult vpRes;
                std::string vpErr;
                const char* vpadName = (playerIdx == 0) ? "Switch-P1" : "Switch-P2";
                const bool ok = ytcx::edgeAddVPad(edgeIp, edgeBasePort, flowId, cSessionId,
                                                  dpadId, vpadName, vpRes, &vpErr,
                                                  &m_stopRequested);
                if (ok && vpRes.retCode == 0 && vpRes.vpadId > 0) {
                    if (playerIdx == 0) {
                        m_vpadId.store(vpRes.vpadId);
                        m_dpadId1.store(vpRes.dpadId);
                        m_vpad1FromLs.store(true);
                        m_allocatedVPad.store(true);
                        m_input.setPlayerVPadId(0, static_cast<uint16_t>(vpRes.vpadId));
                        m_rumble.setPlayerVPadIds(static_cast<uint16_t>(vpRes.vpadId),
                                                  static_cast<uint16_t>(m_vpadId2.load()));
                        logInfo(std::string("[Session] Edge /addVPad2 P1 OK (") + reason +
                                "): id=" + std::to_string(vpRes.vpadId) +
                                " dpad=" + std::to_string(vpRes.dpadId));
                    } else if (vpRes.vpadId != m_vpadId.load()) {
                        m_vpadId2.store(vpRes.vpadId);
                        m_dpadId2.store(vpRes.dpadId);
                        m_vpad2FromLs.store(true);
                        m_allocatedVPad2.store(true);
                        m_vpad2Denied.store(false);
                        m_input.setPlayerVPadId(1, static_cast<uint16_t>(vpRes.vpadId));
                        m_rumble.setPlayerVPadIds(static_cast<uint16_t>(m_vpadId.load()),
                                                  static_cast<uint16_t>(vpRes.vpadId));
                        logInfo(std::string("[Session] Edge /addVPad2 P2 OK (") + reason +
                                "): id=" + std::to_string(vpRes.vpadId) +
                                " dpad=" + std::to_string(vpRes.dpadId));
                    }
                    return true;
                }
                logWarn(std::string("[Session] Edge /addVPad2 P") + std::to_string(playerIdx + 1) +
                        " failed (" + reason + "): ret=" + std::to_string(vpRes.retCode) +
                        " desc=" + vpRes.codeDesc + " err=" + vpErr);
                return false;
            }

            std::lock_guard lock(m_compMu);
            if (m_be && m_be->isConnected()) {
                if (m_be->sendAllocVPad({}, 65535, 0, dpadId)) {
                    logInfo(std::string("[Session] sent cmd=33 CGReqAllocVPad dpad=") +
                            std::to_string(dpadId) + " (" + reason + ")");
                    return true;
                }
            }
            return false;
        };

        // Wait until control DC is open (up to 8s) so agent/edge readiness is clean.
        for (int i = 0; i < 40 && !isControlOpen(); ++i) {
            if (!waitMs(200) || m_stopRequested.load()) {
                return;
            }
        }
        if (!waitMs(1500) || m_stopRequested.load()) {
            return;
        }

        // 1P allocation (skipped if GameResource cmd=17 already populated vpadInfo[0]).
        int p1Attempts = 0;
        while (!m_stopRequested.load() && !m_allocatedVPad.load() && p1Attempts < 4) {
            ++p1Attempts;
            if (m_vpadCapability.load() != 1 && p1Attempts == 1 && !m_firstFrame.load()) {
                // BE cmd=33 needs the Windows vgamepad driver to come up post-launch.
                for (int w = 0; w < 25 && !m_firstFrame.load(); ++w) {
                    if (!waitMs(200) || m_stopRequested.load()) return;
                }
            }
            allocVPad(0, p1Attempts == 1 ? "P1 init" : "P1 retry");
            if (m_allocatedVPad.load()) {
                break;
            }
            if (!waitMs(2000) || m_stopRequested.load()) {
                return;
            }
        }

        // Watch for P2 controller connection and allocate P2 on demand.
        int p2Failures = 0;
        while (!m_stopRequested.load() && !m_allocatedVPad2.load()) {
            const bool p2Now = m_input.isPlayer2Connected();
            const int maxVp = m_maxVpadNum.load();
            if (!p2Now) {
                p2Failures = 0;
                if (maxVp == 0 || maxVp >= 2) {
                    m_vpad2Denied.store(false);
                }
                std::unique_lock lock(m_stateMu);
                m_stopCv.wait(lock, [this]() {
                    return m_stopRequested.load() || m_input.isPlayer2Connected();
                });
                continue;
            }

            if (maxVp > 0 && maxVp < 2) {
                if (!m_vpad2Denied.exchange(true)) {
                    logInfo("[Session] P2 vPad unavailable: server maxVpadNum=" + std::to_string(maxVp));
                }
            } else if (!m_vpad2Denied.load()) {
                const bool ok = allocVPad(1, p2Failures == 0 ? "P2 connected" : "P2 retry");
                if (m_vpadCapability.load() == 1 && ok) {
                    break;
                }
                if (!waitMs(2000) || m_stopRequested.load()) {
                    return;
                }
                if (m_allocatedVPad2.load()) {
                    break;
                }
                ++p2Failures;
                if (m_firstFrame.load() && p2Failures >= 3) {
                    m_vpad2Denied.store(true);
                    logWarn("[Session] P2 vPad denied/unavailable after retries");
                }
                continue;
            }

            std::unique_lock lock(m_stateMu);
            m_stopCv.wait(lock, [this]() {
                return m_stopRequested.load() || !m_input.isPlayer2Connected();
            });
        }
    });

    // Monitor connection health until stop() requested or connection dies
    int monitorTicks = 0;
    while (!aborted()) {
        monitorTicks++;
        if ((monitorTicks % 60) == 0 && m_firstFrame.load()) {
            const auto vst = m_video.stats();
            const auto ip = m_input.perfStats();
            std::string perf = "[Perf] aud(dec=" + std::to_string(m_audio.decodedPackets()) +
                               " drop=" + std::to_string(m_audio.droppedPackets()) +
                               " plc=" + std::to_string(m_audio.concealedPackets()) +
                               " trim=" + std::to_string(m_audio.trimmedPackets()) +
                               " lat=" + std::to_string(m_audio.latencyMs()) +
                               "ms) in(poll=" + std::to_string(ip.pollIntervalUs) +
                               "us max=" + std::to_string(ip.maxPollGapUs) +
                               "us send=" + std::to_string(ip.inputToSendUs) +
                               "us pkts=" + std::to_string(ip.packetsSent) +
                               ") vid(rtp=" + std::to_string(vst.rtpPackets) +
                               " gaps=" + std::to_string(vst.rtpGaps) +
                               " oob=" + std::to_string(vst.rtpOutOfOrder) +
                               " depack=" + std::to_string(vst.framesDepacked) +
                               " dec=" + std::to_string(vst.decodedFrames) +
                               " decUs=" + std::to_string(vst.decodeTimeUs) +
                               " dqUs=" + std::to_string(vst.decodeQueueWaitUs) +
                               " skip=" + std::to_string(vst.skippedFrames) +
                               " err=" + std::to_string(vst.decodeErrors) + ")";
#if defined(__SWITCH__) && defined(BOREALIS_USE_DEKO3D)
            auto& avh = AVFrameHolder::instance();
            perf += " avq(sz=" + std::to_string(avh.getFrameQueueSize()) +
                    " ll=" + std::string(avh.isLowLatencyMode() ? "1" : "0") +
                    " qwaitUs=" + std::to_string(avh.getRenderQueueWaitUs()) +
                    " drop=" + std::to_string(avh.getFrameDropStat()) +
                    " empty=" + std::to_string(avh.getFrameQueueEmptyStat()) +
                    " resync=" + std::to_string(avh.getFrameQueuePlayoutResyncStat()) +
                    " ovf=" + std::to_string(avh.getFrameQueueOverflowDropStat()) +
                    " pskip=" + std::to_string(avh.getFrameQueuePacingSkipStat()) +
                    " hold=" + std::to_string(avh.getFrameQueueScheduledHoldStat()) +
                    " burst=" + std::to_string(avh.getFrameQueueMaxPushBurstStat()) +
                    " fps=" + std::to_string(static_cast<int>(avh.getFrameQueueEstimatedSourceFps() + 0.5)) + ")";
#endif
#ifdef LEVELUP_RX_PROFILE
            perf += " pad(count=" + std::to_string(ip.padRoute & 0xffff) +
                    " id=" + std::to_string(ip.padRoute >> 16) +
                    " changes=" + std::to_string(ip.padChanges) +
                    " pressedPkts=" + std::to_string(ip.padPressed) + ")";
#endif
            logInfo(perf);
        }
        std::string deadReason;
        bool dead = false;
        {
            std::lock_guard lock(m_compMu);
            if (m_rtc && m_rtc->isDead(&deadReason)) {
                dead = true;
            }
        }
        if (dead) {
            setPhase(SessionPhase::Failed, "连接中断", deadReason);
            break;
        }
        if (!sleepInterruptible(500)) {
            break;
        }
    }
}

void SessionOrchestrator::requestKeyFrame() {
    m_video.requestRecoveryKeyFrame("manual UI refresh");
}

void SessionOrchestrator::setPausedForOverlay(bool paused) {
    m_input.setPaused(paused);
    m_rumble.setOverlayPaused(paused);
}

void SessionOrchestrator::setBackgroundPowerSave(bool enabled) {
    m_video.setPaused(enabled);
    m_audio.setPaused(enabled);
    m_input.setBackgroundPowerSave(enabled);
}

void SessionOrchestrator::setLowLatencyMode(bool enabled) {
    m_video.setLowLatencyMode(enabled);
}

void SessionOrchestrator::setLowLatencyMode(bool enabled) {
    m_video.setLowLatencyMode(enabled);
}

void SessionOrchestrator::setRumbleEnabled(bool enabled) {
    m_rumble.setEnabled(enabled);
}

void SessionOrchestrator::setRumbleStrengthPercent(int percent) {
    m_rumble.setStrengthPercent(percent);
}

void SessionOrchestrator::setInvertStickY(bool invert) {
    m_input.setInvertStickY(invert);
}

void SessionOrchestrator::setSwapAbXy(bool swap) {
    m_input.setSwapAbXy(swap);
}

void SessionOrchestrator::setAudioVolumePercent(int percent) {
    m_audio.setVolume(percent);
}

void SessionOrchestrator::setTouchMouseMode(input::TouchMouseMode mode) {
    m_input.setTouchMouseMode(mode);
}

void SessionOrchestrator::setGyroMode(input::GyroMode mode) {
    m_input.setGyroMode(mode);
}

void SessionOrchestrator::setGyroTarget(input::GyroTarget target) {
    m_input.setGyroTarget(target);
}

void SessionOrchestrator::setGyroSensitivityPercent(int percent) {
    m_input.setGyroSensitivityPercent(percent);
}

void SessionOrchestrator::setGyroAntiDeadzonePercent(int percent) {
    m_input.setGyroAntiDeadzonePercent(percent);
}

void SessionOrchestrator::setGyroInvertX(bool invert) {
    m_input.setGyroInvertX(invert);
}

void SessionOrchestrator::setGyroInvertY(bool invert) {
    m_input.setGyroInvertY(invert);
}

void SessionOrchestrator::setDualPadAuto(bool enabled) {
    m_input.setDualPadAuto(enabled);
}

void SessionOrchestrator::setOverlayButtonRects(bool visible,
                                                input::TouchHitRect leftBtn,
                                                input::TouchHitRect rightBtn) {
    m_input.setOverlayButtonRects(visible, leftBtn, rightBtn);
}

void SessionOrchestrator::processExternalTouches(const input::TouchPoint* touches,
                                                 size_t count,
                                                 uint32_t viewW,
                                                 uint32_t viewH,
                                                 float videoX,
                                                 float videoY,
                                                 float videoW,
                                                 float videoH) {
    m_input.processExternalTouches(touches, count, viewW, viewH, videoX, videoY, videoW, videoH);
}

void SessionOrchestrator::resetExternalTouches() {
    m_input.resetExternalTouches();
}

bool SessionOrchestrator::sendTextInput(std::string_view utf8Text) {
    if (utf8Text.empty()) {
        return false;
    }

    // Pure ASCII text is sent as real Windows VK keystrokes so games that ignore
    // clipboard paste (sub-type 50) still receive keyboard input; non-ASCII
    // (e.g. CJK) falls back to PasteText.
    if (input::isMappableAsciiText(utf8Text)) {
        const auto pkts = input::buildAsciiTextKeyboardPackets(
            utf8Text,
            [this]() { return m_input.nextSeq(); },
            static_cast<uint64_t>(unixMillisNow()));
        if (pkts.empty()) {
            return false;
        }
        std::lock_guard lock(m_compMu);
        if (!m_rtc) {
            return false;
        }
        for (const auto& pkt : pkts) {
            if (!m_rtc->sendControlPacket(pkt)) {
                return false;
            }
        }
        return true;
    }

    const auto pkt = input::buildPasteTextPacket(utf8Text);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::sendMouseMoveRelative(int16_t dx, int16_t dy) {
    if (dx == 0 && dy == 0) {
        return true;
    }
    const auto pkt = input::buildMouseMoveRelative(
        m_input.nextSeq(), static_cast<uint64_t>(unixMillisNow()), dx, dy);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::sendMouseMoveAbsolute(uint16_t x, uint16_t y) {
    const auto pkt = input::buildMouseMoveAbsolute(
        m_input.nextSeq(), static_cast<uint64_t>(unixMillisNow()), x, y);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::sendMouseButton(uint8_t button, bool down) {
    const auto pkt = input::buildMouseButton(
        m_input.nextSeq(), static_cast<uint64_t>(unixMillisNow()), button, down);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::sendMouseScroll(int dir) {
    if (dir == 0) {
        return true;
    }
    const auto pkt = input::buildMouseScroll(
        m_input.nextSeq(), static_cast<uint64_t>(unixMillisNow()), dir);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::sendKeyEvent(uint16_t vk, bool down, uint8_t mod) {
    return sendKeyboardKey(vk, down, mod);
}

bool SessionOrchestrator::sendKeyboardKey(uint16_t vk, bool down, uint8_t mod) {
    if (vk == 0) {
        return false;
    }
    const auto pkt = input::buildKeyboardPacket(
        m_input.nextSeq(),
        static_cast<uint64_t>(unixMillisNow()),
        vk,
        down,
        mod);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->sendControlPacket(pkt);
}

bool SessionOrchestrator::setVideoLevel(int level) {
    m_desiredVideoLevel.store(level);
    std::lock_guard lock(m_compMu);
    if (!m_rtc) {
        return false;
    }
    return m_rtc->setVideoLevel(level);
}

SessionStatsSnapshot SessionOrchestrator::stats() const {
    SessionStatsSnapshot snap;
    {
        std::lock_guard lock(m_stateMu);
        snap.phase = m_phase;
        snap.stageText = m_stageText;
        snap.errorText = m_errorText;
    }
    snap.firstFrameDecoded = m_firstFrame.load();
    snap.vpadId = static_cast<uint16_t>(m_vpadId.load());
    snap.vpadId2 = static_cast<uint16_t>(m_vpadId2.load());
    snap.player2Connected = m_input.isPlayer2Connected();
    snap.player2Denied = m_vpad2Denied.load();
    snap.maxVpadNum = m_maxVpadNum.load();
    snap.rumbleActive = m_rumble.isActive();
    snap.video = m_video.stats();
    snap.inputPerf = m_input.perfStats();
    snap.audioDecoded = m_audio.decodedPackets();
    snap.audioDropped = m_audio.droppedPackets();
    snap.audioConcealed = m_audio.concealedPackets();
    snap.audioLatencyMs = m_audio.latencyMs();
    {
        std::lock_guard lock(m_compMu);
        if (m_rtc) {
            snap.rtc = m_rtc->stats();
            snap.controlReady = snap.rtc.controlOpen;
        }
    }
    return snap;
}

} // namespace levelup
