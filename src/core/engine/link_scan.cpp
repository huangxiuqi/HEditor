#include "core/engine/link_scan.h"

#include <algorithm>
#include <functional>

#include "core/utils/api/utf8.h"

namespace heditor {

std::vector<LinkExtent> collectLinkExtents(const doc::Doc& doc, const doc::FlowIndex& idx) {
    std::vector<LinkExtent> out;
    if (!doc.root) return out;
    std::function<void(const doc::Ref&)> walk = [&](const doc::Ref& n) {
        if (!n) return;
        if (n->kind == NodeKind::TextRun) {
            const auto& rp = std::get<doc::RunPayload>(n->payload);
            if (rp.marks.link.has_value() && !rp.marks.link->empty()) {
                int f = 0;
                int e = 0;
                if (idx.intervalOf(n->id, &f, &e) && e > f) {
                    LinkExtent ex;
                    ex.from = f;
                    ex.to = e;
                    ex.target = *rp.marks.link;
                    ex.text = codepointsToUtf8(rp.text.data(), rp.text.size());
                    for (const doc::Ref& c : n->children) walk(c);
                    out.push_back(std::move(ex));
                    return;
                }
            }
        }
        for (const doc::Ref& c : n->children) walk(c);
    };
    walk(doc.root);
    std::stable_sort(out.begin(), out.end(),
                     [](const LinkExtent& a, const LinkExtent& b) { return a.from < b.from; });
    std::vector<LinkExtent> merged;
    merged.reserve(out.size());
    for (LinkExtent& ex : out) {
        if (!merged.empty() && merged.back().to == ex.from && merged.back().target == ex.target) {
            merged.back().to = ex.to;
            merged.back().text += ex.text;
            continue;
        }
        merged.push_back(std::move(ex));
    }
    return merged;
}

const LinkExtent* linkExtentAt(const std::vector<LinkExtent>& extents, FlowPos flow) {
    for (const LinkExtent& ex : extents) {
        if (flow >= ex.from && flow < ex.to) return &ex;
    }
    for (const LinkExtent& ex : extents) {
        if (flow == ex.to) return &ex;
    }
    return nullptr;
}

std::vector<BookmarkHit> collectBookmarks(const doc::Doc& doc) {
    std::vector<BookmarkHit> out;
    if (!doc.root) return out;
    std::function<void(const doc::Ref&)> walk = [&](const doc::Ref& n) {
        if (!n) return;
        if (n->kind == NodeKind::Bookmark) {
            const auto* bm = std::get_if<BookmarkSpec>(&n->payload);
            if (bm != nullptr) out.push_back(BookmarkHit{n->id, bm->name});
        }
        for (const doc::Ref& c : n->children) walk(c);
    };
    walk(doc.root);
    return out;
}

const BookmarkHit* findBookmark(const std::vector<BookmarkHit>& hits, const std::string& name) {
    for (const BookmarkHit& h : hits) {
        if (h.name == name) return &h;
    }
    return nullptr;
}

}  // namespace heditor
