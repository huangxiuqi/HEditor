#include "core/doc/style.h"
#include "core/doc/para_format.h"

#include <algorithm>

namespace heditor {

namespace {

/**
 * 一条样式链，按加入顺序从叶到根。叶在前（它最后覆盖）。
 *
 * 重复出现同一个名字就是成环；那时在重复处截断并记一条诊断，而不是转圈或抛出去 ——
 * 成环是文档损坏，但"能算多少算多少再加一条可发现的信号"比整篇算不出来有用。
 */
std::vector<const StyleDef*> chainOf(const StyleSheet& sheet, StyleKind kind,
                                     const std::string& name, int limit,
                                     std::vector<std::string>* diagnostics) {
    std::vector<const StyleDef*> chain;
    std::string cursor = name;
    while (!cursor.empty()) {
        if (static_cast<int>(chain.size()) >= limit) {
            if (diagnostics != nullptr) {
                diagnostics->push_back("样式继承链超过 " + std::to_string(limit) + " 层，在 " +
                                       cursor + " 处截断");
            }
            break;
        }
        const StyleDef* def = sheet.find(kind, cursor);
        if (def == nullptr) {
            if (diagnostics != nullptr) {
                diagnostics->push_back(std::string(styleKindName(kind)) + "样式不存在：" + cursor +
                                       "，按已解析到的部分降级");
            }
            break;
        }
        const bool seen = std::any_of(chain.begin(), chain.end(),
                                      [def](const StyleDef* d) { return d->name == def->name; });
        if (seen) {
            if (diagnostics != nullptr) {
                diagnostics->push_back("样式继承成环：" + cursor + " 已在链上，在此截断");
            }
            break;
        }
        chain.push_back(def);
        cursor = def->based_on;
    }
    return chain;
}

/**
 * 把一条链叠成两个 patch：从根往叶（链尾往链首），叶最后叠上所以它说了算。
 *
 * 两个结果都是可空的：解析段落格式时只叠段落级属性，解析字符格式时只叠字符级属性。
 */
void foldChain(const std::vector<const StyleDef*>& chain, ParaFormatPatch* para, CharFormat* run) {
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (para != nullptr) *para = mergeParaFormatPatch(*para, (*it)->para);
        if (run != nullptr) *run = mergeCharFormat(*run, (*it)->run);
    }
}

}  // namespace

const char* styleKindName(StyleKind kind) {
    switch (kind) {
        case StyleKind::Paragraph:
            return "段落";
        case StyleKind::Character:
            return "字符";
    }
    return "（未知）";
}

void StyleSheet::setDocDefaults(ParaFormatPatch para, CharFormat run) {
    doc_defaults_para_ = std::move(para);
    doc_defaults_run_ = std::move(run);
    ++version_;
}

bool StyleSheet::add(const StyleDef& def) {
    std::vector<StyleDef>& table = def.kind == StyleKind::Paragraph ? paragraphs_ : characters_;
    const auto it = std::find_if(table.begin(), table.end(),
                                 [&def](const StyleDef& s) { return s.name == def.name; });
    bool replaced = false;
    if (it == table.end()) {
        table.push_back(def);
    } else {
        *it = def;
        replaced = true;
    }
    ++version_;
    return replaced;
}

bool StyleSheet::remove(StyleKind kind, const std::string& name) {
    std::vector<StyleDef>& table = kind == StyleKind::Paragraph ? paragraphs_ : characters_;
    const auto it = std::find_if(table.begin(), table.end(),
                                 [&name](const StyleDef& s) { return s.name == name; });
    if (it == table.end()) return false;
    table.erase(it);
    ++version_;
    return true;
}

const StyleDef* StyleSheet::find(StyleKind kind, const std::string& name) const {
    const std::vector<StyleDef>& table = kind == StyleKind::Paragraph ? paragraphs_ : characters_;
    const auto it = std::find_if(table.begin(), table.end(),
                                 [&name](const StyleDef& s) { return s.name == name; });
    return it == table.end() ? nullptr : &*it;
}

std::vector<std::string> StyleSheet::names(StyleKind kind) const {
    const std::vector<StyleDef>& table = kind == StyleKind::Paragraph ? paragraphs_ : characters_;
    std::vector<std::string> out;
    out.reserve(table.size());
    for (const StyleDef& s : table) out.push_back(s.name);
    return out;
}

ParaFormat resolveParagraphFormat(const StyleSheet& sheet, const std::string& style_name,
                                  const ParaFormatPatch& inline_patch,
                                  std::vector<std::string>* diagnostics) {
    // 链的层数上限定得比任何真实样式表都宽：它只是防成环与防手工构造的深链把栈吃光。
    const std::vector<const StyleDef*> chain =
        chainOf(sheet, StyleKind::Paragraph, style_name, 64, diagnostics);

    // 标题级别先单求一层有效值，才知道该不该叠内置标题样式；叠在文档默认值之后、样式链
    //   之前，于是样式链或内联写明的字号仍然压过标题字号。
    ParaFormatPatch effective = sheet.docDefaultsPara();
    foldChain(chain, &effective, nullptr);
    effective = mergeParaFormatPatch(effective, inline_patch);
    const int level = effective.heading.value_or(0);
    const bool is_heading = level >= 1 && level <= kMaxHeadingLevel;

    ParaFormatPatch para = sheet.docDefaultsPara();
    if (is_heading) {
        ParaFormatPatch heading_style;
        heading_style.size = Length::abs(ptToEmu(headingFontSizePt(level)));
        para = mergeParaFormatPatch(para, heading_style);
    }
    foldChain(chain, &para, nullptr);
    para = mergeParaFormatPatch(para, inline_patch);

    // 完整形式带着自己的默认值（12 磅、1.6 倍行距），所以未设置的字段落回它们。
    ParaFormat out;
    applyParaFormatPatch(para, &out);
    if (out.heading < 1 || out.heading > kMaxHeadingLevel) out.heading = 0;
    return out;
}

CharFormat resolveRunFormat(const StyleSheet& sheet, const std::string& para_style,
                            const std::string& char_style, const CharFormat& inline_marks,
                            std::vector<std::string>* diagnostics) {
    const CharFormat base = paragraphRunBase(sheet, para_style, diagnostics);
    return resolveRunFormatFrom(sheet, base, char_style, inline_marks, diagnostics);
}

CharFormat paragraphRunBase(const StyleSheet& sheet, const std::string& para_style,
                            std::vector<std::string>* diagnostics) {
    const std::vector<const StyleDef*> para_chain =
        chainOf(sheet, StyleKind::Paragraph, para_style, 64, diagnostics);
    CharFormat run = sheet.docDefaultsRun();
    foldChain(para_chain, nullptr, &run);
    return run;
}

CharFormat resolveRunFormatFrom(const StyleSheet& sheet, const CharFormat& base,
                                const std::string& char_style, const CharFormat& inline_marks,
                                std::vector<std::string>* diagnostics) {
    const std::vector<const StyleDef*> char_chain =
        chainOf(sheet, StyleKind::Character, char_style, 64, diagnostics);
    CharFormat run = base;
    foldChain(char_chain, nullptr, &run);
    return mergeCharFormat(run, inline_marks);
}

}  // namespace heditor