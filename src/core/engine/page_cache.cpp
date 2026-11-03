/**
 * 页缓存的实现：淘汰、脏矩形合并、新鲜度判定。
 *
 * 这三件事都要看"页面上哪一块、什么几何"，与文档内容无关，所以整块搬到这里；判据
 * （逐像素的帧审计、脏矩形面积）一条没改，搬动本身不改行为。
 */
#include "core/engine/page_cache.h"

#include <algorithm>

#include "core/engine/page_scene.h"

namespace heditor {
namespace {

/**
 * 页位图缓存的总字节预算。
 *
 * 页位图的大小随缩放与屏幕像素比变：A4 在 100%、2 倍屏上一页约 14 MB，1 倍屏上 3.6 MB。
 * 按页数留几张的话，同一份代码在两块屏上留下的内存差四倍 —— 要么小屏上白占，要么大屏上
 * 滚动一回头就得整页重光栅（重画一页比留着它贵一个数量级）。
 */
constexpr std::size_t kPageCacheBudgetBytes = 96u * 1024u * 1024u;

/**
 * 两个矩形相接或相交（容差一像素）。
 *
 * 容差给一像素是因为脏矩形来自浮点几何，同一块像素两次算出来可能差零点几磅：
 * 不认这点容差，光标"擦旧画新"那两块永远并不成一块，宿主收到两条挨着的窄条。
 */
bool rectsTouch(const Rect& a, const Rect& b) {
    return a.x <= b.x + b.w + 1.0f && b.x <= a.x + a.w + 1.0f && a.y <= b.y + b.h + 1.0f &&
           b.y <= a.y + a.h + 1.0f;
}

}  // namespace

bool PageCache::setSignature(uint64_t sig) {
    if (sig == sig_) return false;
    sig_ = sig;
    dirty_.clear();
    return true;
}

PageSlot* PageCache::find(int page) {
    const auto it = slots_.find(page);
    return (it == slots_.end()) ? nullptr : &it->second;
}

const PageSlot* PageCache::find(int page) const {
    const auto it = slots_.find(page);
    return (it == slots_.end()) ? nullptr : &it->second;
}

PageSlot& PageCache::at(int page) { return slots_[page]; }

bool PageCache::contains(int page) const { return slots_.find(page) != slots_.end(); }

void PageCache::clear() {
    slots_.clear();
    dirty_.clear();
}

void PageCache::clearDirty() { dirty_.clear(); }

void PageCache::erase(int page) {
    slots_.erase(page);
    dirty_.erase(page);
}

void PageCache::trim(int first_page, int count) {
    // 窗口内一页都不丢：它们是下一拍很可能还要用的，而且页位图就是导出像素的唯一来源。
    //   窗口外按"离窗口多远"淘汰，另加一份字节预算（见 kPageCacheBudgetBytes）——
    //   只按页数留的话，同一份代码在两块屏上留下的内存差四倍，而滚动回头时重画一页
    //   比留着它贵一个数量级。
    const std::size_t keep_min = static_cast<std::size_t>(std::max(count + 2, 4));
    std::size_t total = 0;
    for (const auto& kv : slots_) total += kv.second.px.byteSize();
    if (slots_.size() <= keep_min && total <= kPageCacheBudgetBytes) return;
    std::vector<std::pair<int, int>> far;  // (距离, 页号)
    far.reserve(slots_.size());
    for (const auto& kv : slots_) {
        const int p = kv.first;
        if (p >= first_page && p < first_page + count) continue;
        const int d = (p < first_page) ? (first_page - p) : (p - (first_page + count - 1));
        far.push_back({d, p});
    }
    // 远处先丢；同样远的先丢页号大的（往回滚更可能先用到小页号）。
    std::sort(far.begin(), far.end(),
              [](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                  if (a.first != b.first) return a.first > b.first;
                  return a.second > b.second;
              });
    for (const auto& e : far) {
        if (slots_.size() <= keep_min && total <= kPageCacheBudgetBytes) break;
        const PageSlot* slot = find(e.second);
        if (slot != nullptr) total -= std::min(total, slot->px.byteSize());
        erase(e.second);
    }
}

bool PageCache::fresh(int page, const PageScene& scene, int px_w, int px_h) const {
    const PageSlot* pb = find(page);
    if (pb == nullptr || !pb->valid) return false;
    if (pb->px.width() != px_w || pb->px.height() != px_h) return false;
    // 场景之外还有一份"光栅配置"的签名：缩放、页度量这些共同参数变了，场景本身
    //   看不出来，但画出来的像素不一样。签名是这里唯一的判据。
    if (pb->raster_sig != sig_) return false;
    if (!pb->scene) return false;
    return pb->scene->root == scene.root;
}

bool PageCache::usable(int page, int px_w, int px_h) const {
    const PageSlot* pb = find(page);
    if (pb == nullptr || !pb->valid) return false;
    if (pb->px.width() != px_w || pb->px.height() != px_h) return false;
    return pb->raster_sig == sig_;
}

void PageCache::noteDirty(int page, const Rect& r) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    std::vector<Rect>& v = dirty_[page];
    v.push_back(r);
    bool merged = true;
    while (merged) {
        merged = false;
        for (size_t i = 0; i < v.size() && !merged; ++i) {
            for (size_t j = i + 1; j < v.size(); ++j) {
                if (!rectsTouch(v[i], v[j])) continue;
                v[i] = rectUnion(v[i], v[j]);
                v.erase(v.begin() + static_cast<std::ptrdiff_t>(j));
                merged = true;
                break;
            }
        }
    }
    if (v.size() > 16) {
        Rect u = v.front();
        for (const Rect& q : v) u = rectUnion(u, q);
        v.assign(1, u);
    }
}

std::vector<Rect> PageCache::takeDirty(int page) {
    std::vector<Rect> out;
    const auto it = dirty_.find(page);
    if (it == dirty_.end()) return out;
    out.swap(it->second);
    dirty_.erase(it);
    return out;
}

std::vector<int> PageCache::pagesWrittenThisFrame() const {
    std::vector<int> pages;
    pages.reserve(dirty_.size());
    for (const auto& kv : dirty_) {
        if (!kv.second.empty()) pages.push_back(kv.first);
    }
    std::sort(pages.begin(), pages.end());
    return pages;
}

void PageCache::clearOverlaysOutside(int first_page, int count) {
    for (auto& kv : slots_) {
        if (kv.first >= first_page && kv.first < first_page + count) continue;
        kv.second.overlay.items.clear();
        kv.second.overlay.root = 0;
    }
}

}  // namespace heditor
