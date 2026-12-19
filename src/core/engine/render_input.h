/**
 * 绘制的输入：一页画出来需要知道的一切，全部是只读指针。
 *
 * 为什么单独成结构：绘制若直接读引擎的十来个私有成员，"画什么"与"引擎存了什么"就粘在
 * 一起，绘制既搬不出去，也没法在不建引擎的情况下验一张页位图。这份结构就是那条边界 ——
 * 填它的只有一个地方（EditorEngine::renderInput），读它的只有绘制。
 *
 * 字段全是必需项，不留可省略的空档：少填一项就是一处空指针，绘制第一行就会崩，
 * 不会静默画出一张缺东西的页。
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/doc/api/control.h"
#include "core/doc/api/document.h"
#include "core/doc/api/edit_mode.h"
#include "core/doc/api/field_eval.h"
#include "core/doc/api/node_id.h"
#include "core/doc/api/section_spec.h"
#include "core/engine/api/engine_config.h"
#include "core/engine/control_geometry.h"
#include "core/engine/header_footer.h"
#include "core/engine/image_store.h"
#include "core/engine/page_geometry.h"
#include "core/layout/api/layout.h"
#include "core/text/api/font.h"

namespace heditor {

/**
 * 浮动图拖动预览的瞬态位移。
 *
 * 拖动中"图在哪、文字让不让开"是两件事：四周型 / 上下型会把位移叠进排版再真重排，衬于
 * 文字上下方那两档不占版面、只挪绘制。所以位移本身就是绘制要的一份输入（见
 * floatPreviewPos），而不是某个排版结果的字段。
 */
struct FloatPreview {
    /**
     * 预览中的图片节点（kInvalidNodeId = 没有预览）。
     */
    NodeId id = kInvalidNodeId;

    /**
     * 瞬态位移（磅），叠在排版给出的位置上。
     */
    float dx_pt = 0.0f;

    /**
     * 同上，纵向。
     */
    float dy_pt = 0.0f;

    /**
     * 位移已经排进版面（四周型 / 上下型）。
     *
     * 为真时不能再叠一次：那种预览下 placed_floats 就是预览位置，再叠一遍图会跑到两倍远
     * 的地方，而文字只让开了一倍。
     */
    bool placed = false;
};

/**
 * 位置解析器（前置声明）：控件区间是流位置，画之前要折成"哪一块的第几个码点"。
 */
class CaretResolver;

/**
 * 一页的绘制输入。
 */
struct RenderInput {
    /**
     * 当前修订（控件记录、图片资源标识都从它读）。
     */
    const doc::Doc* doc = nullptr;

    /**
     * 排版结果（行盒、字形、表格与浮动图的位置）。
     */
    const LayoutResult* layout = nullptr;

    /**
     * 全量块流：页标记读段文本，行指纹混行内对象的摘要。
     */
    const std::vector<BlockSpec>* blocks = nullptr;

    /**
     * 控件集合下标到节点 id 的映射（绘制控件标记时按它找记录）。
     */
    const std::vector<NodeId>* control_node_ids = nullptr;

    /**
     * 图片资源表（原子的位图字节在它这儿）。
     */
    const ImageStore* images = nullptr;

    /**
     * 控件区间树（选择类记号按它找"这一枚字落在哪个控件上"）。
     */
    const ControlSet* controls = nullptr;

    /**
     * 位置解析器：控件区间存的是流位置，画符号之前要折成"哪一块的第几个码点"。
     */
    const CaretResolver* caret = nullptr;

    /**
     * 控件几何（括号、提示文字、小点按它取矩形）。
     */
    const ControlGeometry* control_geometry = nullptr;

    /**
     * 字体库（水印挑脸、原子框里的说明文字）。
     *
     * 不是 const：挑脸与取字形要往字体实例的缓存里写。
     */
    FontLibrary* fonts = nullptr;

    /**
     * 引擎配置（缩放、颜色、页度量、标记档位）。
     */
    const EngineConfig* cfg = nullptr;

    /**
     * 编辑模式：只读态不画控件标记与段落标记。
     */
    EditMode mode = EditMode::Document;

    /**
     * 本节的水印（绘制按节取，一页一值）。
     */
    WatermarkSpec watermark;

    /**
     * 页眉页脚的六组片段（引擎每轮排版时重建一份，绘制按页挑选）。
     */
    const HeaderFooterSet* hf = nullptr;

    /**
     * 正文每页的可排范围（页眉撑高后的上下沿）。绘制侧夹浮动图与排版读同一份；
     * 空指针 = 退回页边距。
     */
    const BodyAreas* body_areas = nullptr;

    /**
     * 此刻在编辑哪一条内容流（0 正文、1..3 页眉、4..6 页脚）。
     *
     * 指示器要按它决定"哪一块不灰化、哪一块画高亮框"，所以它属于绘制输入而不是
     * 引擎的私事：同一份文档在两种模式下画出来的像素不同。
     */
    int story_slot = 0;

    /**
     * 片段流钉在哪一页。为 -1 时表示正文流（没有钉住页）。
     */
    int story_page = -1;

    /**
     * 段落标记与换行标记此刻画不画。
     *
     * 由引擎按"档位 + 模式"算好：绘制不该知道只读态与档位的关系，它只需要"画不画"。
     */
    bool marks_shown = false;

    /**
     * 浮动图拖动预览的瞬态位移。
     */
    FloatPreview float_preview;

    /**
     * 域求值的宿主上下文（打印日期、文档属性）。页码与总页数由绘制按页填。
     */
    const FieldContext* field_ctx = nullptr;

    /**
     * 当前页码设置（第一节的格式、起始值与重新编号开关）。
     */
    PageNumbering page_numbering;
};

/**
 * 一页上要画的页眉与页脚。
 */
struct HfOnPage { /**
     * 这一页的页眉；nullptr = 没有。
     */
    const HfFragment* header = nullptr;

    /**
     * 这一页的页脚；nullptr = 没有。
     */
    const HfFragment* footer = nullptr;
};

/**
 * 按页号挑出这一页的页眉与页脚。
 *
 * 绘制与页场景都走这一处：两处各挑一遍，就会出现"画的是首页那一组、脏矩形按奇数页那一组
 * 算"的错配，而它只表现为某一页改完之后另一页不刷新。
 *
 * @param in 绘制输入
 * @param page 页号（0 基）
 * @returns 两组片段（没有时为空指针）
 */
inline HfOnPage hfOnPage(const RenderInput& in, int page) {
    HfOnPage out;
    if (in.hf == nullptr || in.cfg == nullptr) return out;
    // 连页没有页：条带不是纸，页眉页脚无处可落（与页边框同一档）。
    if (in.cfg->page.continuous) return out;
    const int hv = hfVariantForPage(in.hf->headers, page);
    const int fv = hfVariantForPage(in.hf->footers, page);
    if (in.hf->headers[hv].present()) out.header = &in.hf->headers[hv];
    if (in.hf->footers[fv].present()) out.footer = &in.hf->footers[fv];
    return out;
}

/**
 * 一页在像素上的宽度（页宽 × 缩放，至少 1 像素）。
 *
 * 取整规则只有这一份：页位图的尺寸、脏矩形、导出的行距都靠它对齐，各写一遍就会出现
 * "位图 1123 行、脏区算到 1122.7"这种半像素错位。
 *
 * @param cfg 引擎配置
 * @return 像素宽度
 */
inline int pagePxWidthOf(const EngineConfig& cfg) {
    return std::max(1, static_cast<int>(std::lround(cfg.page.width_pt * cfg.density)));
}

/**
 * 一页在像素上的高度。
 *
 * @param cfg 引擎配置
 * @return 像素高度
 */
inline int pagePxHeightOf(const EngineConfig& cfg) {
    return std::max(1, static_cast<int>(std::lround(cfg.page.height_pt * cfg.density)));
}

/**
 * 页间隙（设备像素）。
 * @param cfg 引擎配置
 * @return 像素
 */
inline int pageGapPxOf(const EngineConfig& cfg) {
    return std::max(0, static_cast<int>(std::lround(cfg.page_gap_pt * cfg.density)));
}

/**
 * 折页用的页几何：密度、页位图像素高与页间隙，三样从同一份配置算出来。
 * @param cfg 引擎配置
 * @return 页几何
 */
inline PageGeometry pageGeometryOf(const EngineConfig& cfg) {
    return PageGeometry{cfg.density, pagePxHeightOf(cfg), pageGapPxOf(cfg)};
}

/**
 * 绘制侧按页取正文范围：与排版同一份（RenderInput::body_areas），没有页眉页脚时退回页边距。
 * @param in 绘制输入
 * @param page 页号
 * @returns 正文上下沿（页内磅）
 */
inline BodyArea bodyAreaOn(const RenderInput& in, int page) {
    if (in.body_areas != nullptr) return in.body_areas->at(page, in.cfg->page.continuous);
    const PageMetrics& pm = in.cfg->page;
    return BodyArea{pm.margins.top, pm.height_pt - pm.margins.bottom};
}

/**
 * 一张浮动图此刻该画在哪：排版位置 + 预览位移，再夹进版心。
 *
 * 夹取在这里而不是排版里：拖动中的位置同样要夹，否则衬于文字上下方那两档（不重排、只挪
 * 绘制）会一路拖出纸外，画出来被页边界切掉一半。
 *
 * @param cfg 引擎配置（页度量与版心）
 * @param area 这一页的正文范围（页眉撑高后更低）
 * @param pv 拖动预览
 * @param pf 排版给出的位置
 * @param x 写回页内左端（磅），可为空
 * @param y 写回页内上端（磅），可为空
 */
inline void floatPreviewPos(const EngineConfig& cfg, const BodyArea& area, const FloatPreview& pv,
                            const PlacedFloat& pf, float* x, float* y) {
    float px = pf.x;
    float py = pf.y;
    if (!pv.placed && pv.id != kInvalidNodeId && pv.id == static_cast<NodeId>(pf.handle)) {
        px += pv.dx_pt;
        py += pv.dy_pt;
    }
    const Point clamped = clampFloatBoxToTextArea(cfg.page, area, Size{pf.w, pf.h}, Point{px, py});
    if (x != nullptr) *x = clamped.x;
    if (y != nullptr) *y = clamped.y;
}

}  // namespace heditor
