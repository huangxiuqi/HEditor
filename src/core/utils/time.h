/**
 * 计时。原先躺在 engine.cpp 的匿名 namespace 里，按职责拆分后排版、绘制、审计
 * 三块都要用它。提到公共位置是为了只有一份实现 —— 各写一份的话，统计口径会在
 * 不知不觉间分叉，而性能数字正是靠这些统计互相印证。
 */
#pragma once

#include <chrono>

namespace heditor {
/**
 * 单调时钟。用 steady_clock 而不是 system_clock：后者会被对时改动往回跳，
 * 一次往回跳能让耗时变成负数。
 */
using Clock = std::chrono::steady_clock;

/**
 * 从 t0 到现在的毫秒数。
 */
inline double msSince(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

/**
 * 两个计时点之间的毫秒数。
 *
 * 与 msSince 并存而不是让它一个函数兼两职：分段耗时统一写成 spanMs(上一段结束, 这一段结束)，
 *   读的时候不用回头确认"这个 t0 是哪一刻"。
 */
inline double spanMs(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

}  // namespace heditor
