/**
 * 呈现：保证窗口内每页的内容新鲜，记下这一拍要上屏的矩形，并按需导出像素。
 *
 * 渲染只写页位图（内容），光标与选区是导出时才叠上去的瞬态。于是"局部重绘"
 *   退化成"页位图变了哪一块"，宿主按页上的矩形贴：没有第二份像素要跟着同步。
 * 表单标记（方括号、小点）画在页位图里，与正文共用同一份行盒几何 —— 见 page_marks.h 的 drawControlMarks。
 */

#include "core/engine/api/engine.h"
#include "core/engine/engine_impl.h"

#include "core/engine/header_footer.h"
#include "core/engine/link_scan.h"
#include "core/engine/page_marks.h"
#include "core/engine/page_raster.h"
#include "core/engine/page_recorder.h"
#include "core/engine/page_scene.h"

#include "core/utils/api/hash.h"
#include "core/utils/api/time.h"
#include "core/utils/api/units.h"
#include "core/utils/api/writing_mode.h"

#include <hb.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>

#include "core/text/api/shaper.h"

namespace heditor {
namespace {

/**
 * 页眉页脚区域的三个颜色。
 *
 * 淡化用的是白色而不是灰色：纸面本来就是白的，压白不改变它，黑字却会变浅 ——
 * 这正是 Word 的效果（正文淡下去，纸还是白的）。压灰会在页面上糊出一块灰膜。
 *
 * 三个值都属于"编辑器界面"而不是文档内容，所以不进页位图、不进配置快照：
 * 改配色只让覆盖层重算，正文页位图不动。
 */
constexpr Color kHfHintLine{178, 186, 198, 255};
constexpr Color kHfDimColor{255, 255, 255, 160};
constexpr Color kHfFrameColor{172, 180, 194, 255};

/**
 * 在页位图上描一圈虚线矩形。
 *
 * 光栅层只有实线描边，而"区域边界"这个语义必须用虚线表达：实线会被读成表格边框。
 * 按固定步长铺短横，像素级对齐全凭整数矩形。
 *
 * @param b 目标位图
 * @param r 矩形（页内像素）
 * @param c 颜色
 * @param dash 实线段长度（像素）
 * @param gap 空白段长度（像素）
 */
void dashedRect(Bitmap& b, const Rect& r, Color c, float dash, float gap) {
    const float x1 = r.x + r.w;
    const float y1 = r.y + r.h;
    if (r.w < 1.0f || r.h < 1.0f || dash <= 0.0f) return;
    for (float x = r.x; x < x1; x += dash + gap) {
        const float w = std::min(dash, x1 - x);
        b.fillRect(Rect{x, r.y, w, 1.0f}, c);
        if (r.h > 1.0f) b.fillRect(Rect{x, y1 - 1.0f, w, 1.0f}, c);
    }
    for (float y = r.y; y < y1; y += dash + gap) {
        const float h = std::min(dash, y1 - y);
        b.fillRect(Rect{r.x, y, 1.0f, h}, c);
        if (r.w > 1.0f) b.fillRect(Rect{x1 - 1.0f, y, 1.0f, h}, c);
    }
}

/**
 * 覆盖场景的值指纹：层序固定，矩形按位混入。
 * @param s 覆盖场景
 * @returns 指纹
 */
uint64_t overlayRoot(const OverlayScene& s) {
    uint64_t h = kFnvBasis;
    // 配色先混：改颜色不改矩形，但矩形里画出来的像素全变（见 OverlayScene::style）。
    h = fnvMix(h, s.style);
    for (const OverlayItem& it : s.items) {
        h = fnvMix(h, static_cast<uint64_t>(it.layer));
        h = fnvMixFloat(h, it.rect.x);
        h = fnvMixFloat(h, it.rect.y);
        h = fnvMixFloat(h, it.rect.w);
        h = fnvMixFloat(h, it.rect.h);
    }
    return h;
}

/**
 * 覆盖场景里有没有一层上的同一个矩形。
 * @param s 覆盖场景
 * @param layer 层
 * @param r 矩形
 * @returns 有没有
 */
bool overlayHas(const OverlayScene& s, OverlayLayer layer, const Rect& r) {
    for (const OverlayItem& it : s.items) {
        if (it.layer != layer) continue;
        if (it.rect.x == r.x && it.rect.y == r.y && it.rect.w == r.w && it.rect.h == r.h)
            return true;
    }
    return false;
}

/**
 * 把分带范围扩到整条行带：带边界只许落在两行之间的空隙里。
 *
 * 差异给的范围是"变化项的外接矩形"，而浮动图那一项的范围就是图框本身 —— 图的上边或下边
 * 可以落在某一行文字中间。带着这样的边界去擦除，被擦掉的那半行如果基线在边界外就整行
 * 不重画（半行白）；边界下半截擦不到则旧墨与新墨叠着（看着加粗）。两种都只在"图的上下
 * 边界压着字"时出现，正是缓慢拖动浮动图时看到的那一幕。
 *
 * 行带之间的分界取的是两行中线，本来就是空隙；所以把范围扩到"与它相交的每一条行带"，
 * 带边就自动落在空隙里。没有行带相交时（变化只涉及表格线或页边）原样返回。
 *
 * @param in 这一拍的绘制输入
 * @param page 页号
 * @param band 差异给出的分带范围
 * @return 对齐到行带之后的范围
 */
Band bandToLineGaps(const RenderInput& in, int page, const Band& band) {
    const float page_w = in.cfg->page.width_pt;
    const float page_h = in.cfg->page.height_pt;
    const std::vector<Rect> bands = lineBandsForPage(in, page, page_w, page_h);
    float lo = band.lo_pt;
    float hi = band.hi_pt;
    for (const Rect& b : bands) {
        if (b.h <= 0.0f) continue;  // 不在这一页的行
        if (b.y + b.h < band.lo_pt || b.y > band.hi_pt) continue;
        lo = std::min(lo, b.y);
        hi = std::max(hi, b.y + b.h);
    }
    return Band{lo, hi};
}

}  // namespace

void EditorEngine::repaint() {
    // 窗口取本次布局的页数，不能锁在"上一次画过多少页"上：文档从 N 页涨到 N+1 页时
    //   （页尾敲字、内容溢出到下一页），锁住的话新页永远不进窗口 —— 表现为"字打进去了，
    //   屏幕上什么都没多"，而且不会自愈。
    const int total = std::max(1, impl_->stats_.page_count);
    // 视口锚点把呈现范围缩到"看得见的那几页"。窗口越大，宿主每拍要维护的画布越多，
    //   而这一笔不随脏矩形变小（见 setViewportAnchor）。
    //   锚点越界时夹回文档范围内：文档变短、页度量变了都会让旧锚点失效，
    //   夹一下比要求每个调用方自己算安全。
    int first = 0;
    int count = total;
    if (impl_->vp_count_ > 0) {
        first = std::max(0, std::min(impl_->vp_first_page_, total - 1));
        count = std::max(1, std::min(impl_->vp_count_, total - first));
    }
    presentInternal(first, count);
}

void EditorEngine::applyPresent(Present present) {
    switch (present) {
        case Present::None:
            return;
        case Present::Repaint:
            repaint();
            return;
        case Present::RepaintAfterEdit:
            repaintAfterEdit();
            return;
    }
}

void EditorEngine::setViewportAnchor(int first_page, int page_count) {
    impl_->vp_first_page_ = first_page;
    impl_->vp_count_ = page_count;
}

int EditorEngine::pagePxWidth() const { return pagePxWidthOf(impl_->cfg_); }

int EditorEngine::pagePxHeight() const { return pagePxHeightOf(impl_->cfg_); }

int EditorEngine::pageGapPx() const { return pageGapPxOf(impl_->cfg_); }

/**
 * 预热带的像素高度。两行多一点：字形画进去不会被上下裁掉，缓存才存得住。
 */
constexpr int kPrewarmBandPx = 96;

/**
 * 预热时字形的纵向落点（预热带的局部像素）。
 *
 * 取在带的中部：给上行伸展与带下缘都留出余地，免得幅面大的字形被裁。
 */
constexpr float kPrewarmYOffsetPx = 40.0f;

/**
 * 预热一页的字形：把 mask 光栅一遍送进字形缓存，画面一个像素都不动。
 *
 * 靶子是一条页宽的窄带（见 prewarm_ 的说明）。字形按真实横向坐标画进去 ——
 *   横向是亚像素定位（Skia 侧 setSubpixel），横向小数相位不同就是另一份 mask，
 *   水平挪一下就把预热做废了。纵向只把整数部分挪走、小数相位原样保留，让字形
 *   落进这条带里；纵向相位不进缓存键（掩码的纵向落点由 blit 决定）。
 */
int EditorEngine::prewarmPageGlyphs(int page) {
    if (impl_->body_.layout.glyphs.empty() || page < 0) return 0;
    ensureRenderSetup();
    const int page_px_w = pagePxWidth();
    const int page_px_h = pagePxHeight();
    if (page_px_w <= 0 || page_px_h <= 0) return 0;
    // 带高取两行多一点：字形不会被上下裁掉，缓存才存得住（见 rasterizeGlyph 的 uncut）。
    if (impl_->prewarm_.width() != page_px_w || impl_->prewarm_.height() != kPrewarmBandPx) {
        impl_->prewarm_.reset(page_px_w, kPrewarmBandPx);
    }
    // 必须与页位图共用字体表：字形缓存按 strike 规格索引，规格里含字体对象的身份，
    //   各建一份 SkTypeface 就是两份互不相见的缓存：预热会静默地什么都不做
    //   （症状只是"没变快"）。
    impl_->prewarm_.shareFonts(impl_->font_owner_);
    impl_->prewarm_.clear(impl_->cfg_.page_fill);

    const float density = impl_->cfg_.density;
    const float units_to_px = density / kFontScalePerPt;
    std::vector<uint32_t> ids;
    std::vector<float> xs;
    std::vector<float> ys;
    hb_font_t* run_font = nullptr;
    Color run_color{};
    float run_rot = 0.0f;
    auto flush = [&]() {
        if (ids.empty()) return;
        impl_->prewarm_.drawGlyphs(
            GlyphBatch{ids.data(), xs.data(), ys.data(), static_cast<int>(ids.size())},
            GlyphPaint{run_font, units_to_px, run_color, run_rot});
        ids.clear();
        xs.clear();
        ys.clear();
    };
    int n = 0;
    // 只过这一页的字形，不整篇筛。预热是逐页调用的，整篇筛会让每次预热都付 O(全篇)。
    for (int k : impl_->body_.layout.glyphsOnPage(page)) {
        const PlacedGlyph& pg = impl_->body_.layout.glyphs[static_cast<size_t>(k)];
        if (!pg.font) continue;
        hb_font_t* f = pg.font->hb();
        if (!ids.empty() && (f != run_font || pg.color != run_color || pg.rotate_deg != run_rot)) {
            flush();
        }
        if (ids.empty()) {
            run_font = f;
            run_color = pg.color;
            run_rot = pg.rotate_deg;
        }
        const float y = pg.y_pt * density;
        ids.push_back(pg.glyph_id);
        xs.push_back(pg.x_pt * density);
        ys.push_back(y - std::floor(y) + kPrewarmYOffsetPx);
        ++n;
    }
    flush();
    return n;
}

bool EditorEngine::pageBitmapUsable(int page) const {
    return impl_->pages_.usable(page, pagePxWidth(), pagePxHeight());
}

RenderInput EditorEngine::renderInput() {
    RenderInput in;
    in.doc = &document();
    in.layout = &impl_->body_.layout;
    in.blocks = &impl_->body_.stream.full();
    in.control_node_ids = &impl_->body_.control_node_ids;
    in.images = &impl_->images_;
    in.controls = &impl_->body_.controls;
    in.caret = &impl_->caret_;
    in.fonts = &impl_->fonts_;
    in.cfg = &impl_->cfg_;
    in.mode = impl_->mode_;
    in.watermark = watermark();
    in.hf = &impl_->hf_;
    in.body_areas = &impl_->body_areas_;
    in.story_slot = doc::storySlot(impl_->story_);
    in.story_page = impl_->story_.isBody() ? -1 : impl_->story_page_;
    in.marks_shown = marksShown();
    in.control_geometry = &impl_->control_geometry_;
    in.float_preview = floatPreview();
    in.field_ctx = &impl_->field_ctx_;
    in.page_numbering = pageNumbering();
    return in;
}

void EditorEngine::rasterPageInto(int page, std::optional<Band> band, PageScene* scene) {
    PageSlot& pb = impl_->pages_.at(page);
    const int pw = pagePxWidth();
    const int ph = pagePxHeight();
    if (pb.px.width() != pw || pb.px.height() != ph) {
        pb.px.reset(pw, ph);
        // 与其余位图共用同一张字体表：字形缓存按 strike 规格索引，规格里含字体对象的
        //   身份，各建一份就是互不相见的几份缓存，预热会静默地什么都不做。
        pb.px.shareFonts(impl_->font_owner_);
        pb.valid = false;
    }
    pb.px.resetPaintedPixels();
    PageRasterCost cost;
    if (!band.has_value()) {
        // 整页：先只记录（不碰像素），再按场景重放。同一份 drawPage 既定义了几何，
        //   也定义了重放顺序；记录与重放分两步，绘制只有一份实现。
        if (scene != nullptr) scene->ops.clear();
        PageScene local;
        PageScene* target = (scene != nullptr) ? scene : &local;
        RecordingSink recorder(target, pb.px.width(), pb.px.height(), nullptr);
        drawPage(recorder, renderInput(), page, std::nullopt, nullptr);
        rasterPageScene(pb.px, *target, &cost);
    } else {
        // 分带：按这一带记录，指令只覆盖带内；重放的是带内指令，带外像素不动。
        //   记录进临时场景，不写回 PageSlot —— 带内指令不能当作整页指令复用。
        PageScene band_scene;
        RecordingSink recorder(&band_scene, pb.px.width(), pb.px.height(), nullptr);
        drawPage(recorder, renderInput(), page, band, nullptr);
        rasterPageScene(pb.px, band_scene, &cost);
    }
    impl_->raster_fill_ms_ += cost.fill_ms;
    impl_->raster_glyph_ms_ += cost.glyph_ms;
    // 场景由 present 在光栅之后写回；这里只记光栅配置版本，供查询类入口判断可读性。
    pb.raster_sig = impl_->pages_.signature();
    pb.valid = true;
    impl_->raster_glyphs_ += static_cast<int>(pb.px.paintedGlyphs());
    impl_->raster_glyph_bounds_ms_ += pb.px.glyphBoundsMs();
}

void EditorEngine::trimPageCache(int first_page, int count) {
    impl_->pages_.trim(first_page, count);
}

/**
 * 记一块"这一页的像素变了"。页内像素坐标，且是累积的（自上次取走以来）。
 *
 * 合并规则：相交或相接的并成一个（光标擦旧画新就是这种），相距远的不并 ——
 *   并了会把中间一大片没变的像素也传上去。条数超过 16 时退回一个并集：
 *   一页几十个表单标记时逐条传反而更贵，而这一条只是"上界"，宁可多传不可少传。
 */
void EditorEngine::notePageDirty(int page, const Rect& r) { impl_->pages_.noteDirty(page, r); }

std::vector<Rect> EditorEngine::takePendingRects(int page) { return impl_->pages_.takeDirty(page); }

/**
 * 有累积脏矩形的页号（升序）。与 takePendingRects 的分工见头文件。
 */
std::string EditorEngine::pagesPendingBlitJson() const {
    const std::vector<int> pages = impl_->pages_.pagesWrittenThisFrame();
    std::ostringstream o;
    o << "[";
    for (size_t i = 0; i < pages.size(); ++i) {
        if (i != 0) o << ",";
        o << pages[i];
    }
    o << "]";
    return o.str();
}

std::string EditorEngine::takePendingRectsJson(int page) {
    const std::vector<Rect> rs = takePendingRects(page);
    const int pw = pagePxWidth();
    const int ph = pagePxHeight();
    std::ostringstream o;
    o << "[";
    bool first = true;
    for (const Rect& r : rs) {
        // 取整向外扩：宁可多传一行，不能少传 —— 少传的那一行会留在画布上，
        //   而它是上一帧的像素，看起来就是"版面上一条旧墨迹"。
        int x0 = static_cast<int>(std::floor(r.x));
        int y0 = static_cast<int>(std::floor(r.y));
        int x1 = static_cast<int>(std::ceil(r.x + r.w));
        int y1 = static_cast<int>(std::ceil(r.y + r.h));
        x0 = std::max(0, std::min(x0, pw));
        y0 = std::max(0, std::min(y0, ph));
        x1 = std::max(x0, std::min(x1, pw));
        y1 = std::max(y0, std::min(y1, ph));
        if (x1 <= x0 || y1 <= y0) continue;
        if (!first) o << ",";
        first = false;
        o << "{\"x\":" << x0 << ",\"y\":" << y0 << ",\"w\":" << (x1 - x0) << ",\"h\":" << (y1 - y0)
          << "}";
    }
    o << "]";
    return o.str();
}

size_t EditorEngine::pageBytes(int page) const {
    if (!pageBitmapUsable(page)) return 0;
    const PageSlot* pb = impl_->pages_.find(page);
    return (pb == nullptr) ? 0 : pb->px.byteSize();
}

const uint8_t* EditorEngine::pagePixels(int page) const { return pageDisplayPixels(page); }

/**
 * 一次呈现：保证窗口内每一页的内容新鲜，并记下这一拍变了的矩形。
 *
 * 这里不产生任何整窗像素：渲染只写页位图，光标与选区是导出时才叠上去的瞬态
 *   （见 pageDisplayPixels）。于是没有槽（页的位置由页号直接定，宿主自己就算得出）、
 *   没有"这一格装的是别的页"（页位图按页号索引，窗口平移不产生像素工作）、
 *   也没有"擦旧瞬态"（瞬态不在任何可写位图里，下一次导出从干净的页位图重来）——
 *   最后这一条把"记漏一次就永久残留"那个失败模式整类消掉了。
 *
 * 四段各占一个计时点：窗口夹取 → 逐页光栅 → 覆盖层差集 → 记账与光标读数。
 */
void EditorEngine::presentInternal(int first_page, int count) {
    FrameTiming tm;
    ensureRenderSetup();
    // 光栅签名在这里按当前状态重算一次：它只管缩放、页度量这些所有页共同的参数。
    //   内容是否变了由 PageScene 的根判断；两者分开之后，新增一种画法只需要在场景里
    //   加一项，不必再往这里的清单上补一项。
    impl_->pages_.setSignature(rasterSignatureNow());
    // 光栅那一组由 drawPage 累加，末尾一次性上报。
    impl_->raster_glyphs_ = 0;
    impl_->raster_glyph_bounds_ms_ = 0.0;
    impl_->raster_fill_ms_ = 0.0;
    impl_->raster_glyph_ms_ = 0.0;

    const int total_pages = std::max(1, impl_->stats_.page_count);
    if (first_page < 0) first_page = 0;
    if (first_page > total_pages - 1) first_page = total_pages - 1;
    count = std::max(1, std::min(count, total_pages - first_page));
    count = std::min(count, 64);  // 防御：异常文档别把窗口撑爆

    impl_->win_first_page_ = first_page;
    impl_->win_page_count_ = count;

    // 场景在这里按页构建；新旧两版一比就知道哪几项变了、脏矩形在哪。
    //   旧实现用页/行/表/浮动图四组指纹分别回答"哪里变了"，现在只剩一份场景。
    impl_->edit_stats_.dirty_page_count = 0;
    impl_->edit_stats_.scene_built_pages = 0;
    impl_->edit_stats_.scene_reused_pages = 0;
    impl_->last_dirty_pages_.clear();
    FrameDirty led;
    tm.setup_end = Clock::now();

    // 一、内容。
    const RenderInput render_in = renderInput();
    rasterWindowPages(first_page, count, sceneInputKey(render_in), render_in, &led);
    tm.raster_end = Clock::now();

    // 二、覆盖层。层序由 OverlayScene 的数组顺序表达：选区、图片手柄、光标。
    syncOverlayLayers(first_page, count, &led);
    // 窗口外的页不留覆盖账：它记的是"上一拍这一页叠了什么"，而那一页已经不在画布上。
    //   留着的话，读 pageRgba(窗口外的页) 会得到一个过期光标 —— 探针正是那么读的。
    impl_->pages_.clearOverlaysOutside(first_page, count);
    tm.overlay_end = Clock::now();

    // 三、记账。
    impl_->edit_stats_.repainted_pixels = led.px;
    impl_->stats_.painted_glyphs = impl_->raster_glyphs_;
    impl_->edit_stats_.frame_w = frameWidth();
    impl_->edit_stats_.frame_h = frameHeight();
    impl_->edit_stats_.repainted_x = led.any ? static_cast<int>(std::floor(led.ux0)) : 0;
    impl_->edit_stats_.repainted_y = led.any ? static_cast<int>(std::floor(led.uy0)) : 0;
    impl_->edit_stats_.repainted_w = led.any ? static_cast<int>(std::ceil(led.ux1 - led.ux0)) : 0;
    impl_->edit_stats_.repainted_h = led.any ? static_cast<int>(std::ceil(led.uy1 - led.uy0)) : 0;
    std::sort(impl_->last_dirty_pages_.begin(), impl_->last_dirty_pages_.end());
    tm.ledger_end = Clock::now();

    // 四、光标与表单读数，以及这一拍的分段账。
    recordCaretStats();
    tm.caret_end = Clock::now();

    const double paint_ms = spanMs(tm.t0, tm.caret_end);
    impl_->stats_.paint_ms = paint_ms;
    impl_->stats_.paint_fill_ms = impl_->raster_fill_ms_;
    impl_->stats_.paint_glyph_ms = impl_->raster_glyph_ms_;
    // 记账那一笔含在字形时间里，这里只是把它单独报出来（口径见 EngineStats）。
    //   取数的时机在整页循环之后、各页位图重置记账之前 —— 与 painted_glyphs 同一份账。
    impl_->stats_.paint_glyph_bounds_ms = impl_->raster_glyph_bounds_ms_;
    // 减掉前两段，剩下的就是"脏矩形记账 + 导出准备"这一段 —— 比再插一个计时点更不容易漏。
    impl_->stats_.paint_present_ms =
        std::max(0.0, paint_ms - impl_->raster_fill_ms_ - impl_->raster_glyph_ms_);
    impl_->stats_.paint_pre_ms = spanMs(tm.t0, tm.setup_end);
    impl_->stats_.paint_swap_ms = spanMs(tm.setup_end, tm.raster_end);
    impl_->stats_.paint_transient_ms = spanMs(tm.raster_end, tm.overlay_end);
    impl_->stats_.paint_overlay_ms = spanMs(tm.overlay_end, tm.ledger_end);
    impl_->stats_.paint_ledger_ms = spanMs(tm.ledger_end, tm.caret_end);
    impl_->stats_.paint_report_ms = msSince(tm.caret_end);
    impl_->stats_.frame_width = frameWidth();
    impl_->stats_.frame_height = frameHeight();
    impl_->edit_stats_.paint_ms = paint_ms;
    impl_->edit_stats_.total_pages = total_pages;
    impl_->edit_stats_.window_pages = count;
    impl_->edit_stats_.window_first_page = first_page;
    // 合计只算这一拍真正发生过的段：排版账是"最近一次"的，没有重排的这一拍不能把它加进来，
    //   否则光标闪烁会每次多报一次排版耗时。
    impl_->edit_stats_.total_ms = paint_ms;
    if (impl_->edit_stats_.layout_ran) {
        impl_->edit_stats_.total_ms += impl_->edit_stats_.layout_ms + impl_->edit_stats_.page_fp_ms;
    }

    // 字形缓存的预算与占用（Skia 的全局 strike 缓存）。
    impl_->stats_.glyph_cache_bytes = impl_->font_owner_.glyphCacheUsedBytes();
    impl_->stats_.glyph_cache_limit = impl_->font_owner_.glyphCacheBudgetBytes();
}

/**
 * 记一笔脏矩形：面积、窗口坐标下的并集盒、这一拍写过哪几页。
 *
 * @param led 这一帧的账
 * @param page 页号
 * @param r 页内脏矩形（设备像素）
 * @param first_page 窗口的第一页
 * @param step 一页跨的像素（页高 + 页间隙）
 */
void EditorEngine::noteFrameDirty(FrameDirty* led, int page, const Rect& r, int first_page,
                                  int step) {
    if (!(r.w > 0.0f) || !(r.h > 0.0f)) return;
    notePageDirty(page, r);
    led->px += static_cast<long long>(std::ceil(r.w)) * static_cast<long long>(std::ceil(r.h));
    // 页内 y -> 窗口 y：页号是绝对的，窗口只是"从哪一页开始看"。
    const float wy = static_cast<float>((page - first_page) * step) + r.y;
    if (!led->any) {
        led->ux0 = r.x;
        led->uy0 = wy;
        led->ux1 = r.x + r.w;
        led->uy1 = wy + r.h;
        led->any = true;
    } else {
        led->ux0 = std::min(led->ux0, r.x);
        led->uy0 = std::min(led->uy0, wy);
        led->ux1 = std::max(led->ux1, r.x + r.w);
        led->uy1 = std::max(led->uy1, wy + r.h);
    }
    if (std::find(impl_->last_dirty_pages_.begin(), impl_->last_dirty_pages_.end(), page) ==
        impl_->last_dirty_pages_.end()) {
        impl_->last_dirty_pages_.push_back(page);
    }
}

/**
 * 这一拍场景是否可复用的输入键。
 *
 * 某一项漏进来的后果不对称：漏了"只读态"会让括号留在控件上，漏了"浮动图预览"会让拖动
 *   时图不动 —— 两种都不报错，只是画面对不上。
 * @param in 这一拍的排版输入
 * @return 输入键
 */
uint64_t EditorEngine::sceneInputKey(const RenderInput& in) const {
    uint64_t key = impl_->pages_.signature();
    key = fnvMix(key, static_cast<uint64_t>(impl_->mode_));
    for (int ci = 0; ci < impl_->body_.controls.size(); ++ci) {
        key = fnvMix(key, impl_->body_.controls.at(ci).read_only ? 1ull : 0ull);
    }
    // 页眉页脚里的控件只读态同样决定括号与控件标记的画法：六组片段各混一遍，
    //   只混正文的话改页眉里一个字段的只读位既不重建场景也不记脏。
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        const ControlSet* sets[2] = {&impl_->hf_.headers[v].content.controls,
                                     &impl_->hf_.footers[v].content.controls};
        for (const ControlSet* cs : sets) {
            for (int ci = 0; ci < cs->size(); ++ci) {
                key = fnvMix(key, cs->at(ci).read_only ? 1ull : 0ull);
            }
        }
    }
    key = fnvMix(key, static_cast<uint64_t>(in.float_preview.id));
    key = fnvMixFloat(key, in.float_preview.dx_pt);
    key = fnvMixFloat(key, in.float_preview.dy_pt);
    key = fnvMix(key, in.float_preview.placed ? 1ull : 0ull);
    // 页眉页脚不走正文重排：它变了之后"这一页的场景还算不算数"只能靠这一个摘要回答。
    //   漏了它，改完页眉的画面会停在旧像素上，而排版、修订与命令回执都是对的。
    key = fnvMix(key, hfSignature(impl_->hf_));
    return key;
}

/**
 * 逐页把窗口内的内容画新。
 *
 * 竖排页仍整页重画：行带在竖排下会变成竖条，而擦除与字形筛选都按纵轴写。本条与旧实现
 *   同口径；换成任意矩形重放之后再单独处理。
 * @param first_page 窗口第一页
 * @param count 窗口页数
 * @param scene_key 这一拍的场景输入键
 * @param in 排版输入
 * @param led 这一帧的账（脏矩形记进来）
 */
void EditorEngine::rasterWindowPages(int first_page, int count, uint64_t scene_key,
                                     const RenderInput& in, FrameDirty* led) {
    const float density = impl_->cfg_.density;
    const int page_px_w = pagePxWidth();
    const int page_px_h = pagePxHeight();
    const int step = page_px_h + pageGapPx();
    const Rect page_bounds{0.0f, 0.0f, impl_->cfg_.page.width_pt, impl_->cfg_.page.height_pt};
    int rastered = 0;
    double scene_ms = 0.0;
    double diff_ms = 0.0;
    for (int i = 0; i < count; ++i) {
        const int page = first_page + i;
        const PageSlot* prev_slot = impl_->pages_.find(page);
        PageScene scene;
        if (!impl_->layout_pending_ && prev_slot != nullptr && prev_slot->scene != nullptr &&
            prev_slot->scene_input_key == scene_key) {
            scene = *prev_slot->scene;
            ++impl_->edit_stats_.scene_reused_pages;
        } else {
            const auto t_scene = Clock::now();
            scene = buildPageScene(in, page);
            // 场景构建本身也要计时：全篇重排那一拍通常所有页都新鲜，若只在"不新鲜"分支累加，
            //   统计会读成 0，看起来像这一项已经不干活了。
            scene_ms += msSince(t_scene);
            ++impl_->edit_stats_.scene_built_pages;
        }
        if (impl_->pages_.fresh(page, scene, page_px_w, page_px_h)) continue;
        ++rastered;
        ++impl_->edit_stats_.dirty_page_count;

        const bool has_prev = prev_slot != nullptr && prev_slot->valid &&
                              prev_slot->raster_sig == impl_->pages_.signature() &&
                              prev_slot->px.width() == page_px_w &&
                              prev_slot->px.height() == page_px_h;
        bool vertical = false;
        for (int k : impl_->body_.layout.linesOnPage(page)) {
            if (impl_->body_.layout.lines[static_cast<size_t>(k)].vertical) {
                vertical = true;
                break;
            }
        }
        SceneDiff scene_diff;
        if (has_prev) {
            const auto t_diff = Clock::now();
            scene_diff = diffPageScene(prev_slot->scene.get(), scene, page_bounds);
            diff_ms += msSince(t_diff);
        }

        const bool full = !has_prev || vertical || scene_diff.full_page;
        if (full) {
            rasterPageInto(page, std::nullopt, &scene);
            noteFrameDirty(
                led, page,
                Rect{0.0f, 0.0f, static_cast<float>(page_px_w), static_cast<float>(page_px_h)},
                first_page, step);
            impl_->edit_stats_.band_y0 = 0;
            impl_->edit_stats_.band_y1 = page_px_h;
        } else if (scene_diff.band.hi_pt > scene_diff.band.lo_pt) {
            // 分带边界对齐到行带空隙：差异给的范围可能切在某一行中间（浮动图的上/下边
            //   就是那样），带着它去擦会擦掉半行、又不重画那一行。
            const Band band = bandToLineGaps(in, page, scene_diff.band);
            rasterPageInto(page, band, nullptr);
            // 取整口径与 notePageDirty 的取整完全一致（floor 起点 / ceil 终点）：
            //   少取一行就是"版面上留一条旧墨迹"，只在恰巧跨半像素时出现。
            const float y0 = std::max(0.0f, band.lo_pt * density - 1.0f);
            const float y1 = std::min(static_cast<float>(page_px_h), band.hi_pt * density + 1.0f);
            noteFrameDirty(led, page,
                           Rect{0.0f, y0, static_cast<float>(page_px_w), std::max(1.0f, y1 - y0)},
                           first_page, step);
            impl_->edit_stats_.band_y0 = static_cast<int>(y0);
            impl_->edit_stats_.band_y1 = static_cast<int>(y1);
        } else {
            // root 变了却没有可用的差异：保守起见整页重画，不能停在旧像素上。
            rasterPageInto(page, std::nullopt, &scene);
            noteFrameDirty(
                led, page,
                Rect{0.0f, 0.0f, static_cast<float>(page_px_w), static_cast<float>(page_px_h)},
                first_page, step);
            impl_->edit_stats_.band_y0 = 0;
            impl_->edit_stats_.band_y1 = page_px_h;
        }
        PageSlot& slot = impl_->pages_.at(page);
        slot.scene = std::make_shared<PageScene>(std::move(scene));
        slot.scene_input_key = scene_key;
        slot.raster_sig = impl_->pages_.signature();
        slot.valid = true;
    }
    impl_->edit_stats_.repainted_pages = rastered;
    // 这一项记"构建场景 + 比新旧两版"的耗时。字段名沿用旧的 page_fp_ms，
    //   宿主与探针的面板不必跟着改。
    impl_->stats_.page_fp_ms = scene_ms + diff_ms;
    impl_->edit_stats_.page_fp_ms = scene_ms + diff_ms;
    // 淘汰放在所有光栅之后：这一拍用到的页一页都不能丢，窗口外再按距离释放。
    trimPageCache(first_page, count);
}

/**
 * 覆盖层差集：这一页该叠的矩形与上一拍记下的那份一比，变了的记脏。
 *
 * 只有真的变了才记脏 —— 光标每闪一下都会走这里，没变的页不该产生任何上传。配色也要比：
 *   同样的矩形里画的是另一种颜色时，差集是空的，但那一块像素必须重贴。
 * @param first_page 窗口第一页
 * @param count 窗口页数
 * @param led 这一帧的账
 */
void EditorEngine::syncOverlayLayers(int first_page, int count, FrameDirty* led) {
    const int step = pagePxHeight() + pageGapPx();
    for (int i = 0; i < count; ++i) {
        const int page = first_page + i;
        PageSlot* slot = impl_->pages_.find(page);
        if (slot == nullptr) continue;
        OverlayScene now;
        collectTransient(page, &now);
        now.root = overlayRoot(now);
        const OverlayScene& prev = slot->overlay;
        if (prev.root == now.root) continue;
        // 配色变了：同样的矩形里画的是另一种颜色，整个矩形都得重贴。
        const bool restyled = prev.style != now.style;
        for (const OverlayItem& it : prev.items) {
            if (restyled || !overlayHas(now, it.layer, it.rect)) {
                noteFrameDirty(led, page, it.rect, first_page, step);
            }
        }
        for (const OverlayItem& it : now.items) {
            if (restyled || !overlayHas(prev, it.layer, it.rect)) {
                noteFrameDirty(led, page, it.rect, first_page, step);
            }
        }
        slot->overlay = std::move(now);
    }
}

/**
 * 光标与表单那一组读数。
 *
 * 一次算完：caret() 是投影（含一次二分），反复调既没必要，也让读数有可能落在两个状态
 *   之间（下一次投影的代价换来的是"同一帧里的数来自同一处"）。
 *
 * 坐标口径：caret_x / caret_y 是页内像素，页号另给。宿主按 (页号 x 步距) 加回去 ——
 *   引擎不产出任何"窗口内的 y"（那会让同一个光标在窗口挪动前后给出两个数）。
 */
void EditorEngine::recordCaretStats() {
    int caret_page = -1;
    const Rect cr = caretRectPx(&caret_page);
    impl_->edit_stats_.caret_flow = impl_->caret_.position().flow;
    impl_->edit_stats_.caret_line_aff = caretLineAffinity();
    {
        const Range sel_now = selection();
        impl_->edit_stats_.selection_anchor = sel_now.anchor;
        impl_->edit_stats_.selection_focus = sel_now.focus;
    }
    impl_->edit_stats_.caret_vertical = caretVertical();
    impl_->edit_stats_.caret_block_reversed = caretBlockReversed();
    impl_->edit_stats_.caret_page = impl_->caret_.caretPage();
    // 光标只在可插入位置上现形：表单模式的控件之外、只读模式里一律不画（见 caretInsertable）。
    //   选中图片时也不画：那是一条对象选区，文本光标留着只会叠在图的右边线上，
    //   把把手盖住（那一段既看不清也点不准）。
    impl_->edit_stats_.caret_visible = (caretShown() && cr.w > 0.0f);
    impl_->edit_stats_.caret_x_px = static_cast<int>(cr.x);
    impl_->edit_stats_.caret_y_px = static_cast<int>(cr.y);
    impl_->edit_stats_.caret_w_px = static_cast<int>(cr.w);
    impl_->edit_stats_.caret_h_px = static_cast<int>(cr.h);
    (void)caret_page;

    // 表单
    // caret_control 用 include_end = true：光标停在字段末尾也算"在这个控件里"，
    //   与编辑归属同一口径（focusedControlIndex），两者永远不会互相矛盾。
    // 例外是点画布带进来的归属提示：共享边界上它比"最内层"更准，走同一个
    //   focusedControlIndex（面板/探针看到的必须与实际落笔的字段一致）。
    impl_->edit_stats_.edit_mode = static_cast<int>(impl_->mode_);
    impl_->edit_stats_.caret_control = focusedControlIndex();
    impl_->edit_stats_.blocked_edits = impl_->rejections_.count;
    impl_->edit_stats_.caret_index = impl_->caret_.cpAtFlow(caret());
    for (int i = 0; i < impl_->caret_.caretBlock() && i < static_cast<int>(blocks().size()); ++i) {
        impl_->edit_stats_.caret_index += blocks()[static_cast<size_t>(i)].cp_text.size();
    }

    // 本轮有没有重排：只有呈现这一步能回答，所以这一格仍在这里结算。数字本身由
    //   relayout() 发布，这里不改写 —— 它们是"最近一次排版"的账，不是"这一拍"的。
    impl_->edit_stats_.layout_ran = impl_->layout_pending_;
    if (impl_->layout_pending_) impl_->layout_pending_ = false;
}

/**
 * 这一页现在该叠哪些覆盖项：选区矩形（页内像素）+ 图片手柄 + 光标矩形。
 *
 * 一处算、两处用：presentInternal 按页算差集，pageDisplayPixels 按页取来叠。
 *   两处各写一份的话，"记脏的矩形"与"画上去的矩形"迟早分叉 —— 那正是旧版
 *   transient_dirty 漏 93 px 的形状（画了但没记，画布上留一块旧像素）。
 */
void EditorEngine::collectTransient(int page, OverlayScene* out) const {
    out->items.clear();
    // 配色指纹：这几色决定覆盖项画出来的像素。颜色变了而矩形没变时，靠它判这一页脏。
    //   区域指示器的三色目前是常量，一并混进来：将来收进配置时这里不必再补。
    const Color colors[9] = {impl_->cfg_.selection_color,
                             impl_->cfg_.image_mark,
                             impl_->cfg_.caret_color,
                             kHfHintLine,
                             kHfDimColor,
                             kHfFrameColor,
                             impl_->cfg_.find_match_color,
                             impl_->cfg_.find_current_color,
                             impl_->cfg_.bookmark_color};
    out->style = kFnvBasis;
    for (const Color& c : colors) {
        out->style = fnvMix(out->style, c.r);
        out->style = fnvMix(out->style, c.g);
        out->style = fnvMix(out->style, c.b);
        out->style = fnvMix(out->style, c.a);
    }
    auto add = [&](OverlayLayer layer, const Rect& r) {
        if (r.w <= 0.0f || r.h <= 0.0f) return;
        out->items.push_back(OverlayItem{layer, r});
    };

    // 页眉页脚的区域提示。只在分页视图里画 —— 连页没有"页"，也就没有页边界可贴。
    //   区域与"双击进哪条流"、正文灰化用的是同一份 bandsOn，三处不许各算一次。
    if (!impl_->cfg_.page.continuous) {
        const PageBands bands = bandsOn(impl_->hf_, impl_->cfg_.page, page);
        const float d = impl_->cfg_.density;
        const float pw = static_cast<float>(pagePxWidth());
        const float page_h_pt = impl_->cfg_.page.height_pt;
        const auto strip = [&](float lo_pt, float hi_pt) {
            const float y0 = std::max(0.0f, lo_pt) * d;
            const float y1 = std::min(page_h_pt, hi_pt) * d;
            if (y1 <= y0) return Rect{};
            return Rect{0.0f, y0, pw, y1 - y0};
        };
        const int slot = doc::storySlot(impl_->story_);
        const bool on_page = slot > 0 && impl_->story_page_ == page;
        const doc::StoryId hdr_story = doc::headerFooterStory(
            doc::StoryKind::Header, 0,
            static_cast<HfVariant>(hfVariantForPage(impl_->hf_.headers, page)));
        const doc::StoryId ftr_story = doc::headerFooterStory(
            doc::StoryKind::Footer, 0,
            static_cast<HfVariant>(hfVariantForPage(impl_->hf_.footers, page)));
        const bool edit_header = on_page && slot == doc::storySlot(hdr_story);
        const bool edit_footer = on_page && slot == doc::storySlot(ftr_story);

        // 非编辑时只在分界上落一条极淡的虚线。一整块灰底会把页面糊脏，而 Word 在
        //   非编辑态本来什么也不画 —— 这条线只是"这里有一条界"的最小提示。
        const auto divider = [&](float y_pt) { return Rect{0.0f, std::round(y_pt * d), pw, 1.0f}; };
        if (bands.has_header && !edit_header)
            add(OverlayLayer::RegionHint, divider(bands.header_hi));
        if (bands.has_footer && !edit_footer)
            add(OverlayLayer::RegionHint, divider(bands.footer_lo));
        if (edit_header || edit_footer) {
            // 正在编辑的那一条带不灰；页顶到它、它到页底两段都压灰 —— 避开而不是
            //   先整页压灰再挖白，挖白会把带里的内容一起盖掉。
            const float lo = edit_header ? bands.header_lo : bands.footer_lo;
            const float hi = edit_header ? bands.header_hi : bands.footer_hi;
            add(OverlayLayer::RegionScrim, strip(0.0f, lo));
            add(OverlayLayer::RegionScrim, strip(hi, page_h_pt));
            add(OverlayLayer::RegionFrame, strip(lo, hi));
        }
    }

    // 查找高亮在选区之下：当前命中被选中时选区色盖在它上面。
    //   其余命中铺 FindMatch，当前命中铺 FindCurrent；片段命中的矩形按变体铺到显示它的页。
    ensureFindRects();
    const FindState& find = impl_->find_;
    const float fdensity = impl_->cfg_.density;
    const auto findLayer = [&find](int match) {
        return match == find.current ? OverlayLayer::FindCurrent : OverlayLayer::FindMatch;
    };
    for (const FindRect& fr : find.rects) {
        if (fr.match < 0 || fr.match >= static_cast<int>(find.matches.size())) continue;
        if (fr.page >= 0) {
            if (fr.page != page) continue;
        } else if (!findStoryOnPage(find.matches[static_cast<size_t>(fr.match)].story, page)) {
            continue;
        }
        Rect px;
        if (!rectPtToPx(fr.r_pt, fdensity, false, &px)) continue;
        add(findLayer(fr.match), px);
    }
    // 连页接缝：与选区同一条规则，上一条带底边溢出的高亮在本带顶部补一段。
    if (impl_->cfg_.page.continuous && page > 0) {
        const float slab_px = impl_->cfg_.page.slabHeightPt() * fdensity;
        const float ph = static_cast<float>(pagePxHeight());
        for (const FindRect& fr : find.rects) {
            if (fr.page != page - 1) continue;
            if (fr.match < 0 || fr.match >= static_cast<int>(find.matches.size())) continue;
            Rect px;
            if (!rectPtToPx(fr.r_pt, fdensity, false, &px)) continue;
            const float bot = px.y + px.h;
            if (bot <= slab_px) continue;
            const float y0 = std::max(0.0f, px.y - slab_px);
            const float y1 = std::min(ph, bot - slab_px);
            if (y1 > y0) add(findLayer(fr.match), Rect{px.x, y0, px.w, y1 - y0});
        }
    }

    // 书签标记：正文流里的每个命名书签在流位置处画一条琥珀色竖条（瞬态、零宽）。
    //   几何借正文光标解析器的行盒算式：书签零宽不占码点，它的 cp 就是插入点所在那一行；
    //   片段不管理书签，所以只走正文流。
    if (impl_->body_.flow.has_value()) {
        const std::vector<BookmarkHit> marks = collectBookmarks(document());
        if (!marks.empty()) {
            PositionView bv;
            bv.stream = &impl_->body_.stream;
            bv.flow = &impl_->body_.flow;
            bv.control_node_ids = &impl_->body_.control_node_ids;
            bv.structure = &impl_->body_.structure;
            bv.owner_index = &impl_->body_.owner_index;
            bv.layout = &impl_->body_.layout;
            bv.origin_y = 0.0f;
            bv.pinned_page = -1;
            CaretResolver mark_at;
            mark_at.setView(bv);
            const float density = impl_->cfg_.density;
            for (const BookmarkHit& bm : marks) {
                int lo = -1;
                if (!impl_->body_.flow->intervalOf(bm.id, &lo, nullptr)) continue;
                int bpage = -1;
                Rect r{};
                if (!mark_at.caretRectFor(static_cast<FlowPos>(lo), &bpage, &r)) continue;
                if (bpage != page) continue;
                Rect px;
                if (!rectPtToPx(r, density, false, &px)) continue;
                const float w = std::max(2.0f * density, px.w);
                add(OverlayLayer::Bookmark, Rect{px.x, px.y, w, px.h});
            }
        }
    }

    // 选区在下。
    for (const PageRect& pr : selectionRectsPxIn(page, 1)) add(OverlayLayer::Selection, pr.r_pt);

    // 图片拖拽框随后。
    std::vector<Rect> image_ui;
    collectImageUi(page, &image_ui);
    for (const Rect& r : image_ui) add(OverlayLayer::ImageUi, r);

    int cp = -1;
    const Rect cr = caretRectPx(&cp);
    const bool draw_caret = caretShown();
    Rect caret{};
    if (cp == page && draw_caret && cr.w > 0.0f && cr.h > 0.0f) caret = cr;

    // 连页接缝：上一条带里越过带底的选区与光标，在本带顶部还有一半。
    //   两带各画自己那半，与内容的补画是同一条规则 —— 否则接缝上会出现
    //   "字补上了、底色高亮只到一半"。
    if (impl_->cfg_.page.continuous && page > 0) {
        const float slab_px = impl_->cfg_.page.slabHeightPt() * impl_->cfg_.density;
        const float ph = static_cast<float>(pagePxHeight());
        for (const PageRect& pr : selectionRectsPxIn(page - 1, 1)) {
            const float bot = pr.r_pt.y + pr.r_pt.h;
            if (bot <= slab_px) continue;
            const float y0 = std::max(0.0f, pr.r_pt.y - slab_px);
            const float y1 = std::min(ph, bot - slab_px);
            if (y1 > y0) add(OverlayLayer::Selection, Rect{pr.r_pt.x, y0, pr.r_pt.w, y1 - y0});
        }
        if (cp == page - 1 && draw_caret && cr.w > 0.0f && cr.h > 0.0f && caret.w <= 0.0f) {
            const float bot = cr.y + cr.h;
            const float y0 = std::max(0.0f, cr.y - slab_px);
            const float y1 = std::min(ph, bot - slab_px);
            if (bot > slab_px && y1 > y0) caret = Rect{cr.x, y0, cr.w, y1 - y0};
        }
    }

    // 光标最后叠。
    add(OverlayLayer::Caret, caret);
}

/**
 * 一页"画到画布上应该是什么"：干净页位图 + 这一页的覆盖层。
 *
 * 没有覆盖项的页直接给页位图本身（窗口里通常有四页属于这一档，一页 3.5 MB 的拷贝能省就省）。
 * 有覆盖项时拷进 page_export_ 再叠 —— 拷的是内容、叠的是覆盖项，于是"旧光标"不可能残留：
 *   它从来没被写进任何持久位图里。
 */
const uint8_t* EditorEngine::pageDisplayPixels(int page) const {
    const PageSlot* pb = impl_->pages_.find(page);
    if (pb == nullptr || !pb->valid) return nullptr;
    if (pb->px.width() != pagePxWidth() || pb->px.height() != pagePxHeight()) return nullptr;
    if (pb->overlay.items.empty()) return pb->px.data();

    const int pw = pb->px.width();
    const int ph = pb->px.height();
    if (impl_->page_export_.width() != pw || impl_->page_export_.height() != ph) {
        impl_->page_export_.reset(pw, ph);
        impl_->page_export_.shareFonts(impl_->font_owner_);
    }
    impl_->page_export_.blitFrom(
        pb->px, Rect{0.0f, 0.0f, static_cast<float>(pw), static_cast<float>(ph)}, 0, 0);
    for (const OverlayItem& it : pb->overlay.items) {
        if (it.layer == OverlayLayer::FindMatch) {
            impl_->page_export_.blendRect(it.rect, impl_->cfg_.find_match_color);
        } else if (it.layer == OverlayLayer::FindCurrent) {
            impl_->page_export_.blendRect(it.rect, impl_->cfg_.find_current_color);
        } else if (it.layer == OverlayLayer::Bookmark) {
            impl_->page_export_.blendRect(it.rect, impl_->cfg_.bookmark_color);
        } else if (it.layer == OverlayLayer::Selection) {
            impl_->page_export_.blendRect(it.rect, impl_->cfg_.selection_color);
        } else if (it.layer == OverlayLayer::ImageUi) {
            impl_->page_export_.fillRect(it.rect, impl_->cfg_.image_mark);
        } else if (it.layer == OverlayLayer::Caret) {
            impl_->page_export_.fillRect(it.rect, impl_->cfg_.caret_color);
        } else if (it.layer == OverlayLayer::RegionHint) {
            // 非编辑：界线上一条很淡的虚线，不压任何底色。
            dashedRect(impl_->page_export_, it.rect, kHfHintLine, 3.0f, 6.0f);
        } else if (it.layer == OverlayLayer::RegionScrim) {
            // 淡化正文：压白。纸面本来就是白的，压白不变；黑字被压成浅灰 —— 这就是
            //   Word 的"正文淡下去"，而不是在页面上糊一层灰。
            impl_->page_export_.blendRect(it.rect, kHfDimColor);
        } else if (it.layer == OverlayLayer::RegionFrame) {
            // 虚线框：Word 用它表示"这里是页眉区，不打印"。实线会被读成表格边框。
            dashedRect(impl_->page_export_, it.rect, kHfFrameColor, 5.0f, 4.0f);
        }
    }
    return impl_->page_export_.data();
}

/**
 * 窗口拼图：按窗口顺序把各页拼成一张。
 *
 * 唯一的调用方是审计（auditFrame / auditBase）：它要回答"增量拼装 == 从零重来"，
 *   两边的输入都得是同一份窗口视图。不是渲染目标、也不对外导出 —— 上屏走的是
 *   pageRgba 逐页，判据读的是页画布。
 *
 * @p with_transient 为假时只拼内容（审计用它区分"内容画错"与"瞬态叠错"）。
 */
void EditorEngine::assembleWindow(bool with_transient, Bitmap* out) const {
    const int fw = pagePxWidth();
    const int fh = frameHeight();
    out->reset(fw, fh);
    out->shareFonts(impl_->font_owner_);
    out->clear(impl_->cfg_.background);
    const int ph = pagePxHeight();
    const int step = ph + pageGapPx();
    const size_t row_bytes = static_cast<size_t>(fw) * 4u;
    for (int i = 0; i < impl_->win_page_count_; ++i) {
        const int page = impl_->win_first_page_ + i;
        const uint8_t* src = nullptr;
        if (with_transient) {
            src = pageDisplayPixels(page);
        } else {
            const PageSlot* slot = impl_->pages_.find(page);
            if (slot != nullptr && slot->valid) src = slot->px.data();
        }
        if (src == nullptr) continue;
        // 页宽就是帧宽，所以按行整段拷：两侧都不需要裁剪，也不会出现采样。
        uint8_t* dst = out->data() + static_cast<size_t>(i * step) * row_bytes;
        const int rows = std::min(ph, fh - i * step);
        if (rows <= 0) break;
        std::memcpy(dst, src, row_bytes * static_cast<size_t>(rows));
    }
}

void EditorEngine::repaintAfterEdit() {
    // 编辑之后光标必须立即可见。这不仅是观感，也是宿主记账的依赖：
    //   editStats.caretVisible 为 false 时宿主会再 present 一次，并把上屏矩形换成
    //   那一轮的，于是编辑那次的全帧重绘被丢掉（auditFrame 差 0、selfCheck 差上千
    //   像素，画布停在旧排版上）。
    //   该不变量属于引擎：放在宿主里就成了补救路径，而补救路径本身会引入记账歧义。
    //   顺带重置闪烁相位，符合输入法/编辑器的常见手感。
    impl_->caret_visible_ = true;
    // 编辑之后尺寸预览作废：文档已经按提交后的样子重排，再留一个旧框只会画错位置。
    clearImageResizePreview();
    repaint();
}

}  // namespace heditor
