/**
 * 引擎的实现面：宿主看不见的那一半。
 *
 * 为什么要有这一个文件：engine.h 是对外契约，只能 include 下层的 api 头；但引擎的成员是
 *   PageCache / LayoutResult / EditCommand 这类具体类型，而 C++ 要求成员的类型定义在类
 *   定义处可见。不隔开的话，每个 include engine.h 的编译单元都要解析十几个内部头，
 *   "只导出契约"就成了一句空话。
 *
 * 隔开的办法是 pimpl：engine.h 里只有一个不完整类型和一个 unique_ptr，真正的成员定义在
 *   这里。代价是每次访问多一层解引用，收益是 engine.h 不再泄漏任何内部类型。
 *
 * 这个头不进 api/：只有 engine 层的 .cpp 能 include 它。
 */
#pragma once

#include "core/engine/api/engine.h"

#include <array>

#include "core/engine/block_stream.h"
#include "core/engine/caret.h"
#include "core/engine/control_geometry.h"
#include "core/engine/control_spans.h"
#include "core/engine/document_session.h"
#include "core/engine/edit_command.h"
#include "core/engine/image_store.h"
#include "core/engine/page_cache.h"
#include "core/engine/page_scene.h"
#include "core/engine/render_input.h"
#include "core/engine/structure_index.h"

#include "core/compile/api/compile_result.h"
#include "core/compile/api/project.h"
#include "core/layout/api/layout.h"

namespace heditor {

/**
 * 引擎的全部状态与那条"把步骤落到修订上"的出口。
 *
 * 为什么由它实现 EditHost 而不是门面：命令层的 EditView.host 指向的是这个对象，宿主拿到的
 *   EditorEngine 里没有虚表；门面只做转发，不承担回调。
 */
struct EditorEngine::Impl : public EditHost {
    /**
     * 命令层的步骤出口：把整批步骤落到修订上，再把产物按新修订重算出来。
     *
     * 重编译是必须的而不是图省事：块流、流索引、块起点、来源身份、控件集合全是修订的派生量，
     *   少重建任何一个，下一轮就会拿旧修订的位置去对新修订的块。失败时状态一个字节都不动 ——
     *   会话层保证"被拒的编辑不占撤销栈"，这里再保证产物不跟着半途改。
     *
     * @param steps 这一批步骤
     * @param dirty_para 起始脏段（-1 = 整篇重排）
     * @param selection_before 编辑前的选区
     * @param selection_after 编辑后的选区
     * @param merge 与上一次提交的关系
     * @param story 这批步骤的流位置属于哪条内容流
     * @return false = 这一步没做成
     */
    bool commitSteps(std::vector<Step> steps, int dirty_para, Range selection_before,
                     Range selection_after, doc::MergeRun merge, doc::StoryId story) override;

    /**
     * 这条流的那份片段；正文、或者还没有内容时为空。
     * @param story 流
     * @return 片段；正文为 nullptr，没有内容时指向一份空片段
     */
    const HfFragment* fragmentOf(doc::StoryId story) const;

    /**
     * 换一条编辑流：保存当前光标，摆上目标流的光标，再按新流重绑视图。
     *
     * 只在"目标流有内容"时成立 —— 没有内容的流连一个位置都没有，进不进去都没有含义。
     * @param story 目标流
     * @return true = 换过去了
     */
    bool setStory(doc::StoryId story);

    /**
     * 门面。Impl 调公开入口（重排、呈现）时经它转回去。
     */
    EditorEngine* owner = nullptr;

    /**
     * 页位图缓存与脏矩形账（页格、光栅签名、"哪几块像素变了"）。
     *
     * 缓存是唯一的像素存放处，脏矩形与像素分开存活：像素长期留着，脏矩形只活到宿主取走
     * 那一刻。两者放在一起，是因为它们的失效条件只由"画出来是什么"决定。
     */
    PageCache pages_;

    /**
     * 本拍光栅出来的账。字形只画进页位图，所以这几个数由
     * drawPage 累加，呈现末尾一次性上报；自审路径传空出参，不污染它们。
     */
    int raster_glyphs_ = 0;

    /**
     * 本拍"取字形包围盒"花掉的毫秒（记账用，不进像素）。
     */
    double raster_glyph_bounds_ms_ = 0.0;

    /**
     * 本拍铺面积花掉的毫秒。
     */
    double raster_fill_ms_ = 0.0;

    /**
     * 本拍画字形花掉的毫秒。
     */
    double raster_glyph_ms_ = 0.0;

    /**
     * 生效中的配置（整份替换由 setConfig 做）。
     */
    EngineConfig cfg_;

    /**
     * 字体库（字体链、字脸与字形缓存）。
     */
    FontLibrary fonts_;

    /**
     * 块流与它的派生量。同长同序由 BlockStream 的收口保证：块流只能经 project 更新
     * （投影与换账是同一步），筛过的对象表只能经 setFilter 摆。
     *
     * 从这里到 structure_ 是编译产物的唯一一份。视图（PositionView / EditView /
     * RenderInput）与排版只借这些容器的地址，内容一个字节都不拷 —— 所以没有"两处要同步"
     * 的问题，换一轮投影只换内容、不换容器。
     */
    BlockStream stream_;

    /**
     * 表格结构。
     */
    std::vector<LayoutTable> tables_;

    /**
     * 投影槽位。
     */
    std::vector<doc::Slot> slots_;

    /**
     * 块历史：来源身份与样式版本，重建投影时用来复用未改动的块。
     */
    doc::BlockHistory block_history_;

    /**
     * 结构索引：控件、格与块的归属关系。
     */
    StructureIndex structure_;

    /**
     * 文档（唯一真相）：一份修订加一条历史。投影产物都是它的派生量，
     * 没有第二份可写的树 —— 编辑只产步骤，产物每轮由新修订重算。
     */
    DocumentSession session_;

    /**
     * 装载时给的样式表（命名段样式 / 字符样式）。
     */
    StyleSheet sheet_;

    /**
     * 装载过文档没有（setDocument 置位）。没装载过时没有树、没有流、也没有事务栈 ——
     * 编辑入口一律拒绝，审计入口报"没有可比的东西"，而不是拿一棵空树去编出 0 段来。
     */
    bool loaded_ = false;

    /**
     * 浮动图的排版输入（编译产物）。非空时排版只能整篇重排 —— 浮动框的纵向位置取决于
     * 它前面排了多高，续排拿不到那个上下文（见 layoutDocumentRangeWithTables 的 floats）。
     */
    std::vector<LayoutFloat> floats_;

    /**
     * 叠加了拖动位移的那一份浮动图表（只在拖动浮动图时有内容）。
     *
     * 排版吃的是它，于是 placed_floats 直接就是预览位置 —— 文字当场绕开，不用等松手。
     *   复制一份而不是就地改 floats_：后者是编译产物，取消拖动要恢复原样。
     */
    std::vector<LayoutFloat> floats_preview_;

    /**
     * 控件集合下标 → 控件的节点 id（导出时按同一顺序建）。
     */
    std::vector<NodeId> control_node_ids_;

    /**
     * 产物的 owner（节点 id）→ 控件集合下标。导出时一并建好，命中测试与编辑归属
     * 靠它把句柄翻译成本层对外的口径。
     */
    std::unordered_map<NodeId, int> owner_index_;

    /**
     * 控件几何的只读视图（控件集合 + 排版 + owner 索引三者一起看）。
     *
     * 它不存状态，只存三个指针，所以与 owner_index_ 一起在 refreshViews 里绑一次就够 ——
     * 那三个容器的地址是稳定的，换的是内容。
     */
    ControlGeometry control_geometry_;

    /**
     * 图片资源表（宿主注册的像素）。文档只存 id，这里存字节。
     */
    ImageStore images_;

    /**
     * 图片节点表与它对应的修订代号。
     */
    mutable std::vector<NodeId> image_ids_;

    /**
     * image_ids_ 是按哪一版修订算出来的。
     */
    mutable uint64_t image_ids_gen_ = 0;

    /**
     * image_ids_ 算过没有（代号初值 0 与会话的初值撞车，单靠代号分不出"没算过"）。
     */
    mutable bool image_ids_valid_ = false;

    /**
     * 选中的图片（kInvalid = 没选中）。
     *
     * 它是一份对象选区，与文本选区互斥：光标一动、选区一改、文档一提交就清掉 ——
     * 两套选区同时存在的话，"按删除键删的是哪一段"没有答案。
     */
    NodeId image_sel_ = kInvalidNodeId;

    /**
     * 按下那一刻落在屏障里的位置（-1 = 没有）。
     *
     * 光标不能停在控件里，但选区可以从里面起手：按下的那一点先记下来，等拖选第一次搬
     * 焦点端时把它放回锚端，选区才从按下的那个字开始，而不是从控件边界开始。
     * 只活到那次搬运为止；别的光标写入都会清掉它（见 confineCaret）。
     */
    FlowPos drag_anchor_ = -1;

    /**
     * 当前预览。
     */
    ImagePreview image_preview_;

    /**
     * 树口径的流索引。可见性与编译同一处取（编辑态是设计态，呈现态摘掉隐藏子树），
     * 于是"块流里数得到的东西"与"流位置里数得到的位数"始终是同一份文档的两种说法。
     *
     * 它是派生量：树一改就过期，所以只在重建块流时一起重建，不单独维护。用 optional
     * 而不是常驻对象，是因为 FlowIndex 没有默认构造 —— 它一造出来就要一棵树。
     */
    std::optional<doc::FlowIndex> flow_;

    /**
     * 整篇排版结果。
     */
    LayoutResult layout_;

    /**
     * 当前编辑的内容流（正文 / 页眉页脚）。视图、块流与排版按它选 —— 流位置只在这条流里
     * 有意义，三者必须说的是同一条。
     */
    doc::StoryId story_{};

    /**
     * 片段流钉在哪一页（进入时正文光标所在的那一页）。页眉内容每一页都有，光标只能有一份。
     */
    int story_page_ = 0;

    /**
     * 每条流自己的光标状态（七槽，见 storySlot）。切换流时整份对调：正文与页眉各记各的
     * 落点，切回去还在原处。
     */
    std::array<CaretResolver, 7> caret_stash_;

    /**
     * 片段流没有的那几张表。空表让命令层查不到控件与表格，而不是拿正文的那一份去对片段的
     * 流位置 —— 那会改到正文里去。
     */
    std::vector<LayoutTable> no_tables_;
    std::vector<NodeId> no_control_ids_;
    std::unordered_map<NodeId, int> no_owner_;
    ControlSet no_controls_;

    /**
     * 页眉页脚的六组片段（每轮排版时按第一节的记录重建，见 rebuildHeaderFooter）。
     *
     * 它与 layout_ 并列而不是塞进排版结果：片段有自己的页度量与页号，塞进去之后
     * 行号、页号、段号的每一处换算都多一种"这是哪条流"的分支。
     *
     * mutable：查询入口可以在第一拍呈现之前先问一句"页眉写了什么"，那时按需重建一次。
     */
    mutable HeaderFooterSet hf_;

    /**
     * 段级整形缓存。
     */
    ShapingCache shaping_cache_;

    /**
     * 需要重排的最小段下标；>= blocks().size() 表示没有脏段。
     * 前后两个数构成一个半开区间：前缀原样保留，后缀由 trySuffixReuse 试着搬回，
     * 中间 [from, to) 这一段必须重排。
     */
    int layout_dirty_from_ = 0;

    /**
     * 脏区间的右端（不含，按重排后的块坐标）。-1 = 不知道有多长。
     *
     * 为什么要它：撤销没有命令层算出的落点，只有两份修订相减得到的块区间 —— 区间知道
     * 自己到哪儿结束。没有右端时 trySuffixReuse 只能按段数差反推"被换掉几段"，而那个
     * 反推假定一次提交只在一处动段落标记；一批跨段的编辑（删选区 + 插入 + 改格式）
     * 会让反推偏窄，后缀就从错的地方接上去，症状是"撤销之后后半篇整体错位"。
     */
    int layout_dirty_to_ = -1;

    /**
     * 整篇都脏（换文档、改页度量、页度量变化）。与"从第 0 段起脏"不同：
     * 后者只是第一段的内容变了，后缀仍有可能原样复用（见 trySuffixReuse）。
     */
    bool layout_needs_full_ = true;

    /**
     * 上一次 relayout 的粒度，由 presentInternal 上报到 EditStats。
     */
    int last_relaid_paragraphs_ = 0;

    /**
     * 上一次 relayout 里后缀原样复用的段数。
     */
    int last_reused_paragraphs_ = 0;

    /**
     * 后缀是被"平移复用"的（见 SuffixReuse::Shifted）—— presentInternal 上报用。
     */
    bool last_suffix_shifted_ = false;

    /**
     * 上一次 relayout 真正重排的行数。
     */
    int last_relaid_lines_ = 0;

    /**
     * 上一次 relayout 重排到的表格数（见 tablesFrom）。
     */
    int last_relaid_tables_ = 0;

    /**
     * 上一次 relayout 是全量还是增量。
     */
    bool last_layout_full_ = true;

    /**
     * 字体表的持有者：0x0，一像素都不画。
     *
     * Skia 的字形缓存按 strike 规格索引，规格里含字体对象的身份 —— 每块位图各建一份
     *   字体表，缓存就分成互不相见的两份，往其中一份预热对另一份毫无帮助，而症状只是
     *   "没变快"。它就是这个锚点：其余位图一律 shareFonts(font_owner_)。
     */
    Bitmap font_owner_;

    /**
     * 预热字形用的临时靶子：一条页宽的窄带，画进去的像素随用随丢。
     *
     * 为什么不另做一条"只光栅不画"的路径：mask 进缓存这件事由绘制路径负责
     *   （Skia 的 strike 只认真正走过的 drawGlyphs）。另起一条就要再写一遍
     *   缓存键的算法，而两条路径的键只要差一点，预热就毫无效果，且不会报错。
     *   靶子够宽够高，字形不会被裁，缓存才存得下。
     */
    Bitmap prewarm_;

    /**
     * 排版与呈现的账（由 syncStatsFromLayout 与呈现各写一半）。
     */
    EngineStats stats_;

    /**
     * 编辑那一侧的账（文档规模、重排段数、上屏面积、光标读数）。
     */
    EditStats edit_stats_;

    /**
     * 与光栅后端有关的那些"只设一次"的参数设过了没有。
     */
    bool render_setup_done_ = false;

    /**
     * 光标与选区解析。
     */
    CaretResolver caret_;

    /**
     * 编辑命令层。
     */
    EditCommand edit_;

    /**
     * 光标是否可见。
     */
    bool caret_visible_ = true;

    /**
     * 本次呈现的窗口（见 windowFirstPage / windowPageCount）。
     *
     * 每页各有一张位图，页在画布上的位置由页号直接定，于是"窗口开到哪"只影响
     *   "这一拍要保证哪几页是新鲜的"，不影响任何像素的落点。
     */
    int win_first_page_ = 0;

    /**
     * 本次呈现覆盖的页数（见 windowPageCount）。
     */
    int win_page_count_ = 0;

    /**
     * 视口锚点（见 setViewportAnchor）。count <= 0 = 整篇。
     */
    int vp_first_page_ = 0;

    /**
     * 视口锚点钉了几页（<= 0 = 没钉，按整篇）。
     */
    int vp_count_ = 0;

    /**
     * 本次呈现写过的页（绝对页号，升序去重）。见 pagesWrittenThisFrame()。
     */
    std::vector<int> last_dirty_pages_;

    /**
     * 单页导出的临时位图（只在真被读到、且这一页有瞬态时才分配）。
     *
     * 一页大小，"内容 + 瞬态"的合成落点。它是派生物、不是第二个真相：
     *   唯一的数据源是页位图，下一次导出从干净的页位图重来。
     */
    mutable Bitmap page_export_;

    /**
     * relayout() 置位、presentInternal() 消费。
     * 用它把"排版记账"和"光栅记账"分开：一次 relayout 后面可能跟很多次
     * repaint（光标闪烁每 530ms 就一次），只有第一次该认领那笔排版成本。
     */
    bool layout_pending_ = false;

    /**
     * 表单：控件区间集合与编辑模式。
     *
     * 模式只决定"光标能落在哪、哪些命令可用"这一层策略（见 edit_capability），它属于
     * 控件这一侧的口径而不是文档：同一棵树切到不同模式，块流与可见性都可能跟着变。
     */
    ControlSet controls_;

    /**
     * 当前编辑模式（见 setEditMode）。
     */
    EditMode mode_ = EditMode::Document;

    /**
     * 被拒记账：累计次数 + 最近一次的原因。
     */
    RejectionSink rejections_;

    /**
     * 上一次导出控件时被跳过的跨度数量（见 exportControls）。
     */
    int controls_dropped_ = 0;
};

}  // namespace heditor
