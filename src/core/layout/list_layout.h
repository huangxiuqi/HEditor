/**
 * 列表计数：整篇排版与后缀重分页共用的纯函数。
 *
 * 编号不是块自己的字段，而是文档顺序上的派生量：同一个块前面少了一项、换成别的样式
 * 或改了层级，它的显示编号就跟着变。所以计数状态随排版状态走（见 ReflowState::list），
 * 每段的起始状态都记一份，续排与后缀复用才认得"编号从前一段接着数"。
 */
#pragma once

#include "core/layout/api/layout.h"

namespace heditor {

/**
 * 每级列表缩进（磅）：第 level 级缩进 (level + 1) 乘它。
 */
inline constexpr float kListIndentStepPt = 24.0f;

/**
 * 列表标记右缘与行首文字左沿的间隙（磅）。
 */
inline constexpr float kListMarkGapPt = 4.0f;

/**
 * 本段显示出来的列表信息。
 */
struct ListStep {
    /**
     * 本段是不是列表段。
     */
    bool listed = false;

    /**
     * 列表样式。
     */
    LineListStyle style = LineListStyle::None;

    /**
     * 层级（0..8，已夹进范围）。
     */
    int level = 0;

    /**
     * 有序列表的显示编号；无序列表与正文为 0。
     */
    int number = 0;
};

/**
 * 按本段的列表属性推进计数状态，并给出本段显示的编号。
 *
 * 规则：非列表段清空状态；样式变化（含从非列表进入）重置计数并按本段起始编号起算；
 * 同级连续加一；进入更深层级时该级取本段起始编号、更深的级清零；回到上层时接着该层
 * 最近的编号加一（该层此前未激活则取本段起始编号）。
 *
 * @param block 本段块（读 list_style / list_level / list_start）
 * @param state 进入本段时的计数状态；返回时已推进到本段结束
 * @return 本段的显示信息
 */
ListStep advanceListState(const BlockSpec& block, ListState* state);

}  // namespace heditor
