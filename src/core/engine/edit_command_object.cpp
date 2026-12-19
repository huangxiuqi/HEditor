/**
 * 命令层里"不是表格也不是文字"的那些对象命令：搬一段内容、改一张图、改水印、改纸张。
 *
 * 从 edit_command_table.cpp 里分出来：那个文件按表格命名，却在这里装了四个域的命令，
 *   找"水印在哪"的人不会想到去翻 edit_command_table。只挪不改。
 */
#include "core/engine/edit_command.h"
#include "core/engine/edit_command_util.h"

#include "core/doc/api/subtree.h"
#include "core/engine/control_spans.h"
#include "core/engine/structure_index.h"
#include "core/utils/api/utf8.h"

#include <algorithm>
#include <variant>

namespace heditor {

using namespace detail;

/**
 * 把一段内容搬到 dest。删除与插入是同一批步骤：撤销只有一步，位置映射也按同一批算。
 */
bool EditCommand::moveRange(FlowPos lo, FlowPos hi, FlowPos dest,
                            const std::vector<NodeSpec>& nodes) {
    if (!hasFlow() || nodes.empty()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!(hi > lo)) return false;
    // 目标落在源区间内部：搬过去再删掉，等于原地不动 —— 拒绝比"看起来什么都没发生"好。
    if (dest >= lo && dest <= hi) return false;
    // 块级元素（表格）不搬：整张表插进段落中间没有语义，而拆开它要另一套结构操作。
    if (hasBlockLevel(nodes)) return false;

    const FlowPos len = hi - lo;
    const FlowPos at = (dest >= hi) ? dest - len : dest;
    std::vector<Step> steps = eraseFlowSteps(lo, hi);
    if (steps.empty()) return false;
    FlowPos cur = at;
    for (const NodeSpec& spec : nodes) {
        InsertNode in;
        in.at_flow = cur;
        in.at = flowIndex().posAt(cur);
        in.subtree = spec;
        steps.push_back(Step{in});
        cur += static_cast<FlowPos>(spec.span());
    }
    pending_before_ = pos().selection();
    pending_after_ = Range{cur, cur};
    if (!commit(std::move(steps), pos().blockForFlow(at))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    pos().setCaretAtFlow(cur);
    return true;
}

/**
 * 把一张图片搬到 dest。图片是原子，在流里占一格；搬它的位置就是"删一格 + 插一格"。
 */
bool EditCommand::moveImage(NodeId id, const ImageSpec& spec, FlowPos dest) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const doc::Node* parent = doc::parentOf(doc(), id);
    if (parent == nullptr) return false;
    int slot = -1;
    for (size_t i = 0; i < parent->children.size(); ++i) {
        if (parent->children[i]->id == id) {
            slot = static_cast<int>(i);
            break;
        }
    }
    if (slot < 0) return false;
    const FlowPos at = flowIndex().flowAt(Pos{parent->id, slot});
    if (at < 0) return false;
    // 原地：落点紧挨着图片（它前面或它后面）都不算移动。
    if (dest == at || dest == at + 1) return false;

    const FlowPos insert_at = (dest > at) ? dest - 1 : dest;
    NodeSpec sub;
    sub.kind = NodeKind::Image;
    sub.image = spec;

    std::vector<Step> steps;
    RemoveNode r;
    r.at_flow = at;
    steps.push_back(Step{r});
    InsertNode in;
    in.at_flow = insert_at;
    in.at = flowIndex().posAt(insert_at);
    in.subtree = sub;
    steps.push_back(Step{in});

    pending_before_ = pos().selection();
    pending_after_ = Range{insert_at + 1, insert_at + 1};
    if (!commit(std::move(steps), pos().blockForFlow(insert_at))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    pos().setCaretAtFlow(insert_at + 1);
    return true;
}

/**
 * 换一张图的整份记录。一次一步撤销，与改尺寸同一档。
 */
bool EditCommand::setImageSpec(NodeId id, const ImageSpec& spec) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const doc::Node* n = doc::findNode(doc(), id);
    if (n == nullptr || n->kind != NodeKind::Image) return false;
    const auto* cur = std::get_if<ImageSpec>(&n->payload);
    if (cur == nullptr) return false;
    if (*cur == spec) return true;

    SetImageSpec s;
    s.id = id;
    s.spec = spec;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), pos().caretBlock())) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 改第一节的水印。脏段取第 0 段：水印画在每一页上，没有更窄的影响面。
 */
bool EditCommand::setWatermark(const WatermarkSpec& w) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const doc::Doc& d = doc();
    if (!d.root || d.root->children.empty()) return false;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return false;
    const auto* cur = std::get_if<SectionSpec>(&sec->payload);
    if (cur == nullptr) return false;
    if (cur->watermark == w) return true;

    SectionSpec next = *cur;
    next.watermark = w;
    SetSectionSpec s;
    s.id = sec->id;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), 0)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 在页眉页脚里插入一枚域原子：只允许文档模式与片段流，正文不开放插入入口。
 */
bool EditCommand::insertField(FieldKind kind, const std::string& name) {
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!hasFlow()) return false;
    if (view_.story.isBody()) {
        noteBlocked(doc::BlockReason::NotApplicable, "域只能插在页眉页脚里");
        return false;
    }
    if (kind == FieldKind::DocProperty && name.empty()) {
        noteBlocked(doc::BlockReason::ModelRefused, "文档属性域要给出属性名");
        return false;
    }
    const FlowPos at = pos().selection().begin();
    if (const doc::EditCheck chk = policyAtFlow(at); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    NodeSpec node;
    node.kind = NodeKind::Field;
    node.field.kind = kind;
    node.field.name = (kind == FieldKind::DocProperty) ? name : std::string();
    // 新域接住插入点的字符格式（与敲字同一条口径）；之后独立受格式命令改，不跟相邻字变。
    node.field.marks = marksAtFlow(at, &node.field.style);
    return commitInsert(at, node, at + 1);
}

/**
 * 改第一节的一组页眉或页脚。内容按纯文本折行，与粘贴纯文本共用同一份节点序列。
 *
 * 脏段取第 0 段只是形式：片段不在正文流里，损伤区间是空的，正文不会因此重排
 * （见 Impl::commitSteps）。文本没变时命令仍然提交一次，由修订哈希判成"没改"。
 */
bool EditCommand::setHeaderFooter(HfVariant variant, bool footer, const std::string& text,
                                  const Length& distance, bool create_empty) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const doc::Doc& d = doc();
    if (!d.root || d.root->children.empty()) return false;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return false;
    const auto* cur = std::get_if<SectionSpec>(&sec->payload);
    if (cur == nullptr) return false;
    const int v = static_cast<int>(variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return false;

    SetHeaderFooter s;
    s.section = sec->id;
    s.variant = variant;
    s.footer = footer;
    s.distance = distance;
    s.before = footer ? cur->footers[v] : cur->headers[v];
    s.create_empty = create_empty && text.empty();
    if (!text.empty()) {
        s.content.kind = NodeKind::HeaderFooter;
        s.content.children = nodesFromPlainText(text);
        // 片段的最后一段要有结束标记：纯文本折行只在换行处产出标记（那一枚属于后面那一段），
        //   末尾这一段没有标记的话，片段里就少一位流位置、也少一个正式的段落。
        if (!s.content.children.empty() &&
            s.content.children.back().kind != NodeKind::ParagraphMark) {
            NodeSpec end;
            end.kind = NodeKind::ParagraphMark;
            s.content.children.push_back(std::move(end));
        }
    }
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), 0)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 改第一节的纸张与页边距。脏段取第 0 段：它们决定整篇的页度量，没有更窄的影响面。
 */
bool EditCommand::setSectionPaper(const Paper& paper, const SectionMargins& margins) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    const doc::Doc& d = doc();
    if (!d.root || d.root->children.empty()) return false;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return false;
    const auto* cur = std::get_if<SectionSpec>(&sec->payload);
    if (cur == nullptr) return false;
    if (cur->paper == paper && cur->margins == margins) return true;

    SectionSpec next = *cur;
    next.paper = paper;
    next.margins = margins;
    SetSectionSpec s;
    s.id = sec->id;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), 0)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

/**
 * 改第一节的页码格式、起始页码与重新编号开关。脏段取第 0 段：页码改的是全篇的页脚标签。
 */
bool EditCommand::setPageNumbering(const PageNumbering& numbering) {
    if (!hasFlow()) return false;
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (numbering.start < 1 || numbering.start > 9999) {
        noteBlocked(doc::BlockReason::OutOfRange, "起始页码要在 1 到 9999 之间");
        return false;
    }
    const doc::Doc& d = doc();
    if (!d.root || d.root->children.empty()) return false;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return false;
    const auto* cur = std::get_if<SectionSpec>(&sec->payload);
    if (cur == nullptr) return false;
    if (cur->numbering == numbering) return true;

    SectionSpec next = *cur;
    next.numbering = numbering;
    SetSectionSpec s;
    s.id = sec->id;
    s.spec = next;
    s.before = *cur;
    std::vector<Step> steps;
    steps.push_back(Step{s});
    pending_before_ = pos().selection();
    pending_after_ = pos().selection();
    if (!commit(std::move(steps), 0)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

}  // namespace heditor
