/**
 * 光标与位置解析：把文档产物与位置互相换算，并持有当前光标与选区。
 *
 * 为什么单独成类：引擎对外说 (段, 段内码点偏移) 加侧别，模型层说流位置，排版层说行盒 ——
 * 三套坐标之间的换算原先散在引擎里，与编辑、绘制、控件挤在同一个类上。而这三套坐标已经定
 * 下来了（阶段 1 落地：流位置是模型与引擎的对接口，行盒的字段形状不再变），所以这一层可以
 * 独立出来：它只读文档产物，不碰编辑、不碰绘制、不碰帧与窗口。
 *
 * 边界（按这条划，别让它长回去）：
 *   进 —— 流位置与文本坐标的互换、侧别与归属提示、行盒查找、光标与选区矩形（页面磅）、
 *         命中测试的行内一半、光标移动、选区与光标状态；
 *   不进 —— 页内像素换算（那是呈现侧的事）、页像素步距（宿主摆页的约定）、
 *         重排触发（移动光标会换占位集合，那是引擎的事，见 EditorEngine 的转发层）。
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/doc/api/control.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/node_id.h"
#include "core/doc/api/range.h"
#include "core/engine/block_stream.h"
#include "core/layout/api/layout.h"
#include "core/utils/api/types.h"

#include "core/engine/api/caret.h"

namespace heditor {
/**
 * 位置解析要读的那几样东西，全是只读。
 *
 * 为什么用视图而不是让解析器持引擎指针：解析器不该知道引擎还有编辑、绘制、审计那些事 ——
 * 一份只读输入把依赖面钉在编译期，多要一样就得改这个结构，看得见。引擎在每次重建文档与
 * 重排之后摆一次（见 EditorEngine::rebuildProjection 与 relayout）。
 */
class ControlIndex;

struct CellIndex;
struct StructureIndex;

struct PositionView {
    /**
     * 块流与它的派生量（全量块流、每块的起点与来源身份）。筛过的对象表也在这里，
     * 按用途挑：算流位置读全量，判"排版输入里有什么"读 objectsFor。
     */
    const BlockStream* stream = nullptr;

    /**
     * 流索引（树 → 流位置）。没持树时它为空。
     *
     * 持的是 optional 的地址而不是它内容的地址：流索引是"重建时 emplace 进去"的，
     * 第一次重建之前它还没建，取内容的地址会拿到空指针并一直空下去。
     */
    const std::optional<doc::FlowIndex>* flow = nullptr;

    /**
     * 控件下标到节点号的映射。
     */
    const std::vector<NodeId>* control_node_ids = nullptr;

    /**
     * 结构索引（含行内槽）；nullptr 时退回扫对象表。
     */
    const StructureIndex* structure = nullptr;

    /**
     * 节点号到控件下标的反查表。
     */
    const std::unordered_map<NodeId, int>* owner_index = nullptr;

    /**
     * 行盒与字形的排版产物。
     */
    const LayoutResult* layout = nullptr;

    /**
     * 这条流的内容原点（页面磅）。正文是 0；片段从 0 起排，落页要加上落页位移。
     */
    float origin_y = 0.0f;

    /**
     * 这条流画在哪一页。片段恒为"进入时那一页"；正文用行盒自己的页号。
     *
     * 页眉内容每一页都有，光标只能有一份 —— 不钉住的话，滚动到下一页时光标就换了地方。
     */
    int pinned_page = -1;

    /**
     * 页号钉住了没有（见 pinned_page）。为真时行盒的页号不算数。
     * @return true = 这条流的内容全在 pinned_page 这一页上
     */
    bool isPinned() const { return pinned_page >= 0; }

    /**
     * 流索引建好了没有。
     * @return true = 视图里有流索引
     */
    bool hasFlow() const { return flow != nullptr && flow->has_value(); }

    /**
     * 控件区间索引；没建结构索引时为空（调用方退回线性扫描）。
     *
     * 它就是结构索引里控件那一张表，不单独存指针：两个指针指向"同一份表的两个地址"时，
     * 更新漏一处就会出现控件索引是新表、格索引是旧表，而那种错配在画面上只是"某个位置
     * 找不到归属"。
     * @return 控件区间索引，或 nullptr
     */
    const ControlIndex* controlIndex() const;

    /**
     * 流索引（hasFlow 为真时才可用）。
     * @return 流索引
     */
    const doc::FlowIndex& flowIndex() const { return **flow; }
};

/**
 * 光标与选区的位置解析器。
 *
 * 状态只有四样：选区两端、行别、上下键的列位、光标条宽度。其余全是"读视图算出来"的 ——
 * 所以引擎重编译或重排之后只要重新摆一次视图，解析器不需要任何失效通知。
 */
class CaretResolver {
public:

    /**
     * 摆一次视图（重建文档或重排之后）。视图里存的是各容器的地址，容器不换对象就一直有效。
     *
     * @param v 只读输入（块流、流索引、行盒与控件集合的地址）
     */
    void setView(const PositionView& v) { view_ = v; }

    /**
     * 光标条宽度（磅）。引擎在 setCaretAndSelectionStyle 里把它转进来。
     *
     * @param w 光标条宽度（磅）
     */
    void setCaretWidthPt(float w) { caret_width_pt_ = w; }

    /**
     * 控件下标 ↔ 产生端句柄（持树时是控件节点 id）的翻译。
     *
     * 占位簇上记的是句柄，而光标侧别、命中测试与宿主报的都是下标 —— 差这一道翻译，
     * 共享边界上就是"括号排对了、光标却画到另一侧"。两个方向都在这里，读的是视图里那两张表。
     *
     * @param owner 产生端句柄（持树时是控件节点号）
     * @return 控件下标；找不到为 -1
     */
    int controlIndexOfOwner(NodeId owner) const;

    /**
     * 控件下标转产生端句柄。
     * @param control_index 控件下标
     * @return 句柄（节点号）
     */
    int slotOwnerOf(int control_index) const;

    /**
     * 某偏移上的行内对象统计。侧别与流位置都从它推出来（两者是同一件事的两种说法）。
     *
     * 分桶按"开括号 / 非开括号"而不是"开 / 闭"：行内原子既不是开也不是闭，但它同样占一格，
     * 而且默认侧别取"在所有控件之外、在所有原子之后"最说得通 —— 程序化定位到某个偏移时
     * 落在那一处内容的末尾，而不是夹进图片前面。于是 closes + opens 恒等于这一处压着的
     * 对象总枚数，侧别的上界与"跨过这一处所有对象"的偏移都用它，不必再单独记一个总数。
     */
    struct BracketCounts {
        /**
         * 非开括号的对象枚数（闭括号加原子）= "所有控件之外"那一侧的侧别。
         */
        int closes = 0;

        /**
         * 开括号的对象枚数。
         */
        int opens = 0;

        /**
         * 排在这个偏移前面的对象枚数（对象表按 cp 升序，也就是它的下标）。
         */
        int before = 0;
    };

    /**
     * 选区与光标：唯一真源。caret() 是它的投影（整格选区时投影到焦点那一格的末尾），
     * 两者不是两套状态。
     *
     * 整格时返回的是吸附到格边界的那一对（见 setCellRange），而不是用户按下/松开的那两个
     * 字符位置 —— 渲染与编辑都用这一个读数，于是"看到反白的格"与"删掉的格"不可能分叉。
     * 要用户那两个原值（往回拖回原格时要靠它恢复文字选区），用 rawSelection。
     * @return 选区（整格时是吸附到格边界的那一对）
     */
    Range selection() const {
        if (sel_cell_ && cell_lo_ >= 0 && cell_hi_ > cell_lo_) {
            // 整格覆盖可能只盖住选区的一段（选区从表外拖进来、或跨过一张表），编辑范围
            //   要取并集：只回格包络会把表外那一段文字从删除范围里丢掉。
            //   并集取两端各自的极值，不按角色配对：反向拖选时锚点在文档末，拿锚点配
            //   格的下沿、焦点配格的上沿，算出来的就是格包络本身，表外那两段整段消失。
            const FlowPos a = sel_.anchor.flow;
            const FlowPos f = sel_.focus.flow;
            const FlowPos lo = std::min(std::min(a, f), cell_lo_);
            const FlowPos hi = std::max(std::max(a, f), cell_hi_);
            // 方向跟着用户焦点走：向前拖的焦点在后，返回值也保持"anchor 在前"；
            //   向后拖则翻过来。begin / end 因此不变，而"删除之后光标落在哪一端"
            //   这类读 focus 的地方看到的仍是用户拖动的那一头。
            return f >= a ? Range{lo, hi} : Range{hi, lo};
        }
        return Range{sel_.anchor.flow, sel_.focus.flow};
    }
    /**
     * 一格的身份：它占的块区间，段号连续、半开。
     *
     * 为什么格的身份不能是流区间：空格的内容长度是 0，流区间退化成一个点，而"点"没有身份 ——
     * 空段不占流位，下一个块也起在同一个位置，于是"这一格"与"下一格的第一段"在流坐标上
     * 是同一个数。块区间是格自己的身份证：每格至少一个块，块区间两两不重叠。
     */
    struct CellBlocks {
        /**
         * 这一格占的块的起始下标。
         */
        int first = -1;

        /**
         * 这一格占几个块（空格也有，恒为正）。
         */
        int count = 0;

        /**
         * 这一格有没有内容。
         * @return true = count 不大于 0
         */
        bool empty() const { return count <= 0; }

        /**
         * 某个块在不在这格里。
         * @param para 块下标
         * @return true = 在这格的块区间里
         */
        bool holds(int para) const { return count > 0 && para >= first && para < first + count; }
    };

    /**
     * 用户按下 / 松开的那两个原值（没有吸附到格边界）。
     * 往回拖回原格时要靠它恢复文字选区 —— 对外露的 selection() 是吸附之后的那一对。
     *
     * @return 原样的选区
     */
    Range rawSelection() const { return Range{sel_.anchor.flow, sel_.focus.flow}; }

    /**
     * 有没有文字被选中。整格但内容为空的格不算（那一条问的是 selectionIsCell）。
     *
     * @return true = 两端不重合
     */
    bool hasSelection() const { return !sel_.empty(); }

    /**
     * 整格选区覆盖的每一格（按块号升序，一格一份块区间）。
     *
     * 为什么不是"首格首到末格末"那一条：跨行拖选要的是矩形那一块，而矩形在流里不是区间 ——
     * 从第二行第三列拖到第三行第五列，选区的流区间会顺带把第三行前四列包进来（文档顺序是
     * 逐行的，一跨行就整行）。所以这里记的是"选中了哪几格"，流包络只是它们的 min/max。
     * 空表示没有逐格信息（全选那一路），渲染与删除都退回按包络算。
     *
     * @return 选中的每一格（块区间，按块号升序）
     */
    const std::vector<CellBlocks>& cellBlocks() const { return cell_blocks_; }

    /**
     * 选区是"单元格选区"还是"文字选区"。
     *
     * 这两套不是同一件事的粗细两档，而是两条独立的操作线：文字选区只盖文字（拖选、Shift
     * 扩展、程序化设区间都会落在这里），单元格选区整格反白（含内边距与显式行高多出来的
     * 空白），只能由"整格"这个动作产生（点格内左侧的边距带、三击）。全选也按整格铺满 ——
     * 与 Word 同一条（Ctrl+A 之后表格是整片反白）。
     * 靠几何去猜（"选区正好覆盖了整段"⇒ 一定是整格）是不行的：把文字一路选到最后一个字
     * 与选整格的位置一模一样，猜出来的结果就是"选到行尾就跳成整格"。
     *
     * 空格也成立：内容是空的（sel_ 一对相等的端点），但粒度确实是整格 —— 反白要铺满它。
     * 与 hasSelection 分工：那一个问"有没有文字被选中"，这一个问"选的是什么粒度"。
     * @return true = 选的是整格
     */
    bool selectionIsCell() const { return sel_cell_ && (!sel_.empty() || !cell_blocks_.empty()); }

    /**
     * 选区是否吸附到了格边界上（整格覆盖把整个选区包住了）。
     *
     * 与 selectionIsCell 的差别在"全选"：那一个为真，但端点没有吸附（全篇不是一格），
     * 删除要按"逐格清空"走的时候判这一个 —— 全选仍然按整篇删除。
     *
     * 选区从表外拖进来时不为真：那时包络只盖住表那一段，表外的文字还要按流区间删，
     *   表本身由"整表被跨过"那一条删。判据是包含关系，不是"有没有逐格信息"。
     * @return true = 端点已经吸附到格边界
     */
    bool hasCellRange() const {
        if (!sel_cell_ || cell_blocks_.empty()) return false;
        return sel_.anchor.flow >= cell_lo_ && sel_.anchor.flow <= cell_hi_ &&
               sel_.focus.flow >= cell_lo_ && sel_.focus.flow <= cell_hi_;
    }

    /**
     * 整格选区的意图（表、行列矩形、焦点格）；没有整格选区时是空矩形（见 CellRange::empty）。
     *
     * 读数读它，不要从块区间反算行列：块区间不带行列号，反算一遍就是第二份口径。
     * @return 当前的整格矩形
     */
    const CellRange& cellRange() const { return cell_range_; }

    /**
     * 行别：折行处同一个位置属于两行（上一行行尾 / 下一行行首），只有点击落点会带非零值。
     * @return 行别
     */
    int lineAffinity() const { return sel_.focus.affinity; }

    /**
     * 整篇的选区矩形（页面坐标，磅）。判据与审计用它，呈现不要用 —— 用 selectionRectsIn。
     *
     * @return 整篇的选区矩形
     */
    std::vector<PageRect> selectionRects() const;

    /**
     * 限定页范围的选区矩形（页面坐标，磅）。整篇选中的矩形条数是"文档行数"这个量级，
     * 而呈现每拍都要过一遍 —— 限页之后这一笔只随看得见的行数走。
     *
     * @param first_page 窗口首页
     * @param count 窗口页数（<= 0 表示不限页）
     * @return 落在窗口内的那一部分
     */
    std::vector<PageRect> selectionRectsIn(int first_page, int count) const;

    /**
     * 重排之后重新投影一次光标：输入（段, 偏移, 侧别）不变，但排版换了簇表，簇吸附要按
     * 新表再来一遍。收敛 —— 第二次不会再触发重排。
     * @param extend true = 扩展选区
     */
    void reprojectCaret(bool extend);

    /**
     * 重编译之后把选区两端按段内位置落回新基。
     *
     * 选区两端存的是全局流位置，而基（块起点表）换了之后同一个数字含义就变了 —— 前面某
     * 一段变长之后它会静默漂到相邻位置。两端都按"段内位置"重算；只落 focus 会把 anchor
     * 收成空选区（症状是"Shift 扩展之后来一次重编译，选区就没了"）。
     * @param anchor_para anchor 的段号
     * @param anchor_rel anchor 的段内流位置
     * @param focus_para focus 的段号
     * @param focus_rel focus 的段内流位置
     */
    void rebaseSelection(int anchor_para, int anchor_rel, int focus_para, int focus_rel);

    /**
     * 这一段的全量对象表（按码点升序，含被显示名单藏起来的括号）。侧别、流位置与括号
     * 统计都从它推出来 —— 流位置把每一枚对象都算进去，筛过的表数出来的下标是错的。
     *
     * @param para 段号（块下标）
     * @return 对象表（没有对象时为空）
     */
    const std::vector<InlineObject>& objectsFor(int para) const;

    /**
     * 某偏移上压着的行内对象统计。
     * 侧别与流位置都从它推出来 —— 两者是同一件事的两种说法：
     * 流位置 = 码点偏移 + 排在它前面的边界数 + 侧别。
     *
     * @param para 段号（块下标）
     * @param cp 段内码点下标
     * @return 开 / 非开两桶与"排在它前面"的枚数
     */
    BracketCounts bracketCountsAt(int para, size_t cp) const;

    /**
     * 流位置对齐到字素簇边界。
     *
     * 簇按码点定义，所以走一次"流位置 → 地址 → 簇边界 → 流位置"；侧别取这个位置自己的那一槽，
     * 不复用调用方的。已经落在边界上时原样返回，多挪一格会把落点带离光标。
     * @param flow 全局流位置
     * @return 对齐后的全局流位置；越界时原样返回
     */
    FlowPos snapFlowToCluster(FlowPos flow) const;

    /**
     * 把光标摆到一个流位置上（吸附到字素簇边界）。只摆位置、不触发重排。
     *
     * 只给同一行内的移动用（行首 / 行尾）；跨块的落点要走引擎那条带括号收口的路。
     *
     * @param flow 目标流位置
     * @param extend true = 扩展选区（锚点不动）
     * @param line_aff 行别（-1 = 按位置推）
     */
    void placeCaret(FlowPos flow, bool extend = false, int line_aff = -1);

    /**
     * 块内第 cp 个码点处的第 side 槽 → 全局流位置。
     *
     * 全仓唯一一处把"块内码点序号 + 槽序号"加成位置的算式。入参是排版自己的下标
     *   （簇表按码点索引、行盒按块内下标切），不是坐标 —— 调用方一律先从流位置派生出
     *   这两个数，算完立刻回到流位置，不让它们跨出这一层。
     * @param block 块号（数组下标）
     * @param cp 块内码点序号
     * @param side 侧别（这一处跨过了几枚括号）
     * @return 全局流位置
     */
    FlowPos flowInBlock(int block, size_t cp, int side) const;

    /**
     * 把流位置夹进文档范围：越界的那一端收到能到的最远处。
     * @param flow 全局流位置
     * @return 夹取后的流位置
     */
    FlowPos clampFlow(FlowPos flow) const;

    /**
     * 一簇之后的第一个位置（簇上界）。已经落在簇边界上时原样返回。
     * @param flow 全局流位置
     * @return 下一个插入点
     */
    FlowPos clusterCeilFlow(FlowPos flow) const;

    /**
     * 前一簇的起点（退格删的那一段的左端）。块首没有"前一簇"，原样返回。
     *
     * 侧别取这一处括号的最末一槽：退格删的是文字，不连括号一起删。
     * @param flow 全局流位置
     * @return 左端插入点
     */
    FlowPos clusterPrevFlow(FlowPos flow) const;

    /**
     * 这个位置是不是在本块内容的最前面 / 最后面（决定退格退成合并还是删字）。
     * @param flow 全局流位置
     * @param at_end true = 问"在末尾"，false = 问"在开头"
     * @return true = 就是那个端点
     */
    bool atBlockEdge(FlowPos flow, bool at_end) const;

    /**
     * 这个位置在本块内的码点序号（块内下标，不是位置）。
     * @param flow 全局流位置
     * @return 块内码点序号
     */
    int cpAtFlow(FlowPos flow) const;

    /**
     * 段内相对流位置 → 段内码点偏移：减掉这一处对象占的位置。
     *
     * @param block 块号（数组下标）
     * @param rel 段内相对流位置
     * @return 段内码点偏移
     */
    int cpInBlock(int block, int rel) const;

    /**
     * 第 para 块内容起点的流位置。
     * @param para 块下标（调用方保证在范围内）
     * @return 全局流位置
     */
    FlowPos blockStart(int para) const;

    /**
     * 第 para 块内容占几个流位置（流索引给的权威段长）。
     * @param para 块下标（调用方保证在范围内）
     * @return 位数
     */
    int blockSpan(int para) const;

    /**
     * 第 para 块内容的末尾流位置：起点加长度。
     *
     * 块末尾只有这一个算式（起点加长度）。写在调用处的话，七八处各算一遍，改口径时得一处
     * 处找；而少算一位的表现是"末段最后一格选不到"。
     * @param para 块下标（调用方保证在范围内）
     * @return 全局流位置
     */
    FlowPos blockEnd(int para) const;

    /**
     * 任意流位置落在哪一块（派生）。块起点按块序单调，二分取最后一个起点不超过它的块。
     * caretPara 是它在 focus 上的特例 —— 选区另一端的段号也走这里。
     * @param f 流位置
     * @return 块下标
     */
    int blockForFlow(FlowPos f) const;

    /**
     * 任意流位置的段内流位置（派生）= 它减本段起点。
     * @param f 流位置
     * @return 段内相对流位置
     */
    int relForFlow(FlowPos f) const;

    /**
     * 任意流位置的侧别（派生）：段内流位置减去"这个偏移在流里占的起点"就是跨过的边界枚数。
     * 没有"存着的侧别"可以失配，所以既不需要失效标记，也不需要拿边界枚数去卡它。
     * @param f 流位置
     * @return 侧别
     */
    int sideForFlow(FlowPos f) const;

    /**
     * 这一段的簇表与当前文本对不对得上。
     *
     * 排版之后文档又改过（命令改了树但还没重排）时表就是旧的：此时按它吸附会让落点
     * 落到上一个字。判据是表尾的码点数与当前段落长度是否相等。
     * @param para 段号
     * @param starts 簇起点表
     * @return true = 表与当前文本对得上
     */
    bool clusterTableFresh(int para, const std::vector<uint32_t>& starts) const;

    /**
     * 吸附到字素簇边界：不大于 offset 的最近簇起点。偏移落在一个簇中间时退回它的开头。
     * @param para 段号（块下标）
     * @param offset 段内码点偏移
     * @return 簇起点
     */
    size_t snapToCluster(int para, size_t offset) const;

    /**
     * 下一个簇边界：大于 offset 的最小簇起点；没有（或这一段没有簇表）就返回 offset。
     *
     * 与 snapToCluster 配成一对（那个是"<= offset 的最大簇起点"）。前删要用它找"下一个可删
     * 边界"—— 删一个簇而不是删一个码点，否则 e + U+0301 会被拆开，留下一个孤立的组合重音。
     *
     * @param para 段号（块下标）
     * @param offset 段内码点偏移
     * @return 下一个簇起点；没有则为 offset
     */
    size_t clusterCeilAt(int para, size_t offset) const;

    /**
     * 光标侧别（派生）= focus 的侧别，与 caret() 同源，不可能不同步。
     * @return 光标侧别
     */
    int caretSide() const;

    /**
     * 光标那一处的归属（控件下标）。按光标的流位置查控件内容区间（ControlSpans），不是
     *   独立状态；不在任何控件里返回外侧哨兵，控件集合为空返回 -1。
     *
     * @return 控件下标；-1 = 没有控件；LineBox::kInlineOffsetOuter = 在所有控件之外
     */
    int caretFieldHint() const;

    /**
     * 折行处的行别：这个流位置该贴哪一行（0 = 上一行行尾，1 = 这一行行首）。
     *
     * 折行处同一个文字偏移压着两行，光看偏移分不出"上一行行尾"与"下一行行首"。
     *   行别不能只看"点在哪一行"：方向键跨过折行时没有点击，得由流位置自己说 ——
     *   光标是"贴着左边那一格"，左边那一格排在哪一行，光标就在那一行。
     *   症状举例：控件跨行、闭括号落在下一行行首时，闭括号之后那个位置的偏移与
     *   "内容末尾"相同，按贴上一行画就跳到上一行去了。
     *
     * @param f 流位置
     * @return 0 或 1
     */
    int lineAffinityAtFlow(FlowPos f) const;

    /**
     * 光标那一段（派生）：focus 落在哪一块。
     *
     * 不能借块内下标反推：段间的位置会被归到相邻段的端点，这里要的是"这个位置属哪一块"。
     * 端点；这里要的是"focus 归属哪一块"，段尾那个位置（段落标记所在位）必须仍算本段。
     * @return 光标所在块的下标
     */
    int caretBlock() const;

    /**
     * 段内流位置（派生）= focus 减本段起点。
     * @return 光标的段内相对流位置
     */
    int caretRel() const;

    /**
     * 光标位置（派生）：段号 + 段内码点偏移，由光标的流位置投影出来 —— 不是独立状态。
     * 光标的流位置通常就是 focus，整格选区例外：它是焦点那一格的末尾（见 cell_caret_）。
     * @return 光标位置（段号 + 段内码点偏移）
     */
    FlowPos caret() const;

    /**
     * 把光标摆到一个流位置上（绝对）。位置与侧别一次算准 —— 不猜、不查区间。
     *
     * 编辑路径全用它：删除后的落点是删除区间的起点、插入后是插入区间的终点、Tab 的目标、
     * 撤销恢复的位置，它们都已经是流位置。只留下一个码点偏移、再由"最内层含端点"猜回侧别的话，
     * 猜错的表象就是"删一个字光标跳一格"：删完"天"，落点会被猜成 ]中 之前，
     * 而它该在 ]中 之后（＝被删那个字所在的位置）。
     * @param flow 目标流位置
     * @param collapse 为真时把选区收成空选区（只挪焦点端）
     * @param line_aff 行别（0 贴上一行、1 贴下一行、-1 = 不给）
     * @return true = 摆好了
     */
    bool setCaretAtFlow(FlowPos flow, bool collapse = true, int line_aff = -1);

    /**
     * 程序化设选区（宿主恢复、探针摆位）。两端各自夹到文档流的合法范围内 —— 越界的那
     * 一端收到能到的最远处，不会让一个悬空端点把后面的几何全带偏。
     * @param r 选区
     * @return true = 摆好了
     */
    bool setSelection(Range r);

    /**
     * 只搬锚端，焦点端与行别都不动。
     *
     * 拖选从控件内部起手时要它：按下那一刻已经把焦点端夹到块外了，锚端得放回按下的位置。
     * 不能借 setSelection —— 那会把行别清成 0，折行处的焦点端会画到上一行行尾。
     * @param anchor 新的锚端流位置（越界夹到文档流两端）
     * @return true = 搬好了
     */
    bool setAnchorAtFlow(FlowPos anchor);

    /**
     * 整格选区：把 range 这块矩形记成"单元格选区"，其余状态都由它派生。
     *
     * 意图只存这一份（表、行列范围、焦点格）。块区间、流包络、渲染用的合并区间、插入点
     * 都由 setCellRange 一次产出 —— 分散算的话，改一处忘另一处，反白就会与删除范围分家。
     * 展开按格的合并跨度判相交：跨进矩形的合并格算选到它。
     *
     * @param range 选中的矩形与焦点格
     * @param cells 块↔格索引（块区间由它展开，不再现场扫表格）
     * @return true = 记下了；矩形里不足两格（表格结构刚变过）时为假，且状态未改
     */
    bool setCellRange(const CellRange& range, const CellIndex& cells);

    /**
     * 一块矩形里有哪几格（块区间），以及焦点格的末尾。
     *
     * 只算不记：调用方可能要把好几张表的矩形拼成一次覆盖（选区跨过表格时就是那样），
     *   逐块记住再合并会让"改一处忘另一处"重新长出来。
     *
     * @param range 矩形与焦点格
     * @param cells 块↔格索引
     * @param out 追加写在这里（按格序，不排序去重 —— 那一步在 setCellCoverage）
     * @param focus_caret 写回焦点格末尾的流位置；矩形里没有焦点格时不写
     * @return 写进去几格
     */
    int cellsInRange(const CellRange& range, const CellIndex& cells, std::vector<CellBlocks>* out,
                     FlowPos* focus_caret) const;

    /**
     * 整格覆盖：一次给出一批格，可以跨表。
     *
     * 选区跨过表格时每张表各自贡献一批格，一次交给这里 —— 粒度是"这一批格整格反白"，
     *   不是"某一张表的矩形"。包络、渲染用的合并区间与插入点都由它一次派生。
     *
     * @param picked 覆盖到的每一格（块区间，可跨表）
     * @param focus_range 焦点那一张表的矩形（读数用；焦点在表外时传空矩形）
     * @param caret_flow 插入点（焦点格的末尾）；-1 = 不钉住，光标留在焦点端
     * @return true = 记下了；picked 为空时为假
     */
    bool setCellCoverage(std::vector<CellBlocks> picked, const CellRange& focus_range,
                         FlowPos caret_flow);

    /**
     * 取消整格吸附：退回文字选区（选区本身不动）。
     */
    void clearCellRange();

    /**
     * 取消选区：anchor 收到 focus，焦点端不动 —— 光标留在原地。
     */
    void clearSelection();

    /**
     * 全选：文档首到文档末。
     *
     * 末端是"最后一块的段内末端"（块起点 + 本块占的位数），而不是下一块之前那个段落标记
     * 所在的位置 —— 段落标记不属于任何一段的内容，够不到它。
     * @return true = 选好了
     */
    bool selectAll();

    /**
     * 找到包含该位置的行盒。
     *
     * 折行处有两个候选：上一行的末尾与下一行的开头是同一个位置（偏移与侧别都一样），
     * aff 就是选哪一个 —— 0 取先遇到的那一枚（上一行），大于 0 取最后一枚（下一行）。
     * 不选的话点下一行行首会画到上一行行尾，连按两下 Down 也会"原地不动"（当前行取成
     * 上一行，Down 落到下一行，位置与光标一模一样）。
     * @param pos 文本坐标
     * @param aff 行别（0 = 取上一行，大于 0 取下一行）
     * @return 行盒；找不到为 nullptr
     */
    const LineBox* findLineFor(FlowPos pos, int aff = 0) const;

    /**
     * 某个位置的页号与页面矩形（磅）。光标那一处用它；任何位置都能问，与 caretRectPt 差一个入参。
     *
     * @param pos 文本坐标
     * @param page_out 写回页号
     * @param out 写回矩形（页面坐标，磅）
     * @return true = 找到了行盒
     */
    bool caretRectFor(FlowPos pos, int* page_out, Rect* out) const;

    /**
     * 任意 Position 的页面矩形（磅）。行别取 Position.affinity，侧别由流位置派生。
     * @param pos 位置
     * @param page_out 写回页号
     * @param out 写回矩形
     * @returns true = 找到了行盒
     */
    bool caretRectFor(const Position& pos, int* page_out, Rect* out) const;

    /**
     * 当前光标的页面矩形（磅）。光标不可见或找不到行盒时返回假。
     *
     * @param out 写回值
     * @return true = 找到了行盒
     */
    bool caretRectPt(Rect* out) const;

    /**
     * 光标所在页（绝对页号）。宿主拿它决定窗口锚在哪、输入法框摆在哪。
     *
     * @return 页号；-1 = 找不到行盒
     */
    int caretPage() const;

    /**
     * 光标是否落在竖排的段里。宿主据此把方向键按物理方向映射 —— 竖排的行内轴是竖直的，
     * 上下走字、左右换列（见 keyToOp）。
     *
     * @return true = 这一段的行内轴是竖直的
     */
    bool caretVertical() const;

    /**
     * 光标所在段的列序：中日竖排列自右向左（反向），蒙文竖排列自左向右。
     * 取自段自己的书写模式，不从行盒推 —— 行盒上的 sideways 只是"字形要不要转"，
     * 与列序是两件事，拿它代用会在将来加"侧倒但列序反向"的组合时静默出错。
     * @return true = 列序反向（第一列在最右）
     */
    bool caretBlockReversed() const;

    /**
     * 在某一行里按"沿行内轴的页面坐标"（横排 x / 竖排 y）命中插入点。
     *
     * 每个插入点的势力范围是它到相邻插入点的中点；落在某个簇的后半段时，落点是下一个簇的
     * 首码点 —— 这就是"字素不可切分"的正确语义（点 e+U+0301 的右半边，光标跑到它后面，
     * 而不是钻进它内部）。hitTestPt 与上下键共用它，免得两份实现分头长出不同的势力范围。
     * @param lb 行盒
     * @param inline_page_pt 沿行内轴的页面坐标
     * @param cp_out 写回码点下标
     * @param side_out 写回侧别
     */
    void hitTestInLine(const LineBox& lb, float inline_page_pt, uint32_t* cp_out,
                       int* side_out) const;

    /**
     * 光标沿行内轴的页面坐标 —— 上下键的列位就是它。找不到行盒返回 0。
     * @return 光标沿行内轴的页面坐标
     */
    float caretInlineAxisPt() const;

    /**
     * 表格里的块轴邻居：同列的上/下一格，或同一格里的相邻行。
     *
     * 行盒数组按格优先排，按数组下标上下走就是"从左到右"；表内要按格索引另找一条。
     * 到表边时返回空，调用方据此走出表格（见 stepOutOfTable）。
     *
     * @param cur 当前行盒
     * @param dir 负 = 上，正 = 下
     * @param cur_i 当前行盒在行数组里的下标
     * @return 目标行盒；到表边时为 nullptr
     */
    const LineBox* cellVerticalNeighbour(const LineBox& cur, int dir, int cur_i) const;

    /**
     * 表边上下键：走出最外层表格，落到表前一段的末尾或表后一段的开头。
     *
     * @param cells 块↔格索引
     * @param dir 负 = 上，正 = 下
     * @param extend 是否扩展选区
     * @return 光标动了没有
     */
    bool stepOutOfTable(const CellIndex& cells, int dir, bool extend);

    /**
     * 表外上下键：走进紧邻的那张表，落点按列位选格。
     *
     * 相邻那条行盒给出"进哪一行"，但它是格优先序里的首格/末格；进哪一列要按横坐标
     * 另选 —— 直接用下标会落到首格第一行或末格最后一行。
     *
     * @param cells 块↔格索引
     * @param dir 负 = 上（进表尾行），正 = 下（进表首行）
     * @param adjacent 紧邻的那条行盒（已经在表里）
     * @param goal 列位（页内横坐标，磅）
     * @param extend 是否扩展选区
     * @return 光标动了没有
     */
    bool stepIntoTable(const CellIndex& cells, int dir, const LineBox& adjacent, float goal,
                       bool extend);

    /**
     * 按簇走 dcp 步（正 = 向后）。到文档两端时停住。
     *
     * @param dcp 走几个字（负 = 向前）
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretBy(int dcp, bool extend);

    /**
     * 到所在行的行首（不是段首）：Home 的语义。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretToLineStart(bool extend);

    /**
     * 到所在行的行尾（不是段尾）：End 的语义。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretToLineEnd(bool extend);

    /**
     * 到文档首 / 文档末（Ctrl+Home / Ctrl+End）。
     *
     * 落点用流位置给（块起点 / 块起点 + 本块占的位数），不走文本坐标 —— 段末那个位置在
     * 文本坐标里与"下一段段首"是同一个偏移，翻回来会跑到下一段去。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretToDocStart(bool extend);

    /**
     * 到文档末。落点用流位置给（最后一块的段内末端），不走文本坐标 ——
     * 段末那个位置在文本坐标里与下一段段首是同一个偏移。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretToDocEnd(bool extend);

    /**
     * 上下键：沿块轴走到相邻行，列位沿行内轴保持。
     *
     * 实现是"当前行盒在全局行数组里的下标 ±1 → 在目标行上按列位做一次行内命中"，不新增
     * 排版接口 —— 行盒数组本来就是按块轴排好的。到文档首/末时停在原地（返回假），但列位
     * 留着，于是"按到头上、再按回来"落的是同一个列位。
     *
     * @param dir 方向（负 = 向上 / 向左）
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    bool moveCaretVertical(int dir, bool extend);

    /**
     * 光标位置（流位置 + 行别）。
     * @returns 光标位置
     */
    Position position() const;

    /**
     * 按 Position 摆光标。
     *
     * 不要先拆成 (段, cp, 侧别) 再拼回来：那样中间要经过一次"文本投影"，而投影对
     * 段间那些位置（段落标记、格边界）没有对应物。流位置进、流位置落，一步到底。
     *
     * @param p 位置；affinity 传 -1 表示按位置自己推
     * @param collapse true = 顺带清掉选区（定位）；false = 只搬焦点端（扩展）
     * @returns true = 摆位成功
     */
    bool setPosition(const Position& p, bool collapse = true);

    /**
     * 选区两端的位置。
     * @returns 选区
     */
    TextSelection selectionPositions() const;

    /**
     * 按一对 Position 摆选区。
     * @param s 选区
     * @returns true = 摆位成功
     */
    bool setSelectionPositions(const TextSelection& s);

private:

    /**
     * 光标的流位置（见 cell_caret_）：整格选区时是焦点那一格的末尾，否则就是 focus。
     * caretPara / caretRel / caretSide 三处派生都从这里取，光标位置因此只有一个真源。
     */
    FlowPos caretFlow() const;

    /**
     * 段内位置夹进这一段的段长（rebaseSelection 用）。
     * @param para 段号
     * @param rel 段内流位置
     * @return 夹取后的段内流位置
     */
    FlowPos clampRelIntoBlock(int para, int rel) const;

    /**
     * 把流位置收拾成"光标真能停的那一格"（出空隙、吸簇边界），见 setCaretAtFlow。
     * @param f 流位置
     * @return 收拾后的流位置
     */
    FlowPos settleFlow(FlowPos f) const;

    /**
     * 已解析出文本位置、行别与侧别之后的光标矩形。
     * @param pos 文本位置
     * @param line_aff 行别
     * @param side 侧别
     * @param page_out 写回页号
     * @param out 写回矩形
     * @returns true = 找到了行盒
     */
    bool caretRectResolved(FlowPos pos, int line_aff, int side, int* page_out, Rect* out) const;

    /**
     * 只读输入（见 PositionView）。每次重建文档与重排之后由引擎摆一次。
     */
    PositionView view_{};

    /**
     * 选区两端（唯一真源）。方向有意义：anchor 是不动的那一端。
     */
    TextSelection sel_{};

    /**
     * 选区的粒度（见 selectionIsCell）。它只活在一次"整格"动作之后，直到下一次定位或扩展。
     *
     * cell_lo_ / cell_hi_ 是整格时的流包络（渲染与编辑的端点摘要）；-1 表示没有吸附
     * （文字选区或全选）。两者与 sel_cell_ 必须同时成立：sel_cell_ 为真而端点是 -1 是
     * "全选"那一支，走的仍是 sel_ 自己（全选本来就覆盖整篇，不需要吸附）。
     */
    bool sel_cell_ = false;

    /**
     * 整格选区的流包络起点；-1 = 没有吸附。
     */
    FlowPos cell_lo_ = -1;

    /**
     * 整格选区的流包络终点（不含）；-1 = 没有吸附。
     */
    FlowPos cell_hi_ = -1;

    /**
     * 选中了哪几格（见 CellBlocks）。
     */
    std::vector<CellBlocks> cell_blocks_;

    /**
     * 上面那几份块区间合并之后的结果（升序、两两不相交、相邻的并成一份）。
     *
     * 渲染每过一行都要问一次"这段在一格被选中的格子里吗"，而块区间可以嵌套（外层格
     * 包着内层表）—— 直接对 cell_blocks_ 二分会漏掉"外层格盖住、内层格没选"那种位置。
     * 合并成不相交之后，一次二分就能答。
     */
    std::vector<Range> cell_mask_;

    /**
     * 某个块是否落在某个被选中的格里（渲染按行盒筛用）。没有逐格信息时恒真 ——
     * 全选那一路按包络铺，没有逐格信息可筛。
     *
     * @param para 段号（块下标）
     * @return true = 这一块在被选中的格子里（没有逐格信息时恒真）
     */
    bool cellCoversPara(int para) const;

    /**
     * 整格选区的插入点（全局流位置），-1 = 没有（插入点就是 focus）。
     *
     * 为什么与 sel_.focus.flow 分开：拖选时 focus 是鼠标落下那一格里的任意位置，每动一下
     * 就变一次；而整格选区的插入点应当是"焦点那一格的末尾"，格内移动不该让它逐字漂。
     * 读 focus 的那几处（渲染、编辑、输入法定位）因此统一走 caretFlow()。
     */
    FlowPos cell_caret_ = -1;

    /**
     * 整格选区的意图（见 CellRange）。随 sel_cell_ 一起建立与清除 —— 这份是"用户选了
     * 什么"的原值，块区间、流包络、掩码、插入点都是它的投影。
     */
    CellRange cell_range_;

    /**
     * 上下键的列位有没有取过（见 moveCaretVertical）。
     */
    bool vertical_goal_valid_ = false;

    /**
     * 上下键的列位（沿行内轴的页面坐标，磅）。
     */
    float vertical_goal_pt_ = 0.0f;

    /**
     * 光标条宽度（磅）。与 EngineConfig::caret_width_pt 同一档，引擎每次摆视图时覆盖它。
     */
    float caret_width_pt_ = 0.5f;
};

}  // namespace heditor
