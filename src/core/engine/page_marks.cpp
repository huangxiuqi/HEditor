/**
 * 页位图上的非正文图层：实现见 page_marks.h。
 *
 * 这一族只碰 Bitmap 与 RenderInput，不碰引擎状态 —— 所以它们能脱离引擎单独验：
 * 一块位图、一份输入、一个页号，画出来就该是那张页。
 */
#include "core/engine/page_marks.h"

#include "core/engine/caret.h"

#include <hb.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/doc/api/control_spec.h"
#include "core/doc/api/field_eval.h"
#include "core/utils/api/types.h"

namespace heditor {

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

/**
 * 行内原子的显式占位框（说明见 page_marks.h 的同名声明）。
 *
 * 为什么画框而不是内容：图片的字节还没进来（二进制资源外置是阶段 6 的事），公式的排版
 * 后端本期不做 —— 把表达式按普通文字画出来会得到错误的字距与上下标，那是伪渲染，
 * 比一个明确的框更危险。框里写上它是什么，读者一眼看得出这里是一枚原子。
 */
void drawAtomBox(PageSink& target, const RenderInput& in, const LineBox& lb, const LineCluster& c,
                 float a1_pt, float off_y, int page_index, int page_count) {
    const LineAtom* atom = atomOf(c);
    if (atom == nullptr) return;
    const float density = in.cfg->density;
    const float a0 = lb.inline_origin_pt + c.inline_pt;
    // 底边坐在基线上（与字形同一个原点），高度是原子自己的 —— 不是行盒的：一行里混排
    //   大字号文字时行盒比盒子高，拿行盒画框会画出一个不对的矩形。
    const float axis = lb.bracket_axis_pt;
    const float top = axis - atom->h_pt;
    if (atom->atom == InlineAtom::Field) {
        // 域：按所在页求值后画真实文本。字体与颜色由整形取好（所在 run，缺省块级默认）；
        //   文本从原子起点开始排，与整形量宽用同一套名义字形推进，不会压到后面的字。
        const doc::Node* n = doc::findNode((*in.doc), atom->owner);
        const FieldSpec* fs = (n != nullptr) ? std::get_if<FieldSpec>(&n->payload) : nullptr;
        if (fs == nullptr) return;
        FieldContext ctx = (in.field_ctx != nullptr) ? *in.field_ctx : FieldContext{};
        ctx.page_number = pageNumberAt(in.page_numbering, page_index);
        ctx.page_format = in.page_numbering.format;
        ctx.page_count = std::max(1, page_count);
        const std::string text = fieldValue(*fs, ctx);
        if (text.empty()) return;
        const FontInstance* f = (atom->font != nullptr) ? atom->font : lb.bracket_font;
        if (f == nullptr || f->hb() == nullptr) return;
        hb_font_t* hbf = f->hb();
        const float units_to_px = density / kFontScalePerPt;
        const AtomStyle& st = atom->style;
        // 上下标：字形已按 0.65 倍字号造好，基线再按模型字号抬/沉；横排下沿块轴挪，
        //   竖排下这条域暂时按原基线画（与偏移框同一档已知边界）。
        const float vshift =
            (st.vert_align == GlyphVertAlign::Superscript)
                ? (-0.35f * st.size_pt)
                : ((st.vert_align == GlyphVertAlign::Subscript) ? (0.18f * st.size_pt) : 0.0f);
        const float shifted_axis = axis + vshift;
        const float cross = lb.vertical ? top : shifted_axis;
        const float rot = lb.vertical ? 90.0f : 0.0f;
        std::vector<uint32_t> ids;
        std::vector<float> xs;
        std::vector<float> ys;
        float pen = 0.0f;
        for (uint32_t cp : utf8ToCodepoints(text)) {
            hb_codepoint_t g = 0;
            if (!hb_font_get_nominal_glyph(hbf, cp, &g) || g == 0) continue;
            const float adv =
                static_cast<float>(hb_font_get_glyph_h_advance(hbf, g)) / kFontScalePerPt;
            if (!lb.vertical) {
                xs.push_back((a0 + pen) * density);
                ys.push_back(cross * density + off_y);
            } else {
                xs.push_back(cross * density);
                ys.push_back((a0 + pen) * density + off_y);
            }
            ids.push_back(g);
            pen += adv + st.letter_spacing;
        }
        const float width_pt = pen;
        // 高亮底纹要衬在字形之前：先铺矩形，再画字。
        if (!lb.vertical && st.highlight.a != 0 && width_pt > 0.0f) {
            const float hx0 = std::round(a0 * density);
            const float hx1 = std::round((a0 + width_pt) * density);
            const float hy0 = std::round(lb.slotLoPt() * density + off_y);
            const float hy1 = std::round((lb.slotLoPt() + lb.advance_pt) * density + off_y);
            if (hx1 > hx0 && hy1 > hy0) {
                target.fillRect(Rect{hx0, hy0, hx1 - hx0, hy1 - hy0}, st.highlight);
            }
        }
        if (!ids.empty()) {
            target.drawGlyphs(
                GlyphBatch{ids.data(), xs.data(), ys.data(), static_cast<int>(ids.size())},
                GlyphPaint{hbf, units_to_px, st.color, rot, st.italic});
        }
        // 下划线与删除线：位置与正文 emitGlyphs 同一口径（按缩放后的字号算线粗与高度）。
        if (!lb.vertical && width_pt > 0.0f) {
            const float size_px = f->sizePt();
            const float thick = std::max(1.0f, std::round(size_px * density * 0.04f));
            const float lx0 = std::round(a0 * density);
            const float lx1 = std::round((a0 + width_pt) * density);
            if (lx1 > lx0 && st.underline != UnderlineKind::None) {
                const Color uc = st.underline_color.a == 0 ? st.color : st.underline_color;
                const float ly = std::round((shifted_axis + size_px * 0.14f) * density) + off_y;
                drawUnderlineLine(target, st.underline, lx0, lx1, ly, thick, size_px * density, uc);
            }
            if (lx1 > lx0 && st.strikeout) {
                const float ly = std::round((shifted_axis - size_px * 0.28f) * density) + off_y;
                target.fillRect(Rect{lx0, ly, lx1 - lx0, thick}, st.color);
            }
        }
        return;
    }
    Rect box;
    if (!lb.vertical) {
        box =
            Rect{a0 * density, top * density + off_y, (a1_pt - a0) * density, atom->h_pt * density};
    } else {
        box =
            Rect{top * density, a0 * density + off_y, atom->h_pt * density, (a1_pt - a0) * density};
    }
    if (!(box.w > 0.0f) || !(box.h > 0.0f)) return;

    const doc::Node* n = doc::findNode((*in.doc), atom->owner);
    const ImageSpec* im = (n != nullptr) ? std::get_if<ImageSpec>(&n->payload) : nullptr;
    // 图片的字节不进文档（第十一节），资源表里没有它时退回占位框 —— 这是常规状态
    //   （文件刚打开、宿主还没注册），不是错误。竖排本期仍画占位框：图片在竖排里要不要
    //   跟着转 90 度是版式决定，按横排的盒子直接铺上去会得到一张被拉长的图。
    const ImageResource* res =
        (im != nullptr && !im->resource_id.empty()) ? in.images->find(im->resource_id) : nullptr;
    if (atom->atom == InlineAtom::Image && res != nullptr && !lb.vertical) {
        target.drawImage(imageResourceKey(res->id), res->version, res->rgba.data(), res->width,
                         res->height, box);
        return;
    }

    target.fillRect(box, in.cfg->atom_fill);
    target.strokeRect(box, in.cfg->atom_border, 1.0f);

    hb_font_t* hbf = (lb.bracket_font != nullptr) ? lb.bracket_font->hb() : nullptr;
    if (hbf == nullptr) return;
    // 框里写什么：图片写资源标识，公式写表达式；两者都空就写一个说明性的词 ——
    //   空框看不出是哪一种原子，而"看不出"正是这一层要避免的。
    std::string label;
    if (im != nullptr) {
        label = im->resource_id;
    } else if (n != nullptr && atom->atom == InlineAtom::Formula) {
        const auto* f = std::get_if<FormulaSpec>(&n->payload);
        if (f != nullptr) label = f->expr;
    }
    if (label.empty()) label = (atom->atom == InlineAtom::Formula) ? "公式" : "图片";

    const float pad = in.cfg->atom_pad_pt;
    const float avail = (a1_pt - a0) - pad * 2.0f;
    if (!(avail > 0.0f)) return;
    const float units_to_px = density / kFontScalePerPt;
    // 框内居中。横排下"居中"指基线：基线 = 框顶 + (框高 + ascent - descent) / 2；
    //   竖排下标签转 90°，居中指的是列内横轴，取框的横向中心（与括号同一条做法）。
    const float asc = lb.bracket_font->ascenderPt();
    const float desc = lb.bracket_font->descenderPt();
    const float centered = top + (atom->h_pt + asc - desc) * 0.5f;
    const float cross = lb.vertical ? (top + atom->h_pt * 0.5f) : centered;
    const float rot = lb.vertical ? 90.0f : 0.0f;

    std::vector<uint32_t> ids;
    std::vector<float> xs;
    std::vector<float> ys;
    float pen = 0.0f;
    for (uint32_t cp : utf8ToCodepoints(label)) {
        hb_codepoint_t g = 0;
        if (!hb_font_get_nominal_glyph(hbf, cp, &g) || g == 0) continue;  // 缺字跳过这一枚
        const float adv = hb_font_get_glyph_h_advance(hbf, g) / kFontScalePerPt;
        // 放不下就截断：溢出的字会盖到相邻内容上，比少写几个字更糟。
        if (pen + adv > avail) break;
        if (!lb.vertical) {
            xs.push_back((a0 + pad + pen) * density);
            ys.push_back(cross * density + off_y);
        } else {
            xs.push_back(cross * density);
            ys.push_back((a0 + pad + pen) * density + off_y);
        }
        ids.push_back(g);
        pen += adv;
    }
    if (!ids.empty()) {
        target.drawGlyphs(
            GlyphBatch{ids.data(), xs.data(), ys.data(), static_cast<int>(ids.size())},
            GlyphPaint{hbf, units_to_px, in.cfg->atom_text, rot});
    }
}

namespace {

/**
 * 换行符标记（形如 ↵）：一横、左端一枚实心箭头、右端向上折一竖。
 *
 * 用矩形与三角形拼，不借字体字形：这三份字体里都没有 U+21B5，箭头也只有中文字体才有
 * 一字不差的 U+2190 —— 借字形会在缺字的那一行静默消失。尺寸按这一行的字号算，于是
 * 缩放与字号一起变。
 * @param target 目标位图
 * @param along 行末位置（磅，行内轴）
 * @param cross 基线（磅，块轴）
 * @param size_pt 这一行的字号（磅）
 * @param density 设备像素 / 磅
 * @param vertical 竖排：整枚标记转 90 度
 * @param color 颜色
 * @param dy_px 整笔的纵向平移（连页接缝补画那半截时是负的带高）
 */
void drawBreakMark(PageSink& target, float along, float cross, float size_pt, float density,
                   bool vertical, Color color, float dy_px) {
    // 尺寸与落点都取整到设备像素：连页接缝那一趟是同一枚标记整体上移一个带高再画一次，
    //   两趟必须落到同一批像素上（判据是逐字节相同）。取整之前算，两趟会差出半像素的
    //   抗锯齿覆盖率 —— 差的正好是带边界那两行。
    const float t = std::round(std::max(1.0f, size_pt * 0.065f * density));  // 笔画宽度
    const float w = std::round(size_pt * 0.58f * density);                   // 横笔长度
    const float h = std::round(size_pt * 0.28f * density);                   // 竖笔高度
    const float head = std::round(size_pt * 0.28f * density);                // 箭头长度
    const float half = std::round(size_pt * 0.15f * density);                // 箭头半高
    // 平移量在缩放与取整之后加：先除 density 再乘回来会引入末位误差，而判据是逐字节比。
    const float a0 = std::round(along * density + size_pt * 0.06f * density);
    // 横笔抬到字高中段（0.28 em）：贴着基线画会显得沉在字底，与字处理软件里那一枚
    //   标记的位置也不同 —— 它大致落在 x 高度上沿那一带。
    const float bar_lo = std::round(cross * density - size_pt * 0.28f * density) + dy_px;
    const float right = a0 + w;
    const float mid = bar_lo + t * 0.5f;
    if (!vertical) {
        target.fillRect(Rect{a0, bar_lo, w, t}, color);
        target.fillRect(Rect{right - t, bar_lo - h, t, h + t}, color);
        target.fillTriangle(a0, mid, a0 + head, mid - half - t * 0.3f, a0 + head,
                            mid + half + t * 0.3f, color);
    } else {
        // 竖排：整枚转 90 度 —— 行内轴变 y、块轴变 x。
        target.fillRect(Rect{bar_lo, a0, t, w}, color);
        target.fillRect(Rect{bar_lo - h, right - t, h + t, t}, color);
        target.fillTriangle(mid, a0, mid - half - t * 0.3f, a0 + head, mid + half + t * 0.3f,
                            a0 + head, color);
    }
}

/**
 * 这一段纵向区间在不在这一带里（带是按块轴给的，两端各留 1 磅余量）。
 *
 * 余量不能省：行的块轴范围与带的边界是两套取整得来的，恰好压线的那一行会因为浮点差
 * 被两边同时判出去，于是带缝上少画一条。
 * @param lo_pt 这一段的下界（磅，块轴）
 * @param hi_pt 这一段的上界
 * @param band 带；空 = 不过滤带外
 * @return true = 落在这条带里
 */
bool inMarkBand(float lo_pt, float hi_pt, std::optional<Band> band) {
    if (!band.has_value()) return true;
    return !(hi_pt < band->lo_pt - 1.0f || lo_pt > band->hi_pt + 1.0f);
}

/**
 * 这一行要不要在这一页（这一带）上画标记。
 *
 * 三条判据：这一行排出了标记字体（没有就什么都画不了）、接缝那一趟只画越过带底的、
 * 带外的行不画。三处循环（编辑标记、括号、提示文字）共用同一套 —— 分散写的话，某一处
 * 漏掉"接缝那半截"的条件就会在带缝上重复画一次，而症状只在连页下出现。
 * @param lb 这一行
 * @param dy_px 整笔的纵向平移（连页接缝那一趟是负的带高）
 * @param density 设备像素 / 磅
 * @param slab_pt 一条带的高度（磅）
 * @param spill_only 这一趟只画越过带底的那一截
 * @param band 带；空 = 不过滤带外
 * @return true = 这一行要画
 */
bool keepMarkLine(const LineBox& lb, float dy_px, float density, float slab_pt, bool spill_only,
                  std::optional<Band> band) {
    if (!lb.bracket_font) return false;
    if (spill_only && !(lb.block_hi_pt > slab_pt)) return false;
    return inMarkBand(lb.block_lo_pt + dy_px / density, lb.block_hi_pt + dy_px / density, band);
}

}  // namespace

bool choiceMarkerOf(const RenderInput& in, const PlacedGlyph& pg, bool* checked, bool* square,
                    Color* color) {
    if (checked != nullptr) *checked = false;
    if (square != nullptr) *square = false;
    if (color != nullptr) *color = Color{};
    if (pg.paragraph < 0 || pg.paragraph >= static_cast<int>((*in.blocks).size())) return false;
    const doc::Text& text = (*in.blocks)[static_cast<size_t>(pg.paragraph)].cp_text;
    if (pg.cluster < 0 || static_cast<size_t>(pg.cluster) >= text.size()) return false;
    const uint32_t cp = text[static_cast<size_t>(pg.cluster)];
    const bool box = (cp == kCheckboxMarkOff || cp == kCheckboxMarkOn);
    const bool dot = (cp == kRadioMarkOff || cp == kRadioMarkOn);
    if (!box && !dot) return false;

    // 落在哪个控件上：控件集合给的区间是流位置，先折成"哪一块的第几个码点"再比。
    if (in.caret == nullptr) return false;
    for (size_t i = 0; i < (*in.control_node_ids).size(); ++i) {
        const Control& c = in.controls->at(static_cast<int>(i));
        if (c.range.start < 0 || in.caret->blockForFlow(c.range.start) != pg.paragraph) continue;
        const int off = pg.cluster - in.caret->cpAtFlow(c.range.start);
        if (off < 0) continue;
        const doc::Node* n = doc::findNode((*in.doc), (*in.control_node_ids)[i]);
        if (n == nullptr) continue;
        const auto* spec = std::get_if<ControlSpec>(&n->payload);
        if (spec == nullptr) continue;
        bool on = false;
        if (!controlMarkerAt(*spec, off, &on)) continue;
        if (checked != nullptr) *checked = on;
        if (square != nullptr) *square = box;
        if (color != nullptr) *color = spec->appearance.glyph.color;
        return true;
    }
    return false;
}

void paintChoiceMarker(PageSink& target, const RenderInput& in, const PlacedGlyph& pg, bool checked,
                       bool square, Color color, float dy) {
    const float density = in.cfg->density;
    if (!(density > 0.0f)) return;
    // 记号色没配（全透明）就跟随文字：记号是内容的一部分，正文什么颜色它就什么颜色。
    if (color.a == 0) color = pg.color;

    const float pen_x = pg.x_pt * density;
    const float pen_y = pg.y_pt * density + dy;

    // 记号的外径统一按字号定：方框与圆圈共用同一个数，两族图标的视觉大小才对得上。
    //   圆圈若借字体里的字形，它的直径就取决于字体 —— 同一个字号下与方框并排放着
    //   一个偏小一个偏大，一眼就看出来。
    const float size_px = pg.size_pt * density;
    const float adv_px = (pg.advance_pt > 0.0f ? pg.advance_pt : pg.size_pt) * density;
    if (!(size_px > 1.0f)) return;
    const float side = std::max(5.0f, std::round(size_px * 0.72f));
    const float thick = std::max(1.0f, std::round(size_px * 0.075f));
    // 格宽决定左右居中；底边坐在基线上，与字体里那些方框字一致。
    const float cx = pen_x + adv_px * 0.5f;
    const float cy = pen_y - side * 0.5f;

    if (!square) {
        // 圆圈：圆环 + 选中时圆心一个实心点。半径收到"外沿正好等于 side/2"，
        //   于是方框与圆圈的外接框一样大，切换时看着不跳。
        const float radius = std::max(1.0f, side * 0.5f - thick * 0.5f);
        target.strokeCircle(cx, cy, radius, color, thick);
        if (!checked) return;
        target.fillCircle(cx, cy, std::max(1.0f, radius - thick * 1.6f), color);
        return;
    }

    // 方框：四条边由整数矩形拼出来，边长与线宽都取整 —— 右 / 下边才不会比左 / 上边多占一像素。
    const float left = std::round(cx - side * 0.5f);
    const float top = std::round(cy - side * 0.5f);
    target.strokeRect(Rect{left, top, side, side}, color, thick);
    if (!checked) return;

    // 对勾：一条折线，圆头圆角，覆盖率按距离算 —— 与方框同为三像素宽的笔画，
    //   斜线上不会出现锯齿台阶。比例按框边长算，字号变了跟着缩。
    const float mark[6] = {
        left + side * 0.26f, top + side * 0.52f,  left + side * 0.43f,
        top + side * 0.70f,  left + side * 0.76f, top + side * 0.30f,
    };
    const float w = std::max(1.0f, std::round(side * 0.14f));
    target.strokePolyline(mark, 3, color, w);
}

void drawWatermark(PageSink& target, const RenderInput& in, int page_index,
                   std::optional<Band> band) {
    (void)page_index;
    const WatermarkSpec w = in.watermark;
    if (!w.enabled || w.text.empty()) return;
    const std::vector<uint32_t> cps = utf8ToCodepoints(w.text);
    if (cps.empty()) return;

    // 挑一张画得出第一个字的脸：引擎不知道"哪一号是中文"，只能试。
    //   水印是一条辅助文字，选错字体的代价是缺字，不会影响正文。
    FontInstance* face = nullptr;
    for (int i = 0; i < in.fonts->faceCount(); ++i) {
        FontInstance* f = in.fonts->instance(i, w.size_pt, kWeightRegular);
        if (f == nullptr) continue;
        hb_codepoint_t g = 0;
        if (hb_font_get_nominal_glyph(f->hb(), cps.front(), &g) && g != 0) {
            face = f;
            break;
        }
    }
    if (face == nullptr) return;

    hb_font_t* hb = face->hb();
    std::vector<uint32_t> gids;
    gids.reserve(cps.size());
    std::vector<float> advs;
    advs.reserve(cps.size());
    float total = 0.0f;
    for (const uint32_t cp : cps) {
        hb_codepoint_t g = 0;
        if (!hb_font_get_nominal_glyph(hb, cp, &g)) g = 0;
        const float a = static_cast<float>(hb_font_get_glyph_h_advance(hb, g)) / kFontScalePerPt;
        gids.push_back(static_cast<uint32_t>(g));
        advs.push_back(a);
        total += a;
    }
    if (!(total > 0.0f)) return;

    const float density = in.cfg->density;
    const float units_to_px = density / kFontScalePerPt;
    // 落在整页的中心，不是正文区的中心：Word 的水印以纸面为参照，页边距改了水印不跟着挪。
    const float cx = in.cfg->page.width_pt * 0.5f;
    const float cy = in.cfg->page.height_pt * 0.5f;
    const float rad = w.angle_deg * 3.14159265f / 180.0f;
    const float dx = std::cos(rad);
    const float dy = std::sin(rad);
    // 基线沿法线让开一点：字形坐在基线上，不让开的话整行会偏到中心之上。
    const float nx = -dy;
    const float ny = dx;
    const float off = w.size_pt * 0.36f;

    float s = -total * 0.5f;
    for (size_t i = 0; i < gids.size(); ++i) {
        const float px = cx + dx * s + nx * off;
        const float py = cy + dy * s + ny * off;
        s += advs[i];
        if (gids[i] == 0) continue;
        // 分带重画：只画这一带里的字（上下各留一个字身，免得半个字被裁掉）。
        if (band.has_value() && (py < band->lo_pt - w.size_pt || py > band->hi_pt + w.size_pt)) {
            continue;
        }
        const uint32_t one = gids[i];
        const float x = px * density;
        const float y = py * density;
        target.drawGlyphs(GlyphBatch{&one, &x, &y, 1},
                          GlyphPaint{hb, units_to_px, w.color, w.angle_deg});
    }
}

/**
 * 不可见字符标记（页内坐标，画进页位图）：段落标记、空格的中点、制表符的箭头。
 *
 * 只画进位图、不占宽度 —— 标记是版面之外的一层注释，断行、命中、光标落点都不认它，
 * 所以开关它只需要重光栅（签名里混了档位与颜色，见 rasterSignature）。
 *
 * 几何全部从行盒派生：段落标记坐在"这一段的最后一行"的行末（段内码点数 == 行盒的
 * last_cp），空格的中点坐在该簇的 inline_pt 与下一簇的 inline_pt 之间。字体与基线取
 * 行盒的 bracket_font / bracket_axis_pt —— 那是块主字体，标记的粗细与风格才跟正文一致。
 */
void drawEditingMarks(PageSink& target, const RenderInput& in, const LayoutResult& layout,
                      const std::vector<BlockSpec>& blocks, int page_index,
                      std::optional<Band> band, float dy_px, bool spill_only) {
    // 档位与只读态的合成判断（只读是呈现态，标记会被印出来，与表单括号同一条）。
    if (!in.marks_shown) return;
    const MarksMode mode = in.cfg->marks;

    const float density = in.cfg->density;
    const float units_to_px = density / kFontScalePerPt;
    const float slab_pt = in.cfg->page.slabHeightPt();
    const std::vector<BlockSpec>& bs = blocks;
    const bool dot_mode = (mode == MarksMode::All);

    const std::vector<LineBox>& lines = layout.lines;
    for (int k : layout.linesOnPage(page_index)) {
        const LineBox& lb = lines[static_cast<size_t>(k)];
        if (!keepMarkLine(lb, dy_px, density, slab_pt, spill_only, band)) {
            continue;
        }

        hb_font_t* hbf = lb.bracket_font->hb();
        const float x0 = lb.inline_origin_pt;
        const float x1 = lb.inline_origin_pt + lb.inline_end_pt;
        const float axis = lb.bracket_axis_pt;
        if (lb.paragraph < 0 || lb.paragraph >= static_cast<int>(bs.size())) continue;
        const doc::Text& text = bs[static_cast<size_t>(lb.paragraph)].cp_text;

        // 空格与制表符：每个簇各画一枚，位置取簇的起点、宽度取到下一簇的起点。
        //   簇的 cp 是段内码点下标（不是码点本身），要拿它回块流里查那一个字。
        if (dot_mode) {
            // 中点的纵向位置按这一行的字号算：太小看不见，太低就跟正文混在一起。
            const float mid = axis - lb.size_pt * 0.30f;
            for (size_t ci = 0; ci < lb.clusters.size(); ++ci) {
                const LineCluster& c = lb.clusters[ci];
                if (!isGlyphCluster(c)) continue;
                if (c.cp >= static_cast<uint32_t>(text.size())) continue;
                const float a0 = x0 + c.inline_pt;
                const float a1 =
                    (ci + 1 < lb.clusters.size()) ? x0 + lb.clusters[ci + 1].inline_pt : x1;
                if (!(a1 > a0)) continue;
                const uint32_t ch = text[c.cp];
                if (ch == 0x20 || ch == 0x3000) {
                    const float cx = (a0 + a1) * 0.5f;
                    // 半角空格画中点，全角空格画空心小方块：两者的占位差四倍，同一个点
                    //   放在全角格里会显得那一格是空的（与字处理软件的画法也一致）。
                    const bool full = (ch == 0x3000);
                    const float s0 = full ? std::max(3.0f, lb.size_pt * 0.42f * density) : 0.0f;
                    // 半角空格的格宽只有 0.22 em：点若按字号取（0.09 em）就占了四成，
                    //   再经 fillRect 的 floor/ceil 向外取整，1 px 的框会撑成 2 px，
                    //   连续空格于是挤成一条线。按格宽的三成取，并吸附到整像素。
                    const float dot_px = std::max(1.0f, std::round((a1 - a0) * 0.30f * density));
                    if (!lb.vertical) {
                        if (full) {
                            const float x0 = cx * density - s0 * 0.5f;
                            const float y0 = mid * density + dy_px - s0 * 0.5f;
                            const float st = std::max(1.0f, s0 * 0.12f);
                            target.fillRect(Rect{x0, y0, s0, st}, in.cfg->mark_color);
                            target.fillRect(Rect{x0, y0 + s0 - st, s0, st}, in.cfg->mark_color);
                            target.fillRect(Rect{x0, y0, st, s0}, in.cfg->mark_color);
                            target.fillRect(Rect{x0 + s0 - st, y0, st, s0}, in.cfg->mark_color);
                        } else {
                            target.fillRect(Rect{std::round(cx * density - dot_px * 0.5f),
                                                 std::round(mid * density + dy_px), dot_px, dot_px},
                                            in.cfg->mark_color);
                        }
                    } else {
                        // 竖排：行内轴是 y、块轴是 x，中点跟着换轴（方块不必转）。
                        target.fillRect(
                            Rect{std::round(mid * density),
                                 std::round(cx * density + dy_px - dot_px * 0.5f), dot_px, dot_px},
                            in.cfg->mark_color);
                    }
                } else if (ch == 0x09) {
                    // 制表符用右箭头字形；字体里没有这一枚就跳过，不画半个箭头。
                    hb_codepoint_t g = 0;
                    if (!hb_font_get_nominal_glyph(hbf, 0x2192, &g) || !g) continue;
                    if (!lb.vertical) {
                        target.drawGlyph(hbf, g, a0 * density, axis * density + dy_px, units_to_px,
                                         in.cfg->mark_color, 0.0f);
                    } else {
                        target.drawGlyph(hbf, g, axis * density, a0 * density + dy_px, units_to_px,
                                         in.cfg->mark_color, 90.0f);
                    }
                }
            }
        }

        // 段落标记只画在这一段的最后一行：段内码点数 == 行盒的 last_cp。
        //   空段（码点 0 个）的最后一行就是它唯一那一行，标记落在行首。
        if (lb.last_cp != static_cast<uint32_t>(text.size())) continue;
        drawBreakMark(target, x1, axis, lb.size_pt, density, lb.vertical, in.cfg->mark_color,
                      dy_px);
    }
}

/**
 * 表单标记（页内坐标，画进页位图）：方括号常显（开关关掉则一个都不显示）；小点是独立
 * 开关，开时所有控件都画，与焦点无关。
 * 括号用字体里的字形而非矩形拼几何：真字形与正文同粗细、同风格，随字号缩放；无法纵向
 * 拉伸，所以跨行时每行各括一次。
 *
 * 几何从行盒派生：位置取占位簇的 inline_pt、朝向取 bracket_side、字体与基线取行盒的
 * bracket_font 与 bracket_axis_pt —— 要画与要占位共用同一份数据，槽在就画得出。
 *
 * 画在页位图里而不是帧上：每一次变化都伴随重排或光栅签名变化，不需要"矩形出口"；
 * 跟着内容缓存反而少一份逐帧擦除的账。
 */
void drawControlMarks(PageSink& target, const RenderInput& in, const LayoutResult& layout,
                      int page_index, std::optional<Band> band, float dy_px, bool spill_only) {
    // 只读不画：它是呈现与打印态，括号落进版面就印出来了。
    if (in.mode == EditMode::ReadOnly) return;

    const float density = in.cfg->density;
    const float units_to_px = density / kFontScalePerPt;
    const float dot = std::max(1.0f, in.cfg->control_dot_pt * density);
    // 接缝那一趟：只画越过带底的那一截（见 drawPage），坐标整体上移一个带高。
    const float slab_pt = in.cfg->page.slabHeightPt();

    // 括号：只过这一页的行（见 LayoutResult::page_lines），带外的行跳过。
    //   与原子框那段同一个走法：一条带的边界就是行的块轴范围。
    const std::vector<LineBox>& lines = layout.lines;
    for (int k : layout.linesOnPage(page_index)) {
        const LineBox& lb = lines[static_cast<size_t>(k)];
        if (!keepMarkLine(lb, dy_px, density, slab_pt, spill_only, band)) {
            continue;
        }

        for (const LineCluster& c : lb.clusters) {
            const LineBracket* bracket = bracketOf(c);
            if (bracket == nullptr) continue;
            // 括号跟着内容 run 的字体走：排版的槽宽按同一份字体算，绘制必须用同一个，
            //   否则字形的 advance 与槽宽对不上，括号会压字或留一条空缝。
            const bool open = (bracket->side == BracketSide::Open);
            // 画的是边界属性那一串，不是固定字形。文本从记录里读（与提示文字同一条路），
            //   排版那边按同一串量过宽度，两处读同一个来源才对得上。
            const doc::Node* owner_node = doc::findNode((*in.doc), bracket->owner);
            const auto* owner_spec =
                (owner_node != nullptr) ? std::get_if<ControlSpec>(&owner_node->payload) : nullptr;
            if (owner_spec == nullptr) continue;
            const std::string& text =
                open ? owner_spec->appearance.boundaryOpen : owner_spec->appearance.boundaryClose;
            if (text.empty()) continue;  // 不画：占位簇仍在（流里有那一位）
            hb_font_t* hbf = (bracket->font != nullptr ? bracket->font : lb.bracket_font)->hb();
            if (hbf == nullptr) continue;

            const Color col = bracket->read_only ? in.cfg->control_mark_ro : in.cfg->control_mark;

            // 槽 = [槽首, 槽首 + 边界文本的 advance 之和 + 间隙)（槽宽由排版给，等于簇的 advance）。
            //   文本要贴住槽里朝向内容的那一端，间隙才落在边界与内容之间：
            //     开边界槽：内容在右 → 文本贴槽首（间隙落在它右边）
            //     闭边界槽：内容在左 → 文本贴槽尾（间隙落在它左边）
            //   间隙必须和排版用同一个常数（kControlBracketSlotGapPt）。
            //     各算各的 = 边界盖到相邻的字上，或者槽里空一条而字已经走了。
            const float along_pt =
                lb.inline_origin_pt + c.inline_pt + (open ? 0.0f : kControlBracketSlotGapPt);

            // 逐码点排：多字符边界是一串字形沿行内轴推进，不是一枚。宽度按同一套换算
            //   （raw units / kFontScalePerPt = 磅）与排版量的一致；缺字跳过，不留空。
            std::vector<hb_codepoint_t> ids;
            std::vector<float> xs;
            std::vector<float> ys;
            float pen = 0.0f;
            for (uint32_t cp : utf8ToCodepoints(text)) {
                hb_codepoint_t g = 0;
                if (!hb_font_get_nominal_glyph(hbf, cp, &g) || g == 0) continue;
                const float adv = hb_font_get_glyph_h_advance(hbf, g) / kFontScalePerPt;
                if (!(adv > 0.0f)) continue;
                if (!lb.vertical) {
                    // 横排：字形原点的 y 就是基线，行内轴是 x。
                    xs.push_back((along_pt + pen) * density);
                    ys.push_back(lb.bracket_axis_pt * density + dy_px);
                } else {
                    // 竖排：边界跟着转 90°（顺时针）。字形轮廓本身是横排形态，
                    //   [ 转过来开口朝下 —— 正好是"内容继续往下排"的意思。
                    //   不转的话边界会横躺在列里，开口方向与行内轴垂直（错的）。
                    //   旋转后 advance 沿 +y，所以位置分量是 (列内横轴笔位, 行内轴)。
                    xs.push_back(lb.bracket_axis_pt * density);
                    ys.push_back((along_pt + pen) * density + dy_px);
                }
                ids.push_back(g);
                pen += adv;
            }
            if (ids.empty()) continue;
            target.drawGlyphs(
                GlyphBatch{ids.data(), xs.data(), ys.data(), static_cast<int>(ids.size())},
                GlyphPaint{hbf, units_to_px, col, lb.vertical ? 90.0f : 0.0f});
        }
    }

    // 提示文字：空控件里那句"该填什么"。几何取占位簇的位置与宽度（槽宽就是它排出来的
    //   那一段），字体与基线取括号那一套。它替内容占位，所以用灰色 —— 与正文同色会被
    //   当成已经填好的字读走。
    //   只读态上面已经返回了：提示是编辑期的辅助，印在纸上就是凭空多出一句话。
    for (int k : layout.linesOnPage(page_index)) {
        const LineBox& lb = lines[static_cast<size_t>(k)];
        if (!keepMarkLine(lb, dy_px, density, slab_pt, spill_only, band)) {
            continue;
        }

        for (size_t ci = 0; ci < lb.clusters.size(); ++ci) {
            const LineCluster& c = lb.clusters[ci];
            const LineHint* hint = hintOf(c);
            if (hint == nullptr) continue;
            const doc::Node* n = doc::findNode((*in.doc), hint->owner);
            const auto* spec = (n != nullptr) ? std::get_if<ControlSpec>(&n->payload) : nullptr;
            if (spec == nullptr || spec->appearance.placeholder.empty()) continue;
            const FontInstance* face = (hint->font != nullptr) ? hint->font : lb.bracket_font;
            hb_font_t* hbf = (face != nullptr) ? face->hb() : nullptr;
            if (hbf == nullptr) continue;

            const float a0 = lb.inline_origin_pt + c.inline_pt;
            const float a1 = (ci + 1 < lb.clusters.size())
                                 ? lb.inline_origin_pt + lb.clusters[ci + 1].inline_pt
                                 : lb.inline_origin_pt + lb.inline_end_pt;
            // 宽度上限就是槽宽：排版按它截过一次，这里按同一个上限截第二次 ——
            //   换成另一个上限，截断点就会落在槽外或槽里空一段（见 hintAdvancePt）。
            const float avail = a1 - a0;
            if (!(avail > 0.0f)) continue;

            std::vector<uint32_t> ids;
            std::vector<float> xs;
            std::vector<float> ys;
            float pen = 0.0f;
            for (uint32_t cp : utf8ToCodepoints(spec->appearance.placeholder)) {
                hb_codepoint_t g = 0;
                if (!hb_font_get_nominal_glyph(hbf, cp, &g) || g == 0) continue;  // 缺字跳过
                const float adv = hb_font_get_glyph_h_advance(hbf, g) / kFontScalePerPt;
                if (pen + adv > avail + 0.01f) break;
                if (!lb.vertical) {
                    xs.push_back((a0 + pen) * density);
                    ys.push_back(lb.bracket_axis_pt * density + dy_px);
                } else {
                    // 竖排：与括号同一套做法，整笔转 90 度，沿列往下推进。
                    xs.push_back(lb.bracket_axis_pt * density);
                    ys.push_back((a0 + pen) * density + dy_px);
                }
                ids.push_back(g);
                pen += adv;
            }
            if (ids.empty()) continue;
            target.drawGlyphs(
                GlyphBatch{ids.data(), xs.data(), ys.data(), static_cast<int>(ids.size())},
                GlyphPaint{hbf, units_to_px, in.cfg->control_hint, lb.vertical ? 90.0f : 0.0f});
        }
    }

    // 小点是独立开关，与括号无关：关着就到这儿结束。
    if (!in.cfg->show_control_dots) return;

    // 开启时所有控件都画 —— 不区分焦点。它只表示"这里有一个字段"，
    //   不表示"光标不在这里"，所以这里不问归属，也不跳过聚焦的那个。
    for (int ci = 0; ci < in.controls->size(); ++ci) {
        const Control& c = in.controls->at(ci);
        const Color col = c.read_only ? in.cfg->control_mark_ro : in.cfg->control_mark;
        for (const PageRect& cr : in.control_geometry->rects(ci)) {
            if (cr.page != page_index) continue;
            if (spill_only && !(cr.r_pt.y + cr.r_pt.h > slab_pt)) continue;
            if (!inMarkBand(cr.r_pt.y + dy_px / density, cr.r_pt.y + cr.r_pt.h + dy_px / density,
                            band)) {
                continue;
            }
            // 小点：右下角、内缩一点
            const float x1 = (cr.r_pt.x + cr.r_pt.w) * density;
            const float y1 = (cr.r_pt.y + cr.r_pt.h) * density + dy_px;
            target.fillRect(Rect{x1 - dot, y1 - dot, dot, dot}, col);
        }
    }
}

}  // namespace heditor
