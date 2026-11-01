/**
 * 长度的内部补充：文本形式与解析。
 *
 * 公开部分在 api/length.h。这两个函数是落盘格式的实现 —— 产品面用不到，序列化在本层调。
 */
#pragma once

#include "core/doc/api/length.h"

namespace heditor {

/**
 * 长度的文本形式：精确、无歧义，1.10 的序列化直接用它。五个分支各有一个前缀，
 * 避免"看起来像数字但含义不同"：
 *   abs:<EMU 整数>      例如 abs:914400（2.54 厘米）
 *   pct:<分子>/<分母>    分母为 1 时省略斜杠，例如 pct:1/2
 *   em:<分子>/<分母>     例如 em:8/5
 *   chars:<分子>/<分母>
 *   auto
 *
 * 为什么不写成 2.54cm 这种可读形式：EMU 换算成磅常常是无限小数（12700 含因子 127），
 * 有限位数会丢精度，而这一层要的是 parse(print(x)) == x。给用户看的显示形式（厘米两位
 * 小数）是视图层的事，不在这里。
 * @param len 长度
 * @return 前缀形式的文本（abs: / pct: / em: / chars: / auto）
 */
std::string printLength(const Length& len);

/**
 * 文本形式 → 长度。任何不符合上面语法的输入都返回 false，不猜、不截断、不夹取 ——
 * 静默纠正会把"文件坏了"变成"读出来一个别的值"。
 * @param text 文本形式
 * @param out 写回长度
 * @return true = 语法合法（不认识就拒绝，不做推断）
 */
bool parseLength(const std::string& text, Length* out);

}  // namespace heditor
