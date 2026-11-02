/**
 * 用步骤改修订：判据的坐标只有流位置。
 *
 * 修订层没有"第几段第几个字"这个坐标 —— 它的位置只有两种：节点级位置与流位置。判据里
 *   出现段号，就是每次读都要先把段号翻成流位置，而翻错时的症状是"改到了别处"，断言照样
 *   绿。这里把输入统一成流位置：一条命令拼一条步骤，交给生产那条路（applySteps）执行。
 *
 * 每个函数只做"拼步骤 + applySteps"，校验、规范化、哈希都还是那一套，没有旁路。
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "core/doc/api/control_spec.h"
#include "core/doc/api/document.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/step_types.h"
#include "core/doc/api/steps.h"
#include "core/doc/api/subtree.h"
#include "core/doc/document.h"

namespace testedit {

using namespace heditor;
using namespace heditor::doc;

/**
 * 流位置的个数：最后一个合法位置加一。
 * @param doc 修订
 * @param vis 可见性口径
 * @returns 流位置个数
 */
inline int flowSize(const Doc& doc, FlowVisibility vis) { return FlowIndex(doc, vis).size(); }

/**
 * 所有段落标记的流位置，按文档顺序。
 *
 * 删段标记（合并两段）要说清删哪一枚，而标记本身没有"第几段"可数 —— 位置就是它的身份。
 * @param doc 修订
 * @param vis 可见性口径
 * @returns 标记的流位置
 */
inline std::vector<FlowPos> markFlows(const Doc& doc, FlowVisibility vis) {
    std::vector<FlowPos> out;
    const FlowIndex idx(doc, vis);
    for (FlowPos at = 0; at < idx.size(); ++at) {
        const Pos p = idx.posAt(at);
        const Node* n = findNode(doc, p.container);
        if (n != nullptr && isParagraphMark(n->kind) && p.offset == 0) out.push_back(at);
    }
    return out;
}

namespace detail {

/**
 * 深度优先找正文为 text 的文本节点。
 * @param node 子树根
 * @param text 要找的正文
 * @returns 节点号；找不到为无效值
 */
inline NodeId findRun(const Ref& node, const std::u32string& text) {
    if (node->kind == NodeKind::TextRun) {
        const RunPayload& run = std::get<RunPayload>(node->payload);
        if (run.text.size() == text.size() &&
            std::equal(run.text.begin(), run.text.end(), text.begin())) {
            return node->id;
        }
    }
    for (const Ref& child : node->children) {
        const NodeId got = findRun(child, text);
        if (got != kInvalidNodeId) return got;
    }
    return kInvalidNodeId;
}

}  // namespace detail

/**
 * 写着这段文字的文本节点在流里的位置。
 *
 * 表格格、控件内容这类结构里的落点用它表达：判据说的是"这段文字所在的地方"，而不是
 *   "第几段第几个字"。文字要在文档里唯一，否则命中的是第一处。
 * @param doc 修订
 * @param vis 可见性口径
 * @param text 这段文字的正文
 * @param cp 这段文字内的第几个码点
 * @returns 流位置；找不到为 -1
 */
inline FlowPos flowOfText(const Doc& doc, FlowVisibility vis, const std::u32string& text,
                          int cp = 0) {
    const NodeId id = detail::findRun(doc.root, text);
    if (id == kInvalidNodeId) return -1;
    return FlowIndex(doc, vis).flowAt(Pos{id, cp});
}

/**
 * 第一个码点所在的流位置。
 *
 * 只删字的那类判据用它定位：按位置盲删会压到段落标记上，那等于顺手合并两段，
 *   而判据本来只想删一个字。
 * @param doc 修订
 * @param vis 可见性口径
 * @returns 流位置；整篇没有文本时为 -1
 */
inline FlowPos firstTextFlow(const Doc& doc, FlowVisibility vis) {
    const FlowIndex idx(doc, vis);
    for (FlowPos at = 0; at + 1 < idx.size(); ++at) {
        const Pos p = idx.posAt(at);
        const Node* n = findNode(doc, p.container);
        if (n != nullptr && isText(n->kind)) return at;
    }
    return -1;
}

/**
 * 在流位置上插入一段文本。
 * @param doc 修订
 * @param vis 可见性口径
 * @param at 流位置
 * @param text 要插入的文字
 * @returns 提交结果
 */
inline EditResult insertTextAt(const Doc& doc, FlowVisibility vis, FlowPos at,
                               const std::u32string& text) {
    InsertText st;
    st.at = at;
    for (char32_t c : text) st.cps.push_back(static_cast<uint32_t>(c));
    return applySteps(doc, {Step{st}}, vis);
}

/**
 * 一步"在某处插一段文字"，给要多步同批提交的调用方。
 * @param at 流位置
 * @param text 文字
 * @returns 步骤
 */
inline Step textStep(FlowPos at, const std::u32string& text) {
    InsertText st;
    st.at = at;
    for (char32_t c : text) st.cps.push_back(static_cast<uint32_t>(c));
    return Step{st};
}

/**
 * 删掉流区间 [begin, end)。
 * @param doc 修订
 * @param vis 可见性口径
 * @param begin 区间起点（含）
 * @param end 区间终点（不含）
 * @returns 提交结果
 */
inline EditResult eraseAt(const Doc& doc, FlowVisibility vis, FlowPos begin, FlowPos end) {
    DeleteRange st;
    st.begin = begin;
    st.end = end;
    return applySteps(doc, {Step{st}}, vis);
}

/**
 * 在流位置上插一枚段落标记（回车分段）。
 * @param doc 修订
 * @param vis 可见性口径
 * @param at 流位置
 * @returns 提交结果
 */
inline EditResult splitAt(const Doc& doc, FlowVisibility vis, FlowPos at) {
    InsertParaMark st;
    st.at = at;
    return applySteps(doc, {Step{st}}, vis);
}

/**
 * 删掉流位置上的那枚段落标记（两段并成一段）。
 * @param doc 修订
 * @param vis 可见性口径
 * @param at 段落标记的流位置
 * @returns 提交结果
 */
inline EditResult removeMarkAt(const Doc& doc, FlowVisibility vis, FlowPos at) {
    RemoveParaMark st;
    st.at = at;
    return applySteps(doc, {Step{st}}, vis);
}

namespace detail {

/**
 * 新造出来的那个控件节点。
 * @param node 子树根
 * @param since 这次提交之前的水位
 * @returns 节点号；没有为无效值
 */
inline NodeId newestControl(const Ref& node, NodeId since) {
    if (node->id >= since && node->kind == NodeKind::ContentControl) return node->id;
    for (const Ref& child : node->children) {
        const NodeId got = newestControl(child, since);
        if (got != kInvalidNodeId) return got;
    }
    return kInvalidNodeId;
}

}  // namespace detail

/**
 * 在流位置上插一个内容控件。
 *
 * 控件是行内容器：落点就在流位置上，不切断段落。子树按记录现造（内容就是 label），
 *   与命令层拼出来的那棵同形。
 * @param doc 修订
 * @param vis 可见性口径
 * @param at 流位置
 * @param spec 控件记录
 * @param label 控件内容
 * @param created 写回：新控件节点号
 * @returns 提交结果
 */
inline EditResult insertControlAt(const Doc& doc, FlowVisibility vis, FlowPos at,
                                  const ControlSpec& spec, const std::u32string& label,
                                  NodeId* created = nullptr) {
    NodeSpec node;
    node.kind = NodeKind::ContentControl;
    node.control = spec;
    if (!label.empty()) {
        NodeSpec run;
        run.kind = NodeKind::TextRun;
        for (char32_t c : label) run.text.push_back(static_cast<uint32_t>(c));
        node.children.push_back(std::move(run));
    }
    InsertNode st;
    st.at_flow = at;
    st.subtree = std::move(node);
    const NodeId before = doc.next_id;
    const EditResult r = applySteps(doc, {Step{st}}, vis);
    if (r.ok && created != nullptr) *created = detail::newestControl(r.doc.root, before);
    return r;
}

/**
 * 改一个控件的隐藏位。
 *
 * 隐藏位落在节点上而不是记录里：呈现态的流位置换算要看它（隐藏子树整棵不在流里）。
 * @param doc 修订
 * @param vis 可见性口径
 * @param id 控件节点号
 * @param hidden 隐藏还是显示
 * @returns 提交结果
 */
inline EditResult setControlHidden(const Doc& doc, FlowVisibility vis, NodeId id, bool hidden) {
    SetControlProp st;
    st.id = id;
    st.prop = ControlProp::Hidden;
    st.value = hidden;
    st.before = false;
    return applySteps(doc, {Step{st}}, vis);
}

}  // namespace testedit
