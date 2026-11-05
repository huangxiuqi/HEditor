/**
 * 光标与位置解析的实现。搬自 engine.cpp 与 engine_layout.cpp，一字未改语义 ——
 * 只把成员名换成视图（view_）与解析器自己的状态（sel_ 等），
 * 并把"移动光标之后要重排"那一笔交回引擎（见 EditorEngine 的同名转发层）。
 */
#include "core/engine/caret.h"
#include "core/doc/api/cluster.h"
#include "core/engine/control_spans.h"
#include "core/engine/structure_index.h"
#include "core/layout/api/cell_index.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace heditor {

/**
 * 重排之后重新投影一次光标：位置的输入（段, 偏移, 侧别）没变，但排版换了簇表，
 * 簇吸附要按新表再来一遍 —— 这就是 EditorEngine::projectCaret 摆两次里的第二次。
 * 收敛：第二次不会再触发重排。
 */
int CaretResolver::controlIndexOfOwner(NodeId owner) const {
    if (view_.owner_index == nullptr) return -1;
    const auto it = view_.owner_index->find(owner);
    return it == view_.owner_index->end() ? -1 : it->second;
}

const ControlIndex* PositionView::controlIndex() const {
    return (structure != nullptr) ? &structure->controls : nullptr;
}

int CaretResolver::slotOwnerOf(int control_index) const {
    if (control_index < 0) return control_index;
    if (view_.control_node_ids == nullptr) return -1;
    if (control_index >= static_cast<int>(view_.control_node_ids->size())) return -1;
    return static_cast<int>((*view_.control_node_ids)[static_cast<size_t>(control_index)]);
}

void CaretResolver::reprojectCaret(bool extend) {
    if (view_.stream->full().empty()) return;
    setCaretAtFlow(snapFlowToCluster(caretFlow()), !extend);
}

/**
 * 边界括号的统计。侧别与流位置都从它推出来 —— 两者是同一件事的两种说法：
 * 流位置 = 码点偏移 + 排在它前面的边界数 + 侧别。
 */
const std::vector<InlineObject>& CaretResolver::objectsFor(int para) const {
    static const std::vector<InlineObject> kNone;
    if (para < 0 || para >= static_cast<int>(view_.stream->full().size())) return kNone;
    return view_.stream->full()[static_cast<size_t>(para)].objects;
}

CaretResolver::BracketCounts CaretResolver::bracketCountsAt(int para, size_t cp) const {
    BracketCounts bc;
    if (view_.structure != nullptr &&
        view_.structure->bracketCounts(para, cp, &bc.before, &bc.opens, &bc.closes)) {
        return bc;
    }
    for (const InlineObject& o : objectsFor(para)) {
        if (static_cast<size_t>(o.cp) < cp) {
            ++bc.before;
            continue;
        }
        if (static_cast<size_t>(o.cp) > cp) break;
        if (o.kind == InlineObjectKind::ControlStart) {
            ++bc.opens;
        } else {
            ++bc.closes;
        }
    }
    return bc;
}

/**
 * 块内第 cp 个码点处的第 side 槽 → 全局流位置。全仓唯一一处这个算式。
 */
FlowPos CaretResolver::flowInBlock(int block, size_t cp, int side) const {
    if (!view_.hasFlow() || block < 0 || block >= static_cast<int>(view_.stream->entries().size()))
        return -1;
    const size_t len = view_.stream->full()[static_cast<size_t>(block)].cp_text.size();
    if (cp > len) cp = len;
    const BracketCounts bc = bracketCountsAt(block, cp);
    // 侧别夹到本偏移实际有的枚数：位置还在、边界却换了一批时（例如那个空字段被删掉），
    //   旧侧别可能指向已经不存在的格子 —— 夹到最后一格，而不是给出一个越界的流位置。
    const int max_side = bc.closes + bc.opens;
    const int sd = (side < 0) ? 0 : (side > max_side ? max_side : side);
    return blockStart(block) + static_cast<FlowPos>(cp) + bc.before + sd;
}

/**
 * 把流位置夹进文档范围：越界的那一端收到能到的最远处。
 */
FlowPos CaretResolver::clampFlow(FlowPos flow) const {
    if (view_.stream->entries().empty()) return 0;
    const size_t last = view_.stream->entries().size() - 1;
    const FlowPos lo = blockStart(0);
    const FlowPos hi = blockEnd(static_cast<int>(last));
    if (flow < lo) return lo;
    if (flow > hi) return hi;
    return flow;
}

/**
 * 一簇之后的第一个位置（簇上界）。已经落在簇边界上时原样返回。
 *
 * 簇表不可用（还没排版，或文档改过、表是旧的）时退回"下一个码点"：删除至少要往前走一格，
 *   否则表一旧，前删就变成一次空操作。簇表在时仍然整簇跳，组合重音不会被拆开。
 */
FlowPos CaretResolver::clusterCeilFlow(FlowPos flow) const {
    if (!view_.hasFlow()) return flow;
    const int block = blockForFlow(flow);
    const int cp = cpInBlock(block, relForFlow(flow));
    const size_t ceil_cp = clusterCeilAt(block, static_cast<size_t>(cp));
    const size_t next_cp =
        ceil_cp > static_cast<size_t>(cp) ? ceil_cp : static_cast<size_t>(cp) + 1;
    return flowInBlock(block, next_cp, 0);
}

/**
 * 前一簇的起点（退格删的那一段的左端）。块首没有"前一簇"，原样返回。
 */
FlowPos CaretResolver::clusterPrevFlow(FlowPos flow) const {
    if (!view_.hasFlow()) return flow;
    const int block = blockForFlow(flow);
    const int cp = cpInBlock(block, relForFlow(flow));
    if (cp <= 0) return flow;
    const size_t prev = snapToCluster(block, static_cast<size_t>(cp) - 1);
    const BracketCounts bc = bracketCountsAt(block, prev);
    // 侧别取这一处括号的最末一槽：删的是文字，不连括号一起删。
    return flowInBlock(block, prev, bc.closes + bc.opens);
}

bool CaretResolver::atBlockEdge(FlowPos flow, bool at_end) const {
    if (!view_.hasFlow()) return false;
    const int block = blockForFlow(flow);
    if (block < 0 || block >= static_cast<int>(view_.stream->full().size())) return false;
    const int cp = cpInBlock(block, relForFlow(flow));
    if (!at_end) return cp <= 0;
    return cp >= static_cast<int>(view_.stream->full()[static_cast<size_t>(block)].cp_text.size());
}

int CaretResolver::cpAtFlow(FlowPos flow) const {
    if (!view_.hasFlow()) return 0;
    return cpInBlock(blockForFlow(flow), relForFlow(flow));
}

FlowPos CaretResolver::snapFlowToCluster(FlowPos flow) const {
    if (view_.stream->entries().empty()) return flow;
    const int para = blockForFlow(flow);
    const int rel = relForFlow(flow);
    // 段间那几格（段落标记、格边界）不是文本位置，没有簇可言：原样返回，交给写入路径归一。
    if (rel < 0 || rel > blockSpan(para)) return flow;
    const int cp = cpInBlock(para, rel);
    if (cp < 0) return flow;
    const size_t snapped = snapToCluster(para, static_cast<size_t>(cp));
    if (static_cast<int>(snapped) == cp) return flow;
    // 侧别按原位置现算：吸附只把码点移到簇起点，槽序不变。
    return flowInBlock(para, snapped, sideForFlow(flow));
}

int CaretResolver::cpInBlock(int para, int rel) const {
    const std::vector<InlineObject>& objs = objectsFor(para);
    int consumed = 0;
    for (size_t j = 0; j < objs.size(); ++j) {
        // 第 j 枚边界的块内流偏移：锚点 + 排在它前面的边界数。
        const int opos = objs[j].cp + static_cast<int>(j);
        if (rel == opos) return objs[j].cp;  // 正落在边界上：它对应的就是那个码点偏移
        if (rel < opos) break;
        ++consumed;
    }
    return rel - consumed;
}

FlowPos CaretResolver::blockStart(int para) const {
    return view_.stream->entries()[static_cast<size_t>(para)].flow;
}

int CaretResolver::blockSpan(int para) const {
    return view_.stream->entries()[static_cast<size_t>(para)].extent.span;
}

FlowPos CaretResolver::blockEnd(int para) const {
    const BlockEntry& e = view_.stream->entries()[static_cast<size_t>(para)];
    return e.flow + e.extent.span;
}

/**
 * 任意流位置落在哪一块（派生）。块起点按块序单调，二分取最后一个起点不超过它的块。
 * caretBlock 是它在 focus 上的特例 —— 选区另一端的段号也走这里。
 */
int CaretResolver::blockForFlow(FlowPos f) const {
    if (view_.stream->entries().empty()) return 0;
    const auto above = [](FlowPos v, const BlockEntry& e) { return v < e.flow; };
    const auto it =
        std::upper_bound(view_.stream->entries().begin(), view_.stream->entries().end(), f, above);
    const size_t i = static_cast<size_t>(it - view_.stream->entries().begin());
    return i == 0 ? 0 : static_cast<int>(i - 1);
}

/**
 * 任意流位置的段内流位置（派生）= 它减本段起点。
 */
int CaretResolver::relForFlow(FlowPos f) const {
    if (view_.stream->entries().empty()) return 0;
    const int para = blockForFlow(f);
    const int rel = f - blockStart(para);
    return rel < 0 ? 0 : rel;
}

/**
 * 任意流位置的侧别（派生）：段内流位置减去"这个偏移在流里占的起点"就是跨过的边界枚数。
 * 没有"存着的侧别"可以失配，所以既不需要失效标记，也不需要拿边界枚数去卡它。
 */
int CaretResolver::sideForFlow(FlowPos f) const {
    const int para = blockForFlow(f);
    const int rel = relForFlow(f);
    int off = cpInBlock(para, rel);
    if (off < 0) off = 0;
    const BracketCounts bc = bracketCountsAt(para, off);
    const int side = rel - off - bc.before;
    return side < 0 ? 0 : side;
}

bool CaretResolver::clusterTableFresh(int para, const std::vector<uint32_t>& starts) const {
    if (starts.empty()) return false;
    if (para < 0 || para >= static_cast<int>(view_.stream->full().size())) return false;
    // 表尾是排版那一刻这一段的码点数（见 LayoutResult::para_cluster_starts 的生成）。
    //   与当前长度对不上，就说明排版之后文档又改过 —— 表是旧尺子。
    return starts.back() == view_.stream->full()[static_cast<size_t>(para)].cp_text.size();
}

size_t CaretResolver::snapToCluster(int para, size_t offset) const {
    if (para < 0 || para >= static_cast<int>(view_.stream->full().size())) return 0;
    const size_t len = view_.stream->full()[static_cast<size_t>(para)].cp_text.size();
    if (offset > len) offset = len;
    if (para < static_cast<int>(view_.layout->para_cluster_starts.size())) {
        const std::vector<uint32_t>& starts =
            view_.layout->para_cluster_starts[static_cast<size_t>(para)];
        // 旧表不吸附：按旧边界往下吸会吸到上一个字（表象是"第二个字插到第一个字前面"，
        //   或者落到控件外面）。不吸附最多是不合并组合字符，代价小于整体前移一个字。
        if (clusterTableFresh(para, starts)) return clusterFloor(starts, offset);
    }
    return offset;
}

size_t CaretResolver::clusterCeilAt(int para, size_t offset) const {
    if (para < 0 || para >= static_cast<int>(view_.layout->para_cluster_starts.size()))
        return offset;
    const std::vector<uint32_t>& starts =
        view_.layout->para_cluster_starts[static_cast<size_t>(para)];
    if (!clusterTableFresh(para, starts)) return offset;
    return clusterCeil(starts, offset);
}

/**
 * 光标侧别（派生）= 光标流位置的侧别，与 caret() 同源，不可能不同步。
 */
int CaretResolver::caretSide() const { return sideForFlow(caretFlow()); }

int CaretResolver::caretFieldHint() const {
    if (!view_.hasFlow() || view_.control_node_ids == nullptr || view_.control_node_ids->empty())
        return -1;
    const std::optional<ControlSpanHit> hit = resolveInnermostControl(
        view_.controlIndex(), view_.flowIndex(), *view_.control_node_ids, caretFlow());
    return hit.has_value() ? hit->control : LineBox::kInlineOffsetOuter;
}

/**
 * 把一个流位置收拾成"光标真的能停的那一格"：先出空隙，再吸到簇边界。
 *
 * 空隙 = 块内容末尾之后、下一块内容起点之前的那几格（段落标记、格边界的两枚）。它们
 *   在流里占位、画得出来，但不是可停位置 —— 光标停在段落标记上，屏幕上就是"落在两段之间"。
 *   规矩与旧口径一致：归一化到下一段的段首（文档末尾则收到本块末尾）。
 */
FlowPos CaretResolver::settleFlow(FlowPos f) const {
    if (!view_.hasFlow() || view_.stream->entries().empty()) return f;
    const int b = blockForFlow(f);
    const FlowPos base = blockStart(b);
    const FlowPos span = blockSpan(b);
    if (f < base) {
        f = base;
    } else if (f > base + span) {
        const int n = static_cast<int>(view_.stream->entries().size());
        f = (b + 1 < n) ? blockStart(b + 1) : base + span;
    }
    return snapFlowToCluster(f);
}

/**
 * 把光标摆到一个流位置上（吸附到字素簇边界）。只摆位置、不触发重排。
 *
 * 行首 / 行尾那两个移动用它：位置由同一行算出来，不会跨行，因此不必重排。
 *   引擎面落光标不要用它 —— 那条路要按新的括号计划收口（见 EditorEngine::placeCaretAtFlow）。
 *
 * @param flow 目标流位置
 * @param extend true = 扩展选区（锚点不动）
 * @param line_aff 行别（-1 = 按位置推）
 */
void CaretResolver::placeCaret(FlowPos flow, bool extend, int line_aff) {
    if (view_.stream->full().empty()) {
        setCaretAtFlow(0, !extend);
        return;
    }
    setCaretAtFlow(snapFlowToCluster(flow), !extend, line_aff);
}

/**
 * 唯一写入点：把光标摆到一个流位置上。别的入口都只是算出流位置再调这里。
 */
bool CaretResolver::setCaretAtFlow(FlowPos flow, bool collapse, int line_aff) {
    if (!view_.hasFlow()) return false;
    // 空隙归一 + 簇吸附都在唯一的写入点做一次：两者都是"这个位置能不能停"，散在调用方
    //   就会出现"点得到、摆不进去"的分叉。
    sel_.focus.flow = settleFlow(clampFlow(flow));
    // 定位与扩展都按文字选区记：整格粒度只属于一次整格动作。
    //   跨格拖选的那一份由引擎在扩展之后补上（见 EditorEngine::syncCellSelection）。
    clearCellRange();
    if (collapse) {
        sel_.anchor.flow = sel_.focus.flow;
        // 列位是一串连续上下键之间的事：任何别的定位都让它从头取。
        vertical_goal_valid_ = false;
    }
    // 行别：显式给了就听（点击落点挨着它点的那一行），否则按"贴着左边那一格所在的行"算。
    //   只按偏移投影的话，折行处那些位置（闭括号之后、段中最末一格的右沿）会一律
    //   画成上一行行尾 —— 键盘移过去看着像跳回上一行了。
    sel_.focus.affinity =
        (line_aff >= 0) ? (line_aff > 0 ? 1 : 0) : lineAffinityAtFlow(sel_.focus.flow);
    return true;
}

int CaretResolver::lineAffinityAtFlow(FlowPos f) const {
    if (!view_.hasFlow() || view_.layout == nullptr || view_.layout->lines.empty()) return 0;
    const int para = blockForFlow(f);
    const int n = static_cast<int>(view_.layout->lines.size());
    int aff = 0;
    for (int i = 0; i < n; ++i) {
        const LineBox& lb = view_.layout->lines[static_cast<size_t>(i)];
        if (lb.paragraph < para) continue;
        if (lb.paragraph > para) break;
        // 段首那一行没有"上一行行尾"这回事：它前面就是段的开头。
        if (lb.first_cp == 0) continue;
        // 这一行从哪个流位置开始（行首若有括号占位，起点就是那枚括号的位置）。
        const FlowPos start = flowInBlock(para, static_cast<size_t>(lb.first_cp), 0);
        if (f < start) break;
        // 正好压在行首那一格上 = 贴上一行行尾；越过它（括号之后）才是贴这一行。
        //   取"最后一行 start <= f"的答案，不是第一行 —— 折行点不止一处。
        aff = (f > start) ? 1 : 0;
    }
    return aff;
}

/**
 * 光标的流位置：整格选区钉在焦点那一格的末尾（见 cell_caret_），其余情形就是 focus。
 */
FlowPos CaretResolver::caretFlow() const {
    if (sel_cell_ && cell_caret_ >= 0) return cell_caret_;
    return sel_.focus.flow;
}

Position CaretResolver::position() const { return Position{caretFlow(), sel_.focus.affinity}; }

/**
 * 光标落在哪一块（派生）：块号是数组下标，不是位置。
 */
int CaretResolver::caretBlock() const { return blockForFlow(caretFlow()); }

/**
 * 段内流位置（派生）= 光标流位置减本段起点。
 */
int CaretResolver::caretRel() const { return relForFlow(caretFlow()); }

/**
 * 光标位置（派生）= 光标的流位置。整格选区时它是钉住的那一格末尾，其余就是 focus。
 */
FlowPos CaretResolver::caret() const { return caretFlow(); }

/**
 * 把光标摆到一个流位置上。位置与侧别一次算准 —— 不猜、不查区间。
 *
 * 编辑路径全用它：删除后的落点是删除区间的起点、插入后是插入区间的终点、Tab 的目标、
 * 撤销恢复的位置，它们都已经是流位置。
 */
bool CaretResolver::setPosition(const Position& p, bool collapse) {
    if (!view_.hasFlow() || p.flow < 0) return false;
    const int aff = p.affinity < -1 ? -1 : (p.affinity > 1 ? 1 : p.affinity);
    return setCaretAtFlow(p.flow, collapse, aff);
}

TextSelection CaretResolver::selectionPositions() const { return sel_; }

bool CaretResolver::setSelectionPositions(const TextSelection& s) {
    if (!setSelection(Range{s.anchor.flow, s.focus.flow})) return false;
    sel_.focus.affinity =
        s.focus.affinity < -1 ? -1 : (s.focus.affinity > 1 ? 1 : s.focus.affinity);
    return true;
}

/**
 * 程序化设选区（宿主恢复、探针摆位）。两端各自夹到文档流的合法范围内 —— 越界的那
 * 一端收到能到的最远处，不会让一个悬空端点把后面的几何全带偏。
 */
bool CaretResolver::setSelection(Range r) {
    if (!view_.hasFlow() || view_.stream->entries().empty()) return false;
    const size_t last = view_.stream->entries().size() - 1;
    const FlowPos hi = blockEnd(static_cast<int>(last));
    const auto clamp_flow = [hi](FlowPos v) -> FlowPos {
        if (v < 0) return 0;
        return v > hi ? hi : v;
    };
    sel_.anchor.flow = clamp_flow(r.anchor);
    sel_.focus.flow = clamp_flow(r.focus);
    clearCellRange();
    vertical_goal_valid_ = false;
    // 行别同列位一个待遇：它是"点击落点"这一个动作的产物，程序化设选区不带它。
    sel_.focus.affinity = 0;
    return true;
}

/**
 * 重编译之后把选区两端按段内位置落回新基（见 rebuildProjection 的说明）。
 *
 * 两端的入参是"旧基上量出来的段号 + 段内流位置"—— 换基只换块起点，段内位置不变，
 *   所以新流位置 = 新块起点 + 段内位置。段号只在这一次换算里用得上，落了基就丢掉。
 */
void CaretResolver::rebaseSelection(int anchor_para, int anchor_rel, int focus_para,
                                    int focus_rel) {
    if (!view_.hasFlow() || view_.stream->entries().empty()) return;
    const auto start_of = [&](int para) -> FlowPos {
        const int n = static_cast<int>(view_.stream->entries().size());
        if (para < 0) return blockStart(0);
        if (para >= n) return blockStart(n - 1);
        return blockStart(para);
    };
    sel_.focus.flow = start_of(focus_para) + clampRelIntoBlock(focus_para, focus_rel);
    sel_.anchor.flow = start_of(anchor_para) + clampRelIntoBlock(anchor_para, anchor_rel);
    clearCellRange();
}

/**
 * 段内位置夹进这一段的段长（见 rebaseSelection）。
 *
 * 末尾内容被删掉之后，"段内第 112 位"在新基上已经不存在：不夹就落到下一段去。
 * 旧口径是码点偏移，天然被段长截住；换成流位置之后得自己夹。
 *
 * @param para 段号
 * @param rel 段内流位置
 * @return 夹取后的段内流位置
 */
FlowPos CaretResolver::clampRelIntoBlock(int para, int rel) const {
    if (view_.stream == nullptr || view_.stream->entries().empty()) return rel < 0 ? 0 : rel;
    const int n = static_cast<int>(view_.stream->entries().size());
    const int p = para < 0 ? 0 : (para >= n ? n - 1 : para);
    const int span = blockSpan(p);
    if (rel < 0) return 0;
    return rel > span ? span : rel;
}

/**
 * 只搬锚端，焦点端与行别都不动。
 *
 * 不能借 setSelection 做这件事：那会把行别清成 0，折行处的焦点端会画到上一行行尾。
 */
bool CaretResolver::setAnchorAtFlow(FlowPos anchor) {
    if (!view_.hasFlow() || view_.stream->entries().empty()) return false;
    const size_t last = view_.stream->entries().size() - 1;
    const FlowPos hi = blockEnd(static_cast<int>(last));
    sel_.anchor.flow = anchor < 0 ? 0 : (anchor > hi ? hi : anchor);
    // 锚端换了，整格吸附要按新的两端重算（由引擎在扩展之后调 syncCellSelection）。
    clearCellRange();
    return true;
}

/**
 * 取消选区：anchor 收到 focus，焦点端不动 —— 光标留在原地。
 */
void CaretResolver::clearSelection() {
    sel_.anchor.flow = sel_.focus.flow;
    clearCellRange();
    vertical_goal_valid_ = false;
}

/**
 * 全选：文档首到文档末。
 *
 * 末端是"最后一块的段内末端"（块起点 + 本块占的位数），而不是下一块之前那个段落标记
 * 所在的位置 —— 段落标记不属于任何一段的内容，够不到它。
 */
bool CaretResolver::selectAll() {
    if (!view_.hasFlow() || view_.stream->entries().empty()) return false;
    const size_t last = view_.stream->entries().size() - 1;
    sel_.anchor.flow = blockStart(0);
    sel_.focus.flow = blockEnd(static_cast<int>(last));
    // 全选按整格铺满（只影响表格里的格，正文行盒没有格范围，走文字那一支）。
    //   与 Word 同一条：Ctrl+A 之后表格看起来是整片反白，而不是只剩字上有颜色。
    //   端点不吸附：全篇本来就没有"格边界"可言（见 selection() 的那一支）。
    clearCellRange();
    sel_cell_ = true;
    vertical_goal_valid_ = false;
    return true;
}

/**
 * 整格选区：意图只有一份（表、矩形、焦点格），其余状态由它一次派生。
 *
 * 展开按格的合并跨度判相交：跨进矩形的合并格算选到它 —— 与"这块矩形盖住哪几格"同一件事。
 * 格的身份用块区间而不是流区间：空格的内容长度为 0，流区间退化成点，与下一格的第一段
 * 共用一个流位置，按流位置挑格会挑错。
 */
bool CaretResolver::setCellRange(const CellRange& range, const CellIndex& cells) {
    std::vector<CellBlocks> picked;
    FlowPos focus_caret = -1;
    cellsInRange(range, cells, &picked, &focus_caret);
    if (picked.empty()) return false;
    return setCellCoverage(std::move(picked), range, focus_caret);
}

int CaretResolver::cellsInRange(const CellRange& range, const CellIndex& cells,
                                std::vector<CellBlocks>* out, FlowPos* focus_caret) const {
    if (out == nullptr || !view_.hasFlow() || view_.stream->entries().empty()) return 0;
    if (range.empty()) return 0;
    const size_t n_blocks = view_.stream->entries().size();
    int n = 0;
    for (const CellNode& node : cells.nodes) {
        if (node.slot.table != range.table) continue;
        if (node.block_count <= 0 || node.first_block < 0) continue;
        const int last_row = node.slot.row + node.row_span - 1;
        const int last_col = node.slot.col + node.col_span - 1;
        if (last_row < range.r0 || node.slot.row > range.r1) continue;
        if (last_col < range.c0 || node.slot.col > range.c1) continue;
        const int last_b = node.first_block + node.block_count - 1;
        if (node.first_block >= static_cast<int>(n_blocks) ||
            last_b >= static_cast<int>(n_blocks)) {
            continue;
        }
        out->push_back(CellBlocks{node.first_block, node.block_count});
        ++n;
        if (focus_caret != nullptr && node.slot.row == range.focus_row &&
            node.slot.col == range.focus_cell) {
            *focus_caret = blockEnd(last_b);
        }
    }
    return n;
}

bool CaretResolver::setCellCoverage(std::vector<CellBlocks> picked, const CellRange& focus_range,
                                    FlowPos caret_flow) {
    clearCellRange();
    if (!view_.hasFlow() || view_.stream->entries().empty() || picked.empty()) return false;
    std::sort(picked.begin(), picked.end(),
              [](const CellBlocks& a, const CellBlocks& b) { return a.first < b.first; });
    // 同一格只留一条：跨表收集时外层格会把内层表的块区间再包一遍，两条都留会让
    //   包络算两遍（结果一样，代价是每次重画多扫一遍）。
    picked.erase(std::unique(picked.begin(), picked.end(),
                             [](const CellBlocks& a, const CellBlocks& b) {
                                 return a.first == b.first && a.count == b.count;
                             }),
                 picked.end());
    const size_t last = view_.stream->entries().size() - 1;
    const FlowPos end = blockEnd(static_cast<int>(last));
    // 包络：每格取"首块起点 / 末块终点"，再取 min/max。空格两头相等，包络因此可能退化
    //   —— 那是合法的（"选中了一个空格"这件事照样成立，只是没有内容可删）。
    cell_lo_ = blockStart(picked.front().first);
    cell_hi_ = blockEnd(picked.front().first + picked.front().count - 1);
    for (const CellBlocks& c : picked) {
        cell_lo_ = std::min(cell_lo_, blockStart(c.first));
        cell_hi_ = std::max(cell_hi_, blockEnd(c.first + c.count - 1));
    }
    // sel_ 一个字都不动：它是用户落下的两个原值，拖选每动一下都要靠它判
    //   "首尾还在不在同一格"（往回拖要能退回文字选区）。把它改写成包络，反向拖选
    //   就再也长不回去 —— 锚点被搬到了最早那一格的起点上。
    cell_mask_.clear();
    for (const CellBlocks& c : picked) {
        const int lo = c.first;
        const int hi = c.first + c.count;
        if (!cell_mask_.empty() && lo <= cell_mask_.back().focus) {
            cell_mask_.back().focus = std::max(cell_mask_.back().focus, hi);
        } else {
            cell_mask_.push_back(Range{lo, hi});
        }
    }
    cell_blocks_ = std::move(picked);
    cell_range_ = focus_range;
    sel_cell_ = true;
    // 插入点钉在焦点格的末尾：焦点格内怎么拖，这个位置都不逐字漂。
    //   焦点在表外（选区从表里拖出去）时不钉 —— 光标该留在用户松手的那一处。
    cell_caret_ = (caret_flow < 0 || caret_flow > end) ? -1 : caret_flow;
    // 整格选的插入点永远不在折行那边界上（它在格末），行别与列位都归零。
    sel_.focus.affinity = 0;
    vertical_goal_valid_ = false;
    return true;
}

void CaretResolver::clearCellRange() {
    cell_lo_ = -1;
    cell_hi_ = -1;
    cell_blocks_.clear();
    cell_mask_.clear();
    cell_caret_ = -1;
    cell_range_ = CellRange{};
    sel_cell_ = false;
}

/**
 * 某个块是否落在某个被选中的格里。二分找"起点不超过它的最后一份"，再看它是否还在里面。
 * 没有逐格信息时恒真：全选那一路按包络铺满才是它的语义。
 */
bool CaretResolver::cellCoversPara(int para) const {
    if (cell_mask_.empty()) return true;
    size_t lo = 0;
    size_t hi = cell_mask_.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (cell_mask_[mid].anchor <= para) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) return false;
    return para < cell_mask_[lo - 1].focus;
}

/**
 * 找到包含该位置的行盒。
 *
 * 折行处有两个候选：上一行的末尾与下一行的开头是同一个位置（偏移与侧别都一样），
 * aff 就是选哪一个 —— 0 取先遇到的那一枚（上一行），大于 0 取最后一枚（下一行）。
 * 不选的话点下一行行首会画到上一行行尾，连按两下 Down 也会"原地不动"（当前行取成
 * 上一行，Down 落到下一行，位置与光标一模一样）。
 */
const LineBox* CaretResolver::findLineFor(FlowPos pos, int aff) const {
    const int at_block = blockForFlow(pos);
    // 地址是 (段, 码点偏移)，恒非负；行盒的码点区间是 uint32_t。入口处落到行盒那一侧，
    // 下面的比较就只有一个类型，不会让隐式转换把越界的偏移比成一个大数。
    const uint32_t at_cp = static_cast<uint32_t>(cpInBlock(at_block, relForFlow(pos)));
    const LineBox* best = nullptr;
    const LineBox* first_hit = nullptr;
    const LineBox* last_hit = nullptr;
    const auto take = [&](const LineBox& lb) {
        if (lb.paragraph != at_block) return;
        if (at_cp >= lb.first_cp && at_cp <= lb.last_cp) {
            if (first_hit == nullptr) first_hit = &lb;
            last_hit = &lb;
        }
        if (lb.first_cp <= at_cp)
            best = &lb;
        else if (best == nullptr)
            best = &lb;
    };
    const std::vector<int>& block = view_.layout->linesOfBlock(at_block);
    if (!block.empty()) {
        for (int index : block) take(view_.layout->lines[static_cast<size_t>(index)]);
    } else {
        for (const LineBox& lb : view_.layout->lines) take(lb);
    }
    if (aff > 0 && last_hit != nullptr) return last_hit;
    if (first_hit != nullptr) return first_hit;
    return best;
}

bool CaretResolver::caretRectResolved(FlowPos pos, int line_aff, int side, int* page_out,
                                      Rect* out) const {
    const LineBox* lb = findLineFor(pos, line_aff);
    if (!lb) return false;
    const int at_cp = cpInBlock(blockForFlow(pos), relForFlow(pos));
    const float off = lb->offsetAtSide(static_cast<uint32_t>(at_cp), side);
    const float t = caret_width_pt_;
    Rect r;
    if (!lb->vertical) {
        // 横排：光标是竖条，贴在行槽左/右，高度 = 整条行槽（含行距）；多倍行距下字在
        //   槽中间，光标也把字包在中间（从 slotLoPt 起，不是从字面盒顶起）
        r.x = lb->inline_origin_pt + off - t * 0.5f;
        r.y = lb->slotLoPt();
        r.w = t;
        r.h = std::max(0.0f, lb->slotSpanPt());
    } else {
        // 竖排（含侧倒）：光标是横条，贴在列盒上/下，宽度 = 整条行槽
        r.x = lb->slotLoPt();
        r.y = lb->inline_origin_pt + off - t * 0.5f;
        r.w = std::max(0.0f, lb->slotSpanPt());
        r.h = t;
    }
    if (view_.isPinned()) {
        // 片段是独立内容流：行盒从 0 起排、页号恒 0，落页要加位移、页号取钉住的那一页。
        r.y += view_.origin_y;
        if (page_out) *page_out = view_.pinned_page;
        if (out) *out = r;
        return true;
    }
    if (page_out) *page_out = lb->page;
    if (out) *out = r;
    return true;
}

bool CaretResolver::caretRectFor(FlowPos pos, int* page_out, Rect* out) const {
    // 行别只对"当前光标"这一处有意义（它是点画布时定下来的）。
    //   选区另一端与诊断打印没有这个信息，按"贴上一行"算。
    const bool is_caret = (pos == caretFlow());
    const int line_aff = is_caret ? sel_.focus.affinity : 0;
    // 侧别本来就是流位置的一个投影（跨过几枚簇），不再经过控件下标 ——
    //   中间那次翻译（下标 ↔ 节点 id）正是"画到另一侧去"的来源。
    const int side = sideForFlow(pos);
    return caretRectResolved(pos, line_aff, side, page_out, out);
}

bool CaretResolver::caretRectFor(const Position& pos, int* page_out, Rect* out) const {
    if (!view_.hasFlow() || pos.flow < 0) return false;
    const int aff = pos.affinity < -1 ? -1 : (pos.affinity > 1 ? 1 : pos.affinity);
    return caretRectResolved(pos.flow, aff, sideForFlow(pos.flow), page_out, out);
}

bool CaretResolver::caretRectPt(Rect* out) const {
    int page = 0;
    return caretRectFor(caret(), &page, out);
}

int CaretResolver::caretPage() const {
    int page = 0;
    Rect r{};
    if (!caretRectFor(caret(), &page, &r)) return -1;
    return page;
}

/**
 * 光标是否落在竖排的段里。宿主据此把方向键按物理方向映射 —— 竖排的行内轴是竖直的，
 * 上下走字、左右换列（见 keyToOp）。
 */
bool CaretResolver::caretVertical() const {
    const LineBox* lb = findLineFor(caret(), sel_.focus.affinity);
    return lb != nullptr && lb->vertical;
}

/**
 * 光标所在段的列序：中日竖排列自右向左（反向），蒙文竖排列自左向右。
 * 取自段自己的书写模式，不从行盒推 —— 行盒上的 sideways 只是"字形要不要转"，
 * 与列序是两件事，拿它代用会在将来加"侧倒但列序反向"的组合时静默出错。
 */
bool CaretResolver::caretBlockReversed() const {
    const int para = caretBlock();
    if (para < 0 || para >= static_cast<int>(view_.stream->full().size())) return false;
    return view_.stream->full()[static_cast<size_t>(para)].wm.isBlockReversed();
}

/**
 * 选区 → 页面坐标矩形（跨行拆、跨页分段）。空选区是空的。
 *
 * 两端各取一次行内位置，中间就是矩形 —— 一行一个，所以跨行自然是多个矩形，跨页也一样
 * （行盒自己带页号）。端点那一侧用真端点的侧别（同一个码点偏移上可能压着好几枚括号，
 * 只有侧别分得开"控件之前 / 内容末尾"），被行或段截断的那一侧用该偏移的最外沿，
 * 免得按端点的侧别把矩形切在行中间。
 *
 * 空行给的是零宽矩形（调用方按宽高为 0 丢掉）：选中一个空段落时它下面那一行确实只有
 * 一个插入点，没有宽度可言。
 */
std::vector<PageRect> CaretResolver::selectionRects() const { return selectionRectsIn(0, 0); }
std::vector<PageRect> CaretResolver::selectionRectsIn(int first_page, int count) const {
    std::vector<PageRect> out;
    if (!view_.hasFlow() || view_.layout->lines.empty() || view_.stream->entries().empty())
        return out;
    // 空选区的两种来源要分开：真的什么都没有，与"选中了一个空格"。
    //   后者在流里也是一对相等的端点（格内容是空的），但它有整格反白要画 ——
    //   按 sel_.empty() 一律返回空，空格就永远没有一像素高亮。
    const bool cell_sel_span = sel_cell_ && !cell_blocks_.empty();
    if (sel_.empty() && !cell_sel_span) return out;
    // 片段整条流都在钉住的那一页上：行盒的页号是它自己的 0，按窗口筛一条都筛不出来。
    if (view_.isPinned()) {
        first_page = 0;
        count = 0;
    }
    // 整格反白按表的几何铺，不按行盒：跨页切开的一行里，内容已经在上一页结束的格
    //   在续排片段上没有行盒 —— 按行盒铺，那半截格子就一条高亮都没有。
    //   一格在每一页上的那一段各出一条矩形，于是跨页的格是两条、单页的格仍是一条。
    if (sel_cell_) {
        const int page_lo = (count > 0) ? first_page : 0;
        const int page_hi =
            (count > 0) ? (first_page + count - 1) : (view_.layout->stats.page_count - 1);
        for (const PlacedTable& pt : view_.layout->placed_tables) {
            for (const LayoutCell& lc : pt.cells) {
                if (!cellCoversPara(lc.first_block)) continue;
                // 表格排版只按横排算（列边界是一条条 x）：竖排的格不在这里换轴。
                for (int pg = page_lo; pg <= page_hi; ++pg) {
                    Rect r;
                    if (!pt.cellBoxOnPage(lc, pg, &r.x, &r.y, &r.w, &r.h)) continue;
                    out.push_back(PageRect{pg, r});
                }
            }
        }
    }

    // 渲染读的是"吸附之后"的那一对（整格时它是格边界），与编辑同源 ——
    //   两份读数各算一次，就会出现"反白到这里、删到那里"。
    const Range vis = selection();
    const FlowPos lo = vis.begin();
    const FlowPos hi = vis.end();
    // 段范围按块区间取，不按流包络：空格的包络是个点，按它算出来只有一个段，
    //   而矩形选中几行时包络里夹着没被选中的格（多算的那些由循环自己筛掉）。
    int pa_lo = blockForFlow(lo);
    int pa_hi = blockForFlow(hi);
    if (cell_sel_span) {
        // 整格覆盖与文字选区取并集：选区从表外拖进来时，表外那几段也要按文字铺。
        pa_lo = std::min(pa_lo, cell_blocks_.front().first);
        pa_hi = std::max(pa_hi, cell_blocks_.back().first + cell_blocks_.back().count - 1);
    }
    const int n_para = static_cast<int>(view_.stream->entries().size());

    // 文档末那一枚段落标记：它在流里占一位，却不属于任何一块的内容（块跨度只数内容，
    //   标记夹在两块之间），按流区间求交永远选不到它 —— 末段就成了"选中了、一条高亮
    //   都没有"。选中范围真到文末时补上它。判据只看 hi 到没到文末，不看拖的方向：
    //   同一对端点从前往后拖与从后往前拖覆盖的是同一段内容，反白必须逐条相同。
    const LineBox* tail_line = view_.layout->lines.empty() ? nullptr : &view_.layout->lines.back();
    bool tail_mark = false;
    if (tail_line != nullptr && !sel_.empty()) {
        const size_t last_block = view_.stream->entries().size() - 1;
        const FlowPos doc_end = blockEnd(static_cast<int>(last_block));
        tail_mark = hi >= doc_end;
    }

    // 要看的行：限页时是窗口内各页的行，不限页时是全篇。
    //   按页取行读的是 LayoutResult::page_lines —— 行数组按流顺序排，表格行跨页之后
    //   它不再按页单调，按页号二分收窄会把窗口里另一页的行整段跳过（选区少画一截、
    //   整格反白漏一整列）。
    const int n_lines = static_cast<int>(view_.layout->lines.size());
    // 选区的粒度（见 selectionIsCell）：整格 / 文字。整格只在一次"点格内边距带"之后成立。
    const bool cell_sel = sel_cell_;
    std::vector<int> order;
    if (count > 0 && n_lines > 0) {
        for (int p = first_page; p < first_page + count; ++p) {
            const std::vector<int>& list = view_.layout->linesOnPage(p);
            order.insert(order.end(), list.begin(), list.end());
        }
    } else {
        order.resize(static_cast<size_t>(n_lines));
        for (int i = 0; i < n_lines; ++i) order[static_cast<size_t>(i)] = i;
    }

    for (int k : order) {
        const LineBox& lb = view_.layout->lines[static_cast<size_t>(k)];
        const int para = lb.paragraph;
        if (para < pa_lo || para > pa_hi) continue;
        if (para < 0 || para >= n_para) continue;

        // 表格里的行归上面那一趟管（整格按表的几何铺）。这一趟只剩正文的行：
        //   Ctrl+A 时正文照样要按流区间高亮，不能因为粒度是"整格"就整篇不画。
        //   粒度只回答"格内行按哪种铺"，不能拿来筛正文段 —— 选区跨过一张表时
        //   表外那几段仍然按文字铺（pa_lo/pa_hi 已经把它们包进来了）。
        if (cell_sel && lb.cell) continue;

        // 文字选区：本段落在选区里的那一段（整段被选中时就是 [0, 本段占的位数]）。
        const FlowPos base = blockStart(para);
        const FlowPos seg_lo = std::max(lo, base);
        const FlowPos seg_hi = std::min(hi, base + blockSpan(para));
        if (seg_hi <= seg_lo) {
            // 空段（只有一个段落标记、块跨度是 0）：标记本身落在选区里就要有一条高亮 ——
            //   否则"选中了空行"在屏幕上一个像素都没有。跨选到空行是最常见的那条路。
            //   文档末那一段的标记位在内容区间之外（见上面的 tail_mark），正向选到末位
            //   时由 tail_mark 补上这一条。
            if (lo <= base && (base < hi || (tail_mark && &lb == tail_line))) {
                Rect m;
                const float w = lb.size_pt * 0.35f;
                if (!lb.vertical) {
                    m.x = lb.inline_origin_pt;
                    m.w = w;
                    m.y = lb.slotLoPt();
                    m.h = lb.slotSpanPt();
                } else {
                    m.x = lb.slotLoPt();
                    m.w = lb.slotSpanPt();
                    m.y = lb.inline_origin_pt;
                    m.h = w;
                }
                out.push_back(PageRect{lb.page, m});
            }
            continue;
        }

        const int off_lo = cpInBlock(para, static_cast<int>(seg_lo - base));
        const int off_hi = cpInBlock(para, static_cast<int>(seg_hi - base));
        if (off_lo < 0 || off_hi < 0) continue;
        const uint32_t sel_lo = static_cast<uint32_t>(off_lo);
        const uint32_t sel_hi = static_cast<uint32_t>(off_hi);

        // 与这一行的段内码点区间 [first_cp, last_cp] 求交。
        const uint32_t l_lo = std::max(sel_lo, lb.first_cp);
        const uint32_t l_hi = std::min(sel_hi, lb.last_cp);
        if (l_hi < l_lo) continue;

        // 左端：真端点（选区确实起在这一处）用它的侧别；被本行截断时用"该偏移之前"。
        int side_lo = 0;
        if (l_lo == sel_lo && seg_lo == lo) side_lo = sideForFlow(lo);
        // 右端：真端点用它的侧别；被本行/本段截断时用"该偏移所有括号之后"。
        int side_hi = lb.bracketCountAt(l_hi);
        if (l_hi == sel_hi && seg_hi == hi) side_hi = sideForFlow(hi);

        const float a0 = lb.inline_origin_pt + lb.offsetAtSide(l_lo, side_lo);
        float a1 = lb.inline_origin_pt + lb.offsetAtSide(l_hi, side_hi);
        // 末段的段落标记并进这一条：另推一条会与它首尾相接甚至重叠，而半透明的选区
        //   叠两次就是一道深色缝。
        if (tail_mark && &lb == tail_line) a1 += lb.size_pt * 0.35f;
        // 这一行被四周型浮动图挖开时，一条横跨图的矩形会把图也涂上：按可用区间切段，
        //   每段各出一条。单段行（spans 为空）就是端点之间那一条。
        const float rel_lo = std::min(a0, a1) - lb.inline_origin_pt;
        const float rel_hi = std::max(a0, a1) - lb.inline_origin_pt;
        std::vector<std::pair<float, float>> segs;
        if (!(rel_hi > rel_lo)) {
            // 零宽：两端落在同一个偏移上 —— 按几何算就是零宽，而零宽的矩形会被当作
            //   "没有选区"丢掉，于是"能选中、看不见"。给一个字符宽的窄条。
            //   零宽只是"两端同偏移"的一种结果，不是判据：同一个偏移上压着行内原子
            //   （图片）时，两端的侧别不同，宽度就是原子的盒宽。
            // 只有"这一行的段落标记真的被选中"才给：选区从软换行处起（或到某行行首止）时，
            //   本行一个字都没选中，硬给一条就会在上一行末尾凭空多出一个小方块 ——
            //   Word 那里是空的。
            const int para_len = blockSpan(para);
            const bool mark_here = static_cast<int>(lb.last_cp) >= para_len &&
                                   lo <= base + para_len && base + para_len < hi;
            if (!mark_here) continue;
            segs.emplace_back(rel_lo, rel_lo + lb.size_pt * 0.35f);
        } else if (lb.spans.empty()) {
            segs.emplace_back(rel_lo, rel_hi);
        } else {
            for (const LineBox::Span& sp : lb.spans) {
                const float lo = std::max(rel_lo, sp.lo_pt);
                const float hi = std::min(rel_hi, sp.hi_pt);
                if (hi > lo) segs.emplace_back(lo, hi);
            }
        }
        for (const std::pair<float, float>& seg : segs) {
            Rect r;
            if (!lb.vertical) {
                r.x = lb.inline_origin_pt + seg.first;
                r.w = seg.second - seg.first;
                r.y = lb.slotLoPt();
                r.h = lb.slotSpanPt();
            } else {
                r.x = lb.slotLoPt();
                r.y = lb.inline_origin_pt + seg.first;
                r.w = lb.slotSpanPt();
                r.h = seg.second - seg.first;
            }
            out.push_back(PageRect{lb.page, r});
        }
    }
    if (view_.isPinned()) {
        for (PageRect& pr : out) {
            pr.r_pt.y += view_.origin_y;
            pr.page = view_.pinned_page;
        }
    }
    return out;
}

/**
 * 在某一行里按"沿行内轴的页面坐标"（横排 x / 竖排 y）命中插入点。
 *
 * 每个插入点的势力范围是它到相邻插入点的中点；落在某个簇的后半段时，落点是下一个簇的
 * 首码点 —— 这就是"字素不可切分"的正确语义（点 e+U+0301 的右半边，光标跑到它后面，
 * 而不是钻进它内部）。hitTestPt 与上下键共用它，免得两份实现分头长出不同的势力范围。
 */
void CaretResolver::hitTestInLine(const LineBox& lb, float inline_page_pt, uint32_t* cp_out,
                                  int* side_out) const {
    const float rel = inline_page_pt - lb.inline_origin_pt;
    const size_t n = lb.clusters.size();

    uint32_t cp = lb.last_cp;  // 默认：落在最后半个簇之后 → 行末
    // 命中的簇下标（= clusters.size() 表示落在最后一个簇之后）。落点是"这一簇之前"那个
    //   边界，侧别就是同一个偏移上排在它前面的簇数 —— 数格子，不需要认识括号。
    size_t hit_i = n;
    if (rel < 0.0f) {
        cp = n ? lb.clusters.front().cp : lb.first_cp;
        hit_i = n ? 0 : n;
    } else {
        for (size_t i = 0; i < n; ++i) {
            const float a = lb.clusters[i].inline_pt;
            const float b = (i + 1 < n) ? lb.clusters[i + 1].inline_pt : lb.inline_end_pt;
            if (rel < (a + b) * 0.5f) {
                cp = lb.clusters[i].cp;
                hit_i = i;
                break;
            }
        }
    }
    const size_t k0 = lb.firstClusterAt(cp);
    // 侧别 = 命中位置之前跨过了几个槽，而槽的序号是排版搬过来的：命中簇的序号就是它，
    //   落在最后一个簇之后时取下一个本该出现的序号。提示文字那枚不占位（序号 -1），
    //   按簇下标数会把它算进去 —— 点空字段的提示会被判成跨过两个槽，落点跑到闭括号右边。
    int side = 0;
    for (size_t i = k0; i < hit_i && i < n; ++i) {
        const int slot = slotOf(lb.clusters[i]);
        if (slot >= side) side = slot + 1;
    }
    if (cp_out) *cp_out = cp;
    if (side_out) *side_out = side;
}

/**
 * 光标沿行内轴的页面坐标 —— 上下键的列位就是它。找不到行盒返回 0。
 */
float CaretResolver::caretInlineAxisPt() const {
    const int at_cp = cpInBlock(caretBlock(), caretRel());
    const LineBox* lb = findLineFor(caretFlow(), sel_.focus.affinity);
    if (!lb) return 0.0f;
    const float off = lb->offsetAtSide(static_cast<uint32_t>(at_cp), caretSide());
    return lb->inline_origin_pt + off;
}

bool CaretResolver::moveCaretBy(int dcp, bool extend) {
    if (view_.stream->full().empty() || dcp == 0) return false;
    if (!view_.hasFlow()) return false;

    int para = caretBlock();
    if (para >= static_cast<int>(view_.stream->full().size()))
        para = static_cast<int>(view_.stream->full().size()) - 1;
    int rel = caretRel();
    // 本段最后一个流位置取流索引的段长：它已经把括号占位算进去了。按括号枚数现算一份，
    //   与块记录里的长度迟早分叉，分叉的表象是段尾那一格方向键到不了。
    const auto span_of = [&](int q) { return blockSpan(q); };
    // 落点是不是字素簇边界：括号占位自己就是一枚簇，文本里的字素簇（e + 组合重音）
    //   占好几个码点，所以"一格"要一路挪到簇边界上才算数。
    const auto at_boundary = [&](int q, int r) {
        const size_t off = static_cast<size_t>(cpInBlock(q, r));
        return snapToCluster(q, off) == off;
    };

    // 一次一格 = 一次跨一个流位置。括号也在流里（各占一位），所以"一个字符一个字符地移动"
    //   不需要认识括号 —— 就是在流位置上加减一。按码点偏移走的话，括号那一格被整段跳过，
    //   "字与开括号之间""两个相邻控件之间"这些位置方向键就到不了。
    //   停步条件只有一个：前面没有下一格了（段首 / 段尾）。
    const int steps = std::abs(dcp);
    for (int k = 0; k < steps; ++k) {
        bool moved = false;
        for (;;) {
            if (dcp < 0) {
                if (rel > 0) {
                    --rel;
                } else if (para > 0) {
                    --para;
                    rel = span_of(para);
                } else {
                    break;
                }
            } else {
                if (rel < span_of(para)) {
                    ++rel;
                } else if (para + 1 < static_cast<int>(view_.stream->full().size())) {
                    ++para;
                    rel = 0;
                } else {
                    break;
                }
            }
            moved = true;
            if (at_boundary(para, rel)) break;
        }
        if (!moved) break;
    }

    const FlowPos at = blockStart(para) + static_cast<FlowPos>(rel);
    if (at == caretFlow()) return false;
    setCaretAtFlow(at, !extend);
    // 跨字段移动在聚焦档下会换占位集合、整行重排 —— 光标在那个流位置上，重排不改变它。
    return true;
}

bool CaretResolver::moveCaretToLineStart(bool extend) {
    const LineBox* lb = findLineFor(caretFlow(), sel_.focus.affinity);
    if (!lb) return false;
    // 行首就是行首，不再往字段边界上收：光标位置不受控件约束。
    //   侧别取 0 = 停在这一处所有括号之前，行首本来就在所有边界之外。
    const FlowPos at = flowInBlock(lb->paragraph, static_cast<size_t>(lb->first_cp), 0);
    if (at == caretFlow()) return false;
    placeCaret(at, extend, sel_.focus.affinity);
    return true;
}

bool CaretResolver::moveCaretToLineEnd(bool extend) {
    const LineBox* lb = findLineFor(caretFlow(), sel_.focus.affinity);
    if (!lb) return false;
    // 行尾侧别取这一处括号的最末一槽：行尾之后没有内容，停在所有边界之后。
    const BracketCounts bc = bracketCountsAt(lb->paragraph, static_cast<size_t>(lb->last_cp));
    const FlowPos at =
        flowInBlock(lb->paragraph, static_cast<size_t>(lb->last_cp), bc.closes + bc.opens);
    if (at == caretFlow()) return false;
    placeCaret(at, extend, sel_.focus.affinity);
    return true;
}

/**
 * 到文档首 / 文档末（Ctrl+Home / Ctrl+End）。
 *
 * 落点用流位置给（块起点 / 块起点 + 本块占的位数），不走文本坐标 —— 段末那个位置在
 * 文本坐标里与"下一段段首"是同一个偏移，翻回来会跑到下一段去。
 */
bool CaretResolver::moveCaretToDocStart(bool extend) {
    if (view_.stream->entries().empty()) return false;
    if (caretFlow() == blockStart(0)) return false;
    setCaretAtFlow(blockStart(0), !extend);
    return true;
}

bool CaretResolver::moveCaretToDocEnd(bool extend) {
    if (view_.stream->entries().empty()) return false;
    const size_t last = view_.stream->entries().size() - 1;
    const FlowPos end = blockEnd(static_cast<int>(last));
    if (caretFlow() == end) return false;
    setCaretAtFlow(end, !extend);
    return true;
}

/**
 * 表格里的块轴邻居：同列的上/下一格，或同一格里的下一行。
 *
 * 行盒数组是按格优先排的：格内折完行，紧跟的是右邻格的第一行。按数组下标上下走，读到的
 * 就是"从上到下、从左到右"。同列换格是表内的语义，所以要按格索引与行列号另找一条。
 *
 * 返回空只有一个含义：这一格在那一侧没有邻居（已经到表边）。调用方据此走出表格 ——
 * 不能退回数组下标，那是格优先序里的"左邻/右邻"，方向会从上下变成左右。
 *
 * @param cur 当前行盒
 * @param dir 负 = 上，正 = 下
 * @param cur_i 当前行盒在行数组里的下标
 * @return 目标行盒；到表边时为 nullptr
 */
const LineBox* CaretResolver::cellVerticalNeighbour(const LineBox& cur, int dir, int cur_i) const {
    if (view_.structure == nullptr || view_.layout == nullptr) return nullptr;
    const CellIndex& cells = view_.structure->cells_index;
    const CellNode* here = cells.nodeAt(cur.paragraph);
    if (here == nullptr) return nullptr;
    const std::vector<LineBox>& lines = view_.layout->lines;
    const int n = static_cast<int>(lines.size());

    // 同一格里还有下一行：照常走一行。
    const int next = cur_i + (dir < 0 ? -1 : 1);
    if (next >= 0 && next < n) {
        const CellNode* nb = cells.nodeAt(lines[static_cast<size_t>(next)].paragraph);
        if (nb != nullptr && nb->table == here->table && nb->cell == here->cell) {
            return &lines[static_cast<size_t>(next)];
        }
    }

    // 换格：行号跳过本格占的行，列区间与本格相交的那一格。
    const int want_row = (dir < 0) ? (here->slot.row - 1) : (here->slot.row + here->row_span);
    if (want_row < 0) return nullptr;
    const int col_lo = here->slot.col;
    const int col_hi = here->slot.col + here->col_span;
    const CellNode* target = nullptr;
    for (const CellNode& c : cells.nodes) {
        if (c.table != here->table || c.slot.row != want_row) continue;
        if (c.slot.col + c.col_span <= col_lo || c.slot.col >= col_hi) continue;
        target = &c;
        break;
    }
    if (target == nullptr) return nullptr;

    // 往下进目标格的第一行，往上进它的最后一行。跨页由行盒自己的页号带着走 ——
    //   目标格在下一页时这里拿到的就是下一页那一条。
    const int block =
        (dir < 0) ? (target->first_block + target->block_count - 1) : target->first_block;
    const std::vector<int>& own = view_.layout->linesOfBlock(block);
    if (own.empty()) return nullptr;
    const int pick = (dir < 0) ? own.back() : own.front();
    if (pick < 0 || pick >= n) return nullptr;
    return &lines[static_cast<size_t>(pick)];
}

/**
 * 表边上下键：走出这张表（最外层），落到表前那一段的末尾或表后那一段的开头。
 *
 * 表格是块级元素，光标可以从上下两端进出；走到文档首尾就停在原地。用块区间找目标，
 * 不用行盒次序 —— 嵌套表的"表外"就是外层格里的那一段，块区间天然对。
 *
 * @param cells 块↔格索引
 * @param dir 负 = 上，正 = 下
 * @param extend 是否扩展选区
 * @return 光标动了没有
 */
bool CaretResolver::stepOutOfTable(const CellIndex& cells, int dir, bool extend) {
    const int ti = cells.outermostTable(caretBlock());
    if (ti < 0 || ti >= static_cast<int>(cells.spans.size())) return false;
    const TableSpan& span = cells.spans[static_cast<size_t>(ti)];
    if (span.first_block < 0 || span.last_block < 0) return false;
    const int n = static_cast<int>(view_.stream->entries().size());
    const int target = (dir < 0) ? (span.first_block - 1) : (span.last_block + 1);
    if (target < 0 || target >= n) return false;
    const FlowPos at = (dir < 0) ? blockEnd(target) : blockStart(target);
    if (at == caretFlow()) return false;
    setCaretAtFlow(at, !extend);
    return true;
}

/**
 * 表外上下键：走进紧邻的那张表，落点按列位选格。
 *
 * 相邻那一条行盒已经给出"进哪一行"（往下是表首行、往上是表尾行），但它是格优先序里的
 * 首格/末格；进哪一列要按横坐标另选。按下标 ±1 直接用，表下那一段按 ↑ 就跑到最后一行
 * 的最后一列。
 */
bool CaretResolver::stepIntoTable(const CellIndex& cells, int dir, const LineBox& adjacent,
                                  float goal, bool extend) {
    if (view_.layout == nullptr) return false;
    const CellNode* nb = cells.nodeAt(adjacent.paragraph);
    if (nb == nullptr) return false;
    const int table = nb->table;
    const int target_row = nb->slot.row;

    // 这一行里横坐标最近的那一格：格的横向范围取它所有行盒的并集（一格折行时首行最宽）。
    const CellNode* target = nullptr;
    float best_d = 0.0f;
    for (const CellNode& c : cells.nodes) {
        if (c.table != table || c.slot.row != target_row) continue;
        float lo = 0.0f;
        float hi = 0.0f;
        bool seen = false;
        for (int b = c.first_block; b < c.first_block + c.block_count; ++b) {
            for (const int index : view_.layout->linesOfBlock(b)) {
                const LineBox& lb = view_.layout->lines[static_cast<size_t>(index)];
                lo = seen ? std::min(lo, lb.inline_origin_pt) : lb.inline_origin_pt;
                hi = seen ? std::max(hi, lb.inline_end_pt) : lb.inline_end_pt;
                seen = true;
            }
        }
        if (!seen) continue;
        const float d = (goal < lo) ? (lo - goal) : (goal > hi ? goal - hi : 0.0f);
        if (target == nullptr || d < best_d) {
            target = &c;
            best_d = d;
        }
    }
    if (target == nullptr) return false;
    // 换格之后仍要落到"这一格朝向来路的那一头"：往下进首行，往上进末行。
    const int block =
        (dir < 0) ? (target->first_block + target->block_count - 1) : target->first_block;
    const std::vector<int>& own = view_.layout->linesOfBlock(block);
    if (own.empty()) return false;
    const int pick = (dir < 0) ? own.back() : own.front();
    const LineBox& dst = view_.layout->lines[static_cast<size_t>(pick)];
    uint32_t cp = 0;
    int side = 0;
    hitTestInLine(dst, goal, &cp, &side);
    const FlowPos at = flowInBlock(dst.paragraph, cp, side);
    if (at == caretFlow()) return false;
    setCaretAtFlow(at, !extend);
    return true;
}

/**
 * 上下键：沿块轴走到相邻行，列位沿行内轴保持。
 *
 * 实现是"当前行盒在全局行数组里的下标 ±1 → 在目标行上按列位做一次行内命中"，不新增
 * 排版接口 —— 行盒数组本来就是按块轴排好的。到文档首/末时停在原地（返回假），但列位
 * 留着，于是"按到头上、再按回来"落的是同一个列位。
 *
 * 表内是唯一的例外：那里的数组次序是"格优先"，同列换格要按格索引找（见
 * cellVerticalNeighbour）；到了表边则走出表格（见 stepOutOfTable）。
 */
bool CaretResolver::moveCaretVertical(int dir, bool extend) {
    if (view_.layout->lines.empty() || dir == 0) return false;
    const int n = static_cast<int>(view_.layout->lines.size());
    const LineBox* cur_lb = findLineFor(caretFlow(), sel_.focus.affinity);
    if (!cur_lb) return false;
    int cur_i = -1;
    const std::vector<int>& block = view_.layout->linesOfBlock(caretBlock());
    if (!block.empty()) {
        for (int index : block) {
            if (&view_.layout->lines[static_cast<size_t>(index)] == cur_lb) {
                cur_i = index;
                break;
            }
        }
    } else {
        for (int i = 0; i < n; ++i) {
            if (&view_.layout->lines[static_cast<size_t>(i)] == cur_lb) {
                cur_i = i;
                break;
            }
        }
    }
    if (cur_i < 0) return false;

    // 列位：第一次按取自光标当前的行内坐标，之后连续按沿用（这就是"跨短行不丢列"）。
    if (!vertical_goal_valid_) {
        vertical_goal_pt_ = caretInlineAxisPt();
        vertical_goal_valid_ = true;
    }
    const float goal = vertical_goal_pt_;

    if (const LineBox* dst = cellVerticalNeighbour(*cur_lb, dir, cur_i)) {
        uint32_t cp = 0;
        int side = 0;
        hitTestInLine(*dst, goal, &cp, &side);
        const FlowPos at = flowInBlock(dst->paragraph, cp, side);
        if (at == caretFlow()) return false;
        setCaretAtFlow(at, !extend);
        vertical_goal_pt_ = goal;
        vertical_goal_valid_ = true;
        return true;
    }
    // 表内到边：走出表格。不许落到下面那条"数组下标 ±1"上 —— 那是格优先序里的
    //   右邻格，方向会从上下变成左右。
    if (view_.structure != nullptr) {
        const CellIndex& cells = view_.structure->cells_index;
        if (cells.nodeAt(cur_lb->paragraph) != nullptr) {
            return stepOutOfTable(cells, dir, extend);
        }
    }

    const int dst_i = cur_i + (dir < 0 ? -1 : 1);
    if (dst_i < 0 || dst_i >= n) return false;  // 到头了：不动，列位留着

    const LineBox& dst = view_.layout->lines[static_cast<size_t>(dst_i)];
    // 表外到边：走进紧邻那张表，进哪一格由列位定（见 stepIntoTable）。
    if (view_.structure != nullptr &&
        stepIntoTable(view_.structure->cells_index, dir, dst, goal, extend)) {
        return true;
    }
    uint32_t cp = 0;
    int side = 0;
    hitTestInLine(dst, goal, &cp, &side);
    const FlowPos at = flowInBlock(dst.paragraph, cp, side);
    if (at == caretFlow()) return false;

    setCaretAtFlow(at, !extend);
    // collapse 那一路会把列位清掉（它就是"别的定位"），这里再摆回去 —— 连续按要同一列。
    vertical_goal_pt_ = goal;
    vertical_goal_valid_ = true;
    return true;
}
}  // namespace heditor
