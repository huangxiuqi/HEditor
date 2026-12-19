/**
 * 域求值与宿主门面：扫描文档里的域节点，按排版结果与宿主上下文写回缓存。
 *
 * 求值只改缓存值，不产生编辑步骤：写回走 doc::writeFieldCaches（路径复制）与
 *   Session::adoptDerived，不压撤销栈也不清重做栈。页码与总页数是排版结果、需要迭代；
 *   打印日期与文档属性取宿主上下文，取出来就固定。
 */
#include "core/engine/api/engine.h"
#include "core/engine/engine_impl.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/doc/api/field_eval.h"
#include "core/utils/api/utf8.h"

namespace heditor {

namespace {

/**
 * 一个域节点的位置：所在流槽位与（片段时）变体 / 页眉页脚标记。
 */
struct FieldSite {
    /**
     * 域节点号。
     */
    NodeId id = kInvalidNodeId;

    /**
     * 域记录（含当前缓存）。
     */
    FieldSpec spec;

    /**
     * 流槽位：0 正文、1..3 页眉、4..6 页脚。
     */
    int slot = 0;

    /**
     * 在页眉页脚片段里时的变体。
     */
    int variant = -1;

    /**
     * 片段是不是页脚。
     */
    bool footer = false;

    /**
     * 是不是在页眉页脚片段里。
     */
    bool in_fragment = false;
};

/**
 * 递归收集一棵子树里的域节点。
 * @param n 子树根
 * @param slot 流槽位
 * @param variant 片段变体
 * @param footer 片段是不是页脚
 * @param in_fragment 是不是片段内
 * @param out 写回列表
 */
void collectSites(const doc::Ref& n, int slot, int variant, bool footer, bool in_fragment,
                  std::vector<FieldSite>* out) {
    if (!n) return;
    if (n->kind == NodeKind::Field) {
        FieldSite site;
        site.id = n->id;
        site.spec = std::get<FieldSpec>(n->payload);
        site.slot = slot;
        site.variant = variant;
        site.footer = footer;
        site.in_fragment = in_fragment;
        out->push_back(std::move(site));
    }
    for (const doc::Ref& c : n->children) {
        collectSites(c, slot, variant, footer, in_fragment, out);
    }
}

/**
 * 列出文档里的全部域节点（按文档顺序）。
 * @param d 修订
 * @return 域节点列表
 */
std::vector<FieldSite> scanFields(const doc::Doc& d) {
    std::vector<FieldSite> out;
    if (!d.root) return out;
    for (const doc::Ref& sec : d.root->children) {
        if (!sec) continue;
        if (sec->kind != NodeKind::Section) {
            collectSites(sec, 0, -1, false, false, &out);
            continue;
        }
        const auto* spec = std::get_if<SectionSpec>(&sec->payload);
        if (spec == nullptr) {
            collectSites(sec, 0, -1, false, false, &out);
            continue;
        }
        for (const doc::Ref& child : sec->children) {
            if (!child) continue;
            if (child->kind != NodeKind::HeaderFooter) {
                collectSites(child, 0, -1, false, false, &out);
                continue;
            }
            int variant = -1;
            bool footer = false;
            for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
                if (spec->headers[v].root == child->id) {
                    variant = v;
                    footer = false;
                    break;
                }
                if (spec->footers[v].root == child->id) {
                    variant = v;
                    footer = true;
                    break;
                }
            }
            const int slot = (variant < 0) ? 0 : ((footer ? 4 : 1) + variant);
            collectSites(child, slot, variant, footer, variant >= 0, &out);
        }
    }
    return out;
}

/**
 * 正文里的域所在页号：在排版结果里按原子句柄找它所在的行。
 * @param layout 正文排版结果
 * @param id 域节点号
 * @return 页号（0 基）；找不到时为 -1
 */
int bodyFieldPage(const LayoutResult& layout, NodeId id) {
    for (const LineBox& lb : layout.lines) {
        for (const LineCluster& c : lb.clusters) {
            const LineAtom* a = atomOf(c);
            if (a != nullptr && a->atom == InlineAtom::Field && a->owner == id) return lb.page;
        }
    }
    return -1;
}

/**
 * 片段里显示的页码缓存：取显示这一变体的各页里最宽的格式化页码文本（按 UTF-8 码点数
 * 比较，同宽取靠后页；位数最多的那个兼作页脚行的宽度预留）。
 * @param numbering 页码设置
 * @param set 六组片段
 * @param footer 页脚还是页眉
 * @param variant 变体
 * @param page_count 总页数
 * @param out 写回最宽的格式化页码文本
 * @return true = 至少有一页显示这一组；false = 这组不出现在任何页上
 */
bool widestVariantPageLabel(const PageNumbering& numbering, const HeaderFooterSet& set, bool footer,
                            int variant, int page_count, std::string* out) {
    if (!set.valid || variant < 0 || variant >= kHeaderFooterVariantCount) return false;
    const HfFragment(&slots)[kHeaderFooterVariantCount] = footer ? set.footers : set.headers;
    if (!slots[variant].present()) return false;
    bool found = false;
    size_t best = 0;
    for (int page = 0; page < page_count; ++page) {
        if (hfVariantForPage(slots, page) != variant) continue;
        const std::string label = formatPageNumber(pageNumberAt(numbering, page), numbering.format);
        const size_t cps = utf8ToCodepoints(label).size();
        if (!found || cps >= best) {
            found = true;
            best = cps;
            *out = label;
        }
    }
    return found;
}

}  // namespace

bool EditorEngine::evaluateFieldCaches() {
    if (!impl_->session_.has_value()) return false;
    const doc::Doc& d = document();
    const std::vector<FieldSite> sites = scanFields(d);
    if (sites.empty()) return false;
    const int page_count = std::max(1, impl_->body_.layout.stats.page_count);
    const PageNumbering numbering = pageNumbering();
    FieldContext ctx = impl_->field_ctx_;
    ctx.page_count = page_count;
    std::map<NodeId, std::string> updates;
    for (const FieldSite& site : sites) {
        std::optional<std::string> value;
        switch (site.spec.kind) {
            case FieldKind::PageCount:
                value = std::to_string(page_count);
                break;
            case FieldKind::PageNumber:
                if (site.in_fragment) {
                    // 页码域按"显示这一变体的各页里最宽的格式化文本"缓存：它同时是这枚域
                    //   在页眉页脚里的最宽取值，宽度按它预留之后其余页的页码不会挤动版面。
                    if (!impl_->hf_.valid) refreshHeaderFooter();
                    std::string label;
                    if (widestVariantPageLabel(numbering, impl_->hf_, site.footer, site.variant,
                                               page_count, &label)) {
                        value = std::move(label);
                    }
                } else {
                    const int page = bodyFieldPage(impl_->body_.layout, site.id);
                    if (page >= 0) {
                        value = formatPageNumber(pageNumberAt(numbering, page), numbering.format);
                    }
                }
                break;
            case FieldKind::PrintDate:
                value = ctx.print_date;
                break;
            case FieldKind::DocProperty: {
                const auto it = ctx.doc_properties.find(site.spec.name);
                value = (it == ctx.doc_properties.end()) ? std::string() : it->second;
                break;
            }
        }
        if (!value.has_value()) continue;
        if (*value == site.spec.cache) continue;
        updates[site.id] = *value;
    }
    if (updates.empty()) return false;
    doc::Doc next;
    if (!writeFieldCaches(d, updates, &next)) return false;
    return impl_->session_->adoptDerived(std::move(next));
}

EditOutcome EditorEngine::insertField(FieldKind kind, const std::string& name) {
    if (!impl_->loaded_ || !impl_->session_.has_value()) return {};
    if (!impl_->edit_.insertField(kind, name)) return {};
    relayout();
    return {true, Present::RepaintAfterEdit, {}};
}

std::string EditorEngine::fieldsJson() const {
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    if (!impl_->session_.has_value()) return arr.dump();
    for (const FieldSite& site : scanFields(document())) {
        nlohmann::ordered_json o = nlohmann::ordered_json::object();
        o["kind"] = fieldKindName(site.spec.kind);
        o["name"] = site.spec.name;
        o["cache"] = site.spec.cache;
        o["slot"] = site.slot;
        arr.push_back(std::move(o));
    }
    return arr.dump();
}

EditOutcome EditorEngine::setFieldContext(const std::string& print_date,
                                          const std::string& doc_props_json) {
    if (!impl_->loaded_ || !impl_->session_.has_value()) return {};
    std::map<std::string, std::string> props;
    if (!doc_props_json.empty()) {
        const nlohmann::json j = nlohmann::json::parse(doc_props_json, nullptr, false);
        if (j.is_discarded() || !j.is_object()) {
            return {false, Present::None, "文档属性表不是 JSON 对象"};
        }
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_string()) {
                return {false, Present::None, "文档属性的值必须是字符串"};
            }
            props[it.key()] = it.value().get<std::string>();
        }
    }
    FieldContext next = impl_->field_ctx_;
    next.print_date = print_date;
    next.doc_properties = std::move(props);
    if (next.print_date == impl_->field_ctx_.print_date &&
        next.doc_properties == impl_->field_ctx_.doc_properties) {
        return {};
    }
    impl_->field_ctx_ = std::move(next);
    relayout();
    return {true, Present::Repaint, {}};
}

PageNumbering EditorEngine::pageNumbering() const {
    if (!impl_->session_.has_value()) return PageNumbering{};
    const doc::Doc& d = document();
    if (!d.root || d.root->children.empty()) return PageNumbering{};
    const doc::Node* sec = d.root->children.front().get();
    if (sec == nullptr || sec->kind != NodeKind::Section) return PageNumbering{};
    const auto* s = std::get_if<SectionSpec>(&sec->payload);
    return s != nullptr ? s->numbering : PageNumbering{};
}

EditOutcome EditorEngine::setPageNumbering(PageNumberFormat format, int start, bool restart) {
    if (!impl_->loaded_ || !impl_->session_.has_value()) return {};
    const PageNumbering want{format, start, restart};
    if (pageNumbering() == want) return {};
    if (!impl_->edit_.setPageNumbering(want)) return {};
    relayout();
    return {true, Present::Repaint, {}};
}

}  // namespace heditor
