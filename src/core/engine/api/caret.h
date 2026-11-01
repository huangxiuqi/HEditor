/**
 * 光标与选区的位置口径（契约）。
 *
 * 这三个类型会出现在宿主面的签名里：caretPosition / setCaretAtPosition 收 Position，
 *   选区入口收 TextSelection，cellRange 返回 CellRange。所以它们必须住在 api/ 下 ——
 *   解析器（CaretResolver）与视图（PositionView）留在内部头里，不进契约。
 */
#pragma once

#include <cstdint>

#include "core/doc/api/flow_types.h"

namespace heditor {

/**
 * 光标/选区的位置：流位置与行别。
 *
 * affinity 只影响折行/页边处画在哪一行，不改变流位置本身。它是宿主与内部共用的
 * 位置口径；旧的 (段, 偏移, 侧别) 仍由它派生。
 */
struct Position {
    /**
     * 全局流位置。
     */
    FlowPos flow = 0;

    /**
     * 行别：0 = 默认，负数贴上一行，正数贴下一行。
     */
    int affinity = 0;
};

/**
 * 文字选区：一对 Position，anchor 是不动的那一端。
 */
struct TextSelection {
    /**
     * 不动的端点。
     */
    Position anchor;

    /**
     * 移动的端点。
     */
    Position focus;

    /**
     * 两端重合。
     * @returns true = 空选区
     */
    bool empty() const { return anchor.flow == focus.flow; }
};

/**
 * 整格选区的意图：一张表上的一块矩形，加上焦点格。
 *
 * 只有这一份是"用户选了什么"。块区间、流包络、渲染用的合并区间、插入点全由它派生
 * （见 CaretResolver::setCellRange）—— 六份状态各算一遍时，改一处忘另一处就出现
 * "反白与删除范围不一致"这类错。
 */
struct CellRange {
    /**
     * 表的身份（模型节点 id，见 CellSlot::table）。
     */
    uint64_t table = 0;

    /**
     * 行范围起点（含）。
     */
    int r0 = 0;

    /**
     * 行范围终点（含）。
     */
    int r1 = -1;

    /**
     * 列范围起点（含）。
     */
    int c0 = 0;

    /**
     * 列范围终点（含）。
     */
    int c1 = -1;

    /**
     * 焦点格的行号。
     */
    int focus_row = 0;

    /**
     * 焦点格的逻辑格号。插入点钉在这一格的末尾。
     */
    int focus_cell = 0;

    /**
     * 有没有矩形（端点没设过就是空）。
     * @return true = 没有可展开的范围
     */
    bool empty() const { return r1 < r0 || c1 < c0; }
};

}  // namespace heditor
