/**
 * 一页的光栅化（实现见 page_raster.h）。
 *
 * 上下次序就是层次：底色 → 页边框 → 裁剪标记 → 衬于文字下方的图 → 字形 → 表格 → 原子 →
 * 浮于文字上方与四周型的图 → 水印 → 编辑标记 → 控件标记。改次序等于改"谁压住谁"，每一处
 * 都有对应的判据。
 */
#include "core/engine/page_raster.h"

#include <hb.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "core/doc/api/document.h"
#include "core/engine/page_marks.h"
#include "core/layout/api/layout.h"
#include "core/utils/api/time.h"
#include "core/utils/api/types.h"

namespace heditor {

/**
 * 裁剪标记的臂长（磅）。18 磅 = 1/4 英寸：印刷业的裁切标记就用这个长度，它必须是一个
 * 与排版无关的固定物理尺寸 —— 臂长跟着字号或页边距变，同一份文档在不同页上就不成一套。
 * 页边距小于这个长度时按边距的一半收，免得标记越进正文里。
 */
constexpr float kMarginMarkPt = 18.0f;

namespace {

/**
 * 画一段下划线：按线型铺墨。坐标都是设备像素；y 是单线线带的顶边，thick 是线粗，
 * size_px 是这一段字形的字号（设备像素，用来定双线间距与虚线 / 点线 / 波浪的周期）。
 * @param target 页接收端
 * @param style 线型
 * @param x0 左端
 * @param x1 右端
 * @param y 单线顶边
 * @param thick 线粗（设备像素）
 * @param size_px 字号换算成设备像素
 * @param color 线的颜色
 */
void drawUnderlineLine(PageSink& target, UnderlineKind style, float x0, float x1, float y,
                       float thick, float size_px, Color color) {
    if (!(x1 > x0)) return;
    switch (style) {
        case UnderlineKind::Double: {
            // 双线：两条同粗平行线，间距约 0.06 em（至少一线粗，保证两条线之间看得见缝）。
            const float gap = std::max(thick, std::round(size_px * 0.06f));
            target.fillRect(Rect{x0, y, x1 - x0, thick}, color);
            target.fillRect(Rect{x0, y + thick + gap, x1 - x0, thick}, color);
            return;
        }
        case UnderlineKind::Dotted: {
            // 点线：方点取线粗，间距约 0.09 em。
            const float dot = std::max(1.0f, thick);
            const float gap = std::max(1.0f, std::round(size_px * 0.09f));
            for (float x = x0; x < x1; x += dot + gap) {
                const float w = std::min(dot, x1 - x);
                target.fillRect(Rect{x, y, w, thick}, color);
            }
            return;
        }
        case UnderlineKind::Dashed: {
            // 虚线：短划长约 0.16 em（至少两倍线粗），间隔约 0.10 em。
            const float dash = std::max(thick * 2.0f, std::round(size_px * 0.16f));
            const float gap = std::max(thick, std::round(size_px * 0.10f));
            for (float x = x0; x < x1; x += dash + gap) {
                const float w = std::min(dash, x1 - x);
                target.fillRect(Rect{x, y, w, thick}, color);
            }
            return;
        }
        case UnderlineKind::Wavy: {
            // 波浪：正弦采样，波长约 0.25 em，振幅约 0.035 em（至少 1 像素）。
            //   相邻列同一高度时合成一条矩形，免得逐列发一百多条绘制命令。
            const float wavelength = std::max(4.0f, std::round(size_px * 0.25f));
            const float amp = std::max(1.0f, std::round(size_px * 0.035f));
            const float base = y + amp;
            const float two_pi = 6.28318530717958647692f;
            float run_x = x0;
            float run_y = std::round(base + amp * std::sin(0.0f));
            for (float x = x0 + 1.0f; x < x1; x += 1.0f) {
                const float yy = std::round(base + amp * std::sin(two_pi * (x - x0) / wavelength));
                if (yy != run_y) {
                    target.fillRect(Rect{run_x, run_y, x - run_x, thick}, color);
                    run_x = x;
                    run_y = yy;
                }
            }
            target.fillRect(Rect{run_x, run_y, x1 - run_x, thick}, color);
            return;
        }
        case UnderlineKind::Single:
        case UnderlineKind::None:
            break;
    }
    target.fillRect(Rect{x0, y, x1 - x0, thick}, color);
}

}  // namespace

void drawPage(PageSink& target, const RenderInput& in, int page_index, std::optional<Band> band,
              PageRasterCost* cost) {
    const float density = in.cfg->density;
    const int page_px_w = pagePxWidthOf(*in.cfg);
    const int page_px_h = pagePxHeightOf(*in.cfg);
    const float units_to_px = density / kFontScalePerPt;

    const auto t_fill0 = Clock::now();
    if (band.has_value()) {
        // 擦除范围向外扩 1 像素：相邻两条带的边界取两行中线，留 1 像素免得接缝上留一条线。
        const float y0 = std::max(0.0f, band->lo_pt * density - 1.0f);
        const float y1 = std::min(static_cast<float>(page_px_h), band->hi_pt * density + 1.0f);
        target.fillRect(Rect{0.0f, y0, static_cast<float>(page_px_w), std::max(0.0f, y1 - y0)},
                        in.cfg->page_fill);
    } else {
        // 整页：页内是一片页面底色。页间隙不在这里 —— 它归宿主（两层纸底之间
        //   的那条缝），页位图只要页本身。
        target.fillRect(
            Rect{0.0f, 0.0f, static_cast<float>(page_px_w), static_cast<float>(page_px_h)},
            in.cfg->page_fill);
    }
    // 页边框每次都补：上面那一笔底色会把它擦掉一条。连页下不画 —— 没有页，就没有页的边。
    if (in.cfg->draw_page_border && !in.cfg->page.continuous) {
        target.strokeRect(
            Rect{0.0f, 0.0f, static_cast<float>(page_px_w), static_cast<float>(page_px_h)},
            in.cfg->page_border, 1.0f);
    }
    // 裁剪标记同理每次都补：分带重画时那一带的底色会把它擦掉，而它只由这一段代码画。
    //   八条短线（四角各两条）够便宜，不必按带筛。
    if (in.cfg->show_margin_marks && !in.cfg->page.continuous) {
        const PageMargins& pm = in.cfg->page.margins;
        const float x0 = std::round(pm.left * density);
        const float y0 = std::round(pm.top * density);
        const float x1 = std::round(static_cast<float>(page_px_w) - pm.right * density);
        const float y1 = std::round(static_cast<float>(page_px_h) - pm.bottom * density);
        // 臂长固定 18 磅；边距本身比它窄时按边距的一半收（标记要留在页边距里，
        //   越进正文就变成压字的脏墨了）。
        const float narrow = std::min(std::min(pm.left, pm.right), std::min(pm.top, pm.bottom));
        const float arm_pt = std::min(kMarginMarkPt, narrow * 0.5f);
        const float len = std::round(arm_pt * density);
        if (len >= 1.0f && x1 - x0 > 2.0f * len && y1 - y0 > 2.0f * len) {
            const Color c = in.cfg->margin_mark_color;
            // 每个角两条臂，都朝页边距那一侧伸（裁切标记的老规矩：线在成品之外）。
            //   伸进正文里会贴着第一个字的左上角，看着像一撇脏墨。
            //   朝外那一条多画一格，两个臂才在最角上那一点接住，不留 1 像素缺口。
            auto hArm = [&](float x, float y, bool left) {
                target.fillRect(Rect{left ? x - len : x, y, len + (left ? 1.0f : 0.0f), 1.0f}, c);
            };
            auto vArm = [&](float x, float y, bool up) {
                target.fillRect(Rect{x, up ? y - len : y, 1.0f, len + (up ? 1.0f : 0.0f)}, c);
            };
            hArm(x0, y0, true);
            vArm(x0, y0, true);
            hArm(x1, y0, false);
            vArm(x1, y0, true);
            hArm(x0, y1, true);
            vArm(x0, y1, false);
            hArm(x1, y1, false);
            vArm(x1, y1, false);
        }
    }
    if (cost != nullptr) cost->fill_ms += msSince(t_fill0);

    // 水印：衬在正文下方的那一层。画在格线与字形之前 —— 它是纸上的底纹，
    //   正文要压在它上面（Word 的"衬于文字下方"同一条）。连页下也画：条带就是一页。
    drawWatermark(target, in, page_index, band);

    // 连页接缝：行按"行顶所在的条带"归属，一行最多跨一条边界，所以溢出只朝下流。
    //   上一条带的末行越过带底的那一截，要在本带的顶部再画一遍 —— 两条带各画自己
    //   看得见的那半，拼起来才是完整的一行。分页模式下不会发生（断页把行整个挪走）。
    const bool cont = in.cfg->page.continuous;
    const float slab_pt = in.cfg->page.slabHeightPt();
    // 位移量取位图高度（整像素），不取"带高 x 缩放"：后者带小数（A4 下 842 磅 x 1.333
    //   是 1122.7，而位图 1123 行），合上去之后段落标记的横笔正好落在两行之间 ——
    //   抗锯齿把它摊成两行浅灰，看着比别的标记粗一档。位图第 0 行就是本带顶端，
    //   减一整页高才是两带之间的真位移。
    const float spill_dy = -static_cast<float>(page_px_h);
    const bool spill = cont && page_index > 0;

    // 表格格线：画在页位图里（它不随光标变），在字形之前 —— 线压不到字上。
    //
    //   线从"这一行的行带 x 网格列边界"来，不按格画自己的外框：纵向合并之后下面那一行
    //   会少一个格，按格逐个画就没有人负责被合并掉的那一段 —— 表现是末行尾部缺一格。
    //   哪里有线由 PlacedTable::colLineAt / rowLineAt 回答：两侧是同一个格就没有线。
    //   绘制与拖拽命中问同一个问题，画面上没有的线也不会被拖动。
    //
    //   分页处有两种断法，两种都要有那条边：一种是行被切开（cont_top / cont_bottom 记着），
    //   另一种是整行挪到下一页。后一种里"页脚最后一行"没有任何人给它画下边（下一行在
    //   下一页），于是表格在换页处看着没封口 —— 本片是本页最后一片时由它自己补上。
    //   上边不用管：每一片都画自己的上边（见下面那条），续页第一行本来就有。
    auto emitTables = [&](const LayoutResult& L, int page, float dy, bool spill_only) {
        if (L.placed_tables.empty()) return;
        for (const PlacedTable& pt : L.placed_tables) {
            const int cols = std::min(pt.cols, std::max(0, static_cast<int>(pt.col_x.size()) - 1));
            if (cols <= 0 || pt.cells.empty()) continue;
            // 一段横线：列区间取半开，坐标先取整再画（浮点宽 1 磅会被摊成两个像素）。
            auto hline = [&](int from_col, int to_col, float y) {
                if (to_col <= from_col) return;
                if (from_col < 0) from_col = 0;
                if (to_col > cols) to_col = cols;
                if (to_col <= from_col) return;
                const float x0 = (pt.x + pt.col_x[static_cast<size_t>(from_col)]) * density;
                const float x1 = (pt.x + pt.col_x[static_cast<size_t>(to_col)]) * density;
                const int xl = static_cast<int>(std::lround(x0));
                const int xr = static_cast<int>(std::lround(x1));
                const int yi = static_cast<int>(std::lround(y));
                if (xr <= xl) return;
                target.fillRect(Rect{static_cast<float>(xl), static_cast<float>(yi),
                                     static_cast<float>(xr - xl), 1.0f},
                                in.cfg->table_line);
            };
            for (size_t pi = 0; pi < pt.placed.size(); ++pi) {
                const PlacedRow& pr = pt.placed[pi];
                if (pr.page != page) continue;
                if (spill_only && !(pr.y + pr.h > slab_pt)) continue;
                // 下一片在别的页（或没有下一片）⇒ 这一片的下边没人画，得自己画。
                //   连页不算：那里的"下一片"只差一条条带，切口不是页边界。
                const bool seam_bottom =
                    (!cont) && (pi + 1 >= pt.placed.size() || pt.placed[pi + 1].page != page);
                const float top = pr.y * density + dy;
                const float bot = top + pr.h * density;
                if (bot <= top) continue;
                const int yt = static_cast<int>(std::lround(top));
                const int yb = static_cast<int>(std::lround(bot));
                if (yb <= yt) continue;

                // 竖线：每条列边界一根，两侧是同一个格（被合并覆盖）的那几段没有线。
                for (int c = 0; c <= cols; ++c) {
                    if (!pt.colLineAt(pr.row, c)) continue;
                    const float xv = (pt.x + pt.col_x[static_cast<size_t>(c)]) * density;
                    const int xi = static_cast<int>(std::lround(xv));
                    target.fillRect(Rect{static_cast<float>(xi), static_cast<float>(yt), 1.0f,
                                         static_cast<float>(yb - yt)},
                                    in.cfg->table_line);
                }

                // 横线：顶边按"上下是同一个格的那几列"断开；底边另加上分页与表尾的条件。
                //   线一律画在边界坐标上，不往格内缩：缩了之后相邻两格的边会落在相邻像素上，
                //   中间那几条列边界就成了两像素宽。
                if (!(cont && pr.cont_top)) {
                    int seg = 0;
                    for (int c = 0; c < cols; ++c) {
                        const bool same = !pt.rowLineAt(pr.row, c);
                        if (same && seg < c) hline(seg, c, static_cast<float>(yt));
                        if (same) seg = c + 1;
                    }
                    hline(seg, cols, static_cast<float>(yt));
                }
                // 下边：切出来的片段要补；本页最后一片也要补（下一行在下一页时没人给它画）；
                //   表尾那一行照旧要画。页边界上不断开 —— 那里是格接着长在下一页。
                const bool last_row = (pr.row == pt.rows - 1);
                if (!(cont && pr.cont_bottom) && (pr.cont_bottom || last_row || seam_bottom)) {
                    if (seam_bottom) {
                        hline(0, cols, static_cast<float>(yb));
                    } else {
                        int seg = 0;
                        for (int c = 0; c < cols; ++c) {
                            const bool same = !pt.rowLineAt(pr.row + 1, c);
                            if (same && seg < c) hline(seg, c, static_cast<float>(yb));
                            if (same) seg = c + 1;
                        }
                        hline(seg, cols, static_cast<float>(yb));
                    }
                }
            }
        }
    };

    // 页位图里有页面底色、格线、字形、原子框，最后是表单标记（见函数末尾）。
    //
    // 同一字体 / 颜色 / 朝向的字形攒成一段，一次交给光栅器（见 Bitmap::drawGlyphs）：
    //   逐字形调用时，光栅器那笔固定开销（Skia 侧要新建 paint、装配一遍字形运行）
    //   全摊在一个字上 —— 整页重画变成 10 ms 量级就是这么来的。
    //   段内的次序不能动：它就是绘制次序，重叠字形靠它决定压盖。
    //
    // 正文与页眉页脚共用这一份：它们只是"另一份排版结果"，字形的画法一个字都不该分叉。
    // @param L 这一批字形所在的排版结果（正文，或一组的片段）
    // @param page L 里的页号（片段恒 0）
    // @param dy 纵向位移（设备像素）
    // @param spill_only 只画越过带底的那一份（连页接缝）
    auto emitGlyphs = [&](const LayoutResult& L, int page, float dy, bool spill_only) {
        std::vector<uint32_t> run_ids;
        std::vector<float> run_x;
        std::vector<float> run_y;
        hb_font_t* run_font = nullptr;
        Color run_color{};
        float run_rot = 0.0f;
        bool run_italic = false;
        auto flush_run = [&]() {
            if (run_ids.empty()) return;
            target.drawGlyphs(GlyphBatch{run_ids.data(), run_x.data(), run_y.data(),
                                         static_cast<int>(run_ids.size())},
                              GlyphPaint{run_font, units_to_px, run_color, run_rot, run_italic});
            run_ids.clear();
            run_x.clear();
            run_y.clear();
        };
        // 下划线按"同一行同一段的连续字形"合成一条线：逐字形画会让每个字之间留一条
        //   抗锯齿缝，看起来是一串短划。段与段之间靠 underline 标记断开（同一行里
        //   下划线文本中间夹一段非下划线，线必须断在交界处）。
        int ul_line = -1;
        UnderlineKind ul_style = UnderlineKind::None;
        float ul_x0 = 0.0f;
        float ul_x1 = 0.0f;
        float ul_y = 0.0f;
        float ul_size = 0.0f;
        Color ul_color{};
        auto flush_ul = [&]() {
            if (ul_line < 0) return;
            if (ul_x1 > ul_x0) {
                // 位置与厚度都按这一段的字号算：线落在基线下方约 0.14 em，粗约 0.04 em。
                // 粗细按字号算，并且取整到整像素：不取整时 1.28 px 会横跨两行像素，
                //   看上去比实际粗一倍（而且大字号小字号都是两行，看着像"粗细固定"）。
                const float thick = std::max(1.0f, std::round(ul_size * density * 0.04f));
                // 位置比 Word 再低一点点：贴着字底会把相邻字的底部连成一条。
                const float y = std::round((ul_y + ul_size * 0.14f) * density + dy);
                const float x0 = std::round(ul_x0 * density);
                const float x1 = std::round(ul_x1 * density);
                if (x1 > x0) {
                    drawUnderlineLine(target, ul_style, x0, x1, y, thick, ul_size * density,
                                      ul_color);
                }
            }
            ul_line = -1;
        };
        // 删除线与下划线同样按连续字形合成一条，线落在字身中部（基线上方约 0.28 em）。
        //   两者各自累积：同一个字可以同时带删除线与下划线，两条线互不影响。
        int so_line = -1;
        float so_x0 = 0.0f;
        float so_x1 = 0.0f;
        float so_y = 0.0f;
        float so_size = 0.0f;
        Color so_color{};
        auto flush_so = [&]() {
            if (so_line < 0) return;
            if (so_x1 > so_x0) {
                const float thick = std::max(1.0f, std::round(so_size * density * 0.04f));
                const float y = std::round((so_y - so_size * 0.28f) * density + dy);
                const float x0 = std::round(so_x0 * density);
                const float x1 = std::round(so_x1 * density);
                if (x1 > x0) target.fillRect(Rect{x0, y, x1 - x0, thick}, so_color);
            }
            so_line = -1;
        };
        // 这一页有没有"要裁到行盒"的行。绝大多数文档没有，于是逐字形只多一次布尔比较，
        //   一次 save/restore 都不做 —— 裁字是固定值行距那条少见的路上才付的钱。
        bool any_clip = false;
        for (int li : L.linesOnPage(page)) {
            if (L.lines[static_cast<size_t>(li)].clip_text) {
                any_clip = true;
                break;
            }
        }
        int clip_line = -1;
        // 进来时的裁剪栈深度。换行、收尾都无条件退回到这一层：裁剪一旦少退一次，
        //   位图的画布会一直带着它，往后每一拍画出来的字都缺一截。
        const int clip_mark = target.clipMark();
        // 高亮底纹：画在字形之前、页底色与格线之后。同一行连续的同一高亮色字形合成一个矩形，
        //   横向取首字形左缘到末字形右缘，纵向取该行的行槽（与插入点、反白同一口径）。
        {
            int hl_line = -1;
            Color hl_color{0, 0, 0, 0};
            float hl_x0 = 0.0f;
            float hl_x1 = 0.0f;
            float hl_y = 0.0f;
            float hl_h = 0.0f;
            auto flush_hl = [&]() {
                if (hl_line < 0) return;
                const float x0 = std::round(hl_x0 * density);
                const float x1 = std::round(hl_x1 * density);
                const float y0 = std::round(hl_y * density + dy);
                const float y1 = std::round((hl_y + hl_h) * density + dy);
                if (x1 > x0 && y1 > y0) target.fillRect(Rect{x0, y0, x1 - x0, y1 - y0}, hl_color);
                hl_line = -1;
            };
            for (int k : L.glyphsOnPage(page)) {
                const PlacedGlyph& pg = L.glyphs[static_cast<size_t>(k)];
                if (pg.highlight.a == 0 || !pg.font) {
                    flush_hl();
                    continue;
                }
                if (spill_only && !(pg.y_pt + pg.size_pt > slab_pt - 1.0f)) continue;
                const float y_pt = pg.y_pt + dy / density;
                if (band.has_value() && (y_pt < band->lo_pt - 1.0f || y_pt > band->hi_pt + 1.0f)) {
                    continue;
                }
                const LineBox& lb = L.lines[static_cast<size_t>(pg.line)];
                if (hl_line >= 0 && (pg.line != hl_line || !(pg.highlight == hl_color))) flush_hl();
                if (hl_line < 0) {
                    hl_line = pg.line;
                    hl_color = pg.highlight;
                    hl_x0 = pg.x_pt;
                    hl_y = lb.slotLoPt();
                    hl_h = lb.advance_pt;
                }
                const float adv = pg.advance_pt > 0.0f ? pg.advance_pt : pg.size_pt * 0.6f;
                hl_x1 = pg.x_pt + adv;
            }
            flush_hl();
        }
        // 只过这一页的字形（见 LayoutResult::page_glyphs）。
        //   整篇遍历 + 判页号：2000 段文档约 8 万个字形，每画一页都要过一遍，
        //   反推约 2 ms/页 —— 比真正画这一页的字形（742 个约 0.9 ms）还贵。
        for (int k : L.glyphsOnPage(page)) {
            const PlacedGlyph& pg = L.glyphs[static_cast<size_t>(k)];
            if (!pg.font) continue;
            // 接缝那一趟只取越过带底的字形；其余情况取整页。
            //   判据用"墨迹可能触到带底"，不是"基线越过带底"：基线上方还有整个字身，
            //   基线在带底之上一点点的字，下半截照样会越过接缝 —— 那一截只由这一趟画，
            //   漏掉就是接缝处少一行字。字形的墨迹不会超出以基线为中心的一个字身，
            //   所以按字身外扩是它的上界（多取的几个由位图自己裁掉）。
            if (spill_only && !(pg.y_pt + pg.size_pt > slab_pt - 1.0f)) continue;
            // 换行就得换裁剪框：先把手上一批画掉，再进出一次裁剪栈。行高比墨迹矮时
            //   字要裁到行盒里（固定值行距），装得下的行不进栈。
            if (any_clip && pg.line != clip_line) {
                clip_line = pg.line;
                const LineBox& lb = L.lines[static_cast<size_t>(pg.line)];
                // 上一行的裁剪到此为止：先把攒着的字形画掉，再退回进入时的深度。
                flush_run();
                flush_ul();
                flush_so();
                target.restoreToMark(clip_mark);
                if (lb.clip_text) {
                    target.pushClipRect(Rect{0.0f, lb.slotLoPt() * density + dy,
                                             static_cast<float>(target.width()),
                                             lb.advance_pt * density});
                }
            }
            // 画带时按字形的纵向位置筛：行盒的块轴范围就是它的 ascent/descent，
            //   所以"落在带内"就是"属于这条带"。带向外扩了 1 像素，相邻带在中线相接。
            //   接缝那一趟要按平移之后的坐标筛（它画在本带的顶部）。
            const float y_pt = pg.y_pt + dy / density;
            if (band.has_value() && (y_pt < band->lo_pt - 1.0f || y_pt > band->hi_pt + 1.0f)) {
                continue;
            }
            // 下划线：同一行内把连续带下划线的字形合成一条；换行或遇到不带下划线的
            //   字形时把上一段合上。右端取这个字形自己的 advance —— 按 0.6 em 估的话，
            //   行末那个汉字（1 em 宽）总会短掉四成。
            if (pg.underline != UnderlineKind::None) {
                // 线色：显式颜色优先，alpha 0（自动）时跟随文字颜色。
                const Color ucol = pg.underline_color.a == 0 ? pg.color : pg.underline_color;
                // 同一行内线型 / 颜色 / 字号 / 基线位置任一项不同都得断成两段：
                //   线型与颜色不同不能合成一条；字号不同粗细与周期不同；上下标基线不同。
                const bool same = ul_line == pg.line && ul_style == pg.underline &&
                                  ucol == ul_color && std::fabs(pg.size_pt - ul_size) < 0.001f &&
                                  std::fabs(pg.y_pt - ul_y) < 0.001f;
                if (ul_line >= 0 && !same) flush_ul();
                if (ul_line < 0) {
                    ul_line = pg.line;
                    ul_style = pg.underline;
                    ul_x0 = pg.x_pt;
                    ul_y = pg.y_pt;
                    ul_size = pg.size_pt;
                    ul_color = ucol;
                }
                const float adv = pg.advance_pt > 0.0f ? pg.advance_pt : pg.size_pt * 0.6f;
                ul_x1 = pg.x_pt + adv;
            } else {
                flush_ul();
            }
            if (pg.strikeout) {
                if (so_line >= 0 && pg.line != so_line) flush_so();
                if (so_line < 0) {
                    so_line = pg.line;
                    so_x0 = pg.x_pt;
                    so_y = pg.y_pt;
                    so_size = pg.size_pt;
                    so_color = pg.color;
                }
                const float adv = pg.advance_pt > 0.0f ? pg.advance_pt : pg.size_pt * 0.6f;
                so_x1 = pg.x_pt + adv;
            } else {
                flush_so();
            }
            // 选择类的记号由引擎自己画（方框 + 对勾 / 圆圈），而且要用记号色 ——
            //   它可能与该段文字的颜色不同，所以不能混进这一批按字色画掉。
            bool mark_on = false;
            bool mark_square = false;
            Color mark_color{};
            if (!pg.vertical && choiceMarkerOf(in, pg, &mark_on, &mark_square, &mark_color)) {
                flush_run();
                paintChoiceMarker(target, in, pg, mark_on, mark_square, mark_color, dy);
                continue;
            }
            hb_font_t* f = pg.font->hb();
            if (!run_ids.empty() && (f != run_font || pg.color != run_color ||
                                     pg.rotate_deg != run_rot || pg.italic != run_italic)) {
                flush_run();
            }
            if (run_ids.empty()) {
                run_font = f;
                run_color = pg.color;
                run_rot = pg.rotate_deg;
                run_italic = pg.italic;
            }
            run_ids.push_back(pg.glyph_id);
            run_x.push_back(pg.x_pt * density);
            run_y.push_back(pg.y_pt * density + dy);
        }
        flush_run();
        flush_ul();
        flush_so();
        target.restoreToMark(clip_mark);
    };

    // 行内原子的占位框。与字形一样只过这一页的行（见 LayoutResult::page_lines），
    //   也照样按行带筛：一条带的边界就是行的块轴范围，框不会跨出它自己那一行。
    auto emitAtoms = [&](const LayoutResult& L, int page, int draw_page, float dy,
                         bool spill_only) {
        for (int li : L.linesOnPage(page)) {
            const LineBox& lb = L.lines[static_cast<size_t>(li)];
            if (spill_only && !(lb.block_hi_pt > slab_pt)) continue;
            const float lo_pt = lb.block_lo_pt + dy / density;
            const float hi_pt = lb.block_hi_pt + dy / density;
            if (band.has_value() && (hi_pt < band->lo_pt - 1.0f || lo_pt > band->hi_pt + 1.0f)) {
                continue;
            }
            for (size_t ci = 0; ci < lb.clusters.size(); ++ci) {
                const LineCluster& c = lb.clusters[ci];
                if (atomOf(c) == nullptr) continue;
                // 框在行内轴上的末端 = 下一个簇的起点（最后一个簇用行末）。
                const float a1 = (ci + 1 < lb.clusters.size())
                                     ? lb.inline_origin_pt + lb.clusters[ci + 1].inline_pt
                                     : lb.inline_origin_pt + lb.inline_end_pt;
                const int total_pages =
                    (in.layout != nullptr) ? std::max(1, in.layout->stats.page_count) : 1;
                drawAtomBox(target, in, lb, c, a1, dy, draw_page, total_pages);
            }
        }
    };

    // 浮动图。衬于文字下方的那一档画在字形之前，其余（四周型 / 上下型 / 浮于文字上方）
    //   画在字形与原子之后 —— 这个次序就是"环绕方式"在呈现上的全部含义。
    auto emitFloats = [&](const LayoutResult& L, int page, float dy, bool behind, bool fragment) {
        for (const PlacedFloat& pf : L.placed_floats) {
            if (pf.page != page) continue;
            if ((pf.wrap == ImageWrap::Behind) != behind) continue;
            // 拖动移动的预览：图按位移画在新位置，文字先留在原处（松手才绕排）。
            float fx = pf.x;
            float fy = pf.y;
            const BodyArea area = fragment ? BodyArea{0.0f, hfPageMetrics(in.cfg->page).height_pt}
                                           : bodyAreaOn(in, pf.page);
            floatPreviewPos(*in.cfg, area, in.float_preview, pf, &fx, &fy);
            const float lo_pt = fy + dy / density;
            const float hi_pt = lo_pt + pf.h;
            if (band.has_value() && (hi_pt < band->lo_pt - 1.0f || lo_pt > band->hi_pt + 1.0f)) {
                continue;
            }
            const Rect box{fx * density, lo_pt * density, pf.w * density, pf.h * density};
            if (!(box.w > 0.0f) || !(box.h > 0.0f)) continue;
            const doc::Node* n = doc::findNode((*in.doc), static_cast<NodeId>(pf.handle));
            const ImageSpec* im = (n != nullptr) ? std::get_if<ImageSpec>(&n->payload) : nullptr;
            const ImageResource* res = (im != nullptr && !im->resource_id.empty())
                                           ? in.images->find(im->resource_id)
                                           : nullptr;
            if (res != nullptr) {
                target.drawImage(imageResourceKey(res->id), res->version, res->rgba.data(),
                                 res->width, res->height, box);
            } else {
                // 资源没注册（文件刚打开）：画一个浅框占位，与行内图同一口径。
                target.fillRect(box, in.cfg->atom_fill);
                target.strokeRect(box, in.cfg->atom_border, 1.0f);
            }
        }
    };

    // 这一页的页眉页脚：与正文共用一份字形发射，只是换一份排版结果与一个位移。
    //   页眉先画（它在纸的顶端，正文不会盖到它上面去），页脚在正文之后。
    const HfOnPage hf = hfOnPage(in, page_index);

    // 一组页眉页脚就是"另一份排版结果"，五种发射换一份输入即可：字形、表格线、原子框、
    //   浮动图（衬底与压顶两趟）与正文完全同一份实现。少接一种，画面上就是"能编不能看"。
    const auto emitFragment = [&](const HfFragment& f) {
        const float dy = f.dy_pt * density;
        emitFloats(f.content.layout, 0, dy, true, true);
        emitTables(f.content.layout, 0, dy, false);
        emitGlyphs(f.content.layout, 0, dy, false);
        emitAtoms(f.content.layout, 0, page_index, dy, false);
        emitFloats(f.content.layout, 0, dy, false, true);
    };

    const auto t_glyph0 = Clock::now();
    if (hf.header != nullptr) emitFragment(*hf.header);
    emitFloats(*in.layout, page_index, 0.0f, true, false);
    emitTables(*in.layout, page_index, 0.0f, false);
    emitGlyphs(*in.layout, page_index, 0.0f, false);
    emitAtoms(*in.layout, page_index, page_index, 0.0f, false);
    emitFloats(*in.layout, page_index, 0.0f, false, false);
    if (hf.footer != nullptr) emitFragment(*hf.footer);
    if (spill) {
        emitFloats(*in.layout, page_index - 1, spill_dy, true, false);
        emitTables(*in.layout, page_index - 1, spill_dy, true);
        emitGlyphs(*in.layout, page_index - 1, spill_dy, true);
        emitAtoms(*in.layout, page_index - 1, page_index - 1, spill_dy, true);
        emitFloats(*in.layout, page_index - 1, spill_dy, false, false);
    }
    if (cost != nullptr) cost->glyph_ms += msSince(t_glyph0);

    // 表单标记放在最后：括号要压在原子框之上（它是内容的最后一层），
    //   小点压在内容之上 —— 一个方块盖住几个字的角，比起被字盖掉、看着像脏点要好。
    //   编辑标记先画：它是注释性的浅灰，被括号或小点压住不心疼。
    {
        const auto t_mark0 = Clock::now();
        drawEditingMarks(target, in, *in.layout, *in.blocks, page_index, band, 0.0f, false);
        if (spill)
            drawEditingMarks(target, in, *in.layout, *in.blocks, page_index - 1, band, spill_dy,
                             true);
        drawControlMarks(target, in, *in.layout, page_index, band, 0.0f, false);
        if (spill) drawControlMarks(target, in, *in.layout, page_index - 1, band, spill_dy, true);
        // 页眉页脚里的控件与段落标记走同一份实现：换一份排版与块流而已。带筛用的是
        //   页内坐标（dy 已加），所以它们和正文共用同一条带。
        const auto markFragment = [&](const HfFragment& f) {
            const float dy = f.dy_pt * density;
            drawEditingMarks(target, in, f.content.layout, f.content.stream.full(), 0, band, dy,
                             false);
            drawControlMarks(target, in, f.content.layout, 0, band, dy, false);
        };
        if (hf.header != nullptr) markFragment(*hf.header);
        if (hf.footer != nullptr) markFragment(*hf.footer);
        if (cost != nullptr) cost->glyph_ms += msSince(t_mark0);
    }
}
}  // namespace heditor
