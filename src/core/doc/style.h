/**
 * 样式表的内部补充。
 *
 * 公开部分在 api/style.h；这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/style.h"

namespace heditor {

/**
 * 样式种类的名字。
 * @param kind 种类
 * @return 名字
 */
const char* styleKindName(StyleKind kind);

}  // namespace heditor
