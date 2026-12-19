/**
 * 命令层：一次编辑怎么变成一条事务。
 *
 * 为什么单独成类：编辑入口原先散在引擎上（插入、退格、前删、分段、合并、缩进、删控件、
 * 改控件属性），每个入口都自己算步骤、自己拼事务、自己摆光标 —— 加一种编辑就要再抄一遍
 * 这套。而"一次编辑"的输入已经定下来了（阶段 1 落地：流位置是模型与引擎的对接口，编译
 * 产物是位置解析的唯一输入），所以这一层可以独立出来。风格切换、插图片、插表格将来都只是
 * 这里多一个命令，不必再碰引擎。
 *
 * 边界（按这条划，别让它长回去）：
 *   进 —— 落点判定（策略）、步骤构造、事务与撤销快照、光标落点、控件边界上的四条删除规则；
 *   不进 —— 编译产物的重建（命令只把事务交出去，见 EditHost）、排版、绘制、帧与窗口、
 *         控件查询与光标移动。
 *
 * 依赖方向：只认 EditView 与 EditHost 两个接口，不持引擎指针 —— 多要一样就得改这两个
 * 结构，依赖面在编译期看得见（与 CaretResolver 的 PositionView 同一套办法）。
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/compile/api/compile_result.h"
#include "core/doc/api/capability.h"
#include "core/doc/api/char_format.h"
#include "core/doc/api/control.h"
#include "core/doc/api/document.h"
#include "core/doc/api/edit_mode.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/range.h"
#include "core/doc/api/session.h"
#include "core/doc/api/step_types.h"
#include "core/doc/api/table_ops.h"
#include "core/engine/api/rejection.h"
#include "core/engine/block_entry.h"
#include "core/engine/caret.h"
#include "core/engine/control_spans.h"
#include "core/layout/api/layout.h"

namespace heditor {
class ControlIndex;
struct StructureIndex;

/**
 * 命令层交步骤的出口。引擎实现它：把整批步骤落到修订上，再把产物按新修订重算出来。
 *
 * 为什么是接口而不是回调：引擎就是唯一实现，而编辑是每次按键都要走的一步，虚调用比
 * std::function 少一层间接，也不必每次重排都重建一次闭包。
 */
class EditHost {
public:

    virtual ~EditHost() = default;

    /**
     * 把一批步骤交出去。返回 false 表示这一步没做成（步骤没落地、产物没重建），
     * 命令层据此中止整条编辑 —— 与"用户按的那一下没生效"同一口径。
     * @param steps 这一批步骤
     * @param dirty_para 起始脏段（-1 = 整篇重排）
     * @param selection_before 编辑前的选区
     * @param selection_after 编辑后的选区
     * @param merge 与上一次提交的关系（连续拖拽只留一步，见 doc::MergeRun）
     * @param story 这批步骤的流位置属于哪条内容流（见 story.h）；整批只能是同一条
     * @return false = 这一步没做成（步骤没落地、产物没重建）
     */
    virtual bool commitSteps(std::vector<Step> steps, int dirty_para, Range selection_before,
                             Range selection_after, doc::MergeRun merge, doc::StoryId story) = 0;
};

/**
 * 命令层的输入与写口，全是地址（与 PositionView 同一套办法：摆一次就够，因为容器都是
 * 引擎的成员对象、不换对象）。
 *
 * 与 PositionView 有一处不同：位置解析只读，而命令是"改文档"的那一层，所以树与光标是
 * 可写的。谁把某个容器换成了另一个对象（move 走、重新 new 一个），这里就是唯一的失效点。
 */

struct EditView {
    /**
     * 步骤的出口（引擎）。
     */
    EditHost* host = nullptr;

    /**
     * 文档（只读）。命令层只从它读"落点处是什么"，写一律经 EditHost 落成新修订。
     */
    const doc::Doc* doc = nullptr;

    /**
     * 落点与选区的写口。
     */
    CaretResolver* caret = nullptr;

    /**
     * 这一拍编辑的是哪条内容流（正文 / 页眉页脚）。
     *
     * 流位置只在同一条流里有意义：光标、流索引、块流三者必须说的是同一条。命令层不判断它
     * 对不对，只把它随步骤一起交出去 —— 落了哪条流由视图决定，不由命令猜。
     */
    doc::StoryId story{};

    /**
     * 流索引（树 → 流位置）。没持树时它为空。
     *
     * 持的是 optional 的地址而不是它内容的地址：流索引是"重建时 emplace 进去"的，第一次
     * 重建之前它还没建，取内容的地址会拿到空指针并一直空下去（见 TRAPS 81）。
     */
    const std::optional<doc::FlowIndex>* flow = nullptr;

    /**
     * 块流与它的派生量（全量块流、每块的起点与来源身份）。删除那路算流位置时
     * 读全量对象表 —— 被隐藏的括号同样占流位置。
     */
    const BlockStream* stream = nullptr;

    /**
     * 表格的逻辑格（每格的内容块区间）。整格删除要按格清空时用它 ——
     * 这里是排版输入，不是排版产物，所以拿到的是编译结果里的那一份。
     */
    const std::vector<LayoutTable>* tables = nullptr;

    /**
     * 编译产物里的控件集合（区间树）。
     */
    const ControlSet* controls = nullptr;

    /**
     * 结构索引（控件与表格格）；可能为空。
     */
    const StructureIndex* structure = nullptr;

    /**
     * 控件下标到节点号的映射。
     */
    const std::vector<NodeId>* control_node_ids = nullptr;

    /**
     * 编辑模式（文档 / 表单 / 只读）。
     */
    const EditMode* mode = nullptr;

    /**
     * 一个 Tab 折成几个空格。
     */
    const int* tab_spaces = nullptr;

    /**
     * 被拒编辑的记账（计数 + 最近一次的原因）。
     */
    RejectionSink* rejections = nullptr;
};

/**
 * 命令层：把一次编辑变成一条事务，再把事务交给 EditHost。
 *
 * 一条编辑可能不止一条事务（"选区 + 打字"是一条：删除与插入合并，撤销一次就回到编辑前
 * 的两端；而"段首退格"先是括号规则搬光标、再并段，是两条）。所以这里不是"返回一份计划"
 * 而是"边算边交" —— 后一步的坐标按前一步重建之后的文档算。
 */
class EditCommand {
public:

    /**
     * 删除的方向。左 = 退格，右 = 前删。
     *
     * 一条删除命令的全部方向差异都在这个值上：簇边界、块边、并入哪一段、贴哪一侧的括号、
     *   撤销落点、被拒时的提示文案。分成两个函数写，就是同一套判断抄两遍。
     */
    enum class Direction { Left, Right };

    /**
     * 装上一次编辑的视图：文档、流索引、光标与宿主回调。
     * @param v 视图
     */
    void setView(const EditView& v) { view_ = v; }

    /**
     * 编辑入口：落点是全局流位置，落地前吸附到字素簇边界。
     *
     * 光标路径直接拿光标的流位置进来，按地址写的入口在边界上换一次就不再出现 ——
     *   中途换回地址会让"第几个槽"重新靠猜，猜错的表现是字插到相邻括号的另一侧。
     *
     * @param at 落点（全局流位置）
     * @param cps 要插入的码点
     * @return true = 插进去了
     */
    bool insertCodepointsAtFlow(FlowPos at, const std::vector<uint32_t>& cps);

    /**
     * 在指定流位置插入一段 UTF-8 文本（落点先吸附到簇边界）。
     *
     * 程序化插入只有这一条：坐标就是位置本身，不再经过地址那一步。
     *
     * @param at 落点（全局流位置）
     * @param utf8 要插入的文本
     * @return true = 插进去了
     */
    bool insertTextAtFlow(FlowPos at, const std::string& utf8);

    /**
     * 在光标处插字 / 删字（删除按簇，不是按码点）
     *
     * 含换行的文本折成节点粘贴：那次粘贴会替换选中内容，与不含换行时同一语义。
     *
     * @param utf8 要插入的文本
     * @return true = 插进去了
     */
    bool typeTextUtf8(const std::string& utf8);

    /**
     * 退格：删光标左边一个字簇。段首时退成合并前一段（见 mergeWithPreviousParagraph）。
     *
     * 表单模式只删光标所在控件的内容（见 eraseInControl）：控件与它的括号不参与删除，
     * 光标也不会被带出字段。
     *
     * @return true = 删了
     */
    bool backspace();

    /**
     * 前删：删光标右边一个字簇。段末时退成合并后一段。表单模式的边界同 backspace。
     *
     * @return true = 删了
     */
    bool deleteForward();

    /**
     * 按身份删掉一枚行内原子（图片 / 公式），不等它贴着光标。
     *
     * 用于"图片已被选中"那一路：选中不等于光标搬过去（点图片不改光标），
     *   顺着光标找左邻会删掉无关的正文。
     *
     * @param id 原子的节点 id
     * @return true = 删了
     */
    bool eraseAtom(NodeId id);

    /**
     * 跨段编辑：回车在光标处把这一段拆成两段；段首退格、段末 Delete 分别合并前后段 ——
     * 它们是 backspace() / deleteForward() 的自然延伸，不是另外的编辑命令。
     * @return true = 拆了
     */
    bool splitParagraph();

    /**
     * 把这一段并进前一段：段落标记被删掉，光标落到接缝处。
     *
     * @return true = 并了
     */
    bool mergeWithPreviousParagraph();

    /**
     * 把下一段并进这一段：段落标记被删掉，光标位置不动。
     *
     * @return true = 并了
     */
    bool mergeWithNextParagraph();

    /**
     * 插入一枚制表符原子（NodeKind::Tab）：走粘贴同一条落点、选区替换与重排路径。
     * 光标落在原子之后。文档与表单模式都收（制表位宽度由排版按段落制表位算）。
     * @return true = 插入了
     */
    bool insertTab();

    /**
     * Tab 缩进：在光标处插入一枚制表符（同 insertTab）。
     * Shift+Tab 反缩进：删掉光标前紧邻的制表符原子，否则删最多 tab_spaces 个连续空格。
     * 不做"跳到下一个字段"：Tab 在正文编辑器里表示制表符 / 缩进，换字段用鼠标点。
     * @return true = 插入了制表符
     */
    bool indent();

    /**
     * 反缩进：光标前紧邻制表符原子时删掉它，否则删掉光标前最多 tab_spaces 个连续空格。
     * 前面既不是制表符也不是空格时什么都不做。
     *
     * @return true = 删了
     */
    bool outdent();

    /**
     * 落点判定的流位置入口：内部命令都走它。
     *
     * 地址入口在外层换一次流位置，换完就不再回来 —— 否则判定用的位置与落笔的位置
     * 会各走一遍换算，边界上差一格。
     *
     * @param f 全局流位置
     * @return 允许不允许，不允许时带原因
     */
    doc::EditCheck policyAtFlow(FlowPos f) const;

    /**
     * 删除区间 [from, to) 的判定。跨块删除一律拒（跨段是"合并"，另一条命令）。
     * @param from 区间起点（含）
     * @param to 区间终点（不含）
     * @return 允许不允许，不允许时带原因
     */
    doc::EditCheck policyErase(FlowPos from, FlowPos to) const;

    /**
     * 删除一个控件。keep_content 为真时拆壳留内容（那一段字符变成普通正文），为假时连
     * 内容一起删。
     *
     * 策略走 canDoStructureOp（structureLock 默认锁住）：表单模式默认拒绝、文档模式放行。
     * 删完段数可能变（控件里的段落标记没了或者换了位置），所以走全量重编译。
     *
     * @param index        控件下标（对外一律用下标，节点 id 不外露）
     * @param keep_content 真 = 保留内容，假 = 连内容一起删
     * @param caret_before 删除之前光标在哪（流位置）。撤销恢复的就是它 —— 键盘那一路必须传
     *                     进来：不传（-1）时按"选中整个控件"记，撤销会把控件重新选中，光标
     *                     随之落到它的闭括号之后。
     * @param index 控件下标
     * @param keep_content true = 拆壳留内容
     * @param caret_before 删除前光标在哪（流位置）
     * @return true = 删掉了
     */
    bool removeControl(int index, bool keep_content, FlowPos caret_before = -1);

    /**
     * 光标所在的最内层格。
     *
     * 取法只有一条：段号 → 块↔格索引里的最内层格 → 节点号。不能按"光标流区间落在
     * 哪一格"反推 —— 空格的内容长度是 0，流位置分不出它属于哪一格。
     *
     * @param out 写回这一格
     * @param row 写回它在网格里的原点行（表格结构操作要用）
     * @param col 写回它在网格里的原点列
     * @return true = 光标在表格里
     */
    bool currentTableCell(doc::CellRef* out, int* row, int* col) const;

    /**
     * 提交一批表格改动：模型说改不成、或者算出来一步都没有，都按"被拒"记一次。
     *
     * 两个条件是同一件事的两半 —— 模型层拒绝（合并不成立、删到最后一列）与"结构没变"
     * 都意味着用户按的这一下没落地，界面上不该有任何反应。写成一处是为了让每加一条表格
     * 命令都走同一条判定：分散在六处时，新加的那条很容易只判 half。
     *
     * 选区快照在这里一起钉住：表格命令的光标落点由 caretIntoCell 事后重摆，但撤销要回到
     * "按下去之前"的那个位置，那与表格结构无关，每条命令都一样。
     *
     * @param batch 模型层算出的改动
     * @param dirty_para 起始脏段（各命令的取法不同：插入取当前段，删除取推平后的段）
     * @return true = 提交成功
     */
    bool commitTableBatch(doc::TableSteps&& batch, int dirty_para);

    /**
     * 表格结构命令的收尾：提交一批步骤，再把光标摆回 (row, col) 那一格的首块。
     *
     * 结构一动，先前的流位置就不再指向同一个地方（插了一行在上面，整段都往后挪了），
     * 所以重摆光标按格坐标算，不按流位置搬。坐标越界时夹到最近的一格。
     *
     * @param table 表格节点号
     * @param row 目标行（夹到 [0, 行数)）
     * @param col 目标列（夹到 [0, 列数)）
     * @return true = 光标摆好了
     */
    bool caretIntoCell(NodeId table, int row, int col);

    /**
     * 在光标所在段的后面插一张空表格（表在块级，不能落在段落内部）。
     *
     * 只在文档模式放行：插入结构是设计动作，表单模式在填值、只读模式不许改，两者都不该
     * 长出新的表。光标落进第一格，落点之后接着打字就是填第一格。
     *
     * @param rows 行数
     * @param cols 每行的格数
     * @param header true = 首行是标题行（跨页时重复）
     * @return true = 插进去了
     */
    bool insertTable(int rows, int cols, bool header);

    /**
     * 在光标所在格的上方或下方插一行。新行照参照行的横向跨度序列造。
     *
     * 行号取光标所在那一格的行号：光标停在表外时整条命令被拒（没有"当前行"这回事）。
     * 只在文档模式放行（改表结构是设计动作）。
     *
     * @param below true = 插在下面
     * @return true = 插进去了
     */
    bool insertTableRow(bool below);

    /**
     * 删掉光标所在的那一行。取代表格只剩一行时拒绝；行里有纵向合并时拒绝
     * （那些格子的内容会随行消失，覆盖的下面几行会少一格）。
     *
     * @return true = 删掉了
     */
    bool removeTableRow();

    /**
     * 在光标所在格的左边或右边插一列。
     *
     * @param right true = 插在右边
     * @return true = 插进去了
     */
    bool insertTableColumn(bool right);

    /**
     * 删掉光标所在的那一列。取代表格只剩一列时拒绝。
     *
     * @return true = 删掉了
     */
    bool removeTableColumn();

    /**
     * 把整格选区合并成一格。
     *
     * 要求选中的格子正好铺满一个矩形，且除左上角那一格以外都是空的 —— 合并会删掉它们，
     * 有内容就是丢数据。没有整格选区时拒绝（"合并"这个动作的主语是那一片格子）。
     *
     * @return true = 合并了
     */
    bool mergeTableCells();

    /**
     * 把光标所在的那一格拆回它覆盖的每一个格位。
     *
     * @return true = 拆开了（这一格本来就没有合并时拒绝）
     */
    bool splitTableCell();

    /**
     * 删掉光标所在的那一整张表（不只是清空格子里的字）。
     *
     * 光标不在表里时拒绝。表是文档唯一的内容时同样拒绝：删完文档一个块都不剩，
     *   光标没有能停的地方 —— 那种文档本来就是坏的，不该由一条删除命令把它变得更坏。
     *
     * @return true = 删掉了
     */
    bool removeTableAtCaret();

    /**
     * 光标所在段属于哪一张表（嵌套时取最内层那张）。
     *
     * @param para 段号
     * @return 表的节点 id；不在任何表里时是 kInvalidNodeId
     */
    NodeId tableAtPara(int para) const;

    /**
     * 改光标所在格的记录（目前是垂直对齐）。幂等：记录没变时返回真但不产生步骤。
     *
     * @param patch 要改的项
     * @return true = 改成了
     */
    bool setCellSpec(const CellPatch& patch);

    /**
     * 改光标所在行的记录（标题行、跨页断行、行前分页、行高）。
     *
     * @param patch 要改的项
     * @return true = 改成了
     */
    bool setRowSpec(const RowPatch& patch);

    /**
     * 改光标所在表格的记录（宽度、水平位置）。
     *
     * @param patch 要改的项
     * @return true = 改成了
     */
    bool setTableSpec(const TablePatch& patch);

    /**
     * 改第一节的水印（整份记录一起换）。幂等：记录没变时返回真但不产生步骤。
     *
     * 只改第一节：水印按节生效是 Word 的口径，而引擎现在只有一套页度量，
     * 多节水印要等按节排版，不做半截。
     *
     * @param w 新的水印记录
     * @return true = 改成了（或本来就是这个值）
     */
    bool setWatermark(const WatermarkSpec& w);

    /**
     * 改第一节的一组页眉或页脚：整份内容片段一起换，距离一起给。
     *
     * 文本按纯文本折行（换行分段），走的是与粘贴纯文本同一份 nodesFromPlainText ——
     * 两个入口对同一段文字必须产出同一个节点序列。空串表示这一组不要了。
     *
     * 只改第一节：引擎只画第一节的页眉页脚（与页度量、水印同一档），其余节必须继承。
     *
     * @param variant 首页 / 奇数页 / 偶数页
     * @param footer 改页脚（false = 页眉）
     * @param text 新内容（UTF-8，可含换行）
     * @param distance 距页边界距离（页眉距上边、页脚距下边）
     * @param create_empty 空文本时确保这一组存在（建一个空段落），而不是清空它
     * @return true = 改成了（或本来就是这个值）
     */
    bool setHeaderFooter(HfVariant variant, bool footer, const std::string& text,
                         const Length& distance, bool create_empty = false);

    /**
     * 改第一节的纸张与四边页边距。
     *
     * 为什么只改第一节：引擎现在只有一套页度量（多节不同纸张在 doc::checkSupportedLayout
     * 里显式拒绝），整篇共用一张纸；写进文档是为了"保存之后再打开还是这张纸"。
     *
     * @param paper 纸张（方向与宽高）
     * @param margins 四边页边距
     * @return true = 改成了（或本来就是这个值）
     */
    bool setSectionPaper(const Paper& paper, const SectionMargins& margins);

    /**
     * 改第一节的页码格式、起始页码与重新编号开关。
     *
     * 只改第一节：引擎沿用"只认第一节记录"的口径（页度量、水印、页眉页脚同一档）。
     * 起始页码要在 1..9999 之间；值没变时不产生步骤。
     *
     * @param numbering 新的页码设置
     * @return true = 采用（幂等时也成立）；非法值或模式不对返回 false
     */
    bool setPageNumbering(const PageNumbering& numbering);

    /**
     * 把一张表的全部列宽钉成显式值（拖拽列边界之后落地）。宽度 <= 0 的那一列保持 Auto。
     *
     * 收整份而不是"改第几列"：拖一条列边界改的是相邻两列（一增一减），而表格的列宽
     * 可能还是自动平分的 —— 落成显式值时要连带把每一列的实际宽度一起写下来。
     *
     * @param handle 表格身份（编译层给的 handle，等于表格节点 id）
     * @param widths 每列宽度（磅），按网格列序
     * @return true = 改成了（幂等时也成立）
     */
    bool setTableGridCols(uint64_t handle, const std::vector<float>& widths);

    /**
     * 改一行的高度（拖拽行边界之后落地）。h_pt <= 0 表示回到"按内容"。
     *
     * 落成"不小于"而不是"固定"：拖高了之后格里的字多了仍然要能长，这是 Word 的行为。
     *
     * @param handle 表格身份
     * @param row 逻辑行号
     * @param h_pt 新高度（磅）；<= 0 = 按内容
     * @return true = 改成了（幂等时也成立）
     */
    bool setTableRowHeight(uint64_t handle, int row, float h_pt);

    /**
     * 把 [lo, hi) 的内容搬到 dest：删除与插入合成一批步骤，撤销只有一步。
     *
     * nodes 是这一段的内容（调用方已经从树上取好）；含块级元素时拒绝。
     *
     * @param lo 源区间起点（全局流位置）
     * @param hi 源区间终点（不含）
     * @param dest 目标位置（全局流位置，删除之前的口径）
     * @param nodes 这一段的内容
     * @return true = 搬了（被拒时才是 false）
     */
    bool moveRange(FlowPos lo, FlowPos hi, FlowPos dest, const std::vector<NodeSpec>& nodes);

    /**
     * 把一张图片搬到 dest（删除 + 插入一批步骤）。
     *
     * @param id 图片节点
     * @param spec 图片记录（搬过去的是同一份记录）
     * @param dest 目标位置（全局流位置，删除之前的口径）
     * @return true = 搬了
     */
    bool moveImage(NodeId id, const ImageSpec& spec, FlowPos dest);

    /**
     * 换一张图的整份记录（版式与环绕）。
     *
     * @param id 图片节点
     * @param spec 新记录
     * @return true = 改了（幂等时也成立）
     */
    bool setImageSpec(NodeId id, const ImageSpec& spec);

    /**
     * 在光标处插一个内容控件（表单字段）。label 是控件里的初始内容，也是它的"值"。
     *
     * 控件是行内容器：它不切断段落，落在光标处就是落在光标处。光标摆到控件内容末尾，
     * 接着打字就填进这个字段。只在文档模式放行（理由同 insertTable）。
     *
     * @param spec 控件记录（种类、业务编码、只读与必填）
     * @param label 控件内容
     * @return true = 插进去了
     */
    bool insertControl(const ControlSpec& spec, const std::string& label);

    /**
     * 改一个控件的值，并按类型重建它的显示内容（选择类的图形、下拉的标签、日期的格式）。
     *
     * 值与内容是同一件事的两面：值在记录上，内容是它的投影。两者只在这一次写入里一起变，
     * 于是不存在"值改了、画面还是旧的"。文本类控件的值就是内容，改值请走内容编辑。
     *
     * @param index 控件下标（文档顺序）
     * @param value 新值
     * @return true = 改了（幂等时也成立，但不产生步骤）
     */
    bool setControlValue(int index, const ControlValue& value);

    /**
     * 改一个控件的定义（选项表、标签、互斥组、自由输入开关、日期格式与单位、业务编码）。
     *
     * 只改 patch 里给出的那几项：没给的不动 —— "改成空"与"不改"是两件事。改完按新定义重建
     * 内容，并把指向已删选项的值一起清掉（一次提交，撤销一步回到改之前）。
     *
     * @param index 控件下标（文档顺序）
     * @param patch 要改的项
     * @return true = 改了（幂等时也成立，但不产生步骤）
     */
    bool setControlSpec(int index, const ControlPatch& patch);

    /**
     * 切换一个控件的第 option 个选项（单控件传 -1，表示它自己那一个选项）。
     *
     * 互斥规则在这里落：单选组只能有一个选中；单控件按 group 互斥时，把同组里原本选中的
     * 那个一并取消。整批一次提交，撤销一下回到切换之前。
     *
     * @param index 控件下标（文档顺序）
     * @param option 选项下标；单控件传 -1
     * @return true = 改了
     */
    bool toggleControl(int index, int option);

    /**
     * 在光标处插一张图片（行内原子）。光标摆到图片之后。
     *
     * 图片是行内叶子：它不切断段落，与文字同流，所以断行、跨页、撤销与增量排版全部
     * 走现成那条路。只在文档模式放行（插图是设计动作）。
     *
     * @param spec 图片记录（资源 id、原始像素尺寸与显示尺寸）
     * @return true = 插进去了
     */
    bool insertImage(const ImageSpec& spec);

    /**
     * 改一张图片的显示尺寸（磅），落成绝对长度。
     *
     * 幂等：目标尺寸与当前尺寸在 0.01 磅以内相同时返回 true 但不产生步骤 ——
     * 拖拽过程中每移动一像素都提交一次的话，撤销栈会被一步一像素填满。
     *
     * @param id 图片节点
     * @param size 新宽高（磅，都必须为正）
     * @param continue_run 拖拽的后续每一帧传 true（并进上一步撤销）；第一帧传 false
     * @return true = 改成了（或者本来就是这个尺寸）
     */
    bool resizeImage(NodeId id, Size size, bool continue_run);

    /**
     * 改控件的一个运行时属性。幂等：值没变就不提交 —— 撤销栈里多一条什么都没做的记录
     * 只会让人困惑。
     *
     * 返回值分四档是因为调用方要据此决定"要不要重排"：值没变时状态与呈现一个字都没动，
     * 跟着白跑一次重排重绘没有意义；而 hidden 改的是呈现态的流结构（整棵摘除），影响面
     * 不可定位，整篇排版都得作废。
     */
    enum class PropResult {
        Failed,     // 没改成（不是控件、读不出旧值、提交失败）
        Unchanged,  // 幂等：值本来就等于要设的值
        Changed,    // 改了，段结构没变
        Structural  // 改了，而且改的是呈现态的流结构
    };

    /**
     *
     * @param index 控件下标
     * @param prop 要改的运行时属性
     * @param value 新值
     * @return 四档结果（见 PropResult）
     */
    PropResult setControlProp(int index, ControlProp prop, bool value);

    /**
     * 对选区应用一份字符格式补丁（粗体、斜体、下划线、字体、字号、字色）。
     *
     * 只改"补丁里设置了的字段"，没设置的保持原样 —— 这是与样式层三态继承同一套语义：
     *   工具栏按下"加粗"时只该动 bold，不该连带把字号写死成当前值。
     * 幂等：整段格式本来就等于目标值时返回 false，不往撤销栈里塞空记录。
     * 空选区返回 false：落点之后要打的新字沿用哪份格式，是另一件事（见 marksAtFlow）。
     *
     * @param patch 只含要改的字段
     * @return true = 至少有一个文本节点的标记变了
     */
    bool applyCharFormat(const CharFormat& patch);

    /**
     * 对选区覆盖的段落应用一份段落格式补丁（字体、字号、行距、段后距、分页）。
     *
     * 段落与选区的相交判定：选区从段中某处到另一段段首时，后一段不算被覆盖 ——
     *   那正是"选中到行首"与"选中到上一行末"的区别。
     * @param patch 只含要改的字段
     * @return true = 至少有一枚段落标记变了
     */
    bool applyParaFormat(const ParaFormatPatch& patch);

    /**
     * 光标所在位置的字符标记（工具栏回显用）。
     *
     * 返回的是"节点上写了什么"，不含样式层与段落默认值 —— 界面只需要知道
     *   "这一处有没有显式加粗"，而"看起来是不是粗的"由排版结果回答。
     * 空选区报"接着敲字会用的那一份"（与 marksAtFlow 同一个函数，回显与行为不可能分叉）；
     *   有选区报选区覆盖的全部文本节点的共同标记，字段不一致的算缺席。
     * @return 标记；落点周围没有任何文本节点时为空标记
     */
    CharFormat charFormatAtCaret() const;

    /**
     * 光标所在段落的格式覆盖（工具栏回显用）。
     * @return 段落补丁；光标不在任何段落里时为空补丁
     */
    ParaFormatPatch paraFormatAtCaret() const;

    /**
     * 粘贴一段片段：选区先删掉，再按流顺序把每个节点插到落点上。
     *
     * 与打字同一个口径 —— 用户按的是一下，撤销也该是一下：删除与插入合成一次提交。
     * 片段里的块级元素（表格）进不了段落内部，所以它前面后面各补一枚段落标记，
     * 让它自成段；本来就落在段首 / 段尾时不补，避免多出空段落。
     *
     * 一个节点一条 InsertNode 步骤（而不是一棵大树一条）：片段里可能既有文字又有表格，
     * 它们本来就按流顺序排列，"第几项插到哪个位置"由前一项的跨度累加决定，不需要一棵假根。
     *
     * @param nodes 片段内容（按流顺序）
     * @return true = 粘上了
     */
    bool pasteNodes(const std::vector<NodeSpec>& nodes);

    /**
     * 把若干互不相交的区间一并替换成同一段文本（查找替换的批量落地）。
     *
     * 区间按流位置升序传入；内部从右往左落步，所以右侧的增删不会移动左侧坐标。每段先过
     *   删除策略：被拒的跳过，不影响其余区间。替换文本用 nodesFromPlainText 折行，字符格式
     *   取命中起点的 run 格式，新段落标记继承原段落标记的格式与样式。
     *
     * @param ranges 命中区间（当前流内的流位置，升序）
     * @param utf8 替换文本（可含换行；空串 = 只删）
     * @param merge 与上一次提交的关系（全部替换跨流时后续流用 Continue 并成一步撤销）
     * @return 真正替换的区间个数；0 = 一段都没动
     */
    int replaceRanges(const std::vector<Range>& ranges, const std::string& utf8,
                      doc::MergeRun merge = doc::MergeRun::None);

    /**
     * 删掉当前选区。没有选区时返回 false —— 按下的那一下没有可做的动作。
     * @return true = 删掉了
     */
    bool deleteSelection();

    /**
     * 给选区设超链接；光标无选区时可在落点插入一段带链接的文字，或在已有链接上改目标。
     *
     * 选区非空时只改选区内文字节点的链接标记（段落标记不挂链接，链接因此不跨段）。
     *   有 text 时用 text 替换选区（无选区则在光标处插入 text）并带链接。光标无选区且
     *   text 为空时改光标所在整段链接的目标。只在文档模式放行。
     *
     * @param target 链接目标（非空；# 开头为文档内锚点）
     * @param text 可选的链接文字；空串表示沿用原有文字
     * @return true = 改了（幂等时也算已经成立）
     */
    bool setLink(const std::string& target, const std::string& text);

    /**
     * 取消选区或光标所在链接的链接标记；选区为空时作用于光标所在整段链接。
     * @return true = 至少一段链接被清掉了
     */
    bool removeLink();

    /**
     * 在选区起点（或光标处）插入一个命名书签（零宽原子），光标落到书签之后。
     *
     * 书签只在正文里管理：当前不在正文流时拒绝。名字空或重名时拒绝。
     * @param name 书签名字
     * @return true = 插进去了
     */
    bool insertBookmark(const std::string& name);

    /**
     * 按名字删掉正文里的书签节点；光标与选区按流位置一起前移一位。
     * @param name 书签名字
     * @return true = 删掉了
     */
    bool removeBookmark(const std::string& name);

    /**
     * 在当前流的选区起点插入一枚域原子（只允许页眉页脚、文档模式）。
     *
     * 域在流里占一位、不贡献段内码点，光标落到它后面；属性域要求非空名字。
     * @param kind 域种类
     * @param name 属性名（只对文档属性域有意义）
     * @return true = 插进去了
     */
    bool insertField(FieldKind kind, const std::string& name);

private:

    /**
     * 表格里第一格内容的流偏移：表的起始边界一位、行的起始边界一位、格的起始边界一位。
     * 空表的每格只有一枚段落标记，结构是固定的，所以这个偏移可以当场算出来。
     */
    static constexpr FlowPos kFirstTableCellOffset = 3;

    /**
     * 在流位置 at 插入一串节点，可选地带一组"先删掉的选区"步骤。
     *
     * 一个节点一条 InsertNode 步骤（而不是一棵大树一条）：片段里可能既有文字又有表格，
     * 它们本来就按流顺序排列，"第几项插到哪个位置"由前一项的跨度累加决定，不需要一棵假根。
     * 块级元素（表格）进不了段落内部，前后缺段落标记时各补一枚，让它自成段；本来就落在
     * 段首 / 段尾时不补，避免多出空段落。
     *
     * @param at 插入起点的流位置
     * @param erase 先执行的删除步骤，可为空
     * @param before erase 删除的修改前区间，erase 为空时忽略
     * @param nodes 节点序列，非空
     * @return true = 提交成功
     */
    bool insertNodesAtFlow(FlowPos at, const std::vector<Step>& erase, const Range& before,
                           const std::vector<NodeSpec>& nodes);

    /**
     * 第 para 段结束之后的节点级位置 —— 表格能落脚的地方（块与块之间）。
     *
     * 有结束标记时取标记的下一个槽位；末尾那段还没被分段时它没有标记，落点是它所属容器的
     * 末尾（那种段只可能是文档最后一块）。
     *
     * @param para 段号
     * @param out 写回位置
     * @return true = 位置可定
     */
    bool posAfterParagraph(int para, Pos* out) const;

    /**
     * 在流位置 at 插一棵子树，并把光标摆到 focus。
     *
     * at 必须是块边界：表格这类块级元素落进段落内部，编译与流索引对"段"的假设当场不成立。
     * 调用方负责把 at 算对（见 posAfterParagraph）。
     *
     * @param at 插入位置（流位置）
     * @param spec 子树
     * @param focus 插完之后光标落在哪（流位置）
     * @param merge 与上一次提交的关系（一次操作里的第二段用 Continue）
     * @return true = 插进去了
     */
    bool commitInsert(FlowPos at, const NodeSpec& spec, FlowPos focus,
                      doc::MergeRun merge = doc::MergeRun::None);

    /**
     * 按落点所在控件的字符过滤规则筛一遍（数值控件只收数字）。
     *
     * 只筛"打进来的字"：程序化设值与粘贴不走这里 —— 它们是"整段值"，该按值校验拒绝，
     * 而不是一个字一个字地丢掉。
     *
     * @param at_flow 落点（流位置）
     * @param cps 想打进去的码点
     * @param out 写回收下的码点
     * @return true = 至少留下一个码点
     */
    bool filterTypedText(FlowPos at_flow, const std::vector<uint32_t>& cps,
                         std::vector<uint32_t>* out) const;

    /**
     * 把控件的内容换成一段纯文本：没有就插入、空就删掉、有就改写。
     *
     * 只处理"一段纯文本"这一种形状（生成的控件内容都是它）。内容里已经有别的元素时
     * 返回 false —— 猜一个形状重写会毁掉作者放进去的东西。
     *
     * @param id 控件节点
     * @param text 新的显示内容（UTF-8）
     * @param steps 追加步骤
     * @return true = 步骤齐了（内容本来就一样时什么也不追加）
     */
    bool buildContentReplace(NodeId id, const std::string& text, std::vector<Step>* steps) const;

    /**
     * 位置解析器（光标与选区的真源）：命令算落点、摆光标、查簇边界都经过它。
     * 名字不叫 caret 是因为光标读数也叫 caret（pos().caret()），两者同名会打架。
     */
    CaretResolver& pos() const { return *view_.caret; }

    /**
     * 当前修订（视图里的那一份，只读）。
     */
    const doc::Doc& doc() const { return *view_.doc; }

    /**
     * 全量块流（含被显示名单藏起来的括号）。文本与样式从它读；要按对象数算流位置
     * 的也读它 —— 隐藏的括号同样占流位置，筛过的表数出来的下标是错的。
     */
    const std::vector<BlockSpec>& blocks() const { return view_.stream->full(); }

    /**
     * 每块的派生量，按块序排列（起点、长度与来源身份在同一条记录上）。
     */
    const std::vector<BlockEntry>& blockEntries() const { return view_.stream->entries(); }

    /**
     * 控件集合（区间树）。
     */
    const ControlSet& controls() const { return *view_.controls; }

    /**
     * 控件下标到节点号的映射。
     */
    const std::vector<NodeId>& controlNodeIds() const { return *view_.control_node_ids; }

    /**
     * 一个控件的三份视图：运行时记录、节点、定义。
     *
     * 三者可能不同步：记录来自上一次导出，节点与定义读的是当前修订。run 非空只表示控件表
     * 里有这一项。
     */
    struct ControlRef {
        /**
         * 控件表里的记录（流区间与只读态）。
         */
        const Control* run = nullptr;

        /**
         * 文档里的控件节点。
         */
        const doc::Node* node = nullptr;

        /**
         * 节点上的定义。
         */
        const ControlSpec* spec = nullptr;

        /**
         * 控件表里有这一项。
         * @returns true = run 非空
         */
        explicit operator bool() const { return run != nullptr; }
    };

    /**
     * 取第 index 个控件的三份视图。
     *
     * 下标按控件表自身的长度判，不按节点号表的长度判 —— 两个容器不保证同长，用错一个就是
     * 越界取记录，而 vector::at 在 -fno-exceptions 下直接终止进程。
     *
     * @param index 控件下标（与 controls() 的下标一致）
     * @return 三份视图；下标越界时全部为空
     */
    ControlRef controlRef(int index) const;

    /**
     * 控件区间索引；没建结构索引时为空。
     *
     * 它就是结构索引里控件那一张表，不另存指针 —— 否则同一份表会有两个地址，漏更新一处
     * 就出现控件索引是新表、格索引是旧表。
     * @returns 索引指针，可为 nullptr
     */
    const ControlIndex* controlIndex() const;

    /**
     * 编辑模式（决定策略走哪一档）。
     */
    EditMode mode() const { return *view_.mode; }

    /**
     * 一个 Tab 折成几个空格。
     */
    int tabSpaces() const { return *view_.tab_spaces; }

    /**
     * 视图里有没有流索引（没持树时没有）。
     *
     * @return true = 有流索引
     */
    bool hasFlow() const { return view_.flow != nullptr && view_.flow->has_value(); }

    /**
     * 流索引（hasFlow 为真时才可用）。
     */
    const doc::FlowIndex& flowIndex() const { return **view_.flow; }

    /**
     * 记一笔"这一下被策略拒了"，并留下为什么。
     *
     * 拒的原因不记的话，宿主只拿到一个累计数 —— 在只读字段上敲字、在表单模式里按退格，
     *   界面上什么都不会发生，用户无从知道是被拒了还是卡了。
     * @param reason 拒绝类别
     * @param detail 策略层给的原话（可空）
     */
    void noteBlocked(doc::BlockReason reason, std::string detail = std::string()) const {
        if (view_.rejections == nullptr) return;
        Rejection& r = view_.rejections->last;
        r.reason = reason;
        r.detail = std::move(detail);
        const bool flow_ok = hasFlow();
        r.at = flow_ok ? pos().caret() : 0;
        const std::optional<ControlSpanHit> hit = flow_ok ? innermostControl(r.at) : std::nullopt;
        r.control = hit.has_value() ? hit->control : -1;
        r.seq = ++view_.rejections->count;
    }

    /**
     * 记一笔被策略回执拒掉的编辑（原话直接用回执里那句）。
     * @param check 策略回执（allowed 为假才该调）
     */
    void noteBlocked(const doc::EditCheck& check) const { noteBlocked(check.code, check.reason); }

    /**
     * 记一笔"模式不允许"。只读与表单分成两类：宿主给用户的提示不一样。
     */
    void noteModeBlocked() const {
        noteBlocked(mode() == EditMode::ReadOnly ? doc::BlockReason::ReadOnly
                                                 : doc::BlockReason::FormMode);
    }

    /**
     * 把一批步骤交出去 —— 落地与重建产物是持有者的事。
     *
     * 选区快照随步骤一起给出：修订只记内容、不记光标，而撤销要回到"按下去之前"的那个位置。
     */
    bool commit(std::vector<Step> steps, int dirty_para) const {
        return commit(std::move(steps), dirty_para, doc::MergeRun::None);
    }

    /**
     * 把一批步骤交出去，并声明"它与上一次提交是同一次连贯操作的一部分"。
     *
     * 拖拽改尺寸是唯一用到它的一路：每移动一像素提交一次，撤销栈里就不该多一条。
     * 合并的判据在会话层（上一次提交也带这个标记），所以它不依赖时间窗，也不看内容。
     * @param steps 这一批步骤
     * @param dirty_para 起始脏段
     * @param merge 与上一次提交的关系
     * @return true = 改成了
     */
    bool commit(std::vector<Step> steps, int dirty_para, doc::MergeRun merge) const {
        return view_.host != nullptr &&
               view_.host->commitSteps(std::move(steps), dirty_para, pending_before_,
                                       pending_after_, merge, view_.story);
    }

    /**
     * 光标紧邻的那一枚原子整枚删掉（退格看左边那一格、前删看右边那一格）。
     *
     * 原子没有可寻址的内部：它只占一个流位置，"删掉这一侧的那一个东西"落到它身上就是整枚
     * 移除。与括号那四条规则同一个语义，所以两者可以挨着排 —— 而且它们不会同时成立：
     * 光标紧邻一枚原子时，它就没有贴在任何一枚括号上。
     *
     * 判定走 canEditRange 而不是 canDoStructureOp：原子是内容，与一个字符同类，表单模式里
     * 该按"这一格在不在可编辑集合内"判，而不是按结构锁判。
     *
     * @param cur 光标流位置
     * @param dir 方向（见 Direction）
     * @return 真 = 已经删掉（整个按键做完了）；假 = 这一侧不是原子，调用方照原路走
     */
    bool eraseAtomBeside(FlowPos cur, Direction dir);

    /**
     * 这个控件在编辑上是不是"一整块"：内容不是作者打的字，而是值投影出来的
     * （四种选择控件、下拉、日期）。删掉一半就再也重建不回来。
     * 判的是值形态（值不在内容里），不是类型名 —— 类型名与"内容可不可编辑"是两件事。
     * @param index 控件下标
     * @return true = 整块
     */
    bool controlIsWholeUnit(int index) const;

    /**
     * 贴着屏障控件的退格 / 前删：删掉整块，不进去删字。
     *
     * 排在括号那四条规则之前：那四条里有"光标进到内容末尾再删左边那一项"，
     * 对屏障控件就是"进去删字"，正是要避免的那件事。
     * @param cur 光标流位置
     * @param dir 方向（见 Direction）
     * @return true = 这一下已经处理掉（删了，或者被策略拒了但不该落回删字那条路）
     */
    bool eraseWholeUnitBeside(FlowPos cur, Direction dir);

    /**
     * 整块删除之前的"先清值"：下拉与日期有值时清成未填，返回真表示这一下用掉了。
     *
     * 只有这两类的值是投影（值在记录上、内容由它生成），清掉不会留下半截内容；
     *   文本与选择类不走这里 —— 它们的内容是作者打的字或记号标签。
     * @param index 控件下标
     * @return true = 清掉了（调用方不该再删控件）
     */
    bool clearUnitValue(int index);

    /**
     * 区间正好等于单独一块屏障控件的整块时，返回那个控件的下标。
     *
     * 只认"完全相等"：区间比一块更大时，剩下的部分照常按内容删 —— 扩到某一块的边界
     * 不等于要把邻近的控件一起删掉。
     * @param from 区间起点
     * @param to 区间终点
     * @return 控件下标；不是恰好等于某一块时为 -1
     */
    int soleWholeUnitIn(FlowPos from, FlowPos to) const;

    /**
     * 把删除区间向外扩到整块屏障控件的边界：只盖住一部分时扩成整块。
     * @param from 区间起点（就地改）
     * @param to 区间终点（就地改）
     */
    void expandWholeUnits(FlowPos* from, FlowPos* to) const;

    /**
     * 控件边界上的一次删除落到哪一类（四条规则见 bracketErase 的实现处）。
     */
    enum class BracketHit {
        None,           // 不贴任何括号：调用方走普通删除
        MoveOnly,       // 只搬光标，不删东西
        MoveThenErase,  // 光标搬到 at，调用方接着删那个方向上的一个字符
        Handled         // 整个按键已经做完（删掉了控件本身）
    };

    /**
     * 选区被编辑入口"吃掉"时折算出来的一份删除计划（见 planEraseSelection）。
     */
    struct SelectionErase {
        /**
         * 折算出来的删除步骤（未提交）。
         */
        std::vector<Step> steps;

        /**
         * 删除之前的选区，撤销要回到它。
         */
        Range before{};

        /**
         * 删除区间起点的流位置，删完光标落这里。
         */
        FlowPos at = 0;

        /**
         * 策略拒绝了删除动作（调用方中止整条编辑）。
         */
        bool blocked = false;

        /**
         * 这一层已经提交完了（整块删掉了一个屏障控件），调用方不要再走后面的路。
         */
        bool handled = false;
    };

    /**
     * 表单模式的退格 / 前删：只在光标所在控件的内容里动，一格也不越过控件边界。
     *
     * 与文档模式那套括号规则的分工是模式级的：文档模式要能删空字段、能按括号一层层进出，
     * 填表时这两件事都是事故（删掉控件、把光标带出字段）。
     *
     * @param dir 方向（见 Direction）
     * @return true = 删了
     */
    bool eraseInControl(Direction dir);

    /**
     * 删除的一般形式：退格与前删只差一个方向。
     *
     * 方向相关的六件事都从 dir 推出来：簇边界、块边判据、并入哪一段、贴哪一侧的括号、
     *   撤销落点、被拒时的提示。分成两个函数写时，这六件事各自要抄一遍，而抄漏一处
     *   的症状是"退格对、前删错"这种只在一侧出现的行为差。
     *
     * @param dir 方向
     * @return true = 删了（或者光标被括号规则搬过，也算变了）
     */
    bool erase(Direction dir);

    /**
     * 表单模式：删除区间 [from, to) 必须落在光标所在的那个控件里。
     *
     * @param from 区间起点（含）
     * @param to   区间终点（不含）
     * @return true = 区间在光标所在控件的内容里
     */
    bool eraseInsideCaretControl(FlowPos from, FlowPos to) const;

    /**
     * 选区是不是整个落在同一个控件的内容里（表单模式的选区删除判据）。
     *
     * @param from 区间起点（含）
     * @param to   区间终点（不含）
     * @return true = 区间没有碰到任何一枚控件括号
     */
    bool rangeWithinOneControl(FlowPos from, FlowPos to) const;

    /**
     * 控件的流区间。不在流里（隐藏、摘除）返回 false。
     * @param index 控件下标
     * @returns 括号区间（含两枚括号）；空 = 这个控件不在索引里
     */
    std::optional<FlowSpan> controlFlowSpan(int index) const;

    /**
     * 某个流位置的最内层控件；有索引走索引，没有就退回线性扫描。
     * @param f 流位置
     * @returns 命中的控件与内容区间；空 = 不在控件内容里
     */
    std::optional<ControlSpanHit> innermostControl(FlowPos f) const;

    /**
     * 控件内部除了自己那两枚括号什么都没有。只有它为真才允许一次按键删掉整个控件 ——
     * 有内容时按键删的永远是内容里的一项，控件本身得等它被删空。
     */
    bool controlIsEmpty(int index) const;

    /**
     * 流区间终点正好是 p 的控件（= 它的闭括号占 p-1 那一格）；没有返回 -1。
     * 括号各占一格且互不相同，所以这个匹配唯一，不需要挑"最内层"。
     */
    int controlEndingAt(FlowPos p) const;

    /**
     * 流区间起点正好是 p 的控件（= 它的开括号占 p 那一格）；没有返回 -1。
     */
    int controlStartingAt(FlowPos p) const;

    /**
     * 光标贴着控件括号时的四种情形，两个方向共用一份骨架。只用于文档模式。
     *
     * 退格：内容末尾之后 ⇒ 进控件删左边那一项；内容起点 ⇒ 退到开括号左面，一个字不删。
     * 前删：内容起点之前 ⇒ 进控件删右边那一项；内容末尾 ⇒ 跳出控件接着删右边那一项。
     * 空控件两条路都整枚删掉；有内容的就按同一套规则再往里进一层 —— 嵌套不是特例。
     *
     * 退格停在内容起点只退出不删（左面就是开括号），前删停在内容末尾跳出去还要接着删
     * （右面还有字）：这处不对称是两种按键该有的手感，不是抄漏。
     *
     * @param dir 方向
     * @param at 写回：光标该先落到哪一格（Handled 时不动）
     * @return 这一次按键落在哪一类
     */
    BracketHit bracketErase(Direction dir, FlowPos* at);

    /**
     * 光标贴着一枚空控件的边界：整枚删掉。结构锁挡住删除时退到它的开括号左面 ——
     * 至少让光标退出控件，别把这一下吞在里面。
     *
     * 只在控件的两枚括号之间什么都没有时调用：有内容时按键删的永远是内容里的一项，
     * 控件本身要等它被删空。
     *
     * @param index 控件下标
     * @param cur 按键之前的光标位置（撤销恢复的落点）
     * @param at 写回：删不掉时该退到哪一格
     * @return Handled = 删掉了；MoveOnly = 没删，光标该退；None = 取不到区间
     */
    BracketHit dismissControl(int index, FlowPos cur, FlowPos* at);

    /**
     * 合并的一般形式：把 head + 1 段并进 head 段。三种入口（段首退格 / 段末 Delete /
     * 显式调用）只是"从哪一端触发"不同，落到文档上的操作是同一个。
     */
    bool mergeParagraphInto(int head);

    /**
     * 树上的一段删除：把 [from, to) 这段（两端都已吸附到簇边界）删掉。
     *
     * 退格、前删、反缩进三个入口只是算区间的方式不同，落到文档上的操作是同一个 ——
     * 一条 makeDeleteTextSteps + 一次事务提交。策略判定留在调用方：被拒时要报的是
     * "用户按的那一下没生效"，与"这一步做不成"不是一回事。
     *
     * caret_at_end 说的是"删除之前光标在这段文本的哪一端"，撤销要靠它把光标放回原处：
     * 退格与反缩进的光标在右端（删完留下的字在光标左边），前删在左端。记成左端的话，
     * 退格一次再撤销，光标会落到被恢复那个字的前面 —— 而它删除前明明在后面。
     */
    bool eraseOnTree(FlowPos from, FlowPos to, bool caret_at_end = false);

    /**
     * 流区间 [from, to) 上的删除步骤（不提交）：区间覆盖到的文本按文本节点切
     * （makeDeleteTextSteps），整覆盖到的段落标记各发一步 RemoveParaMark。
     *
     * 控件在这里一次判清：整块覆盖的摘掉节点，只压住一部分的留下伸进区间的那几枚边界
     * （边界删掉一半再拼不回来），正文照删。任何按区间删的调用方都走这一条，于是
     * "跨着表格与控件选一段"与"跨着控件选一段"是同一套规则。
     *
     * 两条构造混在一起从后往前发 —— 每步的坐标是它自己应用那一刻的坐标，而"删右边不会
     * 移动左边"正是从后往前的全部理由。分两批发（先文本后标记，或反过来）会让后一批的
     * 坐标过期。步骤覆盖的位置加上留下的边界对不上区间长时返回空：宁可整条编辑被拒，
     * 也不要删掉半截区间。
     */
    std::vector<Step> eraseFlowSteps(FlowPos from, FlowPos to) const;

    /**
     * 整格选区的删除步骤：选区覆盖到的每一格各删一次内容，合并成一批。
     *
     * 与 eraseFlowSteps 的差别是"不跨格边界" —— 格的结束标记（表格结构的一部分）不在
     * 任何一格的内容区间里，于是不会被删掉；按整条区间删则必然把它卷进去，安全阀过不去，
     * 整条编辑被拒（症状：选中几格，按 Del 没反应）。
     */
    std::vector<Step> eraseCellContents(FlowPos from, FlowPos to) const;

    /**
     * 被选区整张覆盖的表，整张删掉（连同表外那些纯文本段一起），不覆盖的表一张都不动。
     *
     * 为什么需要这条路：表格是块级容器，它的结构位（格尾、行尾）不在任何一条可删区间里，
     *   所以按流区间删到一张表，覆盖长度永远对不上安全阀，整条编辑被拒 —— 症状就是
     *   全选之后按 Del 什么也不发生。规则与"表格边界上退格 = 删整张表"同一条：要么整张
     *   删，要么不碰。
     *
     * "覆盖"要求选区把它整个跨过去（起在表首之前或终在表尾之后），全选例外。两头都落在
     *   表内的文字选区只是选了这张表里的字，删表比用户选的多 —— 那种情形不在这里处理。
     *
     * @return 空 = 选区里没有"整张被跨过去"的表，调用方照原路走
     */
    std::vector<Step> eraseWholeTables(FlowPos from, FlowPos to) const;

    /**
     * 整格选区盖满了某张表的全部格位 ⇒ 整张删（不盖满的那些格照旧只清内容）。
     *
     * 判据是"这张表有几格、选区里有几格"，逐格比块区间：
     *   拖选整张表得到的是一串格，按流区间算又是包络那一套，包络既能把没选中的格
     *   圈进来，也会把表格的结构位算到外面去。选了全部格 = 用户选的就是这张表。
     *
     * 表是文档里唯一的内容时不动结构（删完一个块都不剩，光标没有能停的地方）——
     *   那一种退回逐格清空。
     *
     * @param anchor 出参：删完之后光标该落在的流位置（被删的表里最靠前的那个起点）。
     *   不能沿用调用方的 selection().begin()：整格选区的那一端在表格内部，删完那个
     *   位置已经不存在，会被后面的内容顶上来，落点因此不在表格所在的那一处。
     * @return 空 = 没有"整张被盖满"的表，调用方照原路走
     */
    std::vector<Step> eraseTablesCoveredByCells(FlowPos* anchor) const;

    /**
     * 两个相邻块在同一个单元格里（或都不在表格里）。
     *
     * 合并段落要拿它把关：格的最后一段与下一格的第一段之间隔着单元格边界，删掉那枚段落
     * 标记不会把两段并起来，只会让前一格少一枚结束标记 —— 那一格的内容一旦删空，整格连
     * 一个块都不剩，从此点不进去（它的行盒不存在，命中测试只能落到相邻格上）。跨格合并
     * 因此在结构上没有意义，一律拒。
     *
     * 这条判据同时决定了界面上的一条规则：在格内第一段的开头按退格、末尾按前删，
     * 什么都不发生。表格不会被这两条按键删掉 —— 光标在表内，删的是内容；要删整张表得
     * 用选区把它整个选上（见 planEraseSelection）。
     */
    bool sameCellBlocks(int a, int b) const;

    /**
     * 把当前选区折算成"删掉这一段"的步骤（不提交）。
     *
     * 编辑入口的统一前缀：任何编辑在选区非空时都是"先删掉选区，再在原地做这件事"。
     * 空选区返回空 steps（调用方照原路走）；策略拒绝时置 blocked —— 调用方据此中止整条
     * 编辑，与"这一下没发生"同一口径，被拒计数也已经记过一笔。
     *
     * 为什么不在这里直接提交：用户在"选中 + 打字"里按的是一下，撤销也该是一下。删除与
     * 插入合并进同一个事务，撤销一次就回到编辑前的两端。
     */
    SelectionErase planEraseSelection();

    /**
     * 把删除计划提交成一次事务，并把光标摆到删除区间的起点。
     */
    bool commitErase(const SelectionErase& plan);

    /**
     * 用一段文本替换当前选区 —— 打字与缩进的共同落点。
     *
     * 删除与插入合并成一次事务：用户按下的是一下，撤销也该是一下。分成两个事务的话，
     * 第一次撤销只退掉那个字、选区还没回来，而"撤销回到编辑前两端"要求一次就回去。
     *
     * 插入的坐标直接用删除区间的起点 —— 那正是选区被删掉之后光标所在的位置（那些删除
     * 都在它右边，删右边不会移动左边的坐标，所以它在整批步骤里始终有效）。沿用的字符
     * 格式得在删除之前取：要的是"落点左边那个字"的格式，删完就取不到了。
     */
    bool replaceSelectionWithText(const std::vector<uint32_t>& cps);

    /**
     * 在区间 [from, to) 的文本节点上写链接标记并提交：link 有值就设成它，空就清掉。
     *
     * 与 applyCharFormat 同一个切分方式：按两端把文本节点切成留下的、要改的、被切出去的三段。
     * 只碰目标真变了的节点，段落标记与非文本节点不动。提交后选区按 before/after 记账，
     * 命令本身不移动光标。
     *
     * @param from 区间起点（含，流位置）
     * @param to 区间终点（不含，流位置）
     * @param link 新的链接目标；std::nullopt 表示清掉
     * @param before 提交前选区（撤销恢复用）
     * @param after 提交后选区
     * @return true = 至少一个文本节点的链接变了并提交成功
     */
    bool writeLinkOnRange(FlowPos from, FlowPos to, const std::optional<std::string>& link,
                          const Range& before, const Range& after);

    /**
     * 落点处接着写字会沿用的字符格式：取紧挨在它左边的那个文本节点的标记与样式引用。
     *
     * 不取"块级默认"：那样在粗体字中间敲一个字会得到不粗的新字。取邻居是"输入沿用落点处
     * 已有样式"这条约定的最小实现；左边没有文本节点时取右边的（段落 / 控件开头），
     * 两边都没有才返回空标记（= 全继承）。
     *
     * 注意"左边"不等于"posAt 落在哪个节点"：两段之间的那个流位置在规范表示里归给右边
     * 那个叶子，直接用它就成了沿用右边的格式（详见实现处的注释）。
     * @param at 落点（流位置）
     * @param style_ref 非空时写入所采用节点的样式引用
     * @return 字符标记
     */
    CharFormat marksAtFlow(FlowPos at, std::string* style_ref = nullptr) const;

    /**
     * 选区开头那一段的字符格式：打字盖住选区时沿用的那一份。
     *
     * 与 marksAtFlow 是两条规则：那一条取"左边的邻居"（接着已有的字往下写），这一条取
     * 选区里的第一个文本节点（把这段字换掉，换上去的还是这段字的格式）。选中加粗的一段
     * 再敲，敲出来的仍是加粗；若也按左邻居取，紧接普通文字后面的加粗段一改就变普通了。
     * @param lo 选区起点（流位置）
     * @param hi 选区终点（流位置）
     * @param style_ref 非空时写入所采用节点的样式引用
     * @return 字符标记；选区里没有文本节点时退回 marksAtFlow(lo)
     */
    CharFormat marksAtSelectionStart(FlowPos lo, FlowPos hi, std::string* style_ref) const;

    /**
     * 提交要记的两份选区。撤销与重做都靠它摆回光标。一条编辑可以提交多次（分段之后
     * 再改段落格式），此时以最后一次给出的两份值为准。
     */
    Range pending_before_{};

    /**
     * 片段里有没有块级元素。块级元素自成段落，粘贴要自己把段落断开。
     * @param nodes 片段内容
     * @return true = 含表格
     */
    static bool hasBlockLevel(const std::vector<NodeSpec>& nodes);

    /**
     * 流位置 at 处是不是"段落开头"（紧邻左边的是一枚段落标记，或它就在容器内容起点）。
     * @param at 流位置
     * @return true = 已经是段首
     */
    bool startsParagraph(FlowPos at) const;

    /**
     * 流位置 at 处是不是"段落结尾"（紧邻右边的是一枚段落标记，或它已经在容器内容末尾）。
     * @param at 流位置
     * @return true = 已经是段尾
     */
    bool endsParagraph(FlowPos at) const;

    /**
     * 这一批步骤提交之后光标该在哪（随步骤一起交给宿主）。
     */
    Range pending_after_{};

    /**
     * 只读输入（见 EditView）。引擎在重建文档与重排之后摆一次。
     */
    EditView view_{};
};

}  // namespace heditor
