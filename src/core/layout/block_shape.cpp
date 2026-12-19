#include "core/layout/block_shape.h"

#include <hb.h>

#include <algorithm>
#include <cmath>

#include "core/layout/list_layout.h"
#include "core/layout/tab_layout.h"
#include "core/utils/api/hash.h"
#include "core/utils/api/utf8.h"

namespace heditor {

namespace {

/**
 * 边界在某个字体下能不能画出来（任一码点有字形、且有推进）。
 *
 * 判据取"这串文本能不能画"，不取"有没有某个固定字形"：边界文本是可配的，拿左方括号
 * 去试探会让"边界配成圆括号、而正文 run 的字体只有圆括号没有方括号"这种情形退回主字体，
 * 宽度按另一份字体量，字就压到内容上。
 *
 * @param f 字体
 * @param text 边界文本
 * @return true = 至少一个码点画得出来
 */
bool boundaryDrawable(FontInstance* f, const std::string& text) {
    return f != nullptr && hintAdvancePt(f, text) > 0.0f;
}

/**
 * 一行/一列的切分结果。
 */
struct LineSlice {
    /**
     * 起始簇下标（含）。
     */
    size_t begin = 0;

    /**
     * 结束簇下标（不含）。
     */
    size_t end = 0;

    /**
     * 这一行的行内推进（磅）。
     */
    float advance_pt = 0.0f;
};

/**
 * 贪心断行：在 [start, clusters.size()) 里切出下一行，可用范围为 avail_pt。
 *
 * 边累积边推进，同时记住最后一个可断点；装不下时回退到该可断点。整行内一个可断点
 * 都没有（超长的不可断词）时在该处硬断，保证不会死循环。
 *
 * @param block 块（制表位与书写模式）
 * @param bs 整形结果
 * @param start 起始簇下标
 * @param avail_pt 可用容量（磅）
 * @return 切出来的一行
 */
LineSlice takeLine(const BlockSpec& block, const BlockShaping& bs, size_t start, float avail_pt) {
    LineSlice s;
    s.begin = start;

    float used = 0.0f;
    size_t j = start;
    size_t last_good = start;

    while (j < bs.clusters.size()) {
        // 每簇的推进按当前笔位现算：制表符簇的宽度取决于它落在行内哪个位置。
        const float adv = clusterAdvanceAt(block, bs, j, used);
        // 至少放一个簇，避免超宽单簇导致空行。
        if (used + adv > avail_pt && j > start) break;
        used += adv;
        ++j;
        if (bs.break_after[j - 1]) last_good = j;
    }

    size_t end;
    if (j >= bs.clusters.size()) {
        end = bs.clusters.size();
    } else {
        end = (last_good > start) ? last_good : j;
    }

    s.end = end;
    float sum = 0.0f;
    for (size_t i = s.begin; i < s.end; ++i) sum += clusterAdvanceAt(block, bs, i, sum);
    s.advance_pt = sum;
    return s;
}

/**
 * 行距倍数的下限。小于它（含 0 与负数）按它算：块轴推进不能是 0，否则一页上几十行
 * 叠在同一处，分页、命中与滚动都没有尺子可用。
 */
constexpr float kMinLineFactor = 0.1f;

/**
 * 控件边界那一侧的括号该用哪个字体。
 *
 * 开口取边界所在的那个字（内容首字），闭口取前一个字（内容末字）：括号属于内容，
 * 换字体时它跟着变。字体画不出这串边界文本时退回块主字体。
 *
 * @param o 行内对象（控件边界）
 * @param fruns 格式 run 表
 * @param lib 字体库
 * @param n_cp 段长（码点）
 * @param primary 块主字体（退路）
 * @return 画这枚括号用的字体
 */
FontInstance* bracketFontFor(const InlineObject& o, const std::vector<FormatRun>& fruns,
                             FontLibrary& lib, uint32_t n_cp, FontInstance* primary) {
    if (fruns.empty() || n_cp == 0) return primary;
    uint32_t probe = (o.kind == InlineObjectKind::ControlEnd && o.cp > 0)
                         ? static_cast<uint32_t>(o.cp - 1)
                         : static_cast<uint32_t>(o.cp);
    if (probe >= n_cp) probe = n_cp - 1;
    const FormatRun* r = runCovering(fruns, probe);
    if (r == nullptr) return primary;
    FontInstance* f = lib.instance(r->font_index, r->size_pt, r->weight);
    if (!boundaryDrawable(f, o.boundary)) return primary;
    return f;
}

}  // namespace

/**
 * 一行的行高（竖排下的列宽）由行距规则定。
 *
 * 行距多出来的空白一律落在字面盒之下：行高变大只把下一行推开，字在本行里的位置不动。
 * 与 Word 同一条（"对齐到网格"关掉时的行为），行槽顶因此就是字面盒顶。
 */
float lineHeightFor(const LineSpacing& sp, float natural, float content_h) {
    if (sp.usesExact()) {
        // 固定值不给下限：exact 比内容矮时就是要压行、要裁字。
        if (sp.rule == LineSpacingRule::Exact) return sp.exact_pt;
        // 最小值：内容更高时跟着长，矮时用固定值。内容高取 natural 与墨迹的较大者 ——
        // 只按墨迹算的话，lineGap 非零的字体会在最小值档比单倍还紧。
        return std::max(std::max(natural, content_h), sp.exact_pt);
    }
    const float pitch = natural * std::max(sp.factor, kMinLineFactor);
    // 原子把行撑高时行距本身要留着：多出的部分加在行距之上，而不是取 max 把行距吃掉。
    return pitch + std::max(0.0f, content_h - natural);
}

bool clipTextFor(const LineSpacing& sp, float ascent, float descent) {
    if (sp.rule != LineSpacingRule::Exact || !(sp.exact_pt > 0.0f)) return false;
    return sp.exact_pt + 0.01f < ascent + descent;
}

BrokenLine breakLine(const BlockSpec& block, const BlockShaping& bs,
                     const std::vector<LineMetric>& cluster_metric, size_t start, float avail,
                     float block_size_pt, const LineSpacing& spacing) {
    const LineSlice slice = takeLine(block, bs, start, avail);

    BrokenLine out;
    out.begin = slice.begin;
    out.end = slice.end;

    float ascent = 0.0f;
    float descent = 0.0f;
    float max_size = 0.0f;
    float max_box = 0.0f;
    // 本行宽度由 takeLine 按动态推进算好（制表符的推进与位置有关），这里不再另加一遍。
    const float width = slice.advance_pt;
    // 文本自己的度量（不含原子）：行距是文本行之间的距离，由文本的 ascent 与 descent 定。
    float text_ascent = 0.0f;
    float text_descent = 0.0f;
    float text_gap = 0.0f;
    for (size_t i = slice.begin; i < slice.end; ++i) {
        ascent = std::max(ascent, cluster_metric[i].ascent_pt);
        descent = std::max(descent, cluster_metric[i].descent_pt);
        max_size = std::max(max_size, cluster_metric[i].size_pt);
        max_box = std::max(max_box, cluster_metric[i].box_h_pt);
        if (bs.clusters[i].atom == InlineAtom::None) {
            text_ascent = std::max(text_ascent, cluster_metric[i].ascent_pt);
            text_descent = std::max(text_descent, cluster_metric[i].descent_pt);
            text_gap = std::max(text_gap, cluster_metric[i].gap_pt);
        }
    }
    // 一个度量都取不到（取不到字体）就退回块级那套：几何必须存在。
    if (max_size <= 0.0f && max_box <= 0.0f) {
        ascent = bs.ascent_pt;
        descent = bs.descent_pt;
        max_size = block_size_pt;
    }

    // 单倍行高取字体自己的 ascent、descent 与 lineGap；取不到时退回块级度量或字号。
    // gap 只在行高里，不进 ascent —— 它落在 descent 之下，基线不动。
    float natural = text_ascent + text_descent + text_gap;
    if (!(natural > 0.0f)) natural = bs.ascent_pt + bs.descent_pt + bs.gap_pt;
    if (!(natural > 0.0f)) natural = (max_size > 0.0f) ? max_size : block_size_pt;
    out.ascent = ascent;
    out.descent = descent;
    out.size_pt = max_size;
    out.width_pt = width;
    out.line_h = lineHeightFor(spacing, natural, ascent + descent);
    out.clip = clipTextFor(spacing, ascent, descent);
    return out;
}

void breakBlock(const BlockSpec& block, const BlockShaping& bs,
                const std::vector<LineMetric>& cluster_metric, float width, float block_size_pt,
                const LineSpacing& spacing, std::vector<BrokenLine>* out) {
    out->clear();
    if (bs.clusters.empty()) return;
    size_t start = 0;
    while (start < bs.clusters.size()) {
        const BrokenLine line =
            breakLine(block, bs, cluster_metric, start, width, block_size_pt, spacing);
        start = line.end;
        out->push_back(line);
    }
}

void fillLineParts(const BlockSpec& block, const BlockShaping& bs,
                   const std::vector<LineMetric>& cluster_metric, size_t start,
                   const std::vector<LineSpan>& spans, float block_size_pt,
                   const LineSpacing& spacing, std::vector<LinePart>* parts, float* line_h_pt) {
    parts->clear();
    size_t cur = start;
    float h = 0.0f;
    for (const LineSpan& span : spans) {
        if (cur >= bs.clusters.size()) break;
        if (!(span.w > 1.0f)) continue;
        LinePart part;
        part.x = span.x;
        part.line = breakLine(block, bs, cluster_metric, cur, span.w, block_size_pt, spacing);
        if (part.line.end <= cur) continue;
        cur = part.line.end;
        h = std::max(h, part.line.line_h);
        parts->push_back(part);
    }
    if (line_h_pt != nullptr) *line_h_pt = h;
}

const BlockShaping* withInlineObjects(const std::vector<InlineObject>& objects, uint32_t n_cp,
                                      const BlockShaping* shaped, BlockShaping* scratch,
                                      const std::vector<FormatRun>& fruns, FontLibrary& lib,
                                      float max_hint_pt) {
    if (objects.empty()) return shaped;
    const BlockShaping& src = *shaped;
    // 槽宽 = 边界文本各码点的 advance 之和，再加间隙。间隙必须计入排版，否则字与边界
    //   会挤在一起。字体按边界那一侧的 run 现取：同一段里换了字体，两侧的宽度可以不同。
    //   文本是空串时宽度为 0、也不留间隙 —— 不画的记号不该在流里撑出一段空白。
    auto slotOf = [&](const InlineObject& o) {
        FontInstance* f = bracketFontFor(o, fruns, lib, n_cp, src.primary);
        const float bw = hintAdvancePt(f, o.boundary);
        return bw > 0.0f ? bw + kControlBracketSlotGapPt : 0.0f;
    };
    // 一个都插不进去就原样返回。原子不走这一条：它的宽度是自己给的。
    //
    //   边界一律要留下，哪怕宽度为 0：流里它占一位，几何上就必须有一个簇与那一位对应。
    //   少一个簇的表现是"光标能停在这位、行盒上却找不到它"—— 命中测试把点击算到邻座，
    //   而选区与控件矩形各自又按别的口径补一遍。零宽的簇照样能被停靠，只是画不出东西。
    bool has_atom = false;
    bool has_slot = false;
    for (const InlineObject& o : objects) {
        if (o.kind == InlineObjectKind::Atom) {
            has_atom = true;
        } else {
            has_slot = true;
        }
    }
    if (!has_slot && !has_atom) return shaped;

    // 这一段要插占位，簇序列会被改，需要一份可改的副本（shaped 可能指着只读的缓存条目）。
    if (shaped != scratch) *scratch = src;
    std::vector<BlockShaping::Cluster> cl2;
    std::vector<float> adv2;
    std::vector<bool> brk2;
    cl2.reserve(scratch->clusters.size() + objects.size());
    adv2.reserve(scratch->clusters.size() + objects.size());
    brk2.reserve(scratch->clusters.size() + objects.size());
    // 槽的 cp 取它后面那个真实簇的 cp（末尾用段长哨兵）。idx 是对象表里的下标：
    // 空控件的提示文字要往后看一格，才判得出这一对边界是紧挨着的。
    auto emitSlot = [&](const InlineObject& o, size_t idx, uint32_t cp) {
        BlockShaping::Cluster pc;
        pc.cp = cp;
        pc.g0 = pc.g1 = 0;
        pc.placeholder = true;
        pc.owner_control = o.owner;
        pc.slot = o.slot;
        // 内容指纹两族都搬：原子的是画的是什么，控件边界的是外观摘要。少搬一族，
        // 那一类改动在几何上看不出来，页就会停在旧帧。
        pc.content_hash = o.content_hash;
        if (o.kind == InlineObjectKind::Atom) {
            pc.atom = o.atom;
            // 浮动图：流位置照旧（占一枚簇），版面上一寸不占，几何由 PlacedFloat 单独给出。
            pc.atom_h_pt = o.floating ? 0.0f : o.h_pt;
            if (o.atom == InlineAtom::Field) {
                // 域：宽度按显示文本在解析好的字符格式下量；上下标按缩放后的字号取字形；
                //   总页数另按 4 位数字预留宽度，位数变了也不挤动版面。字间距逐码点附加，
                //   与文本的推进同一口径。
                const AtomStyle& st = o.atom_style;
                const float shape_size = glyphSizePt(st.size_pt, st.vert_align);
                FontInstance* f = lib.instance(st.font_index, shape_size, st.weight);
                if (f == nullptr) f = src.primary;
                pc.bracket_font = f;
                pc.atom_style = st;
                const int text_cps = static_cast<int>(utf8ToCodepoints(o.atom_text).size());
                float w = hintAdvancePt(f, o.atom_text) + st.letter_spacing * text_cps;
                if (o.atom_reserve_digits > 0) {
                    const std::string reserve(static_cast<size_t>(o.atom_reserve_digits), '0');
                    w = std::max(
                        w, hintAdvancePt(f, reserve) + st.letter_spacing * o.atom_reserve_digits);
                }
                if (!(w > 0.0f)) w = 0.0f;
                cl2.push_back(pc);
                adv2.push_back(w);
                brk2.push_back(true);
                return;
            }
            cl2.push_back(pc);
            adv2.push_back(o.floating ? 0.0f : o.w_pt);
            // 盒子之后可以断：它与一个全角字同价，断在它后面不拆开任何东西。
            brk2.push_back(true);
            return;
        }
        pc.bracket_side =
            (o.kind == InlineObjectKind::ControlStart) ? BracketSide::Open : BracketSide::Close;
        pc.read_only = o.read_only;
        pc.bracket_font = bracketFontFor(o, fruns, lib, n_cp, src.primary);
        cl2.push_back(pc);
        adv2.push_back(slotOf(o));
        brk2.push_back(false);
        // 空控件的提示文字排在开括号之后、闭括号之前。两个条件缺一不可：产生端只在
        // 控件一个码点都没吃进来时给 hint，这里再确认紧跟的就是它自己的结束边界；
        // 中间夹了内容或嵌套控件时那句提示没有意义。
        if (o.hint.empty() || idx + 1 >= objects.size()) return;
        const InlineObject& next = objects[idx + 1];
        if (next.kind != InlineObjectKind::ControlEnd || next.owner != o.owner || next.cp != o.cp) {
            return;
        }
        float w = hintAdvancePt(pc.bracket_font, o.hint);
        if (w > max_hint_pt) w = max_hint_pt;
        if (!(w > 0.0f)) return;
        BlockShaping::Cluster hc;
        hc.cp = cp;
        hc.g0 = hc.g1 = 0;
        hc.placeholder = true;
        hc.control_hint = true;
        hc.owner_control = o.owner;
        hc.slot = -1;  // 提示文字占宽度不占位置，侧别数格子时跳过
        hc.read_only = o.read_only;
        hc.bracket_font = pc.bracket_font;
        // 提示文字的摘要必须进簇：改一句话而字数不变时几何一个都不动，行指纹若只看
        // 几何就会判成这一页还是新鲜的，画面上仍是上一句。
        hc.content_hash = fnvMixCStr(kFnvBasis, o.hint.c_str());
        cl2.push_back(hc);
        adv2.push_back(w);
        brk2.push_back(false);
    };
    size_t oi = 0;
    for (size_t i = 0; i <= scratch->clusters.size(); ++i) {
        const uint32_t at = (i < scratch->clusters.size()) ? scratch->clusters[i].cp : n_cp;
        while (oi < objects.size() && objects[oi].cp <= at) {
            emitSlot(objects[oi], oi, at);
            ++oi;
        }
        if (i < scratch->clusters.size()) {
            cl2.push_back(scratch->clusters[i]);
            adv2.push_back(scratch->cluster_adv_pt[i]);
            brk2.push_back(scratch->break_after[i]);
        }
    }
    // 锚点越过段长的对象夹到段尾，而不是丢掉：丢一枚括号等于凭空少画一层，画面看着还有
    // 括号却层级不对；夹到段尾至少是可见的错误形态，也不会让后面的括号整串前移。
    for (; oi < objects.size(); ++oi) emitSlot(objects[oi], oi, n_cp);
    scratch->clusters.swap(cl2);
    scratch->cluster_adv_pt.swap(adv2);
    scratch->break_after.swap(brk2);
    return scratch;
}

Color runColorAt(const std::vector<FormatRun>& fruns, const BlockSpec& b, uint32_t cp) {
    const FormatRun* r = runCovering(fruns, cp);
    return r != nullptr ? r->color : b.color;
}

/**
 * 码点处的字间距（磅）：覆盖它的 run 给值，没有 run 时取块级默认。
 * @param fruns 实际生效的字符格式 run
 * @param b 块
 * @param cp 段内码点下标
 * @return 字间距（磅），正值放宽、负值收紧
 */
float letterSpacingAt(const std::vector<FormatRun>& fruns, const BlockSpec& b, uint32_t cp) {
    const FormatRun* r = runCovering(fruns, cp);
    return r != nullptr ? r->letter_spacing : b.letter_spacing;
}

/**
 * 上下标的基线偏移量（磅）：上标抬 0.35 em，下标沉 0.18 em，正值 = 向下。
 * 按原字号算（字形字号已缩为 0.65 倍，这里先还原），移位量不跟着字形一起缩。
 */
float vertShiftPt(GlyphVertAlign va, float glyph_size_pt) {
    if (va == GlyphVertAlign::Normal) return 0.0f;
    const float base = glyph_size_pt / kScriptScale;
    if (va == GlyphVertAlign::Superscript) return -0.35f * base;
    return 0.18f * base;
}

void stampRunMarks(const std::vector<FormatRun>& fruns, const BlockSpec& b, uint32_t cp,
                   PlacedGlyph* pg) {
    const FormatRun* r = runCovering(fruns, cp);
    if (r == nullptr) {
        pg->underline = b.underline;
        pg->underline_color = b.underline_color;
        pg->vert_align = b.vert_align;
        pg->size_pt = glyphSizePt(b.size_pt, b.vert_align);
        return;
    }
    pg->italic = r->italic;
    pg->underline = r->underline;
    pg->underline_color = r->underline_color;
    pg->strikeout = r->strikeout;
    pg->vert_align = r->vert_align;
    pg->highlight = r->highlight;
    pg->size_pt = glyphSizePt(r->size_pt, r->vert_align);
    pg->weight = r->weight;
}

void computeClusterMetrics(FontLibrary& lib, const BlockSpec& b,
                           const std::vector<FormatRun>& fruns, const BlockShaping& bs,
                           std::vector<LineMetric>* cluster_metric, LineMetric* para_metric) {
    cluster_metric->assign(bs.clusters.size(), LineMetric{});
    *para_metric = LineMetric{};
    const FormatRun* cur = nullptr;
    LineMetric m;
    for (size_t i = 0; i < bs.clusters.size(); ++i) {
        const FormatRun* r = runCovering(fruns, bs.clusters[i].cp);
        if (r != cur) {
            cur = r;
            const int fi = (r != nullptr) ? r->font_index : b.font_index;
            m = LineMetric{};
            m.size_pt = (r != nullptr) ? r->size_pt : b.size_pt;
            if (FontInstance* f = lib.instance(fi, m.size_pt, r != nullptr ? r->weight : 400.0f)) {
                m.ascent_pt = f->ascenderPt();
                m.descent_pt = f->descenderPt();
                m.gap_pt = f->lineGapPt();
            }
        }
        (*cluster_metric)[i] = m;
        // 原子自己一套度量：盒高就是它的 ascent（盒底坐在基线上），字号留 0 ——
        // 盒高不是字号推出来的，混进去会让行高被行距再乘一遍。
        if (bs.clusters[i].atom != InlineAtom::None && bs.clusters[i].atom != InlineAtom::Field) {
            LineMetric am;
            am.ascent_pt = bs.clusters[i].atom_h_pt;
            am.descent_pt = 0.0f;
            am.box_h_pt = bs.clusters[i].atom_h_pt;
            (*cluster_metric)[i] = am;
        }
        if (bs.clusters[i].atom == InlineAtom::Field) {
            // 域画的是文字：行度量按它自己的字符格式取（模型字号，不随上下标缩），
            //   这样改大字号会把行撑高，改小字号不会留一个块级字号的行高。
            const AtomStyle& st = bs.clusters[i].atom_style;
            LineMetric fm;
            fm.size_pt = st.size_pt;
            if (FontInstance* ff = lib.instance(st.font_index, st.size_pt, st.weight)) {
                fm.ascent_pt = ff->ascenderPt();
                fm.descent_pt = ff->descenderPt();
                fm.gap_pt = ff->lineGapPt();
            }
            (*cluster_metric)[i] = fm;
        }
        para_metric->size_pt = std::max(para_metric->size_pt, (*cluster_metric)[i].size_pt);
        para_metric->ascent_pt = std::max(para_metric->ascent_pt, (*cluster_metric)[i].ascent_pt);
        para_metric->descent_pt =
            std::max(para_metric->descent_pt, (*cluster_metric)[i].descent_pt);
        para_metric->gap_pt = std::max(para_metric->gap_pt, (*cluster_metric)[i].gap_pt);
        para_metric->box_h_pt = std::max(para_metric->box_h_pt, (*cluster_metric)[i].box_h_pt);
    }
    // 一个度量都取不到（取不到字体）：退回块级那套，几何必须存在。
    if (para_metric->size_pt <= 0.0f) {
        *para_metric =
            LineMetric{b.size_pt, bs.ascent_pt, bs.descent_pt, para_metric->box_h_pt, bs.gap_pt};
    }
}

void appendListMarkGlyphs(const LineListMark& mark, float x_right_pt, float axis_y_pt, int page,
                          int line_no, int para_index, std::vector<PlacedGlyph>* out) {
    if (out == nullptr || mark.font == nullptr || mark.glyphs.empty()) return;
    const float usToPt = 1.0f / kFontScalePerPt;
    float width = 0.0f;
    for (const ShapedGlyph& sg : mark.glyphs) width += sg.x_advance * usToPt;
    float pen = x_right_pt - kListMarkGapPt - width;
    for (const ShapedGlyph& sg : mark.glyphs) {
        PlacedGlyph pg;
        pg.glyph_id = sg.glyph_id;
        pg.font = mark.font;
        pg.x_pt = pen + sg.x_offset * usToPt;
        // OpenType 的 yPlacement 向上为正，进屏幕坐标要取负。
        pg.y_pt = axis_y_pt - sg.y_offset * usToPt;
        pg.color = mark.color;
        pg.size_pt = mark.size_pt;
        pg.weight = mark.weight;
        pg.advance_pt = sg.x_advance * usToPt;
        pg.page = page;
        pg.line = line_no;
        pg.vertical = false;
        pg.rotate_deg = 0.0f;
        // 段长哨兵：不落在任何码点上，选择类记号按它不命中，也不会被当成文本选中。
        pg.cluster = 0xFFFFFFFFu;
        pg.paragraph = para_index;
        out->push_back(pg);
        pen += sg.x_advance * usToPt;
    }
}

void placeHorizontalLine(const BlockSpec& b, const BlockShaping& bs,
                         const std::vector<FormatRun>& fruns, const std::vector<LinePart>& parts,
                         float top, const LinePage& place, const LineIdentity& ident,
                         const LineSink& sink, float justify_width_pt, const LineListMark* mark) {
    if (parts.empty()) return;
    const float usToPt = 1.0f / kFontScalePerPt;
    const uint32_t n_cp = static_cast<uint32_t>(b.cp_text.size());
    // 两端对齐只对单段行生效：多段行是浮动图挖开的，各段宽度另算，保持左对齐。
    //   余量按行内可断点（可断字符之后，占位簇不算）均分，行尾之后不设机会 ——
    //   否则最后一段空白会被拉开。没有可断点（单字或整词硬断）时保持左对齐。
    const BrokenLine* jl =
        (justify_width_pt > 0.0f && parts.size() == 1) ? &parts.front().line : nullptr;
    float justify_extra = 0.0f;
    size_t justify_end = 0;
    if (jl != nullptr) {
        const float slack = justify_width_pt - jl->width_pt;
        size_t gaps = 0;
        for (size_t i = jl->begin; i + 1 < jl->end; ++i) {
            if (bs.break_after[i] && !bs.clusters[i].placeholder && !bs.clusters[i].tab) {
                ++gaps;
            }
        }
        if (slack > 0.0f && gaps > 0) {
            justify_extra = slack / static_cast<float>(gaps);
            justify_end = jl->end;
        }
    }
    auto justifyExtraAt = [&](size_t i) -> float {
        if (!(justify_extra > 0.0f) || i + 1 >= justify_end) return 0.0f;
        if (!bs.break_after[i] || bs.clusters[i].placeholder || bs.clusters[i].tab) return 0.0f;
        return justify_extra;
    };
    // 簇推进按当前笔位现算：制表符簇的宽度取决于它落在行内哪个位置。
    auto advanceAt = [&](size_t i, float x_pt) -> float {
        return clusterAdvanceAt(b, bs, i, x_pt) + justifyExtraAt(i);
    };
    auto lastCpOf = [&](size_t slice_end) -> uint32_t {
        return (slice_end < bs.clusters.size()) ? bs.clusters[slice_end].cp : n_cp;
    };
    float ascent = 0.0f;
    float descent = 0.0f;
    float size_pt = 0.0f;
    float line_h = 0.0f;
    bool clip = false;
    for (const LinePart& p : parts) {
        ascent = std::max(ascent, p.line.ascent);
        descent = std::max(descent, p.line.descent);
        size_pt = std::max(size_pt, p.line.size_pt);
        line_h = std::max(line_h, p.line.line_h);
        clip = clip || p.line.clip;
    }
    // 基线 = 行槽顶 + 本行的 ascent。同一视觉行只有一条基线。
    const float baseline = top + ascent;
    LineBox lb;
    lb.paragraph = ident.para_index;
    lb.line = ident.line_no;
    lb.page = place.page();
    lb.cell = ident.cell;
    lb.vertical = false;
    lb.sideways = false;
    lb.size_pt = (size_pt > 0.0f) ? size_pt : b.size_pt;
    // 行顶就是 top：写成 (top + ascent) - ascent 会多一次舍入，而行顶是增量平移唯一
    // 能逐位复现的锚点。
    lb.block_lo_pt = place.localY(top);
    lb.block_hi_pt = place.localY(baseline + descent);
    lb.ascent_pt = ascent;
    lb.descent_pt = descent;
    lb.advance_pt = line_h;
    lb.clip_text = clip;
    // 行内起点就是这一行的落笔位置（被图挖开时是第一段的左沿）。写成内容区左边的话，
    // 光标与选区会落在没让开图的地方，而字画在让开之后的位置。
    lb.inline_origin_pt = parts.front().x;
    // 括号要用块主字体画：槽宽就是按它算的，换个字体画，advance 就对不上。
    lb.bracket_font = bs.primary;
    lb.bracket_axis_pt = place.localY(baseline);
    lb.first_cp = bs.clusters[parts.front().line.begin].cp;
    lb.last_cp = lastCpOf(parts.back().line.end);
    {
        float ax = 0.0f;
        std::vector<LineBox::Span> spans;
        const bool multi = parts.size() > 1;
        if (multi) spans.reserve(parts.size());
        for (const LinePart& p : parts) {
            // 第二段起点落在图之后：ax 停在上一段末尾，这里一步跳过去。
            const float cur0 = std::max(p.x - lb.inline_origin_pt, ax);
            float cur = cur0;
            // 制表位按片段起点算：rel 是片段内已推进的笔位，与字形循环用同一个口径。
            float rel = 0.0f;
            if (multi) spans.push_back(LineBox::Span{cur0, cur0});
            for (size_t i = p.line.begin; i < p.line.end; ++i) {
                lb.clusters.push_back(lineClusterOf(bs.clusters[i], cur));
                const float adv = advanceAt(i, rel);
                cur += adv;
                rel += adv;
            }
            if (multi) spans.back().hi_pt = cur;
            ax = cur;
        }
        lb.inline_end_pt = ax;
        // 单段行留空：空 spans 就是一整行都可用，选区按默认一段处理。
        if (spans.size() > 1) lb.spans = std::move(spans);
    }
    sink.lines.push_back(std::move(lb));

    // 列表标记画在段首行：紧挨行首文字左沿，基线与本行一致。字形排在正文之前入表，
    //   下划线、页指纹与增量平移都按普通字形处理。
    if (mark != nullptr) {
        appendListMarkGlyphs(*mark, parts.front().x, place.localY(baseline), place.page(),
                             ident.line_no, ident.para_index, &sink.glyphs);
    }

    for (const LinePart& p : parts) {
        float pen_x = p.x;
        float pen_y = baseline;
        // 行内位置由簇推进，不由字形连加推进：占位簇没有字形，字形连加在它身上原地不动，
        // 而行盒那一侧用的是簇推进。两者共用一个累加器，结构上不可能再不一致。
        float ax = 0.0f;
        for (size_t i = p.line.begin; i < p.line.end; ++i) {
            pen_x = p.x + ax;
            for (size_t g = bs.clusters[i].g0; g < bs.clusters[i].g1; ++g) {
                const ShapedGlyph& sg = bs.st.glyphs[g];
                PlacedGlyph pg;
                pg.glyph_id = sg.glyph_id;
                // 用该字形实际整形所用的字体（可能是回退链里的一环），不能用块的主字体。
                pg.font = bs.glyph_font[g];
                // y_offset 的符号：OpenType 的 yPlacement 向上为正，进屏幕坐标要取负。
                pg.x_pt = pen_x + sg.x_offset * usToPt;
                pg.y_pt = place.localY(pen_y - sg.y_offset * usToPt);
                pg.color = runColorAt(fruns, b, sg.cluster);
                stampRunMarks(fruns, b, sg.cluster, &pg);
                pg.y_pt += vertShiftPt(pg.vert_align, pg.size_pt);
                pg.page = place.page();
                pg.line = ident.line_no;
                pg.vertical = false;
                pg.rotate_deg = 0.0f;
                // 字间距与两端对齐的拉伸量加在簇内最后一个字形上：下划线与底纹的右端
                //   正好到下一簇起点。
                const bool lastGlyph = (g + 1 == bs.clusters[i].g1);
                pg.advance_pt = sg.x_advance * usToPt;
                if (lastGlyph) {
                    pg.advance_pt += letterSpacingAt(fruns, b, sg.cluster) + justifyExtraAt(i);
                }
                pg.cluster = sg.cluster;
                pg.paragraph = ident.para_index;
                sink.glyphs.push_back(pg);

                pen_x += sg.x_advance * usToPt;
                pen_y += sg.y_advance * usToPt;
            }
            const float adv = advanceAt(i, ax);
            ax += adv;
        }
    }
}

void placeVerticalColumn(const BlockSpec& b, const BlockShaping& bs,
                         const std::vector<FormatRun>& fruns, const BrokenLine& col_line,
                         float col_center, float col_w, float pen_y, const LinePage& place,
                         const LineIdentity& ident, const LineSink& sink) {
    const float usToPt = 1.0f / kFontScalePerPt;
    const uint32_t n_cp = static_cast<uint32_t>(b.cp_text.size());
    auto lastCpOf = [&](size_t slice_end) -> uint32_t {
        return (slice_end < bs.clusters.size()) ? bs.clusters[slice_end].cp : n_cp;
    };
    // 侧倒（蒙文）：横排成型 + 每个字形顺时针转 90°。
    //   局部坐标映射：横排下屏幕偏移 = (x_offset, -y_offset)；
    //   侧倒即把内容顺时针转 90°，(u, -v) ↦ (v, u)。于是
    //       屏幕偏移 = (y_offset, x_offset)
    //   笔的定位：v 轴（-descent … +ascender）现在是水平方向，
    //   要让字身在列里居中 → 基线 x = 列中线 - (ascender - descent)/2。
    const bool sideways = bs.st.sideways;
    const float col_asc = col_line.ascent;
    const float col_desc = col_line.descent;
    // 列内横轴的起始笔位：直立竖排 = 列心；侧倒 = 列心减去半个字身。
    // 名字里带 0：它只是"这一列的起点"，字形放置时那个 gx 会往前推进。
    const float gx0 = sideways ? (col_center - (col_asc - col_desc) * 0.5f) : col_center;

    LineBox lb;
    lb.paragraph = ident.para_index;
    lb.line = ident.line_no;
    lb.page = place.pageOf(pen_y);
    lb.cell = ident.cell;
    lb.vertical = true;
    lb.sideways = sideways;
    lb.size_pt = col_line.size_pt;
    lb.block_lo_pt = col_center - col_w * 0.5f;
    lb.block_hi_pt = col_center + col_w * 0.5f;
    lb.inline_origin_pt = place.localYAt(lb.page, pen_y);
    // 画括号用：字体 + 竖排下的列内横轴起始笔位。
    lb.bracket_font = bs.primary;
    lb.bracket_axis_pt = gx0;
    // 空列没有簇可指：那一列的行内只有可能存在的括号占位，first_cp 与 last_cp 都记 0。
    lb.first_cp = (col_line.begin < bs.clusters.size()) ? bs.clusters[col_line.begin].cp : 0;
    lb.last_cp = lastCpOf(col_line.end);
    {
        float ay = 0.0f;
        for (size_t i = col_line.begin; i < col_line.end; ++i) {
            lb.clusters.push_back(lineClusterOf(bs.clusters[i], ay));
            ay += bs.cluster_adv_pt[i];
        }
        lb.inline_end_pt = ay;
    }
    sink.lines.push_back(std::move(lb));

    float gx = gx0;
    float gy = pen_y;
    // 行内位置由簇推进，不由字形连加推进：占位簇没有字形，字形连加在它身上
    //   原地不动。竖排的行内轴是 y，所以这里重置的是 gy（gx 是列内横轴）。
    float ay = 0.0f;
    for (size_t i = col_line.begin; i < col_line.end; ++i) {
        gy = pen_y + ay;
        for (size_t g = bs.clusters[i].g0; g < bs.clusters[i].g1; ++g) {
            const ShapedGlyph& sg = bs.st.glyphs[g];
            PlacedGlyph pg;
            pg.glyph_id = sg.glyph_id;
            pg.font = bs.glyph_font[g];
            if (sideways) {
                pg.x_pt = gx + sg.y_offset * usToPt;
                pg.y_pt = gy + sg.x_offset * usToPt;
                pg.rotate_deg = 90.0f;
                pg.advance_pt = sg.y_advance * usToPt;
            } else {
                // 非侧倒走 HarfBuzz 的 TTB：它已自行减掉竖排原点
                // （hb-ot-shape.cc: subtract_glyph_v_origins）。
                // y_offset 是向上为正，进屏幕坐标要取负；
                //   验算：v_origin.y=14.08pt → y_offset=-14.08pt，
                //   取负后基线落在列顶下方 14.08pt，墨迹正好从列顶下 1.15pt 起。
                pg.x_pt = gx + sg.x_offset * usToPt;
                pg.y_pt = gy - sg.y_offset * usToPt;
                pg.rotate_deg = 0.0f;
            }
            const int gpage = place.pageOf(gy);
            pg.color = runColorAt(fruns, b, sg.cluster);
            stampRunMarks(fruns, b, sg.cluster, &pg);
            // 竖排的行内轴是 y，上下标沿列内横轴（x）偏移：上标向右、下标向左。
            pg.x_pt -= vertShiftPt(pg.vert_align, pg.size_pt);
            pg.page = gpage;
            pg.line = ident.line_no;
            pg.vertical = true;
            pg.cluster = sg.cluster;
            pg.paragraph = ident.para_index;
            // 竖排的行内轴是 y，所以页内坐标只改 y（x 是列内横轴，不折）。
            pg.y_pt = place.localYAt(gpage, pg.y_pt);
            sink.glyphs.push_back(pg);

            if (sideways) {
                // 行内推进量取自 hmtx 的 x_advance（横排度量），沿列向下
                gy += sg.x_advance * usToPt;
            } else {
                gx += sg.x_advance * usToPt;
                // 竖排向下推进：y_advance 为负，取反才是"向下"的步长
                gy += -sg.y_advance * usToPt;
            }
        }
        ay += bs.cluster_adv_pt[i];
    }
}

}  // namespace heditor
