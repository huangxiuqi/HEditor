#pragma once

// 临时探针：把判据里的"第几块第几个字"换成流位置时，由引擎自己算出来，不靠人算。
//
// 用法：判据在调用 / 读数旁边插一条 FP_* ，跑一遍全量，日志里就有"这一行 → 流位置"。
//   本分支用完即删（连同下面两个宏与整个头文件）。

#include <cstddef>
#include <cstdio>

#include "core/engine/engine.h"

namespace flow_probe {

inline void note(int id, long long flow) { std::printf("@@FM %d %lld\n", id, flow); }

inline long long read(int id, long long was, long long flow) {
    std::printf("@@FR %d %lld %lld\n", id, was, flow);
    return was;
}

/**
 * 地址 -> 流位置，顺手记一行。
 * @param id 行号标记
 * @param e 引擎
 * @param block 块号
 * @param cp 块内码点序号
 * @param side 侧别（< 0 = 不给）
 * @return 流位置
 */
template <class E>
inline heditor::FlowPos flow_of(int id, E& e, int block, size_t cp, int side) {
    const heditor::FlowPos f = (side < 0) ? e.flowPosAt(block, cp) : e.flowPosAtSide(block, cp, side);
    note(id, static_cast<long long>(f));
    return f;
}

}  // namespace flow_probe

#define FP_NOTE(engine) \
    ::flow_probe::note(FP_TAG + __LINE__, static_cast<long long>((engine).caretFlowPos()))

#define FP_READ(engine, was)                                                       \
    ::flow_probe::read(FP_TAG + __LINE__, static_cast<long long>(was),             \
                       static_cast<long long>((engine).caretFlowPos()))

#define FP_FLOW(engine, block, cp) ::flow_probe::flow_of(FP_TAG + __LINE__, (engine), (block), (cp), -1)

#define FP_FLOW_SIDE(engine, block, cp, side) \
    ::flow_probe::flow_of(FP_TAG + __LINE__, (engine), (block), (cp), (side))
