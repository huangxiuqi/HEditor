/**
 * 超链接与书签的引擎门面：查询、定位与切流。
 *
 * 改文档的四条走命令层（setLink / removeLink / insertBookmark / removeBookmark），这里只负责
 *   收尾重排；查链接、跟随锚点、列书签与定位书签都在这一层按当前流或正文流算。
 */
#include "core/engine/api/engine.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/engine/engine_impl.h"
#include "core/engine/link_scan.h"

namespace heditor {

namespace {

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
 * 块内流偏移 → 段内码点偏移（与 CaretResolver::cpInBlock 同一算式；书签原子按对象下标扣）。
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

/**
 * 正文里某个流位置所在的页号。
 * 按块起点找块，再按对象表换算段内码点，最后按行盒的码点范围找那一行 —— 书签零宽不占码点，
 *   它的 cp 就是插入点所在的位置，行盒首末码点一定盖得住它（段落末尾落到最后一行）。
 * @param body 正文产物
 * @param flow 流位置
 * @return 页号（0 起）；定位不到时为 0
 */
int pageOfBodyFlow(const StoryContent& body, FlowPos flow) {
    const std::vector<BlockEntry>& entries = body.stream.entries();
    const std::vector<BlockSpec>& blocks = body.stream.full();
    const int block = blockAtFlow(entries, flow);
    if (block < 0 || block >= static_cast<int>(blocks.size())) return 0;
    const int rel = flow - entries[static_cast<size_t>(block)].flow;
    const uint32_t cp =
        static_cast<uint32_t>(std::max(0, cpInBlockOf(blocks[static_cast<size_t>(block)], rel)));
    const std::vector<int>& lines = body.layout.linesOfBlock(block);
    for (int li : lines) {
        const LineBox& lb = body.layout.lines[static_cast<size_t>(li)];
        if (cp >= lb.first_cp && cp <= lb.last_cp) return lb.page;
    }
    if (!lines.empty()) return body.layout.lines[static_cast<size_t>(lines.back())].page;
    return 0;
}

}  // namespace

std::string EditorEngine::linkAtJson() const {
    if (!impl_->loaded_) return "{}";
    const StoryContent& content = impl_->activeContent();
    if (!content.flow.has_value()) return "{}";
    const Range sel = impl_->caret_.selection();
    const std::vector<LinkExtent> extents = collectLinkExtents(document(), *content.flow);
    const LinkExtent* ex = linkExtentAt(extents, sel.begin());
    if (ex == nullptr) return "{}";
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    j["target"] = ex->target;
    j["text"] = ex->text;
    j["from"] = ex->from;
    j["to"] = ex->to;
    return j.dump();
}

std::string EditorEngine::bookmarksJson() const {
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    if (!impl_->loaded_ || !impl_->body_.flow.has_value()) return arr.dump();
    struct Item {
        FlowPos pos = 0;
        std::string name;
    };
    std::vector<Item> items;
    for (const BookmarkHit& bm : collectBookmarks(document())) {
        int lo = -1;
        int hi = -1;
        if (!impl_->body_.flow->intervalOf(bm.id, &lo, &hi)) continue;
        items.push_back(Item{lo, bm.name});
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const Item& a, const Item& b) { return a.pos < b.pos; });
    for (const Item& it : items) {
        nlohmann::ordered_json j = nlohmann::ordered_json::object();
        j["name"] = it.name;
        j["pos"] = it.pos;
        j["page"] = pageOfBodyFlow(impl_->body_, it.pos);
        arr.push_back(std::move(j));
    }
    return arr.dump();
}

EditOutcome EditorEngine::setLink(const std::string& target, const std::string& text) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.setLink(target, text)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::removeLink() {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.removeLink()) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::insertBookmark(const std::string& name) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.insertBookmark(name)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::removeBookmark(const std::string& name) {
    if (!impl_->loaded_) return {};
    if (!impl_->edit_.removeBookmark(name)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

EditOutcome EditorEngine::gotoBookmark(const std::string& name) {
    if (!impl_->loaded_ || !impl_->body_.flow.has_value()) return {};
    FlowPos lo = -1;
    for (const BookmarkHit& bm : collectBookmarks(document())) {
        if (bm.name != name) continue;
        if (!impl_->body_.flow->intervalOf(bm.id, &lo, nullptr)) continue;
        break;
    }
    if (lo < 0) return {};
    if (!impl_->story_.isBody()) {
        if (!impl_->setStory(doc::bodyStory())) return {};
    }
    impl_->image_sel_ = kInvalidNodeId;
    if (!impl_->caret_.setSelection(Range{lo, lo})) return {};
    syncCellSelection();
    return {true, Present::Repaint, {}};
}

EditOutcome EditorEngine::followLink() {
    if (!impl_->loaded_) return {};
    const StoryContent& content = impl_->activeContent();
    if (!content.flow.has_value()) return {};
    const Range sel = impl_->caret_.selection();
    const std::vector<LinkExtent> extents = collectLinkExtents(document(), *content.flow);
    const LinkExtent* ex = linkExtentAt(extents, sel.begin());
    if (ex == nullptr) return {};
    // 只跟文档内锚点；外部 URL 由宿主读 linkAt 里的目标自行打开（引擎不替宿主开页面）。
    if (ex->target.size() <= 1 || ex->target[0] != '#') return {};
    return gotoBookmark(ex->target.substr(1));
}

}  // namespace heditor
