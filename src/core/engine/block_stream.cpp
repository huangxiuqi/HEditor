#include "core/engine/block_stream.h"

namespace heditor {

doc::Projection BlockStream::project(const doc::Doc& doc, const StyleSheet& sheet,
                                     doc::ViewParams vp, const doc::BlockHistory* prev,
                                     const doc::BlockDamage* dmg) {
    doc::Projection res = doc::project(doc, sheet, vp, &full_, prev, dmg);
    // 一条记录的两半来自同一轮投影：extents 给局部尺寸，keys 给来源身份。派生量只能
    //   在这里换 —— 投影更新块流与换账是同一步，"块换了、账没换"没有写法。
    entries_.assign(res.extents.size(), BlockEntry{});
    for (size_t i = 0; i < res.extents.size(); ++i) {
        entries_[i].extent = res.extents[i];
        if (i < res.keys.size()) entries_[i].src = res.keys[i].source;
    }
    // 内容起点是 gap 的前缀和：gap 是"这一块之前那道界占几位"，普通段界一位（段落
    //   标记），表格格边界两位（出上一格 + 进这一格），正文第一段前面则是节边界。
    //   span 只在 extent 里存一次，这里加成起点之后不再有第二个副本要对齐。
    FlowPos cursor = 0;
    for (BlockEntry& e : entries_) {
        cursor += e.extent.gap;
        e.flow = cursor;
        cursor += e.extent.span;
    }
    return res;
}

void BlockStream::setFilter(bool active) {
    filter_active_ = active;
    if (!active) {
        filtered_objects_.clear();
        return;
    }
    // 一个都不显示（只读、或开关关掉）：对象表只留原子。筛是另算一份而不是改原件，
    //   名单会来回变（切只读、开关括号），原件动了被筛掉的边界就回不来。
    filtered_objects_.assign(full_.size(), {});
    for (size_t p = 0; p < full_.size(); ++p) {
        for (const InlineObject& o : full_[p].objects) {
            if (o.kind == InlineObjectKind::Atom) filtered_objects_[p].push_back(o);
        }
    }
}

const std::vector<InlineObject>& BlockStream::objectsFor(size_t para) const {
    static const std::vector<InlineObject> kNone;
    if (para >= full_.size()) return kNone;
    if (filter_active_) return filtered_objects_[para];
    return full_[para].objects;
}

}  // namespace heditor
