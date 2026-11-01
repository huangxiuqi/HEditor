/**
 * para_format 的内部补充。
 *
 * 公开部分在 api/para_format.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/para_format.h"

namespace heditor {

/**
 * 把 patch 里已设置的字段盖到 base 上。base 是上一层（样式链或默认值）算出来的结果。
 * @param patch 覆盖
 * @param base 被覆盖的完整格式（就地改写）
 */
void applyParaFormatPatch(const ParaFormatPatch& patch, ParaFormat* base);

}  // namespace heditor
