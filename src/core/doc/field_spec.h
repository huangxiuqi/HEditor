/**
 * field_spec 的内部补充。
 *
 * 公开部分在 api/field_spec.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/field_spec.h"

namespace heditor {

/**
 * 求值的输入。模型层没有时钟、也不假装有：打印日期与文档属性由宿主填进来，
 * 页码与总页数由排版填进来（那是本次排版的结果）。
 */
struct FieldContext {
    /**
     * 这一页的页码。
     */
    int page_number = 0;

    /**
     * 文档总页数。
     */
    int page_count = 0;

    /**
     * 打印日期（由宿主给，模型没有时钟）。
     */
    std::string print_date;

    /**
     * 文档属性表。
     */
    std::map<std::string, std::string> doc_properties;
};

/**
 * 一个域在给定上下文里的值。四种取值都只依赖上下文，所以对同一份上下文重复调用得到同一个
 * 结果 —— 求值幂等的前提。DocProperty 在属性表里查不到时给空串：属性缺失是常规状态，
 * 不猜也不报错。
 * @param field 域记录
 * @param ctx 求值上下文
 * @return 值（属性查不到时为空串）
 */
std::string fieldValue(const FieldSpec& field, const FieldContext& ctx);

/**
 * 这个种类的域是不是本次排版的结果。是则它的值依赖上一轮排版，页脚同时写页码与总页数时
 * 正是这一条让它有循环风险 —— 所以它是"哪一类域需要迭代"的唯一判据。
 * @param kind 域种类
 * @return true = 这类域的值来自排版结果（页码 / 总页数）
 */
bool isLayoutResult(FieldKind kind);

}  // namespace heditor
