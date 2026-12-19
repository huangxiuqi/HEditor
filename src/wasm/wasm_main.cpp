/**
 * WASM 宿主。
 * 只做三件事：接收 JS fetch 下来的字体字节（字体不进 wasm 包）、暴露布局与绘制
 * 入口、把帧缓冲以"整块 typed_memory_view"交出去 —— 跨边界传的是位图，
 * 不是绘制指令。
 * 关于文本字面量：直接用 UTF-8 中文，不用 \xNN 十六进制转义。十六进制转义有个
 * 陷阱："\xE6\xB8\xA9"、"36.8" 单独看都没问题，但 "\xE6\xB8\xA936.8" 会被编译器
 * 贪婪解析成 \xA93 加 "6.8"（hex escape sequence out of range）。凡是 \xNN 后面
 * 紧跟数字或字母的都得拆字符串，不如直接写中文。
 */
#include <emscripten/bind.h>
#include <emscripten/val.h>

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/engine/api/engine.h"
#include "core/engine/api/payload_schema.h"
#include "core/utils/api/api_codes.h"
#include "core/utils/api/utf8.h"

#ifndef HEDITOR_BUILD_STAMP
#define HEDITOR_BUILD_STAMP "dev"
#endif

using namespace heditor;
using emscripten::val;

namespace {

EditorEngine g_engine;
int g_cjk_font = 0;

/**
 * 命令之后统一收尾：按它交代的方式画一次，把"改了没有"交回去。
 *
 * 引擎只改状态，画面归这里 —— 适配层是唯一执行 present 的地方，所以"命令自己画一次、
 *   宿主再画一次"不可能发生。跨边界只传布尔：呈现方式不出去，宿主不需要知道。
 * @param oc 命令的结果
 * @return 有没有改动
 */
bool finish(EditOutcome oc) {
    g_engine.applyPresent(oc.present);
    return oc.changed;
}

/**
 * 改一项配置再推回引擎。
 *
 * 配置只有引擎那一份：宿主不记影子，读-改-写拿到的永远是夹取之后的现状 ——
 * 记一份影子的话，引擎夹取过的值（缩放上下限、光标最小宽度）不会自动回写。
 *
 * @param f 就地修改一份配置
 */
template <typename F>
void updateConfig(F f) {
    EngineConfig c = g_engine.config();
    f(c);
    g_engine.setConfig(c);
}

/**
 * 字体传入：JS 侧 fetch 到字节后在这里申请堆内存，再把指针交给引擎。
 */
uintptr_t allocBuffer(size_t n) { return reinterpret_cast<uintptr_t>(std::malloc(n)); }
void freeBuffer(uintptr_t p) { std::free(reinterpret_cast<void*>(p)); }

int loadFont(const std::string& name, uintptr_t ptr, size_t len) {
    return g_engine.fonts().addFaceFromMemory(name, reinterpret_cast<const uint8_t*>(ptr), len);
}

/**
 * 按需装一张脸：字体已由宿主写进 MEMFS，这里只给路径。引擎按需读它的块，
 * 内存里只留一张骨架（小表）与块缓存，不再整份常驻。
 */
int loadFontFromFile(const std::string& path) { return g_engine.fonts().addFaceLazy(path); }

/**
 * 改字体块缓存的配置（块大小与块数），并清空已有块与统计。
 *   给"块大小该取多少"做实验用 —— 它一直是个没有依据的参数（见 font_source.h 的说明）。
 */
void setFontCacheConfig(int block_size, int max_blocks) {
    g_engine.fonts().setCacheConfig(block_size > 0 ? static_cast<size_t>(block_size) : 0u,
                                    max_blocks > 0 ? static_cast<size_t>(max_blocks) : 0u);
}

/**
 * 已注册的字体清单：宿主拿它填字体下拉框，也拿它把"族名"换成下标。
 */
std::string fontsJson() { return g_engine.fontsJson(); }

/**
 * 正文用哪张脸。负数是"这一档没给"，回落到第一张。
 *
 * 蒙文与拉丁两个角色已经不再影响排版：文档内容由宿主送来（每段的字体、书写模式、回退链
 *   都是文档自己的属性），引擎里没有"按角色挑字体"的样例内容了。参数留着是为了让宿主的
 *   字体清单（role 字段）有一个下发的落点，删除要连着 api.ts 的协议表一起改。
 *
 * @param cjk_index 正文字体下标；负数按 0
 * @param mongol_index 保留（蒙文字体角色）
 * @param latin_index 保留（拉丁回退角色）
 */
void setFontRoles(int cjk_index, int mongol_index, int latin_index) {
    g_cjk_font = cjk_index >= 0 ? cjk_index : 0;
    (void)mongol_index;
    (void)latin_index;
}

/**
 * 换一份修订并交给引擎。
 *
 * @param doc 要装入的修订
 * @param keep_caret 为真且文本未变时保住光标、侧别与行别
 */
void installDoc(doc::Doc doc, bool keep_caret) {
    g_engine.replaceDocument(std::move(doc), StyleSheet{}, keep_caret);
}

void setZoom(float z) {
    updateConfig([z](EngineConfig& c) { c.density = z; });
}
/**
 * 页度量：页宽、页高、四边页边距（都是磅）。
 *
 * 纸张规格（A4 / A3 / Letter……）不在这里认：规格只是"一组宽高"，抄进引擎就是第二个
 *   真相。宿主按规格算出宽高再调用这一条，换纸就是换这四个数。
 * 装载了文档就写文档第一节：它才是纸张的真源，"改纸张、保存、再打开"要回到同一张纸
 *   （装载时按文档里这一份决定页度量，见 EditorEngine::adoptPageFromDocument）。
 * 没有文档时才改配置 —— 那是"还没有文档时的初始值"。
 * 呈现归调用方：命令表这一条标 host，render() 会补一次 present。这里只重排 ——
 *   换纸张改的是排版输入，重排是命令的责任；自己再画一遍就是两次全页重绘，
 *   而且后一次会把这一拍的重画账冲成"只画了一个光标"。
 */
void setPageMetrics(float w_pt, float h_pt, float top_pt, float right_pt, float bottom_pt,
                    float left_pt) {
    const PageMargins margins{top_pt, right_pt, bottom_pt, left_pt};
    if (g_engine.rememberPageMetrics(Size{w_pt, h_pt}, margins)) {
        g_engine.relayout();
        return;
    }
    updateConfig([&](EngineConfig& c) {
        c.page.width_pt = w_pt;
        c.page.height_pt = h_pt;
        c.page.margins = margins;
    });
}

/**
 * 页度量的现状（磅，含四边页边距）。
 *
 * 读引擎配置而不是文档：装载之后它已被文档那一份覆盖（见 adoptPageFromDocument），
 *   所以宿主回填面板、算下一次提交的差集用的是同一套口径。
 */
std::string pageMetricsJson() {
    const PageMetrics p = g_engine.config().page;
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"widthPt\":" << p.width_pt << ",\"heightPt\":" << p.height_pt << ",\"margins\":{"
      << "\"top\":" << p.margins.top << ",\"right\":" << p.margins.right
      << ",\"bottom\":" << p.margins.bottom << ",\"left\":" << p.margins.left << "}}";
    return pk::checked(pk::page_metrics::kSpec, o.str());
}

/**
 * 页间隙（磅）。连页模式把它设成 0：页首尾相接，一屏内容在帧里是连续的一段，
 *   于是"一张视口画布"可以按文档坐标直接贴，页与页之间不会留缝。
 * 与页度量分开成一条门面，是因为它只影响页的落点，不影响页本身的宽高与内容区。
 */
void setPageGap(float gap_pt) {
    updateConfig([gap_pt](EngineConfig& c) { c.page_gap_pt = gap_pt < 0.0f ? 0.0f : gap_pt; });
}

/**
 * 连页模式开关（不分页，内容一列连到底）。
 *
 * 它改的是排版的形状，推配置之后 setConfig 会判出"页度量变了"并整篇重排。
 *   宿主配合的两件事：页间隙设成 0（条带首尾相接）、滚动高度取 contentPx。
 */
void setContinuous(bool on) {
    updateConfig([on](EngineConfig& c) { c.continuous = on; });
}

/**
 * 内容底边（帧像素）。连页下宿主拿它当滚动高度（见 EditorEngine::contentBottomPx）。
 */
int contentPx() { return g_engine.contentBottomPx(); }

/**
 * 撤销栈的深度上限（条数，0 = 不限制）。与 EngineConfig::undo_limit 是同一处值。
 * 它不影响呈现，所以推配置就够了（不重排、不重绘）。
 */
void setUndoLimit(int n) {
    updateConfig([n](EngineConfig& c) { c.undo_limit = n < 0 ? 0 : n; });
}
int undoLimit() { return g_engine.config().undo_limit; }

/**
 * 色通道夹到 0~255：宿主的面板递进来的可能越界，而截断的失败方式不明显。
 */
uint8_t channelClamp(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

/**
 * 光标样式：颜色与宽度。色值是各通道 0~255，宽度单位是磅。
 *
 * 走引擎的 setCaretAndSelectionStyle 而不是推配置：后者会改光栅签名，
 *   页位图整份作废，窗口里每一页都要重新光栅（3 页约 32 ms）—— 取色器连续改时每一下都付。
 * 不在这里呈现：与 setZoom 同一档，由宿主决定何时上屏（两个宿主的门面都会补一次 present）。
 */
void setCaretStyle(int r, int g, int b, int a, float width_pt) {
    g_engine.setCaretAndSelectionStyle(
        Color{channelClamp(r), channelClamp(g), channelClamp(b), channelClamp(a)}, width_pt,
        g_engine.config().selection_color);
}

/**
 * 选区样式：底色与 alpha。alpha 不足 255 是刻意的，见 EngineConfig::selection_color。
 */
void setSelectionStyle(int r, int g, int b, int a) {
    const EngineConfig cur = g_engine.config();
    g_engine.setCaretAndSelectionStyle(
        cur.caret_color, cur.caret_width_pt,
        Color{channelClamp(r), channelClamp(g), channelClamp(b), channelClamp(a)});
}

/**
 * 光标样式的现状。宿主面板用它初始化控件 —— 默认值只在 EngineConfig 里有一份。
 */
std::string caretStyleJson() {
    const EngineConfig& c = g_engine.config();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"color\":[" << static_cast<int>(c.caret_color.r) << ","
      << static_cast<int>(c.caret_color.g) << "," << static_cast<int>(c.caret_color.b) << ","
      << static_cast<int>(c.caret_color.a) << "],\"widthPt\":" << c.caret_width_pt << "}";
    return pk::checked(pk::caret_style::kSpec, o.str());
}

/**
 * 选区样式的现状。形状与 caretStyleJson 一致，少一个宽度。
 */
std::string selectionStyleJson() {
    const Color& s = g_engine.config().selection_color;
    std::ostringstream o;
    o << "{\"color\":[" << static_cast<int>(s.r) << "," << static_cast<int>(s.g) << ","
      << static_cast<int>(s.b) << "," << static_cast<int>(s.a) << "]}";
    return pk::checked(pk::selection_style::kSpec, o.str());
}

/**
 * 预热一页的字形：只把 mask 光栅进缓存，画面不动、也不呈现。
 *
 * 宿主在滚动停下之后的空闲帧里调用它，把"下一页的字形"这笔钱先付掉 ——
 *   换窗那一拍于是只剩铺底色与帧搬运（见 EditorEngine::prewarmPageGlyphs）。
 * 返回本次预热触及的字形数，宿主据此判断"这一页还有没有要预热的"。
 */
int prewarmPageGlyphs(int page) { return g_engine.prewarmPageGlyphs(page); }

void relayoutAndPaint() {
    g_engine.relayout();
    g_engine.repaint();
}

/**
 * 这份 wasm 自己的构建时间（由构建脚本经 HEDITOR_BUILD_STAMP 注入）。
 * 用途单一但关键：验证台把它显示出来，"页面跑的到底哪一版"就不用猜了 ——
 *   磁盘上的文件时间只说明"编过"，说明不了"浏览器加载的是它"（缓存会让两者不一致）。
 */
std::string buildStamp() { return HEDITOR_BUILD_STAMP; }

/**
 * 空像素视图的落点：pageRgba 拿不出这一页时用它。
 *
 * 不能拿 nullptr 拼一个零长视图 —— typed_memory_view 要一个真指针。
 */
uint8_t kEmptyPixels[4] = {0, 0, 0, 0};

/**
 * 一页"画到画布上应该是什么"（页内坐标，RGBA），零拷贝视图：内容 + 这一页的瞬态。
 *
 * 宿主把它整页或按脏矩形贴到该页的画布上 —— 页的位置由宿主按 (页号 x 步距) 定，
 *   引擎不再有槽，也不再拼"窗口帧"给宿主用。
 * 页不在缓存里或已过期时给一个空视图 —— 它不负责补一次光栅：
 *   补光栅会把字形账算到一次读命令头上，而账是"这一拍排了多少"的证据。宿主在
 *   present 之后读它，那时窗口内该光栅的页都已经光栅过了。
 */
val pageRgba(int page) {
    const size_t n = g_engine.pageBytes(page);
    if (n == 0) return val(emscripten::typed_memory_view(static_cast<size_t>(0), kEmptyPixels));
    return val(emscripten::typed_memory_view(n, g_engine.pagePixels(page)));
}

/**
 * 视口锚点：呈现只保证 [first, first+count) 这几页是新鲜的。count <= 0 表示整篇。
 * 宿主按"可见页 ± 余量"设它 —— 窗口越短，每拍要维护的页位图越少、脏矩形也越少。
 *
 * 不调它 = 整篇。长文档上差别是一个量级：2000 段实测每实例堆 82.6 MB（窗口 3 页）
 * 对 1031.6 MB（整篇），装载 115 ms 对 1583 ms。数字与拆解见该函数的注释。
 */
void setViewportAnchor(int first_page, int page_count) {
    g_engine.setViewportAnchor(first_page, page_count);
}

int windowFirstPage() { return g_engine.windowFirstPage(); }

int windowPageCount() { return g_engine.windowPageCount(); }
int pagePxWidth() { return g_engine.pagePxWidth(); }
int pagePxHeight() { return g_engine.pagePxHeight(); }
int pageGapPx() { return g_engine.pageGapPx(); }

/**
 * 一页的脏矩形（页内像素坐标），读后清零。
 *
 * 宿主按这张清单决定 putImageData 哪几块：光标移动只传几十像素，不再是整页 1 Mpx。
 * 内容重光栅与瞬态（光标 / 选区 / 标记）都算在里面，帧的重建不算 —— 那只是落点变了。
 */
std::string pendingRectsJson(int page) { return g_engine.takePendingRectsJson(page); }

/**
 * 还欠着脏矩形的页号（升序）。宿主用它决定这一拍要贴哪几页 ——
 *   不能用 pagesWrittenThisFrame（那是"本拍写过哪几页"，矩形却是累积的）。
 */
std::string pagesPendingBlitJson() { return g_engine.pagesPendingBlitJson(); }

/**
 * 本次呈现写过的页（绝对页号，升序）。这是读数，不是"该贴哪几页"。
 */
std::string pagesWrittenThisFrameJson() {
    std::ostringstream o;
    o << "[";
    const std::vector<int>& v = g_engine.pagesWrittenThisFrame();
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) o << ",";
        o << v[i];
    }
    o << "]";
    return o.str();
}

std::string statsJson() {
    const EngineStats& s = g_engine.stats();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(3);
    o << "{";
    o << "\"pageCount\":" << s.page_count << ",";
    o << "\"glyphCount\":" << s.glyph_count << ",";
    o << "\"placedLines\":" << s.placed_line_count << ",";
    o << "\"clusters\":" << s.cluster_count << ",";
    o << "\"faces\":" << s.face_count << ",";
    o << "\"fontInstances\":" << s.font_instance_count << ",";
    o << "\"fontRunCount\":" << s.font_run_count << ",";
    o << "\"missingGlyphCount\":" << s.missing_glyph_count << ",";
    // 字体按需读的账。整份装载时这些数全是零 —— 那就说明按需这条路没被走到。
    //   实时取而不是用快照：字形光栅化在排版之后，那一段的读不进排版时的快照。
    const FontCacheTotals fc = g_engine.fonts().cacheTotals();
    o << "\"fontCacheHits\":" << fc.hits << ",";
    o << "\"fontCacheMisses\":" << fc.misses << ",";
    o << "\"fontStorageReads\":" << fc.storage_reads << ",";
    o << "\"fontStorageBytes\":" << fc.storage_bytes << ",";
    o << "\"fontIoMs\":" << fc.io_ms << ",";
    o << "\"fontResidentBytes\":" << fc.resident_bytes << ",";
    o << "\"fontStorageFailures\":" << fc.read_failures << ",";
    o << "\"fontStorageEofs\":" << fc.eof_reads << ",";
    o << "\"shapeMs\":" << s.shape_ms << ",";
    o << "\"layoutMs\":" << s.layout_ms << ",";
    o << "\"pageFpMs\":" << s.page_fp_ms << ",";
    o << "\"paintMs\":" << s.paint_ms << ",";
    // 三段的用途是判"该优化哪一段"：铺面积走 memcpy、字形走扫描线光栅、
    //   其余是记账与差分。合成一个 paintMs 就只能得出"绘制慢"。
    o << "\"paintFillMs\":" << s.paint_fill_ms << ",";
    o << "\"paintGlyphMs\":" << s.paint_glyph_ms << ",";
    // 含在 paintGlyphMs 里的一笔：只为记账取字形包围盒。它不画像素，
    //   判"字形贵不贵"时必须先把它减掉，否则会把记账算成光栅。
    o << "\"paintGlyphBoundsMs\":" << s.paint_glyph_bounds_ms << ",";
    o << "\"paintedGlyphs\":" << s.painted_glyphs << ",";
    o << "\"paintPresentMs\":" << s.paint_present_ms << ",";
    // 残差那五段的分解。残差 = 总耗时减掉铺面积与字形，它装的是入口准备、内容光栅的
    //   杂项、瞬态差分、脏矩形记账、光标与上报 —— 合成一个数就只能猜该动哪一块。
    //   注意写页位图那两段（铺面积、字形）包在 paintSwapMs 里面，不是与它并列。
    o << "\"paintPreMs\":" << s.paint_pre_ms << ",";
    o << "\"paintSwapMs\":" << s.paint_swap_ms << ",";
    o << "\"paintTransientMs\":" << s.paint_transient_ms << ",";
    o << "\"paintOverlayMs\":" << s.paint_overlay_ms << ",";
    o << "\"paintLedgerMs\":" << s.paint_ledger_ms << ",";
    o << "\"paintReportMs\":" << s.paint_report_ms << ",";
    o << "\"totalMs\":" << s.total_ms << ",";
    o << "\"frameWidth\":" << s.frame_width << ",";
    o << "\"frameHeight\":" << s.frame_height << ",";
    o << "\"frameBytes\":" << g_engine.frameBytes() << ",";
    // 预算与占用（字节）：占用贴着上限就说明缓存随时会被整份抹掉 —— 那时
    //   "预热"与"命中"都无从谈起，而面板上只看命中率是看不出来的。
    o << "\"glyphCacheBytes\":" << s.glyph_cache_bytes << ",";
    o << "\"glyphCacheLimit\":" << s.glyph_cache_limit << ",";
    o << "\"density\":" << s.density;
    o << "}";
    return pk::checked(pk::stats::kSpec, o.str());
}

/**
 * 引擎内循环基准。
 * 这个函数存在的意义就是"别让循环跨边界"：
 * 12 次重排+重绘全在 C++ 里跑完，JS 只下一次调用、收一个 JSON。
 * 同样的 12 次如果摆在 JS 里，就是 12 次跨界 + 12 次对象封送 + 12 次
 * typed_memory_view 重建 —— 那才是 WASM 真正的减速带。
 */
std::string benchRelayoutPaint(int runs) {
    if (runs < 1) runs = 1;
    if (runs > 200) runs = 200;

    // 预热一次：首轮包含冷缓存（cmap 查询、outline 解析）
    g_engine.relayout();
    g_engine.repaint();

    double shape = 0.0, layout = 0.0, paint = 0.0, total = 0.0;
    for (int i = 0; i < runs; ++i) {
        g_engine.relayout();
        g_engine.repaint();
        const EngineStats& s = g_engine.stats();
        shape += s.shape_ms;
        layout += s.layout_ms;
        paint += s.paint_ms;
        total += s.total_ms;
    }
    const double n = static_cast<double>(runs);

    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(3);
    o << "{";
    o << "\"runs\":" << runs << ",";
    o << "\"shapeMs\":" << shape / n << ",";
    o << "\"layoutMs\":" << layout / n << ",";
    o << "\"paintMs\":" << paint / n << ",";
    o << "\"totalMs\":" << total / n;
    o << "}";
    return pk::checked(pk::bench_relayout_paint::kSpec, o.str());
}

/**
 * 档 1：编辑与光标
 * 每一次编辑都是一次跨越边界：文本进去、布尔+统计出来。
 * JS 侧不保留文档、不索引字符、不算位置 —— 它只负责把键盘事件翻译成
 * "插一串、退一格、光标右移"，其余全在 C++ 里。
 * 注意这里没有 caretRectPt / hitTestPt 的逐次查询接口：
 * 光标矩形随每次编辑一起返回（见 editStatsJson），因为宿主每次都要用它。
 * 让宿主"改一次、问一次"就是两次跨界，而这两次之间有依赖。
 */
bool typeText(const std::string& utf8) { return finish(g_engine.typeTextUtf8(utf8)); }

/**
 * 在指定流位置插入一段文本（模板填充）。与 typeText 同一条路：命令改状态，收尾交给 finish。
 */
bool insertTextAtFlow(int flow, const std::string& utf8) {
    return finish(g_engine.insertTextAtFlow(static_cast<FlowPos>(flow), utf8));
}
bool backspaceText() { return finish(g_engine.backspace()); }
bool deleteForwardText() { return finish(g_engine.deleteForward()); }
/**
 * 跨段编辑：段首退格 / 段末 Delete 已经自动走合并（见 engine.cpp 的 backspace/deleteForward），
 * 这三个是显式入口（回车分段、以及从任一方向合并）。
 */
bool splitParagraph() { return finish(g_engine.splitParagraph()); }
bool mergeWithPreviousParagraph() { return finish(g_engine.mergeWithPreviousParagraph()); }
bool mergeWithNextParagraph() { return finish(g_engine.mergeWithNextParagraph()); }
bool moveCaret(int dcp, bool extend) { return finish(g_engine.moveCaretBy(dcp, extend)); }
bool caretToLineStart(bool extend) { return finish(g_engine.moveCaretToLineStart(extend)); }
bool caretToLineEnd(bool extend) { return finish(g_engine.moveCaretToLineEnd(extend)); }
/**
 * 到文档首 / 末（Ctrl+Home / Ctrl+End）。
 */
bool caretToDocStart(bool extend) { return finish(g_engine.moveCaretToDocStart(extend)); }
bool caretToDocEnd(bool extend) { return finish(g_engine.moveCaretToDocEnd(extend)); }
/**
 * 上下键：dir < 0 向上、> 0 向下。列位沿行内轴保持（跨短行不丢列）。
 */
bool moveCaretVertical(int dir, bool extend) {
    return finish(g_engine.moveCaretVertical(dir, extend));
}
/**
 * 选区三个入口。两端是全局流位置，不是段内偏移 —— 与事务里那两份选区快照
 * 同一个坐标系，所以探针拿到的数与模型层的 Range 是同一把尺子。
 */
bool selectAll() { return finish(g_engine.selectAll()); }

/**
 * 整格选区。段号来自 hitTest 的 cellPara 字段 —— 宿主原样搬回来，不自己算几何。
 * 与 setSelection 的区别只在粒度：它是"单元格选区"，渲染铺满整格（含内边距与显式行高）。
 */
bool selectCellAtFlow(int flow) { return finish(g_engine.selectCellAtFlow(flow)); }

/**
 * 按点选整格（三击）。点用文档坐标（磅），与 hitTest 同一个坐标系。
 * 点在表格之外返回 false，宿主据此退回落光标。
 */
bool cellSelectAt(float x_pt, float y_pt) { return finish(g_engine.selectCellAtPt(x_pt, y_pt)); }

/**
 * 双击选词。点用文档坐标（磅），与 hitTest 同一个坐标系。
 * 落点不在正文上、或那一段是空的时返回 false，宿主据此退回落光标。
 */
bool selectWordAt(float x_pt, float y_pt) { return finish(g_engine.selectWordAtPt(x_pt, y_pt)); }

/**
 * 三击选段（表格内退化成选整格）。返回 false 表示没得选，宿主退回落光标。
 */
bool selectParaAt(float x_pt, float y_pt) { return finish(g_engine.selectParaAtPt(x_pt, y_pt)); }

/**
 * 把当前选区搬到点上（一次事务，撤销一步）。
 */
bool moveSelectionTo(float x_pt, float y_pt) {
    return finish(g_engine.moveSelectionToPt(x_pt, y_pt));
}

/**
 * 拖动搬运的落点指示：这一点上松手会插在哪（页内磅）。只读，不动光标与选区。
 */
std::string dropSpot(float x_pt, float y_pt) { return g_engine.dropSpotJson(x_pt, y_pt); }

/**
 * 把一张图片搬到点上（一次事务，撤销一步）。两个坐标是落点，dx / dy 是拖动位移。
 */
bool moveImageTo(int index, float x_pt, float y_pt, int relative, float dx_pt, float dy_pt) {
    return finish(g_engine.moveImageToPt(index, x_pt, y_pt, relative != 0, dx_pt, dy_pt));
}

/**
 * 改图片版式：0 行内、1 四周型、2 上下型、3 衬于文字下方、4 浮于文字上方。
 */
bool setImageLayout(int index, int layout) {
    return finish(g_engine.setImageLayout(index, layout));
}

/**
 * 摆选区：两端是流位置，焦点端带行别。
 *
 * anchor 的行别不进引擎 —— 画哪一行只由焦点端决定（反白的每一段按它自己的流位置投影，
 *   与端点无关）。焦点端的行别要带进来：折行处"上一行行尾"与"下一行行首"是同一个流位置，
 *   少了它，反白的末端会停在上一行。
 */
bool select(int anchor, int focus, int affinity) {
    TextSelection s;
    s.anchor.flow = static_cast<FlowPos>(anchor);
    s.focus.flow = static_cast<FlowPos>(focus);
    s.focus.affinity = affinity;
    return finish(g_engine.setSelectionPositions(s));
}
bool clearSelection() { return finish(g_engine.clearSelection()); }
void showCaret(bool on) { g_engine.showCaret(on); }
void present() { g_engine.repaint(); }

/**
 * 撤销 / 重做一条事务（栈里没有可撤销的条目时返回 false）。
 * 与其它编辑入口同一口径：命令改状态，收尾交给 finish。
 * web 宿主的默认键位是 Ctrl/Cmd+Z 撤、Ctrl+Y 与 Ctrl+Shift+Z 重做（在 app.js 的
 *   onKeyDown 里）；这里这一层是给探针与自动化用的同一件事，不必造键盘事件。
 */
bool undoEdit() { return finish(g_engine.undo()); }
bool redoEdit() { return finish(g_engine.redo()); }

/**
 * 引擎实时的光标流位置（直读，不经过编辑统计）。
 * 为什么需要它：editStats 是 presentInternal 里写下来的账 ——
 * 任何"改了状态却没重绘"的入口之后，这份账都停在上一次呈现上。
 * 于是"宿主持着过期脏矩形上屏"这类 bug 有一个精确的探测器：
 * editStats.caretFlow  !=  caretFlowLive()  ⇒  有入口没给自己收尾
 * 探针用这一条把整类问题一次性钉住（Tab 跳字段就是栽在这上面）。
 */
int caretFlowLive() { return static_cast<int>(g_engine.caretPosition().flow); }

/**
 * 光标位置：全局流位置 + 行别。宿主拖动、恢复与诊断都用这一份。
 */
std::string caretPositionJson() {
    const Position p = g_engine.caretPosition();
    std::ostringstream o;
    o << "{\"flow\":" << p.flow << ",\"affinity\":" << p.affinity << "}";
    return pk::checked(pk::caret_position::kSpec, o.str());
}

/**
 * 按 Position 摆光标。
 *
 * 不在这里上屏：命令表把这条的呈现归给宿主（host），宿主收尾时统一 present。
 *   这里再画一次会把脏矩形吃掉，宿主那一拍读到的是 0 x 0。
 *
 * plain 非零表示程序化定位：只把光标挪过去，不夹屏障（属性面板要能把光标停在只读字段里）。
 *   用户落点那一路必须夹，否则"点不进去"与"摆得进去"两套规则并存。
 */
bool setCaretPosition(int flow, int affinity, int plain) {
    const Position p{static_cast<FlowPos>(flow), affinity};
    if (plain != 0) return g_engine.setCaretAtPositionPlain(p);
    return g_engine.setCaretAtPosition(p);
}

/**
 * 拖选：把选区移动的那一端（focus）挪到这个位置，anchor 不动。
 *
 * 名字不带 focus：在 Web 语境里 setFocus 会被读成 element.focus()，而这里动的是选区的
 * 另一端。与 setCaretPosition 是一对，不变量不同：那边夹屏障、两端一起摆到新位置；
 * 这边不夹屏障 —— 选区要能盖住只读区，否则拖不进去。
 */
bool extendTo(int flow, int affinity) {
    return g_engine.setCaretAtPosition(Position{static_cast<FlowPos>(flow), affinity},
                                       /*extend=*/true);
}

/**
 * 光标是否落在竖排的段里（直读）。宿主的方向键映射要用它 ——
 * 竖排的行内轴是竖直的，上下走字、左右换列（见宿主侧的键位表）。
 * 键位映射必须同步问，所以它不能走 editStats 那条异步回传。
 */
bool caretVerticalNow() { return g_engine.caretVertical(); }

/**
 * 光标所在段的列序是否反向（直读）。与 caretVerticalNow 同一条路：
 * 竖排的左右是换列，而往左还是往右换由列序决定（中日竖排左、蒙文右）。
 */
bool caretBlockReversedNow() { return g_engine.caretBlockReversed(); }

/**
 * 选区取证：两端（全局流位置）、是否为空、页面坐标下的矩形、整格选区的矩形。
 *
 * 矩形是判据要的正面证据：选中了哪一段，最终要落到哪几行被盖住。它只给当前窗口内的
 * 那部分（selectionRectsVisible）—— 整篇给的话 2000 段全选就是 4000 条 / 197 KB，
 * 而 Worker 宿主每一拍状态都要推一份，拖选会直接不跟手。要看选区盖了多少行，用两端
 * anchor..focus，它与窗口无关。
 *
 * cells 是整格选区的意图本身（表、行列矩形、焦点格），文字选区为 null。不要拿块区间
 * 反算行列：块区间不带行列号，反算一遍就多一份口径。
 */
std::string selectionReport() {
    const Range r = g_engine.selection();
    const std::vector<PageRect> rects = g_engine.selectionRectsVisible();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"anchor\":" << r.anchor << ",\"focus\":" << r.focus
      << ",\"empty\":" << (r.empty() ? "true" : "false") << ",\"rects\":[";
    for (size_t i = 0; i < rects.size(); ++i) {
        if (i) o << ",";
        o << "{\"page\":" << rects[i].page << ",\"x\":" << rects[i].r_pt.x
          << ",\"y\":" << rects[i].r_pt.y << ",\"w\":" << rects[i].r_pt.w
          << ",\"h\":" << rects[i].r_pt.h << "}";
    }
    o << "],\"cells\":";
    const CellRange cells = g_engine.cellRange();
    if (cells.empty()) {
        o << "null";
    } else {
        // 行列都含两端。焦点格单独给：插入点钉在它末尾，不是矩形右下角。
        o << "{\"table\":" << cells.table << ",\"rows\":[" << cells.r0 << "," << cells.r1
          << "],\"cols\":[" << cells.c0 << "," << cells.c1 << "],\"focus\":[" << cells.focus_row
          << "," << cells.focus_cell << "]}";
    }
    o << "}";
    return pk::checked(pk::selection_report::kSpec, o.str());
}

/**
 * 命中测试：文档坐标（磅）→ 位置。返回 "null" 或 {position, field, ...}。
 *
 * position 是落点的完整身份：流位置 + 行别。相邻字段共享边界、同一偏移上压着几枚括号时，
 *   只给文本偏移分不开"前一个字段的末尾"与"后一个字段的开头"（前一个字段只读时那次点击
 *   直接失效）；折行处"上一行行尾"与"下一行行首"又是同一个流位置，只有行别分得开。
 *   宿主搬运落点只搬它，不要自己拼。
 * field 是位置的一个投影（落在哪个控件里），给控件点击与读数用；它不是坐标 ——
 *   拿 (para, offset, side) 那套地址描述落点会丢维，这里不再吐那三个键。
 * clamp 非零时把落在页外/页间空隙的点夹到最近的页边再算：拖选那一路用 —— 指针拖出画布
 *   之后仍要能选，单击那一路不夹（点在灰底上本来就不该挪光标）。
 */
std::string hitTest(float x_pt, float y_pt, int clamp) {
    // 图片先算：点在图或把手上时宿主不落光标，而是选中它（把手命中还要起拖）。
    //   与落点共用同一份坐标，所以不进命中结果的那几个出口，另起两个键带出去。
    const EditorEngine::ImageHit img = g_engine.imageAtPt(x_pt, y_pt);
    const EditorEngine::HitResult hit = g_engine.hitTestPt(x_pt, y_pt, clamp != 0);
    if (!hit.ok) {
        if (img.index < 0) return pk::checked(pk::hit_test::kSpec, "null");
        std::ostringstream bad;
        bad << "{\"position\":{\"flow\":-1,\"affinity\":0},\"field\":-1,\"img\":" << img.index
            << ",\"imgHandle\":" << img.handle;
        // 没有文字落点，但"按下去能不能拖"照样要回答（搬图那一半）。
        const int dk = g_engine.dragKindAt(-1, img);
        if (dk > 0) {
            bad << ",\"drag\":" << dk << ",\"dragImage\":" << img.index;
        }
        bad << "}";
        return pk::checked(pk::hit_test::kSpec, bad.str());
    }
    std::ostringstream o;
    // position 是落点的完整身份，宿主搬运落点时原样带走 —— 不要解了又拼：
    //   中间隔着一次文本投影，段间那些位置（段落标记、格边界）投影不出来。
    const FlowPos flow = hit.pos;
    o << "{\"position\":{\"flow\":" << flow << ",\"affinity\":" << hit.line_aff
      << "},\"field\":" << hit.owner;
    // cellPara：落点在某个格子的边距带上（格边框到文字左沿之间，空格则是整格）时给出
    //   这一格的段号。宿主看到它就调 selectCellAtPara —— 那是"选整格"这条操作线，
    //   与"落光标"不是同一件事。给段号而不是流区间：空格的内容长度为 0，它的流区间
    //   与下一格的第一段是同一个位置，按流区间分不出是哪一格。
    // 组控件：这一点落在第几个选项上。宿主拿它决定切换哪一项（互斥与多选规则在引擎里）。
    const int option = (hit.owner >= 0) ? g_engine.controlOptionAtPos(flow) : -1;
    if (option >= 0) o << ",\"opt\":" << option;
    if (hit.cell_para >= 0) {
        o << ",\"cellPara\":" << hit.cell_para;
        // 顺带给出这一格的内容区间：空格的两端相等（长度 0）。判据拿它区分"有内容"与
        //   "空格"两种整格选区；宿主不用它 —— 选格只需要段号。
        const std::optional<FlowSpan> cell = g_engine.cellFlowRangeAt(hit.cell_para);
        if (cell.has_value()) {
            o << ",\"cell\":[" << cell->lo << "," << cell->hi << "]";
        } else {
            o << ",\"cell\":[" << 0 << "," << 0 << "]";
        }
    }
    if (img.index >= 0) {
        o << ",\"img\":" << img.index << ",\"imgHandle\":" << img.handle;
    }
    // 按下这一下还要回答两件事，而且必须与上面那份落点出自同一次命中：
    //   能不能开始拖拽移动（drag / dragImage），以及是不是压在表格内部的格线上
    //   （gridTable / gridCol / gridRow）。分成三条命令问，宿主就要三次往返才轮得到
    //   落光标 —— 拖选与图片把手都来不及起手（按下到第一次移动只隔几毫秒）。
    const int drag_kind = g_engine.dragKindAt(flow, img);
    if (drag_kind > 0) {
        o << ",\"drag\":" << drag_kind << ",\"dragImage\":" << img.index;
    }
    uint64_t grid_table = 0;
    int grid_col = 0;
    int grid_row = -1;
    if (g_engine.tableGridLineAt(x_pt, y_pt, &grid_table, &grid_col, &grid_row)) {
        o << ",\"gridTable\":" << grid_table << ",\"gridCol\":" << grid_col
          << ",\"gridRow\":" << grid_row;
    }
    o << "}";
    return pk::checked(pk::hit_test::kSpec, o.str());
}

/**
 * 表单：控件是区间（模型见 core/doc/control.h）。
 *
 * 这一层只做"配数据加报状态"，不含任何策略判断：判断全在 C++ 侧的编辑能力表，
 * 前端改不了它。这是刻意的 —— 如果"能不能改"由 JS 决定，那它就只是 UI 提示，
 * 而不是边界。
 */

std::string jsonEscape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 8);
    for (char ch : s) {
        if (ch == '"' || ch == '\\') {
            o.push_back('\\');
            o.push_back(ch);
        } else if (ch == '\n') {
            o += "\\n";
        } else {
            o.push_back(ch);
        }
    }
    return o;
}

void setEditMode(int mode) { g_engine.setEditMode(editModeFromCode(mode)); }
int editMode() { return static_cast<int>(g_engine.editMode()); }

/**
 * 显示 / 不显示表单括号（默认显示）。
 *
 * 括号进文档流（占宽度），所以改它会重排 —— setConfig 内部已经做了，宿主不必自己
 * 再排一次；下一次 present 的脏矩形自然会覆盖被挪动的正文。
 *
 * 只有"全显示 / 全不显示"两档：不做"只显示光标所在字段"那一档 —— 它会让跨字段
 * 移动光标变成整行重排，与"括号常显"的口径也打架。
 */
void setShowBrackets(bool on) {
    updateConfig([on](EngineConfig& c) { c.show_brackets = on; });
}
bool showBrackets() { return g_engine.config().show_brackets; }

/**
 * 小点（控件右下角的方块）。独立开关，开启时所有控件都画，与焦点无关。
 * 它不占宽度、不进文档流，所以改它不重排 —— 只让页位图重光栅（见 rasterSignature）。
 */
void setShowControlDots(bool on) {
    updateConfig([on](EngineConfig& c) { c.show_control_dots = on; });
}
bool showControlDots() { return g_engine.config().show_control_dots; }

/**
 * 不可见字符标记的档位：0 不显示 / 1 只显示段落标记 / 2 连空格与制表符一起显示。
 *
 * 标记不占宽度、不进流位置，改它不重排 —— 只让页位图重光栅（见 rasterSignature）。
 * 档位越界时按"只显示段落标记"处理：它是默认档，也是"看得见段落边界"这一档。
 */
void setShowMarks(int mode) {
    const MarksMode m =
        (mode < 0 || mode > 2) ? MarksMode::Paragraph : static_cast<MarksMode>(mode);
    updateConfig([m](EngineConfig& c) { c.marks = m; });
}
int showMarks() { return static_cast<int>(g_engine.config().marks); }

/**
 * 页边距裁剪标记（正文四角的短角线）。默认不画。
 *
 * 它只是页位图上的一层辅助线：不占宽度、不进流位置，改它不重排 —— 只让页位图重光栅
 * （见 rasterSignature）。连页下引擎自己不画：那里没有页，四角没有意义。
 */
void setShowMarginMarks(bool on) {
    updateConfig([on](EngineConfig& c) { c.show_margin_marks = on; });
}
bool showMarginMarks() { return g_engine.config().show_margin_marks; }

/**
 * 删控件：拆壳（保留内容）或连内容一起删。表单模式默认被 structureLock 拒
 * （返回 false），探针要删就得先切文档模式。
 */
bool removeControlAt(int index, bool keep_content) {
    return finish(g_engine.removeControl(index, keep_content));
}

/**
 * 改控件的运行时属性：0 = hidden、1 = readonly、2 = required、3 = structureLock
 * （与 ControlProp 同序）。hidden 改的是呈现态的流结构，重排不能省。
 */
bool setControlPropAt(int index, int prop, bool value) {
    if (prop < 0 || prop >= codes::kControlPropCount) return false;
    return finish(g_engine.setControlProp(index, static_cast<ControlProp>(prop), value));
}

/**
 * 插一张空表格：rows 行、每行 cols 格，header 把首行标成标题行。
 *
 * 表格落在光标所在段之后（块级元素不进段落内部），光标随之落进第一格。只在文档模式
 * 放行 —— 表单模式在填值、只读模式不许改，两者都不该长出新表。
 */
bool insertTableAt(int rows, int cols, bool header) {
    return finish(g_engine.insertTable(rows, cols, header));
}

/**
 * 把宿主给的 opts 读成一份"要改的几项"。
 *
 * 插入与改定义共用它：两处各写一份解析，字段一多必然漂移（插入认 format、改定义不认），
 * 而那种漂移在宿主侧只表现为"某一项配了没生效"。没给的键保持 nullopt（= 这一项不动）。
 * @param o opts（键：key / label / options / group / free / format / units / type）
 * @return 补丁
 */
ControlPatch controlPatchFrom(val o) {
    ControlPatch p;
    if (!o["key"].isUndefined()) p.key = o["key"].as<std::string>();
    if (!o["label"].isUndefined()) p.label = o["label"].as<std::string>();
    if (!o["type"].isUndefined()) p.expect_type = o["type"].as<std::string>();
    if (o["options"].isArray()) {
        std::vector<ControlOption> options;
        const int n = o["options"]["length"].as<int>();
        for (int i = 0; i < n; ++i) {
            const val item = o["options"][i];
            ControlOption opt;
            if (!item["v"].isUndefined()) opt.value = item["v"].as<std::string>();
            if (!item["l"].isUndefined()) opt.label = item["l"].as<std::string>();
            options.push_back(std::move(opt));
        }
        p.options = std::move(options);
    }
    if (!o["group"].isUndefined()) p.group = o["group"].as<std::string>();
    if (!o["ph"].isUndefined()) p.placeholder = o["ph"].as<std::string>();
    // 边界文本：每侧恒一位，改它只换画面上那串记号。空串是合法值（不画），所以这里
    //   判的是"给没给"而不是"空不空"。
    if (!o["bo"].isUndefined()) p.boundary_open = o["bo"].as<std::string>();
    if (!o["bc"].isUndefined()) p.boundary_close = o["bc"].as<std::string>();
    if (!o["free"].isUndefined()) p.free_input = o["free"].as<bool>();
    if (!o["format"].isUndefined()) p.format = o["format"].as<std::string>();
    if (!o["units"].isUndefined()) p.units = static_cast<uint16_t>(o["units"].as<int>());
    if (o["glyph"].isArray() && o["glyph"]["length"].as<int>() >= 3) {
        // 记号色：[红, 绿, 蓝, 不透明度]。不给 alpha 就是不透明 —— 少写一个通道不该
        //   意外变成"全透明 = 跟随文字"。
        Color c;
        c.r = static_cast<uint8_t>(o["glyph"][0].as<int>());
        c.g = static_cast<uint8_t>(o["glyph"][1].as<int>());
        c.b = static_cast<uint8_t>(o["glyph"][2].as<int>());
        c.a = o["glyph"]["length"].as<int>() >= 4 ? static_cast<uint8_t>(o["glyph"][3].as<int>())
                                                  : 255;
        p.glyph_color = c;
    }
    return p;
}

/**
 * 跑一条表格结构命令。op 与 EditorEngine::TableOp 同序：
 * 0 上方插行 / 1 下方插行 / 2 删行 / 3 左侧插列 / 4 右侧插列 / 5 删列 / 6 合并 / 7 拆分 /
 * 8 删整表。
 *
 * 光标不在表格里、模式不对、或那一格本来就不支持这个动作（删最后一列、合并区域不成立）
 * 时整条命令被拒并返回 false —— 文档一个字节都不动。
 */
bool tableOpAt(int op) {
    if (op < 0 || op >= codes::kTableOpCount) return false;
    return finish(g_engine.tableOp(static_cast<EditorEngine::TableOp>(op)));
}

/**
 * 把宿主给的 opts 读成一份格记录的补丁。
 * @param o opts（键：vAlign，0 顶端 / 1 居中 / 2 底端）
 * @return 补丁
 */
CellPatch cellPatchFrom(val o) {
    CellPatch p;
    if (!o["vAlign"].isUndefined()) {
        const int v = o["vAlign"].as<int>();
        if (v >= 0 && v <= 2) p.v_align = static_cast<CellVAlign>(v);
    }
    return p;
}

/**
 * 把宿主给的 opts 读成一份行记录的补丁。没给的键保持 nullopt（= 这一项不动）。
 * @param o opts（键：header / split / breakBefore / heightPt / heightRule）
 * @return 补丁
 */
RowPatch rowPatchFrom(val o) {
    RowPatch p;
    if (!o["header"].isUndefined()) p.is_header = o["header"].as<bool>();
    if (!o["split"].isUndefined()) p.can_split_by_page = o["split"].as<bool>();
    if (!o["breakBefore"].isUndefined()) p.page_break_before = o["breakBefore"].as<bool>();
    if (!o["heightPt"].isUndefined()) p.height_pt = static_cast<float>(o["heightPt"].as<double>());
    if (!o["heightRule"].isUndefined()) {
        const int r = o["heightRule"].as<int>();
        if (r >= 0 && r <= 2) p.height_rule = static_cast<HeightRule>(r);
    }
    return p;
}

/**
 * 把宿主给的 opts 读成一份表记录的补丁。
 * @param o opts（键：widthPt / align，align 与 Align 同序：0 左 / 1 中 / 2 右）
 * @return 补丁
 */
TablePatch tablePatchFrom(val o) {
    TablePatch p;
    if (!o["widthPt"].isUndefined()) p.width_pt = static_cast<float>(o["widthPt"].as<double>());
    if (!o["align"].isUndefined()) {
        const int a = o["align"].as<int>();
        if (a >= 0 && a <= 2) p.align = static_cast<Align>(a);
    }
    return p;
}

/**
 * 改光标所在格的记录（目前是垂直对齐）。
 */
bool setCellSpecAt(val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    return finish(g_engine.setCellSpec(cellPatchFrom(o)));
}

/**
 * 改光标所在行的记录（标题行、跨页断行、行前分页、行高）。
 */
bool setRowSpecAt(val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    return finish(g_engine.setRowSpec(rowPatchFrom(o)));
}

/**
 * 改光标所在表格的记录（宽度、水平位置）。
 */
bool setTableSpecAt(val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    return finish(g_engine.setTableSpec(tablePatchFrom(o)));
}

/**
 * 光标所在表格的现状（表 / 行 / 格三层记录 + 整格选区范围）。
 */
std::string tableStateJson() { return g_engine.tableStateJson(); }

/**
 * 表格栅格（拖拽列边界与行边界用）。点用文档坐标（磅）。
 */
std::string tableGrid(float x, float y) { return g_engine.tableGridJson(x, y); }

/**
 * 拖拽结束：把一条列边界挪 dx 磅（boundary 从 1 起，等于列数表示右边框）。
 */
bool setTableColBoundary(int handle, int boundary, float dx_pt) {
    return finish(g_engine.setTableColBoundary(static_cast<uint64_t>(handle), boundary, dx_pt));
}

/**
 * 拖拽结束：把一行加高 dy 磅。
 */
bool setTableRowBoundary(int handle, int row, float dy_pt) {
    return finish(g_engine.setTableRowBoundary(static_cast<uint64_t>(handle), row, dy_pt));
}

/**
 * 拖动中画指示线：同样的位移实际会挪多少（被下限挡住时更少）。
 */
float tableColShift(int handle, int boundary, float dx_pt) {
    return g_engine.tableColShift(static_cast<uint64_t>(handle), boundary, dx_pt);
}

/**
 * 同上，行边界版本。
 */
float tableRowShift(int handle, int row, float dy_pt) {
    return g_engine.tableRowShift(static_cast<uint64_t>(handle), row, dy_pt);
}

/**
 * 一个点上压着什么（右键菜单的判定）：文档坐标（磅）进，JSON 出。
 */
std::string contextTargetJson(float x, float y) { return g_engine.contextTargetJson(x, y); }

/**
 * 插一个内容控件（表单字段），落在光标处，label 是它的初始内容。
 *
 * opts 的键都可省：type 是业务类型（默认 text）、key 是业务编码、label 是内容、
 * ro 是只读、req 是必填、shape 是值形态（0 文本 / 1 布尔 / 2 枚举 / 3 列表 / 4 资源）。
 * 只在文档模式放行（理由同上）。
 */
bool insertControlAt(val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    // 类型决定特有层：这里的 opts 只需要说"要哪一种"，默认值由 makeControlSpec 给。
    const std::string type =
        o["type"].isUndefined() ? std::string("text") : o["type"].as<std::string>();
    ControlSpec spec = makeControlSpec(type);
    ControlPatch patch = controlPatchFrom(o);
    // 插入时的 label 是"内容初值"，走 insertControl 的第二个参数；记录上的标签
    //   由那一路按类型决定写到哪儿。这里摘掉，免得同一句话写进两个地方。
    patch.label.reset();
    // 类型已经由 makeControlSpec 定了，patch 里那一项只剩"要对齐"的意思。
    patch.expect_type.reset();
    if (!applyControlPatch(&spec, patch, nullptr)) return false;
    if (!o["ro"].isUndefined()) spec.readonly = o["ro"].as<bool>();
    if (!o["req"].isUndefined()) spec.required = o["req"].as<bool>();
    if (!o["shape"].isUndefined()) {
        const int shape = o["shape"].as<int>();
        if (shape >= 0 && shape <= 4) spec.valueShape = static_cast<ValueShape>(shape);
    }
    const std::string label =
        o["label"].isUndefined() ? std::string() : o["label"].as<std::string>();
    return finish(g_engine.insertControl(spec, label));
}

/**
 * 改一个控件的定义（选项表、标签、互斥组、自由输入、日期格式与单位、业务编码）。
 *
 * 只改 opts 里给出的键：没给的不动。type 给了就必须与当前一致（换类型请删掉重插）。
 * 改完内容按新定义重建；指向已删选项的值一起清掉 —— 都算在同一步撤销里。
 */
bool setControlSpecAt(int index, val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    return finish(g_engine.setControlSpec(index, controlPatchFrom(o)));
}

/**
 * 改一个控件的值。三项都传：flag / text / items —— 值形态决定读哪一项，多传的字段无害
 * （与 ControlValue 的三个字段并存同一个理由：自描述比带标签的联合好读）。
 * 值不合法时引擎拒绝并返回 false，文档不动。
 */
bool setControlValueAt(int index, bool flag, const std::string& text, val items) {
    ControlValue v;
    v.flag = flag;
    v.text = text;
    if (!items.isUndefined() && items.isArray()) {
        const int n = items["length"].as<int>();
        for (int i = 0; i < n; ++i) v.items.push_back(items[i].as<std::string>());
    }
    return finish(g_engine.setControlValue(index, v));
}

/**
 * 切换一个控件的第 option 个选项（单控件传 -1）。互斥与多选规则在命令层落地。
 */
bool toggleControlAt(int index, int option) {
    return finish(g_engine.toggleControl(index, option));
}

/**
 * 文档坐标落在组控件的第几个选项上（不在组控件上时 -1）。宿主据此决定点的是哪一项。
 */
int controlOptionAt(float x_pt, float y_pt) { return g_engine.controlOptionAtPt(x_pt, y_pt); }

/**
 * 注册一张图片的像素：宿主解码之后把 RGBA 交上来（文档只存资源 id）。
 *
 * 返回空串表示成功，否则是失败原因 —— 尺寸为零、字节数对不上、超出资源表上限都要说清，
 * 静默失败会让宿主以为图已经能画了。
 */
std::string registerImage(const std::string& id, int w, int h, uintptr_t ptr, size_t len) {
    std::string error;
    const EditOutcome oc =
        g_engine.registerImage(id, w, h, reinterpret_cast<const uint8_t*>(ptr), len, &error);
    g_engine.applyPresent(oc.present);
    if (oc.changed) return std::string();
    return error.empty() ? std::string("图片注册失败") : error;
}

/**
 * 删掉一张图片的像素。文档里对它的引用保留，画面上退回占位框。
 */
bool dropImage(const std::string& id) { return finish(g_engine.dropImage(id)); }

/**
 * 文档里全部图片的清单：下标、资源 id、显示尺寸、落页矩形、像素在不在。
 * 宿主拿它画自己的辅助层（缩略图列表、属性面板）。
 */
std::string imageList() {
    const std::vector<EditorEngine::ImageBox> all = g_engine.images();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"count\":" << g_engine.imageCount() << ",\"bytes\":" << g_engine.imageBytes()
      << ",\"images\":[";
    for (size_t i = 0; i < all.size(); ++i) {
        if (i) o << ",";
        o << "{\"index\":" << all[i].index << ",\"node\":" << all[i].id << ",\"res\":\""
          << all[i].resource_id << "\",\"w\":" << all[i].w_pt << ",\"h\":" << all[i].h_pt
          << ",\"ready\":" << (all[i].resource_ready ? "true" : "false")
          << ",\"layout\":" << all[i].layout << ",\"rects\":[";
        for (size_t k = 0; k < all[i].rects.size(); ++k) {
            if (k) o << ",";
            o << "{\"page\":" << all[i].rects[k].page << ",\"x\":" << all[i].rects[k].r_pt.x
              << ",\"y\":" << all[i].rects[k].r_pt.y << ",\"w\":" << all[i].rects[k].r_pt.w
              << ",\"h\":" << all[i].rects[k].r_pt.h << "}";
        }
        o << "]}";
    }
    o << "]}";
    return pk::checked(pk::image_list::kSpec, o.str());
}

/**
 * 命中：文档坐标（磅）落在哪张图的哪个把手上。没点到图时 index 与 handle 都是 -1。
 */
std::string imageHit(float x_pt, float y_pt) {
    const EditorEngine::ImageHit hit = g_engine.imageAtPt(x_pt, y_pt);
    std::ostringstream o;
    o << "{\"index\":" << hit.index << ",\"handle\":" << hit.handle << "}";
    return pk::checked(pk::image_hit::kSpec, o.str());
}

/**
 * 选中一张图片（出拖拽框与八个把手）。-1 表示取消选中。
 */
bool selectImage(int index) {
    if (index < 0) return finish(g_engine.clearImageSelection());
    return finish(g_engine.selectImage(index));
}

/**
 * 改一张图片的显示尺寸（磅）：拖把手的落点。
 */
bool resizeImageAt(int index, float w_pt, float h_pt, bool merge) {
    return finish(g_engine.resizeImage(index, w_pt, h_pt, merge));
}

/**
 * 拖拽改尺寸的预览（不动文档、不重排）：只把瞬态层的框换成"松手会变成多大"。
 * handle 是正在拖的把手（0 左上顺时针），它决定框往哪个方向长。
 */
bool previewImageResizeAt(int index, float w_pt, float h_pt, int handle) {
    return finish(g_engine.previewImageResize(index, w_pt, h_pt, handle));
}

/**
 * 拖动浮动图的预览（不动文档、不重排）：图按位移画在新位置，文字松手才绕排。
 * 行内图没有预览：它在文字流里，挪一下就要重排。
 */
bool previewImageMoveAt(int index, float dx_pt, float dy_pt) {
    return finish(g_engine.previewImageMove(index, dx_pt, dy_pt));
}

/**
 * 收起尺寸预览（松手后由宿主补一次真实 resizeImage；中途取消也走它）。
 *
 * 拖动浮动图的预览改的是版面本身：丢掉它要连带重排，图才回到文档里的位置。
 */
bool clearImagePreview() { return finish(g_engine.clearImagePreview()); }

/**
 * 在光标处插一张图片。opts 的键：res（资源 id）、w、h（显示尺寸，磅，可省）、
 * pw、ph（原始像素）、dpi（默认 96）。
 *
 * 尺寸两边都不给时按 pw/ph 与 dpi 折算（96 DPI 是行业惯例）；只给一边时按原图比例推
 * 另一边。res 为空表示先占位、之后由宿主补上资源 —— 画面上是一个带资源标识的空框。
 */
bool insertImageAt(val opts) {
    const val o = (opts.isUndefined() || opts.isNull()) ? val::object() : opts;
    ImageSpec spec;
    if (!o["res"].isUndefined()) spec.resource_id = o["res"].as<std::string>();
    if (!o["pw"].isUndefined()) spec.px_w = o["pw"].as<int>();
    if (!o["ph"].isUndefined()) spec.px_h = o["ph"].as<int>();
    if (!o["dpi"].isUndefined()) spec.dpi = o["dpi"].as<int>();
    if (!o["w"].isUndefined()) spec.width = Length::abs(ptToEmu(o["w"].as<double>()));
    if (!o["h"].isUndefined()) spec.height = Length::abs(ptToEmu(o["h"].as<double>()));
    return finish(g_engine.insertImage(spec));
}

/**
 * 跳字段。跨字段移动会让占位跟着换、整行重排，收尾呈现不能省。
 */
bool focusControl(bool forward) { return finish(g_engine.focusControl(forward)); }

/**
 * Tab / Shift+Tab 的策略版：表单模式在可编辑控件之间前进 / 后退，到最后一个可编辑控件
 * 就返回 false（不消费该 Tab，让宿主把焦点移出编辑器）；文档与只读模式一律返回 false。
 *
 * 与 focusControl 的差别不只是"到末尾绕不绕回"：focusControl 认控件区间的起点，
 * 这里认"内容起点落在可编辑集合内"这个谓词 —— 于是只读控件里嵌的可编辑控件不会成为
 * 落点，反之亦然，与编辑判定共用同一套口径（见 engine.h）。
 * 默认键位不绑它：web 演示页把裸 Tab 留给了缩进，绑什么由宿主决定（模型文档第七节）。
 */
bool tabCaret(bool backward) { return finish(g_engine.tabCaret(backward)); }

/**
 * 诊断面的唯一入口：按名字取一份自审结果。
 *
 * 一条入口而不是每项一条导出：审计函数与宿主命令在导出面上平级时，看代码的人分不出
 *   哪个能进产品。名字与 engine.h 的"判据与诊断面"那一段一一对应，未登记的返回空串。
 *
 * @param name 审计名（auditFrame / auditBase / auditPage / auditLayout / auditTables /
 *             auditControls / auditGlyphPages / auditCompile / docTree），分工见 engine.h
 *             里各自的块注释；docTree 不是审计，是结构快照，与它们共用这一条入口
 * @param arg auditPage 要的页号，其余忽略
 * @return JSON 文本；未登记的名字返回空串
 */
std::string auditCall(std::string name, int arg) {
    if (name == "auditFrame") return g_engine.auditFrameJson();
    if (name == "auditBase") return g_engine.auditBaseJson();
    if (name == "auditPage") return g_engine.auditPageJson(arg);
    if (name == "auditLayout") return g_engine.auditLayoutJson();
    if (name == "auditTables") return g_engine.auditTablesJson();
    if (name == "auditControls") return g_engine.auditControlsJson();
    if (name == "auditGlyphPages") return g_engine.auditGlyphPagesJson();
    if (name == "auditCompile") return g_engine.auditCompileJson();
    if (name == "docTree") return g_engine.docTreeJson();
    return std::string();
}

/**
 * Tab / Shift+Tab = 缩进 / 反缩进（不是跳字段）。
 * 与其它编辑入口同一口径：命令改状态，收尾交给 finish。
 */
bool insertTabText() { return finish(g_engine.insertTab()); }
bool indentText() { return finish(g_engine.indent()); }
bool outdentText() { return finish(g_engine.outdent()); }
int controlAtPoint(float x_pt, float y_pt) { return g_engine.controlAtPt(x_pt, y_pt); }
std::string describeControls() { return g_engine.describeControls(); }

/**
 * 水印记录（第一节）。宿主用它回填页面设置面板。
 */
std::string watermarkJson() {
    const WatermarkSpec w = g_engine.watermark();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"enabled\":" << (w.enabled ? "true" : "false") << ",\"text\":\"" << jsonEscape(w.text)
      << "\",\"sizePt\":" << w.size_pt << ",\"color\":[" << static_cast<int>(w.color.r) << ","
      << static_cast<int>(w.color.g) << "," << static_cast<int>(w.color.b) << ","
      << static_cast<int>(w.color.a) << "],\"angle\":" << w.angle_deg << "}";
    return pk::checked(pk::watermark::kSpec, o.str());
}

/**
 * 改水印。参数逐个给、不走 JSON：这几个值都是标量，拼一份 JSON 只多一层解析。
 * 颜色四个通道原样收（0~255），alpha 就是"半透明"的唯一表达。
 */
bool setWatermark(bool enabled, const std::string& text, float size_pt, int r, int g, int b, int a,
                  float angle_deg) {
    WatermarkSpec w;
    w.enabled = enabled;
    w.text = text;
    w.size_pt = size_pt > 0.0f ? size_pt : 48.0f;
    const auto clamp255 = [](int v) { return static_cast<uint8_t>(std::max(0, std::min(255, v))); };
    w.color = Color{clamp255(r), clamp255(g), clamp255(b), clamp255(a)};
    w.angle_deg = angle_deg;
    return finish(g_engine.setWatermark(w));
}

/**
 * 页眉页脚：三组页眉与三组页脚的内容，加上各自的距边界距离。
 *
 * 内容按数组给（首页 / 奇数页 / 偶数页），不复述变体名：名字与下标的对应在 TS 那一侧
 * 只有一处（见 types.ts 的 HeaderFooterPart），引擎这里只有顺序。
 */
std::string headerFooterJson() {
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"h\":[";
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        if (v != 0) o << ",";
        const HeaderFooterState st = g_engine.headerFooter(static_cast<HfVariant>(v), false);
        o << "\"" << jsonEscape(st.text) << "\"";
    }
    o << "],\"f\":[";
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        if (v != 0) o << ",";
        const HeaderFooterState st = g_engine.headerFooter(static_cast<HfVariant>(v), true);
        o << "\"" << jsonEscape(st.text) << "\"";
    }
    o << "],\"hd\":[";
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        if (v != 0) o << ",";
        o << g_engine.headerFooter(static_cast<HfVariant>(v), false).distance_pt;
    }
    o << "],\"fd\":[";
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        if (v != 0) o << ",";
        o << g_engine.headerFooter(static_cast<HfVariant>(v), true).distance_pt;
    }
    o << "]}";
    return pk::checked(pk::header_footer::kSpec, o.str());
}

/**
 * 改一组页眉或页脚。文本空串表示清空；距离单位是磅。
 */
bool setHeaderFooter(int variant, bool footer, const std::string& text, float distance_pt) {
    if (variant < 0 || variant >= kHeaderFooterVariantCount) return false;
    return finish(
        g_engine.setHeaderFooter(static_cast<HfVariant>(variant), footer, text, distance_pt));
}

/**
 * 双击落点：进页眉页脚编辑，或者退回正文。坐标是文档坐标（磅）。
 */
bool enterStoryAt(float x_pt, float y_pt) { return finish(g_engine.enterStoryAt(x_pt, y_pt)); }

/**
 * 退回正文（Esc）。
 */
bool leaveStory() { return finish(g_engine.leaveStory()); }

/**
 * 当前编辑的内容流槽位：0 正文、1..3 页眉、4..6 页脚。
 *
 * 区域指示器与判据都要能问"现在在哪条流"：只凭光标坐标猜，会把"页眉里恰好
 * 停在正文高度"误判成正文。
 */
int activeStorySlot() { return g_engine.activeStorySlot(); }

/**
 * 片段流钉在哪一页（正文流时是光标所在页）。
 */
int activeStoryPage() { return g_engine.activeStoryPage(); }

/**
 * 累计被拒次数。必须有这个直读接口（而不是只走 editStatsJson）：
 * 编辑被拒时不会触发 repaint，而 EditStats 是在 presentInternal 里刷新的 ——
 * 于是"刚刚被拒的"在那个 JSON 里读不到（要等下一次呈现才出现）。
 * 探针按键之后立刻要读它，走 EditStats 会永远差一拍。
 */
int blockedEdits() { return static_cast<int>(g_engine.blockedEdits()); }

/**
 * 最近一次被拒的编辑：{"reason":N,"detail":"...","at":N,"control":N,"seq":N}。
 *
 * 命令返回假时宿主读它，才知道该提示什么 —— 只给一个累计次数的版本没法告诉用户
 *   "这个字段是只读的"。seq 单调：与上一次相同表示没有新的拒绝（幂等无操作不算被拒）。
 * @return 拒绝记录（JSON）
 */
std::string rejectionJson() {
    const Rejection& r = g_engine.lastRejection();
    std::ostringstream o;
    o << "{\"reason\":" << static_cast<int>(r.reason) << ",\"detail\":\"" << jsonEscape(r.detail)
      << "\",\"at\":" << r.at << ",\"control\":" << r.control << ",\"seq\":" << r.seq << "}";
    return pk::checked(pk::rejection::kSpec, o.str());
}

/**
 * 控件列表 + 每个控件在页面坐标下的矩形（跨行会是多个）。
 * 前端拿它画 hover 提示、或者把 DOM 控件贴到正确位置。
 */
std::string controlsJson() {
    const ControlSet& cs = g_engine.controls();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"mode\":" << static_cast<int>(g_engine.editMode()) << ",\"count\":"
      << cs.size()
      // 归属与落笔口径一致：点画布定下来的提示优先（见 EditorEngine::focusedControlIndex）。
      //   不这么写的话，界面上显示"光标在左边那个字段"，而打出来的字进了右边那个。
      << ",\"caret\":" << g_engine.focusedControlIndex() << ",\"items\":[";
    // 类型、值、选项来自控件视图；区间与矩形来自控件集合 —— 两者按同一个下标对齐。
    const std::vector<EditorEngine::ControlView> views = g_engine.controlViews();
    std::vector<const EditorEngine::ControlView*> byIndex(static_cast<size_t>(cs.size()), nullptr);
    for (const EditorEngine::ControlView& v : views) {
        if (v.index >= 0 && v.index < cs.size()) byIndex[static_cast<size_t>(v.index)] = &v;
    }
    for (int i = 0; i < cs.size(); ++i) {
        const Control& c = cs.at(i);
        const EditorEngine::ControlView* v = byIndex[static_cast<size_t>(i)];
        if (i) o << ",";
        o << "{\"i\":" << i << ",\"kind\":\"" << jsonEscape(controlKindName(c.kind))
          << "\",\"type\":\"" << jsonEscape(v != nullptr ? v->controlType : std::string())
          << "\",\"key\":\"" << jsonEscape(v != nullptr ? v->key : std::string()) << "\",\"id\":\""
          << jsonEscape(c.id) << "\",\"label\":\""
          << jsonEscape(v != nullptr ? v->label : std::string()) << "\",\"group\":\""
          << jsonEscape(v != nullptr ? v->group : std::string()) << "\",\"text\":\""
          << jsonEscape(v != nullptr ? v->content : std::string())
          // 提示文字：属性面板要回填它，判据要读"空控件上画的是哪一句"。
          << "\",\"ph\":\""
          << jsonEscape(v != nullptr ? v->placeholder : std::string())
          // 边界文本：宽度随它变，判据只能按它算期望值（像素差值说不出该多宽）。
          //   空串是有意义的值（不画），所以不给默认值代替。
          << "\",\"bo\":\"" << jsonEscape(v != nullptr ? v->boundary_open : std::string())
          << "\",\"bc\":\"" << jsonEscape(v != nullptr ? v->boundary_close : std::string())
          << "\",\"ro\":" << (c.read_only ? "true" : "false") << ",\"req\":"
          << ((v != nullptr && v->required) ? "true" : "false")
          // 日期的格式与可选单位、选择类的记号色：属性面板要按现状回填，缺了就只能显示默认值
          //   （改一次颜色之后面板再打开还是黑的，用户会以为没改上）。
          << ",\"fmt\":\"" << jsonEscape(v != nullptr ? v->format : std::string()) << "\""
          << ",\"du\":" << (v != nullptr ? v->date_units : static_cast<uint16_t>(0))
          << ",\"glyphColor\":[" << (v != nullptr ? static_cast<int>(v->glyph_color.r) : 0) << ","
          << (v != nullptr ? static_cast<int>(v->glyph_color.g) : 0) << ","
          << (v != nullptr ? static_cast<int>(v->glyph_color.b) : 0) << ","
          << (v != nullptr ? static_cast<int>(v->glyph_color.a) : 0) << "]"
          << ",\"multi\":" << ((v != nullptr && v->multi) ? "true" : "false")
          << ",\"free\":" << ((v != nullptr && v->free_input) ? "true" : "false")
          << ",\"flag\":" << ((v != nullptr && v->value.flag) ? "true" : "false") << ",\"sel\":\""
          << jsonEscape(v != nullptr ? v->value.text : std::string()) << "\",\"selItems\":[";
        if (v != nullptr) {
            for (size_t k = 0; k < v->value.items.size(); ++k) {
                if (k) o << ",";
                o << "\"" << jsonEscape(v->value.items[k]) << "\"";
            }
        }
        o << "],\"opts\":[";
        if (v != nullptr) {
            for (size_t k = 0; k < v->options.size(); ++k) {
                if (k) o << ",";
                o << "[\"" << jsonEscape(v->options[k].value) << "\",\""
                  << jsonEscape(v->options[k].label) << "\"]";
            }
        }
        o << "],\"depth\":" << c.depth << ",\"parent\":" << c.parent << ",\"s\":";
        {
            const std::optional<FlowSpan> span = g_engine.controlContentSpan(i);
            if (span.has_value()) {
                o << span->lo << ",\"e\":" << span->hi;
            } else {
                o << -1 << ",\"e\":" << -1;
            }
        }
        o << ",\"rects\":[";
        const std::vector<EditorEngine::ControlRect> rs = g_engine.controlRects(i);
        for (size_t k = 0; k < rs.size(); ++k) {
            if (k) o << ",";
            o << "{\"page\":" << rs[k].page << ",\"x\":" << rs[k].r_pt.x
              << ",\"y\":" << rs[k].r_pt.y << ",\"w\":" << rs[k].r_pt.w << ",\"h\":" << rs[k].r_pt.h
              << "}";
        }
        o << "]}";
    }
    o << "]}";
    return pk::checked(pk::controls::kSpec, o.str());
}

/**
 * 某几段的行盒与字形（只读，供诊断"字画到哪儿去了"）。
 *
 * 为什么要有这个口子：行盒与字形是两份产物（一份给光标/选区/命中测试，一份给光栅器），
 *   它们一旦不一致，屏幕上就是"选中了一块但那里没有字"或"字跑到别的条带去"——
 *   而截图分不出是行盒错了还是字形错了。逐条列出来才判得动。
 * 范围由参数框住（一段几十行，够用），不做整篇导出。
 */
std::string linesJson(int from_para, int to_para) {
    const LayoutResult& lay = g_engine.layout();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"lines\":[";
    bool first = true;
    for (const LineBox& lb : lay.lines) {
        if (lb.paragraph < from_para || lb.paragraph > to_para) continue;
        if (!first) o << ",";
        first = false;
        o << "{\"para\":" << lb.paragraph << ",\"line\":" << lb.line << ",\"page\":" << lb.page
          << ",\"v\":" << (lb.vertical ? 1 : 0) << ",\"cp\":[" << lb.first_cp << "," << lb.last_cp
          << "],\"blo\":" << lb.block_lo_pt << ",\"bhi\":" << lb.block_hi_pt
          << ",\"iorg\":" << lb.inline_origin_pt << ",\"iend\":" << lb.inline_end_pt;
        // 格范围（页内磅）：判据要拿它比"选区是不是整格"。六个键只在格里有 —— 不在表格里
        //   时整组不出现，读端按"有没有这个键"判断，不再拿 0 当哨兵。
        //   clo/chi 是内容区（命中用），cxlo/cxhi 是格外框（反白用它，含两侧内边距）。
        if (lb.cell) {
            o << ",\"clo\":" << lb.cell->lo_pt << ",\"chi\":" << lb.cell->hi_pt
              << ",\"cxlo\":" << lb.cell->box_lo_pt << ",\"cxhi\":" << lb.cell->box_hi_pt
              << ",\"ctop\":" << lb.cell->top_pt << ",\"cbot\":" << lb.cell->bottom_pt;
        }
        o << ",\"ncl\":" << lb.clusters.size() << "}";
    }
    o << "],\"glyphs\":[";
    first = true;
    for (const PlacedGlyph& pg : lay.glyphs) {
        if (pg.paragraph < from_para || pg.paragraph > to_para) continue;
        if (!first) o << ",";
        first = false;
        o << "{\"para\":" << pg.paragraph << ",\"line\":" << pg.line << ",\"page\":" << pg.page
          << ",\"cl\":" << pg.cluster << ",\"x\":" << pg.x_pt << ",\"y\":" << pg.y_pt << "}";
    }
    o << "]}";
    return pk::checked(pk::lines::kSpec, o.str());
}

/**
 * 占位槽清单：括号插进文档流之后的每一个槽（偏移、开闭、归属、所在行、行内 x）。
 *
 * 为什么必须有这个口子：括号是排版阶段插进簇序列的占位簇，"同一处边界上的五枚
 * 括号到底排成 ][][] 还是 [[ ]]" 这件事只存在于排版结果里。截图分不出来（两者
 * 都是五枚括号），区间数据也分不出来（区间一模一样）。探针要钉住"两个零宽字段
 * 的括号交替出现、而不是互相嵌套"，就只能读这份结构。
 * 只读接口，不改任何状态。
 */
std::string bracketSlotsJson() {
    const LayoutResult& lay = g_engine.layout();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(2);
    o << "{\"slots\":[";
    bool first = true;
    for (const LineBox& lb : lay.lines) {
        for (const LineCluster& c : lb.clusters) {
            if (isGlyphCluster(c)) continue;
            const LineBracket* bracket = bracketOf(c);
            const LineAtom* atom = atomOf(c);
            const LineHint* hint = hintOf(c);
            if (!first) o << ",";
            first = false;
            o << "{\"para\":" << lb.paragraph << ",\"line\":" << lb.line << ",\"cp\":" << c.cp
              << ",\"side\":" << (bracket != nullptr ? static_cast<int>(bracket->side) : 0)
              << ",\"ro\":"
              << (((bracket != nullptr && bracket->read_only) ||
                   (hint != nullptr && hint->read_only))
                      ? "true"
                      : "false")
              // 占位簇上记的是产生端的句柄（持树时是控件节点 id），宿主要的是控件下标 ——
              //   差这一道翻译，报出来的归属就与 controls.items 的下标对不上。
              << ",\"owner\":"
              << g_engine.controlIndexOfOwner(ownerOf(c))
              // 行内原子也在这张表里（它同样是"占了一个槽的占位簇"）：kind 0 不是原子，
              //   1 是图片、2 是公式。判据靠它区分"槽是括号还是原子" —— 两者的
              //   side / owner 都是 0 与 -1，光看那两个字段分不开。
              //   空控件的提示文字也在里面：side 0 且 atom 0 —— 括号不会出现 side 0，
              //   所以这一组取值唯一地标识"这是提示文字那一枚槽"（它占宽度不占位置）。
              << ",\"atom\":" << (atom != nullptr ? static_cast<int>(atom->atom) : 0)
              << ",\"h\":" << (atom != nullptr ? atom->h_pt : 0.0f)
              << ",\"x\":" << (lb.inline_origin_pt + c.inline_pt) << "}";
        }
    }
    o << "]}";
    return pk::checked(pk::bracket_slots::kSpec, o.str());
}

/**
 * 用一段纯文本造文档：一行一段，每段挂同一份段落格式。
 *
 * 切段规则是这条命令的契约：换行符切行、空行丢弃、结尾的换行不产生空段、空串给一份
 *   只有一个空段落的文档（那是"清空文档"的唯一入口 —— 块流为空的话引擎里没有可编辑的段落）。
 * 每段长什么样由宿主的字体与这一档默认字号决定，命令本身不带任何样例内容。
 *
 * @param text 纯文本（UTF-8，按换行切段）
 * @param repeat 整篇重复几遍（小于 1 按 1）
 */
void loadTextDocument(const std::string& text, int repeat) {
    std::vector<std::u32string> paras;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        if (nl > pos) {
            const std::vector<uint32_t> cps = utf8ToCodepoints(text.substr(pos, nl - pos));
            paras.emplace_back(cps.begin(), cps.end());
        }
        pos = nl + 1;
    }
    if (paras.empty()) paras.emplace_back();
    if (repeat > 1) {
        const std::vector<std::u32string> one = paras;
        paras.clear();
        paras.reserve(one.size() * static_cast<size_t>(repeat));
        for (int r = 0; r < repeat; ++r) paras.insert(paras.end(), one.begin(), one.end());
    }
    ParaFormatPatch para;
    para.font_index = g_cjk_font;
    para.size = Length::abs(ptToEmu(12.0f));
    para.language = internLanguage("zh");
    installDoc(doc::makeTextDoc(paras, para), false);
}

/**
 * 保存：当前文档 → JSON 文本（格式见 doc::serialize）。
 *
 * 失败只可能是"还没装载文档"，那时返回空串 —— 不返回一段半截 JSON：
 *   宿主拿空串就知道没存成，而半截 JSON 会被写进文件、下次打开才炸。
 */
std::string serializeDocument() {
    const doc::SerializeResult r = g_engine.saveDocument();
    return r.ok ? r.text : std::string();
}

/**
 * 打开：JSON 文本 → 当前文档。返回空串 = 成功，否则是给人看的原因。
 *
 * 解析失败时引擎一个字节都不动（doc::deserialize 的契约），所以这里的失败
 *   不会把用户手上那份文档弄丢 —— 宿主把这句话显示出来就够了。
 * 成功之后引擎持修订，后续保存与编辑都只走修订；演示页的控件重建入口对此类文档关闭，
 *   避免把用户打开的文件倒回演示底稿。
 */
std::string loadDocument(const std::string& text) {
    const doc::DeserializeResult r = g_engine.loadDocument(text);
    if (!r.ok) return r.error;
    return std::string();
}

/**
 * 复制：返回剪贴板载荷（{"f": 片段, "t": 纯文本} 或 {"e": 原因}）。
 *
 * 它是查询而不是命令：不改进文档、不上屏。宿主把它整份写进系统剪贴板的两个类型 ——
 *   自家格式给本编辑器（跨实例也行），纯文本给别的应用。
 */
std::string copySelection() {
    const ClipCopy c = g_engine.copySelection();
    return clipboardPayload(c);
}

/**
 * 粘贴片段：空串 = 成功，否则是给人看的原因。
 *
 * 片段是从剪贴板读回来的字符串，这一层不解释它 —— 解析、校验、建节点全在引擎里，
 *   host 只搬字节。这样"能粘成什么样"只有一个真相。
 */
std::string pasteFragment(const std::string& text) {
    const EditOutcome oc = g_engine.pasteFragment(text);
    g_engine.applyPresent(oc.present);
    return oc.error;
}

/**
 * 粘贴纯文本：从别的应用粘过来的文字走这条（按行拆段）。
 */
std::string pastePlainText(const std::string& text) {
    const EditOutcome oc = g_engine.pastePlainText(text);
    g_engine.applyPresent(oc.present);
    return oc.error;
}

/**
 * 工具栏递过来的字符格式补丁：键名与落盘（record_json 的 marksJson）同一套。
 *
 * 尺寸收"磅数"而不是 Length 对象：调用方是界面，写内部表示只会把它泄漏到 UI 层。
 * 这一层没有异常（wasm 构建关掉了），失败走返回串 —— 与 pastFragment 同一口径。
 * @param text JSON 文本
 * @param out 解析结果
 * @return 空串 = 成功；否则是给人看的原因
 */
std::string parseCharPatch(const std::string& text, CharFormat* out) {
    const nlohmann::ordered_json j = nlohmann::ordered_json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return "字符格式必须是一个 JSON 对象";
    if (j.contains("b") && j["b"].is_boolean()) out->bold = j["b"].get<bool>();
    if (j.contains("i") && j["i"].is_boolean()) out->italic = j["i"].get<bool>();
    if (j.contains("u")) {
        if (j["u"].is_boolean()) {
            out->underline = j["u"].get<bool>() ? UnderlineStyle::Single : UnderlineStyle::None;
        } else if (j["u"].is_string()) {
            UnderlineStyle style = UnderlineStyle::None;
            if (!underlineStyleFromName(j["u"].get<std::string>(), &style))
                return "u 必须是 none / single / double / dotted / dashed / wavy";
            out->underline = style;
        } else {
            return "u 必须是线型字符串或布尔值";
        }
    }
    if (j.contains("uc")) {
        const auto& uc = j["uc"];
        if (uc.is_null()) {
            // 显式自动：alpha 0 覆盖样式层的颜色，画的时候跟随文字颜色。
            out->underline_color = Color{0, 0, 0, 0};
        } else if (uc.is_array() && (uc.size() == 3 || uc.size() == 4)) {
            int parts[4] = {0, 0, 0, 255};
            for (size_t i = 0; i < uc.size(); ++i) {
                if (!uc[i].is_number_integer()) return "uc 必须是 [r,g,b]、[r,g,b,a] 或 null";
                parts[i] = uc[i].get<int>();
                if (parts[i] < 0 || parts[i] > 255) return "uc 的通道超出 0~255";
            }
            if (parts[3] == 0) return "uc 的 alpha 不能为 0（自动色请写 null）";
            out->underline_color =
                Color{static_cast<uint8_t>(parts[0]), static_cast<uint8_t>(parts[1]),
                      static_cast<uint8_t>(parts[2]), static_cast<uint8_t>(parts[3])};
        } else {
            return "uc 必须是 [r,g,b]、[r,g,b,a] 或 null";
        }
    }
    if (j.contains("s") && j["s"].is_boolean()) out->strikeout = j["s"].get<bool>();
    if (j.contains("va")) {
        if (!j["va"].is_string()) return "va 必须是 normal / superscript / subscript";
        VertAlign va = VertAlign::Normal;
        if (!vertAlignFromName(j["va"].get<std::string>(), &va))
            return "va 必须是 normal / superscript / subscript";
        out->vert_align = va;
    }
    if (j.contains("hl")) {
        const auto& hl = j["hl"];
        if (hl.is_null()) {
            // 显式取消：写一个 alpha 为 0 的颜色，这样样式层的继承被这一层盖住。
            out->highlight = Color{0, 0, 0, 0};
        } else if (hl.is_array() && (hl.size() == 3 || hl.size() == 4)) {
            int parts[4] = {0, 0, 0, 255};
            for (size_t i = 0; i < hl.size(); ++i) {
                if (!hl[i].is_number_integer()) return "hl 必须是 [r,g,b]、[r,g,b,a] 或 null";
                parts[i] = hl[i].get<int>();
                if (parts[i] < 0 || parts[i] > 255) return "hl 的通道超出 0~255";
            }
            out->highlight = Color{static_cast<uint8_t>(parts[0]), static_cast<uint8_t>(parts[1]),
                                   static_cast<uint8_t>(parts[2]), static_cast<uint8_t>(parts[3])};
        } else {
            return "hl 必须是 [r,g,b]、[r,g,b,a] 或 null";
        }
    }
    if (j.contains("fi") && j["fi"].is_number_integer()) out->font_index = j["fi"].get<int>();
    if (j.contains("sz") && j["sz"].is_number())
        out->size = Length::abs(ptToEmu(j["sz"].get<double>()));
    if (j.contains("col")) {
        const auto& c = j["col"];
        if (!c.is_array() || c.size() < 3) return "col 必须是 [r,g,b]";
        out->color = Color::rgb(c[0].get<int>(), c[1].get<int>(), c[2].get<int>());
    }
    if (j.contains("sp")) {
        if (!j["sp"].is_number()) return "sp 必须是数字（磅）";
        out->letter_spacing = Length::abs(ptToEmu(j["sp"].get<double>()));
    }
    return std::string();
}

/**
 * 段落格式补丁：fi（字体）/ sz（字号磅）/ lf（行距倍数，240 分之一行）/ sb（段前距磅）/
 *   sa（段后距磅）/ pbb（段前分页）。
 * @param text JSON 文本
 * @param out 解析结果
 * @return 空串 = 成功；否则是给人看的原因
 */
std::string parseParaPatch(const std::string& text, ParaFormatPatch* out) {
    const nlohmann::ordered_json j = nlohmann::ordered_json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return "段落格式必须是一个 JSON 对象";
    if (j.contains("fi") && j["fi"].is_number_integer()) out->font_index = j["fi"].get<int>();
    if (j.contains("sz") && j["sz"].is_number())
        out->size = Length::abs(ptToEmu(j["sz"].get<double>()));
    if (j.contains("lr") && j["lr"].is_string()) {
        LineSpacingRule rule = LineSpacingRule::Auto;
        if (!lineSpacingRuleFromName(j["lr"].get<std::string>(), &rule))
            return "lr 只能是 auto / exact / atLeast";
        out->line_rule = rule;
    }
    if (j.contains("lf")) {
        // 倍数与 OOXML 的 w:line 同口径：整数，240 分之一行。收小数就等于允许同一个值
        //   有两种写法，而小数落进浮点之后再也回不到整数刻度。
        if (!j["lf"].is_number_integer()) return "lf 必须是 240 分之一行的整数（1.3 倍 = 312）";
        const long long v = j["lf"].get<long long>();
        if (v < 0 || v > 240 * 1000) return "lf 超出范围（0 到 1000 行）";
        out->line_240 = static_cast<int>(v);
    }
    if (j.contains("lx") && j["lx"].is_number())
        out->line_exact = Length::abs(ptToEmu(j["lx"].get<double>()));
    if (j.contains("sb") && j["sb"].is_number())
        out->space_before = Length::abs(ptToEmu(j["sb"].get<double>()));
    if (j.contains("sa") && j["sa"].is_number())
        out->space_after = Length::abs(ptToEmu(j["sa"].get<double>()));
    if (j.contains("pbb") && j["pbb"].is_boolean()) out->page_break_before = j["pbb"].get<bool>();
    if (j.contains("al") && j["al"].is_string()) {
        ParaAlign align = ParaAlign::Left;
        if (!paraAlignFromName(j["al"].get<std::string>(), &align))
            return "al 只能是 left / center / right / justify";
        out->align = align;
    }
    if (j.contains("hd")) {
        if (!j["hd"].is_number_integer()) return "hd 必须是 0 到 6 的整数（0 = 正文）";
        const long long v = j["hd"].get<long long>();
        if (v < 0 || v > kMaxHeadingLevel) return "hd 必须是 0 到 6 的整数（0 = 正文）";
        out->heading = static_cast<int>(v);
    }
    if (j.contains("li")) {
        if (!j["li"].is_string()) return "li 必须是 none / disc / circle / square / decimal";
        ListStyle style = ListStyle::None;
        if (!listStyleFromName(j["li"].get<std::string>(), &style))
            return "li 必须是 none / disc / circle / square / decimal";
        out->list = style;
    }
    if (j.contains("ll")) {
        if (!j["ll"].is_number_integer()) return "ll 必须是 0 到 8 的整数（列表层级）";
        const long long v = j["ll"].get<long long>();
        if (v < 0 || v > kMaxListLevel) return "ll 必须是 0 到 8 的整数（列表层级）";
        out->list_level = static_cast<int>(v);
    }
    if (j.contains("lst")) {
        if (!j["lst"].is_number_integer()) return "lst 必须是不小于 1 的整数（起始编号）";
        const long long v = j["lst"].get<long long>();
        if (v < 1) return "lst 必须是不小于 1 的整数（起始编号）";
        out->list_start = static_cast<int>(v);
    }
    if (j.contains("tbs")) {
        if (!j["tbs"].is_array()) return "tbs 必须是 [{p, a}] 数组（制表位）";
        if (j["tbs"].size() > 64) return "tbs 最多 64 个制表位";
        std::vector<TabStop> stops;
        for (const auto& item : j["tbs"]) {
            if (!item.is_object()) return "tbs 的每一项必须是 {p, a} 对象";
            if (!item.contains("p") || !item["p"].is_number()) return "tbs 的 p 必须是磅值（数字）";
            const double pt = item["p"].get<double>();
            if (!(pt >= 0.0) || pt > 10000.0) return "tbs 的 p 必须在 0 到 10000 磅之间";
            TabStop stop;
            stop.pos = Length::abs(ptToEmu(pt));
            if (item.contains("a")) {
                if (!item["a"].is_string()) return "tbs 的 a 只能是 left / center / right";
                if (!tabAlignFromName(item["a"].get<std::string>(), &stop.align))
                    return "tbs 的 a 只能是 left / center / right";
            }
            stops.push_back(stop);
        }
        out->tab_stops = std::move(stops);
    }
    return std::string();
}

/**
 * 对选区应用字符格式（粗体 / 斜体 / 下划线 / 字体 / 字号 / 字色）。
 *
 * 返回串是三态：空 = 改了；noop = 格式本来就一样（不提交、不进撤销栈）；
 *   其余 = 解析失败的原因。
 * @param text 补丁 JSON
 * @return 见上
 */
std::string applyCharFormat(const std::string& text) {
    CharFormat patch;
    std::string why = parseCharPatch(text, &patch);
    if (!why.empty()) return why;
    const EditOutcome oc = g_engine.applyCharFormat(patch);
    g_engine.applyPresent(oc.present);
    if (!oc.changed) return "noop";
    return std::string();
}

/**
 * 光标处的字符标记（工具栏回显）：键名与落盘同一套。
 * @param effective 非零 = 报实际生效的那一份（算上样式层与默认值）
 * @return JSON 文本
 */
std::string charFormatAt(int effective) { return g_engine.charFormatAtJson(effective != 0); }

/**
 * 光标所在段落的格式覆盖（工具栏回显）。
 * @return JSON 文本
 */
std::string paraFormatAt() { return g_engine.paraFormatAtJson(); }

/**
 * 正文标题大纲（目录数据源）：按文档顺序列出标题段落的级别、文本、起始流位置与页码。
 * @return JSON 数组文本
 */
std::string outlineJson() { return g_engine.outlineJson(); }

/**
 * 查找替换：写命令改引擎的查找状态（查找 / 定位 / 替换 / 清空），读命令取结果 JSON。
 * 与编辑同一条收尾：改状态的那几条走 finish，按引擎给的呈现方式重画覆盖层或整篇。
 */
bool findText(const std::string& query, bool match_case) {
    return finish(g_engine.findText(query, match_case));
}
bool findNextMatch() { return finish(g_engine.findNext()); }
bool findPrevMatch() { return finish(g_engine.findPrev()); }
bool replaceCurrentMatch(const std::string& text) { return finish(g_engine.replaceCurrent(text)); }
bool replaceAllMatches(const std::string& text) { return finish(g_engine.replaceAll(text)); }
bool clearSearchState() { return finish(g_engine.clearSearch()); }
std::string findResultJson() { return g_engine.findResultJson(); }

/**
 * 超链接与书签：四条改文档（设链接 / 取消链接 / 插删书签）走编辑收尾，跟随与定位只动光标；
 *   链接现状与书签列表是读命令，返回 JSON 文本。
 */
bool setLinkAt(const std::string& target, const std::string& text) {
    return finish(g_engine.setLink(target, text));
}
bool removeLinkAt() { return finish(g_engine.removeLink()); }
bool followLinkAt() { return finish(g_engine.followLink()); }
bool insertBookmarkAt(const std::string& name) { return finish(g_engine.insertBookmark(name)); }
bool removeBookmarkAt(const std::string& name) { return finish(g_engine.removeBookmark(name)); }
bool gotoBookmarkAt(const std::string& name) { return finish(g_engine.gotoBookmark(name)); }
std::string linkAtJson() { return g_engine.linkAtJson(); }
std::string bookmarksJson() { return g_engine.bookmarksJson(); }

/**
 * 域：插入走命令收尾；上下文与列表是读写两条。种类名与宿主接口同一套（空串按页码）。
 */
bool insertFieldAt(const std::string& kind_name, const std::string& name) {
    if (kind_name == "pageNumber" || kind_name.empty()) {
        return finish(g_engine.insertField(FieldKind::PageNumber, name));
    }
    if (kind_name == "pageCount") return finish(g_engine.insertField(FieldKind::PageCount, name));
    if (kind_name == "printDate") return finish(g_engine.insertField(FieldKind::PrintDate, name));
    if (kind_name == "docProperty")
        return finish(g_engine.insertField(FieldKind::DocProperty, name));
    return false;
}
bool setFieldContext(const std::string& print_date, const std::string& props_json) {
    return finish(g_engine.setFieldContext(print_date, props_json));
}
std::string fieldsJson() { return g_engine.fieldsJson(); }

/**
 * 页码设置（第一节）：格式键名、起始页码与是否重新编号。
 * @return JSON 文本 {"format":"arabic","start":1,"restart":false}
 */
std::string pageNumberingJson() {
    const PageNumbering n = g_engine.pageNumbering();
    std::ostringstream o;
    o << "{\"format\":\"" << jsonEscape(pageNumberFormatKey(n.format)) << "\",\"start\":" << n.start
      << ",\"restart\":" << (n.restart ? "true" : "false") << "}";
    return pk::checked(pk::page_numbering::kSpec, o.str());
}

/**
 * 改页码设置（只改第一节）：格式键名、起始页码（1..9999）与是否重新编号。
 * @param format_key 格式键名（arabic / romanUpper / romanLower / chinese）
 * @param start 起始页码
 * @param restart 是否从起始页码重新编号（非 0 = 是）
 * @return true = 改成了
 */
bool setPageNumbering(const std::string& format_key, int start, int restart) {
    PageNumberFormat format = PageNumberFormat::Arabic;
    if (!format_key.empty() && !pageNumberFormatFromKey(format_key, &format)) return false;
    return finish(g_engine.setPageNumbering(format, start, restart != 0));
}

/**
 * 对选区覆盖的段落应用段落格式（字体 / 字号 / 行距 / 段后距 / 段前分页）。
 * @param text 补丁 JSON
 * @return 空 = 改了；noop = 没变；其余 = 原因
 */
std::string applyParaFormat(const std::string& text) {
    ParaFormatPatch patch;
    std::string why = parseParaPatch(text, &patch);
    if (!why.empty()) return why;
    const EditOutcome oc = g_engine.applyParaFormat(patch);
    g_engine.applyPresent(oc.present);
    if (!oc.changed) return "noop";
    return std::string();
}

/**
 * 删掉选区（剪切的后一半）。没有选区时返回 false。
 */
bool deleteSelectionCommand() { return finish(g_engine.deleteSelection()); }

/**
 * 编辑统计。这几个数字是档 1 的验收依据：
 * 重排 N 行 / 重画 W×H 像素 —— 都是引擎自己记账出来的，不是估算。
 */
std::string editStatsJson() {
    const EditStats& e = g_engine.editStats();
    std::ostringstream o;
    o.setf(std::ios::fixed);
    o.precision(3);
    o << "{";
    o << "\"layoutRan\":" << (e.layout_ran ? "true" : "false") << ",";
    o << "\"relaidLines\":" << e.relaid_lines << ",";
    o << "\"totalLines\":" << e.total_lines << ",";
    o << "\"relaidParagraphs\":" << e.relaid_paragraphs << ",";
    o << "\"reusedParagraphs\":" << e.reused_paragraphs << ",";
    o << "\"suffixShifted\":" << (e.suffix_shifted ? "true" : "false") << ",";
    o << "\"totalParagraphs\":" << e.total_paragraphs << ",";
    o << "\"layoutWasFull\":" << (e.layout_was_full ? "true" : "false") << ",";
    o << "\"dirtyPageCount\":" << e.dirty_page_count << ",";
    o << "\"tablesRelaid\":" << e.tables_relaid << ",";
    o << "\"repaintedPages\":" << e.repainted_pages << ",";
    o << "\"totalPages\":" << e.total_pages << ",";
    o << "\"windowPages\":" << e.window_pages << ",";
    o << "\"windowFirstPage\":" << e.window_first_page << ",";
    o << "\"bandY0\":" << e.band_y0 << ",";
    o << "\"bandY1\":" << e.band_y1 << ",";
    o << "\"repaintedPixels\":" << e.repainted_pixels << ",";
    o << "\"repaintedX\":" << e.repainted_x << ",";
    o << "\"repaintedY\":" << e.repainted_y << ",";
    o << "\"repaintedW\":" << e.repainted_w << ",";
    o << "\"repaintedH\":" << e.repainted_h << ",";
    o << "\"frameW\":" << e.frame_w << ",";
    o << "\"frameH\":" << e.frame_h << ",";
    o << "\"framePixels\":" << (static_cast<long long>(e.frame_w) * e.frame_h) << ",";
    o << "\"layoutMs\":" << e.layout_ms << ",";
    o << "\"rebuildCompileMs\":" << e.rebuild_projection_ms << ",";
    o << "\"rebuildReused\":" << e.rebuild_reused << ",";
    o << "\"rebuildFlowMs\":" << e.rebuild_flow_ms << ",";
    o << "\"rebuildFlowPosMs\":" << e.rebuild_flowpos_ms << ",";
    o << "\"rebuildCopyMs\":" << e.rebuild_copy_ms << ",";
    o << "\"rebuildControlsMs\":" << e.rebuild_controls_ms << ",";
    // 这一轮走了哪条重建路径，以及分段局部重建被第几条判据否决 —— 只报耗时的话，
    //   抖动能把"走到了局部路径但没省下来"与"根本没走到"混成同一个读数。
    o << "\"rebuildPath\":" << e.rebuild_path << ",";
    o << "\"rebuildReject\":" << e.rebuild_reject << ",";
    o << "\"pageFpMs\":" << e.page_fp_ms << ",";
    o << "\"paintMs\":" << e.paint_ms << ",";
    o << "\"totalMs\":" << e.total_ms << ",";
    o << "\"caretFlow\":" << e.caret_flow << ",";
    // 字体按需读的账在这里也带一份：探针取的是编辑统计，排版口那份（statsJson）
    //   它读不到。这些数实时取，不用 EngineStats 的快照 —— 快照是排版结束那一刻的，
    //   而字形光栅化发生在排版之后，正是按需读的大头，用快照会把它整个漏掉。
    const EngineStats& es = g_engine.stats();
    o << "\"glyphCount\":" << es.glyph_count << ",";
    o << "\"missingGlyphCount\":" << es.missing_glyph_count << ",";
    const FontCacheTotals fc = g_engine.fonts().cacheTotals();
    o << "\"fontCacheHits\":" << fc.hits << ",";
    o << "\"fontCacheMisses\":" << fc.misses << ",";
    o << "\"fontStorageReads\":" << fc.storage_reads << ",";
    o << "\"fontStorageBytes\":" << fc.storage_bytes << ",";
    o << "\"fontIoMs\":" << fc.io_ms << ",";
    o << "\"fontResidentBytes\":" << fc.resident_bytes << ",";
    o << "\"fontStorageFailures\":" << fc.read_failures << ",";
    o << "\"fontStorageEofs\":" << fc.eof_reads << ",";
    o << "\"caretIndex\":" << e.caret_index << ",";
    o << "\"docCodepoints\":" << e.doc_codepoints << ",";
    // 字数：非空白码点数。口径在引擎里（engine.cpp 的 isSpaceCodepoint），宿主只显示。
    o << "\"wordCount\":" << e.word_count << ",";

    o << "\"caretLineAff\":" << e.caret_line_aff << ",";
    o << "\"selectionAnchor\":" << e.selection_anchor << ",";
    o << "\"selectionFocus\":" << e.selection_focus << ",";
    // 竖排标记：宿主靠它把方向键按物理方向映射（竖排上下走字、左右换列）。
    o << "\"caretVertical\":" << (e.caret_vertical ? "true" : "false") << ",";
    // 列序：中日竖排往左换列、蒙文往右换列。只给"是竖排"，左右就会按反。
    o << "\"caretBlockReversed\":" << (e.caret_block_reversed ? "true" : "false") << ",";
    o << "\"caretPage\":" << e.caret_page << ",";
    o << "\"caretVisible\":" << (e.caret_visible ? "true" : "false") << ",";
    o << "\"caretX\":" << e.caret_x_px << ",";
    o << "\"caretY\":" << e.caret_y_px << ",";
    o << "\"caretW\":" << e.caret_w_px << ",";
    o << "\"caretH\":" << e.caret_h_px << ",";
    // 表单：模式、控件数、光标所在控件、累计被拒次数
    o << "\"editMode\":" << e.edit_mode << ",";
    o << "\"controlCount\":" << e.control_count << ",";
    o << "\"caretControl\":" << e.caret_control << ",";
    o << "\"blockedEdits\":" << e.blocked_edits;
    o << "}";
    return pk::checked(pk::edit_stats::kSpec, o.str());
}

/**
 * 诊断：把当前光标的行盒几何、簇表摊平。用于"光标为什么在这儿"这类问题的取证。
 */
std::string caretReport() { return g_engine.describeCaret(); }

/**
 * 当前文档第 para 段的正文（UTF-8），供宿主显示/调试。
 *
 * 宿主拿到它只用于显示，绝不能用它自己的字符串索引去算位置 —— 偏移的单位在引擎里
 * 是码点，而 JS 字符串是 UTF-16 码元，两者在中文/上标/emoji 上必然错位。
 */
std::string documentText(int para) { return g_engine.paragraphText(para); }

/**
 * 整篇文本（段间 \n）。
 *
 * 与 documentText 分开，不是图省事：宿主每敲一个字都要一份全文（change 事件要带它），
 *   而"逐段取再拼"要 N 次跨界调用 —— 2000 段时那一圈是毫秒级的，还是每拍。
 * 拼接规则在引擎里（见 textAll）：按 \n 切就等于段边界，前提是段文本不含换行，
 *   而这条由编辑入口拒绝 U+000A / U+000D 保证。
 */
std::string documentTextAll() { return g_engine.textAll(); }

/**
 * 当前帧到底是哪一套光栅器画出来的。
 * 为什么值得专门暴露一个入口：这两个后端的输出在"帧尺寸、重画页数、写入像素数、
 * 甚至两遍渲染逐字节相等"这些指标上完全一样 —— 就是因为面板上写死了
 * "软件光栅"，而实际跑的是另一套，排查时对着一张空白的帧去怀疑几何。
 * 把来源标在面板上，是这类"指标全绿但画面上什么都没有"唯一廉价的解药。
 */
std::string rasterBackend() { return "Skia（SkCanvas + FreeType）"; }

}  // namespace

int main() { return 0; }

EMSCRIPTEN_BINDINGS(heditor) {
    emscripten::function("rasterBackend", &rasterBackend);
    emscripten::function("allocBuffer", &allocBuffer);
    emscripten::function("freeBuffer", &freeBuffer);
    emscripten::function("loadFont", &loadFont);
    emscripten::function("loadFontFromFile", &loadFontFromFile);
    emscripten::function("setFontCacheConfig", &setFontCacheConfig);
    emscripten::function("setFontRoles", &setFontRoles);
    emscripten::function("fontsJson", &fontsJson);

    emscripten::function("setZoom", &setZoom);
    emscripten::function("setPageMetrics", &setPageMetrics);
    emscripten::function("pageMetricsJson", &pageMetricsJson);
    emscripten::function("setPageGap", &setPageGap);
    emscripten::function("setContinuous", &setContinuous);
    emscripten::function("contentPx", &contentPx);
    emscripten::function("setUndoLimit", &setUndoLimit);
    emscripten::function("undoLimit", &undoLimit);
    emscripten::function("setCaretStyle", &setCaretStyle);
    emscripten::function("setSelectionStyle", &setSelectionStyle);
    emscripten::function("caretStyleJson", &caretStyleJson);
    emscripten::function("selectionStyleJson", &selectionStyleJson);
    emscripten::function("prewarmPageGlyphs", &prewarmPageGlyphs);

    emscripten::function("relayoutAndPaint", &relayoutAndPaint);
    emscripten::function("benchRelayoutPaint", &benchRelayoutPaint);

    // 档 1：编辑与光标
    emscripten::function("typeText", &typeText);
    emscripten::function("insertTextAt", &insertTextAtFlow);
    emscripten::function("backspace", &backspaceText);
    emscripten::function("deleteForward", &deleteForwardText);
    emscripten::function("splitParagraph", &splitParagraph);
    emscripten::function("mergeWithPreviousParagraph", &mergeWithPreviousParagraph);
    emscripten::function("mergeWithNextParagraph", &mergeWithNextParagraph);
    emscripten::function("moveCaret", &moveCaret);
    emscripten::function("caretToLineStart", &caretToLineStart);
    emscripten::function("caretToLineEnd", &caretToLineEnd);
    emscripten::function("caretToDocStart", &caretToDocStart);
    emscripten::function("caretToDocEnd", &caretToDocEnd);
    emscripten::function("moveCaretVertical", &moveCaretVertical);
    emscripten::function("selectAll", &selectAll);
    emscripten::function("selectCellAtFlow", &selectCellAtFlow);
    emscripten::function("cellSelectAt", &cellSelectAt);
    emscripten::function("selectWordAt", &selectWordAt);
    emscripten::function("selectParaAt", &selectParaAt);
    emscripten::function("moveSelectionTo", &moveSelectionTo);
    emscripten::function("moveImageTo", &moveImageTo);
    emscripten::function("dropSpot", &dropSpot);
    emscripten::function("setImageLayout", &setImageLayout);
    emscripten::function("watermarkJson", &watermarkJson);
    emscripten::function("setWatermark", &setWatermark);
    emscripten::function("headerFooterJson", &headerFooterJson);
    emscripten::function("setHeaderFooter", &setHeaderFooter);
    emscripten::function("enterStoryAt", &enterStoryAt);
    emscripten::function("leaveStory", &leaveStory);
    emscripten::function("activeStorySlot", &activeStorySlot);
    emscripten::function("activeStoryPage", &activeStoryPage);
    emscripten::function("select", &select);
    emscripten::function("clearSelection", &clearSelection);
    emscripten::function("selectionReport", &selectionReport);
    emscripten::function("showCaret", &showCaret);
    emscripten::function("present", &present);
    emscripten::function("caretFlowLive", &caretFlowLive);
    emscripten::function("caretPositionJson", &caretPositionJson);
    emscripten::function("setCaretPosition", &setCaretPosition);
    emscripten::function("extendTo", &extendTo);
    emscripten::function("caretVerticalNow", &caretVerticalNow);
    emscripten::function("caretBlockReversedNow", &caretBlockReversedNow);
    emscripten::function("hitTest", &hitTest);
    emscripten::function("editStatsJson", &editStatsJson);
    emscripten::function("caretReport", &caretReport);
    emscripten::function("documentText", &documentText);
    emscripten::function("documentTextAll", &documentTextAll);
    emscripten::function("undoEdit", &undoEdit);
    emscripten::function("redoEdit", &redoEdit);

    // 表单（控件是区间 + 编辑策略）
    emscripten::function("setEditMode", &setEditMode);
    emscripten::function("editMode", &editMode);
    emscripten::function("setShowBrackets", &setShowBrackets);
    emscripten::function("showBrackets", &showBrackets);
    emscripten::function("setShowControlDots", &setShowControlDots);
    emscripten::function("setShowMarks", &setShowMarks);
    emscripten::function("showMarks", &showMarks);
    emscripten::function("setShowMarginMarks", &setShowMarginMarks);
    emscripten::function("showMarginMarks", &showMarginMarks);
    emscripten::function("showControlDots", &showControlDots);
    emscripten::function("removeControlAt", &removeControlAt);
    emscripten::function("setControlPropAt", &setControlPropAt);
    emscripten::function("insertTableAt", &insertTableAt);
    emscripten::function("tableOpAt", &tableOpAt);
    emscripten::function("setCellSpecAt", &setCellSpecAt);
    emscripten::function("setRowSpecAt", &setRowSpecAt);
    emscripten::function("setTableSpecAt", &setTableSpecAt);
    emscripten::function("tableStateJson", &tableStateJson);
    emscripten::function("tableGrid", &tableGrid);
    emscripten::function("setTableColBoundary", &setTableColBoundary);
    emscripten::function("setTableRowBoundary", &setTableRowBoundary);
    emscripten::function("tableColShift", &tableColShift);
    emscripten::function("tableRowShift", &tableRowShift);
    emscripten::function("contextTargetJson", &contextTargetJson);
    emscripten::function("insertControlAt", &insertControlAt);
    emscripten::function("setControlSpecAt", &setControlSpecAt);
    emscripten::function("setControlValueAt", &setControlValueAt);
    emscripten::function("toggleControlAt", &toggleControlAt);
    emscripten::function("controlOptionAt", &controlOptionAt);
    emscripten::function("registerImage", &registerImage);
    emscripten::function("dropImage", &dropImage);
    emscripten::function("insertImageAt", &insertImageAt);
    emscripten::function("imageList", &imageList);
    emscripten::function("imageHit", &imageHit);
    emscripten::function("selectImage", &selectImage);
    emscripten::function("resizeImageAt", &resizeImageAt);
    emscripten::function("previewImageResizeAt", &previewImageResizeAt);
    emscripten::function("previewImageMoveAt", &previewImageMoveAt);
    emscripten::function("clearImagePreview", &clearImagePreview);
    emscripten::function("focusControl", &focusControl);
    emscripten::function("tabCaret", &tabCaret);
    emscripten::function("auditCall", &auditCall);
    emscripten::function("indent", &indentText);
    emscripten::function("insertTab", &insertTabText);
    emscripten::function("outdent", &outdentText);
    emscripten::function("controlAtPoint", &controlAtPoint);
    emscripten::function("controlsJson", &controlsJson);
    emscripten::function("bracketSlotsJson", &bracketSlotsJson);
    emscripten::function("linesJson", &linesJson);
    emscripten::function("describeControls", &describeControls);
    emscripten::function("blockedEdits", &blockedEdits);
    emscripten::function("rejection", &rejectionJson);
    emscripten::function("loadTextDocument", &loadTextDocument);
    // 保存 / 打开：文档进出的唯一一条路（阶段 6 的落点）。序列化不经过宿主拼字符串 ——
    //   格式由 doc::serialize 一份实现说了算，宿主只搬字节。
    emscripten::function("serializeDocument", &serializeDocument);
    emscripten::function("loadDocument", &loadDocument);
    // 剪贴板：复制是查询（不动文档），粘贴与删除是命令（自带重排与呈现）。
    //   自家格式只在本编辑器之间流转，纯文本给别的应用 —— 两条路都在引擎里落定，
    //   宿主不解释片段的内容。
    emscripten::function("copySelection", &copySelection);
    emscripten::function("pasteFragment", &pasteFragment);
    emscripten::function("pastePlainText", &pastePlainText);
    emscripten::function("deleteSelection", &deleteSelectionCommand);
    emscripten::function("applyCharFormat", &applyCharFormat);
    emscripten::function("applyParaFormat", &applyParaFormat);
    emscripten::function("charFormatAt", &charFormatAt);
    emscripten::function("paraFormatAt", &paraFormatAt);
    emscripten::function("outlineJson", &outlineJson);
    emscripten::function("findText", &findText);
    emscripten::function("findNextMatch", &findNextMatch);
    emscripten::function("findPrevMatch", &findPrevMatch);
    emscripten::function("replaceCurrentMatch", &replaceCurrentMatch);
    emscripten::function("replaceAllMatches", &replaceAllMatches);
    emscripten::function("clearSearchState", &clearSearchState);
    emscripten::function("findResultJson", &findResultJson);

    emscripten::function("setLinkAt", &setLinkAt);
    emscripten::function("removeLinkAt", &removeLinkAt);
    emscripten::function("followLinkAt", &followLinkAt);
    emscripten::function("insertBookmarkAt", &insertBookmarkAt);
    emscripten::function("removeBookmarkAt", &removeBookmarkAt);
    emscripten::function("gotoBookmarkAt", &gotoBookmarkAt);
    emscripten::function("linkAtJson", &linkAtJson);
    emscripten::function("bookmarksJson", &bookmarksJson);
    emscripten::function("insertFieldAt", &insertFieldAt);
    emscripten::function("setFieldContext", &setFieldContext);
    emscripten::function("fieldsJson", &fieldsJson);
    emscripten::function("pageNumberingJson", &pageNumberingJson);
    emscripten::function("setPageNumbering", &setPageNumbering);

    emscripten::function("pageRgba", &pageRgba);
    emscripten::function("pendingRectsJson", &pendingRectsJson);
    emscripten::function("pagesPendingBlitJson", &pagesPendingBlitJson);

    emscripten::function("setViewportAnchor", &setViewportAnchor);
    emscripten::function("windowFirstPage", &windowFirstPage);
    emscripten::function("windowPageCount", &windowPageCount);
    emscripten::function("pagePxWidth", &pagePxWidth);
    emscripten::function("pagePxHeight", &pagePxHeight);
    emscripten::function("pageGapPx", &pageGapPx);
    emscripten::function("pagesWrittenThisFrameJson", &pagesWrittenThisFrameJson);

    emscripten::function("statsJson", &statsJson);
    emscripten::function("buildStamp", &buildStamp);
}
