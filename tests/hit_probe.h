/**
 * 判据侧的命中读数。
 *
 * 判据里的写法几乎都是"在这一点命中了吗，顺便给我其中的一两项"，而且大量调用点只要位置。
 * 直接接 HitResult 会让每处都多两行（接住、判 ok、再取字段），三十来处堆起来把断言本身
 * 埋掉。这里把"要哪几项"重新摊成一句：传进来的出参填，没传的不动。
 *
 * 只给判据用：它不改变引擎的公开面，也不提供任何默认行为上的兜底 —— 实现就是一次
 * hitTestPt 调用加四项搬运。生产代码里已经不再有这种"一串出参"的形态。
 */
#pragma once

#include "core/engine/engine.h"

namespace testprobe {

/**
 * 在 (x, y) 处命中一次，把要的项写回出参。
 *
 * @param e 引擎
 * @param x 文档坐标 x（磅）
 * @param y 文档坐标 y（磅）
 * @param out 写回落点（空 = 不要）
 * @param owner 写回落点归属（空 = 不要）
 * @param line_aff 写回行别（空 = 不要）
 * @param cell_para 写回格段号（空 = 不要）
 * @param clamp 落在页外或页间空隙时是否夹到最近的页边
 * @return true = 点在正文上
 */
inline bool hitAt(const heditor::EditorEngine& e, float x, float y, heditor::FlowPos* out = nullptr,
                  int* owner = nullptr, int* line_aff = nullptr, int* cell_para = nullptr,
                  bool clamp = false) {
    const heditor::EditorEngine::HitResult r = e.hitTestPt(x, y, clamp);
    if (out != nullptr) *out = r.pos;
    if (owner != nullptr) *owner = r.owner;
    if (line_aff != nullptr) *line_aff = r.line_aff;
    if (cell_para != nullptr) *cell_para = r.cell_para;
    return r.ok;
}

}  // namespace testprobe
