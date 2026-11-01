/**
 * control 的内部补充。
 *
 * 公开部分在 api/control.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/control.h"

namespace heditor {

/**
 * outer 是否覆盖 inner（闭区间语义，允许相等）。
 */
inline bool rangeCovers(const ControlRange& outer, const ControlRange& inner) {
    if (inner.start < outer.start) return false;
    if (outer.end < inner.end) return false;
    return true;
}

/**
 * start <= pos < end（半开语义）：pos 落在控件内容里。
 */
inline bool rangeContainsContent(const ControlRange& r, FlowPos pos) {
    if (pos < r.start) return false;
    if (!(pos < r.end)) return false;  // 用 !(pos < end) 表达 pos >= end
    return true;
}

/**
 * start <= pos <= end（闭区间语义）。
 * 为什么插入点判定要用闭区间：在区间末尾追加是合法编辑
 * （"主诉"栏打到最后一个字之后继续打），插进去的内容仍然属于这个控件。
 * 而 [start, end) 是内容的范围，两者差一个位置，不能混用。
 */
inline bool rangeAllowsInsert(const ControlRange& r, FlowPos pos) {
    if (pos < r.start) return false;
    if (r.end < pos) return false;
    return true;
}

/**
 * 代码转种类（落盘用的是代码）。
 * @param code 代码
 * @return 种类；不认识的代码按文本输入处理
 */
ControlKind controlKindFromCode(int code);

/**
 * 区间树判父子关系用的包含：rangeCovers 再排除掉"完全重合"这一种。
 *
 * 完全重合的两段区间谁也不是谁的父（互为兄弟）—— 不排除的话它们会互相认父，
 * 深度当场失控（两段的 depth 都会涨到上限，括号也跟着画成嵌套的）。
 *   三连可编辑字段把后两个都删空之后就是这个形状：两段都成了零宽、且落在同一个偏移上。
 *
 * 零宽区间落在邻居端点上（[5,7) 与 [7,7)）仍然算包含，这一条必须留着：
 *   它是"刚删空的字段在自己那个位置上是最内层"的来源。少了它，位置 7 会被左邻居
 *   抢走，那个字段就再也接不住输入 —— 正是"中间控件删空后光标进不去"那个缺陷。
 */
inline bool rangeContainsForNesting(const ControlRange& outer, const ControlRange& inner) {
    if (outer.start == inner.start && outer.end == inner.end) return false;
    return rangeCovers(outer, inner);
}

}  // namespace heditor
