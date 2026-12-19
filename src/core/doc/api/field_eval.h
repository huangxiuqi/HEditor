/**
 * 域的求值与缓存写回（见 docs/文档模型设计.md 第八节）。
 *
 * 模型只存域记录（种类、属性名、缓存值），求值发生在引擎排版之后：页码与总页数来自
 *   这一轮的排版结果，打印日期与文档属性来自宿主给的上下文。求值只改缓存值、不产生
 *   编辑步骤，所以写回走路径复制并换掉当前修订，不碰撤销栈。
 */
#pragma once

#include <map>
#include <string>

#include "core/doc/api/document.h"
#include "core/doc/api/field_spec.h"
#include "core/doc/api/section_spec.h"

namespace heditor {

/**
 * 一次求值的上下文。
 *
 * 页码与总页数是这一页与这篇的排版结果；打印日期与文档属性由宿主填，模型层没有时钟。
 */
struct FieldContext {
    /**
     * 这一页的数值页码（1 起；已按节起始页码算好）。
     */
    int page_number = 1;

    /**
     * 页码格式（只作用于 pageNumber 域；总页数始终是阿拉伯数字）。
     */
    PageNumberFormat page_format = PageNumberFormat::Arabic;

    /**
     * 文档总页数。
     */
    int page_count = 1;

    /**
     * 打印日期（由宿主给，空串表示没有）。
     */
    std::string print_date;

    /**
     * 文档属性表（名称 → 值）。
     */
    std::map<std::string, std::string> doc_properties;
};

/**
 * 一个域在给定上下文里的值。四种取值都只依赖上下文，对同一份上下文重复调用得到同一个
 *   结果；文档属性查不到时给空串（属性缺失是常规状态，不猜也不报错）。
 * @param field 域记录
 * @param ctx 求值上下文
 * @return 值（UTF-8）
 */
std::string fieldValue(const FieldSpec& field, const FieldContext& ctx);

/**
 * 域种类的对外名字（落盘与宿主接口共用一套：pageNumber / pageCount / printDate /
 *   docProperty）。
 * @param kind 域种类
 * @return 名字（静态字符串）
 */
const char* fieldKindName(FieldKind kind);

/**
 * 从名字还原域种类。
 * @param name 名字
 * @param out 写回结果
 * @return true = 认识这个名字
 */
bool fieldKindFromName(const std::string& name, FieldKind* out);

/**
 * 这个种类的域是不是本次排版的结果。是则它的值依赖上一轮排版，也是唯一会迭代的一类。
 * @param kind 域种类
 * @return true = 这类域的值来自排版结果（页码 / 总页数）
 */
bool isLayoutResult(FieldKind kind);

/**
 * 把一批域的缓存值写回修订：按节点号定位，只改对应 Field 节点的 cache，路径复制得到
 *   新修订；未列出的域、其他节点与全部节点号原样保留。这是派生量更新，不是编辑步骤。
 * @param doc 原修订
 * @param caches 节点号 → 新缓存值（UTF-8）
 * @param out 新修订（有变化时写出；无变化时与 doc 相同）
 * @return true = 至少一个域的缓存变了，out 是新修订
 */
bool writeFieldCaches(const doc::Doc& doc, const std::map<NodeId, std::string>& caches,
                      doc::Doc* out);

}  // namespace heditor
