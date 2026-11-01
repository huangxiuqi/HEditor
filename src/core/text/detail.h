/**
 * 字体回退的内部声明。
 *
 * 公开部分在 api/fallback.h（FontRun 与 itemizeByFont）。这里只放切段算法内部用到的判定，
 * 上层不许 include 本头 —— 它回答的是"这个码点要不要自己的字形"，属于算法细节。
 */
#pragma once

#include <cstdint>

#include "core/text/api/fallback.h"

namespace heditor {

/**
 * 该码点本身是否要求一个独立字形。
 * 返回 false 的码点必须"跟随前一个码点的字体"——否则会把组合标记/变体选择符
 * 与它的基字拆到两个字体里，连写与定位会散架（蒙文尤其致命）。
 * @param cp 码点
 * @return true = 这个码点要自己的字形（组合标记跟前面的字体）
 */
bool needsOwnGlyph(uint32_t cp);

}  // namespace heditor
