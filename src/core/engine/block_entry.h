/**
 * 块级派生量的记录形状。
 *
 * 只放类型，不放函数：投影记录表持有它、位置解析与命令层的视图借用它，三处的形状必须
 * 是同一份，所以单独成一个头，而不是让视图去包含引擎实现。
 */
#pragma once

#include "core/compile/api/compile_result.h"
#include "core/compile/api/project.h"
#include "core/doc/api/flow_types.h"

namespace heditor {

/**
 * 一块在整篇里的派生量：局部尺寸、内容起点、来源身份。
 *
 * 这三个值原先分在四个容器里按同一个下标读（block_extents / block_flow /
 * block_flow_span / block_src），"下标 i 就是第 i 块"这句话要在每处读点各写一遍：
 * 少填一个容器不会编译不过，只会让某一处读到 0，而 0 在流位置上是一个合法值。
 * 合成一条记录之后，填与读都只有一种形状。
 *
 * 四个容器只装三件事：block_flow_span 是 block_extents 里 span 的副本（见
 * buildBlockFlow），合成时不再留第二份。
 */
struct BlockEntry {
    /**
     * 本块的局部尺寸：前面那道界占几位（gap）、内容占几位（span）。
     *
     * 内容起点由 gap 的前缀和算出来（见 buildBlockFlow），所以 gap 只在重建那一刻用得上；
     * 留在记录里是因为它就是投影对这一块的说明。
     */
    doc::BlockExtent extent;

    /**
     * 本块内容起点的全局流位置。
     */
    FlowPos flow = 0;

    /**
     * 来源身份：本块吃到的第一个元素，以及被哪枚标记结束。
     */
    BlockSource src;
};

}  // namespace heditor
