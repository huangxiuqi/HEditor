/**
 * 不可变修订层的判据。这一层要证明的只有三件事：编辑不碰旧值、没被改到的子树仍然共享、
 * 哈希能当"内容相同"的判据用。段落文本的正确性用一份朴素模型对照，两者走同一串随机操作，
 * 每一步都比对。
 *
 * 坐标只有流位置：节首占一格、之后每段是"文字 + 一枚段落标记"、节尾再占一格。段落是标记
 *   切出来的结果，不是地址 —— 判据不需要"第几段第几个字"这种换算。
 *
 * 判据必须含反向一半：新实现拒绝的操作，朴素模型也要认为它非法；哈希"应当相同"的地方
 * 相等、"应当不同"的地方不等 —— 只测相等会让一个恒返回 0 的哈希也通过。
 */
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "core/compile/api/compile_result.h"
#include "core/compile/project.h"
#include "core/doc/api/clip_fragment.h"
#include "core/doc/api/document.h"
#include "core/doc/api/field_eval.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/para_format.h"
#include "core/doc/api/serialize.h"
#include "core/doc/api/session.h"
#include "core/doc/api/step_types.h"
#include "core/doc/api/steps.h"
#include "core/doc/api/table_ops.h"
#include "core/doc/textbuf.h"
#include "core/layout/api/cell_index.h"

#include "core/doc/document.h"
#include "core/doc/para_format.h"
#include "core/doc/record_json.h"
#include "core/engine/block_stream.h"
#include "core/engine/find_text.h"
#include "support/block_compare.h"
#include "support/doc_edit.h"
#include "support/expect.h"

using namespace heditor;
using heditor::doc::Doc;
using testcmp::blockDiff;
using testcmp::sameBlock;
using testcmp::sameObjects;
using testcmp::sameTableShape;
using testutil::expectTrue;
using testutil::g_checks;
using testutil::g_failures;

namespace {

std::vector<uint32_t> cpsOf(const std::u32string& s) {
    std::vector<uint32_t> out;
    for (char32_t c : s) out.push_back(static_cast<uint32_t>(c));
    return out;
}

bool sameText(const std::vector<std::u32string>& a, const std::vector<std::u32string>& b) {
    return a == b;
}

std::string dump(const std::vector<std::u32string>& paras) {
    std::string s;
    for (size_t i = 0; i < paras.size(); ++i) {
        if (i) s += "|";
        for (char32_t c : paras[i]) s += (c < 128) ? static_cast<char>(c) : '?';
    }
    return s;
}

/**
 * 朴素模型：一条流，槽位要么是一个码点，要么是一枚段落标记。
 *
 * 与修订层同一把尺子 —— 位置是流位置。段落不是地址，只是标记切出来的结果，所以比较之前
 *   把模型按标记切开，再与 paraTexts 逐段对照。
 */
struct Naive {
    static constexpr char32_t kMark = U'\uFFFF';
    static constexpr char32_t kEdge = U'\u0001';

    std::u32string slots;

    static Naive fromParas(const std::vector<std::u32string>& paras) {
        Naive n;
        n.slots.push_back(kEdge);
        for (const std::u32string& p : paras) {
            n.slots += p;
            n.slots.push_back(kMark);
        }
        n.slots.push_back(kEdge);
        return n;
    }

    int size() const { return static_cast<int>(slots.size()); }

    bool isMark(int at) const {
        return at >= 0 && at < size() && slots[static_cast<size_t>(at)] == kMark;
    }

    std::vector<std::u32string> paras() const {
        std::vector<std::u32string> out(1);
        for (char32_t c : slots) {
            if (c == kEdge) continue;
            if (c == kMark) {
                out.emplace_back();
                continue;
            }
            out.back().push_back(c);
        }
        if (!out.back().empty()) return out;
        out.pop_back();
        return out;
    }

    std::vector<int> marks() const {
        std::vector<int> out;
        for (int i = 0; i < size(); ++i) {
            if (isMark(i)) out.push_back(i);
        }
        return out;
    }

    void applyStep(const Step& step) {
        if (const auto* t = std::get_if<InsertText>(&step)) {
            std::u32string add;
            for (uint32_t c : t->cps) add.push_back(static_cast<char32_t>(c));
            slots.insert(static_cast<size_t>(t->at), add);
            return;
        }
        if (const auto* d = std::get_if<DeleteRange>(&step)) {
            slots.erase(static_cast<size_t>(d->begin), static_cast<size_t>(d->end - d->begin));
            return;
        }
        if (const auto* s = std::get_if<InsertParaMark>(&step)) {
            slots.insert(static_cast<size_t>(s->at), 1, kMark);
            return;
        }
        if (const auto* r = std::get_if<RemoveParaMark>(&step)) {
            slots.erase(static_cast<size_t>(r->at), 1);
        }
    }
};

/**
 * 造一步随机编辑，位置取流位置。
 *
 * 先按模型判一遍合法性：模型认为这一步非法时返回空，调用方跳过它。合法与否只以模型为准，
 *   实现那边是否拒绝由调用方比对 —— 两边都判才叫对拍。
 * @param rng 随机源
 * @param naive 朴素模型
 * @returns 这一步；空表示这一步非法，跳过
 */
std::optional<Step> randomStep(std::mt19937& rng, const Naive& naive) {
    // 首位与末位是节的起止格，倒数第二格是末段那枚标记：落点取在标记之前，
    //   免得把字插到收尾标记后面，让文档少一段结束标记。
    if (naive.size() <= 2) return std::nullopt;
    std::uniform_int_distribution<int> at_pick(1, naive.size() - 2);
    const int at = at_pick(rng);
    const int op = static_cast<int>(rng() % 4);
    if (op == 0) {
        InsertText st;
        st.at = at;
        st.cps = {static_cast<uint32_t>(U'a' + rng() % 26)};
        return Step{st};
    }
    if (op == 1) {
        if (naive.isMark(at) || at + 1 >= naive.size()) return std::nullopt;
        int end = at + 1;
        while (end < naive.size() && end - at < 3 && !naive.isMark(end)) ++end;
        DeleteRange st;
        st.begin = at;
        st.end = end;
        return Step{st};
    }
    if (op == 2) {
        InsertParaMark st;
        st.at = at;
        return Step{st};
    }
    const std::vector<int> marks = naive.marks();
    if (marks.size() < 2) return std::nullopt;
    std::uniform_int_distribution<int> m_pick(0, static_cast<int>(marks.size()) - 2);
    RemoveParaMark st;
    st.at = marks[static_cast<size_t>(m_pick(rng))];
    return Step{st};
}

/**
 * 走一步随机编辑：位置一律是流位置。
 * @param rng 随机源
 * @param doc 当前修订
 * @param naive 朴素模型
 * @param skipped 计数器：模型判为非法的步数
 * @returns 这一步真的落到了文档上
 */
bool applyRandomOp(std::mt19937& rng, Doc* doc, Naive* naive, int* skipped) {
    const std::optional<Step> step = randomStep(rng, *naive);
    if (!step.has_value()) {
        ++*skipped;
        return false;
    }
    const doc::EditResult r = doc::applySteps(*doc, {*step}, FlowVisibility::Design);
    if (!r.ok) {
        ++*skipped;
        return false;
    }
    naive->applyStep(*step);
    *doc = r.doc;
    return true;
}

/**
 * 控件基准记录：只有业务编码与类型非空，其余全默认。
 */
ControlSpec controlBase() {
    ControlSpec s;
    s.key = "k";
    s.controlType = "text";
    return s;
}

/**
 * 控件逐字段变体表：第一条是基准本身，其余每条只与基准差一个字段。
 *
 * 两条判据共用它。字段都进内容哈希（改一个就该换一个哈希），字段都过一遍落盘（读回来必须
 * 相等）。两处各列一份字段清单，迟早只改一处，而漏掉的表现都是静默的。
 */
std::vector<std::pair<const char*, ControlSpec>> controlVariants() {
    std::vector<std::pair<const char*, ControlSpec>> out;
    out.emplace_back("基准", controlBase());
    auto add = [&out](const char* name, const ControlSpec& s) { out.emplace_back(name, s); };
    {
        ControlSpec s = controlBase();
        s.key = "k2";
        add("key", s);
    }
    {
        ControlSpec s = controlBase();
        s.controlType = "date";
        add("controlType", s);
    }
    {
        ControlSpec s = controlBase();
        s.valueShape = ValueShape::Bool;
        add("valueShape", s);
    }
    {
        ControlSpec s = controlBase();
        s.value.flag = true;
        add("value.flag", s);
    }
    {
        ControlSpec s = controlBase();
        s.value.text = "v2";
        add("value.text", s);
    }
    {
        ControlSpec s = controlBase();
        s.value.items = {"a"};
        add("value.items", s);
    }
    {
        ControlSpec s = controlBase();
        s.readonly = true;
        add("readonly", s);
    }
    {
        ControlSpec s = controlBase();
        s.required = true;
        add("required", s);
    }
    {
        ControlSpec s = controlBase();
        s.structureLock = false;
        add("structureLock", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.width = Length::abs(ptToEmu(10.0));
        add("appearance.width", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.overflow = Overflow::Clip;
        add("appearance.overflow", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.underline = Underline::Whole;
        add("appearance.underline", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.left.on = true;
        add("border.left.on", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.right.on = true;
        add("border.right.on", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.top.on = true;
        add("border.top.on", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.bottom.on = true;
        add("border.bottom.on", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.left.on = true;
        s.appearance.border.left.style = BorderStyle::Dashed;
        add("border.left.style", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.left.on = true;
        s.appearance.border.left.width = Length::abs(ptToEmu(2.0));
        add("border.left.width", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.border.left.on = true;
        s.appearance.border.left.color = Color::rgb(255, 0, 0);
        add("border.left.color", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.glyph.kind = "cross";
        add("glyph.kind", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.glyph.width = Length::abs(ptToEmu(1.5));
        add("glyph.width", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.glyph.size = Length::abs(ptToEmu(9.0));
        add("glyph.size", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.glyph.color = Color::rgb(0, 0, 255);
        add("glyph.color", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.glyph.fill = Color::rgb(0, 255, 0);
        add("glyph.fill", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.align = Align::Center;
        add("appearance.align", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.placeholder = "提示";
        add("appearance.placeholder", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.boundaryOpen = "[[";
        add("appearance.boundaryOpen", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.boundaryClose = "]]";
        add("appearance.boundaryClose", s);
    }
    {
        // 空串是"不画"，与默认的 "[" 不同 —— 落盘必须把它写出来，省略会被读回默认。
        ControlSpec s = controlBase();
        s.appearance.boundaryOpen = "";
        add("appearance.boundaryOpen.empty", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.styleRef = "s1";
        add("appearance.styleRef", s);
    }
    {
        ControlSpec s = controlBase();
        s.appearance.invalidStyleRef = "s2";
        add("appearance.invalidStyleRef", s);
    }
    {
        ControlSpec s = controlBase();
        s.validateRef = "v1";
        add("validateRef", s);
    }
    // 特有层：每一族的每一个字段都要换一个哈希。漏一个的表现是"改了这个属性，修订被当成
    //   没变直接丢掉"——画面上什么都不变，而且不报错。
    {
        ControlSpec s = controlBase();
        TextDetail d;
        d.filter = ContentFilter::Number;
        s.detail = d;
        add("detail.text.filter", s);
    }
    {
        ControlSpec s = controlBase();
        TextDetail d;
        d.filter = ContentFilter::Any;
        s.detail = d;
        add("detail.text.any", s);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.label = "甲";
        s.detail = d;
        add("detail.choice.label", s);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.options = {{"a", "甲"}};
        s.detail = d;
        add("detail.choice.options", s);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.options = {{"a", "甲"}};
        s.detail = d;
        ControlSpec s2 = s;
        std::get<ChoiceDetail>(s2.detail).options[0].label = "乙";
        add("detail.choice.option.label", s2);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.group = "g";
        s.detail = d;
        add("detail.choice.group", s);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.multi = true;
        s.detail = d;
        add("detail.choice.multi", s);
    }
    {
        ControlSpec s = controlBase();
        ChoiceDetail d;
        d.content_locked = false;
        s.detail = d;
        add("detail.choice.content_locked", s);
    }
    {
        ControlSpec s = controlBase();
        DropdownDetail d;
        d.options = {{"a", "甲"}};
        s.detail = d;
        add("detail.dropdown.options", s);
    }
    {
        ControlSpec s = controlBase();
        DropdownDetail d;
        d.free_input = true;
        s.detail = d;
        add("detail.dropdown.free_input", s);
    }
    {
        ControlSpec s = controlBase();
        DateDetail d;
        d.format = "yyyy";
        s.detail = d;
        add("detail.date.format", s);
    }
    {
        ControlSpec s = controlBase();
        DateDetail d;
        d.units = kDateUnitYear | kDateUnitMonth;
        s.detail = d;
        add("detail.date.units", s);
    }
    {
        ControlSpec s = controlBase();
        CustomDetail d;
        d.props["p"] = "v";
        s.detail = d;
        add("detail.custom.props", s);
    }
    return out;
}

/**
 * 两棵修订树是不是同一份：身份、种类、隐藏标记、段落数、哈希、子节点逐个比。
 *
 * 载荷不在这里比：它进哈希，哈希相同就够了。身份要单独比，因为哈希刻意不含身份，而
 * "读回来之后新旧节点号撞上"恰恰只能靠身份抓。
 */
bool sameTree(const doc::Ref& a, const doc::Ref& b) {
    if (!a || !b) return a == b;
    if (a->id != b->id || a->kind != b->kind || a->hidden != b->hidden) return false;
    if (a->paras() != b->paras()) return false;
    if (a->hashLo() != b->hashLo() || a->hashHi() != b->hashHi()) return false;
    if (a->children.size() != b->children.size()) return false;
    for (size_t i = 0; i < a->children.size(); ++i) {
        if (!sameTree(a->children[i], b->children[i])) return false;
    }
    return true;
}

/**
 * 表格夹具：两行三列的布局，第一格纵向合并两行，表前后各一段正文。
 *
 * 两个参数是容器几何的可变项：换一套值重建一份，节点号与每个格里的内容都逐个相同，只有
 * 表格/行/格的记录变了。这正是"容器几何变了、块的内容一个都没动"的形状。
 *
 * 段落号：0 是表前，1 到 5 依次是五个格（A0 / B0 / C0 / A1 / B1），6 是表后。
 */
doc::Doc makeTableDoc(const Length& col0, const Length& row0_height) {
    int id = 3;  // 1 是 Document，2 是 Section
    auto run = [&id](const std::u32string& t) {
        return doc::makeNode(id++, NodeKind::TextRun, doc::RunPayload{cpsOf(t), CharFormat{}, {}},
                             {});
    };
    auto mark = [&id]() {
        return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
    };
    auto cell = [&](const std::u32string& t, const CellSpec& spec) {
        return doc::makeNode(id++, NodeKind::TableCell, spec, {run(t), mark()});
    };

    TableSpec ts;
    ts.columns.push_back(TableColumn{"patient.id", "住院号", "text", "input",
                                     Length::abs(ptToEmu(12.0)), Align::Center});
    ts.grid_cols = {col0, Length::abs(ptToEmu(40.0)), Length::percent(1, 2)};
    ts.width = Length::percent(1, 1);
    ts.align = Align::Center;

    RowSpec r0;
    r0.is_header = true;
    r0.can_split_by_page = false;
    r0.page_break_before = true;
    r0.height = row0_height;
    r0.height_rule = HeightRule::AtLeast;

    CellSpec merged;
    merged.row_span = 2;
    merged.v_align = CellVAlign::Center;

    const doc::Ref row0 =
        doc::makeNode(id++, NodeKind::TableRow, r0,
                      {cell(U"A0", merged), cell(U"B0", CellSpec{}), cell(U"C0", CellSpec{})});
    const doc::Ref row1 = doc::makeNode(id++, NodeKind::TableRow, RowSpec{},
                                        {cell(U"A1", CellSpec{}), cell(U"B1", CellSpec{})});
    const doc::Ref table = doc::makeNode(id++, NodeKind::Table, ts, {row0, row1});
    const doc::Ref section = doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                           {run(U"表前"), mark(), table, run(U"表后"), mark()});
    return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
}

/**
 * 原子与域文档的 doc 原生版本。
 * @param cache 域的缓存值
 * @param first_image 第一张图片的资源标识
 * @returns 修订
 */
doc::Doc makeAtomDoc(const std::string& cache, const std::string& first_image = "res/a.png") {
    int id = 3;
    auto run = [&](const std::u32string& text) {
        return doc::makeNode(id++, NodeKind::TextRun,
                             doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
    };
    auto mark = [&]() {
        return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
    };
    auto image = [&](const ImageSpec& spec) {
        return doc::makeNode(id++, NodeKind::Image, spec, {});
    };

    ImageSpec px_only;
    px_only.resource_id = first_image;
    px_only.px_w = 200;
    px_only.px_h = 100;

    ImageSpec width_only;
    width_only.resource_id = "res/b.png";
    width_only.width = Length::abs(ptToEmu(30.0));

    ImageSpec height_only;
    height_only.resource_id = "res/c.png";
    height_only.px_w = 100;
    height_only.px_h = 50;
    height_only.height = Length::abs(ptToEmu(20.0));

    ImageSpec pct;
    pct.resource_id = "res/d.png";
    pct.px_w = 100;
    pct.px_h = 100;
    pct.width = Length::percent(1, 2);

    FormulaSpec formula;
    formula.expr = "x^2";

    FieldSpec field;
    field.kind = FieldKind::DocProperty;
    field.name = "patient.name";
    field.cache = cache;

    const doc::Ref section =
        doc::makeNode(id++, NodeKind::Section, SectionSpec{},
                      {run(U"图"), image(px_only), run(U"后"), mark(), image(width_only), mark(),
                       image(height_only), mark(), image(pct), mark(),
                       doc::makeNode(id++, NodeKind::Formula, formula, {}), mark(), run(U"值"),
                       doc::makeNode(id++, NodeKind::Field, field, {}), mark()});
    const NodeId root_id = id++;
    const doc::Ref root = doc::makeNode(root_id, NodeKind::Document, {}, {section});
    return doc::adopt(root, id);
}

/**
 * 嵌套表格的 doc 原生版本，形状与 makeNestedTableTree 相同。
 * @param inner_col0 内表第一列宽
 * @param outer_col0 外表第一列宽
 * @returns 修订
 */
doc::Doc makeNestedTableDoc(const Length& inner_col0,
                            const Length& outer_col0 = Length::abs(ptToEmu(50.0))) {
    int id = 3;
    auto run = [&](const std::u32string& text) {
        return doc::makeNode(id++, NodeKind::TextRun,
                             doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
    };
    auto mark = [&]() {
        return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
    };
    auto cell = [&](const std::u32string& text) {
        return doc::makeNode(id++, NodeKind::TableCell, CellSpec{}, {run(text), mark()});
    };

    TableSpec inner_table;
    inner_table.grid_cols = {inner_col0, Length::abs(ptToEmu(20.0))};
    inner_table.width = Length::percent(1, 1);
    const doc::Ref inner_row =
        doc::makeNode(id++, NodeKind::TableRow, RowSpec{}, {cell(U"i1"), cell(U"i2")});
    const doc::Ref inner = doc::makeNode(id++, NodeKind::Table, inner_table, {inner_row});
    const doc::Ref outer_cell0 =
        doc::makeNode(id++, NodeKind::TableCell, CellSpec{}, {run(U"A"), mark(), inner});

    TableSpec outer_table;
    outer_table.grid_cols = {outer_col0, Length::abs(ptToEmu(50.0))};
    outer_table.width = Length::percent(1, 1);
    const doc::Ref outer_row =
        doc::makeNode(id++, NodeKind::TableRow, RowSpec{}, {outer_cell0, cell(U"B")});
    const doc::Ref outer = doc::makeNode(id++, NodeKind::Table, outer_table, {outer_row});
    const doc::Ref section = doc::makeNode(id++, NodeKind::Section, SectionSpec{},
                                           {run(U"前"), mark(), outer, run(U"后"), mark()});
    const NodeId root_id = id++;
    const doc::Ref root = doc::makeNode(root_id, NodeKind::Document, {}, {section});
    return doc::adopt(root, id);
}

/**
 * 跨段控件的 rev 版本。
 * @returns 修订
 */
doc::Doc makeSpanningControlDoc() {
    int id = 3;
    auto run = [&](const std::u32string& text) {
        return doc::makeNode(id++, NodeKind::TextRun,
                             doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
    };
    auto mark = [&]() {
        return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
    };
    ControlSpec control;
    control.key = "k";
    control.controlType = "text";
    const doc::Ref cc =
        doc::makeNode(id++, NodeKind::ContentControl, control, {run(U"乙"), mark(), run(U"丙")});
    const doc::Ref section = doc::makeNode(id++, NodeKind::Section, SectionSpec{},
                                           {run(U"甲"), cc, mark(), run(U"丁"), mark()});
    const NodeId root_id = id++;
    const doc::Ref root = doc::makeNode(root_id, NodeKind::Document, {}, {section});
    return doc::adopt(root, id);
}

/**
 * 记录级 JSON 的读端环境：字符串按下标取，错误只记第一条。
 *
 * 这里的载荷都不往池里放字符串（外观与控件那两类由控件变体表覆盖），所以池留空也读得下去。
 */
class RecordContext : public recjson::Context {
public:

    /**
     * 绑到写端那份池上。写完再读，读的时候它已经填好了。
     * @param pool 字符串池
     */
    explicit RecordContext(const recjson::StringPool& pool) : pool_(pool) {}

    /**
     * 按下标取字符串。
     * @param index 下标
     * @param out 写回内容
     * @returns false = 下标越界
     */
    bool stringAt(int index, std::string* out) const override {
        const std::vector<std::string>& list = pool_.list();
        if (index < 0 || index >= static_cast<int>(list.size())) return false;
        *out = list[static_cast<std::size_t>(index)];
        return true;
    }

    /**
     * 记下第一条错误。
     * @param what 错误原文
     * @returns 恒为 false（便于写成 return ctx.fail(...)）
     */
    bool fail(const std::string& what) const override {
        if (error.empty()) error = what;
        return false;
    }

    /**
     * 读失败时的第一条原因。
     */
    mutable std::string error;

private:

    /**
     * 写端那份池。
     */
    const recjson::StringPool& pool_;
};

/**
 * 把带键的读端绑到键 v 上：每条判据都把一个值放在同一个键下。
 * @param read 读端
 * @returns 收 (树, 出参) 的读端
 */
template <class T>
auto recordReadAtV(bool (*read)(const recjson::ordered_json&, const char*, T*)) {
    return [read](const recjson::ordered_json& j, T* out) { return read(j, "v", out); };
}

/**
 * 同上，给还要读端环境的那两个（段落覆盖与字符属性）。
 * @param ctx 读端环境
 * @param read 读端
 * @returns 收 (树, 出参) 的读端
 */
template <class T>
auto recordReadAtV(const recjson::Context& ctx,
                   bool (*read)(const recjson::Context&, const recjson::ordered_json&, const char*,
                                T*)) {
    return [&ctx, read](const recjson::ordered_json& j, T* out) { return read(ctx, j, "v", out); };
}

/**
 * 一条记录的往返：写 → 读 → 再写，两棵树必须逐键相同。
 *
 * 抓的是"写出去的键读不回来"：读端少读一个键，第二棵树里就没有它。键在、值落到别的字段上
 * 同样会让第二棵树变样。类型自带逐字段相等的，调用方再比一次原型。
 * @param what 这条判据叫什么
 * @param proto 原型（每个字段都设成非默认值）
 * @param write 写端
 * @param read 读端
 * @returns 读回来的对象；读失败或判据空转时为空
 */
template <class T, class WriteFn, class ReadFn>
std::optional<T> recordRoundTrip(const char* what, const T& proto, WriteFn write, ReadFn read) {
    recjson::ordered_json first = recjson::ordered_json::object();
    first["v"] = write(proto);
    // 全默认的原型写出来是空对象（"缺"那一档），本来就该原样往返；
    //   非空却与默认值写出来的一样，说明原型没改任何字段，这条判据是空转。
    if (!first["v"].empty() && first["v"] == write(T{})) {
        expectTrue(false, std::string(what) + "：原型与默认值写出来相同，判据是空转");
        return std::nullopt;
    }
    T back{};
    if (!read(first, &back)) {
        expectTrue(false, std::string(what) + "：读失败");
        return std::nullopt;
    }
    recjson::ordered_json second = recjson::ordered_json::object();
    second["v"] = write(back);
    if (!(first == second)) {
        std::printf("      原型 %s\n      读回 %s\n", first["v"].dump().c_str(),
                    second["v"].dump().c_str());
        expectTrue(false, std::string(what) + "：写出来的键没有全部读回来");
        return std::nullopt;
    }
    expectTrue(true, what);
    return back;
}

/**
 * 带一条页眉的文档：正文一段（"正文"），第一节奇数页的页眉片段一段（"眉"）。
 *
 * 片段挂在节的孩子里 —— 它是一棵内容子树，但不在正文流里（见 inBodyFlow）。
 * @returns 修订
 */
doc::Doc makeHeaderDoc() {
    int id = 3;
    const auto run = [&](const std::u32string& text) {
        return doc::makeNode(id++, NodeKind::TextRun,
                             doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
    };
    const auto mark = [&]() {
        return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
    };
    const NodeId frag_id = 200;
    const doc::Ref frag = doc::makeNode(frag_id, NodeKind::HeaderFooter, {}, {run(U"眉"), mark()});
    SectionSpec spec;
    spec.headers[static_cast<int>(HfVariant::Odd)].root = frag_id;
    const doc::Ref section =
        doc::makeNode(2, NodeKind::Section, spec, {run(U"正文"), mark(), frag});
    return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 300);
}

/**
 * 片段子树里的文字（按孩子顺序拼，段落之间补换行）。
 * @param doc 修订
 * @param root 片段根
 * @returns 片段文本
 */
std::u32string fragText(const Doc& doc, NodeId root) {
    std::u32string out;
    const doc::Node* n = doc::findNode(doc, root);
    if (n == nullptr) return out;
    for (const doc::Ref& c : n->children) {
        if (isText(c->kind)) {
            const auto* run = std::get_if<doc::RunPayload>(&c->payload);
            if (run == nullptr) continue;
            for (uint32_t cp : run->text) out.push_back(static_cast<char32_t>(cp));
        } else if (isParagraphMark(c->kind)) {
            out.push_back(U'\n');
        }
    }
    return out;
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== 不可变修订层：路径复制、结构共享、内容哈希 ===\n");

    testutil::runCase("[1] 建文档与读出", [&] {
        {
            const Doc d = doc::makeTextDoc({U"甲乙", U"", U"丙"});
            expectTrue(doc::paraCount(d) == 3, "三段（含一个空段）");
            expectTrue(sameText(doc::paraTexts(d), {U"甲乙", U"", U"丙"}), "逐段文本与输入一致");
            const Doc empty = doc::makeTextDoc({});
            expectTrue(doc::paraCount(empty) == 0, "空文档：零段");
            expectTrue(doc::paraTexts(empty).empty(), "空文档：读不出段落");
        }
    });

    testutil::runCase("[2] 随机编辑序列与朴素模型逐步比对", [&] {
        {
            std::mt19937 rng(20261019u);
            Doc doc = doc::makeTextDoc({U"abc", U"", U"de"});
            Naive naive = Naive::fromParas({U"abc", U"", U"de"});
            int mismatches = 0;
            int skipped = 0;
            const int kSteps = 400;
            for (int step = 0; step < kSteps; ++step) {
                applyRandomOp(rng, &doc, &naive, &skipped);
                if (!sameText(doc::paraTexts(doc), naive.paras())) {
                    ++mismatches;
                    std::printf("      第 %d 步不一致：新 %s / 旧 %s\n", step,
                                dump(doc::paraTexts(doc)).c_str(), dump(naive.paras()).c_str());
                    break;
                }
            }
            expectTrue(mismatches == 0, "连续 400 步编辑，每一步的逐段文本都与朴素模型一致");
            expectTrue(skipped < kSteps, "随机序列真的执行了编辑（不是全被拒绝）");
            std::printf("      最终 %d 段：%s\n", doc::paraCount(doc), dump(naive.paras()).c_str());
        }
    });

    testutil::runCase("[3] 旧值不被改动", [&] {
        {
            Doc doc = doc::makeTextDoc({U"hello", U"world"});
            std::vector<Doc> history;
            std::vector<std::vector<std::u32string>> expected;
            for (int i = 0; i < 10; ++i) {
                history.push_back(doc);
                expected.push_back(doc::paraTexts(doc));
                const auto r = testedit::insertTextAt(doc, FlowVisibility::Design, 1, U"x");
                if (!r.ok) break;
                doc = r.doc;
            }
            int bad = 0;
            for (size_t i = 0; i < history.size(); ++i) {
                if (!sameText(doc::paraTexts(history[i]), expected[i])) ++bad;
            }
            expectTrue(bad == 0, "十次编辑之后，之前每一份修订读出来的文本都没变");
            expectTrue(history.size() >= 5, "确实积累了多份修订");
        }
    });

    testutil::runCase("[4] 结构共享", [&] {
        {
            Doc doc = doc::makeTextDoc({U"aaa", U"bbb", U"ccc"});
            const doc::Ref before_root = doc.root;
            const doc::Ref before_sec = doc.root->children.front();
            const auto r = testedit::insertTextAt(doc, FlowVisibility::Design, 2, U"z");
            expectTrue(r.ok, "改第 0 段成功");
            const doc::Ref after_sec = r.doc.root->children.front();
            expectTrue(before_root.get() != r.doc.root.get(), "根节点换了一个（路径复制）");
            expectTrue(before_sec.get() != after_sec.get(), "正文那一节换了一个（它在路径上）");
            expectTrue(before_sec->children.size() == after_sec->children.size(), "子节点个数不变");
            bool shared = true;
            for (size_t i = 2; i < before_sec->children.size(); ++i) {
                if (before_sec->children[i].get() != after_sec->children[i].get()) shared = false;
            }
            expectTrue(shared, "没被改到的段落节点仍是同一批对象（不是整篇重建）");
        }
    });

    testutil::runCase("[5] 内容哈希", [&] {
        {
            const Doc a = doc::makeTextDoc({U"abc"});
            Doc b = doc::makeTextDoc({U"ab"});
            const auto r = testedit::insertTextAt(b, FlowVisibility::Design, 3, U"c");
            expectTrue(r.ok, "第二条构造路径：在 ab 后面插 c");
            b = r.doc;
            expectTrue(sameText(doc::paraTexts(a), doc::paraTexts(b)), "两条路径的文本相同");
            expectTrue(a.lo == b.lo && a.hi == b.hi, "内容相同则哈希相同（与构造路径无关）");

            Doc c = doc::makeTextDoc({U"abc"});
            const auto r2 = testedit::insertTextAt(c, FlowVisibility::Design, 2, U"X");
            expectTrue(r2.ok, "改一个码点成功");
            c = r2.doc;
            expectTrue(c.lo != a.lo || c.hi != a.hi, "改一个码点，哈希就不同");

            const auto r3 = testedit::eraseAt(c, FlowVisibility::Design, 2, 3);
            expectTrue(r3.ok, "把那一个码点删回去成功");
            expectTrue(r3.doc.lo == a.lo && r3.doc.hi == a.hi, "改回原样，哈希回到原值");

            const Doc two = doc::makeTextDoc({U"ab", U""});
            const Doc one = doc::makeTextDoc({U"ab"});
            expectTrue(two.lo != one.lo || two.hi != one.hi,
                       "多一个空段，哈希不同（哈希表达结构，不只是拼起来的文本）");
        }
    });

    testutil::runCase("[6] 非法操作被拒绝，且不给一个看起来没变的文档", [&] {
        {
            const Doc d = doc::makeTextDoc({U"ab", U"cd"});
            const FlowVisibility vis = FlowVisibility::Design;
            const int size = testedit::flowSize(d, vis);
            expectTrue(!testedit::insertTextAt(d, vis, size + 1, U"x").ok,
                       "越过末尾一格：插入被拒");
            expectTrue(!testedit::splitAt(d, vis, size + 1).ok, "分段位置越界被拒");
            expectTrue(!testedit::insertTextAt(d, vis, -1, U"x").ok, "负位置被拒");
            expectTrue(!testedit::removeMarkAt(d, vis, 1).ok, "位置上不是段落标记：删标记被拒");
            const auto r = testedit::eraseAt(d, vis, 3, 3);
            expectTrue(r.ok && r.doc.lo == d.lo, "删 0 个槽位是合法的空操作，哈希不变");
            // 跨过段落标记的删除就是合并：区间说的是内容，没有"段号"要猜。
            const auto cross = testedit::eraseAt(d, vis, 2, 4);
            expectTrue(cross.ok && doc::paraTexts(cross.doc) == std::vector<std::u32string>{U"acd"},
                       "跨段删除连段落标记一起删掉（两段并成一段）");
        }
    });

    testutil::runCase("[7] 控件：插入、读出、隐藏", [&] {
        {
            ControlSpec spec;
            spec.key = "patient_name";
            spec.controlType = "text";
            spec.required = true;

            Doc d = doc::makeTextDoc({U"姓名："});
            NodeId cc = kInvalidNodeId;
            const auto r =
                testedit::insertControlAt(d, FlowVisibility::Design, 4, spec, U"张三", &cc);
            expectTrue(r.ok, "在段内插入控件成功");
            d = r.doc;
            expectTrue(doc::paraCount(d) == 1, "控件不切段：仍是一段");
            expectTrue(doc::paraTexts(d)[0] == U"姓名：张三", "控件里的文字算作这一段自己的文字");
            const doc::Node* n = doc::findNode(d, cc);
            expectTrue(n != nullptr && n->kind == NodeKind::ContentControl,
                       "按节点号找得到那个控件");
            const auto& got = std::get<ControlSpec>(n->payload);
            expectTrue(got.key == "patient_name" && got.required, "控件记录原样存住（字段没有丢）");

            const auto proj = doc::project(d, StyleSheet{}, {});
            expectTrue(proj.ok() && proj.blocks.size() == 1, "投影产出一块、没有诊断");
            const auto& objs = proj.blocks[0].objects;
            expectTrue(objs.size() == 2 && objs[0].kind == InlineObjectKind::ControlStart &&
                           objs[0].cp == 3 && objs[1].kind == InlineObjectKind::ControlEnd &&
                           objs[1].cp == 5,
                       "两个边界锚在控件内容的起止（3 与 5），不占文本位置");
            expectTrue(proj.controls.size() == 1 && proj.controls[0].block == 0 &&
                           proj.controls[0].cp == 3 && proj.controls[0].end_cp == 5,
                       "控件表给出它在块坐标里的跨度");

            // 隐藏只在呈现态生效：编辑态照常进流，呈现态整棵摘除。
            const auto rh = testedit::setControlHidden(d, FlowVisibility::Design, cc, true);
            expectTrue(rh.ok, "设置隐藏成功");
            const doc::Projection design = doc::project(rh.doc, StyleSheet{}, {});
            const doc::Projection display =
                doc::project(rh.doc, StyleSheet{}, doc::ViewParams{FlowVisibility::Display});
            expectTrue(design.blocks.size() == 1 && design.blocks[0].cp_text.size() == 5 &&
                           design.blocks[0].objects.size() == 2,
                       "编辑态：隐藏控件照常参与投影（作者要能选中它改回来）");
            expectTrue(display.blocks.size() == 1 && display.blocks[0].cp_text.size() == 3 &&
                           display.blocks[0].objects.empty() && display.controls.empty(),
                       "呈现态：隐藏的控件整棵摘除，文字与边界都不在了");

            const auto rsame = testedit::setControlHidden(rh.doc, FlowVisibility::Design, cc, true);
            expectTrue(rsame.ok && rsame.doc.lo == rh.doc.lo && rsame.doc.hi == rh.doc.hi,
                       "重复设置同一个隐藏值是空操作，哈希不变");
        }
    });

    testutil::runCase("[8] 控件投影：边界、来源身份与呈现态", [&] {
        {
            ControlSpec spec;
            spec.key = "patient_name";
            spec.controlType = "text";
            spec.appearance.placeholder = "请填写";
            spec.appearance.underline = Underline::BlankOnly;
            spec.readonly = true;

            Doc rdoc = doc::makeTextDoc({U"姓名：", U"", U"尾"});
            NodeId rcc = kInvalidNodeId;
            const auto rc =
                testedit::insertControlAt(rdoc, FlowVisibility::Design, 4, spec, U"张三", &rcc);
            expectTrue(rc.ok, "修订层：插入控件");
            rdoc = rc.doc;

            const StyleSheet sheet;
            const doc::Projection pr = doc::project(rdoc, sheet, {});
            expectTrue(pr.ok(), "投影没有诊断");
            expectTrue(pr.blocks.size() == 3, "三段三块");
            expectTrue(pr.blocks[0].objects.size() == 2 && pr.blocks[0].objects[1].cp == 5,
                       "第一块的边界锚点：开括号与内容起始");

            bool source_ok = pr.keys.size() == pr.blocks.size();
            for (size_t i = 0; source_ok && i < pr.blocks.size(); ++i) {
                const doc::Node* mark = doc::findNode(rdoc, pr.keys[i].source.mark);
                if (mark == nullptr || mark->kind != NodeKind::ParagraphMark) source_ok = false;
            }
            expectTrue(source_ok, "每块的来源身份都指向一枚段落标记");

            const auto rh = testedit::setControlHidden(rdoc, FlowVisibility::Design, rcc, true);
            const doc::Projection pd =
                doc::project(rh.doc, sheet, doc::ViewParams{FlowVisibility::Display});
            expectTrue(pd.blocks.size() == 3 && pd.controls.empty(),
                       "呈现态：隐藏控件之后两段，控件表为空");
        }
    });

    testutil::runCase("[8b] 控件边界：每侧恒占一位，文本可配", [&] {
        {
            // 占位数与文本长度无关：控件在流里恒是"内容 + 两侧各一位"。内容区间、空控件
            //   判定、删除越界三处都按这个前提算 —— 位数一浮动就要各自加一份长度，
            //   而每一处都是一个可能只改一半的地方。
            auto spanWidth = [](const ControlSpec& spec) {
                NodeId cc = kInvalidNodeId;
                const doc::EditResult r = testedit::insertControlAt(
                    doc::makeTextDoc({U"x"}), FlowVisibility::Design, 1, spec, U"ab", &cc);
                const doc::FlowIndex idx(r.doc, FlowVisibility::Design);
                int f = 0;
                int e = 0;
                if (!r.ok || !idx.intervalOf(cc, &f, &e)) return -1;
                return e - f;
            };
            expectTrue(spanWidth(ControlSpec{}) == 4, "默认边界：两位内容 + 两侧各一位");
            ControlSpec wide;
            wide.appearance.boundaryOpen = "[[[[";
            wide.appearance.boundaryClose = "]]]]";
            expectTrue(spanWidth(wide) == 4, "★ 四字符边界仍占四位（文本长度不改占位数）");
            ControlSpec none;
            none.appearance.boundaryOpen = "";
            none.appearance.boundaryClose = "";
            expectTrue(spanWidth(none) == 4, "★ 空边界仍占四位（不画不等于不占位）");
        }
        {
            // 改边界是纯外观：收下多字符，拒掉换行（行内占位容不下第二行）。
            ControlSpec spec = controlBase();
            const std::string before = spec.appearance.boundaryOpen;
            ControlPatch bad;
            bad.boundary_open = std::string("[\n");
            std::string err;
            expectTrue(!applyControlPatch(&spec, bad, &err) && !err.empty(),
                       "反向：边界含换行被拒，且给出原因");
            expectTrue(spec.appearance.boundaryOpen == before, "被拒之后记录一个字节都不动");
            ControlPatch ok;
            ok.boundary_open = "[[";
            ok.boundary_close = "]]";
            expectTrue(applyControlPatch(&spec, ok, nullptr) &&
                           spec.appearance.boundaryOpen == "[[" &&
                           spec.appearance.boundaryClose == "]]",
                       "多字符边界收下");

            // 摘要必须随文本变：宽度相同的两枚记号（[ 与 （）几何一样，行指纹只能靠摘要
            //   才判得出要重画。
            ControlSpec a = controlBase();
            ControlSpec b = controlBase();
            b.appearance.boundaryOpen = "（";
            expectTrue(
                controlAppearanceDigest(a.appearance) != controlAppearanceDigest(b.appearance),
                "★ 边界文本进外观摘要（等宽换字也要重画）");
        }
        {
            // 落盘：空的边界要写成空串 —— 省略会被读回默认的 "["，配成"不画"就丢了。
            NodeId cc = kInvalidNodeId;
            ControlSpec spec = controlBase();
            spec.appearance.boundaryOpen = "";
            spec.appearance.boundaryClose = "]]";
            const doc::EditResult r = testedit::insertControlAt(
                doc::makeTextDoc({U"x"}), FlowVisibility::Design, 1, spec, U"v", &cc);
            const auto text = doc::serialize(r.doc);
            expectTrue(text.ok && text.text.find("\"bo\":\"\"") != std::string::npos,
                       "★ 空边界落盘写成空串");
            Doc rt;
            const doc::Node* n =
                doc::deserialize(text.text, &rt).ok ? doc::findNode(rt, cc) : nullptr;
            expectTrue(n != nullptr && n->kind == NodeKind::ContentControl &&
                           std::get<ControlSpec>(n->payload).appearance.boundaryClose == "]]",
                       "边界读回来与写进去的一致");

            // 反向：手改的文件里塞进换行，读端必须拒绝（写端不会产出这种值）。
            std::string injected = text.text;
            const size_t at = injected.find("\"bc\":\"]]\"");
            if (at != std::string::npos) injected.replace(at, 9, "\"bc\":\"]\\n\"");
            Doc bad_doc;
            expectTrue(at != std::string::npos && !doc::deserialize(injected, &bad_doc).ok,
                       "反向：文件里的边界含换行被拒绝");
        }
    });

    testutil::runCase("[9] 块哈希：改一段只动那一段，损伤区间精确", [&] {
        {
            Doc d = doc::makeTextDoc({U"aa", U"bb", U"cc", U"dd", U"ee"});
            const auto h0 = doc::blockHashes(d, FlowVisibility::Design);
            expectTrue(h0.size() == 5, "五段五块");

            const auto r = testedit::insertTextAt(d, FlowVisibility::Design, 8, U"X");
            const auto h1 = doc::blockHashes(r.doc, FlowVisibility::Design);
            expectTrue(h0[0] == h1[0] && h0[1] == h1[1] && h0[3] == h1[3] && h0[4] == h1[4],
                       "没改到的块哈希一个都没变（缓存因此可以照用）");
            expectTrue(!(h0[2] == h1[2]), "改到的那一块哈希变了");
            const doc::BlockDamage d1 = doc::diffBlocks(h0, h1);
            expectTrue(d1.lo == 2 && d1.hi == 3, "损伤正好是改到的那一块");

            const auto sp = testedit::splitAt(d, FlowVisibility::Design, 1);
            const doc::BlockDamage d2 =
                doc::diffBlocks(h0, doc::blockHashes(sp.doc, FlowVisibility::Design));
            expectTrue(d2.lo == 0 && d2.hi == 1,
                       "段首插一段：损伤只有新出现的那一块（后缀整体复用）");

            const auto mg = testedit::removeMarkAt(d, FlowVisibility::Design, 6);
            const doc::BlockDamage d3 =
                doc::diffBlocks(h0, doc::blockHashes(mg.doc, FlowVisibility::Design));
            expectTrue(d3.lo == 1 && d3.hi == 2, "合并第 1、2 段：损伤只有合并后的那一块");

            const auto noop = testedit::insertTextAt(d, FlowVisibility::Design, 1, U"");
            expectTrue(
                doc::diffBlocks(h0, doc::blockHashes(noop.doc, FlowVisibility::Design)).empty(),
                "空编辑：损伤为空（不会凭空触发一轮重排）");

            // 整篇删空：区间长度是 0，但"变了"这件事必须说出口 —— 页表要清掉。
            const Doc empty = doc::makeTextDoc({});
            const doc::BlockDamage d4 =
                doc::diffBlocks(h0, doc::blockHashes(empty, FlowVisibility::Design));
            expectTrue(!d4.empty() && d4.count() == 0, "整篇删空：损伤区间为空但标记为变了");

            // 反方向：改回原样，哈希回到原值。
            const auto back = testedit::eraseAt(r.doc, FlowVisibility::Design, 8, 9);
            expectTrue(
                doc::diffBlocks(h0, doc::blockHashes(back.doc, FlowVisibility::Design)).empty(),
                "改动撤回之后，损伤回到空（哈希是内容判据，不是版本号）");
        }
    });

    testutil::runCase("[10] 控件的每一个字段都进内容哈希", [&] {
        {
            auto hashOf = [](const ControlSpec& s) {
                const auto r = testedit::insertControlAt(doc::makeTextDoc({U"x"}),
                                                         FlowVisibility::Design, 1, s, U"v");
                return doc::blockHashes(r.doc, FlowVisibility::Design).at(0);
            };
            const auto variants = controlVariants();
            const doc::BlockHash h0 = hashOf(variants.front().second);

            int missed = 0;
            for (size_t i = 1; i < variants.size(); ++i) {
                if (hashOf(variants[i].second) == h0) {
                    ++missed;
                    std::printf("      字段没进哈希：%s\n", variants[i].first);
                }
            }
            expectTrue(missed == 0, "控件的每个字段都进哈希（" +
                                        std::to_string(variants.size() - 1) + " 个字段逐个试过）");
        }
    });

    testutil::runCase("[11] 损伤定位：哈希下降必须与块哈希比对一致", [&] {
        {
            const std::vector<std::u32string> base = {U"aa", U"bb", U"cc", U"dd", U"ee"};

            // 同一份修订：根一个节点就判完。
            const Doc same = doc::makeTextDoc(base);
            const doc::Damage none = doc::damage(same, same, FlowVisibility::Design);
            expectTrue(!none.range.changed, "同一份修订：没有损伤");
            expectTrue(none.visited == 1, "同一份修订：只比较了根一个节点（整篇没变是 O(1)）");

            // 段内改字（块数不变）：与块哈希比对逐字段一致。
            const Doc d0 = doc::makeTextDoc(base);
            const Doc d1 = testedit::insertTextAt(d0, FlowVisibility::Design, 8, U"X").doc;
            const doc::Damage inplace = doc::damage(d0, d1, FlowVisibility::Design);
            const doc::BlockDamage ref =
                doc::diffBlocks(doc::blockHashes(d0, FlowVisibility::Design),
                                doc::blockHashes(d1, FlowVisibility::Design));
            expectTrue(inplace.range.changed && ref.changed, "段内改字：两边都判为有损伤");
            expectTrue(inplace.range.lo == ref.lo && inplace.range.hi == ref.hi,
                       "段内改字：区间与块哈希比对完全一致（不许漏，也不许白报）");
            expectTrue(inplace.range.lo == 2 && inplace.range.hi == 3, "段内改字：正好是第 2 块");

            // 空编辑：没有变化，一步剪掉。
            const Doc noop = testedit::insertTextAt(d0, FlowVisibility::Design, 1, U"").doc;
            const doc::Damage dn = doc::damage(d0, noop, FlowVisibility::Design);
            expectTrue(!dn.range.changed && dn.visited == 1, "空编辑：没有损伤，且只看了根节点");

            // 结构改动：分段多一块、合并少一块，两者都只动一块。
            const Doc sp = testedit::splitAt(d0, FlowVisibility::Design, 1).doc;
            const doc::Damage ds = doc::damage(d0, sp, FlowVisibility::Design);
            // cp=0 分段时模型会丢掉原 run、再建一个内容相同的新 run（新节点号），于是"删一个、
            //   插一个"被分别记成两块。多报的那一块内容与旧块完全相同，重排时命中块缓存 ——
            //   这里不为它加"按哈希跨位配对"的启发式：那类规则的价值只有一次缓存查询，
            //   而它的失效方式（把真变化的两个节点当成同一份内容）是静默的。区间上限钉在 2。
            expectTrue(ds.range.changed && ds.range.lo == 0 && ds.range.hi >= 1 && ds.range.hi <= 2,
                       "段首分段：从第 0 块起，最多两块（实际 [" + std::to_string(ds.range.lo) +
                           "," + std::to_string(ds.range.hi) + ")）");

            const Doc mg = testedit::removeMarkAt(d0, FlowVisibility::Design, 6).doc;
            const doc::Damage dm = doc::damage(d0, mg, FlowVisibility::Design);
            const doc::BlockDamage rm =
                doc::diffBlocks(doc::blockHashes(d0, FlowVisibility::Design),
                                doc::blockHashes(mg, FlowVisibility::Design));
            expectTrue(dm.range.lo == 1 && dm.range.hi == 2,
                       "合并两段：只有合并后的那一块（实际 [" + std::to_string(dm.range.lo) + "," +
                           std::to_string(dm.range.hi) + ")）");
            expectTrue(rm.lo == dm.range.lo && rm.hi == dm.range.hi,
                       "合并两段：块哈希比对也对得上（后缀对齐吸收了挪位，实际 [" +
                           std::to_string(rm.lo) + "," + std::to_string(rm.hi) + ")）");

            // 尾部删空：块数变了但没有任何块要重排，与块哈希比对同一口径。
            const Doc empty = doc::makeTextDoc({});
            const doc::BlockDamage re =
                doc::diffBlocks(doc::blockHashes(d0, FlowVisibility::Design),
                                doc::blockHashes(empty, FlowVisibility::Design));
            const doc::Damage de = doc::damage(d0, empty, FlowVisibility::Design);
            expectTrue(de.range.changed && de.range.lo == re.lo && de.range.hi == re.hi,
                       "整篇删空：区间与块哈希比对一致（空区间，但标记为变了）");

            // 随机序列：块数不变的那些步必须与块哈希比对完全一致。
            {
                std::mt19937 rng(20261019u);
                Doc cur = doc::makeTextDoc({U"aa", U"bb"});  // 两段：够切也够并
                Naive naive = Naive::fromParas({U"aa", U"bb"});
                int compared = 0;
                int mismatched = 0;
                for (int step = 0; step < 300; ++step) {
                    const std::optional<Step> one = randomStep(rng, naive);
                    if (!one.has_value()) continue;
                    const doc::EditResult r = doc::applySteps(cur, {*one}, FlowVisibility::Design);
                    if (!r.ok) continue;
                    naive.applyStep(*one);
                    const std::vector<doc::BlockHash> hb =
                        doc::blockHashes(cur, FlowVisibility::Design);
                    const std::vector<doc::BlockHash> ha =
                        doc::blockHashes(r.doc, FlowVisibility::Design);
                    const doc::Damage got = doc::damage(cur, r.doc, FlowVisibility::Design);
                    const bool count_same = hb.size() == ha.size();
                    if (count_same) {
                        ++compared;
                        const doc::BlockDamage want = doc::diffBlocks(hb, ha);
                        if (got.range.changed != want.changed || got.range.lo != want.lo ||
                            got.range.hi != want.hi) {
                            ++mismatched;
                        }
                    }
                    // 每一类操作都必须至少报一次损伤（除非它本来就是空操作）。
                    if (hb != ha && !got.range.changed) ++mismatched;
                    cur = r.doc;
                }
                expectTrue(compared > 40, "随机序列里有足够的\"块数不变\"步参与比对（" +
                                              std::to_string(compared) + " 步）");
                expectTrue(mismatched == 0, "300 步随机编辑：没有一步与块哈希比对不一致");
            }

            // 局部性：visited 只跟路径上的节点数有关，与段落文字量无关。
            {
                const std::vector<std::u32string> short_doc(400, U"段");
                const std::vector<std::u32string> long_doc(400, std::u32string(200, U'字'));
                const Doc a1 = doc::makeTextDoc(short_doc);
                const Doc b1 = testedit::insertTextAt(a1, FlowVisibility::Design, 800, U"X").doc;
                const Doc a2 = doc::makeTextDoc(long_doc);
                const Doc b2 = testedit::insertTextAt(a2, FlowVisibility::Design, 80201, U"X").doc;
                const doc::Damage m1 = doc::damage(a1, b1, FlowVisibility::Design);
                const doc::Damage m2 = doc::damage(a2, b2, FlowVisibility::Design);
                expectTrue(m1.range.lo == 399 && m1.range.hi == 400,
                           "400 段改最后一段：区间正好是第 399 块");
                expectTrue(m1.visited == m2.visited,
                           "visited 与段落文字量无关（同一棵树形状，走到同一个地方）");
                std::printf("      400 段：visited %d、scanned %d（根下孩子 800 个）\n", m1.visited,
                            m1.scanned);

                // 同口径对照：块哈希比对要先把整篇投影一遍。只打印，不做时间断言（机器有噪声）。
                using clock = std::chrono::steady_clock;
                int sink = 0;
                const auto t0 = clock::now();
                for (int k = 0; k < 200; ++k)
                    sink += doc::damage(a1, b1, FlowVisibility::Design).visited;
                const auto t1 = clock::now();
                for (int k = 0; k < 200; ++k) {
                    sink += doc::diffBlocks(doc::blockHashes(a1, FlowVisibility::Design),
                                            doc::blockHashes(b1, FlowVisibility::Design))
                                .hi;
                }
                const auto t2 = clock::now();
                const double ms_damage =
                    std::chrono::duration<double, std::milli>(t1 - t0).count() / 200.0;
                const double ms_hash =
                    std::chrono::duration<double, std::milli>(t2 - t1).count() / 200.0;
                std::printf(
                    "      200 次对照：哈希下降 %.3f ms/次，块哈希比对 %.3f ms/次（快 %.1f 倍）\n",
                    ms_damage, ms_hash, ms_damage > 0 ? ms_hash / ms_damage : 0.0);
                expectTrue(sink > 0, "两条路算出的结果都被用掉（对照没有被优化掉）");
            }
        }
    });

    testutil::runCase("[12] 控件内部的编辑：与顶层走同一条路", [&] {
        {
            ControlSpec spec;
            spec.key = "patient_name";
            spec.controlType = "text";

            Doc d = doc::makeTextDoc({U"前"});
            NodeId cc = kInvalidNodeId;
            const auto rc =
                testedit::insertControlAt(d, FlowVisibility::Design, 2, spec, U"ab", &cc);
            expectTrue(rc.ok, "前字之后插入一个控件（内容是 ab）");
            d = rc.doc;
            expectTrue(doc::paraTexts(d)[0] == U"前ab", "控件里的字算作这一段自己的文字");

            const doc::Node* run_before = d.root->children.front()->children.front().get();

            // 流位置：节首 0、前 1、控件起 2、a 3、b 4、控件止 5、标记 6。
            const auto ri = testedit::insertTextAt(d, FlowVisibility::Design, 4, U"X");
            expectTrue(ri.ok, "在控件内部打字（不再被拒绝）");
            const Doc inside = ri.doc;
            expectTrue(doc::paraTexts(inside)[0] == U"前aXb", "字落在控件内部、位置正确（前aXb）");
            expectTrue(doc::paraCount(inside) == 1, "控件内部打字不切段");
            expectTrue(doc::findNode(inside, cc) != nullptr, "控件还在，没有被打字挤掉");
            expectTrue(inside.root->children.front()->children.front().get() == run_before,
                       "控件之前那一枚 run 是同一个指针（容器之外的节点一个都没复制）");
            expectTrue(doc::paraTexts(d)[0] == U"前ab", "旧修订没有被改动");

            // 在控件内部回车：段落标记落进控件，控件因此跨段。
            const auto rsp = testedit::splitAt(inside, FlowVisibility::Design, 4);
            expectTrue(rsp.ok, "在控件内部回车（不再被拒绝）");
            const Doc crossed = rsp.doc;
            expectTrue(doc::paraCount(crossed) == 2, "控件内部回车真的多出一段");
            expectTrue(doc::paraTexts(crossed)[0] == U"前a" && doc::paraTexts(crossed)[1] == U"Xb",
                       "两段的文字都对（控件因此横跨两段）");

            {
                const StyleSheet sheet;
                const doc::Projection pr = doc::project(crossed, sheet, {});
                expectTrue(pr.ok() && pr.blocks.size() == 2, "投影两段两块");
                expectTrue(pr.controls.size() == 1, "仍是同一个控件");
                expectTrue(pr.controls[0].block == 0 && pr.controls[0].end_block == 1,
                           "控件跨度横跨两块（起在第 0 块、止在第 1 块）");
            }

            // 损伤：分段之后两块都要重排。
            const doc::Damage dm = doc::damage(inside, crossed, FlowVisibility::Design);
            expectTrue(dm.range.changed && dm.range.lo == 0 && dm.range.hi == 2,
                       "控件内分段：损伤覆盖两块（实际 [" + std::to_string(dm.range.lo) + "," +
                           std::to_string(dm.range.hi) + ")）");

            // 反向：越界的位置仍然被拒，且不返回一份"看起来没变"的文档。
            const int size = testedit::flowSize(crossed, FlowVisibility::Design);
            const auto bad =
                testedit::insertTextAt(crossed, FlowVisibility::Design, size + 1, U"Z");
            expectTrue(!bad.ok && !bad.error.empty(), "越过末尾一格：被拒且带原因");
            const auto bad2 = testedit::insertTextAt(crossed, FlowVisibility::Design, -1, U"Z");
            expectTrue(!bad2.ok, "负位置：被拒");
        }
    });

    testutil::runCase("[13] 往返：写完再读回来，身份、哈希与记录字段一个不少", [&] {
        {
            const Doc plain = doc::makeTextDoc({U"第一段", U"", U"abc"});
            const auto typed = testedit::insertTextAt(plain, FlowVisibility::Design, 7, U"中");
            expectTrue(typed.ok, "准备：段内插字");

            ControlSpec spec = controlBase();
            spec.valueShape = ValueShape::Enum;
            spec.value.text = "opt";
            spec.appearance.border.bottom.on = true;
            spec.appearance.placeholder = "请填写";
            NodeId control = kInvalidNodeId;
            const auto placed = testedit::insertControlAt(typed.doc, FlowVisibility::Design, 2,
                                                          spec, U"标签", &control);
            expectTrue(placed.ok && control != kInvalidNodeId, "准备：插入控件并拿到节点号");
            const Doc doc =
                testedit::setControlHidden(placed.doc, FlowVisibility::Design, control, true).doc;

            const auto ser = doc::serialize(doc);
            expectTrue(ser.ok && !ser.text.empty(),
                       ser.ok ? std::string("序列化成功且非空") : ("序列化失败：" + ser.error));
            Doc back;
            const auto de = doc::deserialize(ser.text, &back);
            expectTrue(de.ok, de.ok ? std::string("反序列化成功") : ("反序列化失败：" + de.error));
            expectTrue(back.lo == doc.lo && back.hi == doc.hi,
                       "全文哈希相同（参与哈希的字段一个都没漏）");
            expectTrue(back.next_id == doc.next_id, "分配器水位相同");
            expectTrue(doc::paraCount(back) == doc::paraCount(doc), "段落数相同");
            expectTrue(doc::paraTexts(back) == doc::paraTexts(doc), "逐段文字相同");
            expectTrue(sameTree(doc.root, back.root),
                       "节点身份、种类、隐藏标记、段落数、哈希逐个相同");
            expectTrue(doc::damage(doc, back, FlowVisibility::Design).range.empty(),
                       "两份修订之间没有损伤（没有块要重排）");

            const auto again = doc::serialize(back);
            expectTrue(again.ok && again.text == ser.text, "再写一遍字节完全相同（写端是确定的）");

            // 字符属性与段落覆盖：这两个载荷只在非默认时才写，所以另起一份全非默认的修订。
            doc::RunPayload run;
            run.text = {U'A'};
            run.marks.bold = true;
            run.marks.italic = false;
            run.marks.underline = UnderlineStyle::Double;
            run.marks.underline_color = Color::rgb(11, 22, 33);
            run.marks.strikeout = true;
            run.marks.highlight = Color::rgb(255, 255, 0);
            run.marks.vert_align = VertAlign::Superscript;
            run.marks.font_index = 3;
            run.marks.size = Length::abs(ptToEmu(12.5));
            run.marks.color = Color::rgb(1, 2, 3);
            run.marks.letter_spacing = Length::abs(ptToEmu(1.5));
            run.style = "强调";
            doc::MarkPayload mark;
            mark.para.font_index = 7;
            mark.para.size = Length::abs(ptToEmu(10.5));
            mark.para.wm =
                WritingMode{InlineAxis::Vertical, BlockFlow::RightToLeft, TextOrientation::Upright};
            mark.para.line_240 = 300;
            mark.para.space_after = Length::abs(ptToEmu(6.0));
            mark.para.page_break_before = false;
            mark.para.align = ParaAlign::Center;
            mark.para.language = internLanguage("zh-CN");
            mark.para.color = Color::rgb(9, 8, 7);
            mark.para.fallback_font_indices = {2, 5};
            mark.style = "正文";
            const doc::Ref rich_section =
                doc::makeNode(2, NodeKind::Section, SectionSpec{},
                              {doc::makeNode(10, NodeKind::TextRun, run, {}),
                               doc::makeNode(11, NodeKind::ParagraphMark, mark, {})});
            const Doc rich =
                doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {rich_section}), 12);

            const auto rich_ser = doc::serialize(rich);
            Doc rich_back;
            const auto rich_de = doc::deserialize(rich_ser.text, &rich_back);
            expectTrue(
                rich_ser.ok && rich_de.ok && rich_back.lo == rich.lo && rich_back.hi == rich.hi,
                "字符属性与段落覆盖往返之后哈希相同");
            const doc::Node* got_run = doc::findNode(rich_back, 10);
            const doc::Node* got_mark = doc::findNode(rich_back, 11);
            expectTrue(got_run != nullptr && got_mark != nullptr, "两个富格式节点都读回来了");
            if (got_run != nullptr) {
                const auto& rp = std::get<doc::RunPayload>(got_run->payload);
                const bool same =
                    rp.marks.bold.has_value() && *rp.marks.bold && rp.marks.italic.has_value() &&
                    !*rp.marks.italic && rp.marks.underline.has_value() &&
                    *rp.marks.underline == UnderlineStyle::Double &&
                    rp.marks.underline_color.has_value() &&
                    *rp.marks.underline_color == Color::rgb(11, 22, 33) &&
                    rp.marks.strikeout.has_value() && *rp.marks.strikeout &&
                    rp.marks.highlight.has_value() &&
                    *rp.marks.highlight == Color::rgb(255, 255, 0) &&
                    rp.marks.vert_align.has_value() &&
                    *rp.marks.vert_align == VertAlign::Superscript &&
                    rp.marks.font_index.has_value() && *rp.marks.font_index == 3 &&
                    rp.marks.color.has_value() && *rp.marks.color == Color::rgb(1, 2, 3) &&
                    rp.marks.letter_spacing.has_value() &&
                    *rp.marks.letter_spacing == Length::abs(ptToEmu(1.5)) && rp.style == "强调";
                expectTrue(
                    same,
                    "字符属性逐项读回来（三态、下划线线型与颜色、上下标、字间距、字号、颜色、样式引用）");
            }
            if (got_mark != nullptr) {
                const auto& mp = std::get<doc::MarkPayload>(got_mark->payload);
                const bool same =
                    mp.para.font_index.has_value() && *mp.para.font_index == 7 &&
                    mp.para.wm.has_value() && mp.para.wm->inline_axis == InlineAxis::Vertical &&
                    mp.para.line_240.has_value() && *mp.para.line_240 == 300 &&
                    mp.para.fallback_font_indices.has_value() &&
                    *mp.para.fallback_font_indices == std::vector<int>({2, 5}) &&
                    mp.para.align.has_value() && *mp.para.align == ParaAlign::Center &&
                    mp.para.language.has_value() && *mp.para.language != nullptr &&
                    std::string(*mp.para.language) == "zh-CN" && mp.style == "正文";
                expectTrue(same, "段落覆盖逐项读回来（书写模式、对齐、行距、回退字体、语言）");
            }

            // 倍数行距按 240 分之一行的整数落盘：1.3 倍写出去是 312，读回来还是 312，中间
            //   不经过浮点。只有这一种写法能保证"写进去的十进制值"与"读回来的值"是同一个数。
            {
                doc::MarkPayload mark;
                mark.para.line_240 = 312;
                const Doc one = doc::adopt(
                    doc::makeNode(
                        1, NodeKind::Document, {},
                        {doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                       {doc::makeNode(3, NodeKind::ParagraphMark, mark, {})})}),
                    4);
                const auto ser = doc::serialize(one);
                expectTrue(ser.ok && ser.text.find("\"lf\":312") != std::string::npos,
                           "行距倍数写成 240 分之一行的整数（1.3 倍 = 312）");
                expectTrue(ser.text.find("\"lf\":\"1.3\"") == std::string::npos,
                           "反向：不写十进制文本形式");
                Doc back;
                const auto de = doc::deserialize(ser.text, &back);
                const doc::Node* got = doc::findNode(back, 3);
                expectTrue(de.ok && got != nullptr, "带倍数行距的文档读回来了");
                if (got != nullptr) {
                    const auto& mp = std::get<doc::MarkPayload>(got->payload);
                    expectTrue(mp.para.line_240.has_value() && *mp.para.line_240 == 312,
                               "读回来仍是 312（1.3 倍没有变成 1.29999995）");
                }
                std::string decimal = ser.text;
                const std::string from = "\"lf\":312";
                const std::size_t at = decimal.find(from);
                if (at != std::string::npos) decimal.replace(at, from.size(), "\"lf\":\"1.3\"");
                Doc bad;
                expectTrue(!doc::deserialize(decimal, &bad).ok,
                           "反向：十进制文本形式的 lf 被拒绝，不静默折算");
            }

            // 控件逐字段：每个变体都过一遍落盘，读回来必须与写进去的相等。
            int lost = 0;
            const auto variants = controlVariants();
            for (const auto& [name, variant] : variants) {
                NodeId created = kInvalidNodeId;
                const auto r = testedit::insertControlAt(
                    doc::makeTextDoc({U"x"}), FlowVisibility::Design, 1, variant, U"v", &created);
                const auto text = doc::serialize(r.doc);
                Doc rt;
                const bool ok = text.ok && doc::deserialize(text.text, &rt).ok;
                const doc::Node* n = ok ? doc::findNode(rt, created) : nullptr;
                if (n == nullptr || n->kind != NodeKind::ContentControl ||
                    !(std::get<ControlSpec>(n->payload) == variant)) {
                    ++lost;
                    std::printf("      字段没落盘：%s\n", name);
                }
            }
            expectTrue(lost == 0,
                       "控件的每个字段都过一遍落盘（" + std::to_string(variants.size()) + " 条）");

            // 读坏一份文件就该拒绝，且目标一个字节都不动。每种坏法一条。
            auto rejects = [&doc](const std::string& text, const char* what) {
                Doc target = doc;
                const auto r = doc::deserialize(text, &target);
                const bool kept = target.root == doc.root;
                expectTrue(!r.ok && !r.error.empty() && kept, what);
            };
            rejects(R"({"v":3,"next":9,"root":{}})", "版本号不对：拒绝");
            rejects("not json", "不是 JSON：拒绝");
            rejects(R"({"v":1,"next":9})", "缺少根节点：拒绝");
            rejects(R"({"v":1,"next":9,"root":{"id":1,"k":"Nope"}})", "不认识的种类名：拒绝");
            rejects(R"({"v":1,"next":9,"root":{"id":1,"k":"Document","ch":[]}})",
                    "Document 下没有节：拒绝");
            rejects(
                R"({"v":1,"next":9,"root":{"id":1,"k":"Document","ch":[{"id":2,"k":"Section"},{"id":2,"k":"Section"}]}})",
                "节点号重复：拒绝");
            rejects(
                R"({"v":1,"next":2,"root":{"id":1,"k":"Document","ch":[{"id":2,"k":"Section"}]}})",
                "水位不大于最大节点号：拒绝");
            rejects(
                R"({"v":1,"next":9,"root":{"id":1,"k":"Document","ch":[{"id":2,"k":"Section","ch":[{"id":3,"k":"TextRun","p":{}}]}]}})",
                "文本节点带段落覆盖：拒绝");
            rejects(
                R"({"v":1,"next":9,"root":{"id":1,"k":"Document","ch":[{"id":2,"k":"Section","ch":[{"id":3,"k":"TextRun","t":[65],"st":3}]}]}})",
                "样式引用下标越界：拒绝");

            // 反向：写端也不交出一份读不回来的文件。号重复的树只能在 makeNode 这一层造出来。
            const doc::Ref dup = doc::makeNode(
                1, NodeKind::Document, {},
                {doc::makeNode(
                    2, NodeKind::Section, SectionSpec{},
                    {doc::makeNode(3, NodeKind::TextRun,
                                   doc::RunPayload{cpsOf(U"a"), CharFormat{}, {}}, {}),
                     doc::makeNode(3, NodeKind::TextRun,
                                   doc::RunPayload{cpsOf(U"b"), CharFormat{}, {}}, {})})});
            expectTrue(!doc::serialize(doc::adopt(dup, 9)).ok, "节点号重复的修订：写不出来");

            // v2 的两处"让文件自己解释自己"。
            //   文本：v1 把内存表示（码点数组）直接写进文件，打开看到的是 [24739,32773,...]；
            //     v2 写字符串。两条都要钉：写端必须是字符串，读端必须仍然认得 v1 的数组
            //     （上面那些 "v":1 的用例走的正是那条路）。
            //   字体：v1 只有 fi 这种库下标，换台机器就是另一个字体；v2 带一张 "下标 → 文件名"。
            expectTrue(ser.text.find("\"t\":[") == std::string::npos, "文本不再写成码点数组");
            expectTrue(ser.text.find("\"t\":\"") != std::string::npos, "文本写成 UTF-8 字符串");
            // 正面的一半：v1 的文件（数组）读得回来，而且读成同一段文字。上面那些 "v":1 的用例
            //   都是拒绝路径，只能说明"它走到了节点解析"，说明不了"它能读对"。
            Doc v1_back;
            const auto v1_read = doc::deserialize(
                R"({"v":1,"next":5,"root":{"id":1,"k":"Document","ch":[{"id":2,"k":"Section","ch":[)"
                R"({"id":3,"k":"TextRun","t":[25105,20204]},{"id":4,"k":"ParagraphMark","p":{}}]}]}})",
                &v1_back);
            expectTrue(v1_read.ok, v1_read.ok ? std::string("v1 的文件读得进来")
                                              : ("v1 的文件读不进来：" + v1_read.error));
            expectTrue(
                v1_read.ok && doc::paraTexts(v1_back) == std::vector<std::u32string>{U"我们"},
                "v1 的码点数组还原成同一段文字");
            expectTrue(rich_ser.text.find("\"lf\":300") != std::string::npos,
                       "倍数行距写成整数刻度（300 即 1.25 倍）");

            doc::SerializeOptions with_fonts;
            // 三样都给：PostScript 名当身份、族名给人看、文件名排在最后。
            with_fonts.font_ref = [](int index) {
                const std::string n = std::to_string(index);
                return doc::FontRef{"FacePS" + n + "-Regular", "Face Family " + n,
                                    "face-" + n + ".ttf"};
            };
            const auto named = doc::serialize(rich, with_fonts);
            expectTrue(named.ok && named.text.find("\"fonts\":{") != std::string::npos,
                       "字体表跟着文件走（下标 → 字体身份）");
            expectTrue(
                named.text.find("\"3\":{\"ps\":\"FacePS3-Regular\",\"family\":\"Face Family 3\","
                                "\"file\":\"face-3.ttf\"}") != std::string::npos,
                "字体表写的是对象：PostScript 名 + 族名 + 文件名");
            expectTrue(named.text.find("\"5\":") != std::string::npos,
                       "回退链里的字体也进表（5 号）");
            expectTrue(named.text.find("\"0\":") == std::string::npos,
                       "没用到 0 号就不写它（字体表不打包整个库）");

            // 换一台机器：文件里的 3 号在这边是 40 号。映射必须一路走到载荷里，
            //   只在顶层换个数字、载荷里还是 3，等于没做。
            doc::DeserializeOptions remap;
            remap.resolve_font = [](const doc::FontRef& ref) -> int {
                if (ref.postscript == "FacePS3-Regular") return 40;
                if (ref.postscript == "FacePS7-Regular") return 41;
                if (ref.postscript == "FacePS5-Regular") return 42;
                return -1;
            };
            Doc named_back;
            expectTrue(doc::deserialize(named.text, &named_back, remap).ok,
                       "带字体表的文件读得回来");
            const doc::Node* remapped = doc::findNode(named_back, 10);
            expectTrue(remapped != nullptr &&
                           std::get<doc::RunPayload>(remapped->payload).marks.font_index ==
                               std::optional<int>(40),
                       "字符属性的字体下标按 PostScript 名换成本机的（3 → 40）");
            const doc::Node* remapped_mark = doc::findNode(named_back, 11);
            if (remapped_mark != nullptr) {
                const auto& mp = std::get<doc::MarkPayload>(remapped_mark->payload);
                expectTrue(mp.para.font_index == std::optional<int>(41),
                           "段落覆盖的字体下标同样映射（7 → 41）");
                expectTrue(mp.para.fallback_font_indices == std::vector<int>({2, 42}),
                           "回退链逐项映射，不认识的那一项原样留着（2 不动，5 → 42）");
            }

            // 三级匹配：文件改名之后，靠族名仍要能认回同一张脸；族名也没了才落到文件名。
            //   这一条正是"文件名不是身份"的理由 —— 它只是最后一级。
            doc::DeserializeOptions by_family;
            by_family.resolve_font = [](const doc::FontRef& ref) -> int {
                return ref.family == "Face Family 3" ? 50 : -1;
            };
            Doc family_back;
            const doc::Node* family_run = nullptr;
            if (doc::deserialize(named.text, &family_back, by_family).ok) {
                family_run = doc::findNode(family_back, 10);
            }
            expectTrue(family_run != nullptr &&
                           std::get<doc::RunPayload>(family_run->payload).marks.font_index ==
                               std::optional<int>(50),
                       "PostScript 名不认识时按族名认（文件改名不影响）");

            doc::DeserializeOptions by_file;
            by_file.resolve_font = [](const doc::FontRef& ref) -> int {
                return ref.file == "face-3.ttf" ? 60 : -1;
            };
            Doc file_back;
            const doc::Node* file_run = nullptr;
            if (doc::deserialize(named.text, &file_back, by_file).ok) {
                file_run = doc::findNode(file_back, 10);
            }
            expectTrue(file_run != nullptr &&
                           std::get<doc::RunPayload>(file_run->payload).marks.font_index ==
                               std::optional<int>(60),
                       "前两级都不认识才落到文件名（最后一级）");

            // v2 的字体表是"下标 → 文件名字符串"，读端照样认（按类型分派，不看版本号）。
            const std::string v2_fonts =
                R"({"v":2,"next":5,"fonts":{"0":"NotoSansSC-VF.ttf"},"root":{"id":1,"k":"Document",)"
                R"("ch":[{"id":2,"k":"Section","ch":[{"id":3,"k":"TextRun","t":"x","m":{"fi":0}},)"
                R"({"id":4,"k":"ParagraphMark"}]}]}})";
            doc::DeserializeOptions v2_remap;
            v2_remap.resolve_font = [](const doc::FontRef& ref) -> int {
                return ref.file == "NotoSansSC-VF.ttf" ? 70 : -1;
            };
            Doc v2_fonts_back;
            const bool v2_fonts_ok = doc::deserialize(v2_fonts, &v2_fonts_back, v2_remap).ok;
            const doc::Node* v2_run = v2_fonts_ok ? doc::findNode(v2_fonts_back, 3) : nullptr;
            expectTrue(
                v2_run != nullptr && std::get<doc::RunPayload>(v2_run->payload).marks.font_index ==
                                         std::optional<int>(70),
                "v2 的字体表（值是文件名字符串）仍然读得进来");

            // 写端不交出读不回来的文本：非法码点（代理区）当场失败，不替换成 U+FFFD。
            const doc::Ref lone = doc::makeNode(
                1, NodeKind::Document, {},
                {doc::makeNode(
                    2, NodeKind::Section, SectionSpec{},
                    {doc::makeNode(3, NodeKind::TextRun,
                                   doc::RunPayload{{0x41, 0xD800}, CharFormat{}, {}}, {}),
                     doc::makeNode(4, NodeKind::ParagraphMark, doc::MarkPayload{}, {})})});
            const auto lone_ser = doc::serialize(doc::adopt(lone, 9));
            expectTrue(!lone_ser.ok && lone_ser.error.find("非法码点") != std::string::npos,
                       "文本里有孤立代理时写不出去（不悄悄换成 U+FFFD）");
        }
    });

    testutil::runCase("[14] 表格：投影与编译逐字段相同，容器几何进块哈希", [&] {
        {
            const Length col0 = Length::abs(ptToEmu(30.0));
            const Length row_h = Length::abs(ptToEmu(20.0));
            const doc::Doc doc = makeTableDoc(col0, row_h);
            const StyleSheet sheet;

            expectTrue(doc::paraCount(doc) == 7, "七段：表前、五个格、表后");

            const doc::Projection pr = doc::project(doc, sheet);
            expectTrue(pr.ok(), "投影没有诊断");
            expectTrue(pr.blocks.size() == 7,
                       "块数等于七段（实际 " + std::to_string(pr.blocks.size()) + "）");
            expectTrue(pr.tables.size() == 1, "只有一张表");
            expectTrue(!pr.tables.empty() && pr.tables[0].rows == 2 && pr.tables[0].cols == 3 &&
                           pr.tables[0].cells.size() == 5,
                       "表格结构：两行三列、五个逻辑格");
            // 块的归属由格的块区间反推，判据看的就是这条推导。
            heditor::CellIndex cells;
            cells.build(pr.tables, pr.blocks.size());
            std::vector<CellSlot> path;
            cells.pathAt(1, &path);
            expectTrue(path.size() == 1 && path[0].row == 0 && path[0].cell == 0,
                       "第一格里的块带着它的格路径");
            expectTrue(cells.nodeAt(6) == nullptr, "表后的正文块没有格路径");
            expectTrue(pr.controls.empty(), "表格里没有控件");

            // 改一格文字：损伤只落在那一块。
            const FlowPos cell_at = testedit::flowOfText(doc, FlowVisibility::Design, U"B0");
            const auto typed = testedit::insertTextAt(doc, FlowVisibility::Design, cell_at, U"X");
            expectTrue(typed.ok, "格内插字：投影层能按段落号落进格");
            const doc::Damage one = doc::damage(doc, typed.doc, FlowVisibility::Design);
            expectTrue(one.range.changed && one.range.lo == 2 && one.range.hi == 3,
                       "改一格文字：损伤正好是那一块（实际 [" + std::to_string(one.range.lo) + "," +
                           std::to_string(one.range.hi) + ")）");
            expectTrue(typed.ok && doc::paraTexts(typed.doc)[2] == U"XB0", "字落进了第二格");

            // 改列宽：内容一个都没动，但整张表都要重排。
            const doc::Doc wide = makeTableDoc(Length::abs(ptToEmu(45.0)), row_h);
            const std::vector<doc::BlockHash> before =
                doc::blockHashes(doc, FlowVisibility::Design);
            const std::vector<doc::BlockHash> after =
                doc::blockHashes(wide, FlowVisibility::Design);
            expectTrue(before.size() == after.size(), "改列宽不改块数");
            bool outside_changed = before[0] != after[0] || before[6] != after[6];
            bool inside_changed = true;
            for (size_t i = 1; i < 6; ++i) {
                inside_changed = inside_changed && before[i] != after[i];
            }
            expectTrue(!outside_changed && inside_changed,
                       "改列宽：表内五块的哈希全变，表外的两块一个都没变");
            const doc::Damage dmg = doc::damage(doc, wide, FlowVisibility::Design);
            const doc::BlockDamage ref = doc::diffBlocks(before, after);
            expectTrue(dmg.range.lo == 1 && dmg.range.hi == 6,
                       "改列宽：损伤是整张表（实际 [" + std::to_string(dmg.range.lo) + "," +
                           std::to_string(dmg.range.hi) + ")）");
            expectTrue(dmg.range.lo == ref.lo && dmg.range.hi == ref.hi,
                       "改列宽：哈希下降与块哈希比对完全一致");

            // 改行高：同样只动容器记录，整张表进损伤。
            // 行高只影响那一行（三个格），不影响另一行 —— 行是这一层容器，它的范围就是自己的块。
            const doc::Doc tall = makeTableDoc(col0, Length::abs(ptToEmu(36.0)));
            const doc::Damage dh = doc::damage(doc, tall, FlowVisibility::Design);
            expectTrue(dh.range.lo == 1 && dh.range.hi == 4,
                       "改行高：损伤是第一行的三块（实际 [" + std::to_string(dh.range.lo) + "," +
                           std::to_string(dh.range.hi) + ")）");

            // 格内分段：一格里多出一块，结构表的 block_count 跟着变。
            const auto split = testedit::splitAt(
                typed.doc, FlowVisibility::Design,
                testedit::flowOfText(typed.doc, FlowVisibility::Design, U"XB0") + 1);
            expectTrue(split.ok, "格内分段");
            const doc::Projection pr2 = doc::project(split.doc, sheet);
            expectTrue(pr2.ok() && pr2.blocks.size() == 8, "格内分段之后多一块");
            expectTrue(!pr2.tables.empty() && pr2.tables[0].cells.size() == 5, "结构表的格数没变");
            expectTrue(!pr2.tables.empty() && pr2.tables[0].cells[1].block_count == 2,
                       "第二格的块区间变成两块");

            // 落盘：表格记录逐字段（列定义、列宽、行开关、行高、跨度、垂直对齐）。
            const auto ser = doc::serialize(doc);
            Doc back;
            const auto de = ser.ok ? doc::deserialize(ser.text, &back) : doc::DeserializeResult{};
            expectTrue(ser.ok && de.ok && back.lo == doc.lo && back.hi == doc.hi,
                       "表格往返之后全文哈希相同");
            const auto probe = [](const Doc& d) {
                const doc::Children* body = doc::bodyOf(d);
                return (body != nullptr && body->size() > 2) ? (*body)[2] : doc::Ref{};
            };
            const doc::Ref a = probe(doc);
            const doc::Ref b = probe(back);
            expectTrue(a && b && std::get<TableSpec>(a->payload) == std::get<TableSpec>(b->payload),
                       "表格记录逐字段相同");
            expectTrue(a && b && !a->children.empty() && !b->children.empty() &&
                           std::get<RowSpec>(a->children[0]->payload) ==
                               std::get<RowSpec>(b->children[0]->payload),
                       "行记录逐字段相同（三个开关、行高、行高规则）");
            expectTrue(a && b && !a->children.empty() && !a->children[0]->children.empty() &&
                           std::get<CellSpec>(a->children[0]->children[0]->payload) ==
                               std::get<CellSpec>(b->children[0]->children[0]->payload),
                       "单元格记录逐字段相同（两个跨度、垂直对齐）");
        }
    });

    testutil::runCase("[14b] 表格：拆分与合并的往返", [&] {
        {
            // 夹具第一格跨两行。先拆开、再并回去：两个方向都只改格记录与行里的格序列，
            //   块的正文一个字都不动。合并要求"并进去的格子是空的"，拆分刚造出来的正是空格，
            //   所以这一往返是这两个命令唯一不需要先清内容的用例。
            const auto cellsIn = [](const doc::Node& row) {
                std::vector<doc::Ref> out;
                for (const doc::Ref& c : row.children) {
                    if (c && c->kind == NodeKind::TableCell) out.push_back(c);
                }
                return out;
            };
            const doc::Doc doc =
                makeTableDoc(Length::abs(ptToEmu(30.0)), Length::abs(ptToEmu(20.0)));
            const doc::Children* body = doc::bodyOf(doc);
            expectTrue(body != nullptr && body->size() > 2, "夹具里有表格");
            if (body == nullptr || body->size() <= 2) return;
            const doc::Ref table = (*body)[2];
            const NodeId table_id = table->id;
            const doc::FlowIndex flow(doc, FlowVisibility::Design);

            doc::CellRef a0;
            expectTrue(doc::cellRefAt(doc, table_id, 0, 0, &a0), "取到跨两行的第一格");

            const doc::TableSteps split = doc::splitCell(doc, flow, a0);
            expectTrue(split.ok, "拆分跨行的合并格：模型层放行（" + split.error + "）");
            if (!split.ok) return;
            const auto applied = applySteps(doc, split.steps, FlowVisibility::Design);
            expectTrue(applied.ok, "拆分步骤提交成功");
            if (!applied.ok) return;

            const doc::Children* body2 = doc::bodyOf(applied.doc);
            const doc::Ref table2 = (*body2)[2];
            const std::vector<doc::Ref> row0 = cellsIn(*table2->children[0]);
            const std::vector<doc::Ref> row1 = cellsIn(*table2->children[1]);
            // 跨行的合并格拆开：第一行那一格回到 1x1，第二行补回自己那一格 —— 两行各三格。
            expectTrue(row0.size() == 3 && row1.size() == 3,
                       "拆完两行各三格（实际 " + std::to_string(row0.size()) + " / " +
                           std::to_string(row1.size()) + "）");
            bool unit = true;
            for (const doc::Ref& n : row0) {
                const CellSpec& cs = std::get<CellSpec>(n->payload);
                unit = unit && cs.row_span == 1 && cs.col_span == 1;
            }
            expectTrue(unit, "拆出来的两格都是 1x1");

            // 再并回去：拆完第二行的第一格是空的，与第一行第一格同列。
            const doc::FlowIndex flow2(applied.doc, FlowVisibility::Design);
            doc::CellRef top;
            doc::CellRef below;
            expectTrue(doc::cellRefAt(applied.doc, table_id, 0, 0, &top), "取到第一行第一格");
            expectTrue(doc::cellRefAt(applied.doc, table_id, 1, 0, &below), "取到第二行第一格");
            const doc::TableSteps merged = doc::mergeCells(applied.doc, flow2, {top, below});
            expectTrue(merged.ok, "把刚拆出来的两格并回去：模型层放行（" + merged.error + "）");
            if (!merged.ok) return;
            const auto back = applySteps(applied.doc, merged.steps, FlowVisibility::Design);
            expectTrue(back.ok, "合并步骤提交成功");
            if (!back.ok) return;
            const doc::Children* body3 = doc::bodyOf(back.doc);
            const doc::Ref table3 = (*body3)[2];
            const std::vector<doc::Ref> row0b = cellsIn(*table3->children[0]);
            const std::vector<doc::Ref> row1b = cellsIn(*table3->children[1]);
            // 并回去：第二行那一格被吞掉、行还在（它还有别的格），第一行格数不变。
            expectTrue(row0b.size() == 3 && row1b.size() == 2,
                       "并回去之后第一行三格、第二行两格（实际 " + std::to_string(row0b.size()) +
                           " / " + std::to_string(row1b.size()) + "）");
            const bool span_back =
                !row0b.empty() && std::get<CellSpec>(row0b[0]->payload).row_span == 2;
            expectTrue(span_back, "并回去的那一格纵向跨两行");
        }
    });

    testutil::runCase("[15] 原子与域：一条盒子算法、两条路同样的产物", [&] {
        {
            const StyleSheet sheet;
            const Doc doc = makeAtomDoc("张三");
            const doc::Projection pr = doc::project(doc, sheet);
            expectTrue(pr.blocks.size() == 6,
                       "六段（实际 " + std::to_string(pr.blocks.size()) + "）");
            expectTrue(pr.diagnostics.size() == 1, "一条诊断：相对宽度（域已进排版输入）");
            expectTrue(pr.blocks.size() == 6 && !pr.blocks[5].objects.empty() &&
                           pr.blocks[5].objects[0].atom == InlineAtom::Field &&
                           pr.blocks[5].objects[0].atom_text == "张三",
                       "域投影成行内原子，显示文本取缓存值");

            // 四枚图片的盒子：像素折算、只给宽、只给高按比例、相对宽度按原始尺寸。
            auto box_of = [&](size_t block, size_t obj) {
                const auto& os = pr.blocks[block].objects;
                return obj < os.size() ? os[obj] : InlineObject{};
            };
            expectTrue(std::abs(box_of(0, 0).w_pt - 150.0f) < 0.01f &&
                           std::abs(box_of(0, 0).h_pt - 75.0f) < 0.01f,
                       "只有像素：200x100 @96dpi → 150x75 pt");
            expectTrue(std::abs(box_of(1, 0).w_pt - 30.0f) < 0.01f,
                       "只给宽：宽度就是作者给的 30 pt");
            expectTrue(std::abs(box_of(2, 0).h_pt - 20.0f) < 0.01f &&
                           std::abs(box_of(2, 0).w_pt - 40.0f) < 0.01f,
                       "只给高且有像素：按原图 2:1 推宽到 40 pt");
            expectTrue(box_of(3, 0).atom == InlineAtom::Image && box_of(3, 0).w_pt > 0.0f,
                       "相对宽度：按原始尺寸折算出一个正数宽，并记诊断");
            expectTrue(box_of(4, 0).atom == InlineAtom::Formula && box_of(4, 0).h_pt > 0.0f,
                       "公式：按表达式估出一个框");

            // 内容指纹：换资源标识（尺寸可以一模一样）必须换指纹，否则行指纹看不出换了图。
            const Doc doc2 = makeAtomDoc("张三", "res/z.png");
            const auto h1 = doc::blockHashes(doc, FlowVisibility::Design);
            const auto h2 = doc::blockHashes(doc2, FlowVisibility::Design);
            expectTrue(h1.size() == h2.size() && h1[0] != h2[0] && h1[1] == h2[1],
                       "换一张同样大的图：只有那一块的哈希变");

            // 域的缓存值是派生量：只有它不同时，内容哈希必须相同。
            const Doc doc3 = makeAtomDoc("李四");
            expectTrue(doc3.lo == doc.lo && doc3.hi == doc.hi,
                       "只改域的缓存值：全文哈希不变（求值结果不是内容）");
            expectTrue(doc::blockHashes(doc3, FlowVisibility::Design) ==
                           doc::blockHashes(doc, FlowVisibility::Design),
                       "只改缓存值：块哈希一个都没变（没有块要重排）");

            // 落盘：三类记录逐字段。域的 cache 不在哈希里，所以它只能靠逐字段比对。
            const auto ser = doc::serialize(doc);
            Doc back;
            const auto de = ser.ok ? doc::deserialize(ser.text, &back) : doc::DeserializeResult{};
            expectTrue(ser.ok && de.ok, "原子与域能落盘并读回来");
            expectTrue(de.ok && back.lo == doc.lo && back.hi == doc.hi, "往返之后全文哈希相同");
            const auto body = [](const Doc& d) -> const doc::Children* { return doc::bodyOf(d); };
            const doc::Children* a = body(doc);
            const doc::Children* b = body(back);
            int compared = 0;
            int mismatched = 0;
            if (a != nullptr && b != nullptr && a->size() == b->size()) {
                for (size_t i = 0; i < a->size(); ++i) {
                    const doc::Node& x = *(*a)[i];
                    const doc::Node& y = *(*b)[i];
                    if (x.kind == NodeKind::Image) {
                        ++compared;
                        if (!(std::get<ImageSpec>(x.payload) == std::get<ImageSpec>(y.payload))) {
                            ++mismatched;
                        }
                    } else if (x.kind == NodeKind::Formula) {
                        ++compared;
                        if (!(std::get<FormulaSpec>(x.payload) ==
                              std::get<FormulaSpec>(y.payload))) {
                            ++mismatched;
                        }
                    } else if (x.kind == NodeKind::Field) {
                        ++compared;
                        if (!(std::get<FieldSpec>(x.payload) == std::get<FieldSpec>(y.payload))) {
                            ++mismatched;
                        }
                    }
                }
            }
            expectTrue(compared == 6 && mismatched == 0,
                       "六条原子记录逐字段读回来（图片 4 / 公式 1 / 域 1，含缓存值）");

            // 多节：两节的内容都要在，不是"只搬第一节"。
            auto run = [](NodeId id, const std::u32string& text) {
                return doc::makeNode(id, NodeKind::TextRun,
                                     doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
            };
            const doc::Ref s0 = doc::makeNode(
                2, NodeKind::Section, SectionSpec{},
                {run(3, U"a"), doc::makeNode(4, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const doc::Ref s1 = doc::makeNode(
                5, NodeKind::Section, SectionSpec{},
                {run(6, U"b"), doc::makeNode(7, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            Doc two = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {s0, s1}), 8);
            expectTrue(doc::paraCount(two) == 2 &&
                           (doc::paraTexts(two) == std::vector<std::u32string>{U"a", U"b"}),
                       "两节的段落都在（不是只搬第一节）");
        }
    });

    testutil::runCase("[16] 嵌套表格：格路径是序列，容器几何各管各的一段", [&] {
        {
            const StyleSheet sheet;
            const Length inner_col = Length::abs(ptToEmu(18.0));
            const Doc doc = makeNestedTableDoc(inner_col);

            const doc::Projection pr = doc::project(doc, sheet);
            expectTrue(pr.ok(), "嵌套表投影没有诊断");
            expectTrue(pr.blocks.size() == 6, "六块：前 / A / i1 / i2 / B / 后（实际 " +
                                                  std::to_string(pr.blocks.size()) + "）");
            expectTrue(pr.tables.size() == 2, "两张结构表（外 + 内）");

            // 格路径是"外层到内层"的序列：内表格里的块带两层，外表格另一格的块只带一层。
            heditor::CellIndex cells;
            cells.build(pr.tables, pr.blocks.size());
            std::vector<CellSlot> p2;
            std::vector<CellSlot> p4;
            std::vector<CellSlot> p5;
            cells.pathAt(2, &p2);
            cells.pathAt(4, &p4);
            cells.pathAt(5, &p5);
            expectTrue(p2.size() == 2 && cells.depthAt(3) == 2, "内表格的块带两层格路径");
            expectTrue(p2.size() == 2 && p2[0].table != p2[1].table, "两层格路径指向两张不同的表");
            expectTrue(p4.size() == 1, "外表格另一格的块只带一层");
            expectTrue(cells.depthAt(1) == 1 && p5.empty(), "格里的文字一层，表后的正文没有格路径");

            // 块区间：外表格第一格含 "A" 与内表格两块，所以是三块；第二格一块。
            expectTrue(pr.tables.size() == 2 && pr.tables[0].cells.size() == 2 &&
                           pr.tables[0].cells[0].first_block == 1 &&
                           pr.tables[0].cells[0].block_count == 3,
                       "外表格第一格的块区间是 [1,4)（A 与内表格两块）");
            expectTrue(pr.tables.size() == 2 && pr.tables[0].cells.size() == 2 &&
                           pr.tables[0].cells[1].block_count == 1,
                       "外表格第二格一块");
            expectTrue(pr.tables.size() == 2 && pr.tables[1].cells.size() == 2 &&
                           pr.tables[1].cells[0].first_block == 2 &&
                           pr.tables[1].cells[1].first_block == 3,
                       "内表格两格各自一块，块号接着外层的顺序走");

            // 只改内层列宽：内表格两块要重排，外层那几块（前 / A / B / 后）一个都不动。
            const Doc doc2 = makeNestedTableDoc(Length::abs(ptToEmu(30.0)));
            const auto before = doc::blockHashes(doc, FlowVisibility::Design);
            const auto after = doc::blockHashes(doc2, FlowVisibility::Design);
            expectTrue(before.size() == after.size() && before[0] == after[0] &&
                           before[1] == after[1] && before[4] == after[4] && before[5] == after[5],
                       "改内层列宽：表外的两块与外表格另一格一个都没变");
            expectTrue(before[2] != after[2] && before[3] != after[3],
                       "改内层列宽：内表格两块都变了");
            const doc::Damage dmg = doc::damage(doc, doc2, FlowVisibility::Design);
            const doc::BlockDamage ref = doc::diffBlocks(before, after);
            expectTrue(dmg.range.changed && dmg.range.lo == 2 && dmg.range.hi == 4,
                       "改内层列宽：损伤只到内表格两块（实际 [" + std::to_string(dmg.range.lo) +
                           "," + std::to_string(dmg.range.hi) + ")）");
            expectTrue(dmg.range.lo == ref.lo && dmg.range.hi == ref.hi,
                       "改内层列宽：哈希下降与块哈希比对一致");

            // 改外层列宽：外表格覆盖的块整段算损伤 —— 内表格也在外面那一层里。
            const Doc doc3 = makeNestedTableDoc(inner_col, Length::abs(ptToEmu(70.0)));
            const doc::Damage dmg2 = doc::damage(doc, doc3, FlowVisibility::Design);
            expectTrue(dmg2.range.lo == 1 && dmg2.range.hi == 5,
                       "改外层列宽：损伤是整张外表格（[1,5)，实际 [" +
                           std::to_string(dmg2.range.lo) + "," + std::to_string(dmg2.range.hi) +
                           ")）");

            // 落盘：嵌套结构原样回来。
            const auto ser = doc::serialize(doc);
            Doc back;
            const auto de = ser.ok ? doc::deserialize(ser.text, &back) : doc::DeserializeResult{};
            expectTrue(ser.ok && de.ok && back.lo == doc.lo && back.hi == doc.hi,
                       "嵌套表格往返之后全文哈希相同");
            const doc::Projection pr2 = de.ok ? doc::project(back, sheet) : doc::Projection{};
            expectTrue(pr2.blocks.size() == pr.blocks.size() && !pr2.tables.empty() &&
                           sameTableShape(pr2.tables[0], pr.tables[0]),
                       "读回来再投影：块数与外表格结构不变");
        }
    });

    testutil::runCase("[17] 跨段控件：一对边界落在两块上", [&] {
        {
            const StyleSheet sheet;
            const Doc doc = makeSpanningControlDoc();
            expectTrue((doc::paraTexts(doc) == std::vector<std::u32string>{U"甲乙", U"丙", U"丁"}),
                       "三段：控件里的段落标记切开了它自己的内容");

            const doc::Projection pr = doc::project(doc, sheet);
            expectTrue(pr.ok(), "跨段控件投影没有诊断");
            expectTrue(pr.blocks.size() == 3, "三块");
            expectTrue(pr.blocks.size() == 3 && pr.blocks[0].objects.size() == 1 &&
                           pr.blocks[0].objects[0].kind == InlineObjectKind::ControlStart &&
                           pr.blocks[0].objects[0].cp == 1,
                       "第一块只有开括号（锚在 1 之后）");
            expectTrue(pr.blocks.size() == 3 && pr.blocks[1].objects.size() == 1 &&
                           pr.blocks[1].objects[0].kind == InlineObjectKind::ControlEnd &&
                           pr.blocks[1].objects[0].cp == 1,
                       "第二块只有闭括号（锚在 1 之后）");
            expectTrue(pr.blocks.size() == 3 && pr.blocks[2].objects.empty(),
                       "第三块里没有任何边界");

            expectTrue(pr.controls.size() == 1 && pr.controls[0].block == 0 &&
                           pr.controls[0].cp == 1 && pr.controls[0].end_block == 1 &&
                           pr.controls[0].end_cp == 1,
                       "控件表给出的跨度跨两块：块 0 的 cp 1 到块 1 的 cp 1");
            const doc::Node* cc_node =
                doc::bodyOf(doc) != nullptr ? (*doc::bodyOf(doc))[1].get() : nullptr;
            expectTrue(cc_node != nullptr && cc_node->kind == NodeKind::ContentControl &&
                           pr.controls[0].node.get() == cc_node,
                       "跨度指向的是那个控件节点本身（不是它的某个孩子）");

            // 呈现态：隐藏它，它内部的文字与两个边界一起消失；控件的段落标记也在内部，所以
            // 前两段并成一段。
            const auto hid =
                testedit::setControlHidden(doc, FlowVisibility::Design, cc_node->id, true);
            const doc::Projection disp =
                doc::project(hid.doc, sheet, doc::ViewParams{FlowVisibility::Display});
            expectTrue(disp.blocks.size() == 2 && disp.controls.empty(),
                       "呈现态：隐藏之后两段，控件表为空");
        }
    });

    testutil::runCase("[18] 会话层：撤销栈是一串旧修订，不是一串逆操作", [&] {
        {
            const Doc initial = doc::makeTextDoc({U"第一段", U"第二段"});
            doc::Session s(initial, 6);
            Doc direct = initial;

            // 同一串步骤同时走会话与直接应用：会话多出来的只有"记住旧值"，其余必须一模一样。
            std::mt19937 rng(20261020u);
            int steps = 0;
            int rejected = 0;
            int mismatched = 0;
            Naive naive = Naive::fromParas({U"第一段", U"第二段"});
            std::vector<Doc> timeline{initial};
            for (int i = 0; i < 120; ++i) {
                const std::optional<Step> one = randomStep(rng, naive);
                if (!one.has_value()) continue;
                const doc::EditResult d = doc::applySteps(direct, {*one}, FlowVisibility::Design);
                const doc::Applied a = s.applySteps({*one}, FlowVisibility::Design);
                if (a.ok != d.ok) {
                    ++mismatched;
                    continue;
                }
                if (!a.ok) {
                    ++rejected;
                    if (s.doc().lo != direct.lo || s.doc().hi != direct.hi) ++mismatched;
                    continue;
                }
                direct = d.doc;
                naive.applyStep(*one);
                ++steps;
                if (!sameTree(s.doc().root, direct.root)) ++mismatched;
                timeline.push_back(s.doc());
            }
            expectTrue(mismatched == 0, "同一串步骤走会话与走直接应用，结果逐节点相同（" +
                                            std::to_string(steps) + " 步成功 / " +
                                            std::to_string(rejected) + " 步被拒）");
            expectTrue(steps > 30, "这串编辑真的推进了很多步（" + std::to_string(steps) + "）");

            // 撤销到底：回到起点，且再撤一次返回 false。
            int undone = 0;
            while (s.undo()) ++undone;
            expectTrue(undone == s.limit() || undone == steps,
                       "撤销次数到顶（" + std::to_string(undone) + " 次，上限 " +
                           std::to_string(s.limit()) + "）");
            expectTrue(!s.canUndo() && !s.undo(), "撤到底之后再撤：返回 false");
            bool same_as_start =
                sameTree(s.doc().root, timeline[timeline.size() - 1 - undone].root);
            expectTrue(same_as_start, "撤到底之后落在本会话保留的最早一份修订上");

            // 重做全回去：与直接走到终点的结果相同。
            while (s.redo()) {
            }
            expectTrue(!s.canRedo() && sameTree(s.doc().root, direct.root),
                       "全部重做之后与直接应用的结果逐节点相同");

            // 撤销之后再编辑，重做栈必须清空：留着它意味着一路跳回另一条分支。
            expectTrue(s.undo(), "准备：撤销一步");
            const uint64_t gen_before = s.generation();
            expectTrue(s.applySteps({testedit::textStep(1, U"Z")}, FlowVisibility::Design).ok,
                       "撤销之后再编辑");
            expectTrue(s.redoDepth() == 0 && !s.canRedo(), "编辑之后重做栈清空");
            expectTrue(s.generation() > gen_before, "状态代号推进");

            // 被拒绝/没变化的一步：状态与历史都不动。
            //   这两条另起一个没吃满上限的会话：封顶之后深度怎么变都是同一个数，断言在那里
            //   恒真（注入"空编辑也入栈"的错，它照样绿）。
            doc::Session fresh(initial, 10);
            expectTrue(
                fresh.applySteps({testedit::textStep(1, U"seed")}, FlowVisibility::Design).ok,
                "准备：新会话里先走一步");
            const Doc before_bad = fresh.doc();
            const int depth_before = fresh.undoDepth();

            RemoveParaMark bad;
            bad.at = 1;  // 这个位置是正文，没有段落标记可删
            const doc::Applied refused = fresh.applySteps({Step{bad}}, FlowVisibility::Design);
            expectTrue(!refused.ok && !refused.error.empty(), "位置上没有标记：被拒绝并说明原因");
            expectTrue(fresh.doc().lo == before_bad.lo && fresh.doc().hi == before_bad.hi &&
                           fresh.undoDepth() == depth_before,
                       "被拒绝的一步不占撤销栈，当前修订不动");

            DeleteRange noop;
            noop.begin = 1;
            noop.end = 1;
            const doc::Applied nothing = fresh.applySteps({Step{noop}}, FlowVisibility::Design);
            expectTrue(nothing.ok && !nothing.changed, "空区间删除：成功但没有变化");
            expectTrue(fresh.undoDepth() == depth_before,
                       "没有变化的一步不占撤销栈（深度 " + std::to_string(fresh.undoDepth()) +
                           "，应为 " + std::to_string(depth_before) + "）");

            // 上限：超出时丢最旧的一份，撤销仍然一步步往回走。
            doc::Session small(initial, 3);
            std::vector<Doc> seen{initial};
            for (int i = 0; i < 6; ++i) {
                const std::u32string add(1, static_cast<char32_t>(U'A' + i));
                expectTrue(
                    small.applySteps({testedit::textStep(1, add)}, FlowVisibility::Design).ok,
                    "上限用例：第 " + std::to_string(i + 1) + " 步");
                seen.push_back(small.doc());
            }
            expectTrue(small.undoDepth() == 3,
                       "撤销栈封顶在上限（" + std::to_string(small.undoDepth()) + "）");
            int back = 0;
            while (small.undo()) ++back;
            expectTrue(back == 3 && sameTree(small.doc().root, seen[3].root),
                       "撤到底落在第三份修订上（更早的两份已丢弃，但可以撤销回去）");

            // 上限 0：没有历史，只能前进。
            doc::Session none(initial, 0);
            expectTrue(none.applySteps({testedit::textStep(1, U"x")}, FlowVisibility::Design).ok &&
                           !none.canUndo(),
                       "上限 0：编辑成功但没有历史");
            expectTrue(!none.undo(), "上限 0：撤销返回 false");
        }
    });

    testutil::runCase("[19] 多节：分节分页、跨节编辑、页面设置往返", [&] {
        {
            const StyleSheet sheet;
            // 两节：第一节一段，第二节从新页开始。
            auto buildDoc = [](SectionBreak kind, const Length& left_margin) {
                int id = 3;
                auto run = [&](const std::u32string& text) {
                    return doc::makeNode(id++, NodeKind::TextRun,
                                         doc::RunPayload{cpsOf(text), CharFormat{}, {}}, {});
                };
                auto mark = [&]() {
                    return doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
                };
                SectionSpec second;
                second.break_kind = kind;
                if (left_margin != Length{}) second.margins.left = left_margin;
                const doc::Ref s0 =
                    doc::makeNode(id++, NodeKind::Section, SectionSpec{}, {run(U"第一节"), mark()});
                const doc::Ref s1 =
                    doc::makeNode(id++, NodeKind::Section, second, {run(U"第二节"), mark()});
                const NodeId root_id = id++;
                const doc::Ref root = doc::makeNode(root_id, NodeKind::Document, {}, {s0, s1});
                return doc::adopt(root, id);
            };

            const Doc doc = buildDoc(SectionBreak::NextPage, Length{});
            expectTrue(doc::paraCount(doc) == 2, "两段（每节一段）");

            const doc::Projection pr = doc::project(doc, sheet);
            expectTrue(pr.ok(), "投影没有诊断");
            expectTrue(pr.blocks.size() == 2, "两块");
            expectTrue(pr.blocks.size() == 2 && !pr.blocks[0].page_break_before &&
                           pr.blocks[1].page_break_before,
                       "分节分页落在第二节的第一段上（不是每一段）");

            // 连续分节：不该有段前分页。这一条证明上面那一位确实来自节的记录。
            const Doc cont_doc = buildDoc(SectionBreak::Continuous, Length{});
            const doc::Projection cont_pr = doc::project(cont_doc, sheet);
            expectTrue(cont_pr.blocks.size() == 2 && !cont_pr.blocks[1].page_break_before,
                       "连续分节：没有段前分页");

            // 跨节编辑：流位置跨过节的边界，落点算的是整条流，不看"第几节"。
            // 流位置：第一节首 0、第一节 1 到 3、标记 4、节尾 5、第二节首 6、正文 7。
            const auto typed = testedit::insertTextAt(doc, FlowVisibility::Design, 7, U"X");
            expectTrue(typed.ok && (doc::paraTexts(typed.doc) ==
                                    std::vector<std::u32string>{U"第一节", U"X第二节"}),
                       "字落进了第二节（流位置跨过节的边界）");
            expectTrue(doc::damage(doc, typed.doc, FlowVisibility::Design).range.lo == 1,
                       "损伤定位落在第二块");

            // 页面设置：进内容哈希（改页边距就是改这份文档），但投影不消费它 —— 块哈希不变。
            const Doc moved_doc = buildDoc(SectionBreak::NextPage, Length::abs(ptToEmu(3.0)));
            expectTrue(moved_doc.lo != doc.lo || moved_doc.hi != doc.hi,
                       "改页边距改了全文哈希（页面设置是内容）");
            expectTrue(doc::blockHashes(moved_doc, FlowVisibility::Design) ==
                           doc::blockHashes(doc, FlowVisibility::Design),
                       "块哈希一位不动（页边距不改变块的内容，排版由页度量参数决定）");

            // 落盘：节记录逐字段读回来。
            const auto ser = doc::serialize(moved_doc);
            Doc back;
            const auto de = ser.ok ? doc::deserialize(ser.text, &back) : doc::DeserializeResult{};
            expectTrue(ser.ok && de.ok && back.lo == moved_doc.lo && back.hi == moved_doc.hi,
                       "两节文档往返之后全文哈希相同");
            const auto sec_of = [](const Doc& d, size_t i) -> const doc::Node* {
                return (d.root && d.root->children.size() > i) ? d.root->children[i].get()
                                                               : nullptr;
            };
            const doc::Node* a = sec_of(moved_doc, 1);
            const doc::Node* b = sec_of(back, 1);
            expectTrue(
                a != nullptr && b != nullptr && a->kind == NodeKind::Section &&
                    std::get<SectionSpec>(b->payload).sameAs(std::get<SectionSpec>(a->payload)),
                "第二节的页面设置逐字段读回来（分页行为、页边距）");
        }
    });

    testutil::runCase("[22] 增量投影：没改到的块整块搬，产物与全量逐字段相同", [&] {
        {
            const StyleSheet sheet;
            const Doc base = doc::makeTextDoc({U"甲甲", U"乙乙", U"丙丙", U"丁丁"});
            // 块流由调用方持有：project 就地更新它，所以每次比较都拿"块流 + 身份账"两样。
            std::vector<BlockSpec> b0;
            const doc::Projection p0 = doc::project(base, sheet, {}, &b0);
            const doc::BlockHistory h0{p0.style_version, p0.keys};
            expectTrue(b0.size() == 4 && p0.reused == 0, "基线四块，且没有上一轮可复用");

            // 逐块比：内容、哈希、来源身份三样都要相同。只比内容看不出"块搬对了但身份错位"
            //   —— 那一种的症状是光标落偏一个字，而内容断言全绿。
            auto sameTo = [](const std::vector<BlockSpec>& a, const std::vector<doc::BlockKey>& ka,
                             const std::vector<BlockSpec>& b,
                             const std::vector<doc::BlockKey>& kb) {
                if (a.size() != b.size() || ka.size() != a.size() || kb.size() != b.size())
                    return false;
                for (size_t i = 0; i < a.size(); ++i) {
                    if (!testcmp::sameBlock(a[i], b[i])) return false;
                    if (!(ka[i].hash == kb[i].hash)) return false;
                    if (ka[i].source.first != kb[i].source.first) return false;
                    if (ka[i].source.mark != kb[i].source.mark) return false;
                }
                return true;
            };
            auto firstDiff = [](const std::vector<BlockSpec>& a, const std::vector<BlockSpec>& b) {
                if (a.size() != b.size()) {
                    return std::string("块数 ") + std::to_string(a.size()) + " vs " +
                           std::to_string(b.size());
                }
                for (size_t i = 0; i < a.size(); ++i) {
                    if (testcmp::sameBlock(a[i], b[i])) continue;
                    return "第 " + std::to_string(i) + " 块：" + testcmp::blockDiff(a[i], b[i]);
                }
                return std::string();
            };

            // 改第 2 段一个字符：那一块的哈希变了，其余三块应当整块搬来。
            const auto r = testedit::insertTextAt(base, FlowVisibility::Design, 5, U"X");
            const doc::Damage dmg1 = doc::damage(base, r.doc, FlowVisibility::Design);
            std::vector<BlockSpec> c1 = b0;
            const doc::Projection inc1 = doc::project(r.doc, sheet, {}, &c1, &h0, &dmg1.range);
            std::vector<BlockSpec> b1;
            const doc::Projection p1 = doc::project(r.doc, sheet, {}, &b1);
            const doc::BlockHistory h1{p1.style_version, p1.keys};
            expectTrue(inc1.reused == 3, "改一段之后另外三块整块搬来");
            expectTrue(sameTo(c1, inc1.keys, b1, p1.keys),
                       "增量产物与全量逐字段相同（含来源身份）" + firstDiff(c1, b1));

            // 段首插一段：块数变了，而其余各段的身份没变，所以只有新段要算。
            const auto sp = testedit::splitAt(r.doc, FlowVisibility::Design, 1);
            const doc::Damage dmg2 = doc::damage(r.doc, sp.doc, FlowVisibility::Design);
            std::vector<BlockSpec> c2 = b1;
            const doc::Projection inc2 = doc::project(sp.doc, sheet, {}, &c2, &h1, &dmg2.range);
            std::vector<BlockSpec> b2;
            const doc::Projection p2 = doc::project(sp.doc, sheet, {}, &b2);
            const doc::BlockHistory h2{p2.style_version, p2.keys};
            expectTrue(inc2.reused == 3,
                       "段首插一段：原四块里三块整块搬，只有被拆的那一块换了节点号要重算（实际 " +
                           std::to_string(inc2.reused) + "）");
            expectTrue(c2.size() == 5 && b2.size() == 5,
                       "插入之后是五块：增量与全量同数，块数变化没有让后缀整体重算");
            expectTrue(sameTo(c2, inc2.keys, b2, p2.keys),
                       "块数变化之后增量仍与全量逐字段相同" + firstDiff(c2, b2));

            // 段中分段：一个 run 被拆成两半 + 一枚新标记。坐标最容易错的分支 ——
            //   段首分段只插标记、不拆 run，测不到它。
            for (int cut = 1; cut <= 2; ++cut) {
                const auto sm = testedit::splitAt(base, FlowVisibility::Design, 1 + cut);
                if (!sm.ok) continue;
                const doc::Damage dm = doc::damage(base, sm.doc, FlowVisibility::Design);
                std::vector<BlockSpec> cm = b0;
                const doc::Projection incm = doc::project(sm.doc, sheet, {}, &cm, &h0, &dm.range);
                std::vector<BlockSpec> bm;
                const doc::Projection pm = doc::project(sm.doc, sheet, {}, &bm);
                const std::string tag = "段中分段(第 0 段第 " + std::to_string(cut) + " 位)";
                expectTrue(cm.size() == bm.size(), tag + "：块数相同（增量 " +
                                                       std::to_string(cm.size()) + " / 全量 " +
                                                       std::to_string(bm.size()) + "）");
                expectTrue(sameTo(cm, incm.keys, bm, pm.keys),
                           tag + "：增量与全量逐字段相同 " + firstDiff(cm, bm));
            }

            // 反向一半：删掉一段。被删的那一块不能"复活"，其余照旧复用。
            const auto mg = testedit::removeMarkAt(sp.doc, FlowVisibility::Design, 1);
            const doc::Damage dmg3 = doc::damage(sp.doc, mg.doc, FlowVisibility::Design);
            std::vector<BlockSpec> c3 = b2;
            const doc::Projection inc3 = doc::project(mg.doc, sheet, {}, &c3, &h2, &dmg3.range);
            std::vector<BlockSpec> b3;
            const doc::Projection p3 = doc::project(mg.doc, sheet, {}, &b3);
            expectTrue(sameTo(c3, inc3.keys, b3, p3.keys),
                       "合并两段之后增量与全量相同" + firstDiff(c3, b3));

            // 样式表版本变了：块哈希一模一样（哈希只算作者内容），格式却要重新解析。
            //   版本不判就是"改了样式但屏幕上没变"，而任何内容判据都是绿的。
            //   这里改文档默认格式：每一段的产物都会变，而一个码点都没动。
            StyleSheet styled = sheet;
            ParaFormatPatch dp;
            dp.space_after = Length::abs(ptToEmu(12.0));
            CharFormat dr;
            dr.bold = true;
            styled.setDocDefaults(dp, dr);
            // 上一轮取 base 的块流、损伤取 base→r.doc：三者自洽，于是"只有样式版本变了"
            //   成为唯一变量 —— 不复用必须是版本判断的结果，而不是别的原因让它退回全量。
            std::vector<BlockSpec> c4 = b0;
            const doc::Projection inc4 = doc::project(r.doc, styled, {}, &c4, &h0, &dmg1.range);
            std::vector<BlockSpec> b4;
            const doc::Projection p4 = doc::project(r.doc, styled, {}, &b4);
            expectTrue(inc4.reused == 0, "样式表版本变了：一块都不复用（否则搬来的是旧格式）");
            expectTrue(sameTo(c4, inc4.keys, b4, p4.keys),
                       "样式表版本变了之后产物仍与全量相同" + firstDiff(c4, b4));
            expectTrue(!testcmp::sameBlock(b4[0], b1[0]),
                       "这条判据的前提成立：换默认格式确实改变了产物");

            // 增量必须真的省。同一份文档、同一次测量里比"全量"与"增量"，比值不受机器快慢影响。
            {
                std::vector<std::u32string> many(2000,
                                                 U"一段用于测量的文字，内容长度与真实文书接近。");
                const Doc big = doc::makeTextDoc(many);
                const auto big_edit =
                    testedit::insertTextAt(big, FlowVisibility::Design, 1 + 1000 * 23 + 3, U"X");
                std::vector<BlockSpec> big_blocks;
                const doc::Projection big_full = doc::project(big, sheet, {}, &big_blocks);
                const doc::BlockHistory big_hist{big_full.style_version, big_full.keys};
                const doc::Damage dmg_big = doc::damage(big, big_edit.doc, FlowVisibility::Design);
                const auto t0 = std::chrono::steady_clock::now();
                std::vector<BlockSpec> a_blocks;
                const doc::Projection a = doc::project(big_edit.doc, sheet, {}, &a_blocks);
                const auto t1 = std::chrono::steady_clock::now();
                std::vector<BlockSpec> cb = big_blocks;
                const doc::Projection b =
                    doc::project(big_edit.doc, sheet, {}, &cb, &big_hist, &dmg_big.range);
                const auto t2 = std::chrono::steady_clock::now();
                const double full_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                const double incr_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
                std::printf("      2000 段：全量 %.3f ms / 增量 %.3f ms（复用 %d 块）\n", full_ms,
                            incr_ms, b.reused);
                expectTrue(b.reused == 1999, "2000 段改一段：其余 1999 块整块搬");
                expectTrue(sameTo(cb, b.keys, a_blocks, a.keys), "2000 段：增量与全量逐字段相同");
                // 耗时只记录、不断言：机器有负载时同一份代码会从 0.5 翻到 0.9 ms（2026-10-20
                //   实测两次翻红），阈值判据在"省了多少"上没有判别力。省没省由结构量钉住：
                //   复用 1999 块、只有 1 块落在损伤区间里 —— 与机器快慢无关。
                expectTrue(dmg_big.range.count() == 1, "2000 段改一段：损伤区间只覆盖 1 块（实测 " +
                                                           std::to_string(dmg_big.range.count()) +
                                                           " 块）");
            }

            // 按区间搬块的前提：damage 的坐标必须与投影的块号同一套。它对不上时，按区间搬
            //   会把块搬到错位置 —— 症状是"画面停在旧内容上"，而内容断言全绿。
            //   两半：分母（after_blocks）与不漏报（区间包含逐段比哈希得到的损伤）。
            {
                auto ledgerOf = [&](const Doc& d) {
                    return doc::blockHashes(d, FlowVisibility::Design);
                };
                auto checkShape = [&](const Doc& start, const char* label) {
                    Doc cur = start;
                    int bad_count = 0;
                    int bad_cover = 0;
                    for (int k = 0; k < 12; ++k) {
                        const Doc before = cur;
                        switch (k % 4) {
                            case 0: {
                                const auto r2 =
                                    testedit::insertTextAt(cur, FlowVisibility::Design, 1, U"Z");
                                if (r2.ok) cur = r2.doc;
                                break;
                            }
                            case 1: {
                                const auto r2 = testedit::splitAt(cur, FlowVisibility::Design, 1);
                                if (r2.ok) cur = r2.doc;
                                break;
                            }
                            case 2: {
                                const FlowPos at =
                                    testedit::firstTextFlow(cur, FlowVisibility::Design);
                                if (at < 0) break;
                                const auto r2 =
                                    testedit::eraseAt(cur, FlowVisibility::Design, at, at + 1);
                                if (r2.ok) cur = r2.doc;
                                break;
                            }
                            default: {
                                const std::vector<FlowPos> marks =
                                    testedit::markFlows(cur, FlowVisibility::Design);
                                if (marks.empty()) break;
                                const auto r2 = testedit::removeMarkAt(cur, FlowVisibility::Design,
                                                                       marks.front());
                                if (r2.ok) cur = r2.doc;
                                break;
                            }
                        }
                        const doc::Damage d = doc::damage(before, cur, FlowVisibility::Design);
                        std::vector<BlockSpec> tmp;
                        doc::project(cur, sheet, {}, &tmp);
                        if (d.range.after_blocks != static_cast<int>(tmp.size())) ++bad_count;
                        const doc::BlockDamage h = doc::diffBlocks(ledgerOf(before), ledgerOf(cur));
                        const bool covered = h.empty() ? !d.range.changed
                                                       : (d.range.changed && d.range.lo <= h.lo &&
                                                          d.range.hi >= h.hi);
                        if (!covered) ++bad_cover;
                    }
                    expectTrue(bad_count == 0,
                               std::string(label) + "：damage 的块数与投影逐例相等");
                    expectTrue(bad_cover == 0, std::string(label) + "：damage 的区间不漏报");
                };
                checkShape(doc::makeTextDoc({U"甲甲", U"乙乙", U"丙丙", U"丁丁", U"戊戊"}),
                           "五段文本");
                checkShape(doc::makeTextDoc({U"单段"}), "单段");
                checkShape(doc::makeTextDoc({}), "空文档");
                // 末尾没有结束标记：投影会给它补一块，而 paras 不计 —— 坐标最容易差 1 的形状。
                {
                    const doc::Ref section = doc::makeNode(
                        2, NodeKind::Section, SectionSpec{},
                        {doc::makeNode(
                            3, NodeKind::TextRun,
                            doc::RunPayload{utf8ToCodepoints("没有结束标记"), CharFormat{}, {}},
                            {})});
                    const Doc open_doc =
                        doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 4);
                    std::vector<BlockSpec> ob;
                    doc::project(open_doc, sheet, {}, &ob);
                    expectTrue(ob.size() == 1, "末尾开放：投影补出最后那一块（paras 不计它）");
                    checkShape(open_doc, "末尾开放");
                }
                {
                    const Doc tbl_doc =
                        makeTableDoc(Length::abs(ptToEmu(30.0)), Length::abs(ptToEmu(20.0)));
                    checkShape(tbl_doc, "表格文书");
                }
            }
        }
    });

    testutil::runCase("[23] 可见性：步骤坐标与损伤块数按同一个口径", [&] {
        {
            // 隐藏控件把呈现态的流位整体前移。下面这串文书两种口径分别是：
            //   呈现态 0 节首 | 1 A | 2 A | 3 B | 4 B | 5 段落标记
            //   设计态 0 节首 | 1 A | 2 A | 3 控件起 | 4 X | 5 X | 6 控件止 | 7 B | 8 B | 9 标记
            // 同一个整数 4 在两种口径下是两个落点：呈现态是"两个 B 之间"，设计态是隐藏控件里面。
            Doc d = doc::makeTextDoc({U"AABB"});
            NodeId cc = kInvalidNodeId;
            doc::EditResult r =
                testedit::insertControlAt(d, FlowVisibility::Design, 3, ControlSpec{}, U"XX", &cc);
            expectTrue(r.ok, "可见性：控件插入成功");
            d = r.doc;
            r = testedit::setControlHidden(d, FlowVisibility::Design, cc, true);
            expectTrue(r.ok, "可见性：控件隐藏成功");
            d = r.doc;

            const doc::FlowIndex dis(d, FlowVisibility::Display);
            const doc::FlowIndex des(d, FlowVisibility::Design);
            expectTrue(dis.size() == 7 && des.size() == 11,
                       "两种可见性的流位数不同（呈现态 7、设计态 11）");

            Step st = InsertText{};
            std::get<InsertText>(st).at = 4;  // 呈现态：两个 B 之间
            std::get<InsertText>(st).cps = {static_cast<uint32_t>(U'Z')};
            const doc::EditResult shown = doc::applySteps(d, {st}, FlowVisibility::Display);
            expectTrue(shown.ok && doc::paraTexts(shown.doc)[0] == U"AAXXBZB",
                       "★ 呈现态位置 4 落在 BB 里（不是落进隐藏控件）");
            // 反向：同一个整数按设计态读，落点就变成隐藏控件内部 —— 字会"打进去但看不见"。
            //   这一条钉的是"口径必须随坐标一起传"，不是"某个实现细节"。
            const doc::EditResult lost = doc::applySteps(d, {st}, FlowVisibility::Design);
            const std::string lost_text =
                lost.ok ? dump({doc::paraTexts(lost.doc)[0]}) : ("拒:" + lost.error);
            expectTrue(
                lost.ok && doc::paraTexts(lost.doc)[0] == U"AAZXXBB",
                "反向：同一个整数按设计态读落进隐藏控件的内容起点（实际 " + lost_text + "）");
        }
        {
            // 损伤的块数：隐藏控件里含段落标记时，呈现态只有一块，设计态有两块。
            Doc d = doc::makeTextDoc({U"AABB"});
            NodeId cc = kInvalidNodeId;
            d = testedit::insertControlAt(d, FlowVisibility::Design, 3, ControlSpec{}, U"XXYY", &cc)
                    .doc;
            // 流位置：节首 0、AA 1 到 2、控件起 3、XX 4 到 5、YY 6 到 7、控件止 8、标记 9。
            d = testedit::splitAt(d, FlowVisibility::Design, 6).doc;  // 段落标记落进控件内部
            d = testedit::setControlHidden(d, FlowVisibility::Design, cc, true).doc;

            const StyleSheet sheet;
            std::vector<BlockSpec> vis;
            std::vector<BlockSpec> des;
            doc::project(d, sheet, doc::ViewParams{FlowVisibility::Display}, &vis);
            doc::project(d, sheet, doc::ViewParams{FlowVisibility::Design}, &des);
            expectTrue(vis.size() == 1 && des.size() == 2,
                       "隐藏控件里的段落标记：呈现态 1 块、设计态 2 块");

            const Doc d1 = testedit::insertTextAt(d, FlowVisibility::Design, 1, U"Z").doc;
            const doc::Damage dm = doc::damage(d, d1, FlowVisibility::Display);
            expectTrue(dm.range.after_blocks == static_cast<int>(vis.size()),
                       "★ 呈现态的 damage.after_blocks 等于呈现态的块数");
            const doc::Damage dm_des = doc::damage(d, d1, FlowVisibility::Design);
            expectTrue(dm_des.range.after_blocks == static_cast<int>(des.size()),
                       "反向：设计态的 damage 仍按设计态数块");

            // 端到端：按这个损伤区间增量投影，块数必须与全量相同。
            //   after_blocks 报大了会把 shift 算成 +1，旧区间右端变 0 ⇒ 一块不删再插一块。
            std::vector<BlockSpec> live;
            doc::BlockHistory hist;
            {
                const doc::Projection p0 =
                    doc::project(d, sheet, doc::ViewParams{FlowVisibility::Display}, &live);
                hist.keys = p0.keys;
                hist.style_version = p0.style_version;
            }
            const doc::Projection p1 = doc::project(
                d1, sheet, doc::ViewParams{FlowVisibility::Display}, &live, &hist, &dm.range);
            expectTrue(live.size() == vis.size(), "★ 增量投影之后的块数与全量相同（不然块被搬重）");
            expectTrue(p1.reused + (dm.range.hi - dm.range.lo) >= 1, "增量真的发生了");
        }

        {
            // 可见性切换：隐藏/显示一个含段落标记的控件，损伤的块数要跟着换口径。
            //   这一对最容易错在"按设计态数了呈现态的块"—— 隐藏时多报一块，按区间搬块就会
            //   把后面那块往前挪错位。
            Doc d = doc::makeTextDoc({U"AABB"});
            NodeId cc = kInvalidNodeId;
            d = testedit::insertControlAt(d, FlowVisibility::Design, 3, ControlSpec{}, U"XXYY", &cc)
                    .doc;
            d = testedit::splitAt(d, FlowVisibility::Design, 6).doc;
            const Doc shown = d;
            const Doc hidden =
                testedit::setControlHidden(shown, FlowVisibility::Design, cc, true).doc;

            const StyleSheet sheet;
            std::vector<BlockSpec> b_shown;
            std::vector<BlockSpec> b_hidden;
            doc::project(shown, sheet, doc::ViewParams{FlowVisibility::Display}, &b_shown);
            doc::project(hidden, sheet, doc::ViewParams{FlowVisibility::Display}, &b_hidden);
            expectTrue(b_shown.size() == 2 && b_hidden.size() == 1, "隐藏前后：呈现态 2 块 → 1 块");

            const doc::Damage to_hide = doc::damage(shown, hidden, FlowVisibility::Display);
            expectTrue(to_hide.range.after_blocks == static_cast<int>(b_hidden.size()),
                       "隐藏：after_blocks 跟着呈现态少一块（实测 " +
                           std::to_string(to_hide.range.after_blocks) + "）");
            const doc::Damage to_show = doc::damage(hidden, shown, FlowVisibility::Display);
            expectTrue(to_show.range.after_blocks == static_cast<int>(b_shown.size()),
                       "显示：after_blocks 跟着呈现态多一块（实测 " +
                           std::to_string(to_show.range.after_blocks) + "）");
        }
    });

    testutil::runCase("[24] 流索引的占用只随活节点数走，不随节点号水位走", [&] {
        {
            // 节点号是递增水位：新建节点才分配新号，旧号不回收。按节点号开数组的索引会让
            //   占用随会话长度增长，而活节点数并不增长 —— 长会话里它是一条只变差的曲线。
            //   分段再合并：每轮都新建一个段落标记节点，水位只涨不落，段数回到原样。
            std::vector<std::u32string> paras(20, U"段内容长度固定的占位文字。");
            Doc d = doc::makeTextDoc(paras);
            const NodeId id_before = d.next_id;
            const doc::FlowIndex base(d, FlowVisibility::Display);

            int rounds = 0;
            for (int i = 0; i < 3000; ++i) {
                // 每段 13 个字加一枚标记：第 p 段第 6 个字的流位置是 1 + 14p + 6。
                const FlowPos at = 1 + static_cast<FlowPos>(i % 19) * 14 + 6;
                const doc::EditResult s = testedit::splitAt(d, FlowVisibility::Display, at);
                if (!s.ok) break;
                const doc::EditResult m =
                    testedit::removeMarkAt(s.doc, FlowVisibility::Display, at);
                if (!m.ok) break;
                d = m.doc;
                ++rounds;
            }
            const doc::FlowIndex grown(d, FlowVisibility::Display);

            // 前提：水位确实涨了、编辑确实发生了。没有这两条，下面的判据在"什么都没做"时恒真。
            expectTrue(rounds == 3000,
                       "前提：三千轮分段+合并都成功（实际 " + std::to_string(rounds) + " 轮）");
            expectTrue(d.next_id >= id_before + 3000, "前提：水位被推高了（" +
                                                          std::to_string(id_before) + " → " +
                                                          std::to_string(d.next_id) + "）");
            expectTrue(static_cast<int>(paras.size()) == static_cast<int>(doc::paraTexts(d).size()),
                       "前提：段数回到原样");

            // 主判据折成"每活节点字节数"：水位涨、节点数涨、两者一起涨，三种情形只有一个数
            //   能把它们分开。上界按"四个数组 + 哈希表容量不超过两倍"给。
            const double per_node =
                static_cast<double>(grown.allocatedBytes()) / std::max(1, grown.nodeCount());
            expectTrue(per_node <= 96.0, "★ 每个活节点的索引开销 ≤ 96 字节（实测 " +
                                             std::to_string(static_cast<long long>(per_node)) +
                                             "，水位 " + std::to_string(d.next_id) + "）");
            expectTrue(grown.allocatedBytes() < static_cast<std::size_t>(d.next_id) * 8,
                       "★ 索引占用与节点号水位脱钩（" +
                           std::to_string(static_cast<unsigned long long>(grown.allocatedBytes())) +
                           " 字节，水位 " + std::to_string(d.next_id) + "）");

            // 反向一半：占用确实随活节点数变，否则上面两条可以靠"恒返回一个小值"通过。
            std::vector<std::u32string> many(400, U"段");
            const Doc big = doc::makeTextDoc(many);
            const std::size_t big_bytes =
                doc::FlowIndex(big, FlowVisibility::Display).allocatedBytes();
            expectTrue(big_bytes > base.allocatedBytes() * 4,
                       "反向：四百段文档的索引明显更大（" +
                           std::to_string(static_cast<unsigned long long>(big_bytes)) + " 字节）");
        }
    });

    testutil::runCase("[25] 剪贴板片段：取、写、读、插回", [&] {
        {
            // 取整篇：控件不能被摊平成文字，否则"复制一段带控件的文字"粘回来控件就没了。
            const Doc a = makeSpanningControlDoc();
            const doc::FlowIndex idx(a, FlowVisibility::Design);
            const doc::ClipCapture cap =
                doc::captureRange(a, FlowVisibility::Design, 0, idx.size());
            expectTrue(cap.ok, "取整篇成功（" + cap.error + "）");
            bool has_control = false;
            for (const NodeSpec& s : cap.nodes) {
                if (s.kind == NodeKind::ContentControl) has_control = true;
            }
            expectTrue(has_control, "★ 片段里保留着控件节点（不是被摊平成文字）");
            expectTrue(cap.lo == 0 && cap.hi == idx.size(), "整篇的取用区间就是整条流");

            // 段落标记折成换行：控件内部的段落标记也要出现在纯文本投影里。
            //   每段一枚段落标记，所以每段之后都有一个换行（含最后一段）。
            const std::vector<std::u32string> src_paras = doc::paraTexts(a);
            std::vector<uint32_t> joined;
            for (size_t i = 0; i < src_paras.size(); ++i) {
                const std::vector<uint32_t> cps(src_paras[i].begin(), src_paras[i].end());
                joined.insert(joined.end(), cps.begin(), cps.end());
                joined.push_back(U'\n');
            }
            expectTrue(utf8ToCodepoints(cap.text) == joined,
                       "★ 纯文本投影等于逐段文本以换行结尾相连（实测 " +
                           std::to_string(utf8ToCodepoints(cap.text).size()) + " 个码点，期望 " +
                           std::to_string(joined.size()) + "）");

            const doc::ClipWriteResult w1 = doc::writeFragment(cap.nodes);
            const doc::ClipWriteResult w2 = doc::writeFragment(cap.nodes);
            expectTrue(w1.ok, "片段写得出来（" + w1.error + "）");
            expectTrue(w1.text == w2.text, "同一份内容写两遍，字节完全相同");
            const doc::ClipReadResult r = doc::readFragment(w1.text);
            expectTrue(r.ok, "读得回来（" + r.error + "）");
            const doc::ClipWriteResult w3 = doc::writeFragment(r.nodes);
            expectTrue(w3.ok && w3.text == w1.text, "★ 读回来再写一遍，字节完全相同（往返闭合）");

            // 插进另一份空文档：整份内容原样过去 —— 这是"跨实例复制"的最小形状。
            Doc empty = doc::makeTextDoc({});
            std::vector<Step> steps;
            FlowPos cur = 0;
            for (const NodeSpec& s : r.nodes) {
                InsertNode in;
                in.at_flow = cur;
                in.subtree = s;
                steps.push_back(Step{in});
                cur += static_cast<FlowPos>(s.span());
            }
            const doc::EditResult pasted = doc::applySteps(empty, steps, FlowVisibility::Design);
            expectTrue(pasted.ok, "★ 片段插进空文档成功（" + pasted.error + "）");
            expectTrue(doc::paraCount(pasted.doc) == doc::paraCount(a),
                       "粘出来的段数与来源相同（" + std::to_string(doc::paraCount(pasted.doc)) +
                           " vs " + std::to_string(doc::paraCount(a)) + "）");
            expectTrue(sameText(doc::paraTexts(pasted.doc), src_paras),
                       "粘出来的逐段文本与来源相同");
            const doc::Projection proj = doc::project(pasted.doc, StyleSheet{}, {});
            expectTrue(proj.controls.size() == 1,
                       "粘出来的文档里控件还在（" + std::to_string(proj.controls.size()) + " 个）");

            // 取半段文字：文本按码点截断，标记随节点带走。
            //   流位置 0 是节的开边界，所以 [1, 3) 盖住的是头两个码点。
            const Doc plain = doc::makeTextDoc({U"甲乙丙丁"});
            const doc::ClipCapture part = doc::captureRange(plain, FlowVisibility::Design, 1, 3);
            expectTrue(part.ok, "取中间两个字（" + part.error + "）");
            expectTrue(part.nodes.size() == 1 && part.nodes[0].kind == NodeKind::TextRun,
                       "半段文字取出来是一个文本节点（实际 " + std::to_string(part.nodes.size()) +
                           " 个）");
            expectTrue(part.nodes[0].text.size() == 2,
                       "截断到两个码点（实测 " + std::to_string(part.nodes[0].text.size()) + "）");
            expectTrue(part.text == "甲乙", "截出来的正是那两个码点（实测 " + part.text + "）");

            // 空区间与越界：不产出一个"看起来成功"的空片段。
            const doc::ClipCapture none = doc::captureRange(a, FlowVisibility::Design, 2, 2);
            expectTrue(!none.ok && !none.error.empty(),
                       "空区间被拒并给出原因（" + none.error + "）");

            // 表格整块：端点落在表内时向外扩到整张表的两端。
            const Doc tbl = makeTableDoc(Length::abs(ptToEmu(30.0)), Length::abs(ptToEmu(20.0)));
            const doc::FlowIndex ti(tbl, FlowVisibility::Design);
            int tf = 0;
            int te = 0;
            NodeId table_id = kInvalidNodeId;
            for (const doc::Ref& c : tbl.root->children.front()->children) {
                if (c->kind != NodeKind::Table) continue;
                table_id = c->id;
                ti.intervalOf(c->id, &tf, &te);
            }
            expectTrue(table_id != kInvalidNodeId && te > tf + 2, "前提：表格在流里有区间");
            // 从表格内部一格开始取：取用区间必须扩到整张表。
            const doc::ClipCapture half =
                doc::captureRange(tbl, FlowVisibility::Design, tf + 3, te - 1);
            expectTrue(half.ok, "从表格内部取一段（" + half.error + "）");
            expectTrue(half.lo <= tf && half.hi >= te,
                       "★ 取用区间扩到整张表（" + std::to_string(half.lo) + ".." +
                           std::to_string(half.hi) + "，表 " + std::to_string(tf) + ".." +
                           std::to_string(te) + "）");
            bool has_table = false;
            for (const NodeSpec& s : half.nodes) {
                if (s.kind == NodeKind::Table) has_table = true;
            }
            expectTrue(has_table, "扩出来的片段里有整张表");
            expectTrue(!half.text.empty(), "表格的纯文本投影非空（有字）");
        }
    });

    testutil::runCase("[26] 排版支持边界：按节页度量与页眉页脚显式拒绝", [&] {
        {
            std::string why;
            expectTrue(doc::checkSupportedLayout(doc::makeTextDoc({U"甲乙"}), &why),
                       "纯正文文档可排版");

            // 纸张的默认宽高与引擎默认页度量必须是同一张 A4。两处各写一份数字时差 5 个 EMU
            //   （0.0004 磅），那种差看不出来，只会在某一行刚好压线时分页多出一行。
            //   反向：把默认宽高改回零或改回 210mm 口径，这条即红。
            const Paper a4{};
            const PageMetrics def = PageMetrics::A4();
            expectTrue(a4.width == Length::abs(ptToEmu(def.width_pt)) &&
                           a4.height == Length::abs(ptToEmu(def.height_pt)),
                       "纸张默认宽高与 PageMetrics 默认同源（" + std::to_string(a4.width.abs_emu) +
                           " / " + std::to_string(a4.height.abs_emu) + "）");

            // 规格名不进文档：纸张段只写宽高与方向；旧记录里带 name 键也不读。
            //   反向：把写入端的 name 段恢复，「落盘里没有规格名」即红；把默认宽高改回零，
            //   「全默认的节不写纸张段」与上面那条同源判据一起红。
            {
                const doc::SerializeResult plain = doc::serialize(doc::makeTextDoc({U"甲"}));
                expectTrue(plain.ok, plain.ok ? "默认文档序列化成功" : plain.error);
                expectTrue(plain.ok && plain.text.find("\"paper\"") == std::string::npos,
                           "全默认的节不写纸张段");

                // A3 的宽高在 C++ 侧没有任何规格名，只能按长度给 —— 这条用例本身就是
                //   「规格名不进文档」的正面证据。
                SectionSpec a3;
                a3.paper.width = Length::abs(ptToEmu(841.89));
                a3.paper.height = Length::abs(ptToEmu(1190.551));
                const doc::Ref sec = doc::makeNode(
                    2, NodeKind::Section, a3,
                    {doc::makeNode(3, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
                const doc::Doc src = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {sec}), 4);
                const doc::SerializeResult saved = doc::serialize(src);
                expectTrue(saved.ok, saved.ok ? "A3 文档序列化成功" : saved.error);
                expectTrue(saved.ok && saved.text.find("\"name\"") == std::string::npos,
                           "落盘里没有纸张规格名");

                doc::Doc back;
                const doc::DeserializeResult loaded = doc::deserialize(saved.text, &back);
                expectTrue(loaded.ok, loaded.ok ? "A3 文档读得回来" : loaded.error);
                const SectionSpec* got = nullptr;
                if (back.root) {
                    for (const doc::Ref& c : back.root->children) {
                        if (c && c->kind == NodeKind::Section) {
                            got = std::get_if<SectionSpec>(&c->payload);
                            break;
                        }
                    }
                }
                expectTrue(got != nullptr && got->paper == a3.paper, "宽高按磅往返逐值相同");
            }

            SectionSpec spec;
            spec.headers[0].root = 9;  // 有页眉内容
            const doc::Ref header_sec =
                doc::makeNode(2, NodeKind::Section, spec,
                              {doc::makeNode(3, NodeKind::TextRun,
                                             doc::RunPayload{cpsOf(U"页眉"), CharFormat{}, {}}, {}),
                               doc::makeNode(4, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const Doc header_doc =
                doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {header_sec}), 10);
            why.clear();
            expectTrue(!doc::checkSupportedLayout(header_doc, &why) && !why.empty(),
                       "有页眉内容时拒绝（" + why + "）");

            SectionSpec margins;
            margins.margins.left = Length::abs(ptToEmu(72.0));
            const doc::Ref margin_sec =
                doc::makeNode(2, NodeKind::Section, margins,
                              {doc::makeNode(4, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const Doc margin_doc =
                doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {margin_sec}), 5);
            // 整篇一份页度量是支持的：装载时把这一份采用成引擎页度量（见 adoptPageFromDocument），
            //   所以单节写非默认页边距不再拒绝。
            why.clear();
            expectTrue(doc::checkSupportedLayout(margin_doc, &why),
                       "单节写了页边距仍然可排版（" + why + "）");

            // 多节各写各的才拒绝 —— 那是按节排版，不在支持范围里。
            SectionSpec other_margins;
            other_margins.margins.left = Length::abs(ptToEmu(36.0));
            const doc::Ref sec_a =
                doc::makeNode(6, NodeKind::Section, margins,
                              {doc::makeNode(7, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const doc::Ref sec_b =
                doc::makeNode(8, NodeKind::Section, other_margins,
                              {doc::makeNode(9, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const Doc two_papers =
                doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {sec_a, sec_b}), 10);
            why.clear();
            expectTrue(!doc::checkSupportedLayout(two_papers, &why) && !why.empty(),
                       "多节页边距不同时拒绝（" + why + "）");

            why.clear();
            expectTrue(doc::checkSupportedLayout(makeAtomDoc(""), &why),
                       "含域的文档可排版（" + why + "）");
        }
    });

    testutil::runCase("[27] 样式表随文档往返", [&] {
        {
            StyleSheet sheet;
            ParaFormatPatch defaults_para;
            defaults_para.space_after = Length::abs(ptToEmu(6.0));
            CharFormat defaults_run;
            defaults_run.size = Length::abs(ptToEmu(12.0));
            sheet.setDocDefaults(defaults_para, defaults_run);

            StyleDef body;
            body.name = "正文";
            body.kind = StyleKind::Paragraph;
            body.para.space_before = Length::abs(ptToEmu(3.0));
            body.run.bold = true;
            sheet.add(body);

            StyleDef emphasis;
            emphasis.name = "强调";
            emphasis.kind = StyleKind::Character;
            emphasis.based_on = "正文";
            emphasis.run.italic = true;
            sheet.add(emphasis);

            const Doc doc = doc::makeTextDoc({U"甲乙"});
            const doc::SerializeResult saved = doc::serialize(doc, sheet);
            expectTrue(saved.ok, "样式表与文档一起写出（" + saved.error + "）");

            Doc loaded;
            StyleSheet loaded_sheet;
            const doc::DeserializeResult read =
                doc::deserialize(saved.text, &loaded, &loaded_sheet);
            expectTrue(read.ok && read.has_styles, "读回样式表（" + read.error + "）");
            expectTrue(loaded_sheet.docDefaultsRun().size.has_value() &&
                           *loaded_sheet.docDefaultsRun().size == Length::abs(ptToEmu(12.0)),
                       "文档默认字符格式读回");
            const StyleDef* got_body = loaded_sheet.find(StyleKind::Paragraph, "正文");
            expectTrue(got_body != nullptr && got_body->run.bold == std::optional<bool>(true),
                       "段落样式的字符格式读回");
            const StyleDef* got_emphasis = loaded_sheet.find(StyleKind::Character, "强调");
            expectTrue(got_emphasis != nullptr && got_emphasis->based_on == "正文" &&
                           got_emphasis->run.italic == std::optional<bool>(true),
                       "字符样式的继承与格式读回");
        }
    });

    testutil::runCase("[28] 分块孩子表：只有改动所在的那个块被换掉", [&] {
        {
            std::vector<std::u32string> paras;
            paras.reserve(80);
            for (int i = 0; i < 80; ++i)
                paras.push_back(U"甲" + std::u32string(1, char32_t(U'0' + i % 10)));
            const Doc before = doc::makeTextDoc(paras);
            const doc::Children& before_kids = *doc::bodyOf(before);
            const doc::EditResult edited =
                testedit::insertTextAt(before, FlowVisibility::Design, 1, U"乙");
            expectTrue(edited.ok, "改第一段（" + edited.error + "）");
            const doc::Children& after_kids = *doc::bodyOf(edited.doc);
            expectTrue(before_kids.size() == after_kids.size(), "孩子数不变");
            expectTrue(!before_kids.sharesChunkWith(after_kids, 0), "改动所在块被换掉");
            expectTrue(before_kids.sharesChunkWith(after_kids, 100), "未改动块仍然共享");
        }
    });

    testutil::runCase("[29] 投影文本切片：不复制整段", [&] {
        {
            const Doc doc = doc::makeTextDoc({U"甲乙丙"});
            std::vector<BlockSpec> blocks;
            const doc::Projection pr = doc::project(doc, StyleSheet{}, {}, &blocks);
            expectTrue(pr.ok() && blocks.size() == 1, "投影出一块");
            const doc::Node* run = nullptr;
            for (const doc::Ref& child : *doc::bodyOf(doc)) {
                if (child->kind == NodeKind::TextRun) {
                    run = child.get();
                    break;
                }
            }
            expectTrue(run != nullptr, "找到第一枚文本节点");
            if (run != nullptr) {
                const doc::Text& source = std::get<doc::RunPayload>(run->payload).text;
                expectTrue(blocks[0].cp_text.sharesBufferWith(source),
                           "投影块的文本共享修订里的缓冲区");
                expectTrue(blocks[0].cp_text.data() == source.data(), "码点指针直接指向共享缓冲区");
            }
        }
    });

    testutil::runCase("[30] 记录级 JSON：每个载荷写出去都读得回来", [&] {
        {
            recjson::StringPool pool;
            const RecordContext ctx(pool);

            // 表格四类记录：列定义、网格、表宽与对齐、行开关与行高、格的跨度。
            {
                TableSpec proto;
                proto.columns.resize(2);
                proto.columns[0].field_ref = "patient.name";
                proto.columns[0].title = "姓名";
                proto.columns[0].data_type = "string";
                proto.columns[0].editor_style = "text";
                proto.columns[0].width = Length::abs(ptToEmu(42.0));
                proto.columns[0].align = Align::Center;
                proto.columns[1].title = "备注";
                proto.columns[1].align = Align::End;
                proto.grid_cols = {Length::abs(ptToEmu(60.0)), Length::abs(ptToEmu(90.0))};
                proto.width = Length::abs(ptToEmu(150.0));
                proto.align = Align::End;
                const auto back = recordRoundTrip("表格记录", proto, recjson::tableJson,
                                                  recordReadAtV(recjson::readTable));
                if (back)
                    expectTrue(*back == proto, "表格记录逐字段读回来（列、网格、表宽、对齐）");

                RowSpec row;
                row.can_split_by_page = false;
                row.is_header = true;
                row.page_break_before = true;
                row.height = Length::abs(ptToEmu(28.0));
                row.height_rule = HeightRule::AtLeast;
                const auto row_back = recordRoundTrip("行记录", row, recjson::rowJson,
                                                      recordReadAtV(recjson::readRow));
                if (row_back)
                    expectTrue(*row_back == row, "行记录逐字段读回来（三个开关、行高、规则）");

                CellSpec cell;
                cell.row_span = 2;
                cell.col_span = 3;
                cell.v_align = CellVAlign::Center;
                const auto cell_back = recordRoundTrip("格记录", cell, recjson::cellJson,
                                                       recordReadAtV(recjson::readCell));
                if (cell_back)
                    expectTrue(*cell_back == cell, "格记录逐字段读回来（跨度与垂直对齐）");
            }

            // 原子三类：图片、公式、域。
            {
                ImageSpec img;
                img.resource_id = "img-1";
                img.px_w = 320;
                img.px_h = 200;
                img.dpi = 144;
                img.width = Length::abs(ptToEmu(120.0));
                img.height = Length::abs(ptToEmu(75.0));
                img.anchor = ImageAnchor::Float;
                img.wrap = ImageWrap::Square;
                img.dx_pt = 5.5f;
                img.dy_pt = -3.25f;
                const auto back = recordRoundTrip("图片记录", img, recjson::imageJson,
                                                  recordReadAtV(recjson::readImage));
                if (back) expectTrue(*back == img, "图片记录逐字段读回来（含浮点位移）");

                FormulaSpec formula;
                formula.expr = "\\frac{a}{b}";
                formula.width = Length::abs(ptToEmu(64.0));
                formula.height = Length::abs(ptToEmu(24.0));
                const auto f_back = recordRoundTrip("公式记录", formula, recjson::formulaJson,
                                                    recordReadAtV(recjson::readFormula));
                if (f_back) expectTrue(*f_back == formula, "公式记录逐字段读回来");

                FieldSpec field;
                field.kind = FieldKind::DocProperty;
                field.name = "标题";
                field.cache = "内部资料";
                field.style = "强调";
                field.marks.bold = true;
                field.marks.size = Length::abs(ptToEmu(18.0));
                field.marks.color = Color::rgb(200, 10, 20);
                const auto field_back = recordRoundTrip("域记录", field, recjson::fieldJson,
                                                        recordReadAtV(ctx, recjson::readField));
                if (field_back) {
                    expectTrue(*field_back == field, "域记录逐字段读回来（含缓存值与字符格式）");
                }

                BookmarkSpec bookmark;
                bookmark.name = "sec1";
                const auto bm_back = recordRoundTrip("书签记录", bookmark, recjson::bookmarkJson,
                                                     recordReadAtV(recjson::readBookmark));
                if (bm_back) expectTrue(*bm_back == bookmark, "书签记录逐字段读回来（名字）");
            }

            // 段落覆盖与字符属性的三态：未设置 / 全非默认 / 设成与默认相同的具体值。
            {
                const ParaFormatPatch unset;
                recordRoundTrip("段落覆盖（未设置）", unset, recjson::paraJson,
                                recordReadAtV(ctx, recjson::readPara));

                ParaFormatPatch full;
                full.font_index = 7;
                full.size = Length::abs(ptToEmu(10.5));
                full.wm = WritingMode{InlineAxis::Vertical, BlockFlow::RightToLeft,
                                      TextOrientation::Upright};
                full.line_rule = LineSpacingRule::Exact;
                full.line_240 = 312;
                full.line_exact = Length::abs(ptToEmu(18.0));
                full.space_before = Length::abs(ptToEmu(3.0));
                full.space_after = Length::abs(ptToEmu(6.0));
                full.page_break_before = true;
                full.align = ParaAlign::Right;
                full.language = internLanguage("zh-CN");
                full.color = Color{9, 8, 7, 6};
                full.fallback_font_indices = {2, 5};
                const auto back = recordRoundTrip("段落覆盖（全非默认）", full, recjson::paraJson,
                                                  recordReadAtV(ctx, recjson::readPara));
                if (back) {
                    expectTrue(*back == full,
                               "段落覆盖逐字段读回来（书写模式、行距、语言、回退链）");
                }

                ParaFormatPatch as_default;
                as_default.font_index = 0;
                as_default.line_rule = LineSpacingRule::Auto;
                as_default.line_240 = 240;
                as_default.space_before = Length::abs(0);
                as_default.page_break_before = false;
                as_default.language = internLanguage("");
                as_default.color = Color{0, 0, 0, 0};
                const auto same =
                    recordRoundTrip("段落覆盖（设成默认值）", as_default, recjson::paraJson,
                                    recordReadAtV(ctx, recjson::readPara));
                if (same) {
                    expectTrue(*same == as_default, "设成默认值也算设置过，读回来这一层还在");
                }

                const CharFormat marks_unset;
                recordRoundTrip("字符属性（未设置）", marks_unset, recjson::marksJson,
                                recordReadAtV(ctx, recjson::readMarks));

                CharFormat marks;
                marks.bold = true;
                marks.italic = false;
                marks.underline = UnderlineStyle::Wavy;
                marks.underline_color = Color{1, 2, 3, 255};
                marks.strikeout = true;
                marks.highlight = Color{255, 255, 0, 255};
                marks.vert_align = VertAlign::Superscript;
                marks.font_index = 3;
                marks.size = Length::abs(ptToEmu(12.5));
                marks.color = Color{1, 2, 3, 4};
                marks.letter_spacing = Length::abs(ptToEmu(-1.25));
                marks.link = std::string("https://example.com/a");
                const auto m_back =
                    recordRoundTrip("字符属性（全非默认）", marks, recjson::marksJson,
                                    recordReadAtV(ctx, recjson::readMarks));
                if (m_back) expectTrue(*m_back == marks, "字符属性逐字段读回来");

                CharFormat marks_default;
                marks_default.bold = false;
                marks_default.italic = false;
                marks_default.underline = UnderlineStyle::None;
                marks_default.underline_color = Color{0, 0, 0, 0};
                marks_default.strikeout = false;
                marks_default.highlight = Color{0, 0, 0, 0};
                marks_default.vert_align = VertAlign::Normal;
                marks_default.font_index = 0;
                marks_default.size = Length::abs(0);
                marks_default.color = Color{0, 0, 0, 255};
                marks_default.letter_spacing = Length::abs(0);
                const auto md_back =
                    recordRoundTrip("字符属性（设成默认值）", marks_default, recjson::marksJson,
                                    recordReadAtV(ctx, recjson::readMarks));
                if (md_back) {
                    expectTrue(
                        *md_back == marks_default,
                        "显式默认值（false / normal / none / 自动色 / 零字间距）与假字体号都读得回来");
                }
            }

            // 节记录：纸张、页边距、装订线、分页行为、页码、三组页眉页脚、属性袋与水印。
            {
                SectionSpec sec;
                sec.paper.orient = Orientation::Landscape;
                sec.paper.width = Length::abs(ptToEmu(842.0));
                sec.paper.height = Length::abs(ptToEmu(595.0));
                sec.margins.top = Length::abs(ptToEmu(20.0));
                sec.margins.bottom = Length::abs(ptToEmu(21.0));
                sec.margins.left = Length::abs(ptToEmu(22.0));
                sec.margins.right = Length::abs(ptToEmu(23.0));
                sec.gutter.size = Length::abs(ptToEmu(10.0));
                sec.gutter.side = Gutter::Side::Top;
                sec.mirror_margins = true;
                sec.break_kind = SectionBreak::OddPage;
                sec.valign = VerticalAlign::Center;
                sec.writing_mode = WritingMode{InlineAxis::Vertical, BlockFlow::LeftToRight,
                                               TextOrientation::SidewaysRight};
                sec.numbering.format = PageNumberFormat::RomanUpper;
                sec.numbering.start = 5;
                sec.numbering.restart = true;
                sec.headers[0].root = 11;
                sec.headers[0].distance = Length::abs(ptToEmu(15.0));
                sec.headers[0].linked_to_previous = false;
                sec.headers[2].root = 12;
                sec.footers[1].root = 13;
                sec.footers[1].distance = Length::abs(ptToEmu(18.0));
                sec.extra["w:gutter"] = "对称";
                sec.watermark.enabled = true;
                sec.watermark.text = "内部资料";
                sec.watermark.size_pt = 36.0f;
                sec.watermark.color = Color{1, 2, 3, 4};
                sec.watermark.angle_deg = -30.0f;
                const auto back = recordRoundTrip("节记录", sec, recjson::sectionJson,
                                                  recordReadAtV(recjson::readSection));
                if (back) {
                    expectTrue(back->sameAs(sec),
                               "节记录逐字段读回来（三组页眉页脚、属性袋、水印）");
                }
            }
        }
    });

    testutil::runCase("[31] 内容流：位置只在同一条流里有意义", [&] {
        const Doc d = makeHeaderDoc();
        const doc::StoryId hdr = doc::headerFooterStory(doc::StoryKind::Header, 0, HfVariant::Odd);
        expectTrue(hdr != doc::bodyStory(), "页眉流与正文流不是同一条");
        const NodeId root = doc::storyRoot(d, hdr);
        expectTrue(root != kInvalidNodeId, "第一节奇数页的页眉有根");

        const doc::FlowIndex body_flow(d, FlowVisibility::Design);
        const doc::FlowIndex frag(d, FlowVisibility::Design, root);
        expectTrue(frag.size() == 2, "片段流：一个字加一枚段落标记，容器边界不算");
        int lo = -1;
        int hi = -1;
        expectTrue(!body_flow.intervalOf(root, &lo, &hi), "正文流里查不到片段根");

        // 同一个整数 1，落在两条不同的流上是两个地方 —— 这就是"流位置不跨流比较"的意思。
        std::vector<Step> steps;
        InsertText ins;
        ins.at = 1;
        ins.cps = cpsOf(U"头");
        steps.push_back(ins);

        const doc::EditResult in_header = doc::applySteps(d, steps, FlowVisibility::Design, hdr);
        expectTrue(in_header.ok, "按页眉的流位置插字成功");
        expectTrue(fragText(in_header.doc, root) == U"眉头\n", "字进了页眉片段");
        expectTrue(doc::paraTexts(in_header.doc) == doc::paraTexts(d), "正文一个段都没变");

        const doc::EditResult in_body = doc::applySteps(d, steps, FlowVisibility::Design);
        expectTrue(in_body.ok && doc::paraTexts(in_body.doc).front() == U"头正文",
                   "同一个位置落在正文上改的是正文");

        // 没写过内容的那条流没有根：编辑被拒，而不是落到别处去。
        const doc::StoryId first =
            doc::headerFooterStory(doc::StoryKind::Header, 0, HfVariant::First);
        expectTrue(doc::storyRoot(d, first) == kInvalidNodeId, "首页那组没写过内容");
        expectTrue(!doc::applySteps(d, steps, FlowVisibility::Design, first).ok,
                   "对没有内容的流提交步骤被拒");

        expectTrue(doc::storySlot(doc::bodyStory()) == 0 && doc::storySlot(first) == 1 &&
                       doc::storySlot(hdr) == 2 &&
                       doc::storySlot(
                           doc::headerFooterStory(doc::StoryKind::Footer, 0, HfVariant::Even)) == 6,
                   "七条流的槽位不重叠");
        expectTrue(
            doc::storySlot(doc::headerFooterStory(doc::StoryKind::Header, 1, HfVariant::Odd)) == -1,
            "按节展开之前，非第一节没有槽位");

        // 删光页眉：片段至少要留一枚段落标记，否则这条流的长度是 0、光标没有落点。
        DeleteRange wipe_step;
        wipe_step.begin = 0;
        wipe_step.end = 2;
        const doc::EditResult wiped =
            doc::applySteps(d, std::vector<Step>{wipe_step}, FlowVisibility::Design, hdr);
        expectTrue(wiped.ok, "全选删除页眉的内容");
        const doc::FlowIndex left(wiped.doc, FlowVisibility::Design, root);
        expectTrue(left.size() >= 1, "删光之后片段仍有一段可停");
        expectTrue(fragText(wiped.doc, root) == U"\n", "留下的是一枚空的段落标记");

        // 撤销快照带回流身份：否则撤销一步页眉编辑会拿页眉的编号去摆正文光标。
        doc::Session s(d, 10);
        const doc::Applied ap =
            s.applySteps(steps, FlowVisibility::Design, doc::MergeRun::None, hdr);
        expectTrue(ap.ok && ap.changed, "会话接受页眉流上的提交");
        s.recordSelection(doc::SelectionSnapshot{0, 0, hdr}, doc::SelectionSnapshot{2, 2, hdr},
                          false);
        expectTrue(s.undo(), "撤销一步");
        doc::SelectionSnapshot out;
        expectTrue(s.undoSelection(&out) && out.story == hdr, "撤销快照带回流身份");
    });

    testutil::runCase("[32] 两端对齐：字面量、序列化往返与编译映射", [&] {
        {
            ParaAlign a = ParaAlign::Left;
            expectTrue(paraAlignFromName("justify", &a) && a == ParaAlign::Justify,
                       "字面量 justify 认成两端对齐");
            expectTrue(std::string(paraAlignName(ParaAlign::Justify)) == "justify",
                       "两端对齐写回字面量 justify");

            doc::MarkPayload mark;
            mark.para.align = ParaAlign::Justify;
            const Doc d = doc::adopt(
                doc::makeNode(
                    1, NodeKind::Document, {},
                    {doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                   {doc::makeNode(3, NodeKind::ParagraphMark, mark, {})})}),
                4);
            const auto ser = doc::serialize(d);
            Doc back;
            const auto de = doc::deserialize(ser.text, &back);
            const doc::Node* got = doc::findNode(back, 3);
            bool same = ser.ok && de.ok && got != nullptr;
            if (same) {
                const auto& mp = std::get<doc::MarkPayload>(got->payload);
                same = mp.para.align.has_value() && *mp.para.align == ParaAlign::Justify;
            }
            expectTrue(same, "段落覆盖里的两端对齐随文档序列化往返");

            const StyleSheet sheet;
            const doc::Projection pr = doc::project(d, sheet, {});
            expectTrue(pr.ok() && pr.blocks.size() == 1 && pr.blocks[0].align == LineAlign::Justify,
                       "编译把模型层两端对齐映射为排版层 Justify");
        }
    });

    testutil::runCase("[33] 标题级别：三态往返、标题样式派生与编译映射", [&] {
        {
            // 记录往返：1..6 与显式 0 都算设置过；越界值读取被拒。
            recjson::StringPool pool;
            const RecordContext ctx(pool);
            for (int level : {0, 1, 3, 6}) {
                ParaFormatPatch p;
                p.heading = level;
                const auto back = recordRoundTrip("标题级别", p, recjson::paraJson,
                                                  recordReadAtV(ctx, recjson::readPara));
                if (back) {
                    expectTrue(back->heading.has_value() && *back->heading == level,
                               "标题级别随段落补丁 JSON 往返（含显式 0）");
                }
            }
            recjson::ordered_json over = recjson::ordered_json::object();
            over["v"] = recjson::ordered_json{{"hd", 7}};
            ParaFormatPatch rejected;
            expectTrue(!recjson::readPara(ctx, over, "v", &rejected),
                       "越界的标题级别读取被拒（7 不是合法级别）");
            recjson::ordered_json negative = recjson::ordered_json::object();
            negative["v"] = recjson::ordered_json{{"hd", -1}};
            ParaFormatPatch rejected2;
            expectTrue(!recjson::readPara(ctx, negative, "v", &rejected2), "负的标题级别读取被拒");

            // 样式解析：标题样式字号叠在文档默认值之后、样式链与内联覆盖之前。
            const StyleSheet empty;
            const ParaFormat h0 =
                resolveParagraphFormat(empty, std::string(), ParaFormatPatch{}, nullptr);
            expectTrue(h0.heading == 0 && h0.size == Length::abs(ptToEmu(12.0)),
                       "正文默认 12 磅、级别 0");
            ParaFormatPatch one;
            one.heading = 1;
            const ParaFormat r1 = resolveParagraphFormat(empty, std::string(), one, nullptr);
            expectTrue(r1.heading == 1 && r1.size == Length::abs(ptToEmu(26.0)),
                       "一级标题套用 26 磅标题样式");
            ParaFormatPatch six;
            six.heading = 6;
            const ParaFormat r6 = resolveParagraphFormat(empty, std::string(), six, nullptr);
            expectTrue(r6.heading == 6 && r6.size == Length::abs(ptToEmu(16.0)),
                       "六级标题套用 16 磅标题样式");
            ParaFormatPatch explicit_size;
            explicit_size.heading = 2;
            explicit_size.size = Length::abs(ptToEmu(30.0));
            const ParaFormat rs =
                resolveParagraphFormat(empty, std::string(), explicit_size, nullptr);
            expectTrue(rs.heading == 2 && rs.size == Length::abs(ptToEmu(30.0)),
                       "内联显式字号压过标题样式字号");
            ParaFormatPatch zero;
            zero.heading = 0;
            zero.size = Length::abs(ptToEmu(18.0));
            const ParaFormat rz = resolveParagraphFormat(empty, std::string(), zero, nullptr);
            expectTrue(rz.heading == 0 && rz.size == Length::abs(ptToEmu(18.0)),
                       "取消标题（0）保留显式字号");

            // 段落样式链写明的字号仍压过标题样式。
            StyleSheet sheet;
            StyleDef big;
            big.name = "大标题";
            big.para.size = Length::abs(ptToEmu(40.0));
            sheet.add(big);
            ParaFormatPatch styled;
            styled.heading = 3;
            const ParaFormat rstyled = resolveParagraphFormat(sheet, "大标题", styled, nullptr);
            expectTrue(rstyled.heading == 3 && rstyled.size == Length::abs(ptToEmu(40.0)),
                       "段落样式链的字号压过标题样式");
        }
        {
            // 编译：heading 进 BlockSpec；加粗落成块级字重；显式取消加粗的 run 回到常规。
            const auto mkDoc = [](bool cancel_bold) {
                doc::MarkPayload mark;
                mark.para.heading = 2;
                doc::RunPayload run;
                run.text = cpsOf(U"标题文字");
                if (cancel_bold) run.marks.bold = false;
                const doc::Ref section =
                    doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                  {doc::makeNode(3, NodeKind::TextRun, run, {}),
                                   doc::makeNode(4, NodeKind::ParagraphMark, mark, {})});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 5);
            };
            const StyleSheet sheet;
            const doc::Projection plain = doc::project(mkDoc(false), sheet, {});
            expectTrue(plain.ok() && plain.blocks.size() == 1, "前提：标题文档投影成一段");
            if (plain.ok() && plain.blocks.size() == 1) {
                const BlockSpec& b = plain.blocks[0];
                expectTrue(b.heading == 2 && b.size_pt > 23.99f && b.size_pt < 24.01f &&
                               b.weight == kWeightBold,
                           "二级标题：BlockSpec 带级别 2、字号 24 磅、字重加粗");
                expectTrue(!b.runs.empty() && b.runs[0].size_pt > 23.99f &&
                               b.runs[0].size_pt < 24.01f && b.runs[0].weight == kWeightBold,
                           "文本 run 继承标题字号与粗体");
            }
            const doc::Projection unbold = doc::project(mkDoc(true), sheet, {});
            expectTrue(unbold.ok() && unbold.blocks.size() == 1 && !unbold.blocks[0].runs.empty(),
                       "前提：显式取消加粗的标题文档投影成一段");
            if (unbold.ok() && unbold.blocks.size() == 1 && !unbold.blocks[0].runs.empty()) {
                expectTrue(unbold.blocks[0].runs[0].weight == kWeightRegular,
                           "显式取消加粗的 run 回到常规字重");
                expectTrue(unbold.blocks[0].runs[0].size_pt > 23.99f &&
                               unbold.blocks[0].runs[0].size_pt < 24.01f,
                           "取消加粗不改标题字号");
            }

            // 正文段：级别 0、12 磅、常规字重。
            const auto mkBody = []() {
                doc::MarkPayload body_mark;
                doc::RunPayload run;
                run.text = cpsOf(U"正文");
                const doc::Ref section =
                    doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                  {doc::makeNode(3, NodeKind::TextRun, run, {}),
                                   doc::makeNode(4, NodeKind::ParagraphMark, body_mark, {})});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 5);
            };
            const doc::Projection body_pr = doc::project(mkBody(), sheet, {});
            expectTrue(body_pr.ok() && body_pr.blocks.size() == 1 &&
                           body_pr.blocks[0].heading == 0 && body_pr.blocks[0].size_pt > 11.99f &&
                           body_pr.blocks[0].size_pt < 12.01f &&
                           body_pr.blocks[0].weight == kWeightRegular,
                       "正文段不触发标题样式");

            // 改标题级别，块哈希随之变化（增量复用读它）；标题级别随文档序列化往返。
            const auto mkTitle = [](int level, NodeId mark_id) {
                doc::MarkPayload m;
                m.para.heading = level;
                doc::RunPayload run;
                run.text = cpsOf(U"标题");
                const doc::Ref section =
                    doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                  {doc::makeNode(3, NodeKind::TextRun, run, {}),
                                   doc::makeNode(mark_id, NodeKind::ParagraphMark, m, {})});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 5);
            };
            const doc::Doc d1 = mkTitle(1, 4);
            const doc::Doc d3 = mkTitle(3, 4);
            const std::vector<doc::BlockHash> h1s = doc::blockHashes(d1, FlowVisibility::Design);
            const std::vector<doc::BlockHash> h3s = doc::blockHashes(d3, FlowVisibility::Design);
            expectTrue(h1s.size() == 1 && h3s.size() == 1 && !(h1s[0] == h3s[0]),
                       "标题级别进块哈希（1 级与 3 级哈希不同）");

            const auto ser = doc::serialize(d1);
            Doc back;
            const auto de = doc::deserialize(ser.text, &back);
            const doc::Node* got = doc::findNode(back, 4);
            bool same = ser.ok && de.ok && got != nullptr;
            if (same) {
                const auto& mp = std::get<doc::MarkPayload>(got->payload);
                same = mp.para.heading.has_value() && *mp.para.heading == 1;
            }
            expectTrue(same, "标题级别随文档序列化往返");
        }
    });

    testutil::runCase("[34] 列表：三态往返、样式解析与编译映射", [&] {
        {
            recjson::StringPool pool;
            const RecordContext ctx(pool);
            for (ListStyle style : {ListStyle::None, ListStyle::Disc, ListStyle::Circle,
                                    ListStyle::Square, ListStyle::Decimal}) {
                ParaFormatPatch p;
                p.list = style;
                p.list_level = 2;
                p.list_start = 5;
                const auto back = recordRoundTrip("列表", p, recjson::paraJson,
                                                  recordReadAtV(ctx, recjson::readPara));
                if (back) {
                    expectTrue(back->list.has_value() && *back->list == style &&
                                   back->list_level.has_value() && *back->list_level == 2 &&
                                   back->list_start.has_value() && *back->list_start == 5,
                               "列表样式、层级与起始编号随段落补丁 JSON 往返（含显式取消）");
                }
            }
            recjson::ordered_json bad_style = recjson::ordered_json::object();
            bad_style["v"] = recjson::ordered_json{{"li", "star"}};
            ParaFormatPatch rejected;
            expectTrue(!recjson::readPara(ctx, bad_style, "v", &rejected),
                       "不认识的列表样式读取被拒");
            recjson::ordered_json bad_level = recjson::ordered_json::object();
            bad_level["v"] = recjson::ordered_json{{"ll", 9}};
            ParaFormatPatch rejected2;
            expectTrue(!recjson::readPara(ctx, bad_level, "v", &rejected2),
                       "越界的列表层级读取被拒（9 超出 0..8）");
            recjson::ordered_json bad_start = recjson::ordered_json::object();
            bad_start["v"] = recjson::ordered_json{{"lst", 0}};
            ParaFormatPatch rejected3;
            expectTrue(!recjson::readPara(ctx, bad_start, "v", &rejected3), "起始编号 0 读取被拒");

            // 合并与夹范围：列表字段按三态覆盖，越界值落到边界上。
            ParaFormatPatch under;
            under.list = ListStyle::Disc;
            under.list_level = 1;
            ParaFormatPatch over;
            over.list = ListStyle::Decimal;
            over.list_start = 4;
            const ParaFormatPatch merged = mergeParaFormatPatch(under, over);
            expectTrue(merged.list.has_value() && *merged.list == ListStyle::Decimal &&
                           merged.list_level.has_value() && *merged.list_level == 1 &&
                           merged.list_start.has_value() && *merged.list_start == 4,
                       "合并段落补丁：列表样式与起始编号被上层覆盖、层级保留下层");
            const StyleSheet empty;
            ParaFormatPatch clamp;
            clamp.list = ListStyle::Square;
            clamp.list_level = 99;
            clamp.list_start = 0;
            const ParaFormat clamped = resolveParagraphFormat(empty, std::string(), clamp, nullptr);
            expectTrue(clamped.list == ListStyle::Square && clamped.list_level == kMaxListLevel &&
                           clamped.list_start == 1,
                       "解析段落格式：列表层级夹到 8、起始编号夹到 1");

            // 样式解析透传列表字段。
            ParaFormatPatch inline_list;
            inline_list.list = ListStyle::Decimal;
            inline_list.list_level = 2;
            inline_list.list_start = 7;
            const ParaFormat lf =
                resolveParagraphFormat(empty, std::string(), inline_list, nullptr);
            expectTrue(lf.list == ListStyle::Decimal && lf.list_level == 2 && lf.list_start == 7,
                       "样式解析透传列表三字段");
            const ParaFormat body =
                resolveParagraphFormat(empty, std::string(), ParaFormatPatch{}, nullptr);
            expectTrue(body.list == ListStyle::None && body.list_level == 0 && body.list_start == 1,
                       "正文默认不是列表");
        }
        {
            // 编译：列表字段映射到 BlockSpec；块哈希随列表样式变化；序列化往返。
            const auto mkList = [](ListStyle style, NodeId mark_id) {
                doc::MarkPayload m;
                m.para.list = style;
                m.para.list_level = 1;
                m.para.list_start = 3;
                doc::RunPayload run;
                run.text = cpsOf(U"一项");
                const doc::Ref section =
                    doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                  {doc::makeNode(3, NodeKind::TextRun, run, {}),
                                   doc::makeNode(mark_id, NodeKind::ParagraphMark, m, {})});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 5);
            };
            const StyleSheet sheet;
            const doc::Projection pr = doc::project(mkList(ListStyle::Decimal, 4), sheet, {});
            expectTrue(pr.ok() && pr.blocks.size() == 1, "前提：列表文档投影成一段");
            if (pr.ok() && pr.blocks.size() == 1) {
                const BlockSpec& b = pr.blocks[0];
                expectTrue(b.list_style == LineListStyle::Decimal && b.list_level == 1 &&
                               b.list_start == 3,
                           "BlockSpec 带列表样式、层级与起始编号");
            }
            const doc::Doc d1 = mkList(ListStyle::Disc, 4);
            const doc::Doc d2 = mkList(ListStyle::Decimal, 4);
            const auto h1 = doc::blockHashes(d1, FlowVisibility::Design);
            const auto h2 = doc::blockHashes(d2, FlowVisibility::Design);
            expectTrue(h1.size() == 1 && h2.size() == 1 && !(h1[0] == h2[0]), "列表样式进块哈希");
            const auto ser = doc::serialize(d1);
            Doc back;
            const auto de = doc::deserialize(ser.text, &back);
            const doc::Node* got = doc::findNode(back, 4);
            bool same = ser.ok && de.ok && got != nullptr;
            if (same) {
                const auto& mp = std::get<doc::MarkPayload>(got->payload);
                same = mp.para.list.has_value() && *mp.para.list == ListStyle::Disc &&
                       mp.para.list_level.has_value() && *mp.para.list_level == 1;
            }
            expectTrue(same, "列表字段随文档序列化往返");
        }
    });

    testutil::runCase("[35] 制表位：三态往返、编译映射与 Tab 原子投影", [&] {
        {
            recjson::StringPool pool;
            const RecordContext ctx(pool);
            ParaFormatPatch proto;
            proto.tab_stops = std::vector<TabStop>{
                TabStop{Length::abs(ptToEmu(72.0)), TabAlign::Left},
                TabStop{Length::abs(ptToEmu(144.0)), TabAlign::Center},
                TabStop{Length::abs(ptToEmu(216.0)), TabAlign::Right},
            };
            const auto back = recordRoundTrip("制表位", proto, recjson::paraJson,
                                              recordReadAtV(ctx, recjson::readPara));
            if (back) {
                expectTrue(back->tab_stops.has_value() && back->tab_stops->size() == 3 &&
                               (*back->tab_stops)[0] == (*proto.tab_stops)[0] &&
                               (*back->tab_stops)[1] == (*proto.tab_stops)[1] &&
                               (*back->tab_stops)[2] == (*proto.tab_stops)[2],
                           "制表位位置与左 / 中 / 右对齐随段落补丁 JSON 往返");
            }
            // 显式空数组：清除所有显式制表位；读回来仍是"设置成空表"，与缺席可区分。
            ParaFormatPatch cleared;
            cleared.tab_stops = std::vector<TabStop>{};
            const auto cleared_back = recordRoundTrip("清空制表位", cleared, recjson::paraJson,
                                                      recordReadAtV(ctx, recjson::readPara));
            if (cleared_back) {
                expectTrue(cleared_back->tab_stops.has_value() && cleared_back->tab_stops->empty(),
                           "显式空制表位表往返后仍是设置成空（与缺席可区分）");
            }
            // 非法读入：对齐名、结构、位置长度。
            {
                recjson::ordered_json item = recjson::ordered_json::object();
                item["p"] = "72pt";
                item["a"] = "middle";
                recjson::ordered_json bad = recjson::ordered_json::object();
                bad["v"] = recjson::ordered_json::object();
                bad["v"]["tbs"] = recjson::ordered_json::array({item});
                ParaFormatPatch rejected;
                expectTrue(!recjson::readPara(ctx, bad, "v", &rejected),
                           "不认识的制表位对齐读取被拒");
            }
            {
                recjson::ordered_json bad = recjson::ordered_json::object();
                bad["v"] = recjson::ordered_json::object();
                bad["v"]["tbs"] = "72pt";
                ParaFormatPatch rejected;
                expectTrue(!recjson::readPara(ctx, bad, "v", &rejected),
                           "制表位不是数组时读取被拒");
            }
            {
                recjson::ordered_json item = recjson::ordered_json::object();
                item["p"] = "不是长度";
                item["a"] = "left";
                recjson::ordered_json bad = recjson::ordered_json::object();
                bad["v"] = recjson::ordered_json::object();
                bad["v"]["tbs"] = recjson::ordered_json::array({item});
                ParaFormatPatch rejected;
                expectTrue(!recjson::readPara(ctx, bad, "v", &rejected),
                           "制表位位置不是长度串时读取被拒");
            }

            // 合并、应用与样式解析：整表覆盖，空表覆盖成空。
            ParaFormatPatch under;
            under.tab_stops =
                std::vector<TabStop>{TabStop{Length::abs(ptToEmu(36.0)), TabAlign::Left}};
            ParaFormatPatch over;
            over.tab_stops =
                std::vector<TabStop>{TabStop{Length::abs(ptToEmu(72.0)), TabAlign::Right}};
            const ParaFormatPatch merged = mergeParaFormatPatch(under, over);
            expectTrue(merged.tab_stops.has_value() && merged.tab_stops->size() == 1 &&
                           (*merged.tab_stops)[0] == (*over.tab_stops)[0],
                       "合并段落补丁：制表位整表覆盖");
            const ParaFormatPatch kept = mergeParaFormatPatch(under, ParaFormatPatch{});
            expectTrue(kept.tab_stops.has_value() && (*kept.tab_stops)[0] == (*under.tab_stops)[0],
                       "上层没写制表位时保留下层的表");
            expectTrue(!under.empty(), "制表位字段让段落补丁非空");
            ParaFormat full;
            applyParaFormatPatch(over, &full);
            expectTrue(full.tab_stops.size() == 1 && full.tab_stops[0].align == TabAlign::Right,
                       "应用段落补丁写入制表位");
            const StyleSheet empty;
            const ParaFormat resolved = resolveParagraphFormat(empty, std::string(), over, nullptr);
            expectTrue(resolved.tab_stops.size() == 1 &&
                           resolved.tab_stops[0].pos == Length::abs(ptToEmu(72.0)),
                       "样式解析透传制表位");
        }
        {
            // 编译：排序进 BlockSpec、非绝对长度被拒；Tab 原子投影成 0x09 码点。
            const auto mkTabDoc = [](const std::optional<std::vector<TabStop>>& stops,
                                     NodeId mark_id) {
                doc::MarkPayload m;
                m.para.tab_stops = stops;
                doc::RunPayload a;
                a.text = cpsOf(U"甲");
                doc::RunPayload b;
                b.text = cpsOf(U"乙");
                const doc::Ref section =
                    doc::makeNode(2, NodeKind::Section, SectionSpec{},
                                  {doc::makeNode(3, NodeKind::TextRun, a, {}),
                                   doc::makeNode(4, NodeKind::Tab, doc::Payload{}, {}),
                                   doc::makeNode(5, NodeKind::TextRun, b, {}),
                                   doc::makeNode(mark_id, NodeKind::ParagraphMark, m, {})});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), 7);
            };
            const std::vector<TabStop> stops{
                TabStop{Length::abs(ptToEmu(144.0)), TabAlign::Center},
                TabStop{Length::abs(ptToEmu(72.0)), TabAlign::Left},
            };
            const StyleSheet sheet;
            const doc::Doc with_stops = mkTabDoc(stops, 6);
            const doc::Projection pr = doc::project(with_stops, sheet, {});
            expectTrue(pr.ok() && pr.blocks.size() == 1, "前提：含制表符原子的段落投影成一段");
            if (pr.ok() && pr.blocks.size() == 1) {
                const BlockSpec& b = pr.blocks[0];
                expectTrue(b.cp_text.size() == 3 && b.cp_text[0] == 0x7532u &&
                               b.cp_text[1] == 0x09u && b.cp_text[2] == 0x4E59u &&
                               b.textUtf8() == std::string("甲\t乙"),
                           "Tab 原子在块流文本里投影为 0x09，文本输出带制表符");
                expectTrue(!b.runs.empty() && b.runs.back().cp_end == 3,
                           "制表符那一位有格式 run 覆盖（段落文本被铺满）");
                expectTrue(b.tab_stops.size() == 2 && b.tab_stops[0].pos_pt > 71.99f &&
                               b.tab_stops[0].pos_pt < 72.01f &&
                               b.tab_stops[0].align == LineTabAlign::Left &&
                               b.tab_stops[1].pos_pt > 143.99f && b.tab_stops[1].pos_pt < 144.01f &&
                               b.tab_stops[1].align == LineTabAlign::Center,
                           "BlockSpec 的制表位按位置升序且对齐保留");
            }
            const doc::Doc plain = mkTabDoc(std::nullopt, 6);
            const auto h_stops = doc::blockHashes(with_stops, FlowVisibility::Design);
            const auto h_plain = doc::blockHashes(plain, FlowVisibility::Design);
            expectTrue(h_stops.size() == 1 && h_plain.size() == 1 && !(h_stops[0] == h_plain[0]),
                       "制表位进块哈希");

            const std::vector<TabStop> relative{TabStop{Length::percent(1, 2), TabAlign::Left}};
            const doc::Projection bad = doc::project(mkTabDoc(relative, 6), sheet, {});
            expectTrue(!bad.ok() && !bad.diagnostics.empty(), "相对长度制表位记诊断");
            if (bad.ok() && bad.blocks.size() == 1) {
                expectTrue(bad.blocks[0].tab_stops.empty(), "相对长度的制表位不写进块");
            }

            // 序列化往返：Tab 原子与制表位都保留。
            const auto ser = doc::serialize(with_stops);
            Doc doc_back;
            const auto de = doc::deserialize(ser.text, &doc_back);
            const doc::Node* tab = de.ok ? doc::findNode(doc_back, 4) : nullptr;
            const doc::Node* mark = de.ok ? doc::findNode(doc_back, 6) : nullptr;
            bool same =
                ser.ok && de.ok && tab != nullptr && mark != nullptr && tab->kind == NodeKind::Tab;
            if (same) {
                const auto& mp = std::get<doc::MarkPayload>(mark->payload);
                same = mp.para.tab_stops.has_value() && mp.para.tab_stops->size() == 2 &&
                       (*mp.para.tab_stops)[0] == stops[0] && (*mp.para.tab_stops)[1] == stops[1];
            }
            expectTrue(same, "Tab 原子与制表位随文档序列化往返");
        }
        {
            // 纯文本折节点：制表符折成 Tab 原子；片段纯文本 / HTML 输出制表符。
            const std::vector<NodeSpec> nodes = nodesFromPlainText("甲\t乙");
            expectTrue(nodes.size() == 3 && nodes[0].kind == NodeKind::TextRun &&
                           nodes[0].text == std::vector<uint32_t>{0x7532u} &&
                           nodes[1].kind == NodeKind::Tab && nodes[2].kind == NodeKind::TextRun &&
                           nodes[2].text == std::vector<uint32_t>{0x4E59u},
                       "纯文本里的制表符折成 Tab 原子（前后文字各成一段文本）");
            const doc::ClipWriteResult frag = doc::writeFragment(nodes);
            expectTrue(frag.ok && frag.html.find('\t') != std::string::npos,
                       "剪贴板 HTML 投影里 Tab 原子贡献制表符");
        }
    });

    testutil::runCase("[36] 查找：块内命中、边界切断、流位置与大小写", [&] {
        const StyleSheet sheet;
        const auto project = [&](const doc::Doc& d, BlockStream* bs) {
            bs->project(d, sheet, doc::ViewParams{}, nullptr, nullptr);
        };
        {
            const doc::Doc d = doc::makeTextDoc({U"甲乙丙甲乙"});
            BlockStream bs;
            project(d, &bs);
            const FlowPos base = bs.entries().empty() ? 0 : bs.entries()[0].flow;
            const auto a = findTextHits(bs.full(), bs.entries(), cpsOf(U"甲"), false);
            expectTrue(a.size() == 2 && a[0].block == 0 && a[0].cp_begin == 0 && a[0].cp_end == 1 &&
                           a[0].lo == base && a[0].hi == base + 1 && a[1].cp_begin == 3 &&
                           a[1].lo == base + 3 && a[1].hi == base + 4,
                       "查「甲」命中两处，流位置按块起点与码点算对");
            const auto b = findTextHits(bs.full(), bs.entries(), cpsOf(U"甲乙"), false);
            expectTrue(b.size() == 2 && b[0].cp_begin == 0 && b[0].cp_end == 2 && b[0].lo == base &&
                           b[0].hi == base + 2 && b[1].cp_begin == 3 && b[1].lo == base + 3 &&
                           b[1].hi == base + 5,
                       "查「甲乙」命中两处，流区间宽两位");
        }
        {
            const doc::Doc d = doc::makeTextDoc({U"aaa", U"aa"});
            BlockStream bs;
            project(d, &bs);
            const auto r = findTextHits(bs.full(), bs.entries(), cpsOf(U"aa"), false);
            expectTrue(r.size() == 2 && r[0].block == 0 && r[0].cp_begin == 0 && r[1].block == 1 &&
                           r[1].cp_begin == 0,
                       "同块内非重叠（aaa 查 aa 一处），跨段不命中");
        }
        {
            const doc::Doc d = doc::makeTextDoc({U"xABcy"});
            BlockStream bs;
            project(d, &bs);
            const auto loose = findTextHits(bs.full(), bs.entries(), cpsOf(U"abc"), false);
            const auto strict = findTextHits(bs.full(), bs.entries(), cpsOf(U"abc"), true);
            expectTrue(loose.size() == 1 && loose[0].cp_begin == 1 && loose[0].cp_end == 4,
                       "不区分大小写折 ASCII，命中「ABc」");
            expectTrue(strict.empty(), "区分大小写时不命中");
        }
        {
            // 文本「甲」+ 控件（内容「乙丙」）+ 文本「丁」：内容可命中，跨边界不命中，
            //   且命中区间不含控件的两枚括号占位。
            int id = 3;
            auto run = [&](const std::u32string& t) {
                return doc::makeNode(id++, NodeKind::TextRun,
                                     doc::RunPayload{cpsOf(t), CharFormat{}, {}}, {});
            };
            ControlSpec control;
            control.key = "k";
            control.controlType = "text";
            const doc::Ref cc =
                doc::makeNode(id++, NodeKind::ContentControl, control, {run(U"乙丙")});
            const doc::Ref section = doc::makeNode(
                id++, NodeKind::Section, SectionSpec{},
                {run(U"甲"), cc, run(U"丁"),
                 doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const doc::Doc d = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
            BlockStream bs;
            project(d, &bs);
            const FlowPos base = bs.entries().empty() ? 0 : bs.entries()[0].flow;
            const auto inside = findTextHits(bs.full(), bs.entries(), cpsOf(U"乙丙"), false);
            expectTrue(inside.size() == 1 && inside[0].cp_begin == 1 && inside[0].cp_end == 3 &&
                           inside[0].lo == base + 2 && inside[0].hi == base + 4,
                       "控件内容命中，流区间跳过起始括号占位");
            const auto cross_a = findTextHits(bs.full(), bs.entries(), cpsOf(U"甲乙"), false);
            expectTrue(cross_a.empty(), "跨控件起始边界的候选不命中");
            const auto cross_b = findTextHits(bs.full(), bs.entries(), cpsOf(U"丙丁"), false);
            expectTrue(cross_b.empty(), "跨控件结束边界的候选不命中");
            const auto tail = findTextHits(bs.full(), bs.entries(), cpsOf(U"丁"), false);
            expectTrue(tail.size() == 1 && tail[0].cp_begin == 3 && tail[0].lo == base + 5 &&
                           tail[0].hi == base + 6,
                       "控件之后文字的流位置把两枚括号都算在前面");
        }
        {
            // 制表符不可匹配，也不能被命中跨过。
            int id = 3;
            const doc::Ref section = doc::makeNode(
                id++, NodeKind::Section, SectionSpec{},
                {doc::makeNode(id++, NodeKind::TextRun,
                               doc::RunPayload{cpsOf(U"甲"), CharFormat{}, {}}, {}),
                 doc::makeNode(id++, NodeKind::Tab, doc::Payload{}, {}),
                 doc::makeNode(id++, NodeKind::TextRun,
                               doc::RunPayload{cpsOf(U"乙"), CharFormat{}, {}}, {}),
                 doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {})});
            const doc::Doc d = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
            BlockStream bs;
            project(d, &bs);
            const auto cross = findTextHits(bs.full(), bs.entries(), cpsOf(U"甲乙"), false);
            const auto tab = findTextHits(bs.full(), bs.entries(), cpsOf(U"\t"), false);
            const auto lone = findTextHits(bs.full(), bs.entries(), cpsOf(U"乙"), false);
            expectTrue(cross.empty() && tab.empty(), "制表符不单独匹配也不被命中跨过");
            expectTrue(lone.size() == 1, "制表符之后的文字仍可命中");
        }
    });

    testutil::runCase("[37] 超链接与书签：标记三态、样式派生、序列化与零宽投影", [&] {
        {
            // 链接标记的三态：缺省继承、空串显式取消、非空覆盖。
            CharFormat under;
            under.link = std::string("https://a");
            CharFormat over;
            over.link = std::string("https://b");
            const CharFormat merged = mergeCharFormat(under, over);
            expectTrue(merged.link.has_value() && *merged.link == "https://b",
                       "合并字符标记：over 的链接目标覆盖 under");
            CharFormat clear;
            clear.link = std::string();
            const CharFormat cleared = mergeCharFormat(under, clear);
            expectTrue(cleared.link.has_value() && cleared.link->empty(),
                       "合并字符标记：空串是显式取消链接");
            const CharFormat inherited = mergeCharFormat(under, CharFormat{});
            expectTrue(inherited.link.has_value() && *inherited.link == "https://a",
                       "合并字符标记：over 缺席时继承 under 的链接目标");
            expectTrue(intersectCharFormat(under, under).link.has_value() &&
                           *intersectCharFormat(under, under).link == "https://a",
                       "取交集：两边相同则保留链接");
            expectTrue(!intersectCharFormat(under, over).link.has_value(),
                       "取交集：目标不同则链接缺席");
            expectTrue(!intersectCharFormat(under, CharFormat{}).link.has_value(),
                       "取交集：一边没设链接则不保留");
            expectTrue(!under.empty(), "设了链接的字符标记非空");
            // 改链接目标必须改变文档内容哈希：否则编辑会在入口被当成没改。
            const auto docWithLink = [&](const std::optional<std::string>& link) {
                int id = 3;
                CharFormat marks;
                marks.link = link;
                const doc::Ref run = doc::makeNode(id++, NodeKind::TextRun,
                                                   doc::RunPayload{cpsOf(U"链接"), marks, {}}, {});
                const doc::Ref mark =
                    doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
                const doc::Ref section =
                    doc::makeNode(id++, NodeKind::Section, SectionSpec{}, {run, mark});
                return doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
            };
            const doc::Doc plain = docWithLink(std::nullopt);
            const doc::Doc linked = docWithLink(std::string("https://a"));
            const doc::Doc linkedB = docWithLink(std::string("https://b"));
            expectTrue(plain.lo != linked.lo || plain.hi != linked.hi,
                       "同一段文字挂上链接后文档内容哈希不同");
            expectTrue(linked.lo != linkedB.lo || linked.hi != linkedB.hi,
                       "链接目标改了哈希也跟着变");
        }
        {
            // 链接样式派生：目标非空时缺省字色给主题蓝、缺省下划线给单线；显式设置优先。
            auto projectRuns = [&](const CharFormat& marks) {
                int id = 3;
                const doc::Ref run = doc::makeNode(id++, NodeKind::TextRun,
                                                   doc::RunPayload{cpsOf(U"甲乙"), marks, {}}, {});
                const doc::Ref mark =
                    doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
                const doc::Ref section =
                    doc::makeNode(id++, NodeKind::Section, SectionSpec{}, {run, mark});
                const doc::Doc d =
                    doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
                BlockStream bs;
                bs.project(d, StyleSheet{}, doc::ViewParams{}, nullptr, nullptr);
                return bs.full().empty() ? std::vector<FormatRun>{} : bs.full()[0].runs;
            };
            {
                CharFormat marks;
                marks.link = std::string("https://a");
                const std::vector<FormatRun> runs = projectRuns(marks);
                expectTrue(runs.size() == 1 && runs[0].color == Color::rgb(5, 99, 193) &&
                               runs[0].underline == UnderlineKind::Single,
                           "链接的缺省字色为主题蓝、缺省下划线为单线");
            }
            {
                CharFormat marks;
                marks.link = std::string("https://a");
                marks.color = Color{255, 0, 0, 255};
                marks.underline = UnderlineStyle::None;
                const std::vector<FormatRun> runs = projectRuns(marks);
                expectTrue(runs.size() == 1 && runs[0].color == Color{255, 0, 0, 255} &&
                               runs[0].underline == UnderlineKind::None,
                           "显式字色与下划线线型优先于链接派生样式");
            }
            {
                CharFormat marks;
                marks.link = std::string();
                const std::vector<FormatRun> runs = projectRuns(marks);
                expectTrue(runs.size() == 1 && runs[0].underline == UnderlineKind::None &&
                               !(runs[0].color == Color::rgb(5, 99, 193)),
                           "空串是显式取消链接，不派生蓝字与下划线");
            }
        }
        {
            // 书签节点：序列化往返、哈希与零宽投影。
            int id = 3;
            const doc::Ref runA = doc::makeNode(
                id++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"甲"), CharFormat{}, {}}, {});
            const doc::Ref bm = doc::makeNode(id++, NodeKind::Bookmark, BookmarkSpec{"sec1"}, {});
            const doc::Ref runB = doc::makeNode(
                id++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"乙"), CharFormat{}, {}}, {});
            const doc::Ref mark =
                doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
            const doc::Ref section =
                doc::makeNode(id++, NodeKind::Section, SectionSpec{}, {runA, bm, runB, mark});
            const doc::Doc d = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
            const NodeId bm_id = bm->id;
            const NodeId runB_id = runB->id;

            const auto ser = doc::serialize(d);
            doc::Doc back;
            const auto de = ser.ok ? doc::deserialize(ser.text, &back) : doc::DeserializeResult{};
            expectTrue(ser.ok && de.ok, "含书签的文档能按产品格式写出来并读回来");
            const doc::Node* got = doc::findNode(back, bm_id);
            const auto* bm_payload =
                (got != nullptr) ? std::get_if<BookmarkSpec>(&got->payload) : nullptr;
            expectTrue(got != nullptr && got->kind == NodeKind::Bookmark && bm_payload != nullptr &&
                           bm_payload->name == "sec1",
                       "序列化往返保留书签节点与名字");
            expectTrue(back.lo == d.lo && back.hi == d.hi, "含书签的文档往返后哈希一致");

            // 正文流里的位置：书签占一位；段内码点不因它增加。
            BlockStream bs;
            bs.project(d, StyleSheet{}, doc::ViewParams{}, nullptr, nullptr);
            expectTrue(bs.full().size() == 1 && bs.full()[0].textUtf8() == "甲乙" &&
                           bs.full()[0].cp_text.size() == 2,
                       "书签不占段内码点：段落文本仍只有甲乙");
            const std::vector<InlineObject>& objs = bs.full()[0].objects;
            expectTrue(objs.size() == 1 && objs[0].kind == InlineObjectKind::Atom &&
                           objs[0].atom == InlineAtom::Bookmark && objs[0].w_pt == 0.0f &&
                           objs[0].h_pt == 0.0f && objs[0].owner == bm_id,
                       "书签投影为零宽行内原子（几何为零）");
            const doc::FlowIndex idx(d, FlowVisibility::Design);
            int bf = -1;
            int be = -1;
            expectTrue(idx.intervalOf(bm_id, &bf, &be) && be == bf + 1, "书签在流里占一个位置");
            const FlowPos flowB = idx.flowAt(Pos{runB_id, 0});
            // 同形无书签文档：乙的流位置比有书签时小一位。
            int id2 = 3;
            const doc::Ref plainA = doc::makeNode(
                id2++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"甲"), CharFormat{}, {}}, {});
            const doc::Ref plainB = doc::makeNode(
                id2++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"乙"), CharFormat{}, {}}, {});
            const doc::Ref plainMark =
                doc::makeNode(id2++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
            const doc::Ref plainSection =
                doc::makeNode(id2++, NodeKind::Section, SectionSpec{}, {plainA, plainB, plainMark});
            const doc::Doc plain =
                doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {plainSection}), id2);
            const doc::FlowIndex plainIdx(plain, FlowVisibility::Design);
            const FlowPos plainFlowB = plainIdx.flowAt(Pos{plainB->id, 0});
            expectTrue(flowB == plainFlowB + 1, "书签之后的流位置整体后移一位");
        }
    });

    testutil::runCase("[38] 域：求值、缓存写回与纯文本投影", [&] {
        {
            FieldContext ctx;
            ctx.page_number = 3;
            ctx.page_count = 9;
            ctx.print_date = "2026-12-19";
            ctx.doc_properties["姓名"] = "张三";
            FieldSpec f;
            f.kind = FieldKind::PageNumber;
            expectTrue(fieldValue(f, ctx) == "3", "页码求值取上下文页码");
            f.kind = FieldKind::PageCount;
            expectTrue(fieldValue(f, ctx) == "9", "总页数求值取上下文总页数");
            f.kind = FieldKind::PrintDate;
            expectTrue(fieldValue(f, ctx) == "2026-12-19", "打印日期取上下文日期");
            f.kind = FieldKind::DocProperty;
            f.name = "姓名";
            expectTrue(fieldValue(f, ctx) == "张三", "文档属性按名字查表");
            f.name = "缺失的属性";
            expectTrue(fieldValue(f, ctx).empty(), "文档属性查不到时给空串");
            expectTrue(isLayoutResult(FieldKind::PageNumber) &&
                           isLayoutResult(FieldKind::PageCount) &&
                           !isLayoutResult(FieldKind::PrintDate) &&
                           !isLayoutResult(FieldKind::DocProperty),
                       "只有页码与总页数属于排版结果类");
        }
        {
            // 文档：一段「甲 [域] 乙」；只改域缓存时结构、节点号与内容哈希都不变。
            int id = 3;
            const doc::Ref runA = doc::makeNode(
                id++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"甲"), CharFormat{}, {}}, {});
            FieldSpec fs;
            fs.kind = FieldKind::PageNumber;
            fs.cache = "1";
            const doc::Ref fld = doc::makeNode(id++, NodeKind::Field, fs, {});
            const doc::Ref runB = doc::makeNode(
                id++, NodeKind::TextRun, doc::RunPayload{cpsOf(U"乙"), CharFormat{}, {}}, {});
            const doc::Ref mark =
                doc::makeNode(id++, NodeKind::ParagraphMark, doc::MarkPayload{}, {});
            const doc::Ref section =
                doc::makeNode(id++, NodeKind::Section, SectionSpec{}, {runA, fld, runB, mark});
            const doc::Doc d = doc::adopt(doc::makeNode(1, NodeKind::Document, {}, {section}), id);
            const NodeId fid = fld->id;
            doc::Doc next;
            expectTrue(writeFieldCaches(d, {{fid, "7"}}, &next), "缓存变了就写回新修订");
            const doc::Node* got = doc::findNode(next, fid);
            const auto* fp = (got != nullptr) ? std::get_if<FieldSpec>(&got->payload) : nullptr;
            expectTrue(fp != nullptr && fp->cache == "7" && fp->kind == FieldKind::PageNumber &&
                           fp->name.empty(),
                       "只改命中域的缓存，其余字段原样");
            expectTrue(next.root->id == d.root->id && next.next_id == d.next_id,
                       "节点号与文档根身份不变");
            expectTrue(next.lo == d.lo && next.hi == d.hi, "缓存不是内容：文档哈希不变");
            doc::Doc again;
            expectTrue(!writeFieldCaches(next, {{fid, "7"}}, &again), "缓存没变化时不产生新修订");
            expectTrue(!writeFieldCaches(d, {{999999, "7"}}, &again),
                       "节点号不在文档里时不产生新修订");
            // 流里域占一个位置，纯文本投影贡献它的缓存值。
            const doc::FlowIndex idx(next, FlowVisibility::Design);
            int lo = -1;
            int hi = -1;
            expectTrue(idx.intervalOf(fid, &lo, &hi) && hi == lo + 1, "域在流里占一个位置");
            const FlowPos start = idx.flowAt(Pos{section->id, 0});
            const doc::ClipCapture cap =
                doc::captureRange(next, FlowVisibility::Design, start, idx.size());
            expectTrue(cap.ok && cap.text.find("甲7乙") != std::string::npos,
                       "纯文本投影里域贡献缓存值（实际：" + cap.text + "）");
        }
    });

    testutil::runCase("[39] 页码格式与起始页码", [&] {
        expectTrue(
            std::string(pageNumberFormatKey(PageNumberFormat::Arabic)) == "arabic" &&
                std::string(pageNumberFormatKey(PageNumberFormat::RomanUpper)) == "romanUpper" &&
                std::string(pageNumberFormatKey(PageNumberFormat::RomanLower)) == "romanLower" &&
                std::string(pageNumberFormatKey(PageNumberFormat::Chinese)) == "chinese",
            "页码格式对外键名固定");
        PageNumberFormat back = PageNumberFormat::Arabic;
        expectTrue(
            pageNumberFormatFromKey("romanLower", &back) && back == PageNumberFormat::RomanLower,
            "键名能还原格式");
        expectTrue(!pageNumberFormatFromKey("bogus", &back), "未知键名被拒");

        const PageNumbering continuous{PageNumberFormat::Arabic, 5, false};
        expectTrue(pageNumberAt(continuous, 0) == 1 && pageNumberAt(continuous, 2) == 3,
                   "restart 为假时忽略起始值从 1 起算");
        const PageNumbering restarted{PageNumberFormat::RomanLower, 5, true};
        expectTrue(pageNumberAt(restarted, 0) == 5 && pageNumberAt(restarted, 2) == 7,
                   "restart 为真时从起始值起算");

        expectTrue(formatPageNumber(12, PageNumberFormat::Arabic) == "12", "阿拉伯数字按十进制");
        expectTrue(formatPageNumber(1, PageNumberFormat::RomanUpper) == "I" &&
                       formatPageNumber(4, PageNumberFormat::RomanUpper) == "IV" &&
                       formatPageNumber(9, PageNumberFormat::RomanUpper) == "IX" &&
                       formatPageNumber(14, PageNumberFormat::RomanUpper) == "XIV" &&
                       formatPageNumber(40, PageNumberFormat::RomanUpper) == "XL" &&
                       formatPageNumber(1999, PageNumberFormat::RomanUpper) == "MCMXCIX",
                   "大写罗马数字（含减式写法）");
        expectTrue(formatPageNumber(4, PageNumberFormat::RomanLower) == "iv" &&
                       formatPageNumber(9, PageNumberFormat::RomanLower) == "ix",
                   "小写罗马数字");
        expectTrue(formatPageNumber(1, PageNumberFormat::Chinese) == "一" &&
                       formatPageNumber(10, PageNumberFormat::Chinese) == "十" &&
                       formatPageNumber(11, PageNumberFormat::Chinese) == "十一" &&
                       formatPageNumber(20, PageNumberFormat::Chinese) == "二十" &&
                       formatPageNumber(21, PageNumberFormat::Chinese) == "二十一" &&
                       formatPageNumber(100, PageNumberFormat::Chinese) == "一百" &&
                       formatPageNumber(101, PageNumberFormat::Chinese) == "一百零一" &&
                       formatPageNumber(110, PageNumberFormat::Chinese) == "一百一十" &&
                       formatPageNumber(1001, PageNumberFormat::Chinese) == "一千零一" &&
                       formatPageNumber(1010, PageNumberFormat::Chinese) == "一千零一十" &&
                       formatPageNumber(9999, PageNumberFormat::Chinese) == "九千九百九十九",
                   "中文数字（含零与十的省写）");
        expectTrue(formatPageNumber(0, PageNumberFormat::Arabic) == "1", "小于 1 按 1 处理");

        FieldContext ctx;
        ctx.page_number = 4;
        ctx.page_format = PageNumberFormat::RomanLower;
        ctx.page_count = 12;
        FieldSpec f;
        f.kind = FieldKind::PageNumber;
        expectTrue(fieldValue(f, ctx) == "iv", "页码域按 page_format 格式化");
        ctx.page_format = PageNumberFormat::Chinese;
        ctx.page_number = 11;
        expectTrue(fieldValue(f, ctx) == "十一", "页码域按中文数字格式化");
        f.kind = FieldKind::PageCount;
        ctx.page_format = PageNumberFormat::RomanUpper;
        expectTrue(fieldValue(f, ctx) == "12", "总页数始终是阿拉伯数字");
    });

    std::printf("\n结果：%d 项断言，%d 项失败\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
