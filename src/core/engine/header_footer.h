/**
 * 页眉页脚：第一节的六组记录、每组内容片段的排版结果，以及"这一页用哪一组"。
 *
 * 为什么单独一层：页眉页脚是节的另一条内容流 —— 不在正文块流里，也没有全局段号，
 * 于是它们的编译（project 以片段根为顶层）、排版（layoutDocument）与绘制（drawPage 里的
 * 字形发射）都是同一条实现，只是入口换了一份输入。这里只负责"把那份输入准备好"。
 *
 * 坐标口径：片段的 y 从 0 起排（页眉的距上边距离落成排版用的上边距），落页时页脚再整体
 * 上移 dy_pt —— 页脚的距下边是"最后一行的行底到页底"，内容变多时朝上长。
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/doc/api/document.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/section_spec.h"
#include "core/doc/api/style.h"
#include "core/engine/story_content.h"

namespace heditor {

class FontLibrary;

/**
 * 新建一组页眉页脚时的默认距边界距离（磅）= 1.25 厘米。
 *
 * 与 Word 的默认档同量级：贴着页边画出来的那一行看起来不像页眉，而 0 在模型里是
 * 合法值（"就贴住页边"），所以默认值只能由命令层补。
 */
inline constexpr float kDefaultHfDistancePt = 35.433f;

/**
 * 一页正文范围的最小高度（磅）= 两行 12 磅正文。
 *
 * 页眉与页脚合起来超过页高时，正文下沿不再跟着上移。再挤下去每一行都要各占一页 ——
 * 页数按行数翻倍，画面上却一个字都看不见。超出页面的正文由页位图裁掉，与页眉压在
 * 正文上相比，这是同一件坏事里代价小的那一种。
 */
inline constexpr float kMinBodyAreaPt = 24.0f;

/**
 * 一组页眉或页脚排好之后的样子。坐标是页内磅。
 */
struct HfFragment {
    /**
     * 内容片段根；无效值表示这一组没有内容。
     */
    NodeId root = kInvalidNodeId;

    /**
     * 这条流的全部产物：块流、流索引、表格、槽、浮动图、控件、结构索引、排版。
     *
     * 与正文那一份同一种类型（见 StoryContent），于是视图、光标、命中与编辑在片段上
     * 走的是同一条实现 —— 差别只在"指哪一份"，不在"有没有这一样"。
     */
    StoryContent content;

    /**
     * 片段坐标到页内坐标的纵向位移（页眉 0，页脚由距下边距离反推）。
     */
    float dy_pt = 0.0f;

    /**
     * 这一组画到的页内纵向范围（含墨迹余量）。场景项的脏矩形用它。
     */
    float band_lo_pt = 0.0f;

    /**
     * 同上，上界。
     */
    float band_hi_pt = 0.0f;

    /**
     * 行盒的页内纵向范围（不含余量）。
     *
     * 与 band 的区别是它只认行盒：区域指示器的边界、正文可用高度的计算都读它。
     * 墨迹余量是给脏区留的，多报一点只是多画几行；区域边界多报一点就会把正文推下去。
     */
    float content_lo_pt = 0.0f;

    /**
     * 同上，内容下界。
     */
    float content_hi_pt = 0.0f;

    /**
     * 绘制摘要：每一行的行版本、页度量与位移。内容、字体或位置变了它就变。
     */
    uint64_t version = 0;

    /**
     * 建这一份时用的页度量（比较"要不要重排"）。
     */
    PageMetrics metrics;

    /**
     * 建这一份时用的距边界距离（页脚的高度由它反推，所以它与页度量一样要进比较）。
     */
    float distance_pt = 0.0f;

    /**
     * 建这一份时的内容指纹（块哈希的汇总）。换了同内容的片段不重排。
     */
    uint64_t content_sig = 0;

    /**
     * 建这一份时的片段根整树哈希（低 64 位）。节点哈希含孩子聚合，子树里改一个字它就变。
     */
    uint64_t subtree_lo = 0;

    /**
     * 同上，高 64 位。
     */
    uint64_t subtree_hi = 0;

    /**
     * 建这一份时片段子树里域缓存的摘要。缓存不进节点哈希，但页眉页脚画的文字跟着它变。
     */
    uint64_t field_cache_sig = 0;

    /**
     * 建这一份时的可见性口径。隐藏控件在呈现态整棵摘除，块流因此不同 ——
     * 口径变了要按新口径重排，哪怕块哈希看上去没变。
     */
    FlowVisibility vis = FlowVisibility::Design;

    /**
     * 这一组有没有东西可画（有内容且有行）。
     * @returns true = 至少有一行
     */
    bool present() const { return root != kInvalidNodeId && !content.layout.lines.empty(); }
};

/**
 * 一节的六个位置：页眉页脚 × 首页 / 奇数页 / 偶数页。
 */
struct HeaderFooterSet {
    /**
     * 三组页眉。
     */
    HfFragment headers[kHeaderFooterVariantCount];

    /**
     * 三组页脚。
     */
    HfFragment footers[kHeaderFooterVariantCount];

    /**
     * 建过没有（没建过时六组都是空的，与"本来就没有页眉页脚"同形）。
     */
    bool valid = false;
};

/**
 * 片段排版用的页度量：只借页宽与左右页边距，纵向从 0 起排、不分页。
 *
 * 片段不知道自己落在第几页，也不该按页高断页 —— 页眉页脚是一段连续的内容，
 * 排不下时越过正文（与文字处理软件一致），不另起一页。
 *
 * @param page 正文的页度量
 * @returns 片段用的页度量（上下边距为 0、连页、条带足够高）
 */
PageMetrics hfPageMetrics(const PageMetrics& page);

/**
 * 重建六组：记录、内容、页度量或可见性口径变了才重排，其余原样保留。
 *
 * 每轮编辑都会调一次，所以"没变就别动"是它的一部分职责：一个没写页眉的文档在这里
 * 花的是一次空比较。
 *
 * @param doc 修订
 * @param sheet 样式表
 * @param fonts 字体库
 * @param page 正文的页度量
 * @param vis 块坐标的可见性口径（随模式变；呈现态下隐藏控件整棵摘除）
 * @param out 写回六组（就地更新）
 */
void rebuildHeaderFooter(const doc::Doc& doc, const StyleSheet& sheet, FontLibrary& fonts,
                         const PageMetrics& page, FlowVisibility vis, HeaderFooterSet* out);

/**
 * 一组页眉（或页脚）在第 page 页用哪一变体。
 *
 * 首页那一组非空就管第 0 页；其余页按页号奇偶：0 基页号偶数 = 奇数页，取奇数页那一组；
 * 0 基页号奇数 = 偶数页，偶数页那一组非空才取它，否则沿用奇数页那一组 —— 没有单独的
 * "奇偶页不同"开关，偶数页那一组有没有内容就是那个开关。选中的变体是空的就按没有画。
 *
 * @param slots 三组同向的片段
 * @param page 页号（0 基）
 * @returns 变体下标
 */
int hfVariantForPage(const HfFragment (&slots)[kHeaderFooterVariantCount], int page);

/**
 * 六组的汇总摘要：场景输入键用它判断"这一拍的页眉页脚算不算新"。
 *
 * 页眉页脚不走正文重排，所以它变了之后"页缓存还能不能复用"只有这一个信号能回答。
 *
 * @param set 六组片段
 * @returns 摘要
 */
uint64_t hfSignature(const HeaderFooterSet& set);

/**
 * 块流拼成纯文本（段落之间换行）。正文与片段共用这一份口径。
 * @param blocks 块流
 * @returns UTF-8 文本
 */
std::string blocksText(const std::vector<BlockSpec>& blocks);

/**
 * 片段内容的纯文本（段落之间换行）。宿主回填面板与判据读它。
 * @param f 片段
 * @returns UTF-8 文本
 */
std::string hfText(const HfFragment& f);

/**
 * 一页上页眉区、正文区、页脚区的分界（页内磅）。
 *
 * 这是唯一一套区域判定：进入页眉的热区、区域指示器的边框、正文灰化的范围、
 * 正文可用高度与浮动图夹版心都读它。分开算就会出现"画到这儿、点到那儿"的错位。
 *
 * 三条线与 Word 一致。页眉区上界是距顶端距离（天头之下），不是 0；页眉区下界是
 * max(上边距, 页眉内容底)，内容高了才把正文推下去；页脚区上界是
 * min(页高 - 下边距, 页脚内容顶)，下界是页高 - 距底边距离。页眉页脚合起来压过正文区时
 * 在此保留一条最小正文带（kMinBodyAreaPt），分页、命中与指示器读同一份。
 *
 * 没有内容的那一侧不参与（has_* 为假，正文边界退回页边距）。
 */
struct PageBands {
    /**
     * 页眉区上界（距页顶）。等于距顶端距离；天头不在这条带里。
     */
    float header_lo = 0.0f;

    /**
     * 页眉区下界，同时也是正文上界。
     */
    float header_hi = 0.0f;

    /**
     * 页脚区上界，同时也是正文下界。
     */
    float footer_lo = 0.0f;

    /**
     * 页脚区下界（页底往上 distance）。
     */
    float footer_hi = 0.0f;

    /**
     * 这一页有没有页眉可画（有内容且有行）。
     */
    bool has_header = false;

    /**
     * 同上，页脚。
     */
    bool has_footer = false;

    /**
     * 正文上界：有页眉时取页眉内容底，否则就是上边距。
     * @returns 正文上界（磅）
     */
    float bodyTop() const { return header_hi; }

    /**
     * 正文下界：有页脚时取页脚内容顶，否则就是下边距线。
     * @returns 正文下界（磅）
     */
    float bodyBottom() const { return footer_lo; }
};

/**
 * 算出这一页的三条分界。
 *
 * 只读片段已经排好的行盒范围，不再重新度量；没有那几组时退回页边距。
 *
 * @param set 六组片段（没建过时按"都没有"算）
 * @param page 正文页度量
 * @param page_index 页号（0 基）
 * @returns 这一页的分界
 */
PageBands bandsOn(const HeaderFooterSet& set, const PageMetrics& page, int page_index);

/**
 * 正文可排范围的三档取值（首页 / 偶数页 / 奇数页），分页器按页号取。
 *
 * 与 bandsOn 同一个几何来源：正文上沿 = 页眉区下界，下沿 = 页脚区上界。分出来是因为
 * 分页器要的是"页号 → 一对上下沿"的函数，而不是某一页的四条线。
 *
 * 页眉页脚合起来把一页挤到没有正文可排时，下沿至少留在 kMinBodyAreaPt 之上：否则
 * 每一行都要各占一页，页数按行数翻倍，而画面上一个字都看不见。溢出页面的正文由页位图裁掉。
 *
 * @param set 六组片段（没建过时按"都没有"算）
 * @param page 正文页度量
 * @returns 三档正文范围
 */
BodyAreas bodyAreas(const HeaderFooterSet& set, const PageMetrics& page);

}  // namespace heditor
