/**
 * 制表位推进：把制表符簇的宽度按段落制表位算出来。
 *
 * 排版层的断行、落位与行盒簇位都读同一个函数，因此"断在哪里"与"画在哪里"不会分叉。
 * 制表位位置相对本行（片段）起点算：普通段就是段落内容左沿。
 */
#pragma once

#include <cstddef>

#include "core/layout/api/layout.h"
#include "core/layout/block_shape.h"

namespace heditor {

/**
 * 一枚制表符簇在当前笔位上的推进（磅）。
 *
 * 规则：在显式制表位里找第一个严格大于 x 的位置；没有就用默认间隔 36 磅网格的下一个
 * 整数倍。左对齐的推进是停靠位减 x；居中 / 右对齐按 tab 之后到下一个 tab（或段尾）
 * 那一段固定宽度反推文字起点（居中：停靠位减半宽；右对齐：停靠位减全宽），放不下时
 * 贴当前笔位（退化为不推进）。
 *
 * @param block 块（制表位与书写模式）
 * @param bs 整形结果（簇表与固定推进）
 * @param index 制表符簇下标
 * @param x_pt 本行内已推进到的位置（磅，片段起点算 0）
 * @return 推进（磅，不小于 0）
 */
float tabClusterAdvancePt(const BlockSpec& block, const BlockShaping& bs, size_t index, float x_pt);

/**
 * 任意簇在当前笔位上的推进：普通簇就是预存的固定推进；横排制表符簇按制表位算；
 * 竖排不参与制表位，制表符簇按 0 推进。
 *
 * @param block 块
 * @param bs 整形结果
 * @param index 簇下标
 * @param x_pt 本行内已推进到的位置（磅，片段起点算 0）
 * @return 推进（磅）
 */
float clusterAdvanceAt(const BlockSpec& block, const BlockShaping& bs, size_t index, float x_pt);

}  // namespace heditor
