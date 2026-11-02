/**
 * 修订模块的内部工具：路径复制与孩子表改写。
 *
 * 只给本模块的另一个编译单元（步骤层）用。放在一个自有头里而不是各自复制：这些工具定义
 * "改一处等于换一条路径"的唯一做法，复制一份就会长出第二条构造路径，哈希迟早对不上。
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/doc/api/document.h"

namespace heditor::doc::detail {
/**
 * 同内容换孩子表。哈希与段落数由孩子重算，所以调用方给的是内容而不是派生量。
 * @param node 原节点
 * @param children 新的孩子表
 * @return 换过孩子的新节点（哈希重算）
 */
Ref withChildren(const Ref& node, std::vector<Ref> children);

/**
 * 换掉一棵子树里的一个节点，沿路径复制。没找到时原样返回同一个指针。
 * @param node 原节点
 * @param target 要替换的节点号
 * @param replacement 替换成什么
 * @param found 写回"找到了没有"
 * @return 换过的新节点
 */
Ref replaceNode(const Ref& node, NodeId target, const Ref& replacement, bool* found);

/**
 * 一个文本节点占几个流位置（码点数）。非文本节点按 0 计。
 *
 * 流索引与步骤应用两处都要它，而两处都在 doc 层里 —— 所以只留这一份。
 * @param n 节点
 * @return 码点数
 */
int textLenOf(const Node& n);

/**
 * 块级容器：内容自成段落序列，不从属于外面那一段。表格与它的行、格、节都是。
 * @param kind 节点种类
 * @return true = 块级容器（表格 / 行 / 格 / 节）
 */
bool isBlockContainer(NodeKind kind);

/**
 * 按路径取到某一层的孩子表。路径越界时返回 nullptr。
 * @param doc 修订
 * @param path 孩子表路径
 * @return 那一层的孩子表；路径不存在时为 nullptr
 */
const Children* kidsAt(const Doc& doc, const std::vector<int>& path);

/**
 * 沿路径复制：把第 path[0] 个孩子换成 fn(它) 的结果，逐层换到根。
 * @param node 从哪里往下走
 * @param path 孩子表路径
 * @param k 路径走到第几层
 * @param fn 对这一层孩子表做什么
 * @return 改过的新节点
 */
Ref applyAtPath(const Ref& node, const std::vector<int>& path, size_t k,
                const std::function<Ref(const Ref&)>& fn);

/**
 * 把"落点那一层的新孩子表"装回去，返回新的根。path 为空时改的是根。
 * @param doc 修订
 * @param path 孩子表路径
 * @param kids 新的孩子表
 * @return 换过这一层孩子的新修订
 */
Ref withLeafChildren(const Doc& doc, const std::vector<int>& path, std::vector<Ref> kids);

/**
 * 造一个文本 run 节点（内部用：载荷与哈希一并算好）。
 * @param id 节点号
 * @param text 码点
 * @param marks 字符格式
 * @param style 字符样式引用
 * @return 新节点
 */
Ref runNode(NodeId id, std::vector<uint32_t> text, const CharFormat& marks,
            const std::string& style);

/**
 * 同上，但正文已经是 Text：共享它的缓冲区，不再按 vector 复制一遍。
 *
 * 分片一个 run 时，左右两片来自同一段原文；按 vector 传会把整段复制两次。
 * @param id 节点号
 * @param text 正文（值传递，共享缓冲区）
 * @param marks 字符格式
 * @param style 字符样式引用
 * @return 新节点
 */
Ref runNode(NodeId id, Text text, const CharFormat& marks, const std::string& style);

}  // namespace heditor::doc::detail
