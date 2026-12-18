#include "core/layout/list_layout.h"

namespace heditor {

ListStep advanceListState(const BlockSpec& block, ListState* state) {
    ListStep out;
    if (state == nullptr) return out;
    const LineListStyle style = block.list_style;
    if (style == LineListStyle::None) {
        // 正文段结束任何列表上下文：之后的列表从自己的起始编号重新数。
        *state = ListState{};
        return out;
    }
    int level = block.list_level;
    if (level < 0) level = 0;
    if (level > kMaxListLevel) level = kMaxListLevel;
    const int start = block.list_start < 1 ? 1 : block.list_start;

    out.listed = true;
    out.style = style;
    out.level = level;

    if (state->style != style) {
        // 换了样式等同开一份新列表：各级清零，本层从起始编号起算。
        *state = ListState{};
        state->style = style;
        state->level = level;
        state->counts[level] = start;
    } else if (level > state->level) {
        // 进入子级：该级首项取起始编号，更深的级清零。
        for (int l = level; l <= kMaxListLevel; ++l) state->counts[l] = 0;
        state->counts[level] = start;
    } else if (level == state->level) {
        if (state->counts[level] <= 0) {
            state->counts[level] = start;
        } else {
            state->counts[level] += 1;
        }
        for (int l = level + 1; l <= kMaxListLevel; ++l) state->counts[l] = 0;
    } else {
        // 回到上层：接着该层最近的编号；该层此前未激活（跳级）则取起始编号。
        for (int l = level + 1; l <= kMaxListLevel; ++l) state->counts[l] = 0;
        if (state->counts[level] <= 0) {
            state->counts[level] = start;
        } else {
            state->counts[level] += 1;
        }
    }
    state->level = level;
    out.number = style == LineListStyle::Decimal ? state->counts[level] : 0;
    return out;
}

}  // namespace heditor
