/**
 * capability 的内部补充。
 *
 * 公开部分在 api/capability.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/capability.h"

namespace heditor::doc {

/**
 * 一个具体步骤能不能做。把落点判定接到步骤上，于是"改一个字"与"删掉一个控件"共用同一套
 * 权限。步骤本身只回答"结构上能不能应用"，权限与它分开，两件事互不代替。
 * @param doc 修订
 * @param mode 编辑模式
 * @param step 一步编辑
 * @return 允许不允许，不允许时带原因
 */
EditCheck canEditStep(const Doc& doc, EditMode mode, const Step& step);

/**
 * 方向键普通移动一步。表单模式下若相邻位置落在可编辑集合外，就沿该方向找到最近的可编辑
 * 位置；找不到则原地不动。
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param dir 方向（负 = 向前）
 * @return 最近的可编辑位置；找不到时为原地
 */
FlowPos stepEditable(const Doc& doc, EditMode mode, FlowPos from, int dir);

/**
 * 这个流位置是不是落在"光标屏障"控件的内容里。
 *
 * 四种选择控件（单选、复选、单选组、复选组）是一整块：它们的内容是"图形 + 标签"的投影，
 * 不是可以打字的正文，所以光标不许停在里面 —— 三档模式都成立。选区不受限：端点走到屏障
 * 内部是读的需求（复制一个标签片段），与能不能写无关。
 *
 * 判的是内容区间 [开括号之后, 闭括号之前]，两枚括号本身不在里面：光标停在开括号之前、
 * 闭括号之后都合法，那正是"贴着这一块的前后"两个插入点。
 *
 * 索引必须由调用方给：流位置的口径随可见性变（表单模式摘掉隐藏子树），拿另一份索引
 * 去查等于拿两个坐标系对位。
 * @param doc 修订
 * @param idx 与调用方同一口径的流索引
 * @param pos 流位置
 * @return true = 落在屏障内容里
 */
bool caretBarrierAt(const Doc& doc, const FlowIndex& idx, FlowPos pos);

}  // namespace heditor::doc
