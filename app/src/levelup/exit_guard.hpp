#pragma once

#include <atomic>
#include <cstdint>

namespace levelup {

namespace detail {
// C++17 inline 变量：所有 TU 共享同一份实例，头文件内联使用，避免宿主单测（只编部分 .cpp）
// 缺符号。
inline std::atomic<bool> g_exiting{false};
inline std::atomic<int> g_criticalRequests{0};
inline std::atomic<uint64_t> g_resumeEpoch{0};
inline std::atomic<int64_t> g_lastResumeSteadyMs{0};
} // namespace detail

/// 当前已观察到的系统唤醒计数（AppletHookType_OnResume 或墙钟跳变兜底递增）。
inline uint64_t resumeEpoch() {
    return detail::g_resumeEpoch.load(std::memory_order_acquire);
}

/// 最近一次系统唤醒的 steady_clock 毫秒时间戳；尚未发生唤醒时为 0。
inline int64_t lastResumeSteadyMs() {
    return detail::g_lastResumeSteadyMs.load(std::memory_order_acquire);
}

/// 距离最近一次系统唤醒经过的毫秒数；尚未发生唤醒时返回 -1。
inline int64_t msSinceLastResume(int64_t nowSteadyMs) {
    const int64_t last = lastResumeSteadyMs();
    if (last <= 0) {
        return -1;
    }
    return nowSteadyMs > last ? (nowSteadyMs - last) : 0;
}

/// 记录一次系统唤醒，并递增唤醒代次（线程安全）。
inline void recordSystemResume(int64_t nowSteadyMs) {
    detail::g_lastResumeSteadyMs.store(nowSteadyMs, std::memory_order_release);
    detail::g_resumeEpoch.fetch_add(1, std::memory_order_acq_rel);
}

/// 仅用于宿主单元测试重置唤醒状态。
inline void resetSystemResumeStateForTest() {
    detail::g_lastResumeSteadyMs.store(0, std::memory_order_release);
    detail::g_resumeEpoch.store(0, std::memory_order_release);
}

/// 是否已经收到系统的退出请求（Horizon 的「关闭软件」）。
/// 退出路径上（析构、join、curl 中断）用它判断要不要走快速路径。
inline bool isExiting() {
    return detail::g_exiting.load();
}

/// 是否有"退出时也必须跑完"的关键请求在进行（例如云端 stopGame 释放实例）。
inline bool inCriticalRequest() {
    return detail::g_criticalRequests.load() > 0;
}

class CriticalRequestScope {
  public:
    CriticalRequestScope() {
        detail::g_criticalRequests.fetch_add(1);
    }
    ~CriticalRequestScope() {
        detail::g_criticalRequests.fetch_sub(1);
    }
    CriticalRequestScope(const CriticalRequestScope&) = delete;
    CriticalRequestScope& operator=(const CriticalRequestScope&) = delete;
};

/// 注册 applet hook：收到 AppletHookType_OnExitRequest 时
///   1) 记日志（定位卡点用）
///   2) appletSetMediaPlaybackState(false)（撤回"播放中"声明）
///   3) 停掉空闲震动看门狗 + 震动归零
///   4) 使用 libnx 原生 Thread 启动 3 秒硬退出兜底（不调用在 Switch 上恒返回 ENOSYS 的 std::thread::detach）
/// 兜底存在的必要性：串流状态下系统发来的关闭指令如果被卡住的 join / 网络 / deko3d
/// present 拖住，Horizon 会直接报「软件无法关闭」。兜底线程到点 svcExitProcess，
/// 进程一退出系统就认为关闭成功。
void installExitGuard();

/// 正常主循环返回、优雅退出已完成时调用：取消 applet hook，并通知硬退出兜底线程
/// 提前返回、回收其线程资源。
void finishExitGuard();

/// 失焦（后台）时把帧率压到 2 fps。这样在串流（NoSuspend）模式下 applet 消息（含退出请求）
/// 仍能被及时处理，同时不会把 deko3d 的三缓冲全部写满后把主循环卡死在 presentImage 上。
/// 在大厅（SuspendHomeSleep）模式下后台由系统直接挂起，始终保持 vsync（0），避免休眠唤醒
/// 丢失 OnFocusState 事件后限帧卡死在 2 fps。
void installBackgroundFrameLimiter();

/// 控制 Horizon OS 在切到 HOME 桌面时是否允许直接挂起（冻结）本进程：
///   - true（大厅）：AppletFocusHandlingMode_SuspendHomeSleep，后台零功耗零发热，并恢复 vsync
///   - false（串流）：AppletFocusHandlingMode_NoSuspend，保持 WebRTC/心跳不断连
void setBackgroundSuspendAllowed(bool allow);

/// 查询当前是否处于大厅（SuspendHomeSleep）模式；串流（NoSuspend）模式下返回 false。
bool isBackgroundSuspendAllowed();

/// 控制大厅空闲自适应限帧：true 时大厅降至 20fps，交互瞬间恢复 vsync(0)；
/// 串流（NoSuspend）模式下忽略此标志。
void setLobbyIdleFrameLimit(bool idle);

/// 按当前 suspend 模式与系统实际焦点状态（appletGetFocusState）校正限帧设置，
/// 防止长休眠唤醒后回到大厅仍停留在后台 2 fps 限帧。
void syncFrameLimiter();

} // namespace levelup
