/**
 * 查找的纯匹配实现（声明与口径见 find_text.h）。
 *
 * 切段规则只有一条：控件边界、行内原子与制表符处不可匹配。命中区间不含括号占位，所以替换
 *   只动文字字符槽；流位置与 CaretResolver 的换算同一条算式（块起点 + 码点 + 之前对象数）。
 */
#include "core/engine/find_text.h"

#include <algorithm>

namespace heditor {

namespace {

/**
 * ASCII 字母折成小写；其余码点原样返回。
 * @param cp 码点
 * @returns 折叠后的码点
 */
uint32_t foldAscii(uint32_t cp) { return (cp >= 'A' && cp <= 'Z') ? cp + 32u : cp; }

/**
 * 从位置 i 起能不能匹配查询。
 * @param cps 段文本码点
 * @param i 候选起点
 * @param query 查询码点
 * @param match_case 是否区分大小写
 * @returns true = 匹配
 */
bool matchesAt(const doc::Text& cps, size_t i, const std::vector<uint32_t>& query,
               bool match_case) {
    for (size_t k = 0; k < query.size(); ++k) {
        const uint32_t c = cps[i + k];
        // 制表符不是可匹配的文字：既不单独匹配，也不作为命中内部的一部分。
        if (c == 0x09u) return false;
        const uint32_t q = query[k];
        if (match_case) {
            if (c != q) return false;
        } else if (foldAscii(c) != foldAscii(q)) {
            return false;
        }
    }
    return true;
}

/**
 * 把对象码点表排序去重（投影的对象表按块内顺序给出）。
 * @param objects 块的行内对象表
 * @returns 升序的对象码点
 */
std::vector<int> objectCpsOf(const std::vector<InlineObject>& objects) {
    std::vector<int> out;
    out.reserve(objects.size());
    for (const InlineObject& o : objects) out.push_back(static_cast<int>(o.cp));
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

std::vector<FindTextHit> findTextHits(const std::vector<BlockSpec>& blocks,
                                      const std::vector<BlockEntry>& entries,
                                      const std::vector<uint32_t>& query, bool match_case) {
    std::vector<FindTextHit> out;
    if (query.empty()) return out;
    const size_t m = query.size();
    for (size_t bi = 0; bi < blocks.size() && bi < entries.size(); ++bi) {
        const BlockSpec& b = blocks[bi];
        const doc::Text& cps = b.cp_text;
        const size_t n = cps.size();
        if (n < m) continue;
        const int flow_base = entries[bi].flow;
        const std::vector<int> obj_cps = objectCpsOf(b.objects);

        // 段界：对象码点落在 (a, b) 里的候选跨过了一枚结构位，不成立。于是相邻两个不同
        //   对象码点之间（含端点）各是一段可匹配的文字；对象码点恰好等于端点时不跨过。
        std::vector<int> cuts;
        for (int c : obj_cps) {
            if (c <= 0 || c >= static_cast<int>(n)) continue;
            if (cuts.empty() || cuts.back() != c) cuts.push_back(c);
        }
        const auto scan = [&](int seg_lo, int seg_hi) {
            if (static_cast<size_t>(seg_hi - seg_lo) < m) return;
            int i = seg_lo;
            while (static_cast<size_t>(i) + m <= static_cast<size_t>(seg_hi)) {
                if (cps[static_cast<size_t>(i)] == 0x09u) {
                    ++i;
                    continue;
                }
                if (matchesAt(cps, static_cast<size_t>(i), query, match_case)) {
                    const int a = i;
                    const int e = i + static_cast<int>(m);
                    // 流位置：字符槽 = 块起点 + 码点偏移 + 排在它之前的对象数（码点 <= 起点
                    //   的对象都在字符之前）；终点取码点 < 终点的对象数，落在终点处的闭括号
                    //   与开括号留在区间之外。
                    const int before_a = static_cast<int>(
                        std::upper_bound(obj_cps.begin(), obj_cps.end(), a) - obj_cps.begin());
                    const int before_b = static_cast<int>(
                        std::lower_bound(obj_cps.begin(), obj_cps.end(), e) - obj_cps.begin());
                    FindTextHit hit;
                    hit.block = static_cast<int>(bi);
                    hit.cp_begin = a;
                    hit.cp_end = e;
                    hit.lo = flow_base + a + before_a;
                    hit.hi = flow_base + e + before_b;
                    out.push_back(hit);
                    i = e;
                    continue;
                }
                ++i;
            }
        };
        int seg_lo = 0;
        for (int c : cuts) {
            scan(seg_lo, c);
            seg_lo = c;
        }
        scan(seg_lo, static_cast<int>(n));
    }
    return out;
}

}  // namespace heditor
