/**
 * 会话层的实现。
 *
 * 这里只做"把一批步骤换成新修订、压一份旧值、清重做栈"：落点、规范化与哈希全在 doc 的
 * 步骤层，会话一条都不重算。
 */
#include "core/doc/api/session.h"

#include "core/doc/api/steps.h"

namespace heditor::doc {

Session::Session(Doc doc, int limit) : doc_(std::move(doc)), limit_(limit < 0 ? 0 : limit) {}

void Session::setLimit(int limit) {
    limit_ = limit < 0 ? 0 : limit;
    if (limit_ <= 0) return;
    while (static_cast<int>(undo_.size()) > limit_) undo_.erase(undo_.begin());
    while (static_cast<int>(selection_undo_.size()) > limit_) {
        selection_undo_.erase(selection_undo_.begin());
    }
}

void Session::pushUndo(Doc doc) {
    undo_.push_back(std::move(doc));
    // 超出上限时丢最旧的一份。丢的是"更早的状态"，不是"某一步的逆操作"：
    // 撤销仍然一步步往回走，只是走不到最开头了。
    if (static_cast<int>(undo_.size()) > limit_) {
        undo_.erase(undo_.begin());
        if (!selection_undo_.empty()) selection_undo_.erase(selection_undo_.begin());
    }
}

void Session::recordSelection(SelectionSnapshot before, SelectionSnapshot after, bool merged) {
    if (merged && !selection_undo_.empty()) {
        selection_undo_.back().after = after;
        return;
    }
    selection_undo_.push_back(SelectionStep{before, after});
    selection_redo_.clear();
    if (static_cast<int>(selection_undo_.size()) > limit_) {
        selection_undo_.erase(selection_undo_.begin());
    }
}

bool Session::undoSelection(SelectionSnapshot* out) {
    if (selection_undo_.empty()) return false;
    const SelectionStep step = selection_undo_.back();
    selection_undo_.pop_back();
    selection_redo_.push_back(step);
    if (out != nullptr) *out = step.before;
    return true;
}

bool Session::redoSelection(SelectionSnapshot* out) {
    if (selection_redo_.empty()) return false;
    const SelectionStep step = selection_redo_.back();
    selection_redo_.pop_back();
    selection_undo_.push_back(step);
    if (out != nullptr) *out = step.after;
    return true;
}

Applied Session::applySteps(const std::vector<Step>& steps, FlowVisibility vis, MergeRun merge,
                            StoryId story) {
    Applied out;
    if (steps.empty()) {
        out.ok = true;
        return out;
    }
    // 限定到命名空间：Session 自己的 applySteps 会把同名函数藏起来。
    const EditResult r = ::heditor::doc::applySteps(doc_, steps, vis, story);
    if (!r.ok) {
        out.error = r.error;
        return out;
    }
    out.ok = true;
    if (r.doc.lo == doc_.lo && r.doc.hi == doc_.hi) return out;
    // 连续拖拽只压一份旧修订：后续帧不写撤销栈，撤销一下直接回到拖拽开始之前 ——
    //   否则一次拖拽会留下几十步，用户要按几十次撤销。
    const bool merge_in = (merge == MergeRun::Continue) && last_merged_;
    if (!merge_in) pushUndo(doc_);
    last_merged_ = (merge != MergeRun::None);
    doc_ = r.doc;
    redo_.clear();
    ++generation_;
    out.changed = true;
    out.merged = merge_in;
    return out;
}

bool Session::adoptDerived(Doc next) {
    // 派生量（域缓存）不进内容哈希，所以不能拿哈希判断"换没换"：比根节点是不是同一份。
    if (!next.root || next.root == doc_.root) return false;
    doc_ = std::move(next);
    return true;
}

bool Session::undo() {
    if (undo_.empty()) return false;
    // 撤销之后"上一次提交"已经不在栈顶了，再合并会把两步并成一步错的历史。
    last_merged_ = false;
    redo_.push_back(std::move(doc_));
    doc_ = undo_.back();
    undo_.pop_back();
    ++generation_;
    return true;
}

bool Session::redo() {
    if (redo_.empty()) return false;
    last_merged_ = false;
    pushUndo(doc_);
    doc_ = redo_.back();
    redo_.pop_back();
    ++generation_;
    return true;
}

}  // namespace heditor::doc
