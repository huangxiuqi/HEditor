/**
 * document 的内部补充。
 *
 * 公开部分在 api/document.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/document.h"

namespace heditor::doc {

/**
 * 从只读孩子表构造节点；未改动的块可以共享。
 * @param id 节点号
 * @param kind 种类
 * @param payload 载荷
 * @param children 只读孩子表
 * @param hidden 作者设定的默认可见性
 * @returns 节点
 */
Ref makeNodeFromChildren(NodeId id, NodeKind kind, Payload payload, Children children,
                         bool hidden = false);

/**
 * 建一个节点：哈希与段落数由孩子算出来，调用方给的是内容与身份，不是派生量。
 *
 * 派生量不从外面填，是不给"第二个可写真相"留口子：节点若能带着别人算好的哈希建出来，
 * 就多了一处能对不上的地方。反序列化与"从模型导出修订"用它。
 * @param id 节点号
 * @param kind 节点种类
 * @param payload 这一支种类自己的记录
 * @param children 孩子（共享引用）
 * @param hidden 作者设定的默认可见性
 * @return 新节点（哈希与段落数已由孩子算好）
 */
Ref makeNode(NodeId id, NodeKind kind, Payload payload, std::vector<Ref> children,
             bool hidden = false);

/**
 * 正文那一节的子序列（本切片不分节）。没有正文时返回 nullptr。
 * @param doc 修订
 * @return 正文那一节的孩子表；没有正文时为 nullptr
 */
const Children* bodyOf(const Doc& doc);

/**
 * 段落数（等于流里段落标记的个数，含控件内部的标记）。
 *
 * 读的是根上缓存的段落数，不现数一遍：它每敲一个字都要问一次，而现数是 O(每段节点数)。
 * @param doc 修订
 * @return 段落数（含控件内部的标记）
 */
int paraCount(const Doc& doc);

/**
 * 每段的文本。只拼 run 的码点，不还原字符属性与段落格式；控件里的文字按流顺序并入。
 * @param doc 修订
 * @return 每段的文本（只拼 run 的码点）
 */
std::vector<std::u32string> paraTexts(const Doc& doc);

}  // namespace heditor::doc
