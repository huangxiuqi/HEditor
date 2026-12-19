#include "core/doc/field_spec.h"

#include <string>

#include "core/doc/document.h"

namespace heditor {

const char* fieldKindName(FieldKind kind) {
    switch (kind) {
        case FieldKind::PageNumber:
            return "pageNumber";
        case FieldKind::PageCount:
            return "pageCount";
        case FieldKind::PrintDate:
            return "printDate";
        case FieldKind::DocProperty:
            return "docProperty";
    }
    return "（未知）";
}

bool fieldKindFromName(const std::string& name, FieldKind* out) {
    if (out == nullptr) return false;
    const FieldKind all[] = {FieldKind::PageNumber, FieldKind::PageCount, FieldKind::PrintDate,
                             FieldKind::DocProperty};
    for (FieldKind k : all) {
        if (name == fieldKindName(k)) {
            *out = k;
            return true;
        }
    }
    return false;
}

bool isLayoutResult(FieldKind kind) {
    return kind == FieldKind::PageNumber || kind == FieldKind::PageCount;
}

std::string fieldValue(const FieldSpec& field, const FieldContext& ctx) {
    switch (field.kind) {
        case FieldKind::PageNumber:
            return formatPageNumber(ctx.page_number, ctx.page_format);
        case FieldKind::PageCount:
            return std::to_string(ctx.page_count);
        case FieldKind::PrintDate:
            return ctx.print_date;
        case FieldKind::DocProperty: {
            const auto it = ctx.doc_properties.find(field.name);
            return it == ctx.doc_properties.end() ? std::string() : it->second;
        }
    }
    return std::string();
}

}  // namespace heditor

namespace heditor {

namespace {

/**
 * 路径复制：递归改掉命中缓存的域节点，其余节点按原载荷与孩子重建（哈希由孩子重算）。
 * @param n 当前节点
 * @param caches 节点号 → 新缓存
 * @param changed 写回：有没有改动
 * @return 新节点（没改时返回原引用）
 */
doc::Ref rewriteCaches(const doc::Ref& n, const std::map<NodeId, std::string>& caches,
                       bool* changed) {
    if (!n) return n;
    if (n->kind == NodeKind::Field) {
        const auto it = caches.find(n->id);
        if (it != caches.end()) {
            const FieldSpec& old = std::get<FieldSpec>(n->payload);
            if (old.cache != it->second) {
                FieldSpec next = old;
                next.cache = it->second;
                *changed = true;
                return doc::makeNode(n->id, NodeKind::Field, std::move(next), {}, n->hidden);
            }
        }
        return n;
    }
    std::vector<doc::Ref> kids;
    kids.reserve(n->children.size());
    bool kid_changed = false;
    for (const doc::Ref& c : n->children) {
        doc::Ref next = rewriteCaches(c, caches, changed);
        if (next != c) kid_changed = true;
        kids.push_back(std::move(next));
    }
    if (!kid_changed) return n;
    return doc::makeNode(n->id, n->kind, n->payload, std::move(kids), n->hidden);
}

}  // namespace

bool writeFieldCaches(const doc::Doc& doc, const std::map<NodeId, std::string>& caches,
                      doc::Doc* out) {
    if (!doc.root || caches.empty()) return false;
    bool changed = false;
    doc::Ref root = rewriteCaches(doc.root, caches, &changed);
    if (!changed) return false;
    if (out != nullptr) *out = doc::adopt(std::move(root), doc.next_id);
    return true;
}

}  // namespace heditor
