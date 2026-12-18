/**
 * 查找替换的引擎实现：命中缓存、高亮几何、定位、替换与结果 JSON。
 *
 * 纯匹配在 find_text.cpp；这里负责跨流（正文 / 六个片段）聚合、按内容流换算页号、
 *   选中命中、用命令层批量替换并把多处替换并成一步撤销（见 replaceAll）。
 */
#include "core/engine/find_replace.h"

#include "core/engine/api/engine.h"
#include "core/engine/engine_impl.h"

#include <nlohmann/json.hpp>

#include "core/engine/find_text.h"
#include "core/engine/header_footer.h"
#include "core/engine/page_geometry.h"
#include "core/utils/api/utf8.h"

#include <algorithm>

namespace heditor {

namespace {

/**
 * 某条流的只读视图（与 refreshViews 同一组字段）。片段按片段自己的原点与第 0 页钉住，
 *   高亮几何按页号由收集侧再铺到显示该变体的每一页。
 * @param content 产物
 * @param dy_pt 片段落页纵向位移（正文为 0）
 * @param pinned 钉住的页号（正文为 -1）
 * @return 视图
 */
PositionView positionViewOf(const StoryContent& content, float dy_pt, int pinned) {
    PositionView v;
    v.stream = &content.stream;
    v.flow = &content.flow;
    v.control_node_ids = &content.control_node_ids;
    v.structure = &content.structure;
    v.owner_index = &content.owner_index;
    v.layout = &content.layout;
    v.origin_y = dy_pt;
    v.pinned_page = pinned;
    return v;
}

/**
 * 流位置落在哪一块（块起点按块序单调）。
 * @param entries 每块的派生量
 * @param flow 流位置
 * @return 块下标；空块流时为 -1
 */
int blockAtFlow(const std::vector<BlockEntry>& entries, FlowPos flow) {
    if (entries.empty()) return -1;
    int lo = 0;
    int hi = static_cast<int>(entries.size()) - 1;
    int ans = 0;
    while (lo <= hi) {
        const int mid = lo + (hi - lo) / 2;
        if (entries[static_cast<size_t>(mid)].flow <= flow) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

/**
 * 块内流偏移 → 段内码点偏移（与 CaretResolver::cpInBlock 同一算式）。
 * @param block 块
 * @param rel 段内流偏移
 * @returns 段内码点偏移
 */
int cpInBlockOf(const BlockSpec& block, int rel) {
    const std::vector<InlineObject>& objs = block.objects;
    int consumed = 0;
    for (size_t j = 0; j < objs.size(); ++j) {
        const int opos = static_cast<int>(objs[j].cp) + static_cast<int>(j);
        if (rel == opos) return static_cast<int>(objs[j].cp);
        if (rel < opos) break;
        ++consumed;
    }
    return rel - consumed;
}

}  // namespace

void EditorEngine::ensureFindMatches() const {
    FindState& f = impl_->find_;
    if (!f.active || f.query_cps.empty()) {
        f.matches.clear();
        f.current = -1;
        f.matches_ready = false;
        f.rects.clear();
        f.rects_ready = false;
        return;
    }
    const doc::Doc& d = document();
    const int mode = static_cast<int>(impl_->mode_);
    const bool hf_valid = impl_->hf_.valid;
    const uint64_t hf_sig = hf_valid ? hfSignature(impl_->hf_) : 0;
    if (f.matches_ready && f.cache_doc_lo == d.lo && f.cache_doc_hi == d.hi &&
        f.cache_mode == mode && f.cache_hf_valid == hf_valid && f.cache_hf_sig == hf_sig) {
        return;
    }
    f.matches.clear();
    f.current = -1;
    f.last_replaced = 0;
    f.rects.clear();
    f.rects_ready = false;
    f.matches_ready = true;
    f.cache_doc_lo = d.lo;
    f.cache_doc_hi = d.hi;
    f.cache_mode = mode;
    f.cache_hf_valid = hf_valid;
    f.cache_hf_sig = hf_sig;
    if (!impl_->loaded_) return;

    const auto collect = [&](const StoryContent& c, doc::StoryId story) {
        const std::vector<FindTextHit> hits =
            findTextHits(c.stream.full(), c.stream.entries(), f.query_cps, f.match_case);
        for (const FindTextHit& h : hits) f.matches.push_back(FindMatch{story, h.lo, h.hi});
    };
    collect(impl_->body_, doc::bodyStory());
    if (!hf_valid) return;
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        const HfFragment& h = impl_->hf_.headers[v];
        if (h.root != kInvalidNodeId)
            collect(h.content,
                    doc::headerFooterStory(doc::StoryKind::Header, 0, static_cast<HfVariant>(v)));
    }
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        const HfFragment& ft = impl_->hf_.footers[v];
        if (ft.root != kInvalidNodeId)
            collect(ft.content,
                    doc::headerFooterStory(doc::StoryKind::Footer, 0, static_cast<HfVariant>(v)));
    }
}

void EditorEngine::ensureFindRects() const {
    FindState& f = impl_->find_;
    ensureFindMatches();
    if (!f.active || f.matches.empty()) {
        f.rects.clear();
        f.rects_ready = true;
        f.rects_layout_epoch = impl_->layout_epoch_;
        f.rects_density = impl_->cfg_.density;
        return;
    }
    const float density = impl_->cfg_.density;
    if (f.rects_ready && f.rects_layout_epoch == impl_->layout_epoch_ &&
        f.rects_density == density) {
        return;
    }
    f.rects.clear();
    f.rects_ready = true;
    f.rects_layout_epoch = impl_->layout_epoch_;
    f.rects_density = density;

    const auto resolverFor = [&](doc::StoryId story, CaretResolver* out) -> bool {
        const StoryContent* c = nullptr;
        float dy = 0.0f;
        int pinned = -1;
        if (story.isBody()) {
            c = &impl_->body_;
        } else {
            const HfFragment* frag = impl_->fragmentOf(story);
            if (frag == nullptr || frag->root == kInvalidNodeId) return false;
            c = &frag->content;
            dy = frag->dy_pt;
            pinned = 0;
        }
        if (c == nullptr || !c->flow.has_value()) return false;
        out->setView(positionViewOf(*c, dy, pinned));
        return true;
    };
    doc::StoryId cur_story{};
    bool have_resolver = false;
    CaretResolver resolver;
    for (size_t i = 0; i < f.matches.size(); ++i) {
        const FindMatch& m = f.matches[i];
        if (!have_resolver || m.story != cur_story) {
            resolver = CaretResolver{};
            if (!resolverFor(m.story, &resolver)) {
                have_resolver = false;
                continue;
            }
            cur_story = m.story;
            have_resolver = true;
        }
        if (!resolver.setSelection(Range{m.lo, m.hi})) continue;
        const std::vector<PageRect> prs = resolver.selectionRectsIn(0, 0);
        for (const PageRect& pr : prs) {
            if (!(pr.r_pt.w > 0.0f) || !(pr.r_pt.h > 0.0f)) continue;
            FindRect fr;
            fr.match = static_cast<int>(i);
            fr.page = m.story.isBody() ? pr.page : -1;
            fr.r_pt = pr.r_pt;
            f.rects.push_back(fr);
        }
    }
}

int EditorEngine::findStoryPage(doc::StoryId story) const {
    if (story.isBody()) return 0;
    if (!impl_->hf_.valid) return 0;
    const int v = static_cast<int>(story.variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return 0;
    const HfFragment(&slots)[kHeaderFooterVariantCount] =
        (story.kind == doc::StoryKind::Header) ? impl_->hf_.headers : impl_->hf_.footers;
    const int total = std::max(1, impl_->body_.layout.stats.page_count);
    for (int p = 0; p < total; ++p) {
        if (hfVariantForPage(slots, p) == v) return p;
    }
    return 0;
}

bool EditorEngine::findStoryOnPage(doc::StoryId story, int page) const {
    if (story.isBody()) return true;
    if (!impl_->hf_.valid) return false;
    const int v = static_cast<int>(story.variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return false;
    const HfFragment(&slots)[kHeaderFooterVariantCount] =
        (story.kind == doc::StoryKind::Header) ? impl_->hf_.headers : impl_->hf_.footers;
    return hfVariantForPage(slots, page) == v;
}

int EditorEngine::findMatchPage(int index) const {
    const FindState& f = impl_->find_;
    if (index < 0 || index >= static_cast<int>(f.matches.size())) return 0;
    const FindMatch& m = f.matches[static_cast<size_t>(index)];
    if (!m.story.isBody()) return findStoryPage(m.story);
    const StoryContent& c = impl_->body_;
    const std::vector<BlockEntry>& entries = c.stream.entries();
    const int block = blockAtFlow(entries, m.lo);
    const std::vector<BlockSpec>& blocks = c.stream.full();
    if (block < 0 || block >= static_cast<int>(blocks.size())) return 0;
    const int rel = m.lo - entries[static_cast<size_t>(block)].flow;
    const uint32_t cp =
        static_cast<uint32_t>(std::max(0, cpInBlockOf(blocks[static_cast<size_t>(block)], rel)));
    const std::vector<int>& lines = c.layout.linesOfBlock(block);
    for (int li : lines) {
        const LineBox& lb = c.layout.lines[static_cast<size_t>(li)];
        if (cp >= lb.first_cp && cp <= lb.last_cp) return lb.page;
    }
    if (!lines.empty()) return c.layout.lines[static_cast<size_t>(lines.back())].page;
    return 0;
}

std::string EditorEngine::findResultJson() const {
    ensureFindMatches();
    const FindState& f = impl_->find_;
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    for (size_t i = 0; i < f.matches.size(); ++i) {
        const FindMatch& m = f.matches[i];
        nlohmann::ordered_json item = nlohmann::ordered_json::object();
        item["story"] = doc::storySlot(m.story);
        item["from"] = m.lo;
        item["to"] = m.hi;
        item["page"] = findMatchPage(static_cast<int>(i));
        arr.push_back(std::move(item));
    }
    j["matches"] = std::move(arr);
    j["current"] = f.current;
    j["replaced"] = f.last_replaced;
    return j.dump();
}

EditOutcome EditorEngine::findText(const std::string& query, bool match_case) {
    if (!impl_->loaded_) return {};
    if (query.empty()) return clearSearch();
    std::vector<uint32_t> cps = utf8ToCodepoints(query);
    if (cps.empty()) return clearSearch();
    FindState& f = impl_->find_;
    f.active = true;
    f.query = query;
    f.query_cps = std::move(cps);
    f.match_case = match_case;
    f.last_replaced = 0;
    f.current = -1;
    f.matches_ready = false;
    f.rects_ready = false;
    if (!impl_->hf_.valid) refreshHeaderFooter();
    ensureFindMatches();
    return {true, Present::Repaint};
}

EditOutcome EditorEngine::clearSearch() {
    FindState& f = impl_->find_;
    const bool had = f.active || !f.matches.empty() || f.current >= 0 || f.last_replaced != 0;
    f = FindState{};
    if (!had) return {};
    return {true, Present::Repaint};
}

bool EditorEngine::gotoFindMatch(int index) {
    FindState& f = impl_->find_;
    if (index < 0 || index >= static_cast<int>(f.matches.size())) return false;
    const FindMatch m = f.matches[static_cast<size_t>(index)];
    if (m.story != impl_->story_) {
        if (!m.story.isBody()) {
            impl_->story_page_ = findStoryPage(m.story);
            if (!impl_->setStory(m.story)) return false;
        } else if (!impl_->setStory(doc::bodyStory())) {
            return false;
        }
    }
    impl_->image_sel_ = kInvalidNodeId;
    if (!impl_->caret_.setSelection(Range{m.lo, m.hi})) return false;
    syncCellSelection();
    return true;
}

EditOutcome EditorEngine::findNext() {
    if (!impl_->loaded_) return {};
    ensureFindMatches();
    FindState& f = impl_->find_;
    if (!f.active || f.matches.empty()) {
        f.current = -1;
        return {};
    }
    f.last_replaced = 0;
    const int n = static_cast<int>(f.matches.size());
    int idx = -1;
    if (f.current >= 0 && f.current < n) {
        idx = (f.current + 1) % n;
    } else {
        const FlowPos ref = impl_->caret_.caret();
        for (int i = 0; i < n; ++i) {
            const FindMatch& m = f.matches[static_cast<size_t>(i)];
            if (m.story == impl_->story_ && m.lo >= ref) {
                idx = i;
                break;
            }
        }
        if (idx < 0) idx = 0;
    }
    if (!gotoFindMatch(idx)) return {};
    f.current = idx;
    return {true, Present::Repaint};
}

EditOutcome EditorEngine::findPrev() {
    if (!impl_->loaded_) return {};
    ensureFindMatches();
    FindState& f = impl_->find_;
    if (!f.active || f.matches.empty()) {
        f.current = -1;
        return {};
    }
    f.last_replaced = 0;
    const int n = static_cast<int>(f.matches.size());
    int idx = -1;
    if (f.current >= 0 && f.current < n) {
        idx = (f.current + n - 1) % n;
    } else {
        const FlowPos ref = impl_->caret_.caret();
        for (int i = n - 1; i >= 0; --i) {
            const FindMatch& m = f.matches[static_cast<size_t>(i)];
            if (m.story == impl_->story_ && m.lo < ref) {
                idx = i;
                break;
            }
        }
        if (idx < 0) idx = n - 1;
    }
    if (!gotoFindMatch(idx)) return {};
    f.current = idx;
    return {true, Present::Repaint};
}

EditOutcome EditorEngine::replaceCurrent(const std::string& text) {
    if (!impl_->loaded_) return {};
    if (!impl_->hf_.valid) refreshHeaderFooter();
    ensureFindMatches();
    FindState& f = impl_->find_;
    if (!f.active || f.current < 0 || f.current >= static_cast<int>(f.matches.size())) return {};
    const FindMatch m = f.matches[static_cast<size_t>(f.current)];
    if (m.story != impl_->story_ && !gotoFindMatch(f.current)) return {};
    const int got = impl_->edit_.replaceRanges({Range{m.lo, m.hi}}, text, doc::MergeRun::None);
    if (got <= 0) return {};
    relayout();
    const FlowPos after = impl_->caret_.caret();
    f.matches_ready = false;
    f.current = -1;
    ensureFindMatches();
    int next = -1;
    for (int i = 0; i < static_cast<int>(f.matches.size()); ++i) {
        const FindMatch& cand = f.matches[static_cast<size_t>(i)];
        if (cand.story == m.story && cand.lo >= after) {
            next = i;
            break;
        }
    }
    if (next < 0 && !f.matches.empty()) next = 0;
    if (next >= 0 && gotoFindMatch(next)) {
        f.current = next;
    } else {
        if (m.story != impl_->story_) {
            if (!m.story.isBody()) {
                impl_->story_page_ = findStoryPage(m.story);
                impl_->setStory(m.story);
            } else {
                impl_->setStory(doc::bodyStory());
            }
        }
        impl_->caret_.setCaretAtFlow(after);
        f.current = -1;
    }
    f.last_replaced = 1;
    return {true, Present::RepaintAfterEdit};
}

EditOutcome EditorEngine::replaceAll(const std::string& text) {
    if (!impl_->loaded_) return {};
    if (!impl_->hf_.valid) refreshHeaderFooter();
    ensureFindMatches();
    FindState& f = impl_->find_;
    if (!f.active || f.matches.empty()) {
        f.last_replaced = 0;
        return {};
    }
    std::vector<doc::StoryId> stories;
    stories.push_back(doc::bodyStory());
    for (int v = 0; v < kHeaderFooterVariantCount; ++v)
        stories.push_back(
            doc::headerFooterStory(doc::StoryKind::Header, 0, static_cast<HfVariant>(v)));
    for (int v = 0; v < kHeaderFooterVariantCount; ++v)
        stories.push_back(
            doc::headerFooterStory(doc::StoryKind::Footer, 0, static_cast<HfVariant>(v)));

    const doc::StoryId orig_story = impl_->story_;
    const int orig_page = impl_->story_page_;
    const CaretResolver orig_caret = impl_->caret_;
    const auto orig_stash = impl_->caret_stash_;
    bool committed = false;
    int total = 0;
    doc::StoryId first_story{};
    int first_page = 0;
    for (const doc::StoryId& story : stories) {
        std::vector<Range> ranges;
        for (const FindMatch& m : f.matches) {
            if (m.story == story) ranges.push_back(Range{m.lo, m.hi});
        }
        if (ranges.empty()) continue;
        if (story != impl_->story_) {
            if (!story.isBody()) {
                impl_->story_page_ = findStoryPage(story);
                if (!impl_->setStory(story)) continue;
            } else if (!impl_->setStory(doc::bodyStory())) {
                continue;
            }
        }
        const doc::MergeRun merge = committed ? doc::MergeRun::Continue : doc::MergeRun::Start;
        const int got = impl_->edit_.replaceRanges(ranges, text, merge);
        if (got > 0) {
            if (!committed) {
                first_story = story;
                first_page = story.isBody() ? 0 : impl_->story_page_;
            }
            committed = true;
            total += got;
        }
    }
    if (!committed) {
        impl_->story_ = orig_story;
        impl_->story_page_ = orig_page;
        impl_->caret_ = orig_caret;
        impl_->caret_stash_ = orig_stash;
        refreshViews();
        f.last_replaced = 0;
        return {};
    }
    if (impl_->story_ != first_story) {
        if (!first_story.isBody()) impl_->story_page_ = first_page;
        impl_->setStory(first_story);
    }
    relayout();
    f.matches_ready = false;
    f.current = -1;
    ensureFindMatches();
    f.last_replaced = total;
    return {true, Present::RepaintAfterEdit};
}

}  // namespace heditor
