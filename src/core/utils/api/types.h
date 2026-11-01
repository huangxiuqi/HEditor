/**
 * 基础类型。全部与平台无关——这一层在原生和 WASM 上是同一份代码。
 */
#pragma once

#include <cstdint>

namespace heditor {

struct Color {
    /**
     * 四个通道：红、绿、蓝、不透明度（0~255）。
     */
    uint8_t r = 0, g = 0, b = 0, a = 255;

    /**
     * 造一个不透明颜色。
     * @param r_ 红
     * @param g_ 绿
     * @param b_ 蓝
     * @return 不透明度 255 的颜色
     */
    static Color rgb(uint8_t r_, uint8_t g_, uint8_t b_) { return Color{r_, g_, b_, 255}; }

    /**
     * 逐字段相等。显式默认而不是靠调用方手写：字符属性集合要靠它判断"两个 run 的标记是否
     * 相同"，漏比一个通道就会把两个不同的颜色判成同一个。
     */
    bool operator==(const Color& o) const = default;
};

struct Point {
    /**
     * 横坐标与纵坐标（磅）。
     */
    float x = 0.0f, y = 0.0f;
};

struct Rect {
    /**
     * 矩形：左上角与宽高（磅）。
     */
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};

/**
 * 两个矩形的并集（能同时包住它们的最小矩形）。
 *
 * 页缓存合并脏矩形、场景求脏区上界都要它。放这里是因为它是纯几何，两个引擎文件
 *   各写一份的时候连注释都是同一句话。
 * @param a 一个矩形
 * @param b 另一个矩形
 * @return 并集
 */
inline Rect rectUnion(const Rect& a, const Rect& b) {
    const float x0 = a.x < b.x ? a.x : b.x;
    const float y0 = a.y < b.y ? a.y : b.y;
    const float ax1 = a.x + a.w;
    const float bx1 = b.x + b.w;
    const float ay1 = a.y + a.h;
    const float by1 = b.y + b.h;
    const float x1 = ax1 > bx1 ? ax1 : bx1;
    const float y1 = ay1 > by1 ? ay1 : by1;
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

/**
 * 一组宽高（磅），与位置无关。
 *
 * 图片尺寸、页度量、绘制目标都是这个形状。打包它的价值不在少写两个参数：签名里出现
 *   Size 时，"这里要的是一组尺寸"不用靠参数名去猜，也不会出现"只给了宽"的调用。
 */
struct Size {
    /**
     * 宽与高（磅）。
     */
    float w = 0.0f, h = 0.0f;

    /**
     * 逐字段相等。
     * @param o 另一个尺寸
     * @returns 宽高都相同
     */
    bool operator==(const Size& o) const = default;
};

/**
 * 页内的一条横带（磅）。
 *
 * 用来替"两个可空 float 指针"那一对出参：两半永远同生同死，而分开传时"给了下界、
 *   没给上界"是合法签名，跑起来却是一条没有上沿的带。
 *
 * 带是"只重画纵向这一段"的裁剪口径，两端都含。
 */
struct Band {
    /**
     * 下界（页内 y，磅）。
     */
    float lo_pt = 0.0f;

    /**
     * 上界（页内 y，磅）。
     */
    float hi_pt = 0.0f;
};

/**
 * 页号加页内矩形（页面坐标，磅）。
 *
 * 光标矩形、选区矩形、控件矩形都是这个形状。定义放在工具层，是因为光标与选区那一层
 * （CaretResolver）也要用它，而那一层不该反过来依赖引擎头。
 */
struct PageRect {
    /**
     * 页号（0 起）。
     */
    int page = 0;

    /**
     * 页内矩形（页面坐标，磅）。
     */
    Rect r_pt{};
};

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace heditor
