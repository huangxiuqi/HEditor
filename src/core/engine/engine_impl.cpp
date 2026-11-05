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

bool EditorEngine::Impl::commitSteps(std::vector<Step> steps, int dirty_para,
                                     Range selection_before, Range selection_after,
                                     doc::MergeRun merge) {
    if (!loaded_ || !session_) return false;
    // 旧修订与旧产物一一对应：投影复用要按它们的差算损伤区间。Doc 是不可变的，
    //   拷贝只是一个引用计数（未改的子树与新的那份共享）。
    const FlowVisibility vis = owner->flowVisibility();
    const DocumentSession::CommitOutcome outcome =
        session_.commitSteps(steps, vis, merge,
                             doc::SelectionSnapshot{static_cast<int>(selection_before.anchor),
                                                    static_cast<int>(selection_before.focus)},
                             doc::SelectionSnapshot{static_cast<int>(selection_after.anchor),
                                                    static_cast<int>(selection_after.focus)});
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
    }
    // 页面设置也是一步：文档里的纸张变了就按它重排，否则屏幕按新纸、文档按旧纸。
    if (owner->adoptPageFromDocument()) owner->markAllLayoutDirty();
    return true;
}

}  // namespace heditor
