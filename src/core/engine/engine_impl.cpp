/**
 * 引擎实现面里那些签名带内部类型的函数。
 *
 * 为什么单独一个文件：commitSteps 的参数是 std::vector<Step>，Step 定义在 edit_command.h，
 *   属于 engine 的内部头。门面头里不能出现它，所以这个方法只能定义在 Impl 上，而 Impl
 *   的完整定义只在 engine_impl.h 里。
 *
 * 这个文件里的函数体内直接写成员名（它们就是 Impl 的成员）；要调门面的公开入口或门面
 *   那侧的私有步骤时经 owner-> 转回去。
 */
#include "core/engine/engine_impl.h"

#include <algorithm>

namespace heditor {

const HfFragment* EditorEngine::Impl::fragmentOf(doc::StoryId story) const {
    // 静态空片段：没有内容的流也要有一份可指的东西，否则视图里就得为 nullptr 再写一遍分支。
    static const HfFragment kEmpty;
    if (story.isBody()) return nullptr;
    const int v = static_cast<int>(story.variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return &kEmpty;
    return story.kind == doc::StoryKind::Header ? &hf_.headers[v] : &hf_.footers[v];
}

const StoryContent& EditorEngine::Impl::activeContent() const {
    const HfFragment* f = fragmentOf(story_);
    return f == nullptr ? body_ : f->content;
}

float EditorEngine::Impl::activeDyPt() const {
    const HfFragment* f = fragmentOf(story_);
    return f == nullptr ? 0.0f : f->dy_pt;
}

bool EditorEngine::Impl::setStory(doc::StoryId story) {
    if (story == story_) return false;
    if (!story.isBody()) {
        const HfFragment* f = fragmentOf(story);
        // 没有内容就没有位置可放：进不去，而不是进到一条空流里、光标无处可落。
        if (f == nullptr || f->root == kInvalidNodeId || !f->content.flow.has_value()) return false;
    }
    const int from = doc::storySlot(story_);
    if (from >= 0) caret_stash_[from] = caret_;
    story_ = story;
    const int to = doc::storySlot(story);
    if (to >= 0) caret_ = caret_stash_[to];
    // 视图按新流重绑之后才能夹位置：夹的是这条流的长度。
    owner->refreshViews();
    const Range r = caret_.selection();
    caret_.setSelection(Range{caret_.clampFlow(r.anchor), caret_.clampFlow(r.focus)});
    return true;
}

bool EditorEngine::Impl::commitSteps(std::vector<Step> steps, int dirty_para,
                                     Range selection_before, Range selection_after,
                                     doc::MergeRun merge, doc::StoryId story) {
    if (!loaded_ || !session_) return false;
    // 旧修订与旧产物一一对应：投影复用要按它们的差算损伤区间。Doc 是不可变的，
    //   拷贝只是一个引用计数（未改的子树与新的那份共享）。
    const FlowVisibility vis = owner->flowVisibility();
    const DocumentSession::CommitOutcome outcome = session_.commitSteps(
        steps, vis, merge,
        doc::SelectionSnapshot{static_cast<int>(selection_before.anchor),
                               static_cast<int>(selection_before.focus), story},
        doc::SelectionSnapshot{static_cast<int>(selection_after.anchor),
                               static_cast<int>(selection_after.focus), story});
    if (!outcome.applied.ok) return false;
    if (!outcome.applied.changed) return true;  // 什么都没改：不占撤销栈，也不白跑一次重建
    const doc::Damage& dmg = outcome.damage;
    owner->rebuildProjection(&dmg.range);
    // 起点取两者更早的那个：dirty_para 是命令层按编辑计划算的落点，damage.lo 是内容上
    //   第一处真实差异 —— 计划可能比差异更早（保守），反过来不该发生，取小就是安全的。
    //   右端只有损伤区间知道，交给后缀复用当"被换掉几段"。
    // 损伤区间空 = 这一批步骤没有动到任何正文块（页眉页脚这类不在块流里的内容）。
    //   这时不能落"从第 0 段起脏"：正文一个字节都没变，重排它只是白花一次排版。
    if (!dmg.range.empty()) {
        owner->markLayoutDirtyRange(std::min(dirty_para, dmg.range.lo), dmg.range.hi);
    } else if (!story.isBody()) {
        // 改的是页眉页脚：正文一个块都没动，但这一份片段的内容、流索引与落页位移都变了。
        //   重排它自己，再把视图重绑一次 —— 指针没换对象，可 origin_y 与流里的位置换了。
        owner->refreshHeaderFooter();
        // 内容变高/变矮会改正文的可排范围：那种情况正文必须整篇重排（页眉撑高挤压正文）。
        if (owner->markBodyDirtyIfBandsChanged()) owner->relayout();
        owner->refreshViews();
    }
    // 页面设置也是一步：文档里的纸张变了就按它重排，否则屏幕按新纸、文档按旧纸。
    if (owner->adoptPageFromDocument()) owner->markAllLayoutDirty();
    return true;
}

}  // namespace heditor
