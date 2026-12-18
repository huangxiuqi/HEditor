/**
 * 命令层的实现：一次编辑怎么变成一条事务（声明与边界见 edit_command.h）。
 *
 * 插入与删除先过落点判定（policyAt / policyErase），再按字素簇吸附；跨段编辑（分段、合并）
 * 与结构操作（删控件、改控件属性）走同一条"造事务 → 交出去"的路 —— 于是撤销、重排、重绘、
 * 记账自动一致，不必另开一条特权通道。
 */
#include "core/engine/edit_command.h"
#include "core/engine/edit_command_util.h"

#include "core/doc/api/subtree.h"
#include "core/doc/api/table_grid.h"
#include "core/engine/control_spans.h"
#include "core/engine/structure_index.h"
#include "core/utils/api/utf8.h"

#include <functional>
#include <variant>

namespace heditor {

using namespace detail;

const ControlIndex* EditCommand::controlIndex() const {
    return (view_.structure != nullptr) ? &view_.structure->controls : nullptr;
}

/**
 * 落点判定：走模型层的能力表（树 + 流位置）。
 * 六个编辑入口与四个光标入口都调它，免得十来处各写一遍。
 */
doc::EditCheck EditCommand::policyAtFlow(FlowPos f) const {
    if (f < 0) return doc::EditCheck{false, doc::BlockReason::OutOfRange, "落点不在文档流里"};
    return doc::canEditAt(doc(), mode(), f, view_.story);
}

doc::EditCheck EditCommand::policyErase(FlowPos from, FlowPos to) const {
    // 端点由 clusterPrevFlow / clusterCeilFlow 给：两端都不含括号，也不会跨块 ——
    //   跨段的删除是"合并"，那是另一条命令，不从这里走。
    if (from < 0 || to <= from)
        return doc::EditCheck{false, doc::BlockReason::NotApplicable, "删除区间不成立"};
    return doc::canEditRange(doc(), mode(), Range{from, to}, view_.story);
}

bool EditCommand::insertCodepointsAtFlow(FlowPos at, const std::vector<uint32_t>& cps) {
    if (cps.empty() || at < 0 || !hasFlow()) return false;
    // 换行不能进段文本：段落边界只由段落标记表达，塞进一个 U+000A 会让段号出现两套算法
    //   （按块取与按分隔符切），同一份文档给出不同的段数。吃字符串的公开入口已经在
    //   含换行时折成节点，走到这里的换行只剩非法调用，整批拒绝。
    if (std::any_of(cps.begin(), cps.end(), [](uint32_t cp) { return cp == '\n' || cp == '\r'; })) {
        noteBlocked(doc::BlockReason::NotEditable);
        return false;
    }
    // 落点就是光标（打字与缩进都走这里）而选区非空：这一次输入是"替换选中内容"。
    //   落到别处的插入（程序化插入）不动选区 —— 那种调用的坐标是按调用时的文档算出来
    //   的，删掉一段会让它整批一起过期。
    if (at == pos().position().flow && pos().hasSelection()) return replaceSelectionWithText(cps);
    // 插入前必须吸附：否则一串 e + U+0301 中间被插进字符，基字与标记就分家了。
    //   判定用的位置与真正落笔的位置必须是同一个，所以吸附先做、判定后做。
    const FlowPos landing = pos().snapFlowToCluster(at);
    if (const doc::EditCheck chk = policyAtFlow(landing); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    // 落点判定过了，再看这个控件收不收这些字：数值字段把非数字挡在入口，
    //   一个都没留下时按"这一下没成立"返回（不静默地吞掉整次输入）。
    std::vector<uint32_t> typed;
    if (!filterTypedText(landing, cps, &typed)) {
        noteBlocked(doc::BlockReason::NotEditable);
        return false;
    }
    InsertText s;
    s.at = landing;
    s.cps = typed;
    // 沿用落点左侧的字符格式：否则在粗体字中间敲出来的字不是粗的。
    s.marks = marksAtFlow(landing, &s.styleRef);
    std::vector<Step> steps;
    const FlowPos after = landing + static_cast<FlowPos>(typed.size());
    pending_before_ = Range{landing, landing};
    pending_after_ = Range{after, after};
    steps.push_back(Step{s});
    // 段号问位置解析器：它那一条二分是"流位置落在哪一块"的唯一实现。
    if (!commit(std::move(steps), pos().blockForFlow(landing))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    // 落点 = 插入区间的终点，事务里已经算好了（tx.selection_after）—— 直接摆过去，
    //   不再"丢成一个码点偏移再猜侧别"。
    pos().setCaretAtFlow(after);
    return true;
}

bool EditCommand::insertTextAtFlow(FlowPos at, const std::string& utf8) {
    if (!hasFlow() || at < 0) {
        noteBlocked(doc::BlockReason::NotApplicable);
        return false;
    }
    if (!hasLineBreak(utf8)) return insertCodepointsAtFlow(at, utf8ToCodepoints(utf8));
    const std::vector<NodeSpec> nodes = nodesFromPlainText(utf8);
    // 落点正好是光标且有选区：这一次输入是"替换选中内容"，与不含换行时同一条分派。
    //   判等按流位置 —— 同一个 (段, 偏移) 上压着好几个插入点。
    if (at == pos().position().flow && pos().hasSelection()) return pasteNodes(nodes);
    if (const doc::EditCheck chk = policyAtFlow(at); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    return insertNodesAtFlow(at, {}, Range{}, nodes);
}

bool EditCommand::typeTextUtf8(const std::string& utf8) {
    if (!hasLineBreak(utf8)) {
        return insertCodepointsAtFlow(pos().position().flow, utf8ToCodepoints(utf8));
    }
    // 落点就是光标，先把选区删掉再插 —— 与打字替换选中内容同一口径。
    return pasteNodes(nodesFromPlainText(utf8));
}

std::optional<FlowSpan> EditCommand::controlFlowSpan(int index) const {
    if (!hasFlow()) return std::nullopt;
    // 只有索引一条路：索引在构建时就跳过了查不到区间的控件，所以"索引里没有"与
    //   "线性扫也找不到"是同一件事。两套实现并存时，任何一次口径调整都要改两处，
    //   而两条路给出的答案不会互相报警。
    const ControlIndex* idx = controlIndex();
    if (idx == nullptr) return std::nullopt;
    return idx->bracketSpan(index);
}

std::optional<ControlSpanHit> EditCommand::innermostControl(FlowPos f) const {
    if (!hasFlow()) return std::nullopt;
    const ControlIndex* idx = controlIndex();
    if (idx == nullptr) return std::nullopt;
    return idx->innermost(f);
}

bool EditCommand::controlIsEmpty(int index) const {
    const std::optional<FlowSpan> span = controlFlowSpan(index);
    if (!span.has_value()) return false;
    // 容器的两枚边界各占一格，中间什么都没有时区间恰好两格宽。
    return span->hi - span->lo == 2;
}

int EditCommand::controlEndingAt(FlowPos p) const {
    const ControlIndex* idx = controlIndex();
    return idx != nullptr ? idx->endingAt(p) : -1;
}

int EditCommand::controlStartingAt(FlowPos p) const {
    const ControlIndex* idx = controlIndex();
    return idx != nullptr ? idx->startingAt(p) : -1;
}

bool EditCommand::eraseAtomBeside(FlowPos cur, Direction dir) {
    if (!hasFlow() || cur < 0) return false;
    const FlowPos f = dir == Direction::Left ? (cur - 1) : cur;
    if (f < 0 || f >= flowIndex().size()) return false;
    const Pos p = flowIndex().posAt(f);
    const doc::Node* n = doc::findNode(doc(), p.container);
    if (n == nullptr || !isAtom(n->kind) || p.offset != 0) return false;
    if (const doc::EditCheck chk = doc::canEditRange(doc(), mode(), Range{f, f + 1}, view_.story);
        !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    // 表单模式再加一道：整枚原子也必须落在光标所在的那个控件里（相邻字段的情形同
    //   eraseInsideCaretControl 的理由）。
    if (mode() == EditMode::Form && !eraseInsideCaretControl(f, f + 1)) {
        noteBlocked(doc::BlockReason::CrossesControl);
        return false;
    }
    const NodeBuild nb = removeAtomStep(doc(), flowIndex(), f);
    if (!nb.ok) return false;
    std::vector<Step> steps;
    pending_before_ = Range{};
    pending_after_ = Range{};
    // 撤销恢复的是"按键之前光标在哪"（与删控件同一条）：记成原子自己那一格的话，撤销之后
    //   光标会落到原子前面，而按键之前它在后面。
    pending_before_ = Range{cur, cur};
    pending_after_ = Range{f, f};
    steps.push_back(nb.step);
    if (!commit(std::move(steps), pos().blockForFlow(f))) return false;
    pos().setCaretAtFlow(f);
    return true;
}

bool EditCommand::controlIsWholeUnit(int index) const {
    if (index < 0 || index >= static_cast<int>(controlNodeIds().size())) return false;
    const doc::Node* n = doc::findNode(doc(), controlNodeIds()[static_cast<size_t>(index)]);
    if (n == nullptr) return false;
    const auto* spec = std::get_if<ControlSpec>(&n->payload);
    if (spec == nullptr) return false;
    // 判据是"内容不是作者打的字"：值在记录上（选择类、下拉、日期），内容就是它的投影，
    //   删一半再也重建不回来。文本与数值控件的值就在内容里，逐字删是正常编辑。
    //   这条与光标屏障用的不是同一个开关：屏障只管"光标能不能停"，而删除要覆盖
    //   全部生成内容 —— 下拉与日期没有屏障，但同样不该被删成半截。
    return !valueIsText(*spec);
}

bool EditCommand::eraseAtom(NodeId id) {
    if (!hasFlow()) return false;
    FlowPos at = 0;
    FlowPos end = 0;
    if (!flowIndex().intervalOf(id, &at, &end) || end <= at) return false;
    const doc::Node* n = doc::findNode(doc(), id);
    if (n == nullptr || !isAtom(n->kind)) return false;
    if (const doc::EditCheck chk = doc::canEditRange(doc(), mode(), Range{at, at + 1}, view_.story);
        !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    const NodeBuild nb = removeAtomStep(doc(), flowIndex(), at);
    if (!nb.ok) return false;
    std::vector<Step> steps;
    steps.push_back(nb.step);
    // 撤销回到按键之前那一拍的位置（与 eraseAtomBeside 同一条）：原子没了之后
    //   那一格指向的是它右边的内容，与按键前的光标不是一回事。
    pending_before_ = pos().selection();
    pending_after_ = Range{at, at};
    if (!commit(std::move(steps), pos().blockForFlow(at))) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    pos().setCaretAtFlow(at);
    return true;
}

bool EditCommand::eraseWholeUnitBeside(FlowPos cur, Direction dir) {
    if (!hasFlow() || cur < 0) return false;
    const bool left = dir == Direction::Left;
    // 两种相邻：左边那一块的右端就是我、右边那一块的左端就是我。光标停在不可写的内容里
    //   时不算相邻 —— 那里退格是"删不动"，不是"删掉整块"；只有空控件例外，它的内容
    //   退化成一点，那一格既是里面也是两边。
    int ci = left ? controlEndingAt(cur) : controlStartingAt(cur);
    if (ci < 0) {
        const std::optional<ControlSpanHit> hit = innermostControl(cur);
        if (hit.has_value() && controlIsEmpty(hit->control)) ci = hit->control;
    }
    if (ci < 0 || !controlIsWholeUnit(ci)) return false;
    // 有值的下拉 / 日期：这一下先清值，再按一次才删控件。填表的人按退格想删的是
    //   "刚才选的那一项"，一下把整个字段删掉等于丢了一格表单结构。
    if (clearUnitValue(ci)) return true;
    // 删不掉（只读、或者被结构锁挡住）也算"这一下处理过了"：落回后面的逐字删除
    //   就等于把字从一块不可编辑的内容里抠出来。
    removeControl(ci, /*keep_content=*/false, cur);
    return true;
}

bool EditCommand::clearUnitValue(int index) {
    if (index < 0 || index >= static_cast<int>(controlNodeIds().size())) return false;
    const doc::Node* n = doc::findNode(doc(), controlNodeIds()[static_cast<size_t>(index)]);
    if (n == nullptr) return false;
    const auto* spec = std::get_if<ControlSpec>(&n->payload);
    if (spec == nullptr) return false;
    // 只对"值是投影"的两类生效：选择类的记号与标签是作者写的内容，退格该整块删。
    if (dropdownOf(*spec) == nullptr && dateOf(*spec) == nullptr) return false;
    if (spec->value.text.empty()) return false;
    return setControlValue(index, ControlValue{});
}

int EditCommand::soleWholeUnitIn(FlowPos from, FlowPos to) const {
    if (to <= from) return -1;
    for (int i = 0; i < static_cast<int>(controlNodeIds().size()); ++i) {
        if (!controlIsWholeUnit(i)) continue;
        const std::optional<FlowSpan> unit = controlFlowSpan(i);
        if (!unit.has_value()) continue;
        if (unit->lo == from && unit->hi == to) return i;
    }
    return -1;
}

void EditCommand::expandWholeUnits(FlowPos* from, FlowPos* to) const {
    if (from == nullptr || to == nullptr || *to <= *from) return;
    // 反复扫到不再变化：扩出一块可能又与另一块相交（嵌套或紧邻）。
    for (int guard = 0; guard < 64; ++guard) {
        bool grew = false;
        for (int i = 0; i < static_cast<int>(controlNodeIds().size()); ++i) {
            if (!controlIsWholeUnit(i)) continue;
            const std::optional<FlowSpan> unit = controlFlowSpan(i);
            if (!unit.has_value()) continue;
            if (*to <= unit->lo || *from >= unit->hi) continue;  // 不相交
            if (*from > unit->lo) {
                *from = unit->lo;
                grew = true;
            }
            if (*to < unit->hi) {
                *to = unit->hi;
                grew = true;
            }
        }
        if (!grew) return;
    }
}

/**
 * 光标贴着一枚空的控件边界：整枚删掉，删不掉就退到它的开括号左面。
 *
 * 只对空控件调用 —— 有内容时按键删的永远是内容里的一项（见 bracketErase）。
 *   "删不掉"是结构锁（canDoStructureOp 拒绝）那一支：这一下不该落回逐字删除，否则
 *   等于把字从一块不可编辑的内容里抠出来，光标留在原地也像"按键没反应"。
 */
EditCommand::BracketHit EditCommand::dismissControl(int index, FlowPos cur, FlowPos* at) {
    const std::optional<FlowSpan> span = controlFlowSpan(index);
    if (!span.has_value()) return BracketHit::None;
    if (controlIsEmpty(index) && removeControl(index, /*keep_content=*/false, cur))
        return BracketHit::Handled;
    *at = span->lo;
    return BracketHit::MoveOnly;
}

/**
 * 光标贴着控件括号时的四种情形，两个方向共用一份骨架（规则见 .h）。
 *
 * 骨架是"先看贴着的那一格，再沿方向跨过一串括号"：退格往外走、前删往里走，走的是同一个
 *   循环的两个方向。嵌套不是特例 —— 有内容的控件按同一套规则再进一层，这个循环自然就
 *   走到了（参考实现 DCWriterLite 的 DocumentControler.Backspace 也是拿 while 一路进入）。
 *   选"进入"而不是"直接删掉整个内层控件"，是因为后者会把用户没打算删的内容一起带走。
 *
 * 方向差异只有三处，都在下面显式写着：看哪一侧的边界、往哪边跨、以及退格在内容起点
 *   只退出不删（左面就是开括号）而前删在内容末尾跳出去还要接着删（右面还有字）。
 */
EditCommand::BracketHit EditCommand::bracketErase(Direction dir, FlowPos* at) {
    if (at == nullptr || !hasFlow() || controls().empty()) return BracketHit::None;
    *at = -1;
    const bool left = dir == Direction::Left;
    const FlowPos cur = pos().position().flow;

    // 一、光标正贴着控件边界那一格：退格看左面是不是开括号（= 内容起点），
    //   前删先看右面是不是闭括号（= 内容末尾），退一步再看这一格是不是开括号。
    int edge = left ? controlStartingAt(cur - 1) : controlEndingAt(cur + 1);
    if (edge < 0 && !left) edge = controlStartingAt(cur);
    FlowPos p = cur;
    if (edge >= 0) {
        const BracketHit hit = dismissControl(edge, cur, at);
        if (hit == BracketHit::None) return BracketHit::None;
        // 退格停在内容起点：左边就是开括号，没有字可删，只把光标退出去。
        // 前删停在内容末尾：跳出去之后右面还有字，接着往下删。
        if (left || hit == BracketHit::Handled) return hit;
        p = cur + 1;
    }

    // 二、沿方向跨过一串括号，找光标真正能落到的那一格。
    for (int depth = 0; depth < 64; ++depth) {
        if (left) {
            // p 是闭括号右面（= 这个控件刚结束）：有内容就进到内容末尾，空控件就删掉。
            const int ci = controlEndingAt(p);
            if (ci < 0) break;
            if (controlIsEmpty(ci)) {
                const BracketHit hit = dismissControl(ci, cur, at);
                if (hit != BracketHit::None) return hit;
            }
            p -= 1;
            continue;
        }
        // p 是开括号左面（= 这个控件还没开始）：有内容就进到内容起点，空控件就删掉。
        const int ci = controlStartingAt(p);
        if (ci >= 0) {
            if (controlIsEmpty(ci)) {
                const BracketHit hit = dismissControl(ci, cur, at);
                if (hit != BracketHit::None) return hit;
            }
            p += 1;
            continue;
        }
        // p 落在一枚闭括号上：内层控件正好是外层的最后一项，跳出去接着往外找。
        if (controlEndingAt(p + 1) < 0) break;
        p += 1;
    }

    if (p == cur) return BracketHit::None;
    *at = p;
    return BracketHit::MoveThenErase;
}

/**
 * 表单模式的退格 / 前删：只在光标所在控件的内容里动，一格也不越过控件边界。
 *
 * 三条后果必须一起成立，缺一条就会在边界上露出另一种形状：不删控件本身（控件的括号不是
 *   内容）、不把光标带到括号外面（键盘删除不兼职移动）、删到内容尽头就到此为止（不再
 *   退化成合并那一段）。合并仍然放行 —— 控件跨段时那枚段落标记落在内容里，删它是内容
 *   删除；控件之外的那一枚自然被能力表挡掉。
 *
 * @param left true = 退格（删左边），false = 前删（删右边）
 * @return true = 删了
 */
bool EditCommand::eraseInControl(Direction dir) {
    const bool left = dir == Direction::Left;
    const FlowPos cur = pos().position().flow;
    if (const doc::EditCheck chk = doc::canEditAt(doc(), mode(), cur, view_.story); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    // 紧邻的是一枚原子就整枚删掉：原子是内容，与一个字符同类。
    if (eraseAtomBeside(cur, dir)) return true;

    // 块首 / 块末：退化成合并（控件跨段时那枚段落标记落在内容里，删它是内容删除；
    //   控件之外的那一枚自然被能力表挡掉）。
    if (pos().atBlockEdge(cur, /*at_end=*/!left)) {
        return left ? mergeWithPreviousParagraph() : mergeWithNextParagraph();
    }

    // 删的那一段就是流上的两个相邻插入点：左端是前一簇的起点（跨过这一处的括号），
    //   右端是光标自己（前删时是这一簇的上界）。括号不在区间里 —— 它不在两端之间。
    const FlowPos from = left ? pos().clusterPrevFlow(cur) : cur;
    const FlowPos to = left ? cur : pos().clusterCeilFlow(cur);
    if (const doc::EditCheck chk = policyErase(from, to); !chk.allowed) {
        noteBlocked(chk);
        return false;
    }
    // 端点可编辑还不够：两个字段紧挨着时，"光标在 c 的内容起点"与"删的是 b 的最后一个字"
    //   落在同一条流上 —— 判据必须落在光标所在的那个控件里，否则退格会从下一个字段里偷字。
    if (!eraseInsideCaretControl(from, to)) {
        noteBlocked(doc::BlockReason::CrossesControl);
        return false;
    }
    return eraseOnTree(from, to, /*caret_at_end=*/left);
}

/**
 * 表单模式：删除区间 [from, to) 必须落在光标所在的那个控件里。
 *
 * 只判"区间里没有括号"是不够的：两个字段紧挨着时，前一个字段的最后一个字与后一个字段的
 * 第一个字落在同一条流上，span 各归各的，但光标在前者的末尾时退格删的是前者（对），
 * 光标在后者的开头时退格删的仍是前者（错 —— 那是从别的字段里偷字）。
 *
 * @param from 区间起点（含）
 * @param to   区间终点（不含）
 * @return true = 区间在光标所在控件的内容里
 */
bool EditCommand::eraseInsideCaretControl(FlowPos from, FlowPos to) const {
    if (!hasFlow()) return false;
    // "光标在哪个控件里"与落点判据同一个查询面（ControlSpans）—— 两处各写一遍遍历的话，
    //   嵌套时"取最内层"的规则迟早会有一边写反。
    const std::optional<ControlSpanHit> hit = innermostControl(pos().position().flow);
    if (!hit.has_value()) return false;
    const std::optional<FlowSpan> span =
        controlSpanOf(flowIndex(), controlNodeIds()[static_cast<size_t>(hit->control)]);
    if (!span.has_value()) return false;
    // 内容槽是 (lo, hi)：每侧边界恒占一格（画什么由属性定，不按文本长度算），
    //   删除区间只要碰到它们就已经越界。
    return from > span->lo && to < span->hi;
}

/**
 * 选区是不是整个落在同一个控件的内容里（表单模式的选区删除判据）。
 *
 * 判据不是"两端都可编辑"：两端在同一个控件里、中间跨过另一个控件的括号时，按流区间删会
 *   把那对括号一起带走 —— 那是删掉了控件本身，比越过边界更严重。所以逐个控件看"与区间
 *   相交就必须整个包住区间"，嵌套的那些自然也被这一条挡住。
 *
 * @param from 区间起点（含）
 * @param to   区间终点（不含）
 * @return true = 区间没有碰到任何一枚括号
 */
bool EditCommand::rangeWithinOneControl(FlowPos from, FlowPos to) const {
    for (int i = 0; i < static_cast<int>(controlNodeIds().size()); ++i) {
        const std::optional<FlowSpan> span = controlFlowSpan(i);
        if (!span.has_value()) continue;
        if (span->hi <= from || span->lo >= to) continue;
        if (!(span->lo < from && to < span->hi)) return false;
    }
    return true;
}

bool EditCommand::erase(Direction dir) {
    if (blocks().empty()) return false;
    const bool left = dir == Direction::Left;

    // 选区非空时只删选区，不再往同侧多删一个字 —— 这是最容易抄错的一条：抄成
    //   "先折叠选区再删一个字"的症状是用户删掉三个字，却连带把选区前面那个字也吃了。
    const SelectionErase plan = planEraseSelection();
    if (plan.blocked) return false;
    if (plan.handled) return true;
    if (!plan.steps.empty()) return commitErase(plan);
    const FlowPos caret_before = pos().position().flow;

    // 表单模式：一次删除只能发生在光标所在控件的内容里（见 eraseInControl）。
    //   它必须排在括号规则之前 —— 那四条规则的"退到开括号左面""删掉空控件"在文档模式里
    //   成立，在填表时却是把用户带出字段。
    if (mode() == EditMode::Form) return eraseInControl(dir);

    // 紧邻的是一枚原子就整枚删掉（见 eraseAtomBeside）。它排在括号规则之前：两者不会同时
    //   成立，而"那一格是原子"比"光标贴在一枚括号上"更贴近屏幕上看到的那个东西。
    if (eraseAtomBeside(caret_before, dir)) return true;

    // 紧邻的是一整块内容不可写的控件就整块删（见 eraseWholeUnitBeside）。它必须排在括号
    //   规则之前：那四条里有"光标进到内容末尾再删那一项"，对选择类就是"进去删字"。
    if (eraseWholeUnitBeside(caret_before, dir)) return true;

    // 控件边界上的四条规则（见 bracketErase）。这一段必须排在"段边并段"之前：控件跨段时
    //   它的闭括号落在下一段的段首，从段首那条路走会并段，而不是按括号规则处理。
    FlowPos at = -1;
    const BracketHit hit = bracketErase(dir, &at);
    if (hit == BracketHit::Handled) return true;
    if (hit == BracketHit::MoveOnly) {
        if (at >= 0) pos().setCaretAtFlow(at);
        return true;
    }
    if (hit == BracketHit::MoveThenErase && at >= 0) pos().setCaretAtFlow(at);

    const FlowPos cur = pos().position().flow;

    // 块边：退格并进上一段，前删把下一段并进来。策略拒绝时返回 false，与其它被拒编辑
    //   同一口径：宿主据此判断"没变"，光标也不会动；按括号规则搬过光标的那一下同样算变过。
    if (pos().atBlockEdge(cur, /*at_end=*/!left))
        return (left ? mergeWithPreviousParagraph() : mergeWithNextParagraph()) ||
               caret_before != pos().position().flow;

    // 一个簇，不是一个码点：e + U+0301 要一起删（只删 U+0301 会留下孤立的组合重音）。
    const FlowPos from = left ? pos().clusterPrevFlow(cur) : cur;
    const FlowPos to = left ? cur : pos().clusterCeilFlow(cur);
    // 策略：整个删除区间必须落在同一个可编辑控件内 —— 这一条同时挡掉两个方向（从控件外
    //   往里删、从控件里往外删）。
    if (const doc::EditCheck chk = policyErase(from, to); !chk.allowed) {
        noteBlocked(chk);
        // 光标已经搬过了（例如刚按括号规则进入控件）：搬了就是变了，别让宿主跳过重绘。
        return caret_before != pos().position().flow;
    }
    // 退格把光标留在右端（撤销回到被删的那个字后面），前删留在左端。
    return eraseOnTree(from, to, /*caret_at_end=*/left);
}

bool EditCommand::backspace() { return erase(Direction::Left); }

bool EditCommand::deleteForward() { return erase(Direction::Right); }

/**
 * 回车：在光标处把这一段拆成两段（跨段编辑）。
 *
 * 新段的样式复制自原段（字体、字号、书写模式、行距、段后距、颜色、回退链、语言），
 * 只有 page_break_before 刻意清掉：段落分隔符不该附带一次翻页 ——
 * 否则在文档中间按一次回车会把后面整篇推到新页上。
 * 标题段尾回车时新起的空段回到正文（清标题级别），段中拆开的两段都保留标题级别。
 */
bool EditCommand::splitParagraph() {
    if (blocks().empty()) return false;
    // 选区非空时回车是"删掉选区，再在落点分段"。
    const SelectionErase plan = planEraseSelection();
    if (plan.blocked) return false;
    // 删完就往下走，而不是删完即止：回车与退格不同，它要的是"在这里断开"。
    // 已经删过之后，下面任何一步被拒都得报"变过"（consumed）—— 报假会让宿主跳过
    //   重绘，症状是"选中的内容已经没了，屏幕上还留着"。
    const bool consumed = !plan.steps.empty();
    if (consumed && !commitErase(plan)) return false;
    const FlowPos at_flow = pos().snapFlowToCluster(pos().position().flow);
    if (at_flow < 0) {
        noteBlocked(doc::BlockReason::OutOfRange);
        return consumed;
    }
    const int at_para = pos().blockForFlow(at_flow);
    if (at_para < 0 || at_para >= static_cast<int>(blocks().size())) {
        noteBlocked(doc::BlockReason::OutOfRange);
        return consumed;
    }

    // 分段 = 在断点处插入一个段落分隔符，所以判据与"在这里插字"完全相同。
    //   判定用的位置与真正插标记的位置必须是同一个，安全阀也只该有一处。
    if (const doc::EditCheck chk = policyAtFlow(at_flow); !chk.allowed) {
        noteBlocked(chk);
        return consumed;
    }

    // 新标记插在光标处，于是它结束的是前半段：段落属性整体沿用原段（新段必须与原段
    //   同格式），只有一条例外 —— 拆出来的后半段不该跟着强制分页。
    //   后半段由被替代的那枚标记结束，所以那一条例外要落到它身上；原段不带强制
    //   分页时不必动它（那样会平白多出一条内联覆盖）。
    const NodeId mark_a = (at_para < static_cast<int>(blockEntries().size()))
                              ? blockEntries()[static_cast<size_t>(at_para)].src.mark
                              : kInvalidNodeId;
    const doc::Node* mk = doc::findNode(doc(), mark_a);
    ParaFormatPatch patch;
    std::string style_ref;
    CharFormat mark_marks;
    if (mk != nullptr) {
        if (const auto* mp = std::get_if<doc::MarkPayload>(&mk->payload)) {
            patch = mp->para;
            style_ref = mp->style;
            mark_marks = mp->marks;
        }
    }
    // 空列表项回车：本段退出列表，不新建段（列表末尾留空的一项按回车回到正文）。
    if (!consumed && mk != nullptr && blocks()[static_cast<size_t>(at_para)].cp_text.empty() &&
        blocks()[static_cast<size_t>(at_para)].list_style != LineListStyle::None) {
        ParaFormatPatch cleared = patch;
        cleared.list = ListStyle::None;
        SetParaMarkFormat unset;
        unset.id = mark_a;
        unset.para = cleared;
        unset.styleRef = style_ref;
        unset.before = patch;
        unset.beforeStyleRef = style_ref;
        unset.marks = mark_marks;
        unset.beforeMarks = mark_marks;
        pending_before_ = Range{at_flow, at_flow};
        pending_after_ = Range{at_flow, at_flow};
        if (!commit(std::vector<Step>{Step{unset}}, at_para)) {
            noteBlocked(doc::BlockReason::HostRefused);
            return consumed;
        }
        return true;
    }
    std::vector<Step> steps;
    pending_before_ = Range{at_flow, at_flow};
    pending_after_ = Range{at_flow + 1, at_flow + 1};
    InsertParaMark s;
    s.at = at_flow;
    s.para = patch;
    s.styleRef = style_ref;
    s.marks = mark_marks;
    steps.push_back(Step{s});
    // 段尾回车时新起的空段是后半段（留下的是原标记）：标题级别清成正文，前半段仍是标题。
    const bool clear_heading = pos().atBlockEdge(at_flow, /*at_end=*/true) &&
                               patch.heading.has_value() && *patch.heading > 0;
    const bool clear_pbb = mk != nullptr && isParagraphMark(mk->kind) &&
                           blocks()[static_cast<size_t>(at_para)].page_break_before;
    if (mk != nullptr && isParagraphMark(mk->kind) && (clear_pbb || clear_heading)) {
        SetParaMarkFormat keep;
        keep.id = mark_a;
        keep.para = patch;
        if (clear_pbb) keep.para.page_break_before = false;
        if (clear_heading) keep.para.heading = 0;
        keep.styleRef = style_ref;
        keep.before = patch;
        keep.beforeStyleRef = style_ref;
        keep.marks = mark_marks;
        keep.beforeMarks = mark_marks;
        steps.push_back(Step{keep});
    }
    if (!commit(std::move(steps), at_para)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return consumed;
    }
    // 新标记之后那一位 = 新段的第一个位置。段数变了，后缀复用随之作废（见 EditHost::commitEdit）。
    pos().setCaretAtFlow(at_flow + 1);
    return true;
}

/**
 * 合并的一般形式：把 head + 1 段并进 head 段。三种入口（段首退格 / 段末 Delete /
 * 显式调用）只是"从哪一端触发"不同，落到文档上的操作是同一个。
 */
bool EditCommand::mergeParagraphInto(int head) {
    if (head < 0 || head + 1 >= static_cast<int>(blocks().size())) return false;
    // 两块不在同一格：中间隔的是单元格边界，不是可删的段落标记（见 sameCellBlocks）。
    if (!sameCellBlocks(head, head + 1)) {
        noteBlocked(doc::BlockReason::NotApplicable);
        return false;
    }

    // 合并 = 删掉前一段的结束标记。两段的内容合成一段，而留下来的标记是后一段的 ——
    //   于是"合并之后那一段保留前一段的格式"这条约定不能白拿：要显式搬到后一段的标记上。
    const NodeId mark_a = blockEntries()[static_cast<size_t>(head)].src.mark;
    const NodeId mark_b = blockEntries()[static_cast<size_t>(head + 1)].src.mark;
    const doc::Node* ma = doc::findNode(doc(), mark_a);
    FlowPos at_a = 0;
    if (ma == nullptr || !flowIndex().intervalOf(mark_a, &at_a, nullptr)) return false;

    // 权限按"这枚段落标记能不能被删"判：区间 [at_a, at_a + 1) 就是标记自己那一位。
    //   判的是标记那一位可不可编辑，不是光标落在哪 —— 光标在字段外、标记在字段内时能合。
    if (const doc::EditCheck chk =
            doc::canEditRange(doc(), mode(), Range{at_a, at_a + 1}, view_.story);
        !chk.allowed) {
        noteBlocked(chk);
        return false;
    }

    std::vector<Step> steps;
    pending_before_ = Range{};
    pending_after_ = Range{};
    pending_before_ = Range{at_a, at_a};
    pending_after_ = Range{at_a, at_a};

    const ParaMarkBuild rm = removeMarkStep(doc(), flowIndex(), at_a);
    if (!rm.ok) return false;
    const auto* ma_pl = std::get_if<doc::MarkPayload>(&ma->payload);
    if (ma_pl == nullptr) return false;

    if (mark_b != kInvalidNodeId) {
        const doc::Node* mb = doc::findNode(doc(), mark_b);
        if (mb == nullptr) return false;
        const auto* mb_pl = std::get_if<doc::MarkPayload>(&mb->payload);
        if (mb_pl == nullptr) return false;
        SetParaMarkFormat keep;
        keep.id = mark_b;
        keep.para = ma_pl->para;
        keep.styleRef = ma_pl->style;
        keep.before = mb_pl->para;
        keep.beforeStyleRef = mb_pl->style;
        keep.marks = ma_pl->marks;
        keep.beforeMarks = mb_pl->marks;
        steps.push_back(Step{keep});
        steps.push_back(rm.step);
    } else {
        // 后一段是末尾那一段、没有结束标记：删掉前一段的标记之后，合并出来的那一段就没有
        //   标记了 —— 它会按默认段落格式编译，前一段的格式静默丢掉。所以补一枚标记在末尾，
        //   带上被删那枚的格式。
        //   位置要按"删完之后"的坐标系给：删除让标记之后的一切前移一位。
        const FlowPos end_before = pos().blockEnd(head + 1);
        InsertParaMark ins;
        ins.at = mapPos(rm.step, end_before, Assoc::After);
        ins.para = ma_pl->para;
        ins.styleRef = ma_pl->style;
        ins.marks = ma_pl->marks;
        steps.push_back(rm.step);
        steps.push_back(Step{ins});
    }
    if (!commit(std::move(steps), head)) {
        noteBlocked(doc::BlockReason::HostRefused);
        return false;
    }
    pos().setCaretAtFlow(at_a);  // 被删掉的那枚段落标记的位置 = 合并点
    return true;
}

bool EditCommand::mergeWithPreviousParagraph() {
    if (blocks().empty()) return false;
    // 选区非空时它退化成"删掉选区"：它与段首退格本来就是同一件事的两面，
    //   而退格在选区非空时只删选区（见 backspace），这条必须跟着一致。
    const SelectionErase plan = planEraseSelection();
    if (plan.blocked) return false;
    if (!plan.steps.empty()) return commitErase(plan);
    const int block = pos().caretBlock();
    if (block <= 0 || block >= static_cast<int>(blocks().size())) return false;
    // 只有光标确实在块首才合并（否则退格该删的是前一个簇）。
    if (!pos().atBlockEdge(pos().position().flow, /*at_end=*/false)) return false;
    return mergeParagraphInto(block - 1);
}

bool EditCommand::mergeWithNextParagraph() {
    if (blocks().empty()) return false;
    // 同上：选区非空时只删选区。
    const SelectionErase plan = planEraseSelection();
    if (plan.blocked) return false;
    if (!plan.steps.empty()) return commitErase(plan);
    const int block = pos().caretBlock();
    if (block < 0 || block + 1 >= static_cast<int>(blocks().size())) return false;
    if (!pos().atBlockEdge(pos().position().flow, /*at_end=*/true)) return false;
    return mergeParagraphInto(block);
}

}  // namespace heditor
