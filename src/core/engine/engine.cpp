/**
 * 引擎门面与编辑会话。
 *
 * 这里放三样东西：生命周期与文档装载（init / setConfig / setDocument）、
 * 把排版结果暴露给宿主的查询（帧、光标、命中、控件）、以及编辑入口（插入删除、分段合并、
 * 缩进）。
 * 排版调度在 engine_layout.cpp、呈现与光栅增量在 engine_paint.cpp、审计判据在
 * engine_audit.cpp、诊断输出在 engine_diag.cpp —— 拆开是因为它们的变更理由不同。
 *
 * 编辑入口这一段不再做进一步的职责拆分：它与命令层的边界按"谁持有文档"划，
 * 而不是按文件大小划。
 */

#include "core/engine/api/engine.h"
#include "core/engine/engine_impl.h"

#include <nlohmann/json.hpp>

#include "core/engine/control_spans.h"
#include "core/engine/page_geometry.h"

#include "core/compile/api/project.h"
#include "core/doc/api/clip_fragment.h"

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

EditorEngine::EditorEngine() : impl_(std::make_unique<Impl>()) { impl_->owner = this; }

EditorEngine::~EditorEngine() = default;

namespace {

/**
 * 光标宽度的下限（磅）。窄于它之后，缩放到 1.0 以下时细到看不见 ——
 * 而"看不见的光标"与"没有光标"在界面上无法区分。比它更细的取值一律夹到这里。
 */
constexpr float kMinCaretWidthPt = 0.4f;

/**
 * 把页度量补齐成排版层认的那一份：连页要条带高度，分页下留 0。
 *
 * 排版只认装配之后的值，所以页度量的每一处来源（配置、文档）都要过这一道，
 *   否则切模式时会判不出"要重排"，画面上是"分页的排版 + 连页的落点"。
 *
 * @param p 页宽、页高与四边页边距
 * @param continuous 是否连页
 * @param gap_pt 页间隙（磅）
 * @returns 补齐 continuous 与 slab_pt 的页度量
 */
PageMetrics assemblePageMetrics(PageMetrics p, bool continuous, float gap_pt) {
    p.continuous = continuous;
    p.slab_pt = continuous ? p.height_pt + (gap_pt > 0.0f ? gap_pt : 0.0f) : 0.0f;
    return p;
}

/**
 * Skia 全局字形 mask 缓存的字节预算。
 *
 * SkStrikeCache 的默认上限是 2 MB（SK_DEFAULT_FONT_CACHE_LIMIT），而它清理时按
 *   "整份 strike"删：internalPurge 断言不做小清理（bytesNeeded 至少取已用的四分之一），
 *   从 LRU 尾巴上摘对象，一次就是一份 strike。本项目一般只有一两个字体规格，
 *   也就是一个 strike —— 越过 2 MB 就等于缓存被整份抹掉，接下来每个字形都重新冷光栅，
 *   而"预热"这件事也跟着作废（预热正是把 mask 送进这份缓存）。
 * 取 48 MB：一页约 700 个字形、mask 数百字节，再乘 setSubpixel(true) 的横向相位
 *   （同一字形按 1/4 px 拆成多份 mask），一页的常驻量在 MB 量级；整篇用到的不同字形
 *   撑死几万份 mask，48 MB 足够整篇一次装下、之后只命中。
 */
constexpr size_t kGlyphCacheBudgetBytes = 48u * 1024u * 1024u;

}  // namespace

/**
 * 光栅后端那几项一次性设置。目前只有一项：Skia 全局字形 mask 缓存的预算。
 *
 * 为什么必须显式设：SkStrikeCache 的默认上限只有 2 MB（SK_DEFAULT_FONT_CACHE_LIMIT），
 *   而它清理时按"整份 strike"删 —— internalPurge 断言"不做小清理"，从 LRU 尾巴上
 *   摘对象，一次就是一份 strike。本项目一般只有一两个字体规格，也就是一个 strike：
 *   越限就等于把缓存一次抹光，接下来每个字形都重新冷光栅。
 * 幂等：engine.h 里记了为什么要放在这里而不是某个"引擎初始化"入口（宿主没有那一步）。
 */
void EditorEngine::ensureRenderSetup() {
    if (impl_->render_setup_done_) return;
    impl_->render_setup_done_ = true;
    // 字体表先立起来：其余位图都 shareFonts(font_owner_)，而 reset(0,0) 正是
    //   建出那份共享表的最小代价（一像素都不分配）。
    impl_->font_owner_.reset(0, 0);
    impl_->font_owner_.setGlyphCacheBudget(kGlyphCacheBudgetBytes);
}

/**
 * 把颜色混进一个 FNV 值。光栅签名与页面底色共用同一套编码 —— 同一个颜色在两个地方
 * 算出两种哈希，排查时就会以为改的不是同一项。
 */
static uint64_t fnvMixColor(uint64_t h, const Color& c) {
    return fnvMix(h, (static_cast<uint64_t>(c.r) << 24) | (static_cast<uint64_t>(c.g) << 16) |
                         (static_cast<uint64_t>(c.b) << 8) | static_cast<uint64_t>(c.a));
}

/**
 * "页位图上画出来是什么"这组配置的签名。
 *
 * 页场景只哈希内容；页面底色、边框、格线、原子框、缩放、页度量这些共同参数不在里面。
 *   把它们混成一个签名记进页缓存的页格，签名一变所有页自动失效 —— 新增光栅配置项时只要
 *   加进这里，不必再维护一张"记得清缓存"的清单（TRAPS 128 的正解）。
 * 与排版无关的项刻意不收：页间隙只影响落点、背景色只影响帧、光标/选区色只影响瞬态层。
 */
static uint64_t rasterSignature(const EngineConfig& cfg, bool marks_shown,
                                uint64_t image_generation, const WatermarkSpec& wat) {
    uint64_t h = kFnvBasis;
    h = fnvMixFloat(h, cfg.density);
    h = fnvMixFloat(h, cfg.page.width_pt);
    h = fnvMixFloat(h, cfg.page.height_pt);
    h = fnvMixFloat(h, cfg.page.margins.top);
    h = fnvMixFloat(h, cfg.page.margins.right);
    h = fnvMixFloat(h, cfg.page.margins.bottom);
    h = fnvMixFloat(h, cfg.page.margins.left);
    h = fnvMixFloat(h, cfg.page.slab_pt);
    h = fnvMix(h, cfg.page.continuous ? 1ULL : 0ULL);
    h = fnvMixColor(h, cfg.page_fill);
    h = fnvMixColor(h, cfg.page_border);
    h = fnvMix(h, cfg.draw_page_border ? 1ULL : 0ULL);
    h = fnvMix(h, cfg.show_margin_marks ? 1ULL : 0ULL);
    h = fnvMixColor(h, cfg.margin_mark_color);
    h = fnvMixColor(h, cfg.table_line);
    h = fnvMixColor(h, cfg.atom_fill);
    h = fnvMixColor(h, cfg.atom_border);
    h = fnvMixColor(h, cfg.atom_text);
    h = fnvMixFloat(h, cfg.atom_pad_pt);
    // 表单标记：它们画在页位图里，改外观就是"这一页的像素变了"，而排版与页场景都看不见。
    h = fnvMix(h, cfg.show_brackets ? 1ULL : 0ULL);
    h = fnvMix(h, cfg.show_control_dots ? 1ULL : 0ULL);
    h = fnvMixColor(h, cfg.control_mark);
    h = fnvMixColor(h, cfg.control_mark_ro);
    h = fnvMixColor(h, cfg.control_hint);
    h = fnvMixFloat(h, cfg.control_dot_pt);
    // 编辑标记：同样是"画在页位图里、排版看不见"的一层，改档位就是这一页的像素变了。
    //   混的是"此刻画不画"而不是档位本身 —— 只读态不画，而它不进页内容指纹（内容没变），
    //   两处都不管的话，切到只读之后缓存会把"画了标记的那一版像素"一直贴下去。
    h = fnvMix(h, marks_shown ? 1ULL : 0ULL);
    h = fnvMix(h, static_cast<uint64_t>(cfg.marks));
    h = fnvMixColor(h, cfg.mark_color);
    // 图片像素不在文档里，页场景看不见它们：换了图（或删了资源）只有这一个计数能让
    //   已经光栅好的页作废。漏掉它的症状是"换图之后画面上还是上一张"。
    h = fnvMix(h, image_generation);
    // 水印画在每一页的像素上，但它不进任何一个块的内容 —— 页场景看不见它。
    //   摘要放这里，改水印之后所有页自动重光栅（不必另维护一张"记得清缓存"的清单）。
    h = fnvMix(h, wat.enabled ? 1ULL : 0ULL);
    for (const char c : wat.text) h = fnvMix(h, static_cast<uint64_t>(static_cast<uint8_t>(c)));
    h = fnvMixFloat(h, wat.size_pt);
    h = fnvMixColor(h, wat.color);
    h = fnvMixFloat(h, wat.angle_deg);
    return h;
}

uint64_t EditorEngine::rasterSignatureNow() const {
    return rasterSignature(impl_->cfg_, marksShown(), impl_->images_.generation(), watermark());
}

void EditorEngine::setConfig(const EngineConfig& cfg) {
    // 开 / 关括号会改变占位（括号进文档流）→ 必须重排。
    //   不重排的话括号会按新的开关画、正文却按旧的口径排 —— 画的用的还是旧的簇坐标，
    //   表象是括号盖住字/槽里空一条，而且看不出来是哪一边错了。
    //   （其它配置项不动排版结构：density / 页度量只影响几何，光栅签名一变页位图就作废
    //     —— 宿主改那两项之后本来就会立刻重排重绘。）
    const bool plan_changed = (cfg.show_brackets != impl_->cfg_.show_brackets);
    // 连页标志与条带高度是引擎从"页度量 + 页间隙"装配出来的，排版层只认 PageMetrics。
    //   必须在比较之前装配 —— 否则切模式时 PageMetrics 没变，判不出"要重排"，
    //   画面上就成了"分页的排版 + 连页的落点"（内容按旧断点排，却按新条带贴）。
    //   装配之后再看文档：它写过纸张就以它为准，配置里的 page 只是"还没有文档时的初始值"。
    //   改纸张要写文档（rememberPageMetrics），否则下一次提交就把它冲回去。
    const auto doc_page = documentPageMetrics();
    const PageMetrics want = doc_page
                                 ? assemblePageMetrics(*doc_page, cfg.continuous, cfg.page_gap_pt)
                                 : assemblePageMetrics(cfg.page, cfg.continuous, cfg.page_gap_pt);
    // 页度量改了整篇的断行位置都会变，没有可定位的影响面 → 整篇标脏。
    const bool page_changed = (want != impl_->cfg_.page);
    impl_->cfg_ = cfg;
    impl_->cfg_.page = want;
    if (impl_->cfg_.density < 0.25f) impl_->cfg_.density = 0.25f;
    if (impl_->cfg_.density > 8.0f) impl_->cfg_.density = 8.0f;
    if (impl_->cfg_.caret_width_pt < kMinCaretWidthPt)
        impl_->cfg_.caret_width_pt = kMinCaretWidthPt;
    // 光栅签名一变，所有页的像素都不再作数（判据在 PageCache::fresh / usable）。
    //   这里不再逐项比对再清缓存：那张清单漏一项就是"改了底色屏幕不变"（TRAPS 128）。
    const uint64_t sig = rasterSignatureNow();
    impl_->pages_.setSignature(sig);
    if (plan_changed) markLayoutDirtyForBrackets();
    if (page_changed) markAllLayoutDirty();
    if (plan_changed || page_changed) relayout();
    // 撤销上限不影响呈现，只影响栈能留多长 —— 调小的话当场裁掉多余的（不必等下一次提交）。
    if (impl_->session_) impl_->session_->setLimit(undoLimit());
    refreshViews();
}

void EditorEngine::setCaretAndSelectionStyle(const Color& caret, float caret_width_pt,
                                             const Color& selection) {
    impl_->cfg_.caret_color = caret;
    impl_->cfg_.caret_width_pt =
        caret_width_pt < kMinCaretWidthPt ? kMinCaretWidthPt : caret_width_pt;
    impl_->cfg_.selection_color = selection;
    refreshViews();
}

/**
 * 一份修订装上之后的公共收尾（装载与打开共用）。
 *
 * 顺序不能变：会话先换（下面每一步都读 document()），再投影、最后整篇标脏。
 *   页缓存与脏矩形一起清：它们描述的是上一份文档的像素，页号相同不代表内容相同，
 *   而"哪个页号对应哪段内容"正是换文档时唯一不能沿用的东西。
 */
void EditorEngine::installDocument(doc::Doc doc) {
    impl_->session_.emplace(std::move(doc), impl_->cfg_.undo_limit);
    impl_->block_history_ = doc::BlockHistory{};
    impl_->loaded_ = true;
    impl_->caret_.setCaretAtFlow(0);
    impl_->pages_.clear();
    // 页眉页脚的缓存在上一份文档上建的：根节点号与内容都不作数了。
    //   这里只作废，真正重建留给第一拍排版（或第一次查询按需建）。
    impl_->hf_ = HeaderFooterSet{};
    // 查找状态属于上一份文档：换文档就清掉（高亮不再跟着旧文本走）。
    impl_->find_ = FindState{};
    // 光标回到正文：上一份文档的页眉里那个位置对这份文档没有意义。
    impl_->story_ = doc::bodyStory();
    impl_->caret_stash_ = {};
    rebuildProjection();
    adoptPageFromDocument();
    // 整份文档换了：段数与内容都可能全变，没有可复用的前缀。
    markAllLayoutDirty();
    ++impl_->layout_epoch_;
}

/**
 * 文档第一节记的纸张与页边距。装配留给调用方 —— 这里的值只描述文档。
 */
std::optional<PageMetrics> EditorEngine::documentPageMetrics() const {
    if (!impl_->session_) return std::nullopt;
    const doc::Doc& d = document();
    if (!d.root || d.root->children.empty()) return std::nullopt;
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr) return std::nullopt;
    const auto* s = std::get_if<SectionSpec>(&sec->payload);
    if (s == nullptr) return std::nullopt;
    // 两项都是默认值 = 这份文档没写过纸张：配置说了算。
    if (s->paper == Paper{} && s->margins == SectionMargins{}) return std::nullopt;
    const auto pt = [](const Length& l) { return static_cast<float>(emuToPt(l.abs_emu)); };
    const float w = pt(s->paper.width);
    const float h = pt(s->paper.height);
    if (!(w > 0.0f) || !(h > 0.0f)) return std::nullopt;
    PageMetrics p;
    p.width_pt = w;
    p.height_pt = h;
    // 字段顺序是 top / right / bottom / left（见 PageMargins），文档里是 top / bottom / left / right。
    p.margins = PageMargins{pt(s->margins.top), pt(s->margins.right), pt(s->margins.bottom),
                            pt(s->margins.left)};
    return p;
}

bool EditorEngine::adoptPageFromDocument() {
    const auto doc_page = documentPageMetrics();
    if (!doc_page) return false;
    const PageMetrics want =
        assemblePageMetrics(*doc_page, impl_->cfg_.continuous, impl_->cfg_.page_gap_pt);
    // 每次提交都会问一次：值一样就别动，否则一次内容撤销也要整篇重排。
    if (want == impl_->cfg_.page) return false;
    impl_->cfg_.page = want;
    // 页度量变了，光栅签名也要跟着换，否则页位图缓存还按旧尺寸认。
    impl_->pages_.setSignature(rasterSignatureNow());
    return true;
}

bool EditorEngine::replaceDocument(doc::Doc doc, const StyleSheet& sheet, bool keep_caret) {
    const FlowPos before = caret();
    const int line_aff = keep_caret ? caretLineAffinity() : 0;
    std::string text_before;
    if (keep_caret) {
        for (const BlockSpec& b : blocks()) text_before += b.textUtf8();
    }
    refreshViews();
    impl_->sheet_ = sheet;
    installDocument(std::move(doc));
    if (!keep_caret) return false;
    std::string text_after;
    for (const BlockSpec& b : blocks()) text_after += b.textUtf8();
    // 换了内容：光标归零才是对的，硬搬会落到新文本的任意处。
    if (text_before != text_after) return false;
    // 文本一字未变 ⇒ 流位置一字未变，原样搬回去即可。
    return setCaretAtPosition(Position{before, line_aff});
}

doc::SerializeOptions EditorEngine::fontWriteOptions() const {
    doc::SerializeOptions opt;
    // 身份按稳定性排：PostScript 名（OpenType 里唯一性有规范保证）→ 族名（给人看）→
    //   文件名（可以改，所以排在最后）。文件改名不该让一份文档指向另一张脸。
    opt.font_ref = [this](int index) -> doc::FontRef {
        const FontFace* face = impl_->fonts_.face(index);
        if (face == nullptr) return doc::FontRef{};
        return doc::FontRef{face->postScriptName(), face->familyName(), fontFileId(face->path())};
    };
    opt.resources = [this]() -> std::vector<doc::ResourceBlob> {
        std::vector<doc::ResourceBlob> out;
        for (const ImageResource* res : impl_->images_.list()) {
            out.push_back(doc::ResourceBlob{res->id, res->width, res->height, res->rgba});
        }
        return out;
    };
    return opt;
}

doc::DeserializeOptions EditorEngine::fontReadOptions() {
    doc::DeserializeOptions opt;
    // 与写端同一个顺序找本机那张脸。都找不到就返回 -1（读者保留文件里的原下标，交给
    //   回退链），而不是"随便挑一张" —— 挑错字体比缺字体更难发现。
    opt.resolve_font = [this](const doc::FontRef& ref) -> int {
        int i = impl_->fonts_.indexOfPostScript(ref.postscript);
        if (i < 0) i = impl_->fonts_.indexOfFamily(ref.family);
        if (i < 0) i = impl_->fonts_.indexOfFile(ref.file);
        return i;
    };
    opt.on_resource = [this](const doc::ResourceBlob& blob) -> bool {
        std::string why;
        return impl_->images_.putPremultiplied(blob.id, blob.width, blob.height, blob.rgba.data(),
                                               blob.rgba.size(), &why);
    };
    return opt;
}

std::string EditorEngine::fontsJson() const {
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    for (int i = 0; i < impl_->fonts_.faceCount(); ++i) {
        const FontFace* f = impl_->fonts_.face(i);
        if (f == nullptr) continue;
        nlohmann::ordered_json o = nlohmann::ordered_json::object();
        o["index"] = i;
        o["family"] = f->familyName();
        o["postScript"] = f->postScriptName();
        o["file"] = fontFileId(f->path());
        // 按需装载的脸整份不在内存里 —— 这条决定宿主要不要为它算常驻字节。
        o["lazy"] = f->source() != nullptr;
        arr.push_back(std::move(o));
    }
    return arr.dump();
}

doc::SerializeResult EditorEngine::saveDocument() const {
    if (!impl_->session_) return doc::SerializeResult{false, std::string(), "没有装载文档"};
    return doc::serialize(impl_->session_->doc(), impl_->sheet_, fontWriteOptions());
}

doc::DeserializeResult EditorEngine::loadDocument(const std::string& text) {
    doc::Doc doc;
    StyleSheet sheet = impl_->sheet_;
    doc::DeserializeResult r = doc::deserialize(text, &doc, &sheet, fontReadOptions());
    // 读坏了就地返回：session_ / 光标 / 页缓存一个字节都没动，调用方拿到的失败
    //   与"这一趟没发生"是同一件事（doc::deserialize 的契约）。
    if (!r.ok) return r;
    std::string unsupported;
    if (!doc::checkSupportedLayout(doc, &unsupported)) {
        r.ok = false;
        r.error = std::move(unsupported);
        return r;
    }
    // 文件带样式表就换成文件里的；老文件没有这一项时保留宿主当前的配置。
    if (r.has_styles) impl_->sheet_ = std::move(sheet);
    installDocument(std::move(doc));
    return r;
}

/**
 * 剪贴板载荷：一次复制折成一封信封，键位只有 f / t / h / e 四个。
 */
std::string clipboardPayload(const ClipCopy& c) {
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    if (!c.error.empty() || c.fragment.empty()) {
        j["e"] = c.error.empty() ? std::string("没有选中内容") : c.error;
        return j.dump();
    }
    j["f"] = c.fragment;
    j["t"] = c.text;
    // HTML 是给"别的应用"的那一份：只带纯文本的话，粘到 Word / 浏览器里就是一段
    //   没有格式的字。它不进自定义 MIME，段内往返仍然走 f。
    if (!c.html.empty()) j["h"] = c.html;
    return j.dump();
}

ClipCopy EditorEngine::copySelection() const {
    ClipCopy out;
    if (!impl_->session_) {
        out.error = "没有装载文档";
        return out;
    }
    if (!impl_->caret_.hasSelection()) {
        // 选中的图片是一份"对象选区"：它不是文本区间，但复制 / 剪切对它同样成立。
        //   不认它的话，点中一张图按 Ctrl+C 会说"没有选中内容" —— 而画面上明明选着。
        if (impl_->image_sel_ != kInvalidNodeId) {
            const doc::Node* n = doc::findNode(document(), impl_->image_sel_);
            if (n != nullptr && n->kind == NodeKind::Image) {
                const std::vector<NodeSpec> nodes{doc::toSpec(*n)};
                const doc::ClipWriteResult w = doc::writeFragment(nodes, fontWriteOptions());
                if (!w.ok) {
                    out.error = w.error;
                    return out;
                }
                out.fragment = w.text;
                out.html = w.html;
                out.ok = true;
                return out;
            }
        }
        out.error = "没有选中内容";
        return out;
    }
    const Range sel = impl_->caret_.selection();
    const doc::ClipCapture cap =
        doc::captureRange(impl_->session_->doc(), flowVisibility(), sel.begin(), sel.end());
    if (!cap.ok) {
        out.error = cap.error;
        return out;
    }
    const doc::ClipWriteResult w = doc::writeFragment(cap.nodes, fontWriteOptions());
    if (!w.ok) {
        out.error = w.error;
        return out;
    }
    out.fragment = w.text;
    out.text = cap.text;
    out.html = w.html;
    out.lo = cap.lo;
    out.hi = cap.hi;
    out.ok = true;
    return out;
}

EditOutcome EditorEngine::pasteFragment(const std::string& text) {
    if (!impl_->session_) return {false, Present::None, "没有装载文档"};
    const doc::ClipReadResult r = doc::readFragment(text, fontReadOptions());
    if (!r.ok) return {false, Present::None, r.error};
    if (!impl_->edit_.pasteNodes(r.nodes))
        return {false, Present::None, "粘贴失败：落点不接受这段内容"};
    // 落点是按内容重算的：整篇可能换页，所以重排，不能只画。
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::pastePlainText(const std::string& utf8) {
    if (!impl_->session_) return {false, Present::None, "没有装载文档"};
    const std::vector<NodeSpec> nodes = nodesFromPlainText(utf8);
    if (nodes.empty()) return {false, Present::None, "没有可粘贴的文本"};
    if (!impl_->edit_.pasteNodes(nodes))
        return {false, Present::None, "粘贴失败：落点不接受这段内容"};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::deleteSelection() {
    // 选中的图片优先：剪切的后一半要走同一条路（复制认了它，删除也得认）。
    if (impl_->image_sel_ != kInvalidNodeId && impl_->edit_.eraseAtom(impl_->image_sel_)) {
        clearImageSelection();
        relayout();
        return {true, Present::RepaintAfterEdit, {}};
    }
    if (!impl_->edit_.deleteSelection()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

/**
 * 当前水印：第一节的记录。没有文档、或第一节不是节时返回默认（不画）。
 */
WatermarkSpec EditorEngine::watermark() const {
    if (!impl_->session_.has_value()) return WatermarkSpec{};
    const doc::Doc& d = document();
    if (!d.root || d.root->children.empty()) return WatermarkSpec{};
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return WatermarkSpec{};
    const auto* s = std::get_if<SectionSpec>(&sec->payload);
    return s != nullptr ? s->watermark : WatermarkSpec{};
}

EditOutcome EditorEngine::setWatermark(const WatermarkSpec& w) {
    if (!impl_->edit_.setWatermark(w)) return {};
    // 水印不进断行，所以不重排：光栅签名里含它的摘要，下一次呈现会把所有页重光栅。
    return {true, Present::Repaint, {}};
}

bool EditorEngine::rememberPageMetrics(Size size, const PageMargins& margins) {
    if (!impl_->loaded_ || !impl_->session_) return false;
    Paper paper;
    paper.width = Length::abs(ptToEmu(size.w));
    paper.height = Length::abs(ptToEmu(size.h));
    // 字段顺序是 top / bottom / left / right（见 SectionMargins），不是顺时针。
    const SectionMargins sm{Length::abs(ptToEmu(margins.top)), Length::abs(ptToEmu(margins.bottom)),
                            Length::abs(ptToEmu(margins.left)),
                            Length::abs(ptToEmu(margins.right))};
    return impl_->edit_.setSectionPaper(paper, sm);
}

EditOutcome EditorEngine::applyCharFormat(const CharFormat& patch) {
    if (!impl_->session_) return {};
    // 幂等：格式没变时命令层不提交，这里也不要重排 —— 撤销栈与画面都该一动不动。
    if (!impl_->edit_.applyCharFormat(patch)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::applyParaFormat(const ParaFormatPatch& patch) {
    if (!impl_->session_) return {};
    if (!impl_->edit_.applyParaFormat(patch)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

std::string EditorEngine::charFormatAtJson(bool effective) const {
    if (!impl_->session_) return "{}";
    if (effective) return effectiveFormatAtJson();
    // 键名与写入那条命令同一套，但尺寸给"磅数"而不是 Length 的文本形式 ——
    //   读与写对称，界面才不用解析两种表示。
    const CharFormat m = impl_->edit_.charFormatAtCaret();
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    if (m.bold) j["b"] = *m.bold;
    if (m.italic) j["i"] = *m.italic;
    if (m.underline) j["u"] = underlineStyleName(*m.underline);
    if (m.underline_color) {
        if (m.underline_color->a == 0) {
            j["uc"] = nullptr;
        } else if (m.underline_color->a == 255) {
            j["uc"] = {m.underline_color->r, m.underline_color->g, m.underline_color->b};
        } else {
            j["uc"] = {m.underline_color->r, m.underline_color->g, m.underline_color->b,
                       m.underline_color->a};
        }
    }
    if (m.strikeout) j["s"] = *m.strikeout;
    if (m.vert_align) j["va"] = vertAlignName(*m.vert_align);
    if (m.highlight) {
        if (m.highlight->a == 0) {
            j["hl"] = nullptr;
        } else if (m.highlight->a == 255) {
            j["hl"] = {m.highlight->r, m.highlight->g, m.highlight->b};
        } else {
            j["hl"] = {m.highlight->r, m.highlight->g, m.highlight->b, m.highlight->a};
        }
    }
    if (m.font_index) j["fi"] = *m.font_index;
    if (m.size && m.size->kind == LengthKind::Abs)
        j["sz"] = static_cast<double>(emuToPt(m.size->abs_emu));
    if (m.color) j["col"] = {m.color->r, m.color->g, m.color->b};
    if (m.letter_spacing && m.letter_spacing->kind == LengthKind::Abs)
        j["sp"] = static_cast<double>(emuToPt(m.letter_spacing->abs_emu));
    return j.dump();
}

/**
 * 把域原子的有效样式收成一份格式 run：effectiveFormatAtJson 的求交逻辑只读 FormatRun 的字段，
 * 域的 atom_style 与它一一对应，转换后走同一条求交代码。
 * @param st 域原子的有效样式
 * @return 同字段的格式 run（区间字段留默认，不参与比较）
 */
static FormatRun fieldFormatRun(const AtomStyle& st) {
    FormatRun r;
    r.font_index = st.font_index;
    r.size_pt = st.size_pt;
    r.weight = st.weight;
    r.italic = st.italic;
    r.underline = st.underline;
    r.underline_color = st.underline_color;
    r.strikeout = st.strikeout;
    r.vert_align = st.vert_align;
    r.highlight = st.highlight;
    r.color = st.color;
    r.letter_spacing = st.letter_spacing;
    return r;
}

std::string EditorEngine::effectiveFormatAtJson() const {
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    const Range sel = selection();
    // 读当前正在编辑的那条流：页眉页脚里的选区拿正文的块表去对，块号与格式全对不上。
    const std::vector<BlockSpec>& bs = impl_->activeContent().stream.full();
    if (bs.empty()) return j.dump();

    // 覆盖哪些 run：空选区就是落点那一处（取落点左边那个字，与"接着敲字沿用哪一份"
    //   同一个约定）；有选区就是整段区间覆盖到的每一个 run。
    std::vector<const FormatRun*> covered;
    std::vector<FormatRun> owned;       // effectiveRuns 是值返回，先接住再取地址
    std::vector<FormatRun> field_runs;  // 选区盖住的域原子的有效格式（指针进 covered，先预留）
    std::vector<std::vector<FormatRun>> all_runs;
    int p_lo = 0;
    int p_hi = 0;
    uint32_t cp_lo = 0;
    uint32_t cp_hi = 0;
    if (sel.empty()) {
        const FlowPos at = caret();
        const int block = impl_->caret_.blockForFlow(at);
        if (block < 0 || block >= static_cast<int>(bs.size())) return j.dump();
        p_lo = p_hi = block;
        const uint32_t len = static_cast<uint32_t>(bs[static_cast<size_t>(block)].cp_text.size());
        const uint32_t cp = static_cast<uint32_t>(impl_->caret_.cpAtFlow(at));
        cp_lo = cp > 0 ? cp - 1 : 0;
        cp_hi = std::min(cp_lo + 1, len);
        if (len == 0) cp_hi = 0;
    } else {
        const int a_block = impl_->caret_.blockForFlow(sel.begin());
        const int b_block = impl_->caret_.blockForFlow(sel.end());
        if (a_block < 0 || b_block < 0) return j.dump();
        p_lo = a_block;
        p_hi = b_block;
        cp_lo = static_cast<uint32_t>(impl_->caret_.cpAtFlow(sel.begin()));
        cp_hi = static_cast<uint32_t>(impl_->caret_.cpAtFlow(sel.end()));
    }
    all_runs.reserve(static_cast<size_t>(p_hi - p_lo + 1));
    // 域的流区间按当前这条内容流算：同一组流位置在正文与页眉里指不同的地方。
    const doc::FlowIndex field_idx(document(), FlowVisibility::Design,
                                   doc::storyRoot(document(), impl_->story_));
    for (int p = p_lo; p <= p_hi && p < static_cast<int>(bs.size()); ++p) {
        field_runs.reserve(field_runs.size() + bs[static_cast<size_t>(p)].objects.size());
    }
    for (int p = p_lo; p <= p_hi && p < static_cast<int>(bs.size()); ++p) {
        const BlockSpec& blk = bs[static_cast<size_t>(p)];
        all_runs.push_back(blk.effectiveRuns());
        const std::vector<FormatRun>& runs = all_runs.back();
        // 域是原子、不占码点：按节点在流里的那一位判选区覆盖，盖住就把它的有效格式
        //   收进求交名单（纯域段没有文本 run，不补这一步工具栏只能读到段落默认）。
        const size_t covered_before = covered.size();
        for (const InlineObject& o : blk.objects) {
            if (o.kind != InlineObjectKind::Atom || o.atom != InlineAtom::Field) continue;
            int f = 0;
            int e = 0;
            if (!field_idx.intervalOf(o.owner, &f, &e)) continue;
            bool hit = false;
            if (sel.empty()) {
                const FlowPos at = caret();
                hit = (at == f || at == e);
            } else {
                hit = (sel.begin() < e && sel.end() > f);
            }
            if (!hit) continue;
            field_runs.push_back(fieldFormatRun(o.atom_style));
            covered.push_back(&field_runs.back());
        }
        if (runs.empty()) continue;
        const uint32_t len = static_cast<uint32_t>(blk.cp_text.size());
        if (len == 0 && covered.size() > covered_before) continue;
        const uint32_t lo = (p == p_lo) ? cp_lo : 0;
        const uint32_t hi = (p == p_hi) ? cp_hi : len;
        if (p == p_lo && p == p_hi && sel.empty()) {
            // 空选区：只要落点那一个字所在的 run。
            for (const FormatRun& r : runs) {
                if (r.cp_begin <= lo && (lo < r.cp_end || len == 0)) {
                    covered.push_back(&r);
                    break;
                }
            }
            if (covered.empty()) covered.push_back(&runs.back());
            continue;
        }
        if (hi <= lo) continue;  // 空段里没有可读的字
        for (const FormatRun& r : runs) {
            if (r.cp_end <= lo || r.cp_begin >= hi) continue;
            covered.push_back(&r);
        }
    }
    if (covered.empty()) {
        // 选区只落在段落标记上（这一段的字一个都没覆盖到）：报这一段的第一个 run ——
        //   与"在这一段里接着敲字会用哪一份"一致。
        for (const std::vector<FormatRun>& runs : all_runs) {
            if (!runs.empty()) {
                covered.push_back(&runs.front());
                break;
            }
        }
        if (covered.empty()) return j.dump();
    }

    // 逐项求交：选区里只要有一种值不同，这一项就不报（缺席 = 没有统一的值）。
    //   这正是字处理软件的行为 —— 跨出一种格式，那个按钮就灭掉；同一套规则左右对称，
    //   与"从哪一头开始划"无关。
    const FormatRun* f0 = covered.front();
    bool same_b = true;
    bool same_i = true;
    bool same_u = true;
    bool same_uc = true;
    bool same_s = true;
    bool same_va = true;
    bool same_hl = true;
    bool same_fi = true;
    bool same_sz = true;
    bool same_col = true;
    bool same_sp = true;
    for (const FormatRun* r : covered) {
        if ((r->weight >= 600.0f) != (f0->weight >= 600.0f)) same_b = false;
        if (r->italic != f0->italic) same_i = false;
        if (r->underline != f0->underline) same_u = false;
        if (!(r->underline_color == f0->underline_color)) same_uc = false;
        if (r->strikeout != f0->strikeout) same_s = false;
        if (r->vert_align != f0->vert_align) same_va = false;
        if (!(r->highlight == f0->highlight)) same_hl = false;
        if (r->font_index != f0->font_index) same_fi = false;
        if (r->size_pt != f0->size_pt) same_sz = false;
        if (!(r->color == f0->color)) same_col = false;
        if (r->letter_spacing != f0->letter_spacing) same_sp = false;
    }
    // 加粗没有独立字段，它是可变字体的 wght 轴：写入那一侧 true 落成 700。
    //   600 及以上算粗（半粗也读作粗），这样"样式层设了 semi-bold"不会被报成不粗。
    if (same_b) j["b"] = f0->weight >= 600.0f;
    if (same_i) j["i"] = f0->italic;
    if (same_u) j["u"] = underlineKindName(f0->underline);
    if (same_uc) {
        if (f0->underline_color.a == 0) {
            j["uc"] = nullptr;
        } else if (f0->underline_color.a == 255) {
            j["uc"] = {f0->underline_color.r, f0->underline_color.g, f0->underline_color.b};
        } else {
            j["uc"] = {f0->underline_color.r, f0->underline_color.g, f0->underline_color.b,
                       f0->underline_color.a};
        }
    }
    if (same_s) j["s"] = f0->strikeout;
    if (same_va) {
        j["va"] = f0->vert_align == GlyphVertAlign::Superscript
                      ? "superscript"
                      : (f0->vert_align == GlyphVertAlign::Subscript ? "subscript" : "normal");
    }
    if (same_hl) {
        if (f0->highlight.a == 0) {
            j["hl"] = nullptr;
        } else if (f0->highlight.a == 255) {
            j["hl"] = {f0->highlight.r, f0->highlight.g, f0->highlight.b};
        } else {
            j["hl"] = {f0->highlight.r, f0->highlight.g, f0->highlight.b, f0->highlight.a};
        }
    }
    if (same_fi) j["fi"] = f0->font_index;
    if (same_sz) j["sz"] = static_cast<double>(f0->size_pt);
    if (same_col) j["col"] = {f0->color.r, f0->color.g, f0->color.b};
    if (same_sp) j["sp"] = static_cast<double>(f0->letter_spacing);
    return j.dump();
}

std::string EditorEngine::paraFormatAtJson() const {
    if (!impl_->session_) return "{}";
    const ParaFormatPatch p = impl_->edit_.paraFormatAtCaret();
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    if (p.font_index) j["fi"] = *p.font_index;
    if (p.size && p.size->kind == LengthKind::Abs)
        j["sz"] = static_cast<double>(emuToPt(p.size->abs_emu));
    if (p.line_rule) j["lr"] = lineSpacingRuleName(*p.line_rule);
    if (p.line_240) j["lf"] = *p.line_240;
    if (p.line_exact && p.line_exact->kind == LengthKind::Abs)
        j["lx"] = static_cast<double>(emuToPt(p.line_exact->abs_emu));
    if (p.space_before && p.space_before->kind == LengthKind::Abs)
        j["sb"] = static_cast<double>(emuToPt(p.space_before->abs_emu));
    if (p.space_after && p.space_after->kind == LengthKind::Abs)
        j["sa"] = static_cast<double>(emuToPt(p.space_after->abs_emu));
    if (p.page_break_before) j["pbb"] = *p.page_break_before;
    if (p.align) j["al"] = paraAlignName(*p.align);
    if (p.heading) j["hd"] = *p.heading;
    if (p.list) j["li"] = listStyleName(*p.list);
    if (p.list_level) j["ll"] = *p.list_level;
    if (p.list_start) j["lst"] = *p.list_start;
    if (p.tab_stops) {
        nlohmann::ordered_json arr = nlohmann::ordered_json::array();
        for (const TabStop& t : *p.tab_stops) {
            if (t.pos.kind != LengthKind::Abs) continue;
            nlohmann::ordered_json item = nlohmann::ordered_json::object();
            item["p"] = static_cast<double>(emuToPt(t.pos.abs_emu));
            item["a"] = tabAlignName(t.align);
            arr.push_back(std::move(item));
        }
        j["tbs"] = std::move(arr);
    }
    return j.dump();
}

std::string EditorEngine::outlineJson() const {
    // 目录只收正文顶层的标题段：取正文流而不是当前活动流，表格格内的段落排除在外。
    const std::vector<BlockSpec>& blocks = impl_->body_.stream.full();
    const std::vector<BlockEntry>& entries = impl_->body_.stream.entries();
    std::vector<char> in_table(blocks.size(), 0);
    for (const LayoutTable& table : impl_->body_.tables) {
        for (const LayoutCell& cell : table.cells) {
            const int lo = std::max(0, cell.first_block);
            const int hi =
                std::min(static_cast<int>(blocks.size()), cell.first_block + cell.block_count);
            for (int b = lo; b < hi; ++b) in_table[static_cast<size_t>(b)] = 1;
        }
    }
    nlohmann::ordered_json out = nlohmann::ordered_json::array();
    for (size_t i = 0; i < blocks.size(); ++i) {
        const BlockSpec& b = blocks[i];
        if (b.heading < 1 || b.heading > kMaxHeadingLevel) continue;
        if (in_table[i] != 0) continue;
        nlohmann::ordered_json item = nlohmann::ordered_json::object();
        item["level"] = b.heading;
        item["text"] = b.textUtf8();
        item["pos"] = (i < entries.size()) ? entries[i].flow : 0;
        int page = 0;
        const std::vector<int>& lines = impl_->body_.layout.linesOfBlock(static_cast<int>(i));
        if (!lines.empty()) {
            page = impl_->body_.layout.lines[static_cast<size_t>(lines[0])].page;
        }
        item["page"] = page;
        out.push_back(std::move(item));
    }
    return out.dump();
}

const doc::Doc& EditorEngine::document() const {
    static const doc::Doc kEmpty;
    return impl_->session_ ? impl_->session_->doc() : kEmpty;
}

std::string EditorEngine::paragraphText(int para) const {
    const std::vector<BlockSpec>& bs = blocks();
    if (para < 0 || para >= static_cast<int>(bs.size())) return std::string();
    return bs[static_cast<size_t>(para)].textUtf8();
}

std::string EditorEngine::textAll() const { return blocksText(blocks()); }

FlowVisibility EditorEngine::flowVisibility() const {
    // 隐藏控件的可见性口径与投影同一处取值：文档模式是设计态（隐藏的照常参与流，
    //   否则作者没法把它选中改回来），表单与只读是呈现态（整棵摘除、不占流位置）。
    return (impl_->mode_ == EditMode::Document) ? FlowVisibility::Design : FlowVisibility::Display;
}

void EditorEngine::rebuildProjection(const doc::BlockDamage* dmg) {
    // 视图先摆好：下面这一段就要用位置解析（落基、控件导出），而它读的是视图。
    //   容器都是成员、不换对象，所以地址现在取和最后取一样。
    // 块流要换内容：上一轮那份筛过的对象表已经对不上了，先作废。下一次排版会按
    //   新的名单重筛（见 syncInlineObjects），在那之前读的都是全量那份。
    impl_->body_.stream.setFilter(false);
    refreshViews();
    // 落基读数按旧基读：下面就要把块流换成本轮投影的结果，换完旧起点就没了。
    const CaretRebase rebase = readCaretRebase();
    impl_->edit_stats_.rebuild_path = 0;
    impl_->edit_stats_.rebuild_reject = 0;
    const FlowVisibility vis = flowVisibility();
    const auto t_compile0 = Clock::now();
    // 增量投影：块流既是上一轮的块流、也是这一轮的输出 —— 没变的块原地不动
    //   （不重算、不拷贝），只有损伤区间那一段被新物化的块替换。派生量与内容起点
    //   由 BlockStream 在同一步里对齐（见 BlockStream::project）。
    doc::Projection res = impl_->body_.stream.project(
        document(), impl_->sheet_, doc::ViewParams{vis},
        impl_->block_history_.keys.empty() ? nullptr : &impl_->block_history_, dmg);
    impl_->edit_stats_.rebuild_reused = res.reused;
    impl_->block_history_.style_version = res.style_version;
    impl_->block_history_.keys = std::move(res.keys);
    impl_->body_.tables = std::move(res.tables);
    impl_->body_.slots = std::move(res.slots);
    {
        // 浮动图这一列变了就整篇重排：它影响的是"从这里往后的每一行"，
        //   而且 from→empty 那一档（从浮动改回行内）连增量起点都无从谈起。
        std::vector<LayoutFloat> next = std::move(res.floats);
        if (!(next == impl_->body_.floats)) markAllLayoutDirty();
        impl_->body_.floats = std::move(next);
    }
    impl_->edit_stats_.rebuild_projection_ms = msSince(t_compile0);
    impl_->body_.structure.control_spans = std::move(res.controls);
    finishRebuildProjection(vis, rebase);
}

EditorEngine::CaretRebase EditorEngine::readCaretRebase() const {
    const CaretResolver& caret = impl_->caret_;
    CaretRebase out;
    out.focus_para = caret.caretBlock();
    out.focus_rel = caret.caretRel();
    out.anchor_para = caret.blockForFlow(caret.selection().anchor);
    out.anchor_rel = caret.relForFlow(caret.selection().anchor);
    return out;
}

void EditorEngine::finishRebuildProjection(FlowVisibility vis, const CaretRebase& rebase) {
    const auto t_index0 = Clock::now();
    // 流索引与块起点一起重建：两者是同一份文档的两种说法，分两次建就会出现
    //   "块按新树、流位置按旧树"的错配，而那种错配只表现为光标落偏一个字，很难查。
    //   块起点本身不再由这一侧推算 —— 投影走树时已经连同内容一起数出来了（见下面）。
    impl_->body_.flow.emplace(document(), vis);
    impl_->edit_stats_.rebuild_flow_ms = msSince(t_index0);
    const auto t_pos0 = Clock::now();

    // 光标与块起点是同一套坐标的两半，所以重建块起点时必须一起重算光标：光标存的是全局
    //   流位置，而这个下标只有配上块起点（每条记录的 flow）才读得出"段与段内位置"。基一换，
    //   光标的数字没变、含义却变了 —— 前面某一段变长之后，它会静默漂到相邻位置。
    //   重算按"段内位置"落基而不是保留绝对下标：光标此刻的语义是"停在这一段内容的这个流
    //   位置上"，段落内容变了它该跟着文本走。编辑之后真正的跟随由事务的位置映射负责，
    //   这条只保证"基换过之后读数仍然自洽"。
    //   四个读数由调用方按旧基取好传进来（readCaretRebase）：在这里现取的话，新起点
    //   已经在位，读出来的是"新基上的同一个数字"，等于没落基。
    //   选区落地之后 anchor 也要跟着落基：它现在是一个真位置，只落 focus 会把它收成空选区
    //   （症状是"Shift 扩展之后来一次重编译，选区就没了"）。
    // 绝对位置在这里由局部量累加出来：投影给的 span（本块几位）与 gap（前面那道边界几位）。
    //   没有"第二遍算法"要调和，也就没有两处 max —— 表格的格边界是 gap=2 这个事实，
    //   而不是"两个读数取较大值"得出的结论。（前缀和在 BlockStream::project 里算。）
    // 新基写完了才落基（见上面那段说明）。两端一起落。
    impl_->caret_.rebaseSelection(rebase.anchor_para, rebase.anchor_rel, rebase.focus_para,
                                  rebase.focus_rel);

    impl_->edit_stats_.rebuild_flowpos_ms = msSince(t_pos0);
    const auto t_copy0 = Clock::now();
    impl_->edit_stats_.rebuild_copy_ms = msSince(t_copy0);
    const auto t_ctl0 = Clock::now();
    impl_->controls_dropped_ = exportControls(impl_->body_.structure.control_spans);
    rebuildStructureIndex();
    impl_->edit_stats_.rebuild_controls_ms = msSince(t_ctl0);

    // 文档规模在产生处发布：它由这一轮的块流与控件集合决定，与"有没有呈现过"无关。
    //   挂在呈现上时，撤销之后不呈现就读到旧规模 —— 而这个读数正是宿主判断滚动条与
    //   页数的输入。段数按全量块流给：聚焦档下可见块更少，但它不是"文档有多少段"。
    impl_->edit_stats_.total_paragraphs = static_cast<int>(impl_->body_.stream.full().size());
    impl_->edit_stats_.doc_codepoints = documentCodepoints();
    impl_->edit_stats_.word_count = documentWordCount();
    impl_->edit_stats_.control_count = impl_->body_.controls.size();
}

int EditorEngine::caretSide() const { return impl_->caret_.caretSide(); }

int EditorEngine::caretFieldHint() const { return impl_->caret_.caretFieldHint(); }

bool EditorEngine::activePageRef(float y_pt_doc, int* page, float* local_y) const {
    const PageRef ref = pageRefAt(y_pt_doc, impl_->pageGeometry());
    if (!ref.in_page) return false;
    if (!impl_->story_.isBody()) {
        if (ref.page != impl_->story_page_) return false;
        if (page != nullptr) *page = ref.page;
        // 片段的坐标从 0 起排：页内磅要退回落页位移才是片段坐标。
        if (local_y != nullptr) *local_y = ref.local_pt - impl_->activeDyPt();
        return true;
    }
    if (page != nullptr) *page = ref.page;
    if (local_y != nullptr) *local_y = ref.local_pt;
    return true;
}

FlowPos EditorEngine::blockFlowStart(int para) const {
    const std::vector<BlockEntry>& entries = impl_->activeContent().stream.entries();
    if (para < 0 || para >= static_cast<int>(entries.size())) return 0;
    return entries[static_cast<size_t>(para)].flow;
}

int EditorEngine::blockFlowSpan(int para) const {
    const std::vector<BlockEntry>& entries = impl_->activeContent().stream.entries();
    if (para < 0 || para >= static_cast<int>(entries.size())) return 0;
    return entries[static_cast<size_t>(para)].extent.span;
}

/**
 * 从投影给出的跨度建控件集合。
 *
 * 正文与页眉页脚共用一份实现（StoryContent::buildControls）：复制一份到片段那边，等于把
 * "第几个字段"的编号规则维护成两处，而两处一旦分叉，界面上只表现为"某个字段锁不住"。
 */
int EditorEngine::exportControls(const std::vector<doc::ControlSpan>& spans) {
    return impl_->body_.buildControls(spans);
}

/**
 * 把两份视图摆给它们各自的类：位置解析读 PositionView，命令层读 EditView。
 *
 * 视图里存的是这些容器的地址，而容器都是引擎的成员、不换对象，所以摆一次之后地址一直有效；
 * 四个收口点（init / setDocument / 重建之后 / 重排之后）各摆一次是保守做法。文档本身是
 * session_ 的成员，换修订只换内容、不换对象 —— 地址同样稳定。
 *
 * 每个视图声明哪些字段，就是那个组件允许读的范围：渲染只要几样，光标解析不拿写口，命令层
 * 才有 host。内容的权威只有一份，就是引擎的这些成员，视图一个字节都不拷。
 */
void EditorEngine::refreshViews() {
    const doc::StoryId story = impl_->story_;
    const HfFragment* frag = impl_->fragmentOf(story);
    // 一条流一份产物，视图只认"指哪一份"：正文指 body_，页眉页脚指那组片段的 content。
    //   没有第二套表 —— 片段若缺某张表，"缺"这件事在这里没有地方可以表达。
    const StoryContent& c = frag == nullptr ? impl_->body_ : frag->content;
    PositionView v;
    v.stream = &c.stream;
    v.flow = &c.flow;
    v.control_node_ids = &c.control_node_ids;
    v.structure = &c.structure;
    v.owner_index = &c.owner_index;
    v.layout = &c.layout;
    EditView e;
    e.tables = &c.tables;
    e.controls = &c.controls;
    e.structure = &c.structure;
    e.control_node_ids = &c.control_node_ids;
    if (frag != nullptr) {
        // 片段的坐标从 0 起排、整条流落在钉住的那一页上：位移与页号在光标与反白的
        //   收口处统一加上去。
        v.origin_y = frag->dy_pt;
        v.pinned_page = impl_->story_page_;
    }
    impl_->caret_.setView(v);
    impl_->control_geometry_.bind(&c.controls, &c.layout, &c.owner_index, &impl_->caret_);
    impl_->caret_.setCaretWidthPt(impl_->cfg_.caret_width_pt);

    e.host = impl_.get();
    e.doc = &document();
    e.caret = &impl_->caret_;
    e.flow = v.flow;
    e.stream = v.stream;
    e.mode = &impl_->mode_;
    e.tab_spaces = &impl_->cfg_.tab_spaces;
    e.rejections = &impl_->rejections_;
    e.story = story;
    impl_->edit_.setView(e);
}

/**
 * 撤销上限：配置里的 0 表示"不限制"，而会话层的 0 表示"不留历史"。两者不能直接对应，
 * 所以在这里换成一个足够大的数 —— 0 的语义属于对外约定，不该为了内部实现改掉。
 */
int EditorEngine::undoLimit() const {
    return impl_->cfg_.undo_limit > 0 ? impl_->cfg_.undo_limit : 1000000;
}

bool EditorEngine::restoreFromSession(bool redo) {
    if (!impl_->loaded_ || !impl_->session_) return false;
    const int plan_before = bracketPlanId();
    // 撤销/重做不改"选中的是哪张图"：改尺寸那一步撤销回去，图仍该是选中的。恢复选区
    //   那一步会清掉图片选中，所以这里先记下、最后一处放回去。
    const NodeId image_before = impl_->image_sel_;
    clearImageResizePreview();
    doc::SelectionSnapshot restored_selection;
    doc::Damage dmg;
    const bool swapped = redo ? impl_->session_.redo(&restored_selection, &dmg, flowVisibility())
                              : impl_->session_.undo(&restored_selection, &dmg, flowVisibility());
    if (!swapped) return false;
    rebuildProjection(&dmg.range);
    // 换到哪一段由损伤区间回答：两份修订一减就是它，不必整篇重排。
    markLayoutDirtyForDamage(dmg.range);
    // 撤销/重做可能整组撤掉页眉页脚，也可能把落点换回另一条流。位置只在它自己那条流里
    //   有意义，所以先按新修订重建片段，再决定光标属于哪条流，最后才摆两端。
    refreshHeaderFooter();
    const auto alive = [&](doc::StoryId s) {
        return s.isBody() || doc::storyRoot(document(), s) != kInvalidNodeId;
    };
    if (!alive(impl_->story_)) {
        // 正在编辑的那条流被撤销掉了：退回正文，并把正文那一槽光标放回来。
        const int slot = doc::storySlot(impl_->story_);
        impl_->story_ = doc::bodyStory();
        impl_->caret_ = impl_->caret_stash_[0];
        if (slot > 0) impl_->caret_stash_[slot] = CaretResolver{};
        refreshViews();
    }
    if (alive(restored_selection.story) && restored_selection.story != impl_->story_) {
        impl_->setStory(restored_selection.story);
    } else {
        // 片段内容换过：落页位移与流索引都变了，视图要重绑。
        refreshViews();
    }
    // 恢复的是整个区间，不是只看焦点端：换修订前那一对快照本来就是 Range。
    setSelection(Range{restored_selection.anchor, restored_selection.focus});
    restoreImageSelection(image_before);
    // 换修订可能把"有没有控件"整体改掉（换回上一个控件被删/被加的版本），那样占位
    //   集合整个翻转，而损伤区间只报块内容 —— 计划变了就整体重排。
    if (bracketPlanId() != plan_before) markLayoutDirtyForBrackets();
    // 纸张是文档的派生值，跟着修订一起回退。
    if (adoptPageFromDocument()) markAllLayoutDirty();
    return true;
}

EditOutcome EditorEngine::undo() {
    if (!restoreFromSession(false)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::redo() {
    if (!restoreFromSession(true)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

int EditorEngine::undoDepth() const { return impl_->session_ ? impl_->session_->undoDepth() : 0; }

size_t EditorEngine::frameBytes() const {
    // 尺寸是算出来的，不是"拼出来之后数一数"。这一条是给 statsJson 用的：它每一份状态
    //   都带这个数，而拼一次窗口拼图（2000 段 / 6 页窗口在 dpr 2 下实测 83 MB）比
    //   整个呈现还贵。问大小就只剩两次乘法。
    return static_cast<size_t>(frameWidth()) * static_cast<size_t>(frameHeight()) * 4u;
}

int EditorEngine::frameHeight() const {
    const int step = pagePxHeight() + pageGapPx();
    return std::max(1, impl_->win_page_count_) * step;
}

/**
 * 这个码点算不算空白。
 *
 * 只收"排版上确实只是间隔"的那一批：ASCII 空白、Unicode 的 Space_Separator、行段分隔符。
 * 宽字符（全角空格 3000）必须在内 —— 中文稿里它是人按空格打出来的。
 * @param cp 码点
 * @return true = 不计入字数
 */
static bool isSpaceCodepoint(uint32_t cp) {
    if (cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D || cp == 0x20)
        return true;
    if (cp == 0x85 || cp == 0xA0 || cp == 0x1680) return true;
    if (cp >= 0x2000 && cp <= 0x200A) return true;
    if (cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000) return true;
    return false;
}

size_t EditorEngine::documentWordCount() const {
    size_t n = 0;
    // 与 documentCodepoints 同一条口径：按全量块流数，不受聚焦档的可见块影响。
    for (const BlockSpec& b : impl_->body_.stream.full()) {
        for (const uint32_t cp : b.cp_text) {
            if (!isSpaceCodepoint(cp)) ++n;
        }
    }
    return n;
}

size_t EditorEngine::documentCodepoints() const {
    size_t n = 0;
    // 按全量块流数：这是文档的码点数，不是"当前可见的码点数"。聚焦档下 blocks()
    //   是一份筛过的副本，用它会让同一个文档在有、无聚焦时给出两个规模。
    for (const BlockSpec& b : impl_->body_.stream.full()) n += b.cp_text.size();
    return n;
}

/**
 * 光标：位置设置、字素簇吸附与光标矩形查询。
 */

bool EditorEngine::caretRectPt(Rect* out) const { return impl_->caret_.caretRectPt(out); }

bool EditorEngine::caretRectFor(const Position& pos, int* page_out, Rect* out) const {
    return impl_->caret_.caretRectFor(pos, page_out, out);
}

/**
 * 光标矩形（页内像素）。窗口偏移由宿主按 (页号 x 步距) 自己加 —— 引擎这一侧只认页内坐标，
 * 于是同一个光标在窗口挪动前后给出的是同一个矩形。
 */
Rect EditorEngine::caretRectPx(int* page) const {
    int p = 0;
    Rect r{};
    if (page != nullptr) *page = -1;
    if (!impl_->caret_.caretRectFor(caret(), &p, &r)) return Rect{};
    Rect px;
    // 光标是细线：横向按最近像素格取整。走 rectPtToPx 的左 floor 右 ceil，0.5 磅会算成
    //   1 或 2 个像素，宽度随落点的小数部分跳。
    thinRectPtToPx(r, impl_->cfg_.density, &px);
    if (page != nullptr) *page = p;
    return px;
}

bool EditorEngine::caretVertical() const { return impl_->caret_.caretVertical(); }

bool EditorEngine::caretBlockReversed() const { return impl_->caret_.caretBlockReversed(); }

std::vector<PageRect> EditorEngine::selectionRects() const {
    return impl_->caret_.selectionRects();
}

/**
 * 当前视口窗口内的选区矩形（视口没钉过时退化成整篇）。
 */
std::vector<PageRect> EditorEngine::selectionRectsVisible() const {
    if (impl_->vp_count_ <= 0) return selectionRects();
    return selectionRectsIn(impl_->vp_first_page_, impl_->vp_count_);
}

std::vector<PageRect> EditorEngine::selectionRectsIn(int first_page, int count) const {
    return impl_->caret_.selectionRectsIn(first_page, count);
}

/**
 * 选区矩形（页内像素坐标）。与 caretRectPx 同一套换算（走 rectPtToPx），但宽高不为正的
 * （空行的那个插入点）在这里丢掉 —— 画不出来。页号随矩形一起给出，落点由读的一方
 * 按 (页号 x 步距) 加。
 */
std::vector<PageRect> EditorEngine::selectionRectsPxIn(int first_page, int count) const {
    std::vector<PageRect> out;
    const std::vector<PageRect> prs = selectionRectsIn(first_page, count);
    if (prs.empty()) return out;
    const float density = impl_->cfg_.density;
    out.reserve(prs.size());
    for (const PageRect& pr : prs) {
        PageRect px;
        px.page = pr.page;
        if (!rectPtToPx(pr.r_pt, density, false, &px.r_pt)) continue;
        out.push_back(px);
    }
    return out;
}

FlowPos EditorEngine::caret() const { return impl_->caret_.caret(); }

/**
 * 摆一次落点并按新括号计划收口（扩展时再重算整格粒度）。
 *
 * @param flow 目标流位置
 * @param extend true = 只搬焦点端
 * @param line_aff 行别（-1 = 按位置推）
 */
bool EditorEngine::placeCaretAtFlow(FlowPos flow, bool extend, int line_aff) {
    if (!impl_->loaded_ || !impl_->body_.flow.has_value()) return false;
    // 光标一动就说明用户在选文字，图片选区（对象选区）随之作废：两套选区同时存在，
    //   "按删除键删的是哪一段"就没有答案。
    impl_->image_sel_ = kInvalidNodeId;
    const int plan_before = bracketPlanId();
    if (!impl_->caret_.setPosition(Position{flow, line_aff}, /*collapse=*/!extend)) {
        return false;
    }
    relayoutIfBracketPlanChanged(plan_before);
    // 落点换了，粒度跟着重算 —— 扩展跨过格边界就整格，回到同一格就退回文字。
    //   定位（非扩展）不吸附：一次点击落在字上是文字光标，清空由 setPosition 自己做。
    if (extend) syncCellSelection();
    return true;
}

/**
 * 选区变了之后重算整格覆盖：每张被选中的表各自贡献一批格。
 *
 * 不能要求"两端在同一张表"：选区从表外拖进来、或一次跨过好几张表时，那一张表里的格
 * 照样要整格反白、整表被盖住时也要连表一起删。要求同表的结果是这种选区只能按文字选，
 * 表里那一块反白只盖住字，删除时表框留在原地。
 *
 * 每张表的覆盖按"两端格的行列包络"算：从表外拖进来时，与选区相交的第一格就是这一端，
 * 于是部分覆盖也整格铺 —— 与 Word 同一条。焦点那一张表的矩形另存一份给读数用；
 * 焦点在表外时插入点不钉住，光标留在用户松手的那一处。
 */
void EditorEngine::syncCellSelection() {
    const Range sel = impl_->caret_.rawSelection();
    if (sel.empty()) {
        impl_->caret_.clearCellRange();
        return;
    }
    const StoryContent& content = impl_->activeContent();
    const int n_blocks = static_cast<int>(content.stream.full().size());
    if (n_blocks <= 0) {
        impl_->caret_.clearCellRange();
        return;
    }
    int lo_block = blockForFlow(sel.begin());
    int hi_block = blockForFlow(sel.end());
    // 反向拖选（焦点在锚点之前）时两端是倒的：区间按小在前排，焦点格另算 —— 焦点端的
    //   位置本来就从 sel.focus 取，这里只把区间摆正，方向一点也不丢。
    if (lo_block > hi_block) std::swap(lo_block, hi_block);
    const CellIndex& cells = cellIndex();
    // 末端正好压在块首时那一段一个字符都没选中：收回到上一块。
    //   跨到另一格时不收：空格只有一个落点，指到哪一格就是哪一格，收回去会让整格选区
    //   少一行或少一列（"选到右下角那一格"变成"选到左上角"）。
    if (hi_block > 0 && sel.end() == blockFlowStart(hi_block)) {
        const CellNode* last = cells.nodeAt(hi_block);
        const CellNode* prev = cells.nodeAt(hi_block - 1);
        const bool same_cell = (last == nullptr && prev == nullptr) ||
                               (last != nullptr && prev != nullptr && last->table == prev->table &&
                                last->cell == prev->cell);
        if (same_cell) --hi_block;
    }
    if (lo_block < 0) lo_block = 0;
    if (hi_block >= n_blocks) hi_block = n_blocks - 1;
    if (hi_block < lo_block) {
        impl_->caret_.clearCellRange();
        return;
    }

    const int focus_block = blockForFlow(sel.focus);
    // 两端落在同一格里是文字选区，不是整格：格内拖选/双击选词都走这一条。
    //   这不是"粗细两档"的退让 —— 整格是另一条操作线（见 selectionIsCell 的说明）。
    const CellNode* na = cells.nodeAt(lo_block);
    const CellNode* nb = cells.nodeAt(hi_block);
    if (na != nullptr && nb != nullptr && na->table == nb->table && na->cell == nb->cell) {
        impl_->caret_.clearCellRange();
        return;
    }
    std::vector<CaretResolver::CellBlocks> picked;
    CellRange focus_range;
    FlowPos caret_flow = -1;
    bool focus_done = false;

    for (int ti = 0; ti < static_cast<int>(content.tables.size()); ++ti) {
        const TableSpan& span = cells.spans[static_cast<size_t>(ti)];
        if (span.first_block < 0 || span.last_block < 0) continue;
        if (span.last_block < lo_block || span.first_block > hi_block) continue;
        const int a = std::max(lo_block, span.first_block);
        const int b = std::min(hi_block, span.last_block);
        const CellNode* ca = cells.nodeAt(a);
        const CellNode* cb = cells.nodeAt(b);
        if (ca == nullptr || cb == nullptr || ca->table != ti || cb->table != ti) continue;

        CellRange range;
        range.table = content.tables[static_cast<size_t>(ti)].handle;
        range.r0 = std::min(ca->slot.row, cb->slot.row);
        range.r1 = std::max(ca->slot.row + ca->row_span - 1, cb->slot.row + cb->row_span - 1);
        range.c0 = std::min(ca->slot.col, cb->slot.col);
        range.c1 = std::max(ca->slot.col + ca->col_span - 1, cb->slot.col + cb->col_span - 1);
        // 焦点格取自焦点端那一格，不取区间右端：反向拖选（从右下拖回左上）时右端是锚点，
        //   拿它当焦点，插入点就会落在用户起手的那一格上。
        const CellNode* cf = cells.nodeAt(focus_block);
        const CellNode* pin = (cf != nullptr && cf->table == ti) ? cf : cb;
        range.focus_row = pin->slot.row;
        range.focus_cell = pin->slot.col;

        FlowPos cell_caret = -1;
        const int got = impl_->caret_.cellsInRange(range, cells, &picked, &cell_caret);
        if (got <= 0) continue;
        if (!focus_done && focus_block >= span.first_block && focus_block <= span.last_block) {
            focus_range = range;
            caret_flow = cell_caret;
            focus_done = true;
        }
        if (!focus_done) focus_range = range;  // 焦点在表外：读数退回最后一张被选中的表
    }

    if (picked.empty()) {
        impl_->caret_.clearCellRange();
        return;
    }
    impl_->caret_.setCellCoverage(std::move(picked), focus_range, caret_flow);
}

/**
 * 程序化定位：把光标摆到这个流位置（不夹屏障）。
 *
 * 与 setCaretAtPosition 的差别只有一处：这里不夹"用户点不到的地方"。宿主恢复光标、
 *   属性面板把光标停进只读字段，走的都是这条路。
 *
 * @param p 目标位置（流位置 + 行别）
 * @return false = 没有可写的位置（未装载、没有流）
 */
bool EditorEngine::setCaretAtPositionPlain(const Position& p) {
    return placeCaretAtFlow(p.flow, /*extend=*/false, p.affinity);
}

/**
 * 把拖选按下时记下的锚端补回去（见 setCaretAtPosition）。
 *
 * 锚端与焦点端是两件事：表单模式下焦点端会被夹回可编辑的字段，锚端不受这一夹 ——
 *   从选择类的标签上按下往右拖，选区就该从那个字开始，而不是从控件边界开始。
 * 待定值只在按下之后的第一次搬运用一次；它已经不在控件内容里（内容被改短了）就丢掉。
 */
void EditorEngine::applyDragAnchor() {
    if (impl_->drag_anchor_ < 0) return;
    const FlowPos anchor = impl_->drag_anchor_;
    impl_->drag_anchor_ = -1;
    if (!barrierAtFlow(anchor)) return;
    impl_->caret_.setAnchorAtFlow(anchor);
}

/**
 * 按 Position 落点或扩展：定位与拖选的唯一实现。
 *
 * 两条不变量与点击那一路逐字对齐。定位夹屏障、并记下待定的拖选锚，否则程序化落点能停进
 *   只读字段而点同一处停不进去；扩展不夹屏障、但要重算整格粒度（见 syncCellSelection）。
 * 括号占位会改行宽，落点跨过控件边界时括号计划会变，所以排版之后要按新槽宽再落一次：
 *   只落一次的话，那次落点按旧槽宽算出的段内位置会停到相邻的槽上。
 */
bool EditorEngine::setCaretAtPosition(const Position& p, bool extend) {
    if (!impl_->loaded_ || !impl_->body_.flow.has_value()) return false;
    impl_->image_sel_ = kInvalidNodeId;
    const FlowPos before = caretFlowPos();
    if (extend) applyDragAnchor();
    const int plan_before = bracketPlanId();
    if (!impl_->caret_.setPosition(p, /*collapse=*/!extend)) return false;
    relayoutIfBracketPlanChanged(plan_before);
    if (!impl_->caret_.setPosition(p, /*collapse=*/!extend)) return false;
    if (extend) {
        syncCellSelection();
        return true;
    }
    const FlowPos pressed = caretFlowPos();
    const bool in_barrier = barrierAtFlow(pressed);
    confineCaret(before);
    if (in_barrier) impl_->drag_anchor_ = pressed;
    return true;
}

TextSelection EditorEngine::selectionPositions() const {
    return impl_->caret_.selectionPositions();
}

EditOutcome EditorEngine::setSelectionPositions(const TextSelection& s) {
    impl_->image_sel_ = kInvalidNodeId;
    if (!impl_->caret_.setSelectionPositions(s)) return {};
    // 整格粒度与拖选同一条：端点落在格内、跨出格、跨过表，都要按新选区重算一次。
    //   不在这里同步，公开面的 select() 就绕过了整格吸附 —— 同一份选区，拖出来是整格、
    //   程序化设出来是文字选区，后面合并与拆分读到的就不是一回事。
    syncCellSelection();
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::setSelection(Range r) {
    impl_->image_sel_ = kInvalidNodeId;
    if (!impl_->caret_.setSelection(r)) return {};
    // 整格粒度是选区的投影，不是另一份状态：任何入口改了两端都要重算一次。
    //   撤销/重做恢复的就是这条路径，漏掉它时"整表删掉再撤销"会退回文字粒度。
    syncCellSelection();
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::clearSelection() {
    impl_->image_sel_ = kInvalidNodeId;
    impl_->caret_.clearSelection();
    // 取消选区不改排版，只把反白擦掉。
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::selectAll() {
    impl_->image_sel_ = kInvalidNodeId;
    if (!impl_->caret_.selectAll()) return {};
    return {true, Present::Repaint, {}};
}

/**
 * 选中这个位置所在的那一格。
 *
 * 格的身份是它占的块区间（块号是数组下标），不是流区间 —— 空格的内容长度为 0，
 * 流区间退化成一个点，与下一格的第一段共用同一个流位置（见 CaretResolver::CellBlocks）。
 */
EditOutcome EditorEngine::selectCellAtFlow(FlowPos flow) {
    if (!impl_->loaded_ || !impl_->activeContent().flow.has_value()) return {};
    const int para = impl_->caret_.blockForFlow(flow);
    const LayoutTable* ta = nullptr;
    const LayoutCell* c = layoutCellAt(para, &ta);
    if (c == nullptr || ta == nullptr || c->block_count <= 0) return {};
    const int first = c->first_block;
    const int last_b = first + c->block_count - 1;
    if (first < 0 || last_b >= static_cast<int>(impl_->activeContent().stream.entries().size())) {
        return {};
    }
    // 插入点钉在这一格的末尾（整格选区的光标不跟鼠标走）。
    const FlowPos prev_lo = blockFlowStart(first);
    const FlowPos caret_flow = impl_->caret_.blockEnd(last_b);
    // 离散动作（单击边距带、三击）要把两端也落到这一格上：拖选那条路不能这么做
    //   （锚点要留着，往回拖才退得回文字选区），所以吸附由这里做而不是 setCellRange。
    if (!impl_->caret_.setSelection(Range{prev_lo, caret_flow})) return {};
    CellRange range;
    range.table = ta->handle;
    range.r0 = range.r1 = c->row;
    range.c0 = range.c1 = c->cell;
    range.focus_row = c->row;
    range.focus_cell = c->cell;
    if (!impl_->caret_.setCellRange(range, cellIndex())) return {};
    return {true, Present::Repaint, {}};
}

doc::EditCheck EditorEngine::policyAtFlow(FlowPos f) const { return impl_->edit_.policyAtFlow(f); }

doc::EditCheck EditorEngine::policyErase(FlowPos from, FlowPos to) const {
    return impl_->edit_.policyErase(from, to);
}

/**
 * 光标此刻的流位置。整格选区时它是钉住的那一格末尾 —— position() 已经这么取，
 * 这里不再经过"投影成地址再换回来"那一趟。
 */
FlowPos EditorEngine::caretFlowPos() const { return impl_->caret_.position().flow; }

int EditorEngine::caretBlock() const { return impl_->caret_.caretBlock(); }

int EditorEngine::blockForFlow(FlowPos flow) const { return impl_->caret_.blockForFlow(flow); }

int EditorEngine::cpAtFlow(FlowPos flow) const { return impl_->caret_.cpAtFlow(flow); }

Position EditorEngine::caretPosition() const { return impl_->caret_.position(); }

std::optional<FlowSpan> EditorEngine::controlContentSpan(int index) const {
    if (!impl_->activeContent().flow.has_value()) return std::nullopt;
    // 不退回逐节点线性扫描：结构索引与 flow_ 是同一拍建的（见 finishRebuildProjection 里
    //   flow_.emplace 之后紧跟 rebuildStructureIndex），flow_ 有值而索引为空只可能是
    //   rebuild 漏调 —— 那一刻格与槽同样是旧的。退回线性扫描只会把"漏调"藏成一条慢路径。
    return impl_->activeContent().structure.controls.contentSpan(index);
}

int EditorEngine::innermostControlAt(FlowPos f) const {
    const StoryContent& c = impl_->activeContent();
    if (!c.flow.has_value()) return -1;
    const std::optional<ControlSpanHit> hit =
        resolveInnermostControl(&c.structure.controls, *c.flow, c.control_node_ids, f);
    return hit.has_value() ? hit->control : -1;
}

bool EditorEngine::barrierAtFlow(FlowPos f) const { return barrierSpanAt(f).has_value(); }

/**
 * 某个流位置是不是压在"内容不归用户写"的控件里，是的话给出它的内容区间。
 *
 * 判的是内容的严格内部，两端那两格不算：它们既是内容的第一/最后位置，也是"字落在字段
 * 之前/之后"的那一档（与 doc 层的 canEditAt 同一条）。把两端也算进来会让同一个位置在
 * 两层得到两个答案 —— 引擎说打不进字，实际却打进去了。
 */
std::optional<FlowSpan> EditorEngine::barrierSpanAt(FlowPos f) const {
    const StoryContent& c = impl_->activeContent();
    for (int i = 0; i < static_cast<int>(c.control_node_ids.size()); ++i) {
        const std::optional<FlowSpan> span = controlContentSpan(i);
        if (!span.has_value()) continue;
        if (f <= span->lo || f >= span->hi) continue;
        const doc::Node* n = doc::findNode(document(), c.control_node_ids[static_cast<size_t>(i)]);
        if (n == nullptr) continue;
        const auto* spec = std::get_if<ControlSpec>(&n->payload);
        if (spec == nullptr) continue;
        if (!controlContentLocked(*spec)) continue;
        return span;
    }
    return std::nullopt;
}

bool EditorEngine::controlContentEditable(int index) const {
    const StoryContent& c = impl_->activeContent();
    if (index < 0 || index >= static_cast<int>(c.control_node_ids.size())) return false;
    const doc::Node* n = doc::findNode(document(), c.control_node_ids[static_cast<size_t>(index)]);
    if (n == nullptr) return false;
    const auto* spec = std::get_if<ControlSpec>(&n->payload);
    return spec != nullptr && valueIsText(*spec);
}

bool EditorEngine::insertableAtFlow(FlowPos f) const {
    // 写入限制先于模式：选择类的内容三档里都不是可写正文（它的"标签"不归输入法写）。
    if (barrierAtFlow(f)) return false;
    return stoppableAtFlow(f);
}

/**
 * 这个位置停不停得住 —— 光标可以落在这里、竖线画得出来。
 *
 * 与"能不能打字"分开：选择类控件的内容可停不可写，光标进得去、看得见，键入被拒。
 *   两条合成一条会让那一整段一处都停不进去（见 confineCaret）。
 */
bool EditorEngine::stoppableAtFlow(FlowPos f) const {
    if (f < 0) return false;
    if (impl_->mode_ == EditMode::Document) return true;
    if (impl_->mode_ != EditMode::Form) return false;  // 只读（以及将来新增的模式）：一个都不认
    const int inner = innermostControlAt(f);
    if (inner < 0) return false;
    // 可停性是交集：包住光标的每一层都要"值在内容里"，且都不是业务只读的。
    const StoryContent& c = impl_->activeContent();
    for (int k = inner; k >= 0;) {
        if (c.controls.at(k).read_only) return false;
        if (!controlContentEditable(k)) return false;
        k = !c.structure.controls.empty() ? c.structure.controls.parentOf(k)
                                          : c.controls.at(k).parent;
    }
    return true;
}

/**
 * 光标此刻是不是一个可插入位置 —— 它决定画不画那根竖线。
 *
 * 选区与光标是两件事：选区可以盖住只读区（核对上文、复制），光标不能停在打不进字的地方。
 *   表单模式只认可编辑集合内的位置（含"只读控件里嵌可编辑控件"那一档交集），只读模式
 *   一个都不认。位置本身不被改写，见 confineCaret。
 *
 * 判据不参数化任何块流：空文档的 caretRectPx 本来就给 0 宽，画不出来 —— 而块流只有一份
 *   （筛选只另算对象表），从哪一份判"文档有没有内容"都是同一个答案（见 TRAPS 228）。
 */
bool EditorEngine::caretInsertable() const {
    const FlowPos f = caretFlowPos();
    if (f < 0) return false;
    return insertableAtFlow(f);
}

/**
 * 这一拍到底画不画光标（相位、可停位置、图片选区三件事的交集）。
 *
 * 判"停不停得住"，不判"能不能打字"：选择类控件的内容可停不可写，拿写入判据会让
 *   那一整段一根竖线都没有（点进去看着像没反应）。
 *
 * 图片选区是对象选区，与文本光标互斥：两样同时画出来时，光标那条竖线正落在图的右边线上，
 *   正好压住右中把手 —— 那一段既看不清也点不准。
 */
bool EditorEngine::caretShown() const {
    return impl_->caret_visible_ && impl_->image_sel_ == kInvalidNodeId &&
           stoppableAtFlow(caretFlowPos());
}

/**
 * 把光标收进可插入位置（表单模式的落点规则）。
 *
 * 目标落在控件之外时，夹回"移动之前所在控件"的内容区间 —— 视觉上就是"停在字段边界上"，
 *   而不是把光标摆到一个打不进字的地方去。夹不进去（移位之前就不在任何字段里）就整下不动。
 *
 * 文档与只读模式不夹：那里的位置处处可停，选择类控件的标签也一样 —— 它只是打不进字
 *   （见 canEditAt），不是停不住。把两件事合成一条，点击会被推到块外，控件旁边点哪都没反应。
 *
 * 程序化定位（setCaret / setCaretAt）不经过这里：宿主与探针要能把光标摆到任意位置去核对
 *   策略，受限的是用户真的能点到哪、按到哪。
 *
 * @param before 这一步移动之前的流位置
 * @param why 这一步是落点还是移动（只影响被挡住时贴哪一侧）
 * @return true = 光标位置真的变了
 */
bool EditorEngine::confineCaret(FlowPos before) {
    // 任何一次光标写入都让拖选的待定锚点作废；落点那一路在夹完之前重新记（见 setCaretAtSideLine）。
    impl_->drag_anchor_ = -1;
    const FlowPos now = caretFlowPos();
    if (impl_->mode_ != EditMode::Form) return now != before;
    if (caretInsertable()) return now != before;

    std::optional<FlowSpan> inner;
    const StoryContent& c = impl_->activeContent();
    for (int i = 0; i < c.controls.size(); ++i) {
        const std::optional<FlowSpan> span = controlContentSpan(i);
        if (!span.has_value()) continue;
        if (before < span->lo || before > span->hi) continue;
        // 嵌套时取最内层（起点最大者，同起点取跨度短的）：夹进外层会把光标带到两层之间的
        //   空档里，而那个空档下一格还是走不进去。
        if (!inner.has_value() || span->lo > inner->lo ||
            (span->lo == inner->lo && (span->hi - span->lo) < (inner->hi - inner->lo))) {
            inner = span;
        }
    }
    if (!inner.has_value()) {
        // 这一步之前就不在任何控件里（停在正文）：整下不动 —— 表单模式下正文没有插入点，
        //   方向键不该把它带进去。
        if (now == before) return false;
        if (!impl_->caret_.setCaretAtFlow(before)) return false;
        return false;
    }
    FlowPos target = now;
    if (target < inner->lo) target = inner->lo;
    if (target > inner->hi) target = inner->hi;
    // 夹出来的落点仍可能不可插入：区间中间嵌着一层只读控件时，夹回外层区间还是落在只读的
    //   内层里。那种情形整下不动 —— 一步之前的那个位置一定是可插入的。
    if (!insertableAtFlow(target)) target = before;
    if (!impl_->caret_.setCaretAtFlow(target)) return false;
    return target != before;
}

EditOutcome EditorEngine::moveCaretBy(int dcp, bool extend) {
    // 移动本身在解析器里；"换占位集合要重排"归引擎 —— 聚焦档下显示哪些括号由光标位置定。
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretBy(dcp, extend)) return {};
    // 扩展选区不受落点限制（选区可以盖住只读区），单步移动要收进可插入位置。
    const bool moved = extend ? true : confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    if (!moved) return {};
    // 呈现方式是 Repaint，不是 RepaintAfterEdit：移动光标不是编辑，光标该继续按自己的
    //   相位闪。强行点亮会让"按着方向键"时看不出闪烁，而单测里"隐藏相位写入量更小"
    //   那条断言量的正是这条路径。
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::moveCaretToLineStart(bool extend) {
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretToLineStart(extend)) return {};
    if (!extend) confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    // 行首/行尾是 (偏移, 侧别) 投影出来的，投影要吸附簇 ⇒ 重排换了簇表就得再投影一次。
    impl_->caret_.reprojectCaret(extend);
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::moveCaretToLineEnd(bool extend) {
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretToLineEnd(extend)) return {};
    if (!extend) confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    impl_->caret_.reprojectCaret(extend);
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::moveCaretToDocStart(bool extend) {
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretToDocStart(extend)) return {};
    if (!extend) confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::moveCaretToDocEnd(bool extend) {
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretToDocEnd(extend)) return {};
    if (!extend) confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::moveCaretVertical(int dir, bool extend) {
    const int plan_before = bracketPlanId();
    const FlowPos before = caretFlowPos();
    if (!impl_->caret_.moveCaretVertical(dir, extend)) return {};
    if (!extend) confineCaret(before);
    relayoutIfBracketPlanChanged(plan_before);
    return {true, Present::Repaint, {}};
}

void EditorEngine::showCaret(bool on) { impl_->caret_visible_ = on; }

EditOutcome EditorEngine::insertTextAtFlow(FlowPos flow, const std::string& utf8) {
    if (!impl_->edit_.insertTextAtFlow(flow, utf8)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::typeTextUtf8(const std::string& utf8) {
    if (!impl_->edit_.typeTextUtf8(utf8)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::backspace() {
    // 选中的图片就是这一下的目标：点图片不落光标，所以"顺着光标删左边那一格"删的是
    //   别的正文。选中的东西是明确的编辑对象，删除先认它。
    if (impl_->image_sel_ != kInvalidNodeId && impl_->edit_.eraseAtom(impl_->image_sel_)) {
        clearImageSelection();
        relayout();
        return {true, Present::RepaintAfterEdit, {}};
    }
    if (!impl_->edit_.backspace()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::deleteForward() {
    if (impl_->image_sel_ != kInvalidNodeId && impl_->edit_.eraseAtom(impl_->image_sel_)) {
        clearImageSelection();
        relayout();
        return {true, Present::RepaintAfterEdit, {}};
    }
    if (!impl_->edit_.deleteForward()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::splitParagraph() {
    if (!impl_->edit_.splitParagraph()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::mergeWithPreviousParagraph() {
    if (!impl_->edit_.mergeWithPreviousParagraph()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::mergeWithNextParagraph() {
    if (!impl_->edit_.mergeWithNextParagraph()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

/**
 * 表单：区间标注加编辑策略。
 *
 * 这一节一行都不碰排版管线。控件不参与断行/分页，只做两件事：给一段已有的文字挂上
 * "类型加可编辑性"（Control / ControlSet），以及在表单模式下把这段文字的几何画成
 * "字段"的样子（controlRects）。这正是选区间模型而不是矩形模型换来的。
 *
 * 控件集合没有独立的写入口：它是投影产物的派生结果（见 exportControls），
 * 换一份字段名单 = 换一棵树 = 重新装载一次文档。
 */

void EditorEngine::setEditMode(EditMode m) {
    if (impl_->mode_ == m) return;
    // 切模式就是切能力：表单与只读模式里没有图片拖拽框，选中的那份也随之作废。
    impl_->image_sel_ = kInvalidNodeId;
    impl_->mode_ = m;
    // 编辑标记只读不画，而只读未必改内容（隐藏字段一个都没有时页面指纹不动）。
    //   所以照"光栅签名是唯一判据"那条（TRAPS 128）重算一次：该作废就作废。
    {
        impl_->pages_.setSignature(rasterSignatureNow());
    }

    // 切模式要重编译，而且整篇重排：隐藏控件的可见性口径随模式变（文档模式是设计态、
    //   表单与只读是呈现态），所以块流本身可能变 —— 隐藏字段的子树被摘除或放回，段数都可能
    //   跟着变（片段那六条流同理）。不重排的话，呈现态下那些内容还留在版面上，而它们
    //   已经不可寻址。不能走后缀复用：摘除/放回发生在文档任何位置，脏区不是一个后缀。
    rebuildProjection();
    markAllLayoutDirty();
    // 整篇重排按括号计划那一条走不通：两种模式可能共用同一个计划（都有字段、都显示括号），
    //   而块流已经换了内容。relayout 自己会按新的可见性口径重建片段。
    relayout();
}

int EditorEngine::controlAtPt(float x_pt_doc, float y_pt_doc) const {
    // 不夹：点在页间空隙里就是没点中任何东西（夹回来会"隔着页缝命中"）。
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc);
    if (!hit.ok) return -1;
    // 只看内容区间：点要落在内容上才算"点进了这个控件"。点在字段末尾之后一位、
    // 视觉上已经在框外，就不该算。
    return impl_->activeContent().controls.innermostContentAt(hit.pos);
}

EditOutcome EditorEngine::removeControl(int index, bool keep_content) {
    // "有没有可编辑的东西"是引擎的装载状态，命令层只管"编辑怎么做" —— 这一条留在门面。
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.removeControl(index, keep_content)) return {};
    // 删完段数可能变，走的是全量重编译：整篇可能换页，重排之后再画。
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::setControlProp(int index, ControlProp prop, bool value) {
    if (!impl_->loaded_) return {};  // 没装载过文档：没有控件可改
    const EditCommand::PropResult r = impl_->edit_.setControlProp(index, prop, value);
    if (r == EditCommand::PropResult::Failed) return {};
    // hidden 改的是呈现态的流结构（整棵摘除），影响面不可定位 —— 整篇排版作废。
    if (r == EditCommand::PropResult::Structural) markAllLayoutDirty();
    // 幂等（值没变）时状态与呈现一个字都没动 —— 跟着白跑一次重排重绘会把探针的
    //   "一次操作重画了多少"记账弄脏。
    if (r == EditCommand::PropResult::Unchanged) return {true, Present::None, {}};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

std::vector<EditorEngine::ControlRect> EditorEngine::controlRects(int index) const {
    std::vector<ControlRect> out = impl_->control_geometry_.rects(index);
    // 片段的排版页号恒 0、纵向从 0 起排：对外要换成钉住的那一页并加回落页位移，
    //   与光标矩形、选区矩形同一处口径。
    if (!impl_->story_.isBody()) {
        const float dy = impl_->activeDyPt();
        const int page = impl_->story_page_;
        for (ControlRect& r : out) {
            r.page = page;
            r.r_pt.y += dy;
        }
    }
    return out;
}

EditOutcome EditorEngine::focusControl(bool forward) {
    // 起点一律按流位置收集与比较：相邻两个字段的内容起点是同一个 (段, 偏移)，
    //   拿地址排序与判等会把"进到下一个字段"当成"没动"（空字段紧挨着时必定发生）。
    std::vector<FlowPos> starts;
    const StoryContent& c = impl_->activeContent();
    for (int i = 0; i < c.controls.size(); ++i) {
        const Control& ctl = c.controls.at(i);
        // 业务只读的不跳进去；内容只是投影的也不 —— 那里打不进字，跳过去等于没动。
        if (ctl.read_only || !controlContentEditable(i)) continue;
        if (ctl.range.start >= 0) starts.push_back(ctl.range.start);
    }
    if (starts.empty()) return {};
    std::sort(starts.begin(), starts.end());

    const FlowPos now = caretFlowPos();
    FlowPos target = 0;
    bool found = false;
    if (forward) {
        for (FlowPos s : starts) {
            if (s > now) {
                target = s;
                found = true;
                break;
            }
        }
        if (!found) target = starts.front();  // 到头绕回第一个（表单里 Tab 就该循环）
    } else {
        for (auto it = starts.rbegin(); it != starts.rend(); ++it) {
            if (*it < now) {
                target = *it;
                found = true;
                break;
            }
        }
        if (!found) target = starts.back();
    }
    if (target == now) return {};
    if (!placeCaretAtFlow(target)) return {};
    // 跨字段移动会让占位变化，括号计划变了就在 placeCaretAtFlow 里重排过；画面归调用方。
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::insertTab() {
    if (!impl_->edit_.insertTab()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::indent() {
    if (!impl_->edit_.indent()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::outdent() {
    if (!impl_->edit_.outdent()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::tabCaret(bool backward) {
    if (blocks().empty()) return {};
    // 文档模式与只读模式都不消费 Tab：后者要放行给宿主（吞掉会把键盘用户困在编辑器里），
    //   前者的 Tab 是制表符（见 insertTab），由输入层映射到那条命令。
    if (impl_->mode_ != EditMode::Form) return {};

    if (!impl_->activeContent().flow.has_value()) return {};
    const FlowPos before = caretFlowPos();
    const doc::TabStop stop =
        doc::tabFrom(document(), impl_->mode_, before, backward, impl_->story_);
    // handled 为假 = 已经没有下一个（上一个）可编辑控件了：放行给宿主，不绕回第一个。
    if (!stop.handled) return {};
    // 目标落在控件的内容起点上，共享边界上"前一个控件的末尾"与"这个控件的开头"是
    //   同一个偏移 —— 位置与侧别都由目标流位置一次算准（重推会推成前一个控件，
    //   Tab 跳过去就打不进字）。
    placeCaretAtFlow(stop.target);
    // 判等按流位置：相邻两个字段的内容起点是同一个 (段, 偏移)，按地址比会把
    //   "从甲的末尾跳到乙的开头"判成没动，宿主于是跳过重绘并把 Tab 让给浏览器。
    if (caretFlowPos() == before) return {};
    // 跨字段移动会让占位变化、整行重排。
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

/**
 * 整格内容的流区间。嵌套表格取最短的那一格 = 最内层（见头文件）。
 */
std::optional<FlowSpan> EditorEngine::cellFlowRangeAt(int para) const {
    const LayoutCell* c = layoutCellAt(para, nullptr);
    if (c == nullptr) return std::nullopt;
    return cellFlowRangeOf(*c);
}

void EditorEngine::rebuildStructureIndex() { impl_->body_.rebuildStructure(); }

bool EditorEngine::structureIndexValid() const {
    const int blocks = static_cast<int>(impl_->body_.stream.full().size());
    const CellIndex& cells = impl_->body_.structure.cells_index;
    if (static_cast<int>(cells.innermost.size()) != blocks) return false;
    if (cells.spans.size() != impl_->body_.tables.size()) return false;
    if (static_cast<int>(impl_->body_.structure.slots.size()) != blocks) return false;
    for (const CellNode& n : cells.nodes) {
        if (n.table < 0 || n.table >= static_cast<int>(impl_->body_.tables.size())) return false;
        if (n.cell < 0 ||
            n.cell >=
                static_cast<int>(impl_->body_.tables[static_cast<size_t>(n.table)].cells.size()))
            return false;
    }
    int cell_cursor = 0;
    for (size_t ti = 0; ti < cells.spans.size(); ++ti) {
        const TableSpan& span = cells.spans[ti];
        if (span.first_cell < 0 ||
            span.first_cell + span.cell_count > static_cast<int>(cells.nodes.size()))
            return false;
        if (span.first_block < 0 && span.last_block >= 0) return false;
        if (span.first_block >= 0 && span.last_block >= blocks) return false;
        if (span.first_cell != cell_cursor) return false;
        const LayoutTable& table = impl_->body_.tables[ti];
        int min_block = -1;
        int max_block = -1;
        for (int ci = 0; ci < static_cast<int>(table.cells.size()); ++ci) {
            const LayoutCell& c = table.cells[static_cast<size_t>(ci)];
            if (c.block_count <= 0 || c.first_block < 0) continue;
            if (min_block < 0 || c.first_block < min_block) min_block = c.first_block;
            const int cell_last = c.first_block + c.block_count - 1;
            if (cell_last > max_block) max_block = cell_last;
            if (cell_cursor >= static_cast<int>(cells.nodes.size())) return false;
            const CellNode& e = cells.nodes[static_cast<size_t>(cell_cursor)];
            if (e.table != static_cast<int>(ti) || e.cell != ci || e.first_block != c.first_block ||
                e.block_count != c.block_count)
                return false;
            ++cell_cursor;
        }
        if (min_block != span.first_block || max_block != span.last_block) return false;
    }
    if (cell_cursor != static_cast<int>(cells.nodes.size())) return false;
    for (int b = 0; b < blocks; ++b) {
        std::vector<InlineObject> objects =
            impl_->body_.stream.full()[static_cast<size_t>(b)].objects;
        std::sort(objects.begin(), objects.end(),
                  [](const InlineObject& a, const InlineObject& z) { return a.cp < z.cp; });
        const std::vector<doc::Slot>& list = impl_->body_.structure.slots[static_cast<size_t>(b)];
        if (objects.size() != list.size()) return false;
        for (size_t k = 0; k < objects.size(); ++k) {
            const InlineObject& o = objects[k];
            const doc::Slot& s = list[k];
            if (o.cp != s.cp || o.kind != s.kind || o.owner != s.owner) return false;
        }
    }
    for (const doc::ControlSpan& span : impl_->body_.structure.control_spans) {
        if (span.block >= blocks || span.end_block >= blocks) return false;
    }
    if (impl_->body_.flow.has_value()) {
        for (int i = 0; i < static_cast<int>(impl_->body_.control_node_ids.size()); ++i) {
            const std::optional<FlowSpan> linear = controlContentSpanOf(
                *impl_->body_.flow, impl_->body_.control_node_ids[static_cast<size_t>(i)]);
            const std::optional<FlowSpan> indexed = impl_->body_.structure.controls.contentSpan(i);
            if (linear.has_value() != indexed.has_value()) return false;
            if (linear.has_value() && (linear->lo != indexed->lo || linear->hi != indexed->hi)) {
                return false;
            }
            const std::optional<FlowSpan> bracket_linear = controlSpanOf(
                *impl_->body_.flow, impl_->body_.control_node_ids[static_cast<size_t>(i)]);
            const std::optional<FlowSpan> bracket_indexed =
                impl_->body_.structure.controls.bracketSpan(i);
            if (bracket_linear.has_value() != bracket_indexed.has_value()) return false;
            if (bracket_linear.has_value() && (bracket_linear->lo != bracket_indexed->lo ||
                                               bracket_linear->hi != bracket_indexed->hi)) {
                return false;
            }
        }
    }
    return true;
}

/**
 * 最内层那一格：同一段可能落在好几格里（外层格包着内层表），取块数最少的那个。
 *
 * 读当前流的产物：页眉表格与正文表格共用这一份查法，写死正文会让页眉里的格位全部落空。
 */
const LayoutCell* EditorEngine::layoutCellAt(int para, const LayoutTable** table_out) const {
    const StoryContent& content = impl_->activeContent();
    const CellRef& ref = content.structure.cellAt(para);
    if (ref.table >= 0 && ref.table < static_cast<int>(content.tables.size())) {
        const LayoutTable& t = content.tables[static_cast<size_t>(ref.table)];
        if (ref.cell >= 0 && ref.cell < static_cast<int>(t.cells.size())) {
            if (table_out != nullptr) *table_out = &t;
            return &t.cells[static_cast<size_t>(ref.cell)];
        }
    }
    if (table_out != nullptr) *table_out = nullptr;
    return nullptr;
}

/**
 * 一格的内容区间：首块起点到末块末端。
 */
std::optional<FlowSpan> EditorEngine::cellFlowRangeOf(const LayoutCell& c) const {
    if (c.block_count <= 0) return std::nullopt;
    const int first = c.first_block;
    const int last_b = first + c.block_count - 1;
    if (first < 0 || last_b >= static_cast<int>(impl_->body_.stream.entries().size()))
        return std::nullopt;
    const FlowPos a = blockFlowStart(first);
    const FlowPos b = impl_->caret_.blockEnd(last_b);
    if (b <= a) return std::nullopt;
    return FlowSpan{a, b};
}

/**
 * 按点选整格（三击走这条）：点在格里的任何位置都算，不限于左侧的边距带。
 *
 * 与 hitTestPt 的 out_cell 分开：那一对是"单击落在边距带上"这个手势的判据（点字上不该
 * 变成整格），三击则明确是"我要这一格"，点在哪都成立。
 */
EditOutcome EditorEngine::selectCellAtPt(float x_pt_doc, float y_pt_doc) {
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc, true);
    if (!hit.ok) return {};
    return selectCellAtFlow(hit.pos);
}

namespace {

/**
 * 双击扩边用的字符类：0 空白、1 字母数字、2 汉字与假名、3 标点。
 *
 * 类内连续就一起选中。汉字不按词切 —— 分词要词典，而词典不属于排版引擎。
 *
 * @param cp 码点
 * @return 类别号
 */
int wordClassOf(uint32_t cp) {
    if (cp == ' ' || cp == '\t' || cp == 0x00A0u || cp == 0x200Bu || cp == 0x3000u) return 0;
    if ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
        cp == '_' || (cp >= 0x00C0u && cp <= 0x024Fu))
        return 1;
    if ((cp >= 0x3040u && cp <= 0x30FFu) || (cp >= 0x3400u && cp <= 0x4DBFu) ||
        (cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0xF900u && cp <= 0xFAFFu) ||
        (cp >= 0xAC00u && cp <= 0xD7AFu))
        return 2;
    return 3;
}

}  // namespace

/**
 * 双击选词。落点落在两个字之间时取右边那个字 —— 点在某个字的右半边时命中的正是它。
 */
EditOutcome EditorEngine::selectWordAtPt(float x_pt_doc, float y_pt_doc) {
    if (!impl_->loaded_ || impl_->body_.layout.lines.empty()) return {};
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc, true);
    if (!hit.ok) return {};
    const int block = impl_->caret_.blockForFlow(hit.pos);
    const std::vector<BlockSpec>& bs = blocks();
    if (block < 0 || block >= static_cast<int>(bs.size())) return {};
    const doc::Text& cps = bs[static_cast<size_t>(block)].cp_text;
    const size_t n = cps.size();
    if (n == 0) return {};
    const int at_cp = impl_->caret_.cpAtFlow(hit.pos);
    const size_t i = (at_cp < static_cast<int>(n)) ? static_cast<size_t>(at_cp) : n - 1;
    const int cls = wordClassOf(cps[i]);
    size_t a = i;
    size_t b = i + 1;
    while (a > 0 && wordClassOf(cps[a - 1]) == cls) --a;
    while (b < n && wordClassOf(cps[b]) == cls) ++b;
    const FlowPos lo = impl_->caret_.flowInBlock(block, a, 0);
    const FlowPos hi = impl_->caret_.flowInBlock(block, b, 0);
    if (hi <= lo) return {};
    return setSelection(Range{lo, hi});
}

/**
 * 三击选段。表格里优先整格：三击在格内表达的是"我要这一格"，与 Word 同。
 */
EditOutcome EditorEngine::selectParaAtPt(float x_pt_doc, float y_pt_doc) {
    if (!impl_->loaded_ || impl_->body_.layout.lines.empty()) return {};
    const HitResult hit = hitTestPt(x_pt_doc, y_pt_doc, true);
    if (!hit.ok) return {};
    // 点在表格里就是选整格：三击的粒度到格为止，不跨格选段。
    if (selectCellAtFlow(hit.pos)) return {true, Present::Repaint, {}};
    const int block = impl_->caret_.blockForFlow(hit.pos);
    const std::vector<BlockSpec>& bs = blocks();
    if (block < 0 || block >= static_cast<int>(bs.size())) return {};
    const size_t n = bs[static_cast<size_t>(block)].cp_text.size();
    const FlowPos lo = impl_->caret_.flowInBlock(block, 0, 0);
    const FlowPos hi = impl_->caret_.flowInBlock(block, n, 0);
    if (hi <= lo) return {};
    return setSelection(Range{lo, hi});
}

/**
 * 命中测试：几何的反向半边 —— 由落点反查 (段, 偏移) + 侧别 + 归属控件。
 *
 * 收的是文档坐标：命中测试问的是"文档里的哪个位置"，与窗口开在哪一页无关。
 *   拿窗口内坐标去反查会让页归属整体错位（页在文档里的位置 = 页号 x 步距）。
 */

EditorEngine::HitResult EditorEngine::hitTestPt(float x_pt_doc, float y_pt_doc, bool clamp) const {
    HitResult r;
    // 问的是"当前这条流有没有可落的位置"：页眉页脚没有正文块流，拿正文那一条判会
    //   把整条片段判成空 —— 双击进去之后点什么都没有落点。
    if (impl_->activeContent().layout.lines.empty()) return r;

    const float page_w = impl_->cfg_.page.width_pt;
    const float density = impl_->cfg_.density;
    const int page_px_h = pagePxHeight();
    // 行盒的渲染位置也要用它：页号 x 步距 + 页内磅，与折页用同一套映射。
    const int step_px = page_px_h + pageGapPx();
    const PageRef ref = pageRefAt(y_pt_doc, impl_->pageGeometry());

    int page = ref.page;
    float local_y = ref.local_pt;
    if (ref.scaled) {
        float local_px = ref.local_px;
        // 落在页间空隙里，或者横向出了页外 —— 没有"这一页的哪一行"可言。
        //   拖选那一路允许夹取：指针拖出画布之后仍要能选，落在缝里就按最近的那条边算，
        //   否则"拖到页外选区就不动了"。单击那一路不夹：点在灰底上本来就不该挪光标。
        if (clamp) {
            // 夹的是内容区，不是页框：四边页边距里没有正文，夹到页框等于让落点停在
            //   那一页最靠近的一行上。跨页表格里那一行常常在另一列（高的那格一路排到
            //   页底），于是"顺着这一列往下拖"会把焦点甩到首列，矩形包络铺满整行。
            float lo_px = 0.0f;
            float hi_px = static_cast<float>(page_px_h);
            const PageMargins& pm = impl_->cfg_.page.margins;
            if (!impl_->cfg_.page.continuous && impl_->cfg_.page.height_pt > pm.top + pm.bottom) {
                lo_px = pm.top * density;
                hi_px = (impl_->cfg_.page.height_pt - pm.bottom) * density;
            }
            local_px = std::max(lo_px, std::min(local_px, hi_px));
            if (x_pt_doc < 0.0f) x_pt_doc = 0.0f;
            if (x_pt_doc > page_w) x_pt_doc = page_w;
        } else {
            if (!ref.in_page) return r;
            if (x_pt_doc < 0.0f || x_pt_doc > page_w) return r;
        }
        local_y = local_px / density;
    }

    // 页眉页脚区里没有正文的位置：那一带的点是"要进那条流"（双击）的意思，不是落光标。
    //   不挡的话，页眉上的字段会被算成正文最上面那一行的控件 —— 表单模式点谁都不对，
    //   正文模式也会把光标摆到第一行去。拖选那一路仍夹进内容区，见上面的 clamp。
    if (!clamp && impl_->story_.isBody() && impl_->hf_.valid) {
        const PageBands bands = bandsOn(impl_->hf_, impl_->cfg_.page, page);
        if ((bands.has_header && local_y < bands.header_hi) ||
            (bands.has_footer && local_y > bands.footer_lo)) {
            return r;
        }
    }

    // 片段流：没有页号、也没有格与控件，只有一条从 0 起排的行数组。先减落页位移，
    //   再按行槽找最近的一行，行内那一半与正文共用同一个势力范围（hitTestInLine）。
    if (!impl_->story_.isBody()) {
        const HfFragment* frag = impl_->fragmentOf(impl_->story_);
        if (frag == nullptr) return r;
        const float fy = local_y - frag->dy_pt;
        const LayoutResult& L = frag->content.layout;
        // 格优先，与正文同一套：先看这一点落在哪个格框里，再只在那一格的块区间里挑行。
        //   少了这一步，一行里有几个格时"最近的一行"会挑到隔壁格 —— 点空格子光标却跳进
        //   有字的格，是表格最典型的一种错位。
        int first_block = -1;
        int last_block = -1;
        {
            float cell_area = 1e30f;
            for (const PlacedTable& pt : L.placed_tables) {
                int hit_row = -1;
                // 片段连续排成一页：行带的页号恒 0，文档页号只在对外读数里出现。
                const LayoutCell* lc =
                    pt.cellAtPt(0, x_pt_doc, fy, kCellHitTolX, kCellHitTolY, &hit_row);
                if (lc == nullptr) continue;
                float band_h = 0.0f;
                if (!pt.rowBandOnPage(0, hit_row, nullptr, &band_h)) continue;
                const float area = pt.w * band_h;
                if (area < cell_area) {
                    cell_area = area;
                    first_block = lc->first_block;
                    last_block = first_block + std::max(lc->block_count, 1);
                }
            }
        }
        const LineBox* near = nullptr;
        float near_d = 1e30f;
        for (const LineBox& lb : L.lines) {
            if (first_block >= 0 && (lb.paragraph < first_block || lb.paragraph >= last_block)) {
                continue;
            }
            const float lo = lb.slotLoPt();
            const float hi = lo + lb.slotSpanPt();
            const float d = fy < lo ? (lo - fy) : (fy > hi ? fy - hi : 0.0f);
            if (d < near_d) {
                near_d = d;
                near = &lb;
            }
        }
        if (near == nullptr && first_block >= 0) {
            // 这一格一条行盒都没有（格刚被清空）：退回按全部行找，宁可粗一点，也不要点击落空。
            for (const LineBox& lb : L.lines) {
                const float lo = lb.slotLoPt();
                const float hi = lo + lb.slotSpanPt();
                const float d = fy < lo ? (lo - fy) : (fy > hi ? fy - hi : 0.0f);
                if (d < near_d) {
                    near_d = d;
                    near = &lb;
                }
            }
        }
        if (near == nullptr) return r;
        uint32_t cp = 0;
        int side = 0;
        impl_->caret_.hitTestInLine(*near, near->vertical ? fy : x_pt_doc, &cp, &side);
        r.ok = true;
        r.pos = impl_->caret_.flowInBlock(near->paragraph, cp, side);
        r.line_aff = (cp == near->first_cp && near->first_cp != 0) ? 1 : 0;
        r.owner = LineBox::kInlineOffsetOuter;
        // 归属与正文同一套：片段里的控件也要认得出，否则表单模式点它切不到值。
        //   行内范围之外仍按"不在控件里"报（与正文那一段同一个理由）。
        const float inline_lo = near->inline_origin_pt;
        const float inline_hi = inline_lo + near->inline_end_pt;
        const float ipos = near->vertical ? fy : x_pt_doc;
        if (ipos >= inline_lo - 0.5f && ipos <= inline_hi + 0.5f &&
            frag->content.flow.has_value()) {
            const std::optional<ControlSpanHit> own =
                resolveInnermostControl(&frag->content.structure.controls, *frag->content.flow,
                                        frag->content.control_node_ids, r.pos);
            if (own.has_value()) r.owner = own->control;
        }
        return r;
    }

    // 块轴：找最近的一行。
    //   连页下按文档像素比：一行可以跨条带，它跨过去的那一段落在下一条带里，
    //   而那个位置的页号已经不是行盒的页号 —— 按页号筛会把这一点判给下一条带上
    //   离得最近的另一行（每跨一条带就有一条这样的窄带点不中）。
    //   比的是"渲染位置"（页号 x 像素步距 + 页内磅 x density），与宿主把页摆在哪无关 ——
    //   与绘制用的是同一套映射。
    const bool cont = impl_->cfg_.page.continuous;
    const LineBox* best = nullptr;
    float best_d = 1e30f;
    float best_dx = 1e30f;
    int best_rank = 2;
    // 表格优先：先看这一点落在哪个格框里，再只在那一格的块区间里挑行。
    //   跨页切开的一行，续排片段上有些格的内容已经在上一页结束 —— 它们在这一页没有行盒，
    //   只按行盒找会把这一点判给同一行里唯一还有行盒的那一格（表象是"点空格子，
    //   光标跳进旁边有字的格"）。格框是行片段 + 列边界给的，与有没有行盒无关。
    const LayoutCell* cell_hit = nullptr;
    {
        float cell_area = 1e30f;
        for (const PlacedTable& pt : impl_->body_.layout.placed_tables) {
            int hit_row = -1;
            const LayoutCell* lc =
                pt.cellAtPt(page, x_pt_doc, local_y, kCellHitTolX, kCellHitTolY, &hit_row);
            if (lc == nullptr) continue;
            float band_h = 0.0f;
            if (!pt.rowBandOnPage(page, hit_row, nullptr, &band_h)) continue;
            // 嵌在别的表里时取最内层那一张：面积最小的框就是最里面那格。
            const float area = pt.w * band_h;
            if (area < cell_area) {
                cell_area = area;
                cell_hit = lc;
            }
        }
    }
    if (cell_hit != nullptr) {
        // 这一格的块区间里挑最近的一行：先比页号（同一页优先），再比块轴距离。
        const int first = cell_hit->first_block;
        const int last = first + std::max(cell_hit->block_count, 1);
        int pick_pd = 1 << 20;
        for (const LineBox& lb : impl_->body_.layout.lines) {
            if (lb.paragraph < first || lb.paragraph >= last) continue;
            const int pd = std::abs(lb.page - page);
            // 纵向按整条行槽比，不按字面盒：多倍行距下字只占槽中间那一截，点槽里的空白
            //   也该落在这一行（与 Word 一致），而不是被算成"离哪一行都远"。
            const float slot_lo = lb.slotLoPt();
            const float slot_hi = slot_lo + lb.slotSpanPt();
            const float d =
                lb.vertical ? 0.0f
                            : (local_y < slot_lo ? slot_lo - local_y
                                                 : (local_y > slot_hi ? local_y - slot_hi : 0.0f));
            if (pd < pick_pd || (pd == pick_pd && d < best_d - 0.01f)) {
                pick_pd = pd;
                best_d = d;
                best = &lb;
            }
        }
        // 这一格一条行盒都没有（格刚被清空、排版还没跟上）：退回按行盒找，
        //   宁可落点粗一点，也不要让这一下点空。
        if (best == nullptr) cell_hit = nullptr;
    }
    // 已经落在格子里就不再扫行盒：两套几何的“最近”会给出不同答案，格优先。
    if (cell_hit == nullptr) {
        for (const LineBox& lb : impl_->body_.layout.lines) {
            float bp = 0.0f;
            float lo = 0.0f;
            float hi = 0.0f;
            float local_bp = 0.0f;  // 与行盒同一个页内口径：判"点是否落在格子里"要用它
            // 纵向一律用行槽：点一行里的任意空白都算这一行（见上面那段）。
            const float slot_lo = lb.slotLoPt();
            const float slot_hi = slot_lo + lb.slotSpanPt();
            if (lb.vertical) {
                bp = x_pt_doc;
                local_bp = x_pt_doc;
                lo = slot_lo;
                hi = slot_hi;
            } else if (cont) {
                const float base = static_cast<float>(lb.page) * static_cast<float>(step_px);
                bp = y_pt_doc * density;
                local_bp = (bp - base) / density;
                lo = base + slot_lo * density;
                hi = base + slot_hi * density;
            } else {
                if (lb.page != page) continue;
                bp = local_y;
                local_bp = local_y;
                lo = slot_lo;
                hi = slot_hi;
            }
            const float d = (bp < lo) ? (lo - bp) : (bp > hi ? bp - hi : 0.0f);
            // 块轴距离并列时用行内轴距离定夺。表格让"同一块轴位置上有多个行盒"成为常态
            //   （一行的几个格在同一个 y 上），只按块轴比会一律选中先出现的那一格 ——
            //   表象是"点第二格的字，光标跳到第一格"。正文里同一 y 不会有两条行盒，
            //   所以这一条在无表格时不会改变任何选择。
            // 不在格里的行按行内范围算；格里的行按整格宽度算（与文字多长无关）。
            const float a0 = lb.cell ? lb.cell->lo_pt : lb.inline_origin_pt;
            const float a1 = lb.cell ? lb.cell->hi_pt : (lb.inline_origin_pt + lb.inline_end_pt);
            const float ipos = lb.vertical ? y_pt_doc : x_pt_doc;
            const float dx = (ipos < a0) ? (a0 - ipos) : (ipos > a1 ? ipos - a1 : 0.0f);
            // 落在某个格的框内时，别的格的行盒一概不参选。格的纵向范围是整格（含行高
            //   撑出来的空白），所以"点空格子的下半部分"仍归这一格，而不是跳到同一行里
            //   行盒更多的那一格上 —— 按块轴距离比，多行格的低位行盒永远更近。
            int rank = 1;
            if (lb.cell && ipos >= lb.cell->box_lo_pt && ipos <= lb.cell->box_hi_pt &&
                local_bp >= lb.cell->top_pt && local_bp <= lb.cell->bottom_pt) {
                rank = 0;
            }
            if (rank < best_rank ||
                (rank == best_rank &&
                 (d < best_d - 0.01f || (std::fabs(d - best_d) <= 0.01f && dx < best_dx)))) {
                best_rank = rank;
                best_d = d;
                best_dx = dx;
                best = &lb;
            }
        }
    }
    if (!best) return r;

    // 行内轴：找最近的插入点。势力范围与簇边界的口径在 hitTestInLine 里（上下键也走它）。
    //   竖排的行内轴是 y，页内位置要按"选中那一行自己的页号"折 —— 跨条带时它与
    //   点击位置的页号可以差一条带。
    const float ip = best->vertical
                         ? (cont ? (y_pt_doc * density -
                                    static_cast<float>(best->page) * static_cast<float>(step_px)) /
                                       density
                                 : local_y)
                         : x_pt_doc;
    uint32_t cp = 0;
    int side = 0;
    impl_->caret_.hitTestInLine(*best, ip, &cp, &side);

    // 命中给出的就是完整位置：块内码点 + 侧别一起换算成流位置，一次算准。
    //   归属只是它的一个投影，给宿主显示"当前在哪个字段"用。
    const FlowPos hit_flow =
        impl_->caret_.flowInBlock(best->paragraph, static_cast<size_t>(cp), side);
    // 行别：命中的这一行是不是"以这个偏移开头"。是的话，同一个位置也是上一行的末尾
    //   （折行处一行有两个候选），落点必须贴着这一行 —— 否则点行首会画到上一行行尾。
    //   块首那一行不算：它前面没有上一行，贴哪儿都一样。
    const int line_aff = (cp == best->first_cp && best->first_cp != 0) ? 1 : 0;
    r.line_aff = line_aff;
    int owner = -1;
    if (!impl_->body_.control_node_ids.empty() && impl_->body_.flow.has_value()) {
        {
            const std::optional<ControlSpanHit> hit =
                resolveInnermostControl(&impl_->body_.structure.controls, *impl_->body_.flow,
                                        impl_->body_.control_node_ids, hit_flow);
            owner = hit.has_value() ? hit->control : LineBox::kInlineOffsetOuter;
        }
    }
    // 落在行内内容的起止之外（页边距、行末那一段空白）：落点照旧吸附到最近的字，
    //   但"这一下点的是哪个控件"不能认。跨行控件尤其明显 —— 控件第二行只剩一枚括号时，
    //   在左边距上随手一点会被算成"点在控件上"，把某个选项直接切掉。
    //   归属只在行内范围之内成立；范围之外按"不在任何控件里"报。
    {
        const float inline_lo = best->inline_origin_pt;
        const float inline_hi = inline_lo + best->inline_end_pt;
        if (owner >= 0 && (ip < inline_lo - 0.5f || ip > inline_hi + 0.5f)) {
            owner = LineBox::kInlineOffsetOuter;
        }
    }
    // 命中即落点：光标位置不受控件约束，所以这里不再做"就近吸附到最近字段"。
    //   吸附会把"点字段外正文"改写成"停在字段端点"，于是画出来的光标不在点的地方，
    //   表象就是"点了没反应"。归属照实返回，编辑侧自己会按策略拒绝。
    r.owner = owner;
    r.pos = hit_flow;

    // 格子的边距带：落在格内、且在文字左沿之前的那一条。点在这里是"选整格"，
    //   点在同一行的字上仍是文字光标 —— 两套操作靠这一条几何分开，而不是靠"选了多少"。
    //   宽度的两头取格的外框与文字左沿：外框比内容区多一层内边距，按内容区算会让
    //   贴着格线的那一窄条点不出整格。
    //   空格也只给左边这一窄条：整格都算边距带的话，点空格就成了"选整格"，
    //   连光标都放不进去（用户要的是"点一下落光标，拖或三击才选格"）。
    if (best->cell) {
        float text_start = best->inline_origin_pt;
        for (const LineCluster& lc : best->clusters) {
            // 提示文字算"有字"：它替内容占位，点在它上面要落光标，不是选整格。
            if (isGlyphCluster(lc) || hintOf(lc) != nullptr) {
                text_start += lc.inline_pt;
                break;
            }
        }
        if (ip >= best->cell->box_lo_pt && ip < text_start) r.cell_para = best->paragraph;
    }
    r.ok = true;
    return r;
}

EditOutcome EditorEngine::insertTable(int rows, int cols, bool header) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.insertTable(rows, cols, header)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::insertControl(const ControlSpec& spec, const std::string& label) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.insertControl(spec, label)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

/**
 * 门面访问器。
 *
 * 它们的声明在 engine.h，定义在这里是因为体内要解引用 impl_ —— 而 impl_ 指向的类型在
 *   engine.h 里只有声明，拿不到成员的偏移。
 */
const EngineConfig& EditorEngine::config() const { return impl_->cfg_; }

const std::vector<BlockSpec>& EditorEngine::blocks() const { return impl_->body_.stream.full(); }

const CellIndex& EditorEngine::cellIndex() const {
    return impl_->activeContent().structure.cells_index;
}

const std::vector<int>& EditorEngine::pagesWrittenThisFrame() const {
    return impl_->last_dirty_pages_;
}

int EditorEngine::windowFirstPage() const { return impl_->win_first_page_; }

int EditorEngine::windowPageCount() const { return impl_->win_page_count_; }

Range EditorEngine::selection() const { return impl_->caret_.selection(); }

bool EditorEngine::hasSelection() const { return impl_->caret_.hasSelection(); }

bool EditorEngine::selectionIsCell() const { return impl_->caret_.selectionIsCell(); }

bool EditorEngine::hasCellRange() const { return impl_->caret_.hasCellRange(); }

const CellRange& EditorEngine::cellRange() const { return impl_->caret_.cellRange(); }

int EditorEngine::caretLineAffinity() const { return impl_->caret_.lineAffinity(); }

const ControlSet& EditorEngine::controls() const { return impl_->activeContent().controls; }

EditMode EditorEngine::editMode() const { return impl_->mode_; }

int EditorEngine::focusedControlIndex() const {
    const int hint = caretFieldHint();
    return hint >= 0 ? hint : -1;
}

int EditorEngine::controlIndexOfOwner(NodeId owner) const {
    return impl_->control_geometry_.indexOfOwner(owner);
}

int EditorEngine::slotOwnerOf(int control_index) const {
    if (control_index < 0) return control_index;
    const std::vector<NodeId>& ids = impl_->activeContent().control_node_ids;
    if (control_index >= static_cast<int>(ids.size())) return -1;
    return static_cast<int>(ids[static_cast<size_t>(control_index)]);
}

bool EditorEngine::bracketsOn() const {
    return impl_->mode_ != EditMode::ReadOnly && impl_->cfg_.show_brackets &&
           !impl_->body_.controls.empty();
}

int EditorEngine::bracketPlanId() const { return bracketsOn() ? 0 : -1; }

long long EditorEngine::blockedEdits() const { return impl_->rejections_.count; }

const Rejection& EditorEngine::lastRejection() const { return impl_->rejections_.last; }

bool EditorEngine::canUndo() const { return impl_->session_ && impl_->session_->canUndo(); }

bool EditorEngine::canRedo() const { return impl_->session_ && impl_->session_->canRedo(); }

int EditorEngine::imageCount() const { return impl_->images_.count(); }

size_t EditorEngine::imageBytes() const { return impl_->images_.bytes(); }

int EditorEngine::frameWidth() const { return pagePxWidth(); }

const EngineStats& EditorEngine::stats() const { return impl_->stats_; }

const EditStats& EditorEngine::editStats() const { return impl_->edit_stats_; }

const LayoutResult& EditorEngine::layout() const { return impl_->body_.layout; }

FontLibrary& EditorEngine::fonts() { return impl_->fonts_; }

const FontLibrary& EditorEngine::fonts() const { return impl_->fonts_; }

int EditorEngine::caretPage() const { return impl_->caret_.caretPage(); }

void EditorEngine::markAllLayoutDirty() {
    impl_->layout_dirty_from_ = 0;
    impl_->layout_dirty_to_ = -1;
    impl_->layout_needs_full_ = true;
}

bool EditorEngine::marksShown() const {
    return impl_->cfg_.marks != MarksMode::None && impl_->mode_ != EditMode::ReadOnly;
}

}  // namespace heditor
