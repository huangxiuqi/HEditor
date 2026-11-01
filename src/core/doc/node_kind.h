/**
 * 节点种类的内部补充：名字反查与嵌套规则查询。
 *
 * 公开部分在 api/node_kind.h。上层通过 makeNode 的校验间接得到嵌套规则，不必自己查。
 */
#pragma once

#include "core/doc/api/node_kind.h"

namespace heditor {

/**
 * 种类名 → 种类。
 * @param name 名字
 * @param out 写回种类
 * @returns true = 名字认识
 */
bool nodeKindFromName(const std::string& name, NodeKind* out);

/**
 * 谁允许装谁。
 * @param parent 父节点种类
 * @param child 子节点种类
 * @returns true = 允许这样嵌套
 */
bool acceptsChild(NodeKind parent, NodeKind child);

}  // namespace heditor
