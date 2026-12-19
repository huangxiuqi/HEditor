/**
 * 引擎门面：原生宿主与 WASM 宿主共用同一份实现。
 *
 * 这一层就是"平台边界"：跨边界流的是大块位图（pagePixels() 逐页的 RGBA）与度量数字
 * （EngineStats / EditStats），而不是几千条绘制指令 —— 循环留在引擎内
 * （Figma 那条纪律的最小可用形态）。
 * 编辑入口只改状态：返回 EditOutcome（改了没有、画面怎么收尾），呈现由调用方按它执行一次。
 * 坐标一律是"段 + 码点偏移"，不暴露任何内部指针。
 */
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/compile/api/compile_result.h"
#include "core/compile/api/project.h"
#include "core/doc/api/capability.h"
#include "core/doc/api/control.h"
#include "core/doc/api/document.h"
#include "core/doc/api/edit_mode.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/range.h"
#include "core/doc/api/serialize.h"
#include "core/doc/api/session.h"
#include "core/engine/api/caret.h"
#include "core/engine/api/edit_outcome.h"
#include "core/engine/api/engine_config.h"
#include "core/engine/api/engine_stats.h"
#include "core/engine/api/rejection.h"
#include "core/layout/api/cell_index.h"
#include "core/layout/api/layout.h"
#include "core/render/api/bitmap.h"
#include "core/text/api/font.h"
#include "core/utils/api/api_codes.h"
#include "core/utils/api/time.h"
#include "core/utils/api/writing_mode.h"

namespace heditor {

struct RenderInput;
struct OverlayScene;
struct FloatPreview;
struct PageScene;

/**
 * 一组页眉或页脚此刻的样子。宿主用它回填页面设置面板。
 */
struct HeaderFooterState {
    /**
     * 内容（段落之间换行）；空串表示这一组没有内容。
     */
    std::string text;

    /**
     * 距页边界的距离（磅）：页眉距上边、页脚距下边。
     */
    float distance_pt = 0.0f;
};

/**
 * 一次复制的结果：片段文本、它的纯文本投影、实际取用的流区间。
 *
 * 区间可能比选区宽：端点落在容器内部时整块一起复制（半个控件粘不回去）。剪切要删的正是
 * 这一段，所以两个值必须一起交出来，不能各算一次。
 */
struct ClipCopy { /**
     * 片段 JSON 文本（跨实例的通道）。
     */
    std::string fragment;

    /**
     * 这一段的纯文本投影（系统剪贴板的 text/plain）。
     */
    std::string text;

    /**
     * 这一段的 HTML（系统剪贴板的 text/html，带字符格式）。
     */
    std::string html;

    /**
     * 实际取用的流区间起点。
     */
    FlowPos lo = 0;

    /**
     * 实际取用区间的终点（不含）。
     */
    FlowPos hi = 0;

    /**
     * 取到了没有。
     */
    bool ok = false;

    /**
     * 失败原因（没有选中内容、写不出片段）。
     */
    std::string error;
};

/**
 * 剪贴板载荷信封：把一次复制的结果折成 {"f": 片段, "t": 纯文本, "h": html}，
 * 失败时是 {"e": 原因}。
 *
 * 为什么给一层信封：一次复制要同时交出两样东西（自家格式与纯文本投影），而 DOM 事件里
 * 拿数据是同步的 —— 两趟往返在 Worker 传输上会把"用户按 Ctrl+C"拖成两次异步等待，
 * 而剪贴板写入必须当场发生。信封只有一个键位约定，读的一方只认 f / t / h / e。
 * @param c 复制结果
 * @return 载荷 JSON 文本
 */
std::string clipboardPayload(const ClipCopy& c);

class EditorEngine {
public:

    /**
     * 建一个空引擎：不含文档、不含字体。装载与装字体都走宿主入口。
     */
    EditorEngine();

    /**
     * 释放实现面。必须定义在 .cpp：析构要看见 Impl 的完整定义。
     */
    ~EditorEngine();

    /**
     * 不可复制：实现面只有一份，复制会得到两个指向同一份状态的句柄。
     */
    EditorEngine(const EditorEngine&) = delete;

    EditorEngine& operator=(const EditorEngine&) = delete;

    /**
     * 整份换配置。与逐项设的区别是它一次算清"哪些派生量要跟着变"：
     * 页度量变了整篇重排，光栅配置变了整份页缓存作废，两者都是不可定位的影响面。
     *
     * @param cfg 新的配置（整份替换）
     */
    void setConfig(const EngineConfig& cfg);

    /**
     * 当前配置（引擎夹取之后的生效值）。宿主读回来的就是这个 —— 它不必再抄一份夹取规则。
     *
     * @return 生效中的配置
     */
    const EngineConfig& config() const;

    /**
     * 只改光标与选区的样式（颜色、光标宽度）。
     *
     * 为什么不复用 setConfig：那一处会作废页缓存，而页缓存重建要把窗口里的每一页重新
     *   光栅（3 页约 32 ms）。样式由界面上的取色器连续改时，每一下都付这笔钱。
     *   页位图里没有光标与选区 —— 它们是导出时叠上去的瞬态，所以样式改了只需再呈现一次。
     *
     *   调用方改完要呈现一次（引擎不自己重绘）。
     *
     * @param caret 光标颜色
     * @param caret_width_pt 光标条宽度（磅）
     * @param selection 选区颜色
     */
    void setCaretAndSelectionStyle(const Color& caret, float caret_width_pt,
                                   const Color& selection);

    /**
     * 预热一页的字形：把它的 mask 光栅一遍送进字形缓存，不呈现、不改画面。
     *
     * 为什么要有它：滚动换窗那一拍最贵的部分是冷字形光栅 —— 2000 段长文档 @1.5 倍
     *   一页约 1500 个字形，冷缓存下实测 50~90 ms（热缓存只要 8~12 ms），而它必须
     *   在换窗那一拍里做完，于是"滚动时那几页还没画出来"。把这笔钱挪到当前画面还
     *   够用的空闲帧里先付掉，换窗就只剩铺底色与脏矩形记账。
     * 返回本次预热触及的字形数（0 = 这一页没有字形或还没排版）。
     *
     * @param page 页号
     * @return 本次预热触及的字形数（0 = 没有字形或还没排版）
     */
    int prewarmPageGlyphs(int page);

    /**
     * 全量块流：每段的文本、样式与全部行内对象（含被显示名单藏起来的括号）。
     *
     * 这是判据与审计面，不是宿主 API：块流是编译层的中间产物，字段随排版需要变。
     *   宿主读正文走 paragraphText / textAll；要问表格结构，native 判据直接读文档模型
     *   （doc::findNode 加 TableSpec / RowSpec / CellSpec），宿主读 tableStateJson。
     *   排版吃"块 + 另一份对象表"（见 layoutDocumentRangeWithTables 的 objects_override），
     *   不再为筛拷贝块流，所以这里只有全量那一份。
     *
     * @return 全量块流
     */
    const std::vector<BlockSpec>& blocks() const;

    /**
     * 块↔格索引：每块的格归属与嵌套深度、每张表覆盖的块区间。
     *
     * 这是唯一的记录 —— 块自己不声明在哪一格，要问归属的地方都读它。
     *
     * @return 块↔格索引
     */
    const CellIndex& cellIndex() const;

    /**
     * 换一份文档，可选把光标搬回原位。
     *
     * 换文档会把光标归零。但重建同一份文本的树（改控件定义、改只读标记）时光标不该动；
     *   而宿主按偏移自己搬会丢掉侧别与行别 —— 同一个偏移上有好几个位置（括号之间、控件
     *   内外），只搬偏移等于把光标挪到那一处的默认位置上。
     *
     * @param doc 新修订
     * @param sheet 样式表
     * @param keep_caret 为真且文本未变时把光标连同侧别与行别一起搬回
     * @returns 是否搬回了光标
     */
    bool replaceDocument(doc::Doc doc, const StyleSheet& sheet, bool keep_caret);

    /**
     * 第 para 段的正文（UTF-8），只拼 run 的码点。
     *
     * 宿主每敲一个字都要一份正文，而正文的拼接规则属于模型层：段内不含换行（编辑入口
     *   拒绝 U+000A / U+000D，含换行的输入在那里就折成了段落标记），所以"段"就是
     *   一个不含换行的字符串。这条契约若由宿主按块流自己拼，就成了第二份口径。
     *
     * @param para 段号（块下标）；越界时返回空串
     * @return 这一段的正文（UTF-8）
     */
    std::string paragraphText(int para) const;

    /**
     * 整篇正文（UTF-8），段间用一个换行分隔。
     *
     * 逐段取再拼是 N 次跨界调用，2000 段时那一圈是毫秒级且每拍都付；这里一次拼完。
     * 末尾不加换行：最后一段就是最后一段，与 paragraphText 拼起来的结果一致。
     *
     * @return 整篇正文（段间 \n）
     */
    std::string textAll() const;

    /**
     * 保存：把当前修订写成 JSON 文本（格式见 doc::serialize）。
     *
     * 存的是"形状与身份"，不存任何派生量 —— 打开时重新投影、重排、重光栅，像素必然回到
     * 保存时的样子（判据就是这么写的：存盘 → 新引擎 → 打开 → 整帧逐字节相同）。
     *
     * 命名样式表随文档写入同一份文件；二进制资源仍由宿主登记，文件里只保存资源标识。
     *
     * @return 文档 JSON 文本与失败原因
     */
    doc::SerializeResult saveDocument() const;

    /**
     * 打开：JSON 文本 → 修订 → 装上。
     *
     * 失败（版本不符 / 结构坏了 / 节点号重复）时引擎一个字节都不动：先解析到局部变量，
     * 成功了才碰会话。调用方拿到的 error 是给人看的一句话，不是异常路径的副产品。
     *
     * 打开会复位光标、清空撤销栈、作废页缓存并整篇标脏 —— 与装载同一口径：
     * 历史里那些旧修订属于"上一份文档"，留着只会让撤销把两份文件混在一起。
     *
     * @param text 文档 JSON 文本
     * @return 成功与否与给人看的一句话（失败时引擎一个字节都不动）
     */
    doc::DeserializeResult loadDocument(const std::string& text);

    /**
     * 复制：把当前选区取成一段可移植的片段（格式见 doc::fragment）。
     *
     * 取的是结构而不是文字：控件、表格、图片、公式连同各自的记录一起带走，粘贴回来是同一段
     * 内容，不是"一段长得像的文字"。片段自带字符串表与字体表，所以跨实例、跨标签页都成立 ——
     * 那边不需要知道这一边的节点号，也不需要字体装载顺序一致。
     *
     * 端点落在容器（控件、表格、行、格）内部时整块一起复制，effective 区间随之扩到那块的
     * 两端；剪切要删的正是这一段，所以两个区间都交给调用方。
     *
     * @return 片段文本（JSON）、纯文本投影、实际取用区间与失败原因
     */
    ClipCopy copySelection() const;

    /**
     * 粘贴片段：解析后按 InsertNode 插到光标处，选区先删掉（一次编辑一次撤销）。
     *
     * 落点判定与打字同一条（表单模式下控件之外落不进去）。失败时引擎一个字节都不动 ——
     * 片段读坏了、或者落点不接受这些内容，都返回原因而不是"粘了一半"。
     *
     * @param text 片段 JSON 文本（来自 copySelection 或另一个实例的剪贴板）
     * @return 改了没有、画面怎么收尾，以及失败原因
     */
    EditOutcome pasteFragment(const std::string& text);

    /**
     * 粘贴纯文本：按 CRLF / CR / LF 切成段落，每段一个文本节点，段落之间插段落标记。
     *
     * 给"从别的应用粘文字"这条通用做法用。字符格式留空表示全继承落点处已有格式，
     * 与输入沿用邻居格式同一条约定。
     *
     * @param utf8 纯文本
     * @return 改了没有、画面怎么收尾，以及失败原因
     */
    EditOutcome pastePlainText(const std::string& utf8);

    /**
     * 删除选区。
     * @return true = 删掉了
     */
    EditOutcome deleteSelection();

    /**
     * 对选区应用字符格式。
     * @param patch 只含要改的字段
     * @return true = 至少有一个文本节点的标记变了
     */
    EditOutcome applyCharFormat(const CharFormat& patch);

    /**
     * 对选区覆盖的段落应用段落格式。
     * @param patch 只含要改的字段
     * @return true = 至少有一枚段落标记变了
     */
    EditOutcome applyParaFormat(const ParaFormatPatch& patch);

    /**
     * 在光标处插字 / 删字（删除按簇，不是按码点）。
     *
     * @param utf8 要插入的文本
     * @return true = 插进去了
     */
    EditOutcome typeTextUtf8(const std::string& utf8);

    /**
     * 退格：删光标左边一个字簇。段首时并进前一段。
     *
     * @return true = 删了
     */
    EditOutcome backspace();

    /**
     * 前删：删光标右边一个字簇。段末时并进下一段。
     *
     * @return true = 删了
     */
    EditOutcome deleteForward();

    /**
     * 撤销一步：把上一份修订拿回来（不是反向应用逆操作）。
     *
     * @return true = 撤了一步
     */
    EditOutcome undo();

    /**
     * 重做一步：把被撤销的那份修订拿回来。
     *
     * @return true = 重做了一步
     */
    EditOutcome redo();

    /**
     * 光标处的字符标记（工具栏回显），JSON 文本。
     *
     * 默认报"这一处显式写了什么"（三态：没有、true、false）；effective 为真时报"实际
     *   生效的那一份" —— 样式链与段落默认值都已算进去，字号字体永远有值。工具栏要显示
     *   "当前是什么字体、多少磅"就得读后者：正文一个字都没改过，也仍然有一个字体一个字号。
     * @param effective 是否要算上样式层与默认值
     * @return 标记的 JSON（可能为空对象）
     */
    std::string charFormatAtJson(bool effective = false) const;

    /**
     * 光标所在段落的格式覆盖（工具栏回显），JSON 文本。
     * @return 段落补丁的 JSON（可能为空对象）
     */
    std::string paraFormatAtJson() const;

    /**
     * 正文标题的大纲（目录数据源），JSON 数组文本。
     *
     * 只取正文流里顶层段落的标题（heading 1..6），按文档顺序；表格格内与页眉页脚的段落
     * 不在其中。每一项是 { level, text, pos, page }：pos 是段落起始流位置，page 是首行
     * 所在页码（0 起）。
     * @return JSON 数组文本；没有标题时是 []
     */
    std::string outlineJson() const;

    /**
     * 查找：按文本查全部命中并在页面上高亮，不移动光标与选区。
     *
     * 命中只落在同一段的连续文字里：不跨段落、表格格、控件边界、行内原子与制表符；
     *   区间两端是字符槽，不含控件括号占位。空 query 清掉查找状态与高亮。
     *
     * @param query 要查找的 UTF-8 文本
     * @param match_case 是否区分大小写（不区分时只折 ASCII 字母 A-Z）
     * @return 状态变了没有与呈现方式
     */
    EditOutcome findText(const std::string& query, bool match_case);

    /**
     * 当前查找状态的 JSON：全部命中、当前下标与最近一次替换的处数。
     *
     * 形状是 {"matches":[{"story":槽位,"from":流位置,"to":流位置,"page":页号}],"current":下标,
     * "replaced":处数}。文档、模式或页眉页脚变过之后按新状态重算命中，当前下标归 -1。
     *
     * @return 结果 JSON
     */
    std::string findResultJson() const;

    /**
     * 定位下一处命中：选中它并切到它所在的流。
     *
     * 还没有当前命中时从光标所在流的流位置往后找第一处，找不到就从头绕回；已有当前命中时
     *   取下一处，越过末尾绕回第一处。页眉页脚的命中把编辑流切到那一条并钉在显示它的页。
     *
     * @return 定位成了没有与呈现方式
     */
    EditOutcome findNext();

    /**
     * 定位上一处命中（方向与 findNext 相反）。
     *
     * @return 定位成了没有与呈现方式
     */
    EditOutcome findPrev();

    /**
     * 把当前命中替换成一段文本，并定位到下一处命中。
     *
     * 替换文本可含换行（折成段落），字符格式继承命中起点的 run 格式、新段落标记继承原段落
     *   格式。命中被拒（只读、表单锁住等）时文档不动；一次替换是一步撤销。
     *
     * @param text 替换文本（UTF-8；空串 = 删掉命中）
     * @return 替换成了没有与呈现方式
     */
    EditOutcome replaceCurrent(const std::string& text);

    /**
     * 把全部可编辑命中替换成一段文本。
     *
     * 跨流（正文与页眉页脚）的多处替换合并成一步撤销；不可编辑的命中跳过。替换文本里的
     *   换行折成段落标记，命中本身不跨控件与表格边界，所以不会动这些结构位。
     *
     * @param text 替换文本（UTF-8；空串 = 删掉命中）
     * @return 有命中被替换时为真与呈现方式（处数见 findResultJson 的 replaced）
     */
    EditOutcome replaceAll(const std::string& text);

    /**
     * 清除查找状态与命中高亮（不改文档、不动光标与选区）。
     *
     * @return 本来有状态可清时为真与呈现方式
     */
    EditOutcome clearSearch();

    /**
     * 光标（或选区起点）所在链接的现状，JSON 文本。
     *
     * 形状是 {"target":"目标","text":"链接文字","from":流位置,"to":流位置}；不在任何链接里时
     *   是 {}。行内链接的区间由相邻文本节点的字符标记合成，不跨段落；光标停在链接末尾也算在其中。
     *   只在当前活动流（正文或页眉页脚）里查。
     *
     * @return 链接的 JSON；没有时是 {}
     */
    std::string linkAtJson() const;

    /**
     * 给选区设超链接（或在光标处插入一段带链接的文字 / 改光标所在链接的目标）。
     *
     * 选区非空且 text 为空时只改选区文字的链接标记（光标与选区不动）；选区非空且 text 非空时
     *   用 text 替换选区并带链接（一步撤销）；无选区且 text 非空时在落点插入带链接的文字并
     *   把光标落到其后；无选区且 text 为空时改光标所在整段链接的目标。只在文档模式生效；
     *   目标不能为空或含控制字符，text 不能含换行或制表符。
     *
     * @param target 链接目标（# 开头为文档内书签锚点）
     * @param text 可选的链接文字（空串 = 沿用原有文字）
     * @return 改了没有与呈现方式
     */
    EditOutcome setLink(const std::string& target, const std::string& text);

    /**
     * 取消选区或光标所在整段链接的链接标记（只在文档模式生效）。
     *
     * @return 有链接被清掉时为真与呈现方式
     */
    EditOutcome removeLink();

    /**
     * 跟随光标（或选区起点）所在的链接。
     *
     * 目标以 # 开头时按名字定位正文书签：切到正文流、把光标放到书签位置并把选区收拢；
     *   外部 URL 不由引擎打开（返回空），宿主用 linkAt 读目标自行处理。
     *
     * @return 跟着跳到书签时为真与呈现方式
     */
    EditOutcome followLink();

    /**
     * 把命名书签插在选区起点（不删选区）；书签是零宽原子，光标落到它之后。
     *
     * 只在文档模式且当前在正文流里生效；名字非空、不含空白与控制字符，正文里不允许重名。
     *
     * @param name 书签名字
     * @return 插进去了没有与呈现方式
     */
    EditOutcome insertBookmark(const std::string& name);

    /**
     * 按名字删掉正文里的书签节点（只在文档模式且当前在正文流里生效）；选区按流位置前移。
     *
     * @param name 书签名字
     * @return 删掉了没有与呈现方式
     */
    EditOutcome removeBookmark(const std::string& name);

    /**
     * 正文书签列表，JSON 数组文本，按流位置升序。
     *
     * 每一项是 {"name":"名字","pos":书签的流位置,"page":所在页号}；书签零宽不占文字位，
     *   pos 就是它在流里的那一格。
     *
     * @return JSON 数组文本；没有书签时是 []
     */
    std::string bookmarksJson() const;

    /**
     * 定位到正文里的命名书签：切到正文流，光标停在书签的流位置并把选区收拢。
     *
     * @param name 书签名字
     * @return 找到了没有与呈现方式
     */
    EditOutcome gotoBookmark(const std::string& name);

    /**
     * 在当前流（页眉页脚）的选区起点插入一枚域原子，光标落到它后面。
     *
     * 只在文档模式且当前编辑的是页眉或页脚时放行（正文不开放插入入口）；文档属性域要求
     *   非空属性名。域的缓存值由排版按页求值写回，不占撤销步骤。
     *
     * @param kind 域种类（页码 / 总页数 / 打印日期 / 文档属性）
     * @param name 文档属性名（其余种类忽略）
     * @return 插进去了没有与呈现方式
     */
    EditOutcome insertField(FieldKind kind, const std::string& name);

    /**
     * 文档里的全部域，JSON 数组文本（文档顺序）。
     *
     * 每项是 {"kind":"pageNumber","name":"","cache":"3","slot":2}；slot 是所在流槽位
     *   （0 正文，1..3 页眉，4..6 页脚）。
     *
     * @return JSON 数组文本；没有域时是 []
     */
    std::string fieldsJson() const;

    /**
     * 设置域求值的宿主上下文：打印日期与文档属性表，变了就重排求值。
     *
     * 求值只改域的缓存值，不产生撤销步骤。属性表给 JSON 对象文本（键值为字符串），
     *   空串表示空表；不是合法对象时拒绝且状态不动。
     *
     * @param print_date 打印日期文本（空串 = 没有）
     * @param doc_props_json 文档属性表 JSON（空串 = 空表）
     * @return 上下文变了没有与呈现方式
     */
    EditOutcome setFieldContext(const std::string& print_date, const std::string& doc_props_json);

    /**
     * 重排版：从 layout_dirty_from_ 起的段重排，之前的段原样复用（续排契约见
     * core/layout/layout.h）。没有脏段时按全量处理 —— 宁可多排一次，也不拿旧前缀
     * 去接新后缀。页的内容随之作废，呈现时按页场景增量重画。
     */
    void relayout();

    /**
     * 全量：保证窗口内每页的内容新鲜，再按当前窗口导出像素。
     */
    void repaint();

    /**
     * 按命令交代的方式收尾一次。
     *
     * 命令只改状态，画面由这一下统一完成 —— 适配层与判据都走它，收尾方式只有一份。
     *   它只画不排：排版是命令自己的事（页宽、行距变过之后必须重排，而重排要不要做
     *   只有命令知道）。
     * @param present 命令给出的呈现方式
     */
    void applyPresent(Present present);

    /**
     * 视口锚点：这一拍只保证 [first_page, first_page+page_count) 这几页是新鲜的。
     *
     * 页位图按页缓存，窗口外只留两条 —— 所以不设锚点时（整篇），缓存与光栅量都按
     *   文档页数走；长文档上是内存与装载耗时的双重放大。产品宿主按"可见页 ± 余量"设它，
     *   单测与探针不设（整篇），两种情形下页像素本身逐字节相同。
     *
     * @param first_page 窗口首页
     * @param page_count 锚定的页数（<= 0 = 整篇）
     */
    void setViewportAnchor(int first_page, int page_count);

    /**
     * 本拍写过（有脏矩形）的页（绝对页号，升序去重）。
     *
     * 这只是读数：面板与探针看的是"这一拍写过什么"。宿主决定贴哪几页要看的是"还欠哪几页
     * 没贴"（见 pagesPendingBlitJson），两者不同步 —— 本拍没写过、但之前欠着的页仍要贴。
     *
     * @return 本拍写过脏矩形的页号（升序去重）
     */
    const std::vector<int>& pagesWrittenThisFrame() const;

    /**
     * 本次呈现覆盖的首页（= 宿主算页偏移与命中换算的基准）。
     *
     * 这是"当前窗口"的唯一读数。它由 presentInternal 按视口锚点落定 ——
     *   不再有"帧槽"这一层：窗口就是 [win_first_page_, win_first_page_ + win_page_count_)，
     *   每页各有一张自己的位图，页在画布上的位置是 (页号 x 步距)，与窗口开在哪无关。
     *
     * @return 窗口首页（宿主算页偏移与命中换算的基准）
     */
    int windowFirstPage() const;

    /**
     * 本次呈现覆盖的页数。
     *
     * @return 窗口页数
     */
    int windowPageCount() const;

    /**
     * 页在设备像素下的几何。宿主用它给页画布定位、把页内坐标换成文档坐标。
     * 三者都是 cfg_ 与 density 的纯函数。
     *
     * @return 页宽（设备像素）
     */
    int pagePxWidth() const;

    /**
     * 页高（设备像素）。
     *
     * @return 页高
     */
    int pagePxHeight() const;

    /**
     * 页间隙（设备像素）。连页模式下它是 0。
     *
     * @return 间隙
     */
    int pageGapPx() const;

    /**
     * 按 Position 落点：与点击同一套夹取，侧别由流位置派生。
     *
     * @param p 位置
     * @param extend true = 只搬焦点端（拖选）
     * @returns true = 摆好了；未装载文档或落点被拒时为假
     */
    bool setCaretAtPosition(const Position& p, bool extend = false);

    /**
     * 与 setCaretAtPosition 同一条路，但不夹屏障：属性面板要能把光标停进只读字段。
     *
     * @param p 位置
     * @returns true = 摆好了；未装载文档时为空
     */
    bool setCaretAtPositionPlain(const Position& p);

    /**
     * 选区：一对流位置，带方向（anchor 是不动的那一端）。
     *
     * 引擎从第一天起就只存这一个值（见 selection_ 的注释），此前对外只露它的 focus；
     * 下面这几个入口把它按选区露出来。空选区（两端重合）就是光标 —— 所以
     * hasSelection() 为假时 caret() 给出的就是它的位置。有选区时 caret() 是插入点：
     * 文字选区在 focus 那一端，整格选区在焦点那一格的末尾。两者始终只有一份状态。
     *
     * @return 选区（整格时是吸附到格边界的那一对）
     */
    Range selection() const;

    /**
     * 选区非空：两端不重合。它判的是"有没有选中东西"，不是"光标在不在"。
     *
     * @return true = 两端不重合（有文字被选中）
     */
    bool hasSelection() const;

    /**
     * 取消选区：anchor 收到 focus，焦点端不动 —— 光标留在原地。
     *
     * @return true = 画面上有反白要擦
     */
    EditOutcome clearSelection();

    /**
     * 全选：文档首到文档末。
     *
     * 末端的口径是"最后一块的段内末端"，不是最后一块之后：段间那个段落标记不属于
     * 任何一段的内容，够不到它。
     *
     * @return true = 选好了
     */
    EditOutcome selectAll();

    /**
     * 整格选区：按"段号"选它所在的那一格（渲染整格铺满，删除逐格清空）。
     *
     * 收段号而不是流区间：一格的身份是它占的块区间（见 CaretResolver::CellBlocks）——
     * 空格的内容长度为 0，流区间退化成点，与下一格的第一段共用同一个流位置，分不开。
     * 段号来自命中（hitTestPt 的 out_cell_para），因为"哪一格"是几何问题 —— 引擎不提供
     * 按表号行号列号选格那一层：跨页拆行时行的逻辑号与画面对不上，而用户点的是画面。
     *
     * @param flow 这一格里的任一个位置
     * @return true = 选好了
     */
    EditOutcome selectCellAtFlow(FlowPos flow);

    /**
     * 程序化设选区（宿主恢复、探针摆位）。两端各自夹到文档流的合法范围内。
     * 传空区间就等于定位。
     *
     * 这里不做端点规范化（外扩到控件边界）：那是"要取出片段"时才需要的性质
     * （见 range.h 的 normalizeRange），而拖选出来的端点本来就该停在用户指的地方。
     *
     * @param r 选区（一对流位置）
     * @return true = 摆好了
     */
    EditOutcome setSelection(Range r);

    /**
     * 按一对 Position 设选区。
     *
     * 与收 Range 的那条只差坐标类型：Range 里没有行别，折行处的焦点端会被画成上一行。
     *
     * @param s 选区
     * @return true = 摆好了
     */
    EditOutcome setSelectionPositions(const TextSelection& s);

    /**
     * 双击选词。
     *
     * @param x_pt_doc 文档横坐标（磅）
     * @param y_pt_doc 文档纵坐标（磅）
     * @return true = 选中了一个非空区间
     */
    EditOutcome selectWordAtPt(float x_pt_doc, float y_pt_doc);

    /**
     * 三击选段。
     *
     * @param x_pt_doc 文档横坐标（磅）
     * @param y_pt_doc 文档纵坐标（磅）
     * @return true = 选中了
     */
    EditOutcome selectParaAtPt(float x_pt_doc, float y_pt_doc);

    /**
     * 把文字选区搬到点上。
     * @param x_pt_doc 文档横坐标（磅）
     * @param y_pt_doc 文档纵坐标（磅）
     * @return true = 搬了
     */
    EditOutcome moveSelectionToPt(float x_pt_doc, float y_pt_doc);

    /**
     * 把一张图片搬到落点上（同样一次事务）。
     *
     * 拖动时同时给两种数：落点（x / y，指针在哪）与位移（dx / dy，从按下到松手走了多远）。
     *   浮动图吃位移 —— 鼠标抓在图身哪一点都行，整张图跟着指针走；行内图吃落点 ——
     *   它插进文字流的哪个位置，只能由指针那一点命中出来。两件事不能合成一个数：
     *   把位移加到图的原点上，落点会落在图自己身上（从右边缘起手时偏了整整一张图）。
     * @param index 图片下标
     * @param x_pt_doc 文档横坐标（磅）
     * @param y_pt_doc 文档纵坐标（磅）
     * @param relative true = 这是一次拖动（浮动图改用 dx / dy）
     * @param dx_pt 横向位移（磅）
     * @param dy_pt 纵向位移（磅）
     * @return true = 搬了
     */
    EditOutcome moveImageToPt(int index, float x_pt_doc, float y_pt_doc, bool relative = false,
                              float dx_pt = 0.0f, float dy_pt = 0.0f);

    /**
     * 改一张图的版式：0 行内、1 四周型、2 上下型、3 衬于文字下方、4 浮于文字上方。
     *
     * 后四档都是浮动（anchor = Float）；"上下型"与"四周型"参与断行，后两档只叠在文字上。
     * 一次一步撤销；同一个档位重复设置不产生修订。
     *
     * @param index 图片下标（文档顺序）
     * @param layout 版式档位
     * @return true = 改了（幂等时也成立）
     */
    EditOutcome setImageLayout(int index, int layout);

    /**
     * 选区是不是"单元格选区"。文字选区与它是两条独立的操作线，靠这个标记分开 ——
     * 不靠"选中了多少"去猜（见 CaretResolver::selectionIsCell）。
     *
     * @return true = 选的是整格
     */
    bool selectionIsCell() const;

    /**
     * 选区是否吸附到了格边界上（跨格拖选、单击边距带、三击）。全选为假：它按整篇删。
     *
     * @return true = 端点已经吸附到格边界
     */
    bool hasCellRange() const;

    /**
     * 整格选区的意图（表、行列矩形、焦点格）；没有整格选区时是空矩形。
     *
     * 这是选区的唯一原值，其余状态都由它派生（见 CaretResolver::setCellRange）。
     * @return 当前的整格矩形
     */
    const CellRange& cellRange() const;

    /**
     * 这一段内容所在那一格的内容区间（全局流位置，左闭右开）。不在表格里返回假。
     *
     * 空格的内容长度是 0（两端相等），所以它同时也是"这一格有没有字"的判据。
     * 嵌套表格取"包含这一段的最短区间" = 最内层那一格 —— 外层格把内层表的段也算进去，
     * 按最短挑才不会被外层截走。
     *
     * @param para 段号（块下标）
     * @return 区间 [起点, 终点)；空 = 这一段不在表格里
     */
    std::optional<FlowSpan> cellFlowRangeAt(int para) const;

    /**
     * 光标位置（流位置 + 行别）。
     * @returns 光标位置
     */
    Position caretPosition() const;

    /**
     * 一个控件的内容流区间（闭区间）。不在流里（隐藏、摘除）返回假。
     *
     * @param index 控件下标
     * @return 内容区间 [开括号之后那一格, 闭括号自己那一格]；空 = 这个控件不在流里
     */
    std::optional<FlowSpan> controlContentSpan(int index) const;

    /**
     * 光标当前的行别：折行处贴上一行行尾（0）还是贴下一行行首（1）。
     *
     * 它只解决一件事：折行把一个位置落在两行之间。段内第 k 个位置既是上一行的末尾，
     * 也是下一行的开头，偏移与侧别都一样 —— 只按位置找行，找回来的必然是上一行，
     * 于是"点下一行的行首"变成"光标跳到上一行行尾"。行别是那个被丢掉的自由度。
     *
     * 它不是文档状态：任何不带行别的定位都会把它清成 0（贴上一行），与上下键的列位
     * 同一待遇（见 vertical_goal_valid_）。写完字之后光标本来就该贴在前一个字后面，
     * 而那个位置在上一行的末尾。
     *
     * @return 行别（0 = 贴上一行，大于 0 = 贴下一行）
     */
    int caretLineAffinity() const;

    /**
     * 光标是否落在竖排的段里（宿主据此把方向键按物理方向映射，见 keyToOp）。
     *
     * @return true = 光标所在段是竖排
     */
    bool caretVertical() const;

    /**
     * 光标所在段的列序是否反向（中日竖排为真：第一列在最右；蒙文为假：第一列在最左）。
     *
     * 方向键要用它：竖排下左右是换列，而"下一列在哪一边"由列序决定 ——
     * 中日竖排往左换列，蒙文往右换列。只按"是竖排吗"映射会把蒙文的左右按反。
     *
     * @return true = 列序反向（第一列在最右）
     */
    bool caretBlockReversed() const;

    /**
     * 上下键：沿块轴走到相邻行，列位沿行内轴保持。
     *
     * dir < 0 向上、> 0 向下。跨短行时列位不丢（列位在第一次按时取自光标当前的行内
     * 坐标，之后连续按都沿用）。列位是会话状态不是文档状态，任何非扩展的定位都会清掉它
     * （见 setCaretRel）—— 不清的症状是"鼠标点去别处，再按上还跳回那一列"。
     *
     * @param dir 方向（负 = 向上 / 向左）
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretVertical(int dir, bool extend = false);

    /**
     * 光标闪不闪的开关。关掉之后导出图里没有光标，页像素本身不受影响。
     *
     * @param on true = 画光标，false = 不画
     */
    void showCaret(bool on);

    /**
     * 程序化插入：落点是全局流位置，插完重排重绘。
     *
     * 外部 API 的 insertText(flow, text) 走它：模板填充要"一次调用、一个撤销步、画面立刻更新"。
     *
     * @param flow 落点（全局流位置）
     * @param utf8 要插入的文本
     * @return true = 插进去了
     */
    EditOutcome insertTextAtFlow(FlowPos flow, const std::string& utf8);

    /**
     * 跨段编辑。
     *
     * 回车在光标处把这一段拆成两段；新段整体继承原段的样式，只把 page_break_before
     * 清掉（段落分隔符不该附带一次翻页）。段首退格、段末 Delete 分别合并前后段 ——
     * 它们是 backspace() / deleteForward() 的自然延伸，不是另外的编辑命令。
     *
     * @return true = 拆了
     */
    EditOutcome splitParagraph();

    /**
     * 把这一段并进前一段（段首退格的延伸）。
     *
     * @return true = 并了
     */
    EditOutcome mergeWithPreviousParagraph();

    /**
     * 把下一段并进这一段（段末 Delete 的延伸）。
     *
     * @return true = 并了
     */
    EditOutcome mergeWithNextParagraph();

    /**
     * 按簇移动。
     *
     * @param dcp 走几个字（负 = 向前）
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretBy(int dcp, bool extend = false);

    /**
     * Home / End：到行首 / 行尾。
     *
     * 不用 moveCaret(±1e9) 实现：那样依赖 moveCaretBy 走不动时提前 break，且语义不同。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretToLineStart(bool extend = false);

    /**
     * 到行尾。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretToLineEnd(bool extend = false);

    /**
     * 到文档首。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretToDocStart(bool extend = false);

    /**
     * 到文档末。
     *
     * @param extend true = 扩展选区（锚点不动）
     * @return true = 位置变了
     */
    EditOutcome moveCaretToDocEnd(bool extend = false);

    /**
     * 控件集合（只读）。表单控件是文档流里的区间标注，不是矩形（模型见 core/doc/control.h）。
     *
     * 它给的是正在编辑的那条流的控件：序号、命中的归属与几何查的矩形是同一个下标空间。
     *   按正文那一份给清单，进了页眉之后点字段就会切到正文里同号的另一个控件。
     *
     * 控件不参与断行/分页，参与排版的是它的括号：要显示括号的字段在自己的边界落成一项
     *   行内对象（见 BlockSpec::objects）。挂控件与改范围不必重排（正文没变），改括号的
     *   显示开关必须重排（对象表变了）。写入口只有 insertControl / removeControl /
     *   setControlProp：区间树与 depth / parent 由 normalize 算，交出可写集合就会失配。
     *
     * @return 控件集合（只读）
     */
    const ControlSet& controls() const;

    /**
     * 换编辑模式。模式决定光标能落在哪、哪些命令可用，以及隐藏控件在流里可不可见，
     * 所以它一变就要重建流与排版。
     *
     * @param m 目标编辑模式
     */
    void setEditMode(EditMode m);

    /**
     * 当前编辑模式。
     *
     * @return 当前编辑模式
     */
    EditMode editMode() const;

    /**
     * 当前光标所在的最内层控件下标（-1 = 不在任何控件内）。
     *
     * 直接读 caretFieldHint（按光标的流位置查控件内容区间，见 ControlSpans）——
     * 不再有"侧别推不出来时按文字区间回落"那一层：流位置是确定的，没有推不出来的情形。
     *
     * @return 控件下标；-1 = 不在任何控件里
     */
    int focusedControlIndex() const;

    /**
     * 占位簇上的 owner 句柄 → 对外控件下标。
     *
     * owner 是控件的节点 id（第五刀：序号会在插入之后整体平移，而节点 id 是身份）。
     * 对外（宿主、探针、既有判据）的口径始终是下标，所以"拿下标去和占位簇的
     * owner_control 比"的地方都要先过这里 —— 宿主报"这枚括号归谁"正是其中一处。
     *
     * @param owner 产生端句柄（持树时是控件节点号）
     * @return 控件下标；找不到为 -1
     */
    int controlIndexOfOwner(NodeId owner) const;

    /**
     * 反方向：对外控件下标 → 块流对象表里的 owner 句柄。
     *
     * caretRectFor 拿它把光标归属（下标）换成句柄再去问排版 —— 比反了的表现是"共享边界上
     * 光标画到另一侧去"，位置差一格，只有像素级判据看得出来。
     * 负数（没有归属、贴外侧哨兵）原样传下去：它们在排版侧是同一种含义的另一种取值。
     *
     * @param control_index 控件下标
     * @return owner 句柄（节点号）；越界为 -1
     */
    int slotOwnerOf(int control_index) const;

    /**
     * 要不要在排版里给控件边界留占位（= 显示括号）。
     *
     * 只有两档：全部或没有。只读模式不占 —— 它是呈现与打印态，括号落进版面就印出来了；
     * 没有控件时自然也没有占位（空文档与"没有表单"逐字节一致）。
     *
     * @return true = 排版里要给控件边界留占位
     */
    bool bracketsOn() const;

    /**
     * 「括号占位计划」的指纹：变了就必须重排（占位进文档流，集合一变排版就变）。
     * 编码：-1 = 没有占位；0 = 全部控件都占位。
     *
     * 用 int 而不是 bool 是因为调用点全是"记一下、操作完再比一下"（十余处），
     * 比较值的形状跟着改没有收益。占位集合与光标无关 —— 光标跨字段移动不重排，
     * 这是括号常显换来的。
     *
     * @return 占位计划的指纹（-1 = 没有占位，0 = 全部控件都占位）
     */
    int bracketPlanId() const;

    /**
     * 累计被编辑策略拒掉的次数。
     *
     * 用 getter 直读成员，不走 EditStats：被拒时不触发 repaint，而 EditStats 要等下一次
     * 呈现才刷新，走它会差一拍。
     *
     * @return 累计被策略拒掉的编辑次数
     */
    long long blockedEdits() const;

    /**
     * 最近一次被拒的编辑（原因类别 + 原话 + 位置 + 单调序号）。
     *
     * 宿主拿到"命令没生效"之后读它，就知道该提示什么；比 seq 与上一次相同则表示没有新的
     *   拒绝（例如幂等无操作，那不算被拒）。
     * @return 最近一次拒绝；从未拒过时 reason 为 None、seq 为 0
     */
    const Rejection& lastRejection() const;

    /**
     * 撤销与重做：历史由会话持有，每格是一份旧修订。
     *
     * 撤销不是"反向应用逆操作"，而是把旧修订拿回来 —— 修订不可变，所以拿回来的是同一份内容，
     * 不是重放出来的近似。两份修订一减就得到损伤区间，投影据此只重算那一段。
     * 修订不记光标，所以撤销栈旁边另有一份选区快照、与它同步裁剪（见 recordSelection）。
     * 没装载过文档时没有会话，四个入口一律返回 false，不假装能做。
     *
     * @return true = 能撤销
     */
    bool canUndo() const;

    /**
     * 有没有可重做的一步。
     *
     * @return true = 能重做
     */
    bool canRedo() const;

    /**
     * 文档坐标（磅）落在哪个控件上（取最内层）。-1 = 没有。
     * 它走的是 hitTestPt 的同一份几何，所以"视觉上在框里"与
     * "逻辑上在控件里"永远一致。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return 控件下标；-1 = 没有
     */
    int controlAtPt(float x_pt_doc, float y_pt_doc) const;

    /**
     * 控件矩形：页号 + 页面坐标下的磅矩形，跨页时拆成多条。
     */
    using ControlRect = heditor::PageRect;

    /**
     * 一个控件覆盖的页面矩形（可能跨页拆分）。
     *
     * @param index 控件下标
     * @return 页面矩形（页号 + 页面坐标磅矩形）
     */
    std::vector<ControlRect> controlRects(int index) const;

    /**
     * 当前视口窗口内的选区矩形。宿主取证入口用它，口径与"这一帧画了什么"一致。
     * 视口没钉过（vp_count_ <= 0）时限页失效，退化成整篇。
     *
     * @return 当前视口窗口内的选区矩形
     */
    std::vector<PageRect> selectionRectsVisible() const;

    /**
     * 插入表格。走 InsertNode 那条结构步骤，所以撤销、位置映射与增量排版全部复用现成
     * 机制。只在文档模式放行：插入表格是设计动作。
     *
     * @param rows 行数
     * @param cols 每行的格数
     * @param header true = 首行是标题行
     * @return true = 插进去了
     */
    EditOutcome insertTable(int rows, int cols, bool header);

    /**
     * 表格结构命令的动词。
     *
     * 一条枚举管住六条命令：它们共享"光标在哪一格""只在文档模式放行""一批步骤一次提交"
     * 这三件事，只有动词不同。分成六个入口时这四句话要抄六遍，抄漏一遍就是一个能改只读
     * 文档的后门。
     */
    enum class TableOp {
        InsertRowAbove,     // 在光标所在行之上插一行
        InsertRowBelow,     // 在光标所在行之下插一行
        RemoveRow,          // 删掉光标所在行
        InsertColumnLeft,   // 在光标所在格左侧插一列
        InsertColumnRight,  // 在光标所在格右侧插一列
        RemoveColumn,       // 删掉光标所在列
        MergeCells,         // 把整格选区合并成一格
        SplitCell,          // 把光标所在格拆回它覆盖的格位
        RemoveTable         // 删掉光标所在的那张表（不止清空内容）
    };

    /**
     * 跑一条表格结构命令。光标必须落在表格里，否则拒绝（"删一行"的主语是光标所在的那一行）。
     * @param op 动词
     * @return true = 改成了
     */
    EditOutcome tableOp(TableOp op);

    /**
     * 改光标所在格的记录（垂直对齐）。
     * @param patch 要改的项
     * @return true = 改成了（幂等时也成立）
     */
    EditOutcome setCellSpec(const CellPatch& patch);

    /**
     * 改光标所在行的记录（标题行、跨页断行、行前分页、行高）。
     * @param patch 要改的项
     * @return true = 改成了（幂等时也成立）
     */
    EditOutcome setRowSpec(const RowPatch& patch);

    /**
     * 改光标所在表格的记录（宽度、水平位置）。
     * @param patch 要改的项
     * @return true = 改成了（幂等时也成立）
     */
    EditOutcome setTableSpec(const TablePatch& patch);

    /**
     * 当前水印（第一节的记录）。没有文档时返回默认（不画）。
     *
     * @return 水印记录
     */
    WatermarkSpec watermark() const;

    /**
     * 改水印：整份记录一起换，一步撤销。记录没变时不产生修订。
     *
     * @param w 新的水印记录
     * @return true = 改成了（幂等时也成立）
     */
    EditOutcome setWatermark(const WatermarkSpec& w);

    /**
     * 第一节里某一组页眉或页脚此刻的内容。
     *
     * 没有文档、或这一组没有内容时 text 为空、距离为记录里的值 —— "没有内容"与
     * "内容为空串"在模型里是同一件事（空串会清掉片段根）。
     *
     * @param variant 首页 / 奇数页 / 偶数页
     * @param footer 查页脚（false = 页眉）
     * @return 内容与距边界距离
     */
    HeaderFooterState headerFooter(HfVariant variant, bool footer) const;

    /**
     * 改第一节里某一组页眉或页脚。文本按纯文本折行（换行分段），空串表示清空这一组。
     *
     * 页眉页脚不进正文流，所以改它不重排正文 —— 只重排这一份片段，再把页上那一条带
     * 画新。这一步是一步撤销：摘旧片段、挂新片段与记录里的 root 在同一个步骤里。
     *
     * 新建一组时距离给 0 按默认档（1.25 厘米）处理；已经有内容的组给 0 就是贴着页边。
     * 只改第一节：引擎只画第一节的记录（与页度量、水印同一档），其余节继承它。
     *
     * @param variant 首页 / 奇数页 / 偶数页
     * @param footer 改页脚（false = 页眉）
     * @param text 新内容（UTF-8，可含换行）
     * @param distance_pt 距页边界距离（磅，页眉距上边、页脚距下边）
     * @return true = 改成了（幂等时也成立）
     */
    EditOutcome setHeaderFooter(HfVariant variant, bool footer, const std::string& text,
                                float distance_pt);

    /**
     * 页码设置：第一节的格式、起始值与本节是否重新编号（引擎只认第一节的记录，其余节继承）。
     * @return 页码设置；没有文档时是默认值（阿拉伯、从 1 起算、不重新编号）
     */
    PageNumbering pageNumbering() const;

    /**
     * 改页码设置：只改第一节的页码格式 / 起始页码 / 重新编号开关，一步撤销，变了重排求值。
     *
     * 仅文档模式；start 要在 1..9999 之间（非法时拒绝且文档不动）。页码格式作用于
     *   pageNumber 域，总页数仍显示阿拉伯数字。
     * @param format 页码格式（阿拉伯 / 大写罗马 / 小写罗马 / 中文数字）
     * @param start 起始页码（restart 为真时生效）
     * @param restart 本节是否从 start 重新编号
     * @return 改了没有与画面怎么收尾（相同或拒绝为 false）
     */
    EditOutcome setPageNumbering(PageNumberFormat format, int start, bool restart);

    /**
     * 双击落点：进入那一处的页眉或页脚编辑，或者从页眉页脚退回正文。
     *
     * 点在页顶边距里进页眉、点在页底边距里进页脚，点正文区退回正文；已经在那条流里再点
     * 同一处不做任何事（这一下是选词）。目标那一组还没有内容时先建一个空段落 —— 否则
     * 没有位置可放光标。
     *
     * 只读模式不进。表单模式进得去，但只为填已有的控件：落点不在任何控件的内容里就不换流，
     * 没有那一组时也不新建（版面设置不是填表的人做的）。进去之后能写什么由步骤能力表判。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return 换了流才有变化
     */
    EditOutcome enterStoryAt(float x_pt_doc, float y_pt_doc);

    /**
     * 退回正文（Esc）。已经在正文里时什么都不做。
     * @return 换了流才有变化
     */
    EditOutcome leaveStory();

    /**
     * 当前编辑的是哪条内容流的哪个槽位：0 正文、1..3 页眉、4..6 页脚。
     *
     * 宿主用它给条带上色、决定按 Esc 时提示什么。
     * @return 槽位（见 storySlot）
     */
    int activeStorySlot() const;

    /**
     * 片段流钉在哪一页（正文流时是光标所在页）。
     * @return 页号（0 起）
     */
    int activeStoryPage() const;

    /**
     * 把页度量记进文档（第一节的纸张与页边距），一步撤销。
     *
     * 只改引擎配置不记进文档的话，"改纸张、保存、再打开"会回到默认那张纸 —— 这是这份
     * 记录唯一的用途。值没变时不产生修订。
     *
     * @param size 页宽高（磅）
     * @param margins 四边页边距（磅）
     * @return true = 记下了（没装载文档时为假）
     */
    bool rememberPageMetrics(Size size, const PageMargins& margins);

    /**
     * 光标所在表格的现状（表格 / 行 / 格三层记录 + 整格选区的范围）。
     *
     * 属性面板一次读全：分三次问会拿到三个不同时刻的状态，而"表宽 + 行高 + 格对齐"
     * 本来就是同一张表单上的三组字段。光标不在表格里时 inTable 为假。
     *
     * @return JSON（键见 docs/api/payloads.json 的 tableState）
     */
    std::string tableStateJson() const;

    /**
     * 点所在的表格栅格：表的横向范围、列边界与这一页的行片段。
     *
     * 拖拽列边界 / 行边界要用它把指针位置换算成"哪一条线、拖到哪儿"。列边界是相对表左边
     * 的磅值（长度 = 列数 + 1），行片段是页内磅（一行跨页时每页各有一条）。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return JSON（键见 docs/api/payloads.json 的 tableGrid）
     */
    std::string tableGridJson(float x_pt_doc, float y_pt_doc) const;

    /**
     * 落点指示：这一点上"松手会把东西插在哪"的竖条矩形（页内像素）。
     *
     * 拖动搬运（选区或图片）时画它。只读 —— 不改光标、不动选区：正在被搬的那一段
     * 必须保持选中，落了光标就等于把它丢下，拖到一半东西就没了。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return JSON（键见 docs/api/payloads.json 的 dropSpot；没有落点时为 null）
     */
    std::string dropSpotJson(float x_pt_doc, float y_pt_doc) const;

    /**
     * 这一点是不是压在表格的某条格线上（拖列宽 / 行高用）。
     *
     * 含表格的右边框与底边框：前者只有左边一列可改、表宽跟着走，后者改最后一行的高度。
     * 判据与命中同一条 —— 命中在按下那一刻只算一次，格线判定跟着它一起回来。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @param table 写回这张表的身份
     * @param col 写回列边界序号（0 表示没有；n 表示第 n 条列边界，等于列数表示右边框）
     * @param row 写回行边界序号（-1 表示没有；n 表示第 n 行与第 n+1 行之间）
     * @return true = 压在某条格线上
     */
    bool tableGridLineAt(float x_pt_doc, float y_pt_doc, uint64_t* table, int* col, int* row) const;

    /**
     * 拖一条列边界：boundary 是第几条边界（1 起，等于列数表示右边框），dx 是磅位移。
     *
     * 收"拖了哪条线、走了多少"而不是一份算好的宽度：相邻两列总宽不变、最右那条只加宽
     * 最后一列、列宽下限，都是文档模型对表格的约束（见 doc::shiftTableColumnBoundary）。
     * 拖之前各列的实际宽度取自排版产物 —— 自动列宽在文档里没有磅值。
     *
     * @param handle 表格身份
     * @param boundary 边界序号（1..列数）
     * @param dx_pt 位移（磅，向右为正）
     * @return true = 改成了
     */
    EditOutcome setTableColBoundary(uint64_t handle, int boundary, float dx_pt);

    /**
     * 拖一条行边界：row 是逻辑行号，dy 是磅位移。
     *
     * 高度从排版产物的实际值起算，不取行记录里的设定值：行高是"不小于"，字多的时候实际
     * 高度大于设定值，从设定值起算会让第一次拖动跳一下。
     *
     * @param handle 表格身份
     * @param row 逻辑行号
     * @param dy_pt 位移（磅，向下为正）
     * @return true = 改成了
     */
    EditOutcome setTableRowBoundary(uint64_t handle, int row, float dy_pt);

    /**
     * 同样的位移实际会挪多少：被下限挡住时小于指针位移。拖动过程中画指示线用。
     *
     * @param handle 表格身份
     * @param boundary 边界序号（1..列数）
     * @param dx_pt 指针位移（磅）
     * @return 实际位移（磅）；表或边界不存在时为 NaN
     */
    float tableColShift(uint64_t handle, int boundary, float dx_pt) const;

    /**
     * 行边界版本：实际会加高多少。
     *
     * @param handle 表格身份
     * @param row 逻辑行号
     * @param dy_pt 指针位移（磅）
     * @return 实际位移（磅）；表或行不存在时为 NaN
     */
    float tableRowShift(uint64_t handle, int row, float dy_pt) const;

    /**
     * 一个点上压着什么（右键菜单的判定）。
     *
     * 优先级是"最具体的那一个"：图片（行内原子，画在最上层）→ 控件 → 表格 → 正文。
     * 图片先在前面是因为它压在文字上：点图的一半在字上，用户要的是图。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return JSON（键见 docs/api/payloads.json 的 contextTarget）
     */
    std::string contextTargetJson(float x_pt_doc, float y_pt_doc) const;

    /**
     * 插入控件。
     *
     * @param spec 控件记录
     * @param label 控件内容
     * @return true = 插进去了
     */
    EditOutcome insertControl(const ControlSpec& spec, const std::string& label);

    /**
     * 删除控件：拆壳（保留内容）或连内容一起删。漏掉重排的症状是"控件没了，
     * 括号还画在画布上"。
     *
     * @param index 控件下标
     * @param keep_content true = 拆壳留内容
     * @return true = 删掉了
     */
    EditOutcome removeControl(int index, bool keep_content);

    /**
     * 改控件属性。hidden 会改呈现态的流结构（整棵摘除），所以这一次重排不能省。
     * 幂等（值没变）时返回成功但呈现一档为 None —— 白跑一次重排重绘会把探针
     * "一次操作重画了多少"的账弄脏。
     *
     * @param index 控件下标
     * @param prop 要改的运行时属性
     * @param value 新值
     * @return true = 改成了
     */
    EditOutcome setControlProp(int index, ControlProp prop, bool value);

    /**
     * Tab / Shift+Tab：把光标移到下一个（上一个）可编辑控件的起点。
     * 到头会绕回第一个 —— 表单里 Tab 就该是循环的。
     *
     * @param forward true = 下一个控件，false = 上一个
     * @return true = 落到了一个控件上
     */
    EditOutcome focusControl(bool forward);

    /**
     * Tab / Shift+Tab 的策略版：走模型层的能力表（edit_capability 的 tabFrom），
     * 到最后一个可编辑控件就放行（不消费该 Tab），不绕回第一个。
     *
     * 与 focusControl 的差别不只是循环与否：focusControl 认的是控件集合的区间起点，
     * 而 tabFrom 认的是"内容起点落在可编辑集合内"这个谓词 —— 于是"只读控件里嵌的
     * 可编辑控件"不会成为落点，反之亦然，两处口径不会各说各话。
     *
     * @param backward true = 反向（Shift+Tab）
     * @return true = 光标动了（到头时为 false，不消费这个 Tab）
     */
    EditOutcome tabCaret(bool backward);

    /**
     * 文档里一张图片的几何与状态：宿主定位选中框、算拖拽落点、读尺寸都用它。
     */
    struct ImageBox {
        /**
         * 文档顺序的下标（selectImage / resizeImage 收它）。
         */
        int index = -1;

        /**
         * 节点 id（编辑之后仍然有效）。
         */
        NodeId id = kInvalidNodeId;

        /**
         * 资源 id（文档里存的那一个）。
         */
        std::string resource_id;

        /**
         * 它落在哪几页（跨页时多段），页内磅。
         */
        std::vector<PageRect> rects;

        /**
         * 显示宽度（磅）。
         */
        float w_pt = 0.0f;

        /**
         * 显示高度（磅）。
         */
        float h_pt = 0.0f;

        /**
         * 像素在不在资源表里（不在时画面上是占位框）。
         */
        bool resource_ready = false;

        /**
         * 版式档位：0 行内、1 四周型、2 上下型、3 衬于文字下方、4 浮于文字上方。
         * 宿主菜单的回显读它。
         */
        int layout = 0;
    };

    /**
     * 图片上的一次命中。
     */
    struct ImageHit {
        /**
         * 图片下标；-1 = 没点到图片。
         */
        int index = -1;

        /**
         * 把手序号（0 左上、1 上、2 右上、3 右、4 右下、5 下、6 左下、7 左）；-1 = 点在图上。
         */
        int handle = -1;
    };

    /**
     * 注册一张图片的像素。文档只存资源 id，换台机器打开时由宿主重新注册。
     *
     * 重复注册同一个 id 表示"这张图换了"：资源版本上调，页位图因此重光栅 ——
     * 文档与页场景都没变，光栅签名里混了资源表的变更计数才判得出来。
     *
     * @param id 资源 id
     * @param width 像素宽
     * @param height 像素高
     * @param rgba 未预乘的 RGBA（行优先）
     * @param bytes 字节数（必须等于 width * height * 4）
     * @param error 写回失败原因（尺寸非法、字节数不符、超出上限）
     * @return true = 收下了
     */
    EditOutcome registerImage(const std::string& id, int width, int height, const uint8_t* rgba,
                              size_t bytes, std::string* error);

    /**
     * 删掉一张图片的像素。文档里对它的引用不变，画面上退回占位框。
     * @param id 资源 id
     * @return true = 真的删掉了一张
     */
    EditOutcome dropImage(const std::string& id);

    /**
     * 资源表里的张数与字节数（诊断与容量核算用）。
     * @return 张数
     */
    int imageCount() const;

    /**
     * 资源表占的像素字节数。
     * @return 字节数
     */
    size_t imageBytes() const;

    /**
     * 插图片。尺寸进格之前按格宽夹一次（见 clampImageToContainer）。
     * @param spec 图片记录
     * @return true = 插进去了
     */
    EditOutcome insertImage(const ImageSpec& spec);

    /**
     * 列出文档里全部图片（文档顺序）。
     * @return 每张图一条几何与状态
     */
    std::vector<ImageBox> images() const;

    /**
     * 命中：文档坐标（磅）落在哪一张图的哪一部分上。
     *
     * 把手优先于图身：把手有一半长在图外，点在图外那一半上时若判成"没点到"，
     * 边角就拖不动。返回的序号与绘制时用的是同一份几何（见 imageHandleCenters）。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return 命中的图片与把手；没点到图片时 index 为 -1
     */
    ImageHit imageAtPt(float x_pt_doc, float y_pt_doc) const;

    /**
     * 拖拽移动的起手判定：这一点按下去能不能开始拖、拖的是什么。
     *
     * 不吃坐标而吃已经算好的命中结果：按下那一刻的每一件事（能不能拖、要不要落光标、
     * 落在哪一格的边距带上）都是同一个瞬间的问题，命中只该算一次。分成两条命令问，
     * 宿主就先问一条、再问一条，两次往返之后才轮到落光标 —— 拖选与把手都来不及起手。
     *
     * @param p 命中出来的位置；para 为 -1 表示这一点没有文字落点（例如只命中了图）
     * @param img 同一时刻的图片命中（imageAtPt 的结果）
     * @return 0 不能拖 / 1 拖当前文字选区 / 2 拖已选中的那张图
     */
    int dragKindAt(FlowPos p, const ImageHit& img) const;

    /**
     * 选中一张图片（画面上出拖拽框与八个把手）。
     *
     * 图片选区与文本选区互斥：任何光标定位、选区改动、文档提交都会清掉它。
     * 只在文档模式放行 —— 表单与只读模式里点图片只是把光标落到它旁边。
     *
     * @param index 图片下标
     * @return true = 选中了
     */
    EditOutcome selectImage(int index);

    /**
     * 取消图片选中。拖拽框在瞬态层上，所以要重贴一次才消失。
     * @return true = 之前选中着一张
     */
    EditOutcome clearImageSelection();

    /**
     * 改尺寸。图片尺寸改的是行盒几何，整段与后续内容都要跟着动。
     * @param index 图片下标
     * @param w_pt 新宽度（磅）
     * @param h_pt 新高度（磅）
     * @param continue_run 拖拽的后续每一帧传 true；第一帧传 false
     * @return true = 改成了
     */
    EditOutcome resizeImage(int index, float w_pt, float h_pt, bool continue_run = false);

    /**
     * 拖动中的尺寸预览。只重贴瞬态层：页位图仍按缓存命中，不进重排。
     * @param index 图片下标
     * @param w_pt 预览宽度（磅）
     * @param h_pt 预览高度（磅）
     * @param handle 把手序号
     * @return true = 预览变了
     */
    EditOutcome previewImageResize(int index, float w_pt, float h_pt, int handle);

    /**
     * 丢掉拖动预览并让版面回到文档里的位置（取消拖动时用）。
     *
     * 拖动预览改的是版面本身（位移进了浮动图表），所以"丢掉预览"不是擦掉一个框，
     *   而是重排一次 —— 不重排的话图会停在松手前那一处，文档里却没有这个位移。
     * @return true = 确实有一份预览被丢掉
     */
    EditOutcome clearImagePreview();

    /**
     * 拖动浮动图的预览：图按位移跟手，不动文档、不重排。
     *
     * 浮动图不占行盒，拖动它可以只挪这一张图的绘制位置（文字保持松手前的位置），
     * 于是拖动期间没有一次整篇重排。松手由宿主发一次 moveImage 落到文档，届时才绕排。
     * 行内图不走这条路：它在文字流里，挪一下就要重排。
     *
     * @param index 图片下标
     * @param dx_pt 相对松手前位置的横向位移（磅）
     * @param dy_pt 同上，纵向
     * @return true = 预览变了（需要重画那一页）
     */
    EditOutcome previewImageMove(int index, float dx_pt, float dy_pt);

    /**
     * 一个控件的对外描述：类型、值、选项与策略。
     *
     * 它是"给宿主看的那一份"，不是模型：不含节点指针，也不含设计期属性的完整记录。
     * 值在这里是快照 —— 要改值走 setControlValue，改完再读一次。
     */
    struct ControlView {
        /**
         * 文档顺序下标（toggleControl / setControlValue 收它）。
         */
        int index = -1;

        /**
         * 节点 id（编辑之后仍然有效）。
         */
        NodeId id = kInvalidNodeId;

        /**
         * 业务编码。
         */
        std::string key;

        /**
         * 业务类型（text / number / radioButton / ...）。
         */
        std::string controlType;

        /**
         * 值形态。
         */
        ValueShape shape = ValueShape::Text;

        /**
         * 当前值（文本类的值在内容里，见 content）。
         */
        ControlValue value;

        /**
         * 内容的纯文本（文本类的值就是它；其余是显示文字）。
         */
        std::string content;

        /**
         * 提示文字（值非空时不显示；只读与打印态也不画）。
         */
        std::string placeholder;

        /**
         * 开边界与闭边界的显示文本（默认 "[" / "]"；空串 = 不画，但仍占一位）。
         *
         * 读数是给宿主回填属性面板、给判据断言"画的是这一串"用的。没有它，改了边界
         * 只能靠肉眼确认 —— 而宽度又与文本相关，像素断言说不出该多宽。
         */
        std::string boundary_open;

        /**
         * 闭边界的显示文本，口径同 boundary_open。
         */
        std::string boundary_close;

        /**
         * 内容不可编辑。
         */
        bool readonly = false;

        /**
         * 必填。
         */
        bool required = false;

        /**
         * 选项表（选择类与下拉；没有选项时为空）。
         */
        std::vector<ControlOption> options;

        /**
         * 下拉允许自由输入。
         */
        bool free_input = false;

        /**
         * 多选（复选 / 复选组）。
         */
        bool multi = false;

        /**
         * 单控件的标签（组控件为空：它的文案在选项表里）。
         */
        std::string label;

        /**
         * 互斥组名（空 = 不与任何人互斥）。
         */
        std::string group;

        /**
         * 选择类记号的颜色（alpha 0 = 跟随文字颜色）。
         */
        Color glyph_color;

        /**
         * 日期显示格式串（空 = 默认格式）。
         */
        std::string format;

        /**
         * 日期能选中哪些单位（位掩码，见 kDateUnitXXX）。
         */
        uint16_t date_units = kDateUnitsAll;
    };

    /**
     * 列出文档里全部控件（文档顺序）。
     * @return 每个控件一条描述
     */
    std::vector<ControlView> controlViews() const;

    /**
     * 改定义。选项表变短会让内容变短，整段与后续内容都要跟着动。
     * @param index 控件下标
     * @param patch 要改的项
     * @return true = 改了
     */
    EditOutcome setControlSpec(int index, const ControlPatch& patch);

    /**
     * 改值，并按新值重建显示内容。
     * @param index 控件下标
     * @param value 新值
     * @return true = 改了
     */
    EditOutcome setControlValue(int index, const ControlValue& value);

    /**
     * 切换第 option 个选项（单控件传 -1）。互斥与多选规则在命令层落地。
     * @param index 控件下标
     * @param option 选项下标；单控件传 -1
     * @return true = 改了
     */
    EditOutcome toggleControl(int index, int option);

    /**
     * 文档坐标（磅）落在某个组控件的第几个选项上。
     *
     * 只回答"点了哪个选项"：控件本身由 hitTestPt 的归属给出。不在组控件上时返回 -1。
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return 选项下标；不在组控件上为 -1
     */
    int controlOptionAtPt(float x_pt_doc, float y_pt_doc) const;

    /**
     * 同上，但落点已经由调用方量好（命中测试的同一次结果）。
     *
     * 宿主一次点击只会做一次命中：再来一次坐标查询等于把命中测试整个跑两遍。
     * @param f 落点（全局流位置）
     * @return 选项下标；不在组控件上为 -1
     */
    int controlOptionAtPos(FlowPos f) const;

public:

    // 判据与诊断面：自审、探针与诊断面板要的读数。
    // 这一段不是宿主 API：宿主拿不到稳定承诺，改形状时只同步 web/src/diag.ts 与判据那一侧。
    //   wasm 侧也只留一条 auditCall（见 wasm_main.cpp），不逐项导出 —— 逐项导出会让审计
    //   函数与宿主命令在导出面上平级，读代码时分不出哪个能进产品。
    // 自审的分工在逐条注释里：它们两两之间有"谁能抓到谁的错"的依赖，删掉任意一条都会让
    //   某一类错误重新变成无人看守。

    /**
     * 帧自审：把当前这一帧与"整帧重画一遍"的结果逐字节比，返回
     * {"diff":N,"frameW":..,"frameH":..,"box":[x0,y0,x1,y1]}。
     * diff > 0 就等于"增量路径漏掉了什么"（典型：某个旧表单标记没擦干净）。
     * 跑完顺便把这一帧修成真值。理由见 engine.cpp 的实现。
     *
     * @return {"diff":N,"frameW":..,"frameH":..,"box":[x0,y0,x1,y1]}
     */
    std::string auditFrameJson();

    /**
     * 内容自审：不含瞬态的窗口拼装 == 从零重来吗？返回
     * {"diff":N,"frameW":..,"frameH":..,"box":[x0,y0,x1,y1]}。
     *
     * 与 auditFrameJson 分工：两条都差 ⇒ 内容画错了；只有帧那条差 ⇒ 瞬态叠错了。
     *   它比的是"页位图按窗口拼起来"的那一层：清页缓存、重画、逐字节比。
     *   拼装本身错（页落到错的槽、窗口顺序反了）只有这一条照得出来 —— 帧自审读的
     *   是同一份拼装，两边会一起错。
     * 跑完顺便把画面修成真值（与 auditFrameJson 同一口径：自审不掩盖问题）。
     *
     * @return 同上形状的 JSON（不含瞬态的那一层）
     */
    std::string auditBaseJson();

    /**
     * 页自审：把第 @p page 页从零光栅一遍，与缓存里那一份逐字节比，返回
     * {"diff":N,"w":..,"h":..,"box":[x0,y0,x1,y1],"cached":0|1}。
     *
     * 为什么要有这一条：页缓存一旦写错，"增量帧 == 整帧重画"照样可能全绿 ——
     *   两条路径读的是同一份缓存。这里的参照物是"绕过缓存重新光栅"，
     *   与 auditLayout 用"不用缓存的全量重排"当参照是同一个手法。
     * 页不在缓存里（被淘汰）时返回 diff = -1，不做假绿。
     *
     * @param page 页号
     * @return {"diff":N,"w":..,"h":..,"box":[..],"cached":0|1}；页不在缓存里时 diff = -1
     */
    std::string auditPageJson(int page);

    /**
     * 排版自审：用"不用缓存的全量重排"做一份对照，与当前排版结果逐字段比对。
     *
     * 理由与 auditFrameJson 相同：增量的正确性由"与全量一致"定义，而不是由"看起来对"
     *   定义。逐字段而不是只比行数：增量最典型的错法是"少排了一段"或"前缀多留了一段"，
     *   两者都只差几行。
     *
     * @return 不符项数（0 = 一致）
     */
    int auditLayout();

    /**
     * 同上的 JSON 版，供宿主取证（含两侧规模、首个不符位置与两个耗时）。
     *
     * @return 两侧规模、首个不符位置与两个耗时
     */
    std::string auditLayoutJson();

    /**
     * 表格结构自审：格声明的块区间是否自洽。
     *
     * 为什么不并进 auditLayout：那一条比的是"增量排版与全量排版"，两边吃的是同一份
     *   块流与表结构，结构本身坏了它照样全绿 —— 一格连一个块都不剩时，两边都排不出
     *   那一格的行盒，逐字段比对完全一致。而"格没有块""块没有结束标记"这类损坏恰恰是表格
     *   编辑最典型的失败方式：后果是那一格连行盒都没有，光标点不进去，画面上只是少了几行字。
     *
     * 查五条：格至少一个块；格的块区间在表内；同表的格互不重叠、跨表只能严格包含；
     *   格里的块都有结束标记；格行列跨度不越界。块的归属由这份区间反推，不存在第二份
     *   记录可对照 —— "块说在格里而格没认领"在结构上不成立。
     *
     * @return 各项计数与首个出问题的格
     */
    std::string auditTablesJson() const;

    /**
     * 结构快照：块流（每块的流起点与跨度）与每张表的格（行列、跨度、占哪几个块）。
     *
     * 测试用它把"第二个表格第二行第二列"翻译成流位置 —— 位置由引擎给，调用方不自己
     * 累加。它只投影排版已经算好的那三份记录（块流、LayoutTable::cells、块↔格索引），
     * 不新增任何概念：块给 flow / span，格给行列与它占哪些块，两者一拼就是"这一格的
     * 内容从哪到哪"。
     *
     * 不给"行 → 格"的嵌套树：格自己带着 row，按 row 分组是读的一侧的事；在这里再存
     * 一棵树就是同一件事的第二份记录，两者可以互相矛盾。
     *
     * @return blocks（流起点与跨度）与 tables（行列、格、跨度、块区间）两段 JSON
     */
    std::string docTreeJson() const;

    /**
     * 控件自审：上一次导出控件时被跳过的跨度数量，返回 {"diff":N}。
     *
     * 恒为 0 才说明"文档里的控件"与"控件表里的控件"一一对应；非 0 意味着某个控件静默
     *   消失了 —— 它还在文档里，但括号、可编辑判定与宿主看到的清单里都没有它，而这条
     *   路径不报错。撤销、改定义、重建投影之后都值得看一次。
     * 与其余几条一样把结果放进 diff：调用侧按"diff 是否为 0"统一判，不另开一条分支。
     *
     * @return {"diff":N}，N = 被跳过的跨度数
     */
    std::string auditControlsJson() const;

    /**
     * 字形页索引自审：逐页验"二分出来的区间"与"全篇筛一遍"是否给出同一批字形。
     *
     * 为什么要单开一条：绘制侧改成按页二分之后，auditBaseJson 变得盖不住它了 ——
     *   那条是"强制从零重画再与现在比"，而重画走的是同一条二分路径，两边错得一样，
     *   逐字节比照样全绿（这正是本条存在的理由：同一个代码路径当判据必然恒绿）。
     * 判据取双向：区间内每个字形的 page 必须等于该页（不漏），并且全篇里属于该页的
     *   字形数必须等于区间长度（不多不少）—— 只查前者会漏掉"区间里混进别页"，
     *   只查后者会漏掉"区间错位但长度对"。
     * 没有比对对象时返回空结果（diff 0、checked 0），不做假绿。
     *
     * @return 逐页的比对结果（diff 与 checked）
     */
    std::string auditGlyphPagesJson() const;

    /**
     * 投影自审：拿一次全量投影做对照，与当前增量产物逐字段比对。
     *
     * 名称保留 auditCompile 是为了宿主诊断接口稳定；这一层已没有编译。
     * 与 auditLayout 同一个理由：投影这一层的增量正确性由"与全量一致"定义。
     * 只比段数看不出来 —— 增量最典型的错法是"某一段的产物还是旧的"，
     * 而段数、行数全都对得上。没装载过文档时返回 0：那时没有可比的东西。
     *
     * @return 不符项数（0 = 一致；没装载过时为 0）
     */
    int auditCompile() const;

    /**
     * 同上的 JSON 版：给出本轮实际投影耗时与一次全量投影耗时，两者同源。
     * 这是"增量到底省了多少"的唯一证据 —— 没有分母的耗时数说明不了任何事。
     *
     * @return 本轮编译耗时与一次全量编译的耗时
     */
    std::string auditCompileJson();

public:

    // 宿主 API（续）：诊断面之后回到产品命令。

    /**
     * 插入一枚制表符原子：在光标处插（有选区时替换选区），宽度由排版按段落的制表位
     * 与默认间隔算出。光标落在原子之后。
     *
     * @return true = 插了
     */
    EditOutcome insertTab();

    /**
     * Tab 缩进：在光标处插入一枚制表符（与 insertTab 同一条路径）。
     * Shift+Tab 反缩进：删掉光标前紧邻的制表符原子，否则删最多 tab_spaces 个连续空格。
     * 不做"跳到下一个字段"：Tab 在正文编辑器里表示制表符 / 缩进，换字段用鼠标点。
     *
     * @return true = 插了
     */
    EditOutcome indent();

    /**
     * 反缩进。
     *
     * @return true = 删了
     */
    EditOutcome outdent();

    /**
     * 诊断：把模式、控件树、每个控件的区间与矩形块数摊平。
     *
     * @return 可读文本
     */
    std::string describeControls() const;

    /**
     * 一次命中的结果。
     *
     * 四个值本来就可空，但写成出参之后调用处只剩一串 nullptr —— "这一处只要位置"与
     *   "这一处还要归属"在源码上长得一样，而传错一个位置（把格段号塞进行别那种）编译器
     *   完全不报。收成返回值之后，要哪几项由读的字段决定。
     */
    struct HitResult {
        /**
         * 落点（流位置）。
         */
        FlowPos pos = 0;

        /**
         * 落点归属：控件下标；不在控件里时是 LineBox::kInlineOffsetOuter。
         */
        int owner = -1;

        /**
         * 折行处的行别：点下一行行首时大于 0，不带回去会画到上一行行尾。
         */
        int line_aff = 0;

        /**
         * 落在格子的边距带上时这一格的段号，否则 -1。
         */
        int cell_para = -1;

        /**
         * 点落在正文上（页间空隙且不夹时为假）。
         */
        bool ok = false;
    };

    /**
     * 反查：文档坐标（磅）→ 落点 + 归属 + 行别 + 格段号；点落在页间空隙时 ok 为假。
     *
     * 文档坐标以第 0 页顶边为原点 —— 与"窗口开在哪一页"无关，也与画布怎么摆无关。
     *
     * 边距带 = 格边框到文字左沿之间那一条：点这里选整格，点字上是文字光标。
     *   空格没有文字可挡，整格都是边距带 —— 点空格的任何位置都选中这一格。
     *   给段号而不是流区间：一格的身份是它占的块区间，空格的流区间退化成一个点，
     *   与下一格的第一段共用同一个流位置（见 CaretResolver::CellBlocks）。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @param clamp 落在页外或页间空隙时是否夹到最近的页边（拖选那一路要，单击那一路不要）
     * @return 命中结果；ok 为假时其余字段没有意义
     */
    HitResult hitTestPt(float x_pt_doc, float y_pt_doc, bool clamp = false) const;

    /**
     * 按点选整格（三击的入口）：点在格里的任何位置都选中这一格。
     *
     * 单击的"整格"只发生在格左侧的边距带上（见 hitTestPt 的 out_cell_para）—— 那是一条
     * 独立的操作线；三击则是用户明确说"我要这一格"，点字中间也算。点不在表格里返回假。
     *
     * @param x_pt_doc 文档坐标 x（磅）
     * @param y_pt_doc 文档坐标 y（磅）
     * @return true = 选好了（点不在表格里为 false）
     */
    EditOutcome selectCellAtPt(float x_pt_doc, float y_pt_doc);

    /**
     * 窗口的横向像素：与页同宽（页在窗口里只纵向排列）。
     *
     * @return 窗口的横向像素（与页同宽）
     */
    int frameWidth() const;

    /**
     * 窗口像素的大小（字节）。
     *
     * 只做乘法，不拼图：调用方（statsJson 每份状态都带一格）问的是"多大"。
     * 窗口像素本身只由 assembleWindow 拼，那一份只服务审计。
     *
     * @return 窗口像素的大小（字节）
     */
    size_t frameBytes() const;

    /**
     * 第 page 页"画到画布上应该是什么"的像素（页内坐标，RGBA），零拷贝视图。
     *
     * 内容（页位图）是纯的，光标与选区是瞬态 —— 后者不写进页位图，而是在这里现场合成：
     *   把页位图拷进单页导出图，再叠上这一页的瞬态矩形。于是"擦旧光标"不需要记账，
     *   下一次导出从干净的页位图重来，可写的只有页位图这一份真相。
     * 页上没有瞬态时直接给页位图本身（省掉一页 3.5 MB 的拷贝）。只在"这一页在缓存里、
     *   且像素还作数"时给得出来；刻意不在内部补光栅 —— 那会把字形账算到一次读命令头上。
     *
     * @param page 页号
     * @return 这一页的字节数；拿不出来时为 0
     */
    size_t pageBytes(int page) const;

    /**
     * 与 pageBytes 同一份像素的指针（见那一条的说明）。
     *
     * @param page 页号
     * @return RGBA 像素；拿不出来时为 nullptr
     */
    const uint8_t* pagePixels(int page) const;

    /**
     * takePendingRects 的 JSON 版（宿主与探针取证用）。
     *
     * @param page 页号
     * @return 矩形数组的 JSON
     */
    std::string takePendingRectsJson(int page);

    /**
     * 有累积脏矩形的页号（升序）。读后不清，清零发生在 takePendingRects。
     *
     * 与 pagesWrittenThisFrame() 的区别：那一份是"这一拍写过哪几页"，这一份是"还欠哪几页
     * 没贴" —— 贴完（取过矩形）的页从这里消失。
     *   矩形是累积的 —— 某一拍的 present 可能根本没被宿主消费（窗口平移、页面不可见），
     *   那些矩形会留到下一拍。按本拍清单贴就会永久漏掉那几块，
     *   症状是屏幕上留几十像素的旧光标。
     *
     * @return 还欠着没贴的页号（升序，读后不清）
     */
    std::string pagesPendingBlitJson() const;

    /**
     * 内容底边（窗口像素）：最后一行墨迹的底，再加一个下边距。
     *
     * 连页模式下宿主拿它当滚动高度 —— 分页下滚动高度是"页数 x 步距"（页是实在的），
     *   连页下没有页可数，只有内容。分页下这个值同样成立（页号 x 条带高 + 行底），
     *   只是没人用它。
     *
     * @return 内容底边（窗口像素）
     */
    int contentBottomPx() const;

    /**
     * 排版与呈现的账（上一次 relayout / present 的结果）。
     *
     * @return 排版与呈现的账
     */
    const EngineStats& stats() const;

    /**
     * 编辑那一侧的账（文档规模、重排段数、上屏面积、光标读数）。
     *
     * @return 编辑那一侧的账
     */
    const EditStats& editStats() const;

    /**
     * 排版产物（行盒、字形、每段切片）。审计与判据读它。
     *
     * @return 排版产物
     */
    const LayoutResult& layout() const;

    /**
     * 字体库（可写）：装载字体走这一条。
     *
     * @return 字体库（可写）
     */
    FontLibrary& fonts();

    /**
     * 只读视图。保存要用它：saveDocument() const 里得把字体下标翻成文件名，而那份查询
     * 不改库里的任何东西。
     *
     * @return 字体库（只读）
     */
    const FontLibrary& fonts() const;

    /**
     * 已注册的字体清单，宿主按它填字体下拉框、按名字选字体。
     *
     * 名字由字体文件自己给（族名 / PostScript 名），不由宿主声明 —— 声明的那一份迟早
     * 与文件对不上，而"界面上写着思源黑体、排出来是别的字体"没有任何报错。
     *
     * @return JSON 数组，每项 { index, family, postScript, file, lazy }
     */
    std::string fontsJson() const;

    /**
     * 诊断用：把当前光标的行盒几何、簇表、命中结果摊成可读文本。
     *
     * @return 可读文本
     */
    std::string describeCaret() const;

private:

    // 内部面：宿主调不到的命令与读口。
    //
    // 公开段只剩宿主门面：wasm 导出包装真正调到的那些。这里的方法由公开命令、其他成员
    // 或 EditHost 回调调用 —— 放进公开段就多一个绕过重排的入口，\"页面没更新\"这类问题
    // 便没有任何判据照得住。

    /**
     * 持有中的文档。引擎只认这一条装载入口，所以它一直有效（未装载时是一份空修订）。
     *
     * @return 持有中的修订（未装载时是一份空修订）
     */
    const doc::Doc& document() const;

    /**
     * 重算查找命中：文档内容、编辑模式或页眉页脚变了就重新算一遍（当前下标归 -1）。
     */
    void ensureFindMatches() const;

    /**
     * 重算命中高亮的几何矩形：排版代号或密度变了就重新算一遍。
     */
    void ensureFindRects() const;

    /**
     * 切到命中所在的流并选中它。
     *
     * @param index 命中下标
     * @return true = 切过去并选中了
     */
    bool gotoFindMatch(int index);

    /**
     * 页眉页脚的一条流显示在哪一页（变体第一次被页用的那一页）。
     *
     * @param story 流
     * @return 页号（0 起）
     */
    int findStoryPage(doc::StoryId story) const;

    /**
     * 一条流在这一页显不显示（正文恒真；页眉页脚看这一页取哪个变体）。
     *
     * @param story 流
     * @param page 页号
     * @return true = 显示
     */
    bool findStoryOnPage(doc::StoryId story, int page) const;

    /**
     * 第 index 处命中的起始页。
     *
     * @param index 命中下标
     * @return 页号（0 起）
     */
    int findMatchPage(int index) const;

    /**
     * 落点处实际生效的字符格式（字形真正用的那一份），JSON 文本。
     *
     * 值来自排版产物里覆盖落点的那个 run，所以它与画面上看见的逐字一致（不是再算一遍）。
     * @return 标记的 JSON；落点不在任何段里时为空对象
     */
    std::string effectiveFormatAtJson() const;

    /**
     * 第 para 块内容起点的流位置 / 它占的位数。越界时给 0。
     *
     * 对外只给这两个读数，不给数组：调用方拿数组就会有人按下标扫一遍，那是 O(n) 的隐藏
     * 代价；而"块的位置"本来就该由这一对读数表达。
     *
     * @param para 段号（块下标）
     * @return 块内容起点的流位置；越界时为 0
     */
    FlowPos blockFlowStart(int para) const;

    /**
     * 第 para 块在流里占几个位置（= 文本码点数 + 控件边界数）。
     *
     * @param para 段号（块下标）
     * @return 位数；越界时为 0
     */
    int blockFlowSpan(int para) const;

    /**
     * 落光标的唯一实现：定位、扩展、Tab / 焦点跳转都走它。
     *
     * 三件收尾每一条都不能漏，所以只写一次：清图片选区（"删的是哪一段"要有唯一答案）、
     *   按新的括号计划收口（占位改行宽，要重排）、扩展时重算整格粒度。
     *
     * 从这里再分出去的入口只剩两处差异，且都是策略而不是收尾：用户落点要夹屏障
     *   （setCaretAtPosition），宿主程序化落点不夹（setCaretAtPositionPlain）。
     *
     * @param flow 目标流位置
     * @param extend true = 只搬焦点端（拖选 / Shift）
     * @param line_aff 行别（-1 = 按位置推）
     * @return false = 没有可写的位置（未装载、没有流）
     */
    bool placeCaretAtFlow(FlowPos flow, bool extend = false, int line_aff = -1);

    /**
     * 选区两端的位置。
     * @returns 选区
     */
    TextSelection selectionPositions() const;

    /**
     * 反算一张图相对锚段第一行行顶与内容区左边的偏移（行内 -> 浮动时用）。
     *
     * 反算的目标是"位置不动"：改环绕方式只该改文字的流法，不该让图跳到段首。
     * @param id 图片节点
     * @param rects 它当前的几何（页内磅，images() 里那一条）
     * @param dx 写回横向偏移（磅）
     * @param dy 写回纵向偏移（磅）
     * @return 反算成功
     */
    bool floatOffsetsFor(NodeId id, const std::vector<PageRect>& rects, float* dx, float* dy) const;

    /**
     * 光标位置（派生）= 光标的流位置。整格选区时它是焦点那一格的末尾
     * （插入点不跟着鼠标在格内跑）。
     *
     * @return 全局流位置
     */
    FlowPos caret() const;

    /**
     * 光标当前的归属（-1 = 不在任何控件里；LineBox::kInlineOffsetOuter = 在所有控件之外）。
     * 由 focus 投影出来的段内流位置直接查，不是独立状态。
     *
     * @return 控件下标；-1 = 不在任何控件里
     */
    int caretFieldHint() const;

    /**
     * 光标此刻的流位置（派生）。整格选区时它是钉住的那一格末尾，与 caret() 同源。
     *
     * @return 光标的全局流位置
     */
    FlowPos caretFlowPos() const;

    /**
     * 光标落在哪一块（派生，块号是数组下标，不是位置）。
     * @return 块号
     */
    int caretBlock() const;

    /**
     * 某个流位置落在哪一块（派生）。
     * @param flow 全局流位置
     * @return 块号
     */
    int blockForFlow(FlowPos flow) const;

    /**
     * 某个流位置在本块内的码点序号（派生，块内下标不是位置）。
     * @param flow 全局流位置
     * @return 块内码点序号
     */
    int cpAtFlow(FlowPos flow) const;

    /**
     * 光标此刻是不是一个可插入位置 —— 它决定画不画那根竖线。
     *
     * 选区与光标是两件事：选区可以盖住只读区（核对上文、复制），光标不能停在打不进字的
     * 地方。表单模式只认可编辑集合内的位置（含"只读控件里嵌可编辑控件"那一档交集），
     * 只读模式一个都不认。它只回答"画不画"，位置本身由 confineCaret 收束。
     *
     * @return true = 光标该画出来
     */
    bool caretInsertable() const;

    /**
     * 这一拍到底画不画光标（相位、可插入位置、图片选区三件事的交集）。
     *
     * 单独成一处是因为它有两个读者：呈现时的瞬态层与编辑账（探针读 caretVisible）。两处
     * 各写一份的话，"账上说画了、画面上没有"迟早分叉。
     *
     * @return true = 这一拍该画
     */
    bool caretShown() const;

    /**
     * 某个流位置落在哪个控件的内容区间里。嵌套时取最内层 —— 起点最大者，同起点取跨度短者。
     *
     * @param f 流位置
     * @return 控件下标；-1 = 不在任何控件的内容里
     */
    int innermostControlAt(FlowPos f) const;

    /**
     * 某个流位置能不能放插入点（与光标此刻在哪儿无关）。
     *
     * 除了"停得住"，还要求那里是作者打得了字的位置：选择类控件的内容是投影，
     *   三档模式里都拒绝写入。
     *
     * @param f 流位置
     * @return true = 可以放插入点
     */
    bool insertableAtFlow(FlowPos f) const;

    /**
     * 某个流位置停不停得住 —— 光标能落在这里、竖线画得出来。
     *
     * 与 insertableAtFlow 的差别只有一个：不要求写得了。选择类控件的内容可停不可写，
     *   光标进得去、看得见，键入被拒。
     *
     * 表单模式要求落在某个控件的内容区间里，而且那一层的祖先链上既没有业务只读的、
     *   也没有"内容只是投影"的；文档模式没有限制；只读模式一个位置都不认。
     *
     * @param f 流位置
     * @return true = 可以停在这里
     */
    bool stoppableAtFlow(FlowPos f) const;

    /**
     * 这个控件的内容是不是作者打的字（值在内容里）。
     *
     * 值在记录上的控件（选择类、下拉、日期）内容只是投影：删除要整块、打不进字、
     *   Tab 也不跳过。这三件事按值形态判，不占用 read_only —— 那个位留给业务只读，
     *   两者混用会让"设了只读"与"内容只是投影"分不开。
     * @param index 控件下标
     * @return true = 内容可编辑（值不在内容里时为 false）
     */
    bool controlContentEditable(int index) const;

    /**
     * 光标的侧别（派生）：在它那个码点偏移上跨过了几枚边界括号（0 = 在所有括号之前）。
     * 与 caret() 合起来才是光标的完整位置 —— 同一个偏移上可能有好几个插入点
     * （控件之前 / 进入控件 / 内容末尾 / 控件之后），光有偏移表达不了。
     * 它是段内流位置与码点偏移的差，而两者都由 focus 投影 —— 这一路没有中间状态，
     * 所以不可能与光标位置不同步。这就是它取代 caret_side_ 与 caret_side_at_ 那两个
     * 字段的理由（那两个字面量天然可能失配，才需要失效标记兜）。
     *
     * @return 光标侧别（这一处跨过了几枚括号）
     */
    int caretSide() const;

    /**
     * 撤销栈里还有几步。宿主用它做禁用态，判据用它验"一次拖拽只留一步"。
     * @return 步数
     */
    int undoDepth() const;

    /**
     * 选区 → 页面坐标矩形（跨行拆、跨页分段）。空选区是空的 —— 没有选区就没有要画的。
     *
     * 只返回落在页范围 [first_page, first_page + count) 里的那部分；count <= 0 表示不限页。
     *
     * 为什么要能限页：整篇选中的矩形条数是"文档行数"这个量级（2000 段 ≈ 4000 条），
     *   而呈现与状态推送每拍都要过一遍。不限页时，全选之后每一拍都要造 4000 条矩形、
     *   把它们全刻进擦除清单、再逐条混合一遍 —— 其中九成以上落在当前窗口之外，
     *   画不到也擦不着（量到的是单线程宿主 present 从 3.6 ms 涨到 9.8 ms，
     *   Worker 宿主每拍状态消息里那一份 197 KB）。
     *   限页之后这两笔都只随"看得见的行数"走，与选区多大无关。
     *
     * @param first_page 窗口首页
     * @param count 这一批要保证新鲜的页数
     * @return 落在窗口内的选区矩形
     */
    std::vector<PageRect> selectionRectsIn(int first_page, int count) const;

    /**
     * 整篇的选区矩形。判据与审计用它（要看"选区到底盖了多少行"），
     * 呈现与状态推送不要用它 —— 用 selectionRectsIn。
     *
     * @return 整篇的选区矩形（判据与审计用）
     */
    std::vector<PageRect> selectionRects() const;

    /**
     * 这条表格结构命令现在做不做得成。
     *
     * 与 tableOp 同一条判定：模式、光标在不在表里、结构上的前置条件都算。宿主据此置灰，
     *   不必自己重算"只剩一行不能删"那几条 —— 重算出来的那一份迟早与引擎分叉。
     * @param op 动词
     * @return true = 现在执行会成功
     */
    bool canTableOp(TableOp op) const;

    /**
     * 把显示尺寸按落点所在的单元格限宽。
     *
     * 落在格里的图按版心宽度排会横穿整张表（宿主只知道版心，格宽是排版算出来的）。
     *   超出时按比例缩到格宽，保持高宽比；高度是自动的时候不必改它，由排版按比例推。
     *
     * @param spec 调用方给的图片记录
     * @return 可能被收窄的记录（不在格里、或本来就不超宽时原样返回）
     */
    ImageSpec clampImageToContainer(const ImageSpec& spec) const;

    /**
     * 收起尺寸预览（松手、换选区、文档提交时都要收）。
     * @return true = 收掉了一份确实存在的预览
     */
    bool clearImageResizePreview();

    /**
     * 拖动预览期间这一张图的有效位置：叠加瞬态位移。
     *
     * 绘制、命中、选中框与自审都从这一处取位置 —— 各写一份的话，拖动中框会与图错开。
     * @param pf 已放置的浮动图
     * @param x 出参：有效左沿（页内磅），可为空
     * @param y 出参：有效上沿（页内磅），可为空
     */
    void imagePreviewPos(const PlacedFloat& pf, float* x, float* y) const;

    /**
     * 拖动预览的瞬态位移（绘制输入与命中测试共用同一份，见 floatPreviewPos）。
     *
     * @return 预览位移
     */
    FloatPreview floatPreview() const;

    /**
     * 结构索引自检：表/格/槽/控件跨度的下标都在范围内。
     * @returns true = 索引自洽
     */
    bool structureIndexValid() const;

    /**
     * 几何：同一份行盒几何的正反查
     * 正查：(段, 偏移) → 页面坐标下的光标矩形（磅）
     *
     * @param out 写回值
     * @return true = 找到了行盒
     */
    bool caretRectPt(Rect* out) const;

    /**
     * 任意 Position 的页面矩形（磅）。
     * @param pos 位置
     * @param page_out 写回页号
     * @param out 写回矩形
     * @returns true = 找到了行盒
     */
    bool caretRectFor(const Position& pos, int* page_out, Rect* out) const;

    /**
     * 窗口的纵向像素：窗口页数 x 步距。
     *
     * @return 窗口的纵向像素（窗口页数 x 步距）
     */
    int frameHeight() const;

    /**
     * 把窗口内各页拼进 @p out。@p with_transient 为假时只拼内容（审计用）。
     *
     * @param with_transient true = 连光标与选区一起拼
     * @param out 拼到这里
     */
    void assembleWindow(bool with_transient, Bitmap* out) const;

    /**
     * 自上次取走以来写过这一页的矩形（页内像素坐标）。读后清零。
     *
     * 口径是"这一页上画出来的东西真的变了的地方"：内容重光栅（整页或行带）+ 瞬态
     *   （光标 / 选区）的新旧矩形。窗口平移不算 —— 页像素一个字节都没动，只是落点变了，
     *   把它算进来会让"换窗"退化成整窗重传。
     *
     * @param page 页号
     * @return 自上次取走以来写过这一页的矩形（读后清零）
     */
    std::vector<Rect> takePendingRects(int page);

    /**
     * 全文码点总数（不含块间分隔）
     *
     * @return 全文码点数
     */
    size_t documentCodepoints() const;

    /**
     * 全文非空白码点数（界面上那个"字数"）。
     *
     * 空白不计（见 isSpaceCodepoint），控件内容与表格里的字都算 —— 它们就是流里的文字。
     * @return 字数
     */
    size_t documentWordCount() const;

    /**
     * 这个落点能不能插入（策略层的唯一判定）。
     *
     * 判据拿它问"这一段允许编辑吗"：表单模式、只读控件、结构锁定这些规则只住在策略层，
     *   宿主与键盘路径都不能自己判。产品面不导出。
     * @param f 落点（全局流位置）
     * @return 判定结果（allowed 为假时带拒绝原因）
     */
    doc::EditCheck policyAtFlow(FlowPos f) const;

    /**
     * 这段区间能不能删（策略层的唯一判定）。
     *
     * @param from 区间起点（全局流位置）
     * @param to 区间终点（全局流位置）
     * @return 判定结果（allowed 为假时带拒绝原因）
     */
    doc::EditCheck policyErase(FlowPos from, FlowPos to) const;

    /**
     * 撤销与重做共用的状态恢复序列。
     *
     * 取修订、重建投影、标脏排版、恢复选区与图片选中、重算括号计划、跟着文档换页度量。
     * 这七步对两个方向完全一致，只有取哪一份修订不同 —— 分成两份实现时，任何一步只改
     * 一侧都会让"撤销对、重做错"，而这类不对称只在来回操作时才显形。
     *
     * @param redo true = 重做，false = 撤销
     * @return true = 真的换了一份修订
     */
    bool restoreFromSession(bool redo);

    /**
     * 这个流位置是不是落在"光标屏障"控件的内容里（四种选择控件）。
     *
     * 与 capability 里的同名判断分工不同：那边收一份调用方的流索引（给命令层用），
     * 这里用引擎自己的那一份（给光标收约束用），两者口径必须一致。
     */
    bool barrierAtFlow(FlowPos f) const;

    /**
     * 包住 f 的那个屏障控件的整块区间（含两枚括号）。
     *
     * 光标被屏障挡住时要贴到块的外面，而"外面"只能由整块区间的两端给出：
     * 内容区间的两端仍在块里。
     *
     * @param f 流位置
     * @return 屏障区间；空 = f 不在任何屏障控件里
     */
    std::optional<FlowSpan> barrierSpanAt(FlowPos f) const;

    /**
     * 把光标收进可插入位置（表单模式的落点规则）。
     *
     * 目标落在控件之外时夹回"移动之前所在控件"的内容区间，视觉上就是停在字段边界上；
     * 夹不进去（移位之前就不在任何字段里）就整下不动。程序化定位不经过这里。
     *
     * 文档与只读模式不夹：那里处处可停，选择类控件的标签也一样 —— 它只是打不进字。
     *
     * @param before 这一步移动之前的流位置
     * @return true = 光标位置真的变了
     */
    bool confineCaret(FlowPos before);

    /**
     * 拖选第一次搬焦点端时，把锚端放回按下那一刻的位置。
     *
     * 表单模式下焦点端会被夹回可编辑的字段，锚端不受这一夹：从选择类的标签上按下往右拖，
     * 选区就该从那个字开始。待定值只用一次，被改短之后已不在内容里的就丢掉。
     */
    void applyDragAnchor();

    /**
     * 按显示名单摆块流的行内对象表（全部显示，或只留原子）。幂等，每次 relayout 之前调用。
     *
     * 筛落在 BlockStream 另算的对象表上，块流本身不拷 —— 被筛掉的括号要能回来，
     * 靠的就是全量那份没动。产出端暂时还是引擎：只有它知道编辑模式与显示开关，
     * 也就知道哪些字段要显示括号。
     */
    void syncInlineObjects();

    /**
     * 编辑类入口的统一收尾：先让光标回到可见相位，再重绘。
     *
     * 闪烁可能正停在隐藏半拍，此时 editStats.caretVisible 为 false，宿主会走补救路径
     * 再 present 一次。把"编辑后光标可见"这条不变量落在引擎里，该路径就不会被触发。
     */
    void repaintAfterEdit();

    /**
     * 一份修订装上之后的公共收尾：换会话、复位光标、清页缓存、投影、整篇标脏。
     * 直接装入修订与打开 JSON 两条路都走它 —— 两条路的收尾必须是同一份。
     */
    void installDocument(doc::Doc doc);

    /**
     * 文档第一节记的纸张与页边距，尚未与配置装配。
     *
     * 只在文档显式写过纸张时给出（纸张与页边距都是默认值等于没写过 —— 序列化那边
     * 也是这么判的）—— 否则每一份没提纸张的文档都会把宿主设好的页度量冲掉。
     *
     * @returns 写过时是文档的页度量（continuous / slab_pt 仍是默认值）；否则为空
     */
    std::optional<PageMetrics> documentPageMetrics() const;

    /**
     * 文档里记了纸张就按它排版：配置只是"还没有文档时的初始值"。
     *
     * 提交、撤销与重做都只改文档，页度量必须在这一步跟上，否则屏幕按新纸、文档按旧纸。
     *
     * @returns true = 页度量变了（调用方要整篇标脏）
     */
    bool adoptPageFromDocument();

    /**
     * 按当前修订重算产物：投影出块流与控件跨度，再把流索引、位置与控件视图带上。
     * 隐藏控件的可见性口径按当前编辑模式取（见 flowVisibility）。
     */
    void rebuildProjection(const doc::BlockDamage* dmg = nullptr);

    /**
     * 光标落基的四个读数：两端各自的段号与段内流位置。
     *
     * 它们必须按"旧基"算出来 —— 也就是在块起点被这一轮投影覆盖之前。做成参数而不是让
     * 收尾自己现取：现取时新起点已经在位，读出来的段内位置是"新基上的同一个数字"，
     * 含义完全变了（症状是重建之后选区整体平移）。
     */
    struct CaretRebase {
        /**
         * 锚端的段号。
         */
        int anchor_para = 0;

        /**
         * 锚端的段内流位置。
         */
        int anchor_rel = 0;

        /**
         * 焦点端的段号。
         */
        int focus_para = 0;

        /**
         * 焦点端的段内流位置。
         */
        int focus_rel = 0;
    };

    /**
     * 按旧基读一次落基读数。必须在重建块流之前调。
     * @return 两端的段号与段内位置
     */
    CaretRebase readCaretRebase() const;

    /**
     * 重建的收尾：流索引、块位置的前缀和、控件视图。
     *
     * 控件跨度由投影给（它走树时记下的），存在 StructureIndex 里 —— 见 exportControls。
     * @param vis 隐藏控件的可见性口径
     * @param rebase 落基读数（旧基上取的，见 readCaretRebase）
     */
    void finishRebuildProjection(FlowVisibility vis, const CaretRebase& rebase);

    /**
     * 隐藏控件的可见性口径。编译与流索引必须同源（非编辑模式下隐藏的子树整棵摘除），
     * 所以只在这里取一次，两个入口都用它。
     */
    FlowVisibility flowVisibility() const;

    /**
     * 撤销上限（会话要的那个数）。配置里的 0 是"不限制"，与"不留历史"不是一回事。
     */
    int undoLimit() const;

    /**
     * 写出去时的字体身份。保存文档与复制片段共用一份 —— 两处各写一遍，等于让"同一张脸"
     * 有了两种说法，而两边看起来都成功。
     * @return 字体下标到字体身份的回调
     */
    doc::SerializeOptions fontWriteOptions() const;

    /**
     * 读进来时的字体反查，与 fontWriteOptions 同一个顺序（PostScript 名 → 族名 → 文件名）。
     * @return 字体身份到本机下标的回调
     */
    doc::DeserializeOptions fontReadOptions();

    /**
     * 从投影给出的跨度建控件集合。
     *
     * 跨度是投影走树时记下的（起止块号与段内码点，见 doc::ControlSpan），业务标识与锁定态
     * 就在节点载荷里 —— 所以这一层不再扫块流的对象表，也不再对每个控件 findNode 一次。
     * 两边各算一遍的代价不只是慢：区间一旦分叉，界面上只表现为"某个字段锁不住"或"括号画在
     * 别处"，而两份产物各自看都"对"。
     *
     * @param spans 投影给出的控件跨度（文档顺序）
     * @return 被跳过的跨度数；非 0 表示有控件没能进表（见 auditControlsJson）
     */
    int exportControls(const std::vector<doc::ControlSpan>& spans);

    /**
     * 选区矩形（页内像素坐标，与 caretRectPxOf 同口径）。只取落在页范围
     * 页范围 [first_page, first_page + count) 里的那部分；count <= 0 表示不限页。
     * 页内坐标 + 页号是这一层唯一的口径：窗口位置由宿主按 (页号 x 步距) 加回去，
     *   引擎不再产生任何"窗口内偏移"（那种数一旦跨层就会与窗口首页的取值挂钩）。
     */
    std::vector<PageRect> selectionRectsPxIn(int first_page, int count) const;

    /**
     * 光标矩形（页内像素坐标，出参 @p page 给它是哪一页）。caret_visible 为 false
     * 或找不到行盒时返回零矩形、@p page = -1。
     */
    Rect caretRectPx(int* page) const;

    /**
     * 光标所在页（绝对页号；-1 = 找不到行盒）。
     * 窗口化之后这是必需的一个数：宿主拿它决定窗口该锚在哪、输入法框摆在哪。
     */
    int caretPage() const;

    /**
     * 统一呈现入口：按窗口逐页光栅 + 记瞬态矩形，不产生整窗帧。
     */
    void presentInternal(int first_page, int count);

    /**
     * "页位图上画出来是什么"的签名：换缩放、换页度量、换底色、换图片像素都算一次变化。
     * 签名一变，全部页位图作废（判据在 PageCache::fresh / usable）—— 新增光栅相关配置项时
     * 只要加进它，不必维护一张"记得清缓存"的清单。
     * @return 签名
     */
    uint64_t rasterSignatureNow() const;

    /**
     * 文档里的图片节点，按文档顺序。按修订代号缓存 —— 命中测试每次按下与拖动都会问它，
     * 而一次走树在两千段的文档上是几十微秒，拖选时按帧计就是白花的。
     * @return 图片节点 id（文档一改就重建）
     */
    const std::vector<NodeId>& imageNodeIds() const;

    /**
     * 撤销/重做之后把"选中的是哪张图"放回去：节点还在就重新选中，已删掉就什么都不做。
     *
     * 撤销改尺寸之后图仍该是选中的（否则拖动框消失、文本光标冒到图右边），而恢复选区
     * 那一步会清掉图片选中 —— 这一处把那个副作用按需抵消。
     * @param id 撤销之前选中的图片节点
     */
    void restoreImageSelection(NodeId id);

    /**
     * 这一页上的图片拖拽框与把手（页内像素矩形）。没选中图片、或不在文档模式时为空。
     * @param page 页号
     * @param out 写回矩形（追加前会清空）
     */
    void collectImageUi(int page, std::vector<Rect>* out) const;

    /**
     * 这一页现在该叠哪些覆盖项（页内像素坐标）。presentInternal 按页算差集、导出按页取用。
     */
    void collectTransient(int page, OverlayScene* out) const;

    /**
     * 记一笔"这一页上的这块变了"（累积到 takePendingRects 被取走为止）。
     *
     * @param page 页号
     * @param r 页内像素矩形
     */
    void notePageDirty(int page, const Rect& r);

    /**
     * 一帧的脏区账：面积之和 + 窗口坐标下的并集盒。
     *
     * 口径是"要重传多少像素"，与宿主真正要贴的东西一致。并集盒用布尔而不是
     *   负宽度哨兵：空集的 x1 是 -1，直接 min/max 会把它算进去。
     */
    struct FrameDirty {
        /**
         * 脏矩形面积之和（像素）。
         */
        long long px = 0;

        /**
         * 并集盒左边界（窗口坐标，像素）。
         */
        float ux0 = 0.0f;

        /**
         * 并集盒上边界。
         */
        float uy0 = 0.0f;

        /**
         * 并集盒右边界。
         */
        float ux1 = -1.0f;

        /**
         * 并集盒下边界。
         */
        float uy1 = -1.0f;

        /**
         * 这一拍有没有记过任何一块（空集的并集盒没有意义，靠它区分）。
         */
        bool any = false;
    };

    /**
     * 一帧的六个计时点。
     *
     * 命名按"这一段做完了什么"而不是 t1/t2：上报的字段是 paint_pre / paint_swap /
     *   paint_transient / paint_overlay / paint_ledger / paint_report，两边的名字要对得上，
     *   否则改一处字段就会把耗时算到别的段里，而面板上只是数字挪了个位置。
     */
    struct FrameTiming {
        /**
         * 进函数那一刻。
         */
        Clock::time_point t0 = Clock::now();

        /**
         * 窗口夹取与光栅签名算完。
         */
        Clock::time_point setup_end;

        /**
         * 逐页场景 + 光栅 + 淘汰做完。
         */
        Clock::time_point raster_end;

        /**
         * 覆盖层差集做完。
         */
        Clock::time_point overlay_end;

        /**
         * 脏区账记完。
         */
        Clock::time_point ledger_end;

        /**
         * 光标与表单读数取完。
         */
        Clock::time_point caret_end;
    };

    /**
     * 记一笔脏矩形：面积、窗口坐标下的并集盒、这一拍写过哪几页。
     *
     * @param led 这一帧的账
     * @param page 页号
     * @param r 页内脏矩形（设备像素）
     * @param first_page 窗口的第一页
     * @param step 一页跨的像素（页高 + 页间隙）
     */
    void noteFrameDirty(FrameDirty* led, int page, const Rect& r, int first_page, int step);

    /**
     * 这一拍场景是否可复用的输入键（缩放 / 模式 / 控件只读态 / 浮动图预览）。
     *
     * 光标闪烁只改覆盖层，不该重新哈希整页的字形 —— 它走的是不进这个键的那条路。
     */
    uint64_t sceneInputKey(const RenderInput& in) const;

    /**
     * 逐页把窗口内的内容画新：场景可复用就复用，否则重光栅那一条带。
     */
    void rasterWindowPages(int first_page, int count, uint64_t scene_key, const RenderInput& in,
                           FrameDirty* led);

    /**
     * 覆盖层差集：这一页该叠的矩形与上一拍记下的那份一比，变了的记脏。
     */
    void syncOverlayLayers(int first_page, int count, FrameDirty* led);

    /**
     * 光标与表单那一组读数（一次算完，避免同一帧里的数来自两个状态）。
     */
    void recordCaretStats();

    /**
     * 缓存里这一页的像素可读吗：有条目、签名与尺寸对得上。
     *
     * 它不判断内容是否最新 —— 那是 PageCache::fresh 的事；查询类入口只要求
     * “不给一份过期的像素”。
     */
    bool pageBitmapUsable(int page) const;

    /**
     * 摆一份绘制输入：把绘制要用到的只读指针、模式与本节水印收成一个结构。
     *
     * 填它的只有这一处，读它的只有 page_marks.cpp 那一族 —— 绘制因此不再认识引擎的成员。
     * @returns 绘制输入（指针指向引擎成员，生命周期到下一次重排）
     */
    RenderInput renderInput();

    /**
     * 把这一页光栅进缓存。整页光栅时可同时把绘制指令记进场景；分带光栅不记。
     * @param page 页号
     * @param band 只光栅这条带；空 = 整页
     * @param scene 记录目标；可为 nullptr
     */
    void rasterPageInto(int page, std::optional<Band> band, PageScene* scene);

    /**
     * 这一页"画到画布上应该是什么"：有瞬态时把内容 + 瞬态合成进一页的导出图。
     * 返回 nullptr 表示这一页拿不出来（不在缓存里或已过期）。
     */
    const uint8_t* pageDisplayPixels(int page) const;

    /**
     * 缓存淘汰：窗口内的页一律留下，窗口外按距离由远及近释放到容量以内。
     */
    void trimPageCache(int first_page, int count);

    /**
     * 把排版结果里的规模数搬进 stats_（页数、行数、字形数、段数）。
     */
    void syncStatsFromLayout();

    /**
     * 标记"从第 para 段起需要重排"（取最小值，一次操作跨多段也只需一次标记）。
     * 凡是改段内容或改段数的入口都要调它，否则增量会拿旧前缀去接新后缀。
     *
     * 它只说起点：右端当成"一直脏到末尾"。知道右端时用 markLayoutDirtyRange。
     */
    void markLayoutDirty(int para);

    /**
     * 标记 [lo, hi) 这一段需要重排。hi 是新版（重排后）块坐标里的右端、不含。
     *
     * 右端不是可有可无的细节：后缀复用要知道"被换掉的是几段"才能把后缀接回去。没有右端时
     * 它只能按前后段数差反推，而那个反推假定一次提交只在一处动段落标记 —— 撤销一批跨段的
     * 编辑不满足（一批步骤可以是"删选区 + 插入 + 改格式"，损伤区间比段数差宽得多）。
     * 多报右端是安全的（多排几段没变的内容），少报会让后缀断在错的地方，而错位是静默的。
     */
    void markLayoutDirtyRange(int lo, int hi);

    /**
     * 全量记号：段数、页度量、控件集合这类"影响面不可定位"的改动用它。
     * 与 markLayoutDirty(0) 的区别在于它禁止走后缀复用快路：整篇都脏时
     * 后缀该不该变是不知道的（页宽变了、段数变了），只有重排一遍才算数。
     */
    void markAllLayoutDirty();

    /**
     * 单轮排版：正文与页眉页脚按当前修订与脏段排一遍，不含域缓存求值与再迭代。
     */
    void relayoutOnce();

    /**
     * 按这一轮排版结果给全部域求值并写回缓存（不产生编辑步骤）。
     *
     * 只把缓存真的变了的域写进修订（经 Session::adoptDerived 换掉当前修订）；有变化
     *   返回 true，调用方据此重新投影并再排一轮，迭代上限由 relayout 的循环把住。
     *
     * @return true = 至少一个域的缓存变了、当前修订已换成带新缓存的树
     */
    bool evaluateFieldCaches();

    /**
     * 重建页眉页脚的六组片段。不动正文排版：片段与正文是两条流，改一条不该排另一条。
     */
    void refreshHeaderFooter();

    /**
     * 片段内容或节记录变了之后的统一收尾：重建片段、按新范围决定要不要整篇重排、重绑视图。
     *
     * 所有改页眉页脚的入口都调它，不要在调用方各补一遍 —— 漏掉哪一步的表现都是
     *   "页眉改了而画面或正文落位不动"。
     */
    void syncFragmentsAfterChange();

    /**
     * 页眉页脚变高（或变矮）之后，正文的可排范围跟着变，整篇的断页位置全挪。
     *
     * 只做记号、不重排：调用它的地方自己决定什么时候排（relayout 内部再调一次会重入）。
     * 范围没变时什么都不做 —— 改页眉里的一个字不该触发正文重排。
     *
     * @returns true = 范围变了，调用方要整篇重排
     */
    bool markBodyDirtyIfBandsChanged();

    /**
     * 文档坐标 → (页号, 页内磅)，按当前编辑流的口径。
     *
     * 页眉页脚是"每一页都有一份"的内容，但只有钉住的那一页可交互（见坐标契约）。
     *   所以片段流只认钉住的那一页，其余页上的页眉只是画出来的副本 —— 点在副本上
     *   不该在页眉里落点，否则用户在第 3 页点了一下，光标出现在第 1 页的页眉里。
     *
     * @param y_pt_doc 文档坐标（纵向，磅）
     * @param page 写回页号（0 起）
     * @param local_y 写回页内磅（已减片段的落页位移）
     * @return false = 这个坐标不属于当前流
     */
    bool activePageRef(float y_pt_doc, int* page, float* local_y) const;

    /**
     * 按损伤区间标脏：从区间起点排起，右端给后缀复用当"被换掉几段"用。
     *
     * 区间右端可能落在文档末尾之外（尾部整段删掉时 lo == hi == 块数）：那时没有"新的脏段"，
     * 但旧排版多出来的尾巴必须截掉 —— 从最后一段起排就把它截掉了。
     */
    void markLayoutDirtyForDamage(const doc::BlockDamage& dmg);

    /**
     * 括号占位计划变了（编辑模式切换、控件集合替换）时标脏。
     * 只标到"最靠前的那个控件所在段"：占位只插在控件边界所在的段里，
     * 更靠前的段排版结果不变。没有控件时不动 —— 那时占位集合恒为空。
     */
    void markLayoutDirtyForBrackets();

    /**
     * 控件列表里最靠前的段下标；没有控件时返回 -1。
     */
    int minControlParagraph() const;

    /**
     * 脏区起点对齐到表格边界：from 落在某张表里时，返回这张表（最外层）的起始段。
     *
     * 表格的行高要等一整行的所有格都排完才结算，格内还可能嵌着表 —— 从中途续排会丢掉
     * "已经排到第几行、这一行已经多高"这些上下文，产出的几何与全量重排不一致。从表的
     * 起始段续排则是自然的：表上下文从零建立，与全量走同一条路。
     */
    int tableAlignedFrom(int from) const;

    /**
     * 脏区右端对齐到整张表的末尾：右端落在表里（或者后缀首段已经又落回同一张表）时，
     * 把脏区扩到那张最外层表的最后一段之后。
     *
     * 表的行高要等一整行的所有格都排完才结算，所以"排到一半的表"是个中间态 ——
     * 既不能平移（行片段还没结算），也不能把后缀接在它后面。脏区只要擦着表，就得把整张表
     * 包进来。左端由 tableAlignedFrom 对齐，两端一起构成"表永远整张在脏区一侧"这条不变式。
     *
     * @param to 脏区右端（新版块坐标，不含）；< 0 或 >= 块数时原样返回（那是"排到末尾"）。
     * @return 右端的新值；没有表格输入时原样返回。
     */
    int tableAlignedTo(int to) const;

    /**
     * 从第 from 段起（含）覆盖到的表格数。
     *
     * 表格是原子重排单位，所以"这一段之后有几张表"就是"这一轮要重排几张表"：
     * 脏区起点已经由 tableAlignedFrom 对齐到表头，从它往后数不会数到半张表。
     *
     * @param from 起始段号；0 表示整篇
     * @return 覆盖到的表格数
     */
    int tablesFrom(int from) const;

    /**
     * 把当前排版结果截断到第 para 段之前：丢掉 [para, ...) 的行盒、字形与切片，
     * 保留 [0, para) 原样，供 layoutDocumentRange 从 para 续排。
     * para <= 0 时清空整个结果。
     *
     * 表格的绘制几何一起丢：起始段 >= para 的那些 PlacedTable 属于被丢掉的那一半。
     * 不丢的话，续排重新 openTable 会再 push 一条，同一张表就有两份几何（一份是旧的）。
     */
    void truncateLayoutAt(int para);

    /**
     * 后缀复用的三种结局。
     * 三种都要求脏段自身的排版已重做完，差别只在后缀要不要动。
     */
    enum class SuffixReuse {
        None,       // 复用不成立，调用方走常规续排（从脏段排到末尾）
        Unchanged,  // 后缀一个字节都不用动（续排状态逐位相同）
        Shifted,    // 后缀按片段重新分页（行结构变了，断行结果不重算）
    };

    /**
     * 后缀复用：只重排脏区，然后试着不动后缀或按片段重排后缀。判据两级 —— 同状态
     * （后缀逐位相同，整块搬回）与片段重分页（只有块轴起点变）。后缀里可以包着表，但表只能
     * 整张在脏区里或整张在复用区里：遇到第一张表就把复用截断在表头，剩下的从那张表续排
     * （表的行高靠结算、跨页靠切片）。
     *
     * @param dirty_count 脏区在新版里占几段（右端见 markLayoutDirtyRange）
     * @param relaid_paragraphs 出参：脏区在新版里占几段
     * @param cut 出参：复用只到第 cut 段之前（后缀第一张表，或段数）
     * @param cut_state 出参：cut 那一处的续排状态；cut < 段数时续排从它开始
     * @return None 时后缀未被动过（调用方可以安全走续排），其余两种排版已完成
     */
    SuffixReuse trySuffixReuse(int from, int dirty_count, int* relaid_paragraphs, int* cut,
                               ReflowState* cut_state);

    /**
     * 编辑标记此刻画不画：档位不是"不显示"，而且不在只读态（只读是呈现态，标记会被印出来）。
     *
     * 光栅签名混的是这一位而不是档位 —— 切只读不改内容，只有签名能让页位图作废。
     */
    bool marksShown() const;

    /**
     * 光标 / 编辑模式动过之后调用：括号占位计划变了就重排。
     * 传的是改动之前的 bracketPlanId()。All 档下它恒为常数 →
     * 光标在同一/不同字段间移动都不会重排（"光标移动 = 真增量"的地基）。
     */
    void relayoutIfBracketPlanChanged(int prev_plan);

    /**
     * 占位计划从 prev 换到 cur 时标脏（prev / cur 是 bracketPlanId 的取值）。
     * 两个字段各自的段跨度取凸包；不是具体字段时退回 markLayoutDirtyForBrackets。
     */
    void markLayoutDirtyForBracketPlans(int prev, int cur);

    /**
     * 这一段内容所在的最内层那一格（连它所属的表一起给出）。不在表格里返回空。
     *
     * 与 cellFlowRangeAt 同一把尺子（最短区间 = 最内层），只是把"哪一格"也交出去 ——
     * 跨行拖选要按行列取矩形包络，光有流区间是取不出来的。
     */
    const LayoutCell* layoutCellAt(int para, const LayoutTable** table_out = nullptr) const;

    /**
     * 一张表当前各列的实际宽度（磅，按网格列序）。
     *
     * 取自排版产物：grid_cols 为空（自动列宽）时文档里没有磅值，只有排版算过之后才有。
     *
     * @param handle 表格身份
     * @param widths 写回各列宽度
     * @return true = 这张表已排进版面
     */
    bool tableColWidthsOf(uint64_t handle, std::vector<float>* widths) const;

    /**
     * 一行当前的实际高度（磅）。分页切开的几段加起来。
     *
     * @param handle 表格身份
     * @param row 逻辑行号
     * @param h_pt 写回高度
     * @return true = 这一行已排进版面
     */
    bool tableRowHeightOf(uint64_t handle, int row, float* h_pt) const;

    /**
     * 重建结构索引（控件区间与段到格）。
     */
    void rebuildStructureIndex();

    /**
     * 一格的内容流区间（左闭右开）。空格子或坐标与块表对不上时返回空。
     *
     * @param c 这一格
     * @return 区间 [首块起点, 末块末端)；空 = 空格子或坐标与块表对不上
     */
    std::optional<FlowSpan> cellFlowRangeOf(const LayoutCell& c) const;

    /**
     * 拖选 / Shift 扩展之后重算选区粒度：两端落在两个不同的格里就是单元格选区。
     *
     * 为什么放在引擎而不是宿主：这是"选区盖住了什么"的判断，与表格结构有关，而宿主手里
     * 只有命中测试的落点。放在引擎里还有一条好处 —— 拖选、Shift 加方向键、程序化扩展
     * 走的是同一条判定，不会出现"拖行、按方向键不行"。
     *
     * 两端都在同一个格（或有一端不在格内）时不吸附，仍是文字选区：格内把字选到最后一个
     * 不该整格反白 —— 那是两套操作，不是粗细两档。
     *
     * 选中的是两格之间的矩形（行包络 x 列包络），不是"首格首到末格末"那条流区间：
     * 文档顺序是逐行的，按流区间取会把两端那两行里没选中的格一起反白（跨行就整行）。
     */
    void syncCellSelection();

    /**
     * 表格自审的分项计数（判据见 auditTablesJson 的五条）。逐项分开记是为了取证：
     * 同一条判据下，"某格没有块"与"块没有结束标记"是两种完全不同的坏法。
     */
    struct TableAudit {
        /**
         * 扫过的格数。
         */
        int cells = 0;

        /**
         * 一个块都没有的格（这种格没有行盒，光标进不去）。
         */
        int empty_cell = 0;

        /**
         * 块的区间越出块表。
         */
        int bad_range = 0;

        /**
         * 两个格认领同一块（同表）。
         */
        int overlap = 0;

        /**
         * 格里的块没有结束标记。
         */
        int block_without_mark = 0;

        /**
         * 跨度越出表的尺寸。
         */
        int bad_span = 0;

        /**
         * 首个出问题的格（跨表连续编号）；-1 = 没有。
         */
        int first_cell = -1;

        /**
         * 各类不符之和。
         * @return 不符合项总数
         */
        int total() const {
            return empty_cell + bad_range + overlap + block_without_mark + bad_span;
        }
    };

    /**
     * 表格自审的分项计数。
     *
     * @return 各项计数与首个出问题的格
     */
    TableAudit auditTablesDetail() const;

    /**
     * 本次排版要吃的浮动图表：拖动预览中返回叠加过位移的副本，其余时候返回编译产物。
     * @returns 浮动图表（引用，生命周期到下一次排版）
     */
    const std::vector<LayoutFloat>& floatsForLayout();

    /**
     * 拖拽改尺寸时的预览（瞬态，不进文档）。
     *
     * 为什么不在拖动过程中真的改尺寸：每一帧都提交一次会重排 + 重光栅该页，放大图时
     *   肉眼可见地卡。拖动只画框（这一份几何），松手才发一次真实的 resizeImage。
     * 只对选中的那一张有意义；松手、换选区、文档提交都清掉。
     */
    struct ImagePreview {
        /**
         * 预览中的图片节点（kInvalid = 没有预览）。
         */
        NodeId id = kInvalidNodeId;

        /**
         * 预览的显示尺寸（磅）。
         */
        float w_pt = 0.0f;

        /**
         * 同上，高度。
         */
        float h_pt = 0.0f;

        /**
         * 正在拖的把手序号（0 左上顺时针）：决定预览框往哪个方向长。
         */
        int handle = -1;

        /**
         * 拖动移动的横向瞬态位移（磅）。改尺寸预览不用这一项。
         */
        float dx_pt = 0.0f;

        /**
         * 同上，纵向。
         */
        float dy_pt = 0.0f;

        /**
         * 这一次预览是否已经由排版吃进去了。
         *
         * 拖动浮动图走的是"真重排"：位移写进排版输入，placed_floats 就是预览位置 ——
         *   绘制、命中、选中框全读那一边，不能再叠一次位移（叠两次图会飞出一倍远）。
         *   改尺寸预览则是"只画框不动版面"，那一份仍然靠叠加。
         */
        bool placed = false;
    };

    /**
     * 与光栅后端有关的、只能设一次的那些参数（目前是 Skia 的字形缓存预算）。
     *
     * 为什么要有这么一个"懒做一次"的入口，而不是塞进某个"引擎初始化"：宿主没有初始化
     *   这一步 —— 它是 g_engine.fonts().addFaceFromMemory(...) 直接装字体，装完就开始用，
     *   摆在那里一次都不会执行（预算写成 48 MB，面板读回来仍是默认的 2 MB）。
     *   present 与预热是所有宿主都必经的两条路，而它们又都在"要光栅字形"之前，
     *   所以放在那儿是唯一保证生效的位置。
     */
    void ensureRenderSetup();

    /**
     * 把两份视图摆给它们各自的类：位置解析读 PositionView，命令层读 EditView。
     *
     * 只在文档重建之后与重排之后各摆一次就够：视图里存的是这些容器的地址，而容器都是引擎的
     * 成员、不换对象（重建是 assign、重排是就地改），地址一直有效。
     * 谁要是把某个容器换成了另一个对象（move 走、重新 new），这里就是唯一的失效点。
     */
    void refreshViews();

    /**
     * 实现面的类型。只有 engine 层的 .cpp 能看见它的定义（engine_impl.h）。
     */
    struct Impl;

    /**
     * 唯一的状态句柄。成员类型在头里不可见，所以每次访问多一层解引用 —— 这是隔离的代价。
     */
    std::unique_ptr<Impl> impl_;
};

// 序号就是协议：宿主按整数发命令，枚举一改就会静默错位。这三条把它变成编译错误。
static_assert(static_cast<int>(EditorEngine::TableOp::InsertRowAbove) == codes::kTableOps[0].code,
              "TableOp 的首项与 codes::kTableOps 不一致");
static_assert(static_cast<int>(EditorEngine::TableOp::RemoveTable) == codes::kTableOps[8].code,
              "TableOp 的末项与 codes::kTableOps 不一致");
static_assert(codes::kTableOpCount == 9, "codes::kTableOps 的项数与 TableOp 不一致");

}  // namespace heditor
