/**
 * 一条内容流的全部产物。
 *
 * 文档有七条内容流：正文一条，页眉页脚各三条变体（见 doc::StoryId）。产物的形状完全
 * 相同 —— 块流、流索引、表格、槽、浮动图、控件、结构索引、排版，区别只在内容与页度量。
 * 所以这里只有一种类型、七个实例，没有"正文那一套"与"片段那一套"。
 *
 * 为什么必须收成一种类型：光标、命中、命令、复制、撤销、绘制都只认这些容器，不认
 * "这是正文还是页眉"。分成两份（或让片段只持其中一半）时，每加一种内容都要在片段那边
 * 再补一次，而漏补的症状是"能画不能编"——最难受的一种半成品。
 *
 * 容器不换对象、只换内容：视图（PositionView / EditView / RenderInput）存的是这些容器的
 * 地址，重建投影只替换内容，所以视图摆一次之后地址一直有效。
 */
#pragma once

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/compile/api/project.h"
#include "core/doc/api/control.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/node_id.h"
#include "core/engine/block_stream.h"
#include "core/engine/structure_index.h"
#include "core/layout/api/layout.h"

namespace heditor {

/**
 * 一条流的产物。
 */
struct StoryContent {
    /**
     * 块流与它的派生量。唯一写入口是 BlockStream::project。
     */
    BlockStream stream;

    /**
     * 树口径的流索引（这条流自己的顶层是根）。流位置只在这条流里有意义。
     */
    std::optional<doc::FlowIndex> flow;

    /**
     * 表格结构。
     */
    std::vector<LayoutTable> tables;

    /**
     * 投影给的行内槽（平铺，按块号落位）。结构索引里的按块副本由它生成。
     */
    std::vector<doc::Slot> slots;

    /**
     * 浮动图的排版输入。
     */
    std::vector<LayoutFloat> floats;

    /**
     * 结构索引：控件区间、格归属、每段槽。由下面几组容器生成。
     */
    StructureIndex structure;

    /**
     * 控件集合（文字位置口径的扁平视图）。
     */
    ControlSet controls;

    /**
     * 控件下标 → 节点 id（对外导出时按同一顺序）。
     */
    std::vector<NodeId> control_node_ids;

    /**
     * 节点 id → 控件下标。命中与编辑归属靠它把句柄翻译成本层口径。
     */
    std::unordered_map<NodeId, int> owner_index;

    /**
     * 排版结果（行盒、字形、页）。
     */
    LayoutResult layout;

    /**
     * 按当前的流、控件表、表格与槽重建结构索引。
     *
     * 三张表必须同源于一次投影：分开重建会出现"控件索引已换、格索引还指旧表"的错配，
     * 而那种错配在画面上只表现为某个位置找不到归属。
     */
    void rebuildStructure() {
        structure.rebuild(flow ? &*flow : nullptr, control_node_ids, tables, stream.full().size(),
                          slots);
    }

    /**
     * 按投影给出的跨度建控件视图：集合、节点表与 owner 反查。
     *
     * 跨度是投影走树时记下的（起止块号与段内码点），业务标识与锁定态就在节点载荷里 ——
     * 所以这一层不再扫块流的对象表，也不再对每个控件 findNode 一次。区间则从流索引取，
     * 不由跨度现算：两处各数一遍括号，数法一分叉就是"括号画在别处"而两边各自看都对。
     *
     * 插入顺序就是对外下标顺序（controls()[i]、setControlProp(i, ...)）。跨度按文档顺序
     * 给，所以照原序建，不重排 —— 换一种排法等于把"第几个字段"换成"按区间排第几个"，
     * 而两者在嵌套与零宽字段上不是同一个答案。
     *
     * @param spans 投影产出的控件跨度（按文档顺序）
     * @return 因为不在流里而被跳过的个数（诊断用）
     */
    int buildControls(const std::vector<doc::ControlSpan>& spans);

    /**
     * 整份作废（换文档、片段被清空）。
     */
    void clear() {
        stream = BlockStream{};
        flow.reset();
        tables.clear();
        slots.clear();
        floats.clear();
        structure = StructureIndex{};
        controls.clear();
        control_node_ids.clear();
        owner_index.clear();
        layout = LayoutResult{};
    }
};

}  // namespace heditor
