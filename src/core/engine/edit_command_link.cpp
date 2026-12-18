/**
 * 超链接与书签的命令层实现。
 *
 * 链接是文本节点上的字符标记（不新增容器）：改选区时按两端切分文本节点，段落标记不挂链接，
 *   所以链接天然不跨段；书签是零宽原子节点，插入与删除各是一条结构步骤。
 */
#include "core/engine/edit_command.h"
#include "core/engine/edit_command_util.h"

#include "core/doc/api/subtree.h"
#include "core/engine/link_scan.h"
#include "core/utils/api/utf8.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <variant>

namespace heditor {

using namespace detail;

namespace {

/**
 * 造一段待插入的文本节点描述。
 * @param text 正文码点
 * @param marks 字符标记
 * @param style 样式引用
 * @return 子树描述
 */
NodeSpec runSpecOf(std::vector<uint32_t> text, const CharFormat& marks, const std::string& style,
                   bool hidden) {
    NodeSpec spec;
    spec.kind = NodeKind::TextRun;
    spec.hidden = hidden;
    spec.text = std::move(text);
    spec.marks = marks;
    spec.styleRef = style;
    return spec;
}

/**
 * 链接目标是否可用：非空且不含控制字符与换行。
 * @param target 目标
 * @return true = 可用
 */
bool linkTargetOk(const std::string& target) {
    if (target.empty()) return false;
    for (unsigned char ch : target) {
        if (ch < 0x20 || ch == 0x7f) return false;
    }
    return true;
}

/**
 * 书签名是否可用：非空、不含空白与控制字符。
 * @param name 名字
 * @return true = 可用
 */
bool bookmarkNameOk(const std::string& name) {
    if (name.empty()) return false;
    for (unsigned char ch : name) {
        if (ch <= 0x20 || ch == 0x7f) return false;
    }
    return true;
}

/**
 * 纯文本里有没有换行或制表符：链接文字不进段落结构，这两类字符不接受。
 * @param text 文本
 * @return true = 含换行或制表符
 */
bool hasFlowBreak(const std::string& text) {
    return text.find_first_of("\r\n\t") != std::string::npos;
}

}  // namespace

bool EditCommand::writeLinkOnRange(FlowPos from, FlowPos to, const std::optional<std::string>& link,
                                   const Range& before, const Range& after) {
    if (!hasFlow()) return false;
    if (from < 0 || to <= from || to > flowIndex().size()) return false;
    const doc::FlowIndex& idx = flowIndex();
    std::vector<Step> steps;
    std::function<void(const doc::Ref&)> walk = [&](const doc::Ref& n) {
        if (!n) return;
        if (n->kind == NodeKind::TextRun) {
            int f = 0;
            int e = 0;
            if (!idx.intervalOf(n->id, &f, &e) || e <= from || f >= to) return;
            const auto& rp = std::get<doc::RunPayload>(n->payload);
            CharFormat next = rp.marks;
            if (link.has_value()) {
                next.link = *link;
            } else {
                // 空串是"显式取消"这一档（三态里的取消），比 reset 更能挡住样式层再继承回来。
                next.link = std::string();
            }
            if (next == rp.marks) return;
            const int len = static_cast<int>(rp.text.size());
            const int lo = std::min(std::max(0, static_cast<int>(from) - f), len);
            const int hi = std::min(std::max(0, static_cast<int>(to) - f), len);
            const doc::Text& t = rp.text;
            const int keep = (hi < len) ? hi : lo;
            SetRun s;
            s.id = n->id;
            s.text.assign(t.begin() + keep, t.end());
            s.marks = (hi < len) ? rp.marks : next;
            s.styleRef = rp.style;
            s.beforeText = rp.text.toVector();
            s.before = rp.marks;
            s.beforeStyleRef = rp.style;
            steps.push_back(Step{s});
            if (lo > 0) {
                InsertNode head;
                head.at_flow = f;
                head.subtree = runSpecOf(std::vector<uint32_t>(t.begin(), t.begin() + lo), rp.marks,
                                         rp.style, n->hidden);
                steps.push_back(Step{head});
            }
            if (hi < len) {
                InsertNode mid;
                mid.at_flow = f + lo;
                mid.subtree = runSpecOf(std::vector<uint32_t>(t.begin() + lo, t.begin() + hi), next,
                                        rp.style, n->hidden);
                steps.push_back(Step{mid});
            }
            return;
        }
        for (const doc::Ref& c : n->children) walk(c);
    };
    walk(doc().root);
    if (steps.empty()) return false;
    pending_before_ = before;
    pending_after_ = after;
    if (!commit(std::move(steps), pos().blockForFlow(from))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    return true;
}

bool EditCommand::setLink(const std::string& target, const std::string& text) {
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!hasFlow()) return false;
    if (!linkTargetOk(target)) {
        noteBlocked(doc::BlockReason::ModelRefused, "链接目标不能为空或含控制字符");
        return false;
    }
    if (hasFlowBreak(text)) {
        noteBlocked(doc::BlockReason::NotApplicable, "链接文字不能含换行或制表符");
        return false;
    }
    const Range sel = pos().selection();
    const std::vector<uint32_t> cps = utf8ToCodepoints(text);
    if (!cps.empty()) {
        if (!sel.empty()) {
            // 选区 + 新文字：删掉选区再插入带链接的文字，一次提交。
            const SelectionErase plan = planEraseSelection();
            if (plan.blocked || plan.steps.empty()) return false;
            InsertText s;
            s.at = plan.at;
            s.cps = cps;
            s.marks = marksAtSelectionStart(sel.begin(), sel.end(), &s.styleRef);
            s.marks.link = target;
            const FlowPos after = plan.at + static_cast<FlowPos>(cps.size());
            std::vector<Step> steps = plan.steps;
            steps.push_back(Step{s});
            pending_before_ = Range{};
            pending_after_ = Range{};
            pending_before_ = plan.before;
            pending_after_ = Range{after, after};
            if (!commit(std::move(steps), pos().blockForFlow(plan.at))) {
                noteBlocked(doc::BlockReason::HostRefused);
                return false;
            }
            pos().setCaretAtFlow(after);
            return true;
        }
        const FlowPos at = pos().position().flow;
        const FlowPos landing = pos().snapFlowToCluster(at);
        if (const doc::EditCheck chk = policyAtFlow(landing); !chk.allowed) {
            noteBlocked(chk);
            return false;
        }
        std::vector<uint32_t> typed;
        if (!filterTypedText(landing, cps, &typed)) {
            noteBlocked(doc::BlockReason::NotEditable);
            return false;
        }
        InsertText s;
        s.at = landing;
        s.cps = typed;
        s.marks = marksAtFlow(landing, &s.styleRef);
        s.marks.link = target;
        const FlowPos after = landing + static_cast<FlowPos>(typed.size());
        pending_before_ = Range{landing, landing};
        pending_after_ = Range{after, after};
        std::vector<Step> steps;
        steps.push_back(Step{s});
        if (!commit(std::move(steps), pos().blockForFlow(landing))) {
            noteBlocked(doc::BlockReason::HostRefused);
            return false;
        }
        pos().setCaretAtFlow(after);
        return true;
    }
    if (!sel.empty()) {
        return writeLinkOnRange(sel.begin(), sel.end(), target, sel, sel);
    }
    const FlowPos caret = pos().position().flow;
    const std::vector<LinkExtent> extents = collectLinkExtents(doc(), flowIndex());
    const LinkExtent* ex = linkExtentAt(extents, caret);
    if (ex == nullptr) {
        noteBlocked(doc::BlockReason::NotApplicable, "光标处没有链接");
        return false;
    }
    const Range keep{caret, caret};
    return writeLinkOnRange(ex->from, ex->to, target, keep, keep);
}

bool EditCommand::removeLink() {
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!hasFlow()) return false;
    const Range sel = pos().selection();
    if (!sel.empty()) {
        return writeLinkOnRange(sel.begin(), sel.end(), std::nullopt, sel, sel);
    }
    const FlowPos caret = pos().position().flow;
    const std::vector<LinkExtent> extents = collectLinkExtents(doc(), flowIndex());
    const LinkExtent* ex = linkExtentAt(extents, caret);
    if (ex == nullptr) {
        noteBlocked(doc::BlockReason::NotApplicable, "光标处没有链接");
        return false;
    }
    const Range keep{caret, caret};
    return writeLinkOnRange(ex->from, ex->to, std::nullopt, keep, keep);
}

bool EditCommand::insertBookmark(const std::string& name) {
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!hasFlow()) return false;
    if (!view_.story.isBody()) {
        noteBlocked(doc::BlockReason::NotApplicable, "书签只在正文里管理");
        return false;
    }
    if (!bookmarkNameOk(name)) {
        noteBlocked(doc::BlockReason::ModelRefused, "书签名字不能为空或含空白");
        return false;
    }
    const std::vector<BookmarkHit> all = collectBookmarks(doc());
    for (const BookmarkHit& h : all) {
        if (h.name != name) continue;
        if (flowIndex().intervalOf(h.id, nullptr, nullptr)) {
            noteBlocked(doc::BlockReason::ModelRefused, "书签名字已存在");
            return false;
        }
    }
    const FlowPos at = pos().selection().begin();
    if (const doc::EditCheck chk = policyAtFlow(at); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    NodeSpec node;
    node.kind = NodeKind::Bookmark;
    node.bookmark = BookmarkSpec{name};
    return commitInsert(at, node, at + 1);
}

bool EditCommand::removeBookmark(const std::string& name) {
    if (mode() != EditMode::Document) {
        noteModeBlocked();
        return false;
    }
    if (!hasFlow()) return false;
    if (!view_.story.isBody()) {
        noteBlocked(doc::BlockReason::NotApplicable, "书签只在正文里管理");
        return false;
    }
    const std::vector<BookmarkHit> all = collectBookmarks(doc());
    FlowPos lo = -1;
    FlowPos hi = -1;
    for (const BookmarkHit& h : all) {
        if (h.name != name) continue;
        if (!flowIndex().intervalOf(h.id, &lo, &hi)) continue;
        break;
    }
    if (lo < 0) {
        noteBlocked(doc::BlockReason::NotApplicable, "书签不存在");
        return false;
    }
    const Range sel = pos().selection();
    const auto mapFlow = [&](FlowPos p) -> FlowPos {
        if (p <= lo) return p;
        if (p >= hi) return p - 1;
        return lo;
    };
    const Range mapped{mapFlow(sel.anchor), mapFlow(sel.focus)};
    RemoveNode r;
    r.at_flow = lo;
    r.at = flowIndex().posAt(lo);
    std::vector<Step> steps;
    steps.push_back(Step{r});
    pending_before_ = sel;
    pending_after_ = mapped;
    if (!commit(std::move(steps), pos().blockForFlow(lo))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    if (!pos().setSelection(mapped)) pos().setCaretAtFlow(mapped.focus);
    return true;
}

}  // namespace heditor
