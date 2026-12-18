#include "core/compile/format_map.h"

#include <algorithm>
#include <string>
#include <vector>

namespace heditor {

namespace {

/**
 * 绝对长度 → 磅。非绝对长度记诊断并保持引擎的默认值 —— 诊断已经让 ok() 变假，
 * 调用方不会把这份产物当完整结果。
 */
void absToPt(const Length& len, const char* field, NodeId mark, float* out,
             const FormatDiag& diag) {
    if (len.kind != LengthKind::Abs) {
        diag(CompileDiagnostic{NodeKind::ParagraphMark, mark,
                               std::string("段落格式的") + field + "必须是绝对长度"});
        return;
    }
    *out = static_cast<float>(emuToPt(len.abs_emu));
}

}  // namespace

void applyParaFormatToBlock(const StyleSheet& sheet, const std::string& style_ref,
                            const ParaFormatPatch& patch, NodeId mark, BlockSpec* block,
                            const FormatDiag& diag) {
    std::vector<std::string> why;
    const ParaFormat f = resolveParagraphFormat(sheet, style_ref, patch, &why);
    for (const std::string& w : why) {
        diag(CompileDiagnostic{NodeKind::ParagraphMark, mark, w});
    }
    block->font_index = f.font_index;
    absToPt(f.size, "字号", mark, &block->size_pt, diag);
    block->wm = f.wm;
    block->align =
        (f.align == ParaAlign::Center)
            ? LineAlign::Center
            : ((f.align == ParaAlign::Right)
                   ? LineAlign::Right
                   : ((f.align == ParaAlign::Justify) ? LineAlign::Justify : LineAlign::Left));
    block->line_spacing.rule = f.line_rule;
    block->line_spacing.factor = lineFactorFloat(f.line_240);
    absToPt(f.line_exact, "行距固定值", mark, &block->line_spacing.exact_pt, diag);
    absToPt(f.space_before, "段前距", mark, &block->space_before_pt, diag);
    absToPt(f.space_after, "段后距", mark, &block->space_after_pt, diag);
    block->page_break_before = f.page_break_before;
    block->language = f.language;
    block->color = f.color;
    block->fallback_font_indices = f.fallback_font_indices;
    block->heading = f.heading;
    // 标题样式：加粗落成块级字重，文本 run 与空段落都从这一层继承；显式取消加粗仍可覆盖。
    if (f.heading > 0) block->weight = kWeightBold;
    switch (f.list) {
        case ListStyle::Disc:
            block->list_style = LineListStyle::Disc;
            break;
        case ListStyle::Circle:
            block->list_style = LineListStyle::Circle;
            break;
        case ListStyle::Square:
            block->list_style = LineListStyle::Square;
            break;
        case ListStyle::Decimal:
            block->list_style = LineListStyle::Decimal;
            break;
        case ListStyle::None:
            block->list_style = LineListStyle::None;
            break;
    }
    block->list_level = f.list_level;
    block->list_start = f.list_start;
    block->tab_stops.clear();
    for (const TabStop& stop : f.tab_stops) {
        if (stop.pos.kind != LengthKind::Abs) {
            diag(CompileDiagnostic{NodeKind::ParagraphMark, mark, "制表位位置必须是绝对长度"});
            continue;
        }
        const float pt = static_cast<float>(emuToPt(stop.pos.abs_emu));
        if (!(pt >= 0.0f)) {
            diag(CompileDiagnostic{NodeKind::ParagraphMark, mark, "制表位位置不能为负"});
            continue;
        }
        TabStopSpec spec;
        spec.pos_pt = pt;
        switch (stop.align) {
            case TabAlign::Left:
                spec.align = LineTabAlign::Left;
                break;
            case TabAlign::Center:
                spec.align = LineTabAlign::Center;
                break;
            case TabAlign::Right:
                spec.align = LineTabAlign::Right;
                break;
        }
        block->tab_stops.push_back(spec);
    }
    std::stable_sort(
        block->tab_stops.begin(), block->tab_stops.end(),
        [](const TabStopSpec& a, const TabStopSpec& b) { return a.pos_pt < b.pos_pt; });
}

void applyCharFormatToRun(const CharFormat& cf, NodeId node, FormatRun* run,
                          const FormatDiag& diag) {
    if (cf.font_index.has_value()) run->font_index = *cf.font_index;
    if (cf.color.has_value()) run->color = *cf.color;
    if (cf.size.has_value()) {
        if (cf.size->kind != LengthKind::Abs) {
            diag(CompileDiagnostic{NodeKind::TextRun, node, "字符格式的字号必须是绝对长度"});
        } else {
            run->size_pt = static_cast<float>(emuToPt(cf.size->abs_emu));
        }
    }
    // 三态照抄：没设置就沿用基底（段落默认），设置成 false 也要写下去 ——
    //   否则"取消加粗"会被解析成"继承"，而继承的值可能是粗的。
    if (cf.bold.has_value()) run->weight = *cf.bold ? kWeightBold : kWeightRegular;
    if (cf.italic.has_value()) run->italic = *cf.italic;
    if (cf.underline.has_value()) run->underline = mapUnderlineStyle(*cf.underline);
    if (cf.underline_color.has_value()) run->underline_color = *cf.underline_color;
    if (cf.strikeout.has_value()) run->strikeout = *cf.strikeout;
    if (cf.vert_align.has_value()) run->vert_align = mapVertAlign(*cf.vert_align);
    if (cf.highlight.has_value()) run->highlight = *cf.highlight;
    if (cf.letter_spacing.has_value()) {
        if (cf.letter_spacing->kind != LengthKind::Abs) {
            diag(CompileDiagnostic{NodeKind::TextRun, node, "字符格式的字间距必须是绝对长度"});
        } else {
            run->letter_spacing = static_cast<float>(emuToPt(cf.letter_spacing->abs_emu));
        }
    }
    // 链接的显示样式是派生的：有效目标非空时默认落成主题蓝并加单下划线；作者显式设过的
    //   字色与下划线线型优先，所以「链接 + 红色」仍然显示红色。
    if (cf.link.has_value() && !cf.link->empty()) {
        if (!cf.color.has_value()) run->color = Color::rgb(5, 99, 193);
        if (!cf.underline.has_value()) run->underline = UnderlineKind::Single;
    }
}

UnderlineKind mapUnderlineStyle(UnderlineStyle u) {
    switch (u) {
        case UnderlineStyle::None:
            return UnderlineKind::None;
        case UnderlineStyle::Single:
            return UnderlineKind::Single;
        case UnderlineStyle::Double:
            return UnderlineKind::Double;
        case UnderlineStyle::Dotted:
            return UnderlineKind::Dotted;
        case UnderlineStyle::Dashed:
            return UnderlineKind::Dashed;
        case UnderlineStyle::Wavy:
            return UnderlineKind::Wavy;
    }
    return UnderlineKind::None;
}

GlyphVertAlign mapVertAlign(VertAlign va) {
    switch (va) {
        case VertAlign::Normal:
            return GlyphVertAlign::Normal;
        case VertAlign::Superscript:
            return GlyphVertAlign::Superscript;
        case VertAlign::Subscript:
            return GlyphVertAlign::Subscript;
    }
    return GlyphVertAlign::Normal;
}

WidthMapping mapWidth(const Length& len) {
    WidthMapping out;
    switch (len.kind) {
        case LengthKind::Auto:
            return out;
        case LengthKind::Abs:
            out.spec = WidthSpec::makeAbs(static_cast<float>(emuToPt(len.abs_emu)));
            return out;
        case LengthKind::Percent:
            out.spec =
                WidthSpec::makePercent(static_cast<float>(len.num) / static_cast<float>(len.den));
            return out;
        case LengthKind::Em:
        case LengthKind::Chars:
            break;
    }
    out.unresolved = true;
    return out;
}

RowHeightRule mapRowHeightRule(HeightRule rule) {
    switch (rule) {
        case HeightRule::Auto:
            return RowHeightRule::Auto;
        case HeightRule::AtLeast:
            return RowHeightRule::AtLeast;
        case HeightRule::Exact:
            return RowHeightRule::Exact;
    }
    return RowHeightRule::Auto;
}

BoxVAlign mapCellVAlign(CellVAlign align) {
    switch (align) {
        case CellVAlign::Top:
            return BoxVAlign::Top;
        case CellVAlign::Center:
            return BoxVAlign::Center;
        case CellVAlign::Bottom:
            return BoxVAlign::Bottom;
    }
    return BoxVAlign::Top;
}

}  // namespace heditor
