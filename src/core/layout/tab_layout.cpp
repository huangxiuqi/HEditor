#include "core/layout/tab_layout.h"

#include <algorithm>
#include <cmath>

namespace heditor {

namespace {

/**
 * 停靠位判定的容差（磅）：浮点累加可能把恰好落在制表位上的笔位算成略小于它，
 * 不留容差会原地再停一次、多跳一格。
 */
constexpr float kTabEps = 0.001f;

/**
 * 制表符之后那一段文字的固定宽度：到下一个制表符或段尾为止。
 *
 * 占位簇（括号、原子）的宽度也在 cluster_adv_pt 里，一并计入。
 *
 * @param bs 整形结果
 * @param tab_index 制表符簇下标
 * @return 后续段宽度（磅）
 */
float followingSegmentWidth(const BlockShaping& bs, size_t tab_index) {
    float w = 0.0f;
    for (size_t j = tab_index + 1; j < bs.clusters.size(); ++j) {
        if (bs.clusters[j].tab) break;
        w += bs.cluster_adv_pt[j];
    }
    return w;
}

}  // namespace

float tabClusterAdvancePt(const BlockSpec& block, const BlockShaping& bs, size_t index,
                          float x_pt) {
    const float pos = std::max(x_pt, 0.0f);
    float stop = -1.0f;
    LineTabAlign align = LineTabAlign::Left;
    for (const TabStopSpec& s : block.tab_stops) {
        if (s.pos_pt > pos + kTabEps) {
            stop = s.pos_pt;
            align = s.align;
            break;
        }
    }
    if (stop < 0.0f) {
        // 没有更靠后的显式制表位：默认间隔的整数倍网格，左对齐。
        const float step = kDefaultTabStopPt;
        const float n = std::floor((pos + kTabEps) / step) + 1.0f;
        stop = n * step;
        align = LineTabAlign::Left;
    }
    if (align == LineTabAlign::Left) return std::max(0.0f, stop - pos);
    const float seg = followingSegmentWidth(bs, index);
    float start = (align == LineTabAlign::Center) ? (stop - seg * 0.5f) : (stop - seg);
    if (start < pos) start = pos;
    return start - pos;
}

float clusterAdvanceAt(const BlockSpec& block, const BlockShaping& bs, size_t index, float x_pt) {
    if (index >= bs.clusters.size()) return 0.0f;
    if (bs.clusters[index].tab && !block.wm.isVertical()) {
        return tabClusterAdvancePt(block, bs, index, x_pt);
    }
    return bs.cluster_adv_pt[index];
}

}  // namespace heditor
