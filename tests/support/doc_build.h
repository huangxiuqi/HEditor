/**
 * 用 BlockSpec 造一份修订：排版类判据的公共夹具。
 *
 * 为什么放在 support：造修订要 doc 层的节点构造口（makeNode / adopt），而排版层单测的文件
 *   只该 include 自己层与下层的 api。夹具是"给被测函数准备输入"，不是被测行为，收在这里
 *   之后每个排版判据都走同一套构造，不会各写一份。
 */
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "core/doc/api/document.h"
#include "core/doc/api/para_format.h"
#include "core/doc/document.h"
#include "core/layout/api/layout.h"
#include "core/utils/api/units.h"
#include "core/utils/api/writing_mode.h"

namespace testbuild {

using namespace heditor;

/**
 * 把 BlockSpec 的段落格式折成 doc 的段落覆盖。
 * @param b 块
 * @returns 段落覆盖
 */
ParaFormatPatch paraPatchOf(const BlockSpec& b) {
    ParaFormatPatch p;
    p.font_index = b.font_index;
    p.size = Length::abs(ptToEmu(b.size_pt));
    p.wm = b.wm;
    p.line_rule = b.line_spacing.rule;
    p.line_240 = static_cast<int>(b.line_spacing.factor * kLineFactorUnits + 0.5f);
    if (b.line_spacing.exact_pt > 0.0f)
        p.line_exact = Length::abs(ptToEmu(b.line_spacing.exact_pt));
    p.space_before = Length::abs(ptToEmu(b.space_before_pt));
    p.space_after = Length::abs(ptToEmu(b.space_after_pt));
    p.page_break_before = b.page_break_before;
    p.language = b.language;
    p.color = b.color;
    if (!b.fallback_font_indices.empty()) p.fallback_font_indices = b.fallback_font_indices;
    return p;
}

/**
 * 排版层的下划线线型折回模型层枚举（夹具在两层之间搬运 BlockSpec）。
 * @param k 排版层线型
 * @returns 模型层线型
 */
UnderlineStyle underlineStyleOf(UnderlineKind k) {
    switch (k) {
        case UnderlineKind::Single:
            return UnderlineStyle::Single;
        case UnderlineKind::Double:
            return UnderlineStyle::Double;
        case UnderlineKind::Dotted:
            return UnderlineStyle::Dotted;
        case UnderlineKind::Dashed:
            return UnderlineStyle::Dashed;
        case UnderlineKind::Wavy:
            return UnderlineStyle::Wavy;
        case UnderlineKind::None:
            break;
    }
    return UnderlineStyle::None;
}

/**
 * 把 BlockSpec 的默认字符格式折成 doc 的字符标记。
 * @param b 块
 * @returns 字符标记
 */
CharFormat marksOf(const BlockSpec& b) {
    CharFormat m;
    m.font_index = b.font_index;
    m.size = Length::abs(ptToEmu(b.size_pt));
    m.color = b.color;
    m.bold = b.weight >= 700.0f;
    m.italic = b.italic;
    m.underline = underlineStyleOf(b.underline);
    m.underline_color = b.underline_color;
    return m;
}

/**
 * 用 BlockSpec 造修订：文本按 FormatRun 切，段落格式与字符格式来自块。
 * @param blocks 块流
 * @returns 修订
 */
doc::Doc docFromBlocks(const std::vector<BlockSpec>& blocks) {
    NodeId next = 1;
    std::vector<doc::Ref> section_kids;
    for (const BlockSpec& b : blocks) {
        const CharFormat base = marksOf(b);
        if (b.runs.empty()) {
            if (!b.cp_text.empty()) {
                doc::RunPayload run;
                run.text = b.cp_text;
                run.marks = base;
                section_kids.push_back(
                    doc::makeNode(next++, NodeKind::TextRun, std::move(run), {}));
            }
        } else {
            for (const FormatRun& fr : b.runs) {
                const size_t lo = std::min<size_t>(fr.cp_begin, b.cp_text.size());
                const size_t hi = std::min<size_t>(fr.cp_end, b.cp_text.size());
                if (hi <= lo) continue;
                CharFormat m;
                m.font_index = fr.font_index;
                m.size = Length::abs(ptToEmu(fr.size_pt));
                m.color = fr.color;
                m.bold = fr.weight >= 700.0f;
                m.italic = fr.italic;
                m.underline = underlineStyleOf(fr.underline);
                m.underline_color = fr.underline_color;
                doc::RunPayload run;
                run.text.assign(b.cp_text.begin() + static_cast<long>(lo),
                                b.cp_text.begin() + static_cast<long>(hi));
                run.marks = m;
                section_kids.push_back(
                    doc::makeNode(next++, NodeKind::TextRun, std::move(run), {}));
            }
        }
        doc::MarkPayload mark;
        mark.para = paraPatchOf(b);
        mark.marks = base;
        section_kids.push_back(doc::makeNode(next++, NodeKind::ParagraphMark, std::move(mark), {}));
    }
    doc::Ref section =
        doc::makeNode(next++, NodeKind::Section, SectionSpec{}, std::move(section_kids));
    doc::Ref root = doc::makeNode(next++, NodeKind::Document, {}, {std::move(section)});
    return doc::adopt(std::move(root), next);
}

}  // namespace testbuild
