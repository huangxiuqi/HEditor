/**
 * 投影的内部补充：块哈希的损伤比对。
 *
 * 公开部分在 api/project.h。BlockHash 本身是导出类型（ProjectedBlock / BlockKey 的字段，
 * blockHashes 也返回它）；只有"两条哈希列表相减"这一步是本层实现 —— 调用方从 project() /
 * damagedRange() 拿到的已经是 BlockDamage。
 */
#pragma once

#include "core/compile/api/project.h"

namespace heditor::doc {

/**
 * 两份块哈希列表相比，掐掉相同的头与尾，中间那段算损伤。
 * @param before 上一轮的块哈希
 * @param after 这一轮的块哈希
 * @return 损伤区间（按 after 的块序）
 */
BlockDamage diffBlocks(const std::vector<BlockHash>& before, const std::vector<BlockHash>& after);

}  // namespace heditor::doc
