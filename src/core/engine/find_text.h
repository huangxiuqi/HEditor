/**
 * 查找的纯计算：在一条内容流的块流里找一段文本的全部命中。
 *
 * 命中以块内码点区间与流位置区间表达。区间只覆盖文字字符槽，不含控件括号占位与行内原子；
 * 跨越段落、控件边界、行内原子或制表符的候选不成立，所以替换时绝不碰到这些结构位。
 */
#pragma once

#include <cstdint>
#include <vector>

#include "core/engine/block_entry.h"
#include "core/layout/api/layout.h"

namespace heditor {

/**
 * 一处命中：所在块、块内码点区间与全局流位置区间。
 */
struct FindTextHit {
    /**
     * 所在块号。
     */
    int block = 0;

    /**
     * 块内码点起点（含）。
     */
    int cp_begin = 0;

    /**
     * 块内码点终点（不含）。
     */
    int cp_end = 0;

    /**
     * 命中起点（全局流位置，含）。
     */
    FlowPos lo = 0;

    /**
     * 命中终点（全局流位置，不含）。
     */
    FlowPos hi = 0;
};

/**
 * 在块流里找文本的全部非重叠命中（按块序、块内位置升序）。
 *
 * 同一块里按对象码点位置（控件边界、行内原子）与制表符切段，段内做非重叠扫描；流位置按
 *   块内容起点、码点偏移与排在该偏移之前的对象枚数算出，与光标换算同一把尺子。
 *
 * @param blocks 块流
 * @param entries 每块的派生量（提供内容起点的全局流位置）
 * @param query 查询码点（非空）
 * @param match_case 是否区分大小写（不区分时只折 ASCII 字母 A-Z）
 * @return 命中列表
 */
std::vector<FindTextHit> findTextHits(const std::vector<BlockSpec>& blocks,
                                      const std::vector<BlockEntry>& entries,
                                      const std::vector<uint32_t>& query, bool match_case);

}  // namespace heditor
