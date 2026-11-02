/**
 * 投影缓存：修订投影出的块流、块位置与结构索引。
 *
 * 投影产物的所有权在这一层：它只持有数据，重建逻辑仍在引擎的 rebuildProjection。
 * 块的唯一真相仍是修订，这里是可以整份丢弃重算的派生量。
 */
#pragma once

#include <vector>

#include "core/compile/api/compile_result.h"
#include "core/compile/api/project.h"
#include "core/engine/block_entry.h"
#include "core/engine/structure_index.h"
#include "core/layout/api/layout.h"

namespace heditor {

/**
 * 投影缓存：块流、块位置、表格与结构索引的所有者。
 */
class ProjectionService {
public:

    /**
     * 筛选后的排版输入；名单覆盖全部控件时为空，调用方用 blocks_full。
     */
    std::vector<BlockSpec> blocks;

    /**
     * 未筛选的全部块。
     */
    std::vector<BlockSpec> blocks_full;

    /**
     * 每块的派生量：局部尺寸、内容起点、来源身份。与 blocks / blocks_full 同长同序。
     */
    std::vector<BlockEntry> block_entries;

    /**
     * 表格结构。
     */
    std::vector<LayoutTable> tables;

    /**
     * 投影槽位。
     */
    std::vector<doc::Slot> slots;

    /**
     * 投影历史。
     */
    doc::BlockHistory history;

    /**
     * 结构索引。
     */
    StructureIndex structure;
};

}  // namespace heditor
