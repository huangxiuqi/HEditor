#include "core/doc/document.h"

#include "core/doc/internal.h"

#include <cstring>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace heditor::doc {

/**
 * 模块内部工具。用命名空间而不是匿名命名空间，是因为步骤层要复用同一份路径复制：
 * 两处各写一份的话，"改一段"就会有两条构造路径，哈希迟早对不上。
 */
namespace detail {

void hashLength(Hasher& h, const Length& v) {
    h.u8(static_cast<uint8_t>(v.kind));
    h.i64(static_cast<int64_t>(v.abs_emu));
    h.i64(v.num);
    h.i64(v.den);
}

void hashColor(Hasher& h, const Color& c) {
    h.u8(c.r);
    h.u8(c.g);
    h.u8(c.b);
    h.u8(c.a);
}

/**
 * 把一个字段值混进哈希。
 *
 * 可选字段先混"有没有设置"：三态（未设置 / 设成默认值）必须能区分，否则"取消了加粗"
 * 与"从没加粗过"算出同一个哈希。其余按类型分派，容器先混长度再逐项。
 *
 * 定义顺序就是依赖顺序（标量 / 枚举 → 容器 → 可选）：模板体里对 *v 的调用只看得到
 * 定义点之前的名字，std 里的类型不触发本命名空间的 ADL。
 * @param h 累加器
 * @param v 字段值
 */
void hashField(Hasher& h, bool v) { h.u64(v ? 1 : 0); }

void hashField(Hasher& h, int v) { h.i64(v); }

void hashField(Hasher& h, const Length& v) { hashLength(h, v); }

void hashField(Hasher& h, const Color& c) { hashColor(h, c); }

void hashField(Hasher& h, const WritingMode& wm) {
    h.u8(static_cast<uint8_t>(wm.inline_axis));
    h.u8(static_cast<uint8_t>(wm.block_flow));
    h.u8(static_cast<uint8_t>(wm.orientation));
}

void hashField(Hasher& h, const char* s) {
    // 语言是驻留字符串的裸指针，哈希必须按内容算：同一个标签在不同进程里的地址不一样。
    if (s) h.str(std::string(s));
}

template <class T>
    requires std::is_enum_v<T>
void hashField(Hasher& h, T v) {
    h.u64(static_cast<uint64_t>(v));
}

template <class T>
void hashField(Hasher& h, const std::vector<T>& v) {
    h.u64(static_cast<uint64_t>(v.size()));
    for (const T& x : v) hashField(h, x);
}

template <class T>
void hashField(Hasher& h, const std::optional<T>& v) {
    h.u64(v.has_value() ? 1 : 0);
    if (v) hashField(h, *v);
}

void hashCharFormat(Hasher& h, const CharFormat& f) {
    std::apply([&](auto... m) { (hashField(h, f.*m), ...); }, kCharFormatFields);
}

void hashParaPatch(Hasher& h, const ParaFormatPatch& p) {
    std::apply([&](auto... m) { (hashField(h, p.*m), ...); }, kParaFormatPatchFields);
}

void hashBorderSide(Hasher& h, const BorderSide& s) {
    h.u64(s.on ? 1 : 0);
    h.u8(static_cast<uint8_t>(s.style));
    hashLength(h, s.width);
    hashColor(h, s.color);
}

void hashAppearance(Hasher& h, const Appearance& a) {
    hashLength(h, a.width);
    h.u8(static_cast<uint8_t>(a.overflow));
    h.u8(static_cast<uint8_t>(a.underline));
    hashBorderSide(h, a.border.left);
    hashBorderSide(h, a.border.right);
    hashBorderSide(h, a.border.top);
    hashBorderSide(h, a.border.bottom);
    h.str(a.glyph.kind);
    hashLength(h, a.glyph.width);
    hashLength(h, a.glyph.size);
    hashColor(h, a.glyph.color);
    hashColor(h, a.glyph.fill);
    h.u8(static_cast<uint8_t>(a.align));
    h.str(a.placeholder);
    // 边界文本既改宽度也改字形，必须进载荷哈希：不进的话"改了边界"会被判成修订没变，
    //   编辑在入口就被当成空操作丢掉，画面上永远不变。
    h.str(a.boundaryOpen);
    h.str(a.boundaryClose);
    h.str(a.styleRef);
    h.str(a.invalidStyleRef);
}

/**
 * 表格三类记录的哈希：表格自己是列定义与列宽，行是三个开关与行高，格是两个跨度与对齐。
 *
 * 这些是容器几何：它们不改任何一块的文字，却决定块排成什么样。
 * 投影把外层的这几份哈希并进每个块的哈希，损伤定位按"自身哈希变了就整段算损伤"处理 ——
 * 两处合起来才等于"容器几何变了，它下面所有块都要重排"。
 */
void hashTableColumn(Hasher& h, const TableColumn& c) {
    h.str(c.field_ref);
    h.str(c.title);
    h.str(c.data_type);
    h.str(c.editor_style);
    hashLength(h, c.width);
    h.u8(static_cast<uint8_t>(c.align));
}

void hashTableSpec(Hasher& h, const TableSpec& t) {
    h.u64(t.columns.size());
    for (const TableColumn& c : t.columns) hashTableColumn(h, c);
    h.u64(t.grid_cols.size());
    for (const Length& l : t.grid_cols) hashLength(h, l);
    hashLength(h, t.width);
    h.u8(static_cast<uint8_t>(t.align));
}

void hashRowSpec(Hasher& h, const RowSpec& r) {
    h.u8(r.can_split_by_page ? 1 : 0);
    h.u8(r.is_header ? 1 : 0);
    h.u8(r.page_break_before ? 1 : 0);
    hashLength(h, r.height);
    h.u8(static_cast<uint8_t>(r.height_rule));
}

void hashCellSpec(Hasher& h, const CellSpec& c) {
    h.i64(c.row_span);
    h.i64(c.col_span);
    h.u8(static_cast<uint8_t>(c.v_align));
}

/**
 * 节记录的哈希：页面设置里每一样都会改排版（纸张、页边距、分节分页、页码重编、书写方向），
 * 所以全部进内容哈希。
 *
 * 页眉页脚的 root 是身份（指向本节的子树），不进哈希 —— 那棵子树本身是节的子节点，
 * 它的内容已经在节哈希里了。distance 与 linked 是记录本身，进。
 */
void hashSectionSpec(Hasher& h, const SectionSpec& sec) {
    h.u8(static_cast<uint8_t>(sec.paper.orient));
    hashLength(h, sec.paper.width);
    hashLength(h, sec.paper.height);
    hashLength(h, sec.margins.top);
    hashLength(h, sec.margins.bottom);
    hashLength(h, sec.margins.left);
    hashLength(h, sec.margins.right);
    hashLength(h, sec.gutter.size);
    h.u8(static_cast<uint8_t>(sec.gutter.side));
    h.u8(sec.mirror_margins ? 1 : 0);
    h.u8(static_cast<uint8_t>(sec.break_kind));
    h.u8(static_cast<uint8_t>(sec.valign));
    h.u8(static_cast<uint8_t>(sec.writing_mode.inline_axis));
    h.u8(static_cast<uint8_t>(sec.writing_mode.block_flow));
    h.u8(static_cast<uint8_t>(sec.writing_mode.orientation));
    h.u8(static_cast<uint8_t>(sec.numbering.format));
    h.i64(sec.numbering.start);
    h.u8(sec.numbering.restart ? 1 : 0);
    for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
        hashLength(h, sec.headers[v].distance);
        h.u8(sec.headers[v].linked_to_previous ? 1 : 0);
        hashLength(h, sec.footers[v].distance);
        h.u8(sec.footers[v].linked_to_previous ? 1 : 0);
    }
    // 属性袋按序遍历：std::map 本身有序，所以两个相等的袋子哈希相同。
    h.u64(sec.extra.size());
    for (const auto& kv : sec.extra) {
        h.str(kv.first);
        h.str(kv.second);
    }
    // 水印画在每一页的像素上，但不进任何块的内容 —— 它只能靠节哈希把页指纹带动起来。
    h.u8(sec.watermark.enabled ? 1 : 0);
    h.str(sec.watermark.text);
    h.f32(sec.watermark.size_pt);
    hashColor(h, sec.watermark.color);
    h.f32(sec.watermark.angle_deg);
}

/**
 * 图片、公式与域记录的哈希。
 *
 * 域的 cache 不在里面：它是求值结果，不是作者内容。把它算进内容哈希，会让"同一份文档求值
 * 前后"哈希不同 —— 撤销回到旧修订时对不上，而内容明明没变。它照样落盘（重新打开时先显示
 * 已有的值），往返判据对域另做一份逐字段比对。
 */
void hashImageSpec(Hasher& h, const ImageSpec& im) {
    h.str(im.resource_id);
    h.i64(im.px_w);
    h.i64(im.px_h);
    h.i64(im.dpi);
    hashLength(h, im.width);
    hashLength(h, im.height);
    h.u8(static_cast<uint8_t>(im.anchor));
    h.u8(static_cast<uint8_t>(im.wrap));
    h.f32(im.dx_pt);
    h.f32(im.dy_pt);
}

void hashFormulaSpec(Hasher& h, const FormulaSpec& f) {
    h.str(f.expr);
    h.u8(static_cast<uint8_t>(f.backend));
    hashLength(h, f.width);
    hashLength(h, f.height);
}

void hashFieldSpec(Hasher& h, const FieldSpec& f) {
    h.u8(static_cast<uint8_t>(f.kind));
    h.str(f.name);
}

/**
 * 控件特有层的哈希：一个控件只带自己那一组属性，但每一组都要整个进哈希。
 *
 * 变体下标先混进去，再按族逐字段混 —— 两个不同的族即使字段值撞了也不会得到同一个哈希。
 * @param h 哈希器
 * @param d 特有层
 */
void hashControlDetail(Hasher& h, const ControlDetail& d) {
    h.u8(static_cast<uint8_t>(d.index()));
    if (const auto* t = std::get_if<TextDetail>(&d)) {
        h.u8(static_cast<uint8_t>(t->filter));
        return;
    }
    if (const auto* c = std::get_if<ChoiceDetail>(&d)) {
        h.str(c->label);
        h.u64(c->options.size());
        for (const ControlOption& o : c->options) {
            h.str(o.value);
            h.str(o.label);
        }
        h.str(c->group);
        h.u8(static_cast<uint8_t>(c->multi ? 1 : 0));
        h.u8(static_cast<uint8_t>(c->content_locked ? 1 : 0));
        return;
    }
    if (const auto* dp = std::get_if<DropdownDetail>(&d)) {
        h.u64(dp->options.size());
        for (const ControlOption& o : dp->options) {
            h.str(o.value);
            h.str(o.label);
        }
        h.u8(static_cast<uint8_t>(dp->free_input ? 1 : 0));
        return;
    }
    if (const auto* dt = std::get_if<DateDetail>(&d)) {
        h.str(dt->format);
        h.u64(static_cast<uint64_t>(dt->units));
        return;
    }
    if (const auto* cu = std::get_if<CustomDetail>(&d)) {
        // props 是 std::map：遍历顺序由键定，跨进程稳定。
        h.u64(cu->props.size());
        for (const auto& kv : cu->props) {
            h.str(kv.first);
            h.str(kv.second);
        }
    }
}

/**
 * 控件记录的哈希。
 *
 * ControlSpec 的相等是默认生成的（加字段自动比），哈希不会自动跟着变 —— 漏一个字段的表现是
 * "改了这个属性，缓存照样命中"，画面上什么都不变。所以 doc_test 里逐字段构造只差一个字段的
 * 两份规格并断言哈希不同，那份清单要与这里的字段同步。
 */
void hashControlSpec(Hasher& h, const ControlSpec& c) {
    h.str(c.key);
    h.str(c.controlType);
    h.u8(static_cast<uint8_t>(c.valueShape));
    h.u64(c.value.flag ? 1 : 0);
    h.str(c.value.text);
    h.u64(c.value.items.size());
    for (const std::string& it : c.value.items) h.str(it);
    h.u64(c.readonly ? 1 : 0);
    h.u64(c.required ? 1 : 0);
    h.u64(c.structureLock ? 1 : 0);
    hashAppearance(h, c.appearance);
    h.str(c.validateRef);
    hashControlDetail(h, c.detail);
}

/**
 * 节点的完整哈希：自身哈希加孩子哈希。身份不进哈希（见文件头的说明）。
 */
void hashNode(Hasher& h, const Node& n) {
    hashSelf(h, n);
    h.u64(n.children.size());
    if (!n.children.empty()) {
        h.u64(n.children.aggregateLo());
        h.u64(n.children.aggregateHi());
    }
}

Ref withChildren(const Ref& node, std::vector<Ref> children) {
    return makeNodeFromChildren(node->id, node->kind, node->payload,
                                node->children.rebuilt(std::move(children)), node->hidden);
}

Ref withChildren(const Ref& node, Children children) {
    return makeNodeFromChildren(node->id, node->kind, node->payload, std::move(children),
                                node->hidden);
}

/**
 * 换掉一棵子树里的一个节点，沿路径复制。没找到时原样返回同一个指针 —— 结构共享要真的共享，
 * 否则"改一段"就退化成"复制全篇"。
 */
Ref replaceNode(const Ref& node, NodeId target, const Ref& replacement, bool* found) {
    if (node->id == target) {
        *found = true;
        return replacement;
    }
    bool any = false;
    std::vector<Ref> kids;
    kids.reserve(node->children.size());
    for (const Ref& c : node->children) {
        bool hit = false;
        Ref nc = replaceNode(c, target, replacement, &hit);
        any = any || hit;
        kids.push_back(std::move(nc));
    }
    if (!any) {
        *found = false;
        return node;
    }
    *found = true;
    return withChildren(node, std::move(kids));
}

/**
 * 按路径取到某一层的孩子表。路径越界时返回 nullptr：路径由步骤层给出，
 * 越界不该发生，但这一层读的是别人的指针，宁可返回空也不越界读。
 */
const Children* kidsAt(const Doc& doc, const std::vector<int>& path) {
    if (!doc.root) return nullptr;
    const Children* layer = &doc.root->children;
    if (layer == nullptr) return nullptr;
    for (int idx : path) {
        if (idx < 0 || idx >= static_cast<int>(layer->size())) return nullptr;
        const Ref& child = (*layer)[idx];
        if (!child) return nullptr;
        layer = &child->children;
    }
    return layer;
}

/**
 * 沿路径复制：把第 path[0] 个孩子换成 fn(它) 的结果，逐层换到根。
 * 走到终点才调用 fn；中间没命中的分支原样返回同一个指针 —— 结构共享就落在这一行上。
 */
Ref applyAtPath(const Ref& node, const std::vector<int>& path, size_t k,
                const std::function<Ref(const Ref&)>& fn) {
    if (k == path.size()) return fn(node);
    const int idx = path[k];
    if (idx < 0 || idx >= static_cast<int>(node->children.size())) return node;
    const Ref updated = applyAtPath(node->children[static_cast<size_t>(idx)], path, k + 1, fn);
    if (updated == node->children[static_cast<size_t>(idx)]) return node;
    return withChildren(node, node->children.withReplaced(static_cast<size_t>(idx), updated));
}

/**
 * 把"落点那一层的新孩子表"装回去，返回新的根。
 *
 * 顶层（path 为空）走正文那一节，容器内部沿路径换上去 —— 两个分支只差"叶子是谁"，
 * 编辑本身不关心自己在第几层。
 */
Ref withLeafChildren(const Doc& doc, const std::vector<int>& path, std::vector<Ref> kids) {
    // 路径的每一格都是"那一层孩子表里的下标"，起点是根：第一格是节，往后才是节里的内容。
    // 捕获的是引用：路径是一条链，fn 只会被调用一次，挪走孩子表之后不再读它。
    return applyAtPath(doc.root, path, 0,
                       [&kids](const Ref& n) { return withChildren(n, std::move(kids)); });
}

Ref runNode(NodeId id, std::vector<uint32_t> text, const CharFormat& marks,
            const std::string& style) {
    return runNode(id, Text(std::move(text)), marks, style);
}

Ref runNode(NodeId id, Text text, const CharFormat& marks, const std::string& style) {
    RunPayload p;
    p.text = std::move(text);
    p.marks = marks;
    p.style = style;
    return makeNode(id, NodeKind::TextRun, std::move(p), {});
}

/**
 * 一段文本追加到 cur；遇到段落标记收一段。
 */
void collectParas(const Ref& n, std::u32string* cur, std::vector<std::u32string>* out) {
    // 与 paras()、FlowIndex、投影同一口径：页眉页脚是另一条内容流，它们的段落不算正文段落。
    //   少了这一句，段数与段落文本就对不上，而症状只是"多出一段"。
    if (!inBodyFlow(n->kind)) return;
    if (n->kind == NodeKind::ParagraphMark) {
        out->push_back(std::move(*cur));
        *cur = std::u32string();
        return;
    }
    if (n->kind == NodeKind::TextRun) {
        const RunPayload& rp = std::get<RunPayload>(n->payload);
        for (uint32_t cp : rp.text) cur->push_back(static_cast<char32_t>(cp));
        return;
    }
    for (const Ref& c : n->children) collectParas(c, cur, out);
}

}  // namespace detail

/**
 * 本文件后半是公开实现。逐处写 detail:: 只会让"这是内部工具"变成噪声；命名空间仍在，
 * 跨文件仍认 detail，这里只是省掉同一文件内的限定。
 */
using namespace detail;

void Hasher::f32(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    u64(bits);
}

void Hasher::str(const std::string& s) {
    u64(s.size());
    for (unsigned char c : s) u64(c);
}

void hashSelf(Hasher& h, const Node& n) {
    h.u8(static_cast<uint8_t>(n.kind));
    h.u8(n.hidden ? 1 : 0);
    // 载荷用 std::visit 且最后一支带 static_assert：加一种载荷时裸 else 会把它静默按控件
    // 记录哈希，而这里要的是编不过。
    std::visit(
        [&h](const auto& p) {
            using T = std::decay_t<decltype(p)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                h.u64(0);
            } else if constexpr (std::is_same_v<T, RunPayload>) {
                h.u64(1);
                h.u64(p.text.size());
                for (uint32_t cp : p.text) h.u64(cp);
                hashCharFormat(h, p.marks);
                h.str(p.style);
            } else if constexpr (std::is_same_v<T, MarkPayload>) {
                h.u64(2);
                hashParaPatch(h, p.para);
                h.str(p.style);
                hashCharFormat(h, p.marks);
            } else if constexpr (std::is_same_v<T, ControlSpec>) {
                h.u64(3);
                hashControlSpec(h, p);
            } else if constexpr (std::is_same_v<T, TableSpec>) {
                h.u64(4);
                hashTableSpec(h, p);
            } else if constexpr (std::is_same_v<T, RowSpec>) {
                h.u64(5);
                hashRowSpec(h, p);
            } else if constexpr (std::is_same_v<T, CellSpec>) {
                h.u64(6);
                hashCellSpec(h, p);
            } else if constexpr (std::is_same_v<T, ImageSpec>) {
                h.u64(7);
                hashImageSpec(h, p);
            } else if constexpr (std::is_same_v<T, FormulaSpec>) {
                h.u64(8);
                hashFormulaSpec(h, p);
            } else if constexpr (std::is_same_v<T, FieldSpec>) {
                h.u64(9);
                hashFieldSpec(h, p);
            } else {
                static_assert(std::is_same_v<T, SectionSpec>, "新增载荷要在这里加一支");
                h.u64(10);
                hashSectionSpec(h, p);
            }
        },
        n.payload);
}

Ref makeNode(NodeId id, NodeKind kind, Payload payload, std::vector<Ref> children, bool hidden) {
    return makeNodeFromChildren(id, kind, std::move(payload), Children(std::move(children)),
                                hidden);
}

Ref makeNodeFromChildren(NodeId id, NodeKind kind, Payload payload, Children children,
                         bool hidden) {
    auto node = std::make_shared<Node>();
    node->id = id;
    node->kind = kind;
    node->hidden = hidden;
    node->payload = std::move(payload);
    node->children = std::move(children);
    // 段落数与哈希同一趟算出来：两者都只依赖孩子，分两趟走没有意义。它不进哈希 ——
    //   由内容唯一确定的量再哈希一遍，只会让"改一个看不见的字段"看起来像改了内容。
    node->paras_ = ((node->kind == NodeKind::ParagraphMark) ? 1 : 0) + node->children.paras();
    // 呈现态的那一份：隐藏子树整棵不产生块，所以它自己记 0，孩子也不必再数。
    int paras_display = 0;
    if (!node->hidden) {
        paras_display =
            ((node->kind == NodeKind::ParagraphMark) ? 1 : 0) + node->children.parasDisplay();
    }
    node->paras_display_ = paras_display;
    Hasher h;
    hashNode(h, *node);
    node->hash_lo_ = h.lo();
    node->hash_hi_ = h.hi();
    return node;
}

Doc adopt(Ref root, NodeId next_id) {
    Doc d;
    if (!root) return d;
    d.root = std::move(root);
    d.next_id = next_id;
    d.lo = d.root->hashLo();
    d.hi = d.root->hashHi();
    return d;
}

const Children* bodyOf(const Doc& doc) {
    if (!doc.root || doc.root->children.empty()) return nullptr;
    return &doc.root->children.front()->children;
}

const Node* findNode(const Doc& doc, NodeId id) {
    if (!doc.root) return nullptr;
    const Node* found = nullptr;
    // 显式栈：深层嵌套的文档不该把递归深度交给调用栈。根也要在栈里 —— 流位置 0 常常
    //   落在根上（各节之前），少了它，按节点号找根的调用一律拿到空指针。
    std::vector<const Node*> stack;
    stack.push_back(doc.root.get());
    while (!stack.empty() && found == nullptr) {
        const Node* n = stack.back();
        stack.pop_back();
        if (n->id == id) {
            found = n;
            break;
        }
        for (const Ref& c : n->children) stack.push_back(c.get());
    }
    return found;
}

const Node* parentOf(const Doc& doc, NodeId id) {
    if (!doc.root) return nullptr;
    std::vector<const Node*> stack;
    stack.push_back(doc.root.get());
    while (!stack.empty()) {
        const Node* n = stack.back();
        stack.pop_back();
        for (const Ref& c : n->children) {
            if (c->id == id) return n;
            stack.push_back(c.get());
        }
    }
    return nullptr;
}

NodeSpec toSpec(const Node& node) {
    NodeSpec s;
    s.kind = node.kind;
    s.hidden = node.hidden;
    if (const auto* run = std::get_if<RunPayload>(&node.payload)) {
        s.text = run->text.toVector();
        s.marks = run->marks;
        s.styleRef = run->style;
    } else if (const auto* mark = std::get_if<MarkPayload>(&node.payload)) {
        s.para = mark->para;
        s.styleRef = mark->style;
        s.marks = mark->marks;
    } else if (const auto* c = std::get_if<ControlSpec>(&node.payload)) {
        s.control = *c;
    } else if (const auto* t = std::get_if<TableSpec>(&node.payload)) {
        s.table = *t;
    } else if (const auto* r = std::get_if<RowSpec>(&node.payload)) {
        s.row = *r;
    } else if (const auto* c = std::get_if<CellSpec>(&node.payload)) {
        s.cell = *c;
    } else if (const auto* im = std::get_if<ImageSpec>(&node.payload)) {
        s.image = *im;
    } else if (const auto* f = std::get_if<FormulaSpec>(&node.payload)) {
        s.formula = *f;
    } else if (const auto* fd = std::get_if<FieldSpec>(&node.payload)) {
        s.field = *fd;
    }
    s.children.reserve(node.children.size());
    for (const Ref& c : node.children) s.children.push_back(toSpec(*c));
    return s;
}

Doc makeTextDoc(const std::vector<std::u32string>& paragraphs) {
    return makeTextDoc(paragraphs, ParaFormatPatch{});
}

Doc makeTextDoc(const std::vector<std::u32string>& paragraphs, const ParaFormatPatch& para) {
    NodeId next = 1;
    std::vector<Ref> kids;
    for (const std::u32string& p : paragraphs) {
        if (!p.empty()) {
            std::vector<uint32_t> cps;
            cps.reserve(p.size());
            for (char32_t c : p) cps.push_back(static_cast<uint32_t>(c));
            kids.push_back(runNode(next++, std::move(cps), CharFormat{}, std::string()));
        }
        kids.push_back(makeNode(next++, NodeKind::ParagraphMark, MarkPayload{para, "", {}}, {}));
    }
    Ref section = makeNode(next++, NodeKind::Section, SectionSpec{}, std::move(kids));
    Ref root = makeNode(next++, NodeKind::Document, {}, {std::move(section)});
    return adopt(std::move(root), next);
}

int paraCount(const Doc& doc) { return doc.root ? doc.root->paras() : 0; }

std::vector<std::u32string> paraTexts(const Doc& doc) {
    std::vector<std::u32string> out;
    if (!doc.root) return out;
    std::u32string cur;
    for (const Ref& c : doc.root->children) collectParas(c, &cur, &out);
    // 末尾没有结束标记的那一段：有内容就落一段。
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

bool checkSupportedLayout(const Doc& doc, std::string* why) {
    if (!doc.root) return true;

    const auto fail = [why](std::string message) {
        if (why != nullptr) *why = std::move(message);
        return false;
    };

    // 页眉页脚内容的支持范围：节下直接挂、孩子只有文字与段落标记。表格、图片、控件与域
    //   都还没有进片段的绘制路径，装进来就是"排版认得、画面看不见"的半截支持。
    const auto checkFragment = [&](const Node* root) {
        std::vector<const Node*> pending{root};
        while (!pending.empty()) {
            const Node* n = pending.back();
            pending.pop_back();
            if (n == nullptr) return false;
            if (n->kind != NodeKind::HeaderFooter && n->kind != NodeKind::ParagraphMark &&
                n->kind != NodeKind::TextRun) {
                return false;
            }
            for (const Ref& c : n->children) pending.push_back(c.get());
        }
        return true;
    };

    bool has_field = false;
    std::function<void(const Ref&)> scan = [&](const Ref& n) {
        if (!n) return;
        if (n->kind == NodeKind::Field) has_field = true;
        for (const Ref& c : n->children) scan(c);
    };
    scan(doc.root);
    if (has_field) return fail("域元素尚未进入排版输入");

    // 第一节的纸张与页边距：后面的节必须与它相同（整篇一份页度量）。
    const SectionSpec* first_spec = nullptr;

    for (const Ref& section : doc.root->children) {
        if (!section || section->kind != NodeKind::Section) continue;
        const auto* spec = std::get_if<SectionSpec>(&section->payload);
        if (spec == nullptr) return fail("节缺少节记录");
        const bool is_first = (first_spec == nullptr);

        // 纸张与页边距按"整篇一份"支持：引擎只有一套页度量，文档里记的那一份由装载时
        //   采用成配置（见 EditorEngine::adoptPageFromDocument）。多节各写各的仍拒绝 ——
        //   那是按节排版，不是现在的支持范围。
        if (is_first) {
            first_spec = spec;
        } else if (!(spec->paper == first_spec->paper) || !(spec->margins == first_spec->margins)) {
            return fail("按节页度量尚未参与排版");
        }

        // 页眉页脚与页度量同一档：引擎只画第一节的记录。其余节必须是"继承前一节"
        //   （root 无效、距离与链接都是默认值），否则就是按节的不同页眉页脚。
        for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
            for (int f = 0; f < 2; ++f) {
                const HeaderFooter& hf = (f == 0) ? spec->headers[v] : spec->footers[v];
                if (hf.empty() && hf.distance == Length{} && hf.linked_to_previous) continue;
                if (!is_first) return fail("按节页眉页脚尚未参与排版");
                if (hf.empty()) continue;
                const Node* node = findNode(doc, hf.root);
                if (node == nullptr || node->kind != NodeKind::HeaderFooter) {
                    return fail("页眉页脚的内容根不是片段容器");
                }
                if (parentOf(doc, hf.root) != section.get()) {
                    return fail("页眉页脚的内容片段必须直接挂在节下");
                }
                if (!checkFragment(node)) return fail("页眉页脚只支持文字");
            }
        }

        // 分节分页与第一节水印是支持的；其余节字段（纸张、页边距、装订线、页码等）
        // 还没有被排版消费。
        SectionSpec baseline;
        baseline.break_kind = spec->break_kind;
        baseline.watermark = spec->watermark;
        // 纸张与页边距在上面按"全篇相同"判过了，这里取本节的同一份，等于不再要求它们是默认值。
        baseline.paper = spec->paper;
        baseline.margins = spec->margins;
        // 页眉页脚同理：上面逐组判过位置与内容，这里让它们不再要求是默认值。
        for (int v = 0; v < kHeaderFooterVariantCount; ++v) {
            baseline.headers[v] = spec->headers[v];
            baseline.footers[v] = spec->footers[v];
        }
        if (!spec->sameAs(baseline)) return fail("按节页度量尚未参与排版");
    }
    return true;
}

}  // namespace heditor::doc
