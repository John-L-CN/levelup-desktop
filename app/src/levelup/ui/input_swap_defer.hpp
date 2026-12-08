#pragma once

#include <borealis.hpp>

namespace levelup::ui {

/// A-B / X-Y 交换键位的「延迟生效器」。
///
/// 为什么需要：`brls::Application::setSwapInputKeys()` 是下一帧就按新映射重算按键状态的。
/// 用户在「按键翻转」开关上按下确认（A）的那一帧设置生效，而手指还按着这颗物理键，
/// 下一帧它就被映射成 B；borealis 判定 B「刚刚按下」→ 立刻触发背面的「返回」动作，
/// 模态框被当场关掉。表现出来就是「按确认后瞬间确认键变返回，直接退出菜单」。
///
/// 处理方式：把生效时机推迟到「A/B/X/Y 四个动作键全部松开」之后（run loop 尾帧）。
/// 交换只涉及这四个键，全部松开时切换不会产生任何「刚按下」的边沿，也就不会误触返回。
///
/// 注意：这里刻意保留一个常驻的 run loop 订阅且永不解绑——borealis 的
/// `Event::fire()` 在回调里解绑自身会让范围 for 的迭代器失效（UB），
/// 而应用退出后静态对象的析构又可能晚于 `Application` 的静态事件对象。
/// 空闲时它只是每帧读一次 pending 标志，代价可以忽略。
void requestSwapInputKeysDeferred(bool swap);

/// 立即生效（启动时按配置初始化等本来就不存在按键边沿的场景）。
void applySwapInputKeysNow(bool swap);

/// 丢弃尚未生效的请求（页面关闭 / 返回大厅时调用，避免过期的意图被延后执行）。
void cancelPendingSwapInputKeys();

} // namespace levelup::ui
