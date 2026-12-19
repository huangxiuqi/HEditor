/**
 * 页眉页脚的重建（实现见 header_footer.h）。
 *
 * 一条链路：取第一节的记录 → 每组的片段根当顶层走一轮 project → layoutDocument 排成分片 →
 * 按页度量与距边界算落页位移。绘制不在这里：它读这份结果，与正文共用同一份字形发射。
 */
#include "core/engine/header_footer.h"

#include <algorithm>

#include "core/compile/api/project.h"
#include "core/engine/engine_impl.h"
#include "core/engine/page_geometry.h"
#include "core/engine/page_scene.h"
#include "core/utils/api/hash.h"
#include "core/utils/api/units.h"
#include "core/utils/api/utf8.h"

namespace heditor {

namespace {

/**
 * 片段用的条带高度（磅）。片段不分页，条带只要"足够高到一行都落进第 0 页"。
 */
constexpr float kHfSlabPt = 1.0e6f;

/**
 * 场景范围在墨迹外留的余量（磅）。字形的斜体与下伸部可以越过行盒，宁可多报。
 */
constexpr float kHfBandPadPt = 4.0f;

/**
 * 第一节的节记录。没有文档、或第一个孩子不是节时返回 nullptr。
 * @param d 修订
 * @returns 节记录；没有时为空
 */
const SectionSpec* firstSectionSpec(const doc::Doc& d) {
    if (!d.root || d.root->children.empty()) return nullptr;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return nullptr;
    return std::get_if<SectionSpec>(&sec->payload);
}

/**
 * 一份投影的内容指纹：每块的哈希按序混进来。根身份不进 —— 换了一个同内容的片段
 * 不需要重排。
 * @param p 片段投影
 * @returns 指纹
 */
uint64_t contentSignature(const doc::Projection& p) {
    uint64_t h = kFnvBasis;
    h = fnvMix(h, p.keys.size());
    for (const doc::BlockKey& k : p.keys) {
        h = fnvMix(h, k.hash.lo);
        h = fnvMix(h, k.hash.hi);
    }
    // 浮动图也要进指纹：它的位移与尺寸改变的是"文字绕开多少"，块哈希一个字都不会变，
    //   只看块哈希就会让挪过的图停在旧位置。表格与控件的节点载荷（列宽、合并、外观）
    //   都已在块哈希里，这里再混一份数量只是冗余校验：投影里的表与控件不会多于块流。
    h = fnvMix(h, p.floats.size());
    for (const LayoutFloat& f : p.floats) {
        h = fnvMix(h, f.handle);
        h = fnvMix(h, static_cast<uint64_t>(f.para));
        h = fnvMix(h, f.cp);
        h = fnvMixFloat(h, f.w_pt);
        h = fnvMixFloat(h, f.h_pt);
        h = fnvMixFloat(h, f.dx_pt);
        h = fnvMixFloat(h, f.dy_pt);
        h = fnvMix(h, static_cast<uint64_t>(f.wrap));
        h = fnvMix(h, f.content_hash);
    }
    h = fnvMix(h, p.tables.size());
    h = fnvMix(h, p.controls.size());
    return h;
}

/**
 * 片段墨迹的纵向范围（片段坐标）。没有行时给 0。
 * @param layout 片段排版结果
 * @param lo 写回下界
 * @param hi 写回上界
 */
void inkRange(const LayoutResult& layout, float* lo, float* hi) {
    float a = 0.0f;
    float b = 0.0f;
    bool any = false;
    for (const LineBox& lb : layout.lines) {
        if (!any) {
            a = lb.block_lo_pt;
            b = lb.block_hi_pt;
            any = true;
            continue;
        }
        a = std::min(a, lb.block_lo_pt);
        b = std::max(b, lb.block_hi_pt);
    }
    *lo = a;
    *hi = b;
}

/**
 * 片段内容 + 版面的摘要。行的部分走 lineVersionOf，与正文行同一份口径。
 * @param f 片段
 * @param metrics 它的页度量
 * @returns 版本
 */
uint64_t fragmentVersion(const HfFragment& f, const PageMetrics& metrics) {
    uint64_t h = kFnvBasis;
    // 内容摘要也进版本：行版本覆盖几何与字形，内容摘要兜住"行没动而内容变了"的情形。
    h = fnvMix(h, f.content_sig);
    h = fnvMix(h, f.content.layout.lines.size());
    for (size_t li = 0; li < f.content.layout.lines.size(); ++li) {
        h = fnvMix(h,
                   lineVersionOf(f.content.layout, &f.content.stream.full(), static_cast<int>(li)));
    }
    h = fnvMixFloat(h, metrics.width_pt);
    h = fnvMixFloat(h, metrics.margins.top);
    h = fnvMixFloat(h, metrics.margins.left);
    h = fnvMixFloat(h, metrics.margins.right);
    h = fnvMixFloat(h, f.dy_pt);
    return h;
}

/**
 * 片段子树里域缓存的摘要：按树序混每个域的缓存文本。缓存不进节点哈希（求值不改内容），
 * 但片段重排与显示摘要要跟着缓存变，重建判据把它与整树哈希一起比。
 * @param n 子树节点（nullptr 合法）
 * @return 摘要
 */
uint64_t fieldCacheDigest(const doc::Node* n) {
    if (n == nullptr) return kFnvBasis;
    uint64_t h = kFnvBasis;
    if (n->kind == NodeKind::Field) {
        const auto* fs = std::get_if<FieldSpec>(&n->payload);
        if (fs != nullptr) h = fnvMixCStr(h, fs->cache.c_str());
    }
    for (const doc::Ref& c : n->children) h = fnvMix(h, fieldCacheDigest(c.get()));
    return h;
}

/**
 * 一次重建里对一组槽位的处理。
 * @param doc 修订
 * @param sheet 样式表
 * @param fonts 字体库
 * @param page 正文页度量
 * @param hf 那一组的记录
 * @param footer 是不是页脚
 * @param vis 块坐标的可见性口径
 * @param out 写回这一组
 */
void rebuildOne(const doc::Doc& doc, const StyleSheet& sheet, FontLibrary& fonts,
                const PageMetrics& page, const HeaderFooter& hf, bool footer, FlowVisibility vis,
                HfFragment* out) {
    if (hf.empty()) {
        *out = HfFragment{};
        return;
    }
    const auto pt = [](const Length& l) { return static_cast<float>(emuToPt(l.abs_emu)); };
    const float distance = pt(hf.distance);
    PageMetrics metrics = hfPageMetrics(page);
    // 页眉：距上边距离直接落成片段的上边距，行就从那儿起。页脚：片段从 0 排，
    //   排完再整体上移（见下面的 dy）。
    if (!footer) metrics.margins.top = distance;

    // 片段以自己为顶层走一轮整篇投影：块流、块起点与身份账都按这一棵子树算，
    //   与正文共用同一个写入口。
    const doc::Node* frag = doc::findNode(doc, hf.root);
    if (frag == nullptr) {
        *out = HfFragment{};
        return;
    }
    // 整树哈希 + 口径 + 度量 + 距离都没变：整份沿用，连投影都不跑。这一句每轮编辑都会
    //   走到 —— 六个片段各投一遍是白花。
    const uint64_t subtree_lo = frag->hashLo();
    const uint64_t subtree_hi = frag->hashHi();
    const uint64_t field_sig = fieldCacheDigest(frag);
    if (out->root == hf.root && out->subtree_lo == subtree_lo && out->subtree_hi == subtree_hi &&
        out->field_cache_sig == field_sig && out->distance_pt == distance &&
        out->metrics == metrics && out->vis == vis) {
        return;
    }
    doc::Doc frag_doc;
    frag_doc.root = doc::Ref(frag, [](const doc::Node*) {});
    doc::Projection proj =
        out->content.stream.project(frag_doc, sheet, doc::ViewParams{vis}, nullptr, nullptr);
    const uint64_t sig = contentSignature(proj);
    // 其余产物每轮照收：投影已经算出来了，接一下只是搬指针。不接的代价是"能画不能编" ——
    //   片段里有表格与控件，却没有能让它们被点中的那几张表。
    out->content.tables = std::move(proj.tables);
    out->content.slots = std::move(proj.slots);
    out->content.floats = std::move(proj.floats);
    out->content.structure.control_spans = std::move(proj.controls);
    out->content_sig = sig;
    // 表格与浮动图是排版的输入：漏传的话每格的内容会被当成一段普通文字排下去 ——
    //   画面上是"格线不见了、格里的字竖着排成一列"，而排版本身不报任何错。
    out->content.layout = layoutDocument(fonts, out->content.stream.full(), metrics,
                                         out->content.tables, out->content.floats);
    // 位置换算与编辑要这条流自己的索引：根换了、内容换了、口径换了都得重来一遍。
    out->content.flow.emplace(doc, vis, hf.root);
    out->content.buildControls(out->content.structure.control_spans);
    out->content.rebuildStructure();
    out->root = hf.root;
    out->distance_pt = distance;
    out->metrics = metrics;
    out->vis = vis;
    out->subtree_lo = subtree_lo;
    out->subtree_hi = subtree_hi;
    out->field_cache_sig = field_sig;
    float lo = 0.0f;
    float hi = 0.0f;
    inkRange(out->content.layout, &lo, &hi);
    if (footer) {
        // 页脚内容朝上长：最后一行的行底落在"页底减距离"处。
        out->dy_pt = page.height_pt - distance - hi;
        out->content_lo_pt = lo + out->dy_pt;
        out->content_hi_pt = hi + out->dy_pt;
        out->band_lo_pt = std::max(0.0f, out->content_lo_pt - kHfBandPadPt);
        out->band_hi_pt = page.height_pt;
    } else {
        // 页眉的行从"距顶端"起排：天头（页顶到那里）不属于页眉区，脏区也不该含它。
        out->dy_pt = 0.0f;
        out->content_lo_pt = lo;
        out->content_hi_pt = hi;
        out->band_lo_pt = std::max(0.0f, distance - kHfBandPadPt);
        out->band_hi_pt = std::min(page.height_pt, hi + kHfBandPadPt);
    }
    out->version = fragmentVersion(*out, metrics);
}

/**
 * 一页的正文范围：页眉区下界到页脚区上界。夹取已经在 bandsOn 里做过，这里只取值 ——
 * 分页、命中与指示器读同一份带，不再各夹一次。
 * @param bands 这一页的三条分界
 * @returns 正文上下沿（磅）
 */
BodyArea bodyAreaOf(const PageBands& bands) {
    return BodyArea{bands.bodyTop(), bands.bodyBottom()};
}

}  // namespace

PageMetrics hfPageMetrics(const PageMetrics& page) {
    PageMetrics m;
    m.width_pt = page.width_pt;
    m.height_pt = kHfSlabPt;
    m.margins.left = page.margins.left;
    m.margins.right = page.margins.right;
    m.margins.top = 0.0f;
    m.margins.bottom = 0.0f;
    m.continuous = true;
    m.slab_pt = kHfSlabPt;
    return m;
}

PageBands bandsOn(const HeaderFooterSet& set, const PageMetrics& page, int page_index) {
    PageBands out;
    const float top = page.margins.top;
    const float bottom = page.height_pt - page.margins.bottom;
    // 没有页眉页脚时：区带退化成两条边距线，正文占满中间。绘制侧按 has_* 判断画不画。
    out.header_lo = top;
    out.header_hi = top;
    out.footer_lo = bottom;
    out.footer_hi = bottom;
    if (!set.valid) return out;

    const HfFragment& h = set.headers[hfVariantForPage(set.headers, page_index)];
    out.header_lo = h.distance_pt;
    if (h.present()) {
        // 内容压过上边距才把正文推下去；否则正文仍从上边距起，页眉区就是那条边距带。
        out.has_header = true;
        out.header_hi = std::max(top, h.content_hi_pt);
    }
    const HfFragment& f = set.footers[hfVariantForPage(set.footers, page_index)];
    out.footer_hi = page.height_pt - f.distance_pt;
    if (f.present()) {
        out.has_footer = true;
        out.footer_lo = std::min(bottom, f.content_lo_pt);
    }
    // 页眉与页脚合起来压过正文区时保留一条最小正文带：分页按夹过的范围排，
    //   命中与指示器必须读同一份，否则整页都会被判给页脚、正文没有落点。
    if (out.header_hi + kMinBodyAreaPt > out.footer_lo) {
        out.footer_lo = out.header_hi + kMinBodyAreaPt;
    }
    return out;
}

BodyAreas bodyAreas(const HeaderFooterSet& set, const PageMetrics& page) {
    // 三档按页号取样：第 0 页可能是"首页不同"那一组，第 2 页是默认（奇数页），
    //   第 1 页是偶数页。
    return BodyAreas{.first = bodyAreaOf(bandsOn(set, page, 0)),
                     .odd = bodyAreaOf(bandsOn(set, page, 2)),
                     .even = bodyAreaOf(bandsOn(set, page, 1))};
}

void rebuildHeaderFooter(const doc::Doc& doc, const StyleSheet& sheet, FontLibrary& fonts,
                         const PageMetrics& page, FlowVisibility vis, HeaderFooterSet* out) {
    const SectionSpec* spec = firstSectionSpec(doc);
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        const HeaderFooter hf_header = spec != nullptr ? spec->headers[v] : HeaderFooter{};
        const HeaderFooter hf_footer = spec != nullptr ? spec->footers[v] : HeaderFooter{};
        rebuildOne(doc, sheet, fonts, page, hf_header, false, vis, &out->headers[v]);
        rebuildOne(doc, sheet, fonts, page, hf_footer, true, vis, &out->footers[v]);
    }
    out->valid = true;
}

int hfVariantForPage(const HfFragment (&slots)[kHeaderFooterVariantCount], int page) {
    if (page == 0 && slots[static_cast<int>(HfVariant::First)].present()) {
        return static_cast<int>(HfVariant::First);
    }
    // 偶数页（1 基）那一组存在才用它；没设就沿用奇数页那一组。模型里没有单独的
    //   "奇偶页不同"开关，偶数页那一组有没有内容就是那个开关 —— 只写一组页眉的人
    //   要的是每页都画，而不是偶数页一片空白。
    if ((page % 2 == 1) && slots[static_cast<int>(HfVariant::Even)].present()) {
        return static_cast<int>(HfVariant::Even);
    }
    return static_cast<int>(HfVariant::Odd);
}

std::string blocksText(const std::vector<BlockSpec>& blocks) {
    std::string out;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (i != 0) out.push_back('\n');
        const BlockSpec& b = blocks[i];
        // 文本与域原子按段内位置穿插：域在流里占一位却不进 cp_text，纯文本投影要给它的
        //   缓存值留位置，否则面板与导出里整枚域像没写一样消失。
        size_t oi = 0;
        for (size_t cp = 0; cp <= b.cp_text.size(); ++cp) {
            while (oi < b.objects.size() && b.objects[oi].cp <= cp) {
                const InlineObject& o = b.objects[oi++];
                if (o.kind == InlineObjectKind::Atom && o.atom == InlineAtom::Field) {
                    out += o.atom_text;
                }
            }
            if (cp < b.cp_text.size()) {
                out += codepointsToUtf8(b.cp_text.data() + cp, 1);
            }
        }
    }
    return out;
}

std::string hfText(const HfFragment& f) { return blocksText(f.content.stream.full()); }

uint64_t hfSignature(const HeaderFooterSet& set) {
    uint64_t h = kFnvBasis;
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        h = fnvMix(h, set.headers[v].present() ? 1ull : 0ull);
        h = fnvMix(h, set.headers[v].version);
        h = fnvMix(h, set.footers[v].present() ? 1ull : 0ull);
        h = fnvMix(h, set.footers[v].version);
    }
    return h;
}

void EditorEngine::refreshHeaderFooter() {
    if (!impl_->session_.has_value()) return;
    rebuildHeaderFooter(document(), impl_->sheet_, impl_->fonts_, impl_->cfg_.page,
                        flowVisibility(), &impl_->hf_);
    // 片段排版换过：查找高亮的几何矩形要按新的行盒重算。
    ++impl_->layout_epoch_;
}

void EditorEngine::syncFragmentsAfterChange() {
    refreshHeaderFooter();
    if (markBodyDirtyIfBandsChanged()) relayout();
    refreshViews();
}

bool EditorEngine::markBodyDirtyIfBandsChanged() {
    const BodyAreas areas = bodyAreas(impl_->hf_, impl_->cfg_.page);
    if (areas == impl_->body_areas_) return false;
    // 记在重排之前：这一轮排版就得按新范围落位，而 relayout 与后缀复用都读这一个字段。
    impl_->body_areas_ = areas;
    impl_->layout_dirty_from_ = 0;
    impl_->layout_dirty_to_ = -1;
    impl_->layout_needs_full_ = true;
    return true;
}

HeaderFooterState EditorEngine::headerFooter(HfVariant variant, bool footer) const {
    HeaderFooterState out;
    const int v = static_cast<int>(variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return out;
    if (!impl_->session_.has_value()) return out;
    // 第一拍呈现之前也可能被问到（宿主打开文档就读面板）：按需先建一次。
    if (!impl_->hf_.valid) {
        rebuildHeaderFooter(document(), impl_->sheet_, impl_->fonts_, impl_->cfg_.page,
                            flowVisibility(), &impl_->hf_);
    }
    const HfFragment& f = footer ? impl_->hf_.footers[v] : impl_->hf_.headers[v];
    out.text = hfText(f);
    out.distance_pt = f.distance_pt;
    return out;
}

EditOutcome EditorEngine::setHeaderFooter(HfVariant variant, bool footer, const std::string& text,
                                          float distance_pt) {
    if (!impl_->session_.has_value()) return {};
    // 新建一组时距离给 0 按默认档处理：贴在页顶/页底的那一份不是用户想要的"页眉"。
    //   已经有内容的组照字面收 —— 0 就是贴着页边。
    float dist = distance_pt > 0.0f ? distance_pt : 0.0f;
    if (!text.empty()) {
        const HeaderFooterState cur = headerFooter(variant, footer);
        if (cur.text.empty() && dist <= 0.0f) dist = kDefaultHfDistancePt;
    }
    if (!impl_->edit_.setHeaderFooter(variant, footer, text, Length::abs(ptToEmu(dist)))) return {};
    // 片段不进正文流：重建它自己；页眉变高会把正文推下去，范围变了就整篇重排。
    syncFragmentsAfterChange();
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::enterStoryAt(float x_pt_doc, float y_pt_doc) {
    if (!impl_->loaded_ || !impl_->session_.has_value()) return {};
    // 页眉页脚是版面：只读态不进。表单态只借它填已有控件的值 —— 进去之后能不能写
    //   由步骤能力表决定（SetControlValue 放行，改版面被拒），进来这一步只认"控件之内"。
    if (impl_->mode_ == EditMode::ReadOnly) return {};
    if (!impl_->hf_.valid) refreshHeaderFooter();

    const float density = impl_->cfg_.density;
    const PageRef ref = pageRefAt(y_pt_doc, impl_->pageGeometry());
    if (!ref.in_page) return {};  // 页间空隙里没有"哪一页的页眉"
    const float local_y = ref.scaled ? (ref.local_px / density) : ref.local_pt;
    // 三条分界与指示器、正文可用高度同一份来源：页眉区上界是"距顶端"，下界是上边距
    //   或页眉内容底；正文占中间。天头（0 到距顶端）落在页眉区一侧，双击也能进。
    const PageBands bands = bandsOn(impl_->hf_, impl_->cfg_.page, ref.page);

    doc::StoryId target = doc::bodyStory();
    HfVariant variant = HfVariant::Odd;
    bool footer = false;
    if (local_y < bands.header_hi) {
        variant = static_cast<HfVariant>(hfVariantForPage(impl_->hf_.headers, ref.page));
        target = doc::headerFooterStory(doc::StoryKind::Header, 0, variant);
    } else if (local_y > bands.footer_lo) {
        footer = true;
        variant = static_cast<HfVariant>(hfVariantForPage(impl_->hf_.footers, ref.page));
        target = doc::headerFooterStory(doc::StoryKind::Footer, 0, variant);
    }
    // 已经在这一处了：这一下是选词，不是换流。同一条流换到另一页不算"这一处" ——
    //   奇数页页眉在第 1、3、5 页共用一条流，落点要跟着双击的那一页走。
    if (target == impl_->story_ && (target.isBody() || impl_->story_page_ == ref.page)) return {};

    const bool entering_fragment = !target.isBody();
    const bool has_content =
        !entering_fragment || doc::storyRoot(document(), target) != kInvalidNodeId;
    if (entering_fragment && !has_content) {
        // 第一次进这一组：先给它一个空段落，否则没有位置可放光标。表单模式没有这一档 ——
        //   新建一组是版面设置，填表的人不该借这一下把页眉加出来。
        if (impl_->mode_ != EditMode::Document) return {};
        if (!impl_->edit_.setHeaderFooter(variant, footer, std::string(),
                                          Length::abs(ptToEmu(kDefaultHfDistancePt)), true)) {
            return {};
        }
        // 空页眉的第一行也会压过上边距（上边距小于默认距时）：范围变了就整篇重排。
        syncFragmentsAfterChange();
    }
    const doc::StoryId from = impl_->story_;
    const bool same_story = target == from;
    if (entering_fragment) impl_->story_page_ = ref.page;
    if (same_story) {
        // 同一条流换到另一页：流没换，钉住的页换了 —— 视图的落页位移要跟着重摆。
        refreshViews();
    } else if (!impl_->setStory(target)) {
        return {};
    }
    // 换流之后再命中：这一下落在哪一行哪一码点，由新流自己的排版回答。
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc, false);
    // 表单模式只借页眉页脚里已有的控件：点在空白处（不在任何控件的内容里）就退回去 ——
    //   整条片段不是可写正文，进去了光标也放不住，看起来就是"点了没反应却换了区域"。
    //   控件的类型不在这里判：选择类与业务只读的字段进得去（要能点它、核它），写不写得进
    //   由步骤能力表回答。
    if (entering_fragment && impl_->mode_ == EditMode::Form &&
        (!hit.ok || innermostControlAt(hit.pos) < 0)) {
        impl_->setStory(from);
        return {};
    }
    if (hit.ok) impl_->caret_.setCaretAtFlow(hit.pos, true, hit.line_aff);
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::leaveStory() {
    if (impl_->story_.isBody()) return {};
    if (!impl_->setStory(doc::bodyStory())) return {};
    return {true, Present::Repaint, {}};
}

int EditorEngine::activeStorySlot() const { return doc::storySlot(impl_->story_); }

int EditorEngine::activeStoryPage() const {
    if (!impl_->story_.isBody()) return impl_->story_page_;
    const int page = impl_->caret_.caretPage();
    return page >= 0 ? page : impl_->story_page_;
}

}  // namespace heditor
