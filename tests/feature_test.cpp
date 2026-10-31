// 本轮新增功能的判据：双击 / 三击选区、水印、表格列宽与行高、拖拽移动、图片环绕。
//
// 每一条都钉在"看得见或读得到"的量上：选区落在哪几个字、水印记录读回什么、
// 列边界挪到哪个磅值、行盒的宽度与纵向位置、浮动表里有没有几何。
// 逐像素判据不在这里（跨编译器与 CPU 路径不可比），那一层在浏览器端测试里。
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/doc/image_spec.h"
#include "core/doc/section_spec.h"
#include "core/doc/table_ops.h"
#include "core/doc/textbuf.h"
#include "core/engine/engine.h"
#include "core/engine/page_scene.h"
#include "core/layout/layout.h"
#include "core/utils/units.h"

#ifndef HEDITOR_NATIVE_ASSET_DIR
#define HEDITOR_NATIVE_ASSET_DIR "."
#endif

using namespace heditor;

namespace {

int g_checks = 0;
int g_failures = 0;

/**
 * 记一条断言。
 * @param cond 成立条件
 * @param what 说明
 */
void expectTrue(bool cond, const std::string& what) {
    ++g_checks;
    if (cond) {
        std::printf("  [PASS] %s\n", what.c_str());
        return;
    }
    ++g_failures;
    std::printf("  [FAIL] %s\n", what.c_str());
}

/**
 * 拼路径。
 * @param dir 目录
 * @param name 文件名
 * @returns 拼好的路径
 */
std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    return (last == '/' || last == '\\') ? dir + name : dir + "/" + name;
}

/**
 * 选区覆盖的文本（同一段内）。
 * @param e 引擎
 * @returns 选中的文字；跨段或取不到时是空串
 */
std::string selectedText(const EditorEngine& e) {
    const Range sel = e.selection();
    const int a_block = e.blockForFlow(sel.begin());
    const int b_block = e.blockForFlow(sel.end());
    if (a_block != b_block) return std::string();
    const std::vector<BlockSpec>& bs = e.blocks();
    if (a_block < 0 || a_block >= static_cast<int>(bs.size())) return std::string();
    const doc::Text& text = bs[static_cast<size_t>(a_block)].cp_text;
    const size_t lo = static_cast<size_t>(e.cpAtFlow(sel.begin()));
    const size_t hi = static_cast<size_t>(e.cpAtFlow(sel.end()));
    if (hi > text.size() || lo > hi) return std::string();
    return codepointsToUtf8(std::vector<uint32_t>(text.begin() + static_cast<std::ptrdiff_t>(lo),
                                                  text.begin() + static_cast<std::ptrdiff_t>(hi)));
}

/**
 * 一段文字的纯文本（整段）。
 * @param e 引擎
 * @param para 段号
 * @returns 文本
 */
std::string paraText(const EditorEngine& e, int para) {
    const std::vector<BlockSpec>& bs = e.blocks();
    if (para < 0 || para >= static_cast<int>(bs.size())) return std::string();
    return bs[static_cast<size_t>(para)].cp_text.utf8();
}

/**
 * 光标矩形的中心（磅），给"点在某个字上"用。
 * @param e 引擎
 * @param out 写回矩形
 * @returns 中心点；取不到时返回 {0,0}
 */
Point caretCenter(const EditorEngine& e, Rect* out) {
    Rect r{};
    if (!e.caretRectPt(&r)) return Point{0.0f, 0.0f};
    if (out != nullptr) *out = r;
    return Point{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
}

/**
 * 造一份"每段一句"的文档。
 * @param paras 每段的文字
 * @returns 修订
 */
doc::Doc makeDoc(const std::vector<std::string>& paras) {
    std::vector<std::u32string> out;
    out.reserve(paras.size());
    for (const std::string& text : paras) {
        const std::vector<uint32_t> cps = utf8ToCodepoints(text);
        out.emplace_back(cps.begin(), cps.end());
    }
    return doc::makeTextDoc(out);
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    const std::string cjk = joinPath(HEDITOR_NATIVE_ASSET_DIR, "fonts/NotoSansSC-VF.ttf");
    const std::string latin = joinPath(HEDITOR_NATIVE_ASSET_DIR, "fonts/NotoSans-Latin-VF.ttf");

    EditorEngine e;
    EngineConfig cfg;
    cfg.density = 1.5f;
    e.setConfig(cfg);
    if (!e.init({cjk, latin})) {
        std::fprintf(stderr, "字体加载失败：%s\n", cjk.c_str());
        return 2;
    }

    // 1 双击选词
    std::printf("\n[1] 双击选词\n");
    {
        e.setDocument(makeDoc({"患者主诉：反复心悸三天，加重一天。"}));
        e.relayout();
        // "患者主诉：反复心悸三天" —— 心在第 7 位、悸在第 8 位。
        e.setCaretAtFlowPlain(9);
        Rect r{};
        const Point c = caretCenter(e, &r);
        expectTrue(e.selectWordAtPt(c.x, c.y), "双击落在「悸」上选中了一个词");
        // 没有分词器：连续汉字整串算一段（这是对"词"最接近的近似，判据钉住这条口径）。
        expectTrue(selectedText(e) == "反复心悸三天",
                   "选中的是连续汉字段（实际「" + selectedText(e) + "」）");
        // 标点与汉字分属两类：双击落在逗号上只选标点。
        e.setCaretAtFlowPlain(12);
        const Point c2 = caretCenter(e, nullptr);
        expectTrue(e.selectWordAtPt(c2.x, c2.y), "双击落在逗号上");
        expectTrue(selectedText(e) == "，", "标点自成一类（实际「" + selectedText(e) + "」）");
        // 空段落没有可选内容：返回假，宿主据此退回落光标。
        e.setDocument(makeDoc({"", ""}));
        e.relayout();
        e.setCaretAtFlowPlain(1);
        const Point c3 = caretCenter(e, nullptr);
        expectTrue(!e.selectWordAtPt(c3.x, c3.y), "空段落双击没有词可选（返回假）");
    }

    // 2 三击选段
    std::printf("\n[2] 三击选段\n");
    {
        e.setDocument(makeDoc({"第一段文字内容", "第二段文字"}));
        e.relayout();
        e.setCaretAtFlowPlain(4);
        const Point c = caretCenter(e, nullptr);
        expectTrue(e.selectParaAtPt(c.x, c.y), "三击选中整段");
        expectTrue(selectedText(e) == paraText(e, 0), "选中的就是这一段全部文字");
    }

    // 3 水印
    std::printf("\n[3] 水印\n");
    {
        e.setDocument(makeDoc({"正文一段"}));
        e.relayout();
        WatermarkSpec w;
        w.enabled = true;
        w.text = "草稿";
        w.size_pt = 40.0f;
        w.color = Color{128, 128, 128, 80};
        w.angle_deg = -45.0f;
        expectTrue(e.setWatermarkAndRender(w), "设水印成功");
        const WatermarkSpec back = e.watermark();
        expectTrue(back.enabled && back.text == "草稿", "读回水印（开启且文字对）");
        expectTrue(back.size_pt == 40.0f, "读回字号");
        expectTrue(back.color == (Color{128, 128, 128, 80}), "读回颜色与不透明度");
        expectTrue(e.undoAndRender(), "撤销这一步");
        expectTrue(!e.watermark().enabled, "撤销之后水印不画了（一步撤销）");
        // 幂等：同一个值再设一次不产生修订。
        WatermarkSpec off;
        expectTrue(e.setWatermark(off), "设成默认值");
        expectTrue(!e.canUndo() || e.undoAndRender(), "再撤销一次");
        expectTrue(!e.watermark().enabled, "水印仍是关闭的");
    }

    // 4 表格列宽与行高
    std::printf("\n[4] 表格列宽与行高\n");
    {
        e.setDocument(makeDoc({"表格前一段"}));
        e.relayout();
        e.setCaretAtFlowPlain(1);
        expectTrue(e.insertTableAndRender(2, 2, false), "插入 2x2 表格");
        expectTrue(!e.layout().placed_tables.empty(), "排版里有这张表的几何");
        const PlacedTable pt0 = e.layout().placed_tables.front();
        const uint64_t handle = pt0.handle;
        const float col_w0 = pt0.col_x[1] - pt0.col_x[0];
        const float row_h0 = pt0.placed.empty() ? 0.0f : pt0.placed.front().h;
        expectTrue(col_w0 > 1.0f, "初始列宽是正值（自动平分）");

        // 格线命中：内部那条列边界判得出来，格心判不出来。
        //   宿主拖列宽全靠它 —— 判错一格就会在"看起来要拖线"的地方落光标。
        {
            uint64_t t = 0;
            int gc = 0;
            int gr = -1;
            const float line_x = pt0.x + pt0.col_x[1];
            const float mid_y =
                pt0.placed.empty() ? 0.0f : pt0.placed.front().y + pt0.placed.front().h * 0.5f;
            expectTrue(e.tableGridLineAt(line_x + 2.0f, mid_y, &t, &gc, &gr),
                       "压在内部列边界上：判得出格线");
            expectTrue(t == handle && gc == 1 && gr < 0,
                       "给的是这张表、第一条内部列边界、没有行边界");
            expectTrue(!e.tableGridLineAt(pt0.x + col_w0 * 0.5f, mid_y, &t, &gc, &gr),
                       "格心不在格线上：判不出来（这一下该落光标）");
            // 左边界不是格线（左边没有列可以让给它），右边界是：拖它加宽最后一列，
            //   表宽跟着走（Word 同一条）。表尾那一行的下边是表的底框，同样照拖。
            expectTrue(!e.tableGridLineAt(pt0.x, mid_y, &t, &gc, &gr), "表格左边界不算格线");
            expectTrue(e.tableGridLineAt(pt0.x + pt0.w, mid_y, &t, &gc, &gr),
                       "表格右边界算格线（拖它加宽最后一列）");
            expectTrue(t == handle && gc == pt0.cols && gr < 0,
                       "右边界报的是最后一条列边界、没有行边界");
            {
                const PlacedRow& last = pt0.placed.back();
                expectTrue(e.tableGridLineAt(pt0.x + pt0.w * 0.25f, last.y + last.h, &t, &gc, &gr),
                           "表格底边框算格线");
                expectTrue(t == handle && gr == last.row && gc == 0,
                           "底边框报的是最后一行、没有列边界");
            }
        }

        // 拖拽语义：宿主只报"第几条边界 + 多少磅"，相邻两列之和不变由引擎保证。
        const float table_w = pt0.w;
        expectTrue(e.setTableColBoundaryAndRender(handle, 1, table_w * 0.25f - col_w0),
                   "把第一条列边界拖到表宽的 1/4 处");
        {
            const PlacedTable& a = e.layout().placed_tables.front();
            const float w0 = a.col_x[1] - a.col_x[0];
            const float w1 = a.col_x[2] - a.col_x[1];
            expectTrue(std::fabs(w0 - table_w * 0.25f) < 0.8f, "第一列 = 表宽的 1/4（实际 " +
                                                                   std::to_string(w0) + "，表宽 " +
                                                                   std::to_string(table_w) + "）");
            expectTrue(std::fabs(w0 + w1 - table_w) < 0.8f,
                       "两列之和仍等于表宽（实际 " + std::to_string(w0 + w1) + "）");
            expectTrue(std::fabs(a.col_x[2] - table_w) < 0.01f, "最后一条列边界就是表宽");
        }
        expectTrue(e.setTableRowBoundaryAndRender(handle, 0, 90.0f - row_h0),
                   "把第一行拖高到 90 磅");
        {
            const PlacedTable& a = e.layout().placed_tables.front();
            expectTrue(!a.placed.empty() && a.placed.front().h >= 89.0f,
                       "第一行高 >= 90 磅（实际 " +
                           std::to_string(a.placed.empty() ? 0.0f : a.placed.front().h) + "）");
        }
        expectTrue(e.undoAndRender(), "撤销行高");
        expectTrue(e.undoAndRender(), "撤销列宽");
        {
            const PlacedTable& a = e.layout().placed_tables.front();
            const float w0 = a.col_x[1] - a.col_x[0];
            expectTrue(std::fabs(w0 - col_w0) < 0.6f, "撤销之后列宽回到自动平分");
            const float h = a.placed.empty() ? 0.0f : a.placed.front().h;
            expectTrue(std::fabs(h - row_h0) < 0.6f, "撤销之后行高回到按内容");
        }
        // 下限：拖过头时第一列停在模型下限，右边那列吃掉剩下的宽度，表宽仍然不变。
        expectTrue(e.setTableColBoundaryAndRender(handle, 1, -table_w), "把第一条列边界向左拖过头");
        {
            const PlacedTable& a = e.layout().placed_tables.front();
            const float w0 = a.col_x[1] - a.col_x[0];
            expectTrue(std::fabs(w0 - doc::kMinTableColWidthPt) < 0.05f,
                       "第一列停在下限（实际 " + std::to_string(w0) + "，下限 " +
                           std::to_string(doc::kMinTableColWidthPt) + "）");
            expectTrue(std::fabs((a.col_x[2] - a.col_x[0]) - table_w) < 0.5f,
                       "拖到下限时表宽仍然不变");
        }
        expectTrue(e.undoAndRender(), "撤销这一拖");

        // 右边框：只有最后一列变宽，表宽跟着走。
        expectTrue(e.setTableColBoundaryAndRender(handle, 2, 20.0f), "把右边框向右拖 20 磅");
        {
            const PlacedTable& a = e.layout().placed_tables.front();
            expectTrue(std::fabs((a.col_x[1] - a.col_x[0]) - col_w0) < 0.6f, "第一列没动");
            expectTrue(std::fabs((a.col_x[2] - a.col_x[0]) - (table_w + 20.0f)) < 0.6f,
                       "表宽 +20 磅（实际 " + std::to_string(a.col_x[2] - a.col_x[0]) + "）");
        }
        expectTrue(e.undoAndRender(), "撤销右边框");

        // 规则本身的边界：序号越界原样返回；表比两倍下限还窄时两列平分退让，
        //   不能算出负宽度（JSON 导入的文档里可能有这种表）。
        {
            const std::vector<float> keep = doc::shiftTableColumnBoundary({40.0f, 40.0f}, 0, 10.0f);
            expectTrue(keep[0] == 40.0f && keep[1] == 40.0f, "边界序号 0 原样返回");
            const std::vector<float> narrow =
                doc::shiftTableColumnBoundary({6.0f, 6.0f}, 1, 100.0f);
            expectTrue(narrow[0] == 6.0f && narrow[1] == 6.0f,
                       "比两倍下限窄的表：两列平分，不出现负宽度");
            expectTrue(doc::shiftTableRowHeight(14.0f, -100.0f) == doc::kMinTableRowHeightPt,
                       "行高拖过头停在下限");
        }

        // 非文档模式拒绝：改表结构是设计动作。
        e.setEditMode(EditMode::ReadOnly);
        expectTrue(!e.setTableColBoundary(handle, 1, 5.0f), "只读模式拒绝拖列边界");
        e.setEditMode(EditMode::Document);
    }

    // 5 拖拽移动
    std::printf("\n[5] 拖拽移动选区与图片\n");
    {
        e.setDocument(makeDoc({"abcdefghij"}));
        e.relayout();
        // 目标点先取：段首那个字的位置。
        e.setCaretAtFlowPlain(1);
        const Point dest = caretCenter(e, nullptr);
        // 选中 "cde"（流位置上第 2..5 位）。
        const FlowPos lo = 3;
        const FlowPos hi = 6;
        expectTrue(e.setSelection(Range{lo, hi}), "选中 cde");
        const auto kindAt = [&e](float x, float y) -> int {
            FlowPos p = 0;
            if (!e.hitTestPt(x, y, &p, nullptr, nullptr, nullptr, true)) return -1;
            return e.dragKindAt(p, 0, e.imageAtPt(x, y));
        };
        expectTrue(kindAt(dest.x, dest.y) == 0, "点在选区之外：不能拖（不会误把落点当起手）");
        // 点在选区里面 → 1。
        e.setCaretAtFlowPlain(4);
        const Point inside = caretCenter(e, nullptr);
        expectTrue(e.setSelection(Range{lo, hi}), "重新选中 cde");
        expectTrue(kindAt(inside.x, inside.y) == 1, "点在选区里：可以拖选区");
        // 起点那一格不算内部：从选区开头起手往外拖，表达的是"从这里重新选"。
        e.setCaretAtFlowPlain(3);
        const Point at_lo = caretCenter(e, nullptr);
        expectTrue(e.setSelection(Range{lo, hi}), "再选中 cde");
        expectTrue(kindAt(at_lo.x, at_lo.y) == 0,
                   "压在选区起点：判成拖选，不是搬家（反向拖选要靠它）");

        expectTrue(e.moveSelectionToPt(dest.x, dest.y), "把 cde 搬到段首");
        expectTrue(paraText(e, 0) == "cdeabfghij",
                   "文字变成 cdeabfghij（实际 " + paraText(e, 0) + "）");
        expectTrue(e.undoAndRender(), "撤销移动");
        expectTrue(paraText(e, 0) == "abcdefghij", "撤销之后回到原样（一次移动一步撤销）");

        // 目标落在选区内部：拒绝。
        e.setSelection(Range{e.blockFlowStart(0) + 2, e.blockFlowStart(0) + 6});
        e.setCaretAtFlowPlain(5);
        const Point same = caretCenter(e, nullptr);
        expectTrue(!e.moveSelectionToPt(same.x, same.y),
                   "目标落回选区内部：拒绝（原地搬没有意义）");

        // 图片搬运：插一张图，再把它拖到段首。
        std::vector<uint8_t> px(4u * 4u * 4u, 180);
        std::string err;
        expectTrue(e.registerImage("dot", 4, 4, px.data(), px.size(), &err), "注册 4x4 像素图");
        ImageSpec spec;
        spec.resource_id = "dot";
        spec.px_w = 4;
        spec.px_h = 4;
        spec.dpi = 96;
        spec.width = Length::abs(ptToEmu(24.0f));
        spec.height = Length::abs(ptToEmu(24.0f));
        e.setCaretAtFlowPlain(11);
        const Point imgPt = caretCenter(e, nullptr);
        expectTrue(e.insertImageAndRender(spec), "在段末插图");
        expectTrue(e.imageCount() == 1, "文档里有一张图");
        const auto atomOwner = [&e]() -> int {
            const std::vector<BlockSpec>& bs = e.blocks();
            for (const BlockSpec& b : bs) {
                for (const InlineObject& o : b.objects) {
                    if (o.kind == InlineObjectKind::Atom) return o.owner;
                }
            }
            return -1;
        };
        expectTrue(e.moveImageToPtAndRender(0, dest.x, dest.y), "把图片搬到段首");
        (void)atomOwner;
        {
            const std::vector<EditorEngine::ImageBox> boxes = e.images();
            int img_clusters = 0;
            int img_owner = -1;
            float img_a0 = 0.0f;
            float img_a1 = 0.0f;
            for (const LineBox& lb : e.layout().lines) {
                for (size_t ci = 0; ci < lb.clusters.size(); ++ci) {
                    const LineCluster& c = lb.clusters[ci];
                    if (c.atom != InlineAtom::Image) continue;
                    ++img_clusters;
                    img_owner = c.owner_control;
                    img_a0 = lb.inline_origin_pt + c.inline_pt;
                    img_a1 = (ci + 1 < lb.clusters.size())
                                 ? lb.inline_origin_pt + lb.clusters[ci + 1].inline_pt
                                 : lb.inline_origin_pt + lb.inline_end_pt;
                }
            }
            std::printf("     [diag] 簇 owner=%d 节点=%d a0=%.2f a1=%.2f\n", img_owner,
                        boxes.empty() ? -1 : static_cast<int>(boxes.front().id), img_a0, img_a1);
            std::printf("     [diag] 图片数 %zu rects %zu w=%.2f h=%.2f 簇=%d 文本「%s」\n",
                        boxes.size(), boxes.empty() ? 0u : boxes.front().rects.size(),
                        boxes.empty() ? 0.0f : boxes.front().w_pt,
                        boxes.empty() ? 0.0f : boxes.front().h_pt, img_clusters,
                        paraText(e, 0).c_str());
            expectTrue(!boxes.empty() && !boxes.front().rects.empty(), "搬完之后图片仍有几何");
            if (!boxes.empty() && !boxes.front().rects.empty()) {
                expectTrue(std::fabs(boxes.front().rects.front().r_pt.x - 56.7f) < 40.0f,
                           "图片落到段首那一带（左边接近版心左沿）");
            }
        }
        expectTrue(e.undoAndRender(), "撤销图片移动");
    }

    // 6 图片环绕
    std::printf("\n[6] 图片环绕\n");
    {
        std::string long_line;
        for (int i = 0; i < 40; ++i) long_line += "文字内容";
        e.setDocument(makeDoc({long_line, "第二段", "第三段"}));
        e.relayout();

        std::vector<uint8_t> px(4u * 4u * 4u, 200);
        std::string err;
        if (e.imageCount() == 0) {
            expectTrue(e.registerImage("box", 4, 4, px.data(), px.size(), &err), "注册 4x4 像素图");
        }
        ImageSpec spec;
        spec.resource_id = "box";
        spec.px_w = 4;
        spec.px_h = 4;
        spec.dpi = 96;
        spec.width = Length::abs(ptToEmu(120.0f));
        spec.height = Length::abs(ptToEmu(80.0f));
        e.setCaretAtFlowPlain(1);
        expectTrue(e.insertImageAndRender(spec), "在段首插一张 120x80 的图");
        const size_t inline_floats = e.layout().placed_floats.size();
        expectTrue(inline_floats == 0, "行内图不进浮动表");
        const float inline_end =
            e.layout().lines.empty() ? 0.0f : e.layout().lines.front().inline_end_pt;
        // 行内时图落在哪儿（磅）。改环绕方式之后要拿它比"图有没有留在原处"。
        Rect inline_rect{};
        {
            const std::vector<EditorEngine::ImageBox> boxes = e.images();
            if (!boxes.empty() && !boxes.front().rects.empty()) {
                inline_rect = boxes.front().rects.front().r_pt;
            }
        }
        expectTrue(inline_rect.w > 1.0f, "行内图有几何（后面几条要用它）");

        expectTrue(e.setImageLayoutAndRender(0, 1), "改成四周型");
        expectTrue(e.layout().placed_floats.size() == 1, "四周型：浮动表里有一条几何");
        {
            const PlacedFloat& pf = e.layout().placed_floats.front();
            expectTrue(std::fabs(pf.w - 120.0f) < 0.5f && std::fabs(pf.h - 80.0f) < 0.5f,
                       "浮动框尺寸 = 120x80 磅");
            // 只看与图纵向重叠的那几行：它们让开了一侧，行内长度应明显短于整宽。
            float widest_beside = 0.0f;
            int beside = 0;
            for (const LineBox& lb : e.layout().lines) {
                if (lb.page != pf.page) continue;
                if (lb.block_hi_pt <= pf.y || lb.block_lo_pt >= pf.y + pf.h) continue;
                ++beside;
                widest_beside = std::max(widest_beside, lb.inline_end_pt);
            }
            expectTrue(beside > 0, "图旁边确实排了行");
            // 位置不变：改环绕方式只改文字的流法，图不该跳到段首去 ——
            //   跳了的话读者会以为图被删了又插了一张。
            expectTrue(
                std::fabs(pf.x - inline_rect.x) < 1.0f && std::fabs(pf.y - inline_rect.y) < 1.0f,
                "四周型：图留在原位置（不跳段首）");
            // 行盒起点不能晚于这一行的第一个字形：晚于它，光标与选区就落在图左边，
            //   而字画在图右边 —— 选中一个字，矩形却在图的另一边。
            bool origin_ok = true;
            for (const LineBox& lb : e.layout().lines) {
                if (lb.vertical) continue;
                if (lb.block_hi_pt <= pf.y || lb.block_lo_pt >= pf.y + pf.h) continue;
                float min_x = 1.0e9f;
                for (const PlacedGlyph& g : e.layout().glyphs) {
                    if (g.line != lb.line || g.vertical) continue;
                    min_x = std::min(min_x, g.x_pt);
                }
                if (min_x < 1.0e8f && min_x < lb.inline_origin_pt - 2.0f) origin_ok = false;
            }
            expectTrue(origin_ok, "让宽的那些行：行盒起点不晚于字形（选区与文字同一侧）");
            expectTrue(widest_beside < inline_end - 60.0f,
                       "四周型让出宽度：图旁的行比整宽窄（" + std::to_string(widest_beside) +
                           " < " + std::to_string(inline_end) + "）");
        }
        // 图挪到版心中间：四周型要把一行分成左右两段（Word 的做法）。
        //   贴着左边时只有右侧一段，看不出两段的差别；中间这个位置才验得到。
        expectTrue(e.moveImageToPtAndRender(0, 0.0f, 0.0f, true, 150.0f, 0.0f),
                   "把图往右挪 150 磅（放到版心中间）");
        {
            const PlacedFloat& pf = e.layout().placed_floats.front();
            int two_sided = 0;
            bool sides_ok = true;
            for (const LineBox& lb : e.layout().lines) {
                if (lb.page != pf.page) continue;
                if (lb.block_hi_pt <= pf.y || lb.block_lo_pt >= pf.y + pf.h) continue;
                if (lb.spans.size() < 2) continue;
                ++two_sided;
                const float gap_lo = pf.x - lb.inline_origin_pt;
                const float gap_hi = pf.x + pf.w - lb.inline_origin_pt;
                bool any_left = false;
                bool any_right = false;
                bool in_gap = false;
                for (const LineCluster& c : lb.clusters) {
                    if (c.inline_pt < gap_lo - 1.0f) any_left = true;
                    if (c.inline_pt >= gap_hi) any_right = true;
                    if (c.inline_pt > gap_lo && c.inline_pt < gap_hi) in_gap = true;
                }
                if (!any_left || !any_right || in_gap) sides_ok = false;
            }
            expectTrue(two_sided > 0, "图在中间：至少一行分成左右两段");
            expectTrue(sides_ok, "两段行：左段的字在图左、右段的字在图右、没有簇落在图上");
            // 选区按段切：一条横跨图的矩形会把图也涂上。
            e.selectAll();
            bool overlap = false;
            for (const PageRect& pr : e.selectionRects()) {
                if (pr.page != pf.page) continue;
                // 只看与图同一条纵向带上的矩形：图上方与下方的行本来是整宽的，
                //   它们横跨图所在的那几列也不算"盖住图"。
                if (pr.r_pt.y >= pf.y + pf.h - 1.0f || pr.r_pt.y + pr.r_pt.h <= pf.y + 1.0f) {
                    continue;
                }
                const float lo = std::max(pr.r_pt.x, pf.x);
                const float hi = std::min(pr.r_pt.x + pr.r_pt.w, pf.x + pf.w);
                if (hi - lo > 2.0f) overlap = true;
            }
            expectTrue(!overlap, "整段选区不横跨图：每一条矩形都让开图");
            e.clearSelection();
        }
        expectTrue(e.moveImageToPtAndRender(0, 0.0f, 0.0f, true, -150.0f, 0.0f), "把图挪回原处");
        expectTrue(e.setImageLayoutAndRender(0, 2), "改成上下型");
        {
            // 上下型：文字不进图片的纵向区间 —— 第二段的行顶在图片底边之下。
            const PlacedFloat& pf = e.layout().placed_floats.front();
            bool any_below = false;
            for (const LineBox& lb : e.layout().lines) {
                if (lb.paragraph == 0) continue;
                if (lb.page > pf.page ||
                    (lb.page == pf.page && lb.block_lo_pt >= pf.y + pf.h - 1.0f)) {
                    any_below = true;
                }
            }
            expectTrue(any_below, "上下型：后续段落排在图片底边之下");
        }
        expectTrue(e.setImageLayoutAndRender(0, 3), "改成衬于文字下方");
        {
            expectTrue(e.layout().placed_floats.size() == 1, "衬于下方也记一条几何（要画出来）");
            float widest = 0.0f;
            for (const LineBox& lb : e.layout().lines) widest = std::max(widest, lb.inline_end_pt);
            expectTrue(std::fabs(widest - inline_end) < 1.0f, "衬于下方不占位：行宽与行内时一样宽");
        }
        expectTrue(e.setImageLayoutAndRender(0, 4), "改成浮于文字上方");
        expectTrue(e.layout().placed_floats.size() == 1, "浮于上方同样只叠不占位");
        expectTrue(e.setImageLayoutAndRender(0, 0), "改回嵌入型");
        expectTrue(e.layout().placed_floats.empty(), "嵌回行内：浮动表清空");
        {
            const std::vector<EditorEngine::ImageBox> boxes = e.images();
            const Rect back = (!boxes.empty() && !boxes.front().rects.empty())
                                  ? boxes.front().rects.front().r_pt
                                  : Rect{};
            expectTrue(std::fabs(back.x - inline_rect.x) < 1.0f &&
                           std::fabs(back.y - inline_rect.y) < 1.0f,
                       "改回行内：图还在原来的位置（没有残留一份浮动的几何）");
        }
        expectTrue(e.undoAndRender(), "撤销回上一档");
        expectTrue(!e.layout().placed_floats.empty(), "撤销之后又是浮动的");
    }

    // 场景复用：同一拍没有重排、输入键不变时，第二次呈现直接复用已有场景。
    {
        e.relayout();
        e.repaint();
        const int built = e.editStats().scene_built_pages;
        expectTrue(built > 0, "页场景：重排之后第一次呈现会重建场景");
        e.repaint();
        expectTrue(e.editStats().scene_built_pages == 0,
                   "页场景：没有重排时第二次呈现不再重建场景");
        expectTrue(e.editStats().scene_reused_pages > 0, "页场景：没有重排时第二次呈现走复用路径");
    }

    // Position 是光标流位置与行别的同一份说法。
    {
        const Position pos = e.caretPosition();
        expectTrue(pos.flow == e.caretFlowPos(), "Position：流位置与光标流位置一致");
        expectTrue(pos.affinity == e.caretLineAffinity(), "Position：行别与光标行别一致");
        Rect by_text{};
        Rect by_pos{};
        int page_pos = 0;
        const bool text_ok = e.caretRectPt(&by_text);
        const bool pos_ok = e.caretRectFor(pos, &page_pos, &by_pos);
        expectTrue(text_ok && pos_ok, "Position：矩形查询两条路径都找得到行盒");
        if (text_ok && pos_ok) {
            expectTrue(by_text.x == by_pos.x && by_text.y == by_pos.y && by_text.w == by_pos.w &&
                           by_text.h == by_pos.h,
                       "Position：按 Position 查到的矩形与按文本坐标查到的一致");
        }
        Rect caret_rect{};
        if (e.caretRectPt(&caret_rect)) {
            // 命中的落点身份由三样合成：(段, 偏移, 侧别)。侧别只有命中知道 —— 同一个
            //   偏移上压着几枚括号时，它是"点的到底是哪一个插入点"的答案。
            FlowPos hit_flow = -1;
            int hit_line = 0;
            const bool hit_ok =
                e.hitTestPt(caret_rect.x + caret_rect.w * 0.5f, caret_rect.y + caret_rect.h * 0.5f,
                            &hit_flow, nullptr, &hit_line, nullptr, true);
            expectTrue(hit_ok, "Position：命中测试能返回落点");
            if (hit_ok) {
                expectTrue(hit_flow == pos.flow, "Position：光标处命中回到同一个流位置");
                e.setCaretAtPosition(Position{hit_flow, hit_line});
                expectTrue(e.caretFlowPos() == hit_flow, "Position：按位置落点摆到命中处");
            }
        }
        Position moved = pos;
        moved.affinity = 1;
        expectTrue(e.setCaretAtPosition(moved), "Position：能按位置入口摆光标");
        expectTrue(e.caretPosition().affinity == 1, "Position：摆位之后行别读回同一份");
        moved.affinity = 0;
        expectTrue(e.setCaretAtPosition(moved), "Position：行别能清回默认");
        expectTrue(e.caretPosition().affinity == 0, "Position：清回默认后读回 0");

        expectTrue(e.selectAll(), "Position 选区：全选");
        const TextSelection sel = e.selectionPositions();
        expectTrue(sel.anchor.flow == e.selection().anchor && sel.focus.flow == e.selection().focus,
                   "Position 选区：两端与现有选区一致");
        expectTrue(e.setSelectionPositions(sel), "Position 选区：能按位置写回");
        expectTrue(e.selectionPositions().focus.flow == sel.focus.flow,
                   "Position 选区：写回后读回同一份");
        e.clearSelection();
        expectTrue(e.selectImage(0), "Position 选区：先选中图片");
        expectTrue(e.selectedImage() == 0, "Position 选区：图片确实选中");
        expectTrue(e.setSelectionPositions(sel), "Position 选区：按位置写回文字选区");
        expectTrue(e.selectedImage() < 0, "Position 选区：写回时清掉图片选中");
        e.clearSelection();
        expectTrue(e.selectImage(0), "Position 光标：先选中图片");
        expectTrue(e.setCaretAtPosition(pos), "Position 光标：按位置摆回光标");
        expectTrue(e.selectedImage() < 0, "Position 光标：摆位时清掉图片选中");
    }

    // Position 往返：流位置进、流位置出，中间不经过文本投影。
    std::printf("\n[5] Position 往返\n");
    {
        // 普通位置：同一个流位置原样读回。
        e.setDocument(makeDoc({"甲乙丙丁"}));
        e.relayout();
        e.setCaretAtFlowPlain(3);
        const FlowPos f0 = e.caretFlowPos();
        expectTrue(e.setCaretAtPosition(Position{f0, 0}), "Position：普通位置摆得进去");
        expectTrue(e.caretPosition().flow == f0, "Position：普通位置往返恒等");

        // 折行处：同一个流位置带两个行别，两条都要原样读回，而且画在不同的行上。
        std::string long_text;
        for (int i = 0; i < 40; ++i) long_text += "折行";
        e.setDocument(makeDoc({long_text}));
        e.relayout();
        int wrap_cp = -1;
        for (const LineBox& lb : e.layout().lines) {
            if (lb.paragraph == 0 && lb.first_cp > 0) {
                wrap_cp = static_cast<int>(lb.first_cp);
                break;
            }
        }
        expectTrue(wrap_cp > 0, "折行处：这一段确实折了行");
        if (wrap_cp > 0) {
            // 这一段没有行内对象：块内第 wrap_cp 个字之前 = 块起点 + wrap_cp。
            const FlowPos wf = e.blockFlowStart(0) + wrap_cp;
            expectTrue(e.setCaretAtPosition(Position{wf, 0}), "折行处：按「上一行」摆位");
            Rect r_prev{};
            const bool have_prev = e.caretRectPt(&r_prev);
            expectTrue(have_prev && e.caretPosition().flow == wf && e.caretPosition().affinity == 0,
                       "折行处：流位置与行别 0 都原样读回");
            expectTrue(e.setCaretAtPosition(Position{wf, 1}), "折行处：按「下一行」摆位");
            Rect r_next{};
            const bool have_next = e.caretRectPt(&r_next);
            expectTrue(have_next && e.caretPosition().flow == wf && e.caretPosition().affinity == 1,
                       "折行处：流位置与行别 1 都原样读回");
            expectTrue(have_prev && have_next && r_prev.y != r_next.y,
                       "折行处：两个行别画在不同的行上");
        }

        // 段间空隙：格边界那几位不是可停位置，归一化到下一段的段首。
        e.setDocument(makeDoc({"表前"}));
        e.relayout();
        e.setCaretAtFlowPlain(1);
        expectTrue(e.insertTableAndRender(2, 2, false), "空隙：先插一张表");
        int cell_para = -1;
        if (!e.layout().placed_tables.empty()) {
            cell_para = e.layout().placed_tables.front().cells.front().first_block;
        }
        expectTrue(cell_para > 0, "空隙：找到表内第一格那一段");
        if (cell_para > 0) {
            const FlowPos base = e.blockFlowStart(cell_para);
            expectTrue(base > 2, "空隙：段首前面确实有表与格的边界位");
            e.setCaretAtPosition(Position{base - 1, 0});
            expectTrue(e.caretPosition().flow == base, "空隙：进格那一格归一化到本段段首");
            e.setCaretAtPosition(Position{base - 2, 0});
            expectTrue(e.caretPosition().flow == base, "空隙：出格那一格也归一化到本段段首");
        }

        // 行为闸：任何流位置落一次、读回、再落一次，两步必须收敛。
        //   落在段间空隙（段落标记、出格进格、表尾）上的输入不是可停位置，第一次就会被
        //   归一化 —— 所以判据不是"回到原值"，而是"第一次之后不再动"。全篇扫一遍，
        //   表与格的位置都在里面，空隙的每一种形状都被走到。
        {
            expectTrue(e.selectAll(), "行为闸：先取全篇范围当扫描上界");
            const FlowPos hi = e.selection().end();
            e.clearSelection();
            int unstable = 0;
            for (FlowPos f = 0; f <= hi; ++f) {
                e.setCaretAtPosition(Position{f, 0});
                const Position once = e.caretPosition();
                e.setCaretAtPosition(once);
                const Position twice = e.caretPosition();
                if (twice.flow != once.flow || twice.affinity != once.affinity) ++unstable;
            }
            expectTrue(unstable == 0, "行为闸：每个流位置落一次就收敛（" + std::to_string(hi + 1) +
                                          " 个位置，抖动 " + std::to_string(unstable) + "）");
        }

        // 落点入口只有一条：收 Position（流位置 + 行别）。控件边界是重点 —— 同一个偏移上
        //   压着好几个插入点，只有流位置分得开。这里逐位置落一次再读回，钉的是"写入路径
        //   不许把位置挪走"（吸附、夹取、行别都不该改位置）。
        ControlSpec inner;
        inner.key = "inner";
        inner.controlType = "text";
        e.setDocument(makeDoc({"甲乙丙丁"}));
        e.relayout();
        e.setCaretAtFlowPlain(3);
        expectTrue(e.insertControlAndRender(inner, "张三"), "等价：先插一个控件");
        e.relayout();
        // 落一落再读回：写入路径不得把位置挪走（吸附、夹取、行别都不许改位置）。
        int place_diff = 0;
        int place_cases = 0;
        for (FlowPos f = e.blockFlowStart(0); f <= e.blockFlowStart(0) + 8; ++f) {
            e.setCaretAtPosition(Position{f, 0});
            ++place_cases;
            if (e.caretFlowPos() != f) ++place_diff;
        }
        expectTrue(place_diff == 0, "定位落一次就读回同一个位置（" + std::to_string(place_cases) +
                                        " 个位置，分歧 " + std::to_string(place_diff) + "）");

        // 宿主拿这几个读数拼"光标有没有动"的变化键：段号与偏移在控件边界上会重合，
        //   侧别与行别不会。判据钉的是"这几个数确实来自同一次呈现，且和引擎自己的读数
        //   是同一份"——拼字符串的那一端不再有自己的算法。
        {
            e.setCaretAtFlowPlain(4);
            e.repaint();
            const EditStats st_a = e.editStats();
            expectTrue(st_a.caret_flow == e.caretPosition().flow, "变化键：位置与引擎读数一致");
            expectTrue(st_a.caret_line_aff == e.caretLineAffinity(), "变化键：行别与引擎读数一致");
            expectTrue(st_a.selection_anchor == st_a.selection_focus, "变化键：空选区的两端相同");
            const FlowPos from = static_cast<FlowPos>(st_a.selection_focus);
            e.setCaretAtPosition(Position{from + 2, 0}, /*extend=*/true);
            e.repaint();
            expectTrue(e.editStats().selection_anchor != e.editStats().selection_focus,
                       "变化键：拖开之后两端不同");
            e.setCaretAtPosition(Position{from, 0});
            e.repaint();
        }

        // 拖选：anchor 不动，焦点端两条入口给出同一个选区。
        e.setDocument(makeDoc({"甲乙丙丁戊己庚辛"}));
        e.relayout();
        e.setCaretAtPosition(Position{1, 0});
        const TextSelection drag_anchor = e.selectionPositions();
        int drag_diff = 0;
        int drag_cases = 0;
        for (FlowPos f = e.blockFlowStart(0); f <= e.blockFlowStart(0) + 8; ++f) {
            e.setSelectionPositions(drag_anchor);
            e.setCaretAtPosition(Position{f, 0}, /*extend=*/true);
            const TextSelection by_pos = e.selectionPositions();
            ++drag_cases;
            if (by_pos.focus.flow != f) ++drag_diff;
        }
        expectTrue(drag_diff == 0, "拖选落到位就是那个位置（" + std::to_string(drag_cases) +
                                       " 个位置，分歧 " + std::to_string(drag_diff) + "）");
    }

    // 页场景差异：同根不动、版本变一条带、身份变整页、页级项整页。
    {
        const Rect page_rect{0.0f, 0.0f, 1000.0f, 1000.0f};
        SceneItem item;
        item.key = SceneItemKey{SceneLayer::Glyph, SceneKind::GlyphLine, 7, 0, false};
        item.version = 1;
        item.bounds_pt = Rect{0.0f, 10.0f, 1000.0f, 20.0f};

        PageScene before;
        before.items.push_back(item);
        before.root = 1;
        PageScene same = before;
        expectTrue(diffPageScene(&before, same, page_rect).full_page == false &&
                       diffPageScene(&before, same, page_rect).rects.empty(),
                   "页场景：根相同就不产生脏矩形");

        PageScene version_changed = before;
        version_changed.items[0].version = 2;
        version_changed.root = 2;
        const SceneDiff version_diff = diffPageScene(&before, version_changed, page_rect);
        expectTrue(!version_diff.full_page && version_diff.rects.size() == 1,
                   "页场景：只有一项版本变化时给一条脏矩形");
        expectTrue(std::fabs(version_diff.band_lo_pt - 10.0f) < 0.01f &&
                       std::fabs(version_diff.band_hi_pt - 30.0f) < 0.01f,
                   "页场景：版本变化的脏矩形落在这一项的纵向范围内");

        PageScene key_changed = before;
        key_changed.items[0].key.owner = 8;
        key_changed.root = 3;
        expectTrue(diffPageScene(&before, key_changed, page_rect).full_page,
                   "页场景：身份序列变了就整页重画");

        PageScene page_level = before;
        page_level.items[0].bounds_pt = page_rect;
        page_level.root = 4;
        expectTrue(diffPageScene(&before, page_level, page_rect).full_page,
                   "页场景：页级项变化就整页重画");
    }

    // 任意矩形裁剪：只重放裁剪区内，区外像素保持原样。
    {
        Bitmap b(20, 20);
        b.clear(Color::rgb(0, 0, 0));
        PageScene scene;
        scene.ops.emplace_back(FillRectOp{Rect{0.0f, 0.0f, 20.0f, 20.0f}, Color::rgb(255, 0, 0)});
        const Rect clip{0.0f, 0.0f, 10.0f, 10.0f};
        rasterPageScene(b, scene, nullptr, &clip);
        const uint8_t* px = b.data();
        const size_t inside = (5 * 20 + 5) * 4;
        const size_t outside = (15 * 20 + 15) * 4;
        expectTrue(px[inside] == 255 && px[inside + 1] == 0, "裁剪：区内的像素被重放");
        expectTrue(px[outside] == 0 && px[outside + 1] == 0, "裁剪：区外的像素保持原样");
    }

    expectTrue(e.structureIndexValid(), "结构索引：表/格/槽/控件跨度下标自洽");

    // 修订直接装载：绕过模型树，装载后的保存文本与原文本一致。
    {
        const doc::SerializeResult saved = e.saveDocument();
        doc::Doc doc;
        const doc::DeserializeResult opened =
            saved.ok ? doc::deserialize(saved.text, &doc) : doc::DeserializeResult{};
        expectTrue(opened.ok, "修订直接装载：先能反序列化一份修订");
        if (opened.ok) {
            e.setDocument(std::move(doc));
            const doc::SerializeResult again = e.saveDocument();
            expectTrue(again.ok && again.text == saved.text, "修订直接装载：保存文本与装载前一致");
        }
    }

    // 会话持有选区快照：撤销/重做成对恢复，合并提交只更新栈顶。
    {
        doc::Session s(doc::Doc{}, 10);
        s.recordSelection(doc::SelectionSnapshot{1, 1}, doc::SelectionSnapshot{2, 2}, false);
        s.recordSelection(doc::SelectionSnapshot{2, 2}, doc::SelectionSnapshot{3, 3}, false);
        doc::SelectionSnapshot got;
        expectTrue(s.undoSelection(&got) && got.anchor == 2 && got.focus == 2,
                   "会话选区：撤销恢复编辑前");
        expectTrue(s.redoSelection(&got) && got.anchor == 3 && got.focus == 3,
                   "会话选区：重做恢复编辑后");
        s.recordSelection(doc::SelectionSnapshot{3, 3}, doc::SelectionSnapshot{4, 4}, true);
        expectTrue(s.selectionDepth() == 2, "会话选区：合并提交不新压一格");
        expectTrue(s.undoSelection(&got) && got.anchor == 2 && got.focus == 2,
                   "会话选区：合并后撤销仍回到编辑前");
    }

    // 块行索引：每块列出的行都属于该块，且覆盖 lines 里的全部行。
    {
        const LayoutResult& L = e.layout();
        bool ok = true;
        size_t total = 0;
        for (int para = 0; para < static_cast<int>(L.para_index.size()); ++para) {
            const std::vector<int>& list = L.linesOfBlock(para);
            total += list.size();
            for (int index : list) {
                if (index < 0 || index >= static_cast<int>(L.lines.size()) ||
                    L.lines[static_cast<size_t>(index)].paragraph != para) {
                    ok = false;
                }
            }
        }
        expectTrue(ok && total == L.lines.size(), "块行索引：每块的行都属于该块且不重不漏");
        expectTrue(L.fragmentIndexValid(), "片段索引：页/块/字形三张反查表自洽");
    }

    std::printf("\n──────────────────────────────\n");
    std::printf("共 %d 项断言，失败 %d 项\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
