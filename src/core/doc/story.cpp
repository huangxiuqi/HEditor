/**
 * 内容流查询的实现。
 *
 * 只做"这条流的根是哪个节点"这一件事：流位置的编号交给 FlowIndex（它按根建一份），
 * 这里不重复任何展开规则。
 */
#include "core/doc/api/story.h"

#include <variant>

#include "core/doc/api/document.h"

namespace heditor::doc {

StoryId bodyStory() { return StoryId{}; }

StoryId headerFooterStory(StoryKind kind, uint16_t section, HfVariant variant) {
    StoryId s;
    s.kind = kind;
    s.section = section;
    s.variant = variant;
    return s;
}

int storySlot(StoryId story) {
    if (story.isBody()) return 0;
    if (story.section != 0) return -1;
    const int v = static_cast<int>(story.variant);
    if (v < 0 || v >= kHeaderFooterVariantCount) return -1;
    // 页眉 1..3、页脚 4..6：正文占 0，于是七条流一列排开，不重叠也不留洞。
    return (story.kind == StoryKind::Header ? 1 : 4) + v;
}

NodeId storyRoot(const Doc& doc, StoryId story) {
    if (!doc.root) return kInvalidNodeId;
    if (story.isBody()) return doc.root->id;
    // 节只数 Section 这一种孩子：根里还有别的块级内容，按位置取会数错。
    int seen = 0;
    for (const Ref& child : doc.root->children) {
        if (!child || child->kind != NodeKind::Section) continue;
        if (seen++ != story.section) continue;
        const auto* spec = std::get_if<SectionSpec>(&child->payload);
        if (spec == nullptr) return kInvalidNodeId;
        const int v = static_cast<int>(story.variant);
        if (v < 0 || v >= kHeaderFooterVariantCount) return kInvalidNodeId;
        return story.kind == StoryKind::Header ? spec->headers[v].root : spec->footers[v].root;
    }
    return kInvalidNodeId;
}

}  // namespace heditor::doc
