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
 * 方向键普通移动一步。
 *
 * 文档与只读模式就是相邻那一格：选择类控件的内容也可停，不跨过整块。表单模式下若相邻
 * 位置落在可编辑集合外，就沿该方向找到最近的可编辑位置；找不到则原地不动。
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param dir 方向（负 = 向前）
 * @return 落点；表单模式下找不到可编辑位置时为原地
 */
FlowPos stepEditable(const Doc& doc, EditMode mode, FlowPos from, int dir, StoryId story);

/**
 * 这个流位置是不是落在"内容不归用户写"的控件里。
 *
 * 四种选择控件的内容是"图形 + 标签"的投影，不是可打字的正文，所以那里不接受编辑 ——
 * 三档模式都成立。它不限制光标：位置照停、竖线照画，只是键入被拒；把"停不住"也写进来
 * 会让方向键跨过整块、夹取把落点推到块外。
 *
 * 判的是内容的严格内部，两端那两格不算：字落在那两处时进的是控件之前/之后。
 *
 * 索引必须由调用方给：流位置的口径随可见性变（表单模式摘掉隐藏子树），拿另一份索引
 * 去查等于拿两个坐标系对位。
 * @param doc 修订
 * @param idx 与调用方同一口径的流索引
 * @param pos 流位置
 * @return true = 落在不可写的内容里
 */
bool contentLockedAt(const Doc& doc, const FlowIndex& idx, FlowPos pos);

}  // namespace heditor::doc
