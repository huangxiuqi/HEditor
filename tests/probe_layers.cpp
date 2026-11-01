/**
 * 探针：把一份文档 JSON 在修订、投影、排版三层里的实际表示导出成一份快照。
 *
 * 三层各用自己那套坐标：修订层是节点号加节点内槽位，投影层是块号加块内码点，
 * 排版层是行盒加簇。全局流位置只有一份，三层各自在它上面开一个窗口 —— 快照把
 * 同一位置的三套说法并排摆出来，好让人看清哪一层存了什么、换算发生在哪里。
 *
 * 不进 ctest：只导出数据，不下结论。
 */
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "core/compile/api/project.h"
#include "core/doc/api/document.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/serialize.h"
#include "core/engine/engine.h"
#include "core/utils/api/utf8.h"

#ifndef HEDITOR_NATIVE_ASSET_DIR
#define HEDITOR_NATIVE_ASSET_DIR "."
#endif

using namespace heditor;

namespace {

/**
 * JSON 字符串转义。控制字符按四位十六进制写，非 ASCII 原样透出。
 * @param s 原串
 * @returns 可放进 JSON 双引号的串
 */
std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

/**
 * 缩进 n 级（每级两格）。
 * @param out 目标串
 * @param n 级数
 */
void ind(std::string& out, int n) { out.append(static_cast<size_t>(n) * 2, ' '); }

/**
 * 行内对象的种类名。
 * @param k 种类
 * @returns 名字
 */
const char* objKindName(InlineObjectKind k) {
    switch (k) {
        case InlineObjectKind::ControlStart:
            return "ControlStart";
        case InlineObjectKind::ControlEnd:
            return "ControlEnd";
        case InlineObjectKind::Atom:
            return "Atom";
    }
    return "?";
}

/**
 * 读整个文件。
 * @param path 路径
 * @returns 内容；读不到时为空
 */
std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::string();
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/**
 * 这个偏移之前有几枚行内对象。与投影层 cpCount 的分家方式一致：对象不占码点。
 * @param objects 块的行内对象表
 * @param cp 码点偏移
 * @returns 前面的对象枚数
 */
int objectsBefore(const std::vector<InlineObject>& objects, int cp) {
    int before = 0;
    for (const InlineObject& o : objects) {
        if (static_cast<int>(o.cp) < cp) ++before;
    }
    return before;
}

/**
 * 三层的数据源。指针指向调用方栈上的对象，生命周期不超出一次导出。
 */
struct Snapshot {
    /**
     * 修订层的流索引。
     */
    const doc::FlowIndex* fi = nullptr;

    /**
     * 修订层的根。
     */
    const doc::Ref* root = nullptr;

    /**
     * 修订层本身（Doc：根、整篇哈希、水位）。导出 next_id 与 Doc 级哈希要用。
     */
    const doc::Doc* doc = nullptr;

    /**
     * 投影层的块流。
     */
    const std::vector<BlockSpec>* blocks = nullptr;

    /**
     * 投影层的块起点（与 blocks 同长）。
     */
    std::vector<FlowPos> starts;

    /**
     * 投影层的块内容跨度（与 blocks 同长）。
     */
    std::vector<int> spans;

    /**
     * 排版层的行盒。
     */
    const std::vector<LineBox>* lines = nullptr;

    /**
     * 投影产物本身（compile::Projection 的一次返回）。
     */
    const doc::Projection* proj = nullptr;

    /**
     * 排版产物本身（整份 LayoutResult，lines 只是其中一项）。
     */
    const LayoutResult* layout = nullptr;
};

/**
 * 流位置落在哪个块。块前的界（段界那几位）不属于任何块。
 * @param s 快照
 * @param flow 流位置
 * @param local 写回块内偏移
 * @returns 块号；不在任何块内时为 -1
 */
int blockOfFlow(const Snapshot& s, FlowPos flow, int* local) {
    for (size_t i = 0; i < s.starts.size(); ++i) {
        const FlowPos lo = s.starts[i];
        if (flow >= lo && flow < lo + s.spans[i]) {
            *local = flow - lo;
            return static_cast<int>(i);
        }
    }
    return -1;
}

/**
 * 块内偏移 → 码点偏移与侧别，是 localToFlow 的反函数。
 * @param objects 块的行内对象表
 * @param local 块内偏移
 * @param cp_len 段内码点数
 * @param cp 写回码点偏移
 * @returns 侧别（在该码点上跨过几枚边界）
 */
int localToCp(const std::vector<InlineObject>& objects, int local, int cp_len, int* cp) {
    int best_cp = 0;
    int best_side = 0;
    for (int k = 0; k <= cp_len; ++k) {
        const int at = k + objectsBefore(objects, k);
        if (at <= local) {
            best_cp = k;
            best_side = local - at;
        }
    }
    *cp = best_cp;
    return best_side;
}

/**
 * 64 位哈希的十六进制写法。
 * @param v 值
 * @returns 16 位小写十六进制
 */
std::string hex64(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

/**
 * 节点的载荷摘要。只列肉眼能看见的那一部分，marks、表格规格这些省略。
 * @param n 节点
 * @param local_len 写回节点内的槽位数：文本 run 是码点数，容器是子节点数
 * @returns JSON 对象
 */
std::string payloadJson(const doc::Node& n, size_t* local_len) {
    std::string out = "{";
    if (const doc::RunPayload* rp = std::get_if<doc::RunPayload>(&n.payload)) {
        *local_len = rp->text.size();
        // 全文，不截断：内存里就是整串，快照没理由只给前 48 个码点。
        out += "\"text\":\"" + esc(rp->text.utf8()) + "\"";
        out += ",\"cp_len\":" + std::to_string(rp->text.size());
        if (!rp->style.empty()) {
            out += ",\"style\":\"" + esc(rp->style) + "\"";
        }
    } else if (const doc::MarkPayload* mp = std::get_if<doc::MarkPayload>(&n.payload)) {
        if (!mp->style.empty()) {
            out += "\"style\":\"" + esc(mp->style) + "\"";
        }
    }
    out += "}";
    return out;
}

/**
 * 导出修订层：按内存的形状递归输出整棵树。
 *
 * 内存里节点就是 Node{id, kind, hidden, paras, paras_display, payload, children, hash}，
 * 孩子是嵌套的；这里照原样嵌，不摊平成带 parent 的数组。
 * @param s 快照
 * @param out 目标串
 * @returns 节点数
 */
int emitDocLayer(const Snapshot& s, std::string& out) {
    out += "  \"doc\": {\n";
    out +=
        "    \"shape_rule\": \"与内存同构：Node{id, kind, hidden, paras, paras_display, "
        "payload, children, hash}；children 嵌套，不是扁平表\",\n";
    out += "    \"pos_rule\": \"Pos{node, offset}：容器内 offset 是子槽位，文本内是码点下标\",\n";
    out += "    \"flow_rule\": \"容器两端各一位，文本按码点，原子与段落标记各一位，根不占位\",\n";
    out +=
        "    \"derived_rule\": \"flow / flow_span / block_end / slot_points / slot_flows 是导出时"
        "现算的诊断字段，节点里没有\",\n";
    out += "    \"root\": ";

    int node_count = 0;

    std::function<void(const doc::Ref&, int)> walk;
    walk = [&](const doc::Ref& n, int depth) {
        ++node_count;
        const int brace_ind = 2 + depth * 2;
        const int field_ind = 3 + depth * 2;

        int first = 0;
        int end = 0;
        const bool in_flow = s.fi->intervalOf(n->id, &first, &end);

        if (depth > 0) {
            out += "\n";
            ind(out, brace_ind);
        }
        out += "{\n";

        ind(out, field_ind);
        out += "\"id\":" + std::to_string(n->id);
        out += ",\"kind\":\"" + std::string(nodeKindName(n->kind)) + "\"";
        out += ",\"hidden\":";
        out += (n->hidden ? "true" : "false");
        out += ",\"paras\":" + std::to_string(n->paras());
        out += ",\"paras_display\":" + std::to_string(n->parasDisplay());
        out += ",\n";

        // 流区间与块界是现算的诊断字段，节点里没有这两样。
        ind(out, field_ind);
        if (in_flow) {
            out += "\"flow\":[" + std::to_string(first) + "," + std::to_string(end) + "]";
            out += ",\"flow_span\":" + std::to_string(end - first);
        } else {
            out += "\"flow\":null,\"flow_span\":0";
        }
        if (in_flow && n->kind == NodeKind::ParagraphMark) {
            int owner_block = -1;
            for (size_t bi = 0; bi < s.starts.size(); ++bi) {
                if (s.starts[bi] + s.spans[bi] == first) owner_block = static_cast<int>(bi);
            }
            out += ",\"block_end\":";
            out += (owner_block < 0 ? std::string("null") : std::to_string(owner_block));
        }
        out += ",\n";

        size_t local_len = n->children.size();
        ind(out, field_ind);
        out += "\"payload\":" + payloadJson(*n, &local_len);
        out += ",\"hash\":\"" + hex64(n->hashLo()) + hex64(n->hashHi()) + "\",\n";

        // 节点内偏移 → 全局流位置：前 8 个槽位给斜率，行内对象所在的槽位给台阶。
        std::vector<size_t> slots;
        const size_t cap = local_len < 8 ? local_len : 8;
        for (size_t k = 0; k <= cap; ++k) slots.push_back(k);
        if (n->kind == NodeKind::TextRun) {
            for (size_t bi = 0; bi < s.starts.size(); ++bi) {
                if (s.starts[bi] != first) continue;
                for (const InlineObject& o : (*s.blocks)[bi].objects) {
                    if (o.cp <= local_len) slots.push_back(o.cp);
                }
            }
        }
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        ind(out, field_ind);
        out += "\"slot_points\":[";
        for (size_t k = 0; k < slots.size(); ++k) {
            if (k > 0) out += ",";
            out += std::to_string(slots[k]);
        }
        out += "],\"slot_flows\":[";
        for (size_t k = 0; k < slots.size(); ++k) {
            if (k > 0) out += ",";
            out += std::to_string(s.fi->flowAt(Pos{n->id, static_cast<int>(slots[k])}));
        }
        out += "]";

        if (n->children.empty()) {
            out += ",\"children\":[]\n";
        } else {
            out += ",\"children\":[";
            for (size_t i = 0; i < n->children.size(); ++i) {
                if (i > 0) out += ",";
                walk(n->children[i], depth + 1);
            }
            out += "\n";
            ind(out, field_ind);
            out += "]\n";
        }
        ind(out, brace_ind);
        out += "}";
    };

    if (*s.root) walk(*s.root, 0);

    out += ",\n";
    // Doc 自己还带两样：整篇哈希与节点号水位 —— 它们不属于任何节点，但内存里就在 Doc 上。
    if (s.doc != nullptr) {
        out += "    \"doc_hash\": \"" + hex64(s.doc->lo) + hex64(s.doc->hi) + "\",\n";
        out += "    \"next_id\": " + std::to_string(s.doc->next_id) + ",\n";
    }
    out += "    \"node_count\": " + std::to_string(node_count) + ",\n";
    out += "    \"flow_size\": " + std::to_string(s.fi->size()) + "\n";
    out += "  },\n";
    return node_count;
}

/**
 * 浮点数的 JSON 写法：定点四位，去掉多余的零。
 * @param v 值
 * @returns 文本
 */
std::string num(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

/**
 * 布尔值的 JSON 写法。
 * @param v 值
 * @returns "true" 或 "false"
 */
const char* boolJson(bool v) { return v ? "true" : "false"; }

/**
 * 指针字段的 JSON 写法。指针值本身没有跨进程意义，只给空与非空。
 * @tparam T 指针目标类型
 * @param p 指针
 * @returns 0 = 空，1 = 非空
 */
template <typename T>
int ptrJson(const T* p) {
    return p == nullptr ? 0 : 1;
}

/**
 * 可空字符串：null 就是 null，不写成空串。
 * @param s 原串
 * @returns JSON 值
 */
std::string strOrNull(const char* s) {
    return s == nullptr ? std::string("null") : "\"" + esc(s) + "\"";
}

/**
 * 整数数组。
 * @param v 数组
 * @returns JSON 数组
 */
std::string intsJson(const std::vector<int>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i > 0) out += ",";
        out += std::to_string(v[i]);
    }
    out += "]";
    return out;
}

/**
 * 数组的 JSON 写法：空数组写成一行方括号，非空按元素一行、缩进六格。
 * @tparam T 元素类型
 * @tparam F 单元素转 JSON 的可调用物
 * @param items 数组
 * @param one 单元素转换
 * @returns JSON 数组
 */
template <typename T, typename F>
std::string arrayJson(const std::vector<T>& items, F one) {
    if (items.empty()) return "[]";
    std::string out = "[\n";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ",\n";
        ind(out, 3);
        out += one(items[i]);
    }
    out += "\n    ]";
    return out;
}

/**
 * 颜色（四通道 0~255）。
 * @param c 颜色
 * @returns JSON 对象
 */
std::string colorJson(const Color& c) {
    return "{\"r\":" + std::to_string(c.r) + ",\"g\":" + std::to_string(c.g) +
           ",\"b\":" + std::to_string(c.b) + ",\"a\":" + std::to_string(c.a) + "}";
}

/**
 * 书写模式：三个枚举都按内存里的整数值给。
 * @param w 书写模式
 * @returns JSON 对象
 */
std::string wmodeJson(const WritingMode& w) {
    return "{\"inline_axis\":" + std::to_string(static_cast<int>(w.inline_axis)) +
           ",\"block_flow\":" + std::to_string(static_cast<int>(w.block_flow)) +
           ",\"orientation\":" + std::to_string(static_cast<int>(w.orientation)) + "}";
}

/**
 * 行距三态。
 * @param s 行距
 * @returns JSON 对象
 */
std::string spacingJson(const LineSpacing& s) {
    return "{\"rule\":" + std::to_string(static_cast<int>(s.rule)) +
           ",\"factor\":" + num(s.factor) + ",\"exact_pt\":" + num(s.exact_pt) + "}";
}

/**
 * 字符格式 run。
 * @param r run
 * @returns JSON 对象
 */
std::string runJson(const FormatRun& r) {
    std::string out = "{\"cp_begin\":" + std::to_string(r.cp_begin);
    out += ",\"cp_end\":" + std::to_string(r.cp_end);
    out += ",\"font_index\":" + std::to_string(r.font_index);
    out += ",\"size_pt\":" + num(r.size_pt);
    out += ",\"weight\":" + num(r.weight);
    out += ",\"italic\":" + std::string(boolJson(r.italic));
    out += ",\"underline\":" + std::string(boolJson(r.underline));
    out += ",\"language\":" + strOrNull(r.language);
    out += ",\"fallback_font_indices\":" + intsJson(r.fallback_font_indices) + "}";
    return out;
}

/**
 * 行内原子种类的名字。
 * @param a 种类
 * @returns 名字
 */
const char* atomName(InlineAtom a) {
    switch (a) {
        case InlineAtom::None:
            return "None";
        case InlineAtom::Image:
            return "Image";
        case InlineAtom::Formula:
            return "Formula";
    }
    return "?";
}

/**
 * 括号侧别的名字。
 * @param b 侧别
 * @returns 名字
 */
const char* bracketName(BracketSide b) {
    switch (b) {
        case BracketSide::None:
            return "None";
        case BracketSide::Open:
            return "Open";
        case BracketSide::Close:
            return "Close";
    }
    return "?";
}

/**
 * 行内对象（块流里除文本之外的一项）。
 * @param o 对象
 * @returns JSON 对象
 */
std::string inlineObjJson(const InlineObject& o) {
    std::string out = "{\"cp\":" + std::to_string(o.cp);
    out += ",\"kind\":\"" + std::string(objKindName(o.kind)) + "\"";
    out += ",\"owner\":" + std::to_string(o.owner);
    out += ",\"read_only\":" + std::string(boolJson(o.read_only));
    out += ",\"w_pt\":" + num(o.w_pt);
    out += ",\"h_pt\":" + num(o.h_pt);
    out += ",\"atom\":\"" + std::string(atomName(o.atom)) + "\"";
    out += ",\"content_hash\":" + std::to_string(o.content_hash);
    out += ",\"floating\":" + std::string(boolJson(o.floating));
    out += ",\"hint\":\"" + esc(o.hint) + "\"";
    out += ",\"slot\":" + std::to_string(o.slot) + "}";
    return out;
}

/**
 * 一段的排版输入（块流的一项）。
 * @param b 块
 * @returns JSON 对象
 */
std::string blockSpecJson(const BlockSpec& b) {
    std::string out = "{\"text\":\"" + esc(b.textUtf8()) + "\"";
    out += ",\"cp_len\":" + std::to_string(b.cp_text.size());
    out += ",\"font_index\":" + std::to_string(b.font_index);
    out += ",\"size_pt\":" + num(b.size_pt);
    out += ",\"wm\":" + wmodeJson(b.wm);
    out += ",\"line_spacing\":" + spacingJson(b.line_spacing);
    out += ",\"space_before_pt\":" + num(b.space_before_pt);
    out += ",\"space_after_pt\":" + num(b.space_after_pt);
    out += ",\"page_break_before\":" + std::string(boolJson(b.page_break_before));
    out += ",\"language\":" + strOrNull(b.language);
    out += ",\"color\":" + colorJson(b.color);
    out += ",\"weight\":" + num(b.weight);
    out += ",\"italic\":" + std::string(boolJson(b.italic));
    out += ",\"underline\":" + std::string(boolJson(b.underline));
    out += ",\"fallback_font_indices\":" + intsJson(b.fallback_font_indices);
    out += ",\"runs\":" + arrayJson(b.runs, runJson);
    out += ",\"objects\":" + arrayJson(b.objects, inlineObjJson) + "}";
    return out;
}

/**
 * 一块的身份：内容哈希与来源。
 * @param k 身份
 * @returns JSON 对象
 */
std::string keyJson(const doc::BlockKey& k) {
    return "{\"hash\":\"" + hex64(k.hash.lo) + hex64(k.hash.hi) +
           "\",\"source\":{\"first\":" + std::to_string(k.source.first) +
           ",\"mark\":" + std::to_string(k.source.mark) + "}}";
}

/**
 * 一块的局部尺寸。
 * @param e 尺寸
 * @returns JSON 对象
 */
std::string extentJson(const doc::BlockExtent& e) {
    return "{\"span\":" + std::to_string(e.span) + ",\"gap\":" + std::to_string(e.gap) + "}";
}

/**
 * 控件在块坐标里的跨度。
 * @param c 跨度
 * @returns JSON 对象
 */
std::string controlJson(const doc::ControlSpan& c) {
    std::string out = "{\"node\":" + std::to_string(c.node ? c.node->id : kInvalidNodeId);
    out += ",\"block\":" + std::to_string(c.block);
    out += ",\"cp\":" + std::to_string(c.cp);
    out += ",\"end_block\":" + std::to_string(c.end_block);
    out += ",\"end_cp\":" + std::to_string(c.end_cp) + "}";
    return out;
}

/**
 * 行内槽（控件边界与原子）。
 * @param s 槽
 * @returns JSON 对象
 */
std::string slotJson(const doc::Slot& s) {
    std::string out = "{\"block\":" + std::to_string(s.block);
    out += ",\"cp\":" + std::to_string(s.cp);
    out += ",\"kind\":\"" + std::string(objKindName(s.kind)) + "\"";
    out += ",\"owner\":" + std::to_string(s.owner);
    out += ",\"slot\":" + std::to_string(s.slot) + "}";
    return out;
}

/**
 * 列宽（Auto / 绝对磅 / 百分比）。
 * @param w 列宽
 * @returns JSON 对象
 */
std::string widthJson(const WidthSpec& w) {
    return "{\"kind\":" + std::to_string(static_cast<int>(w.kind)) + ",\"pt\":" + num(w.pt) +
           ",\"ratio\":" + num(w.ratio) + "}";
}

/**
 * 表格行规格。
 * @param r 行
 * @returns JSON 对象
 */
std::string rowSpecJson(const LayoutRow& r) {
    std::string out = "{\"can_split_by_page\":" + std::string(boolJson(r.can_split_by_page));
    out += ",\"is_header\":" + std::string(boolJson(r.is_header));
    out += ",\"page_break_before\":" + std::string(boolJson(r.page_break_before));
    out += ",\"height_pt\":";
    out += (r.height_pt ? num(*r.height_pt) : std::string("null"));
    out += ",\"height_rule\":" + std::to_string(static_cast<int>(r.height_rule)) + "}";
    return out;
}

/**
 * 表格格规格。
 * @param c 格
 * @returns JSON 对象
 */
std::string cellJson(const LayoutCell& c) {
    std::string out = "{\"row\":" + std::to_string(c.row);
    out += ",\"cell\":" + std::to_string(c.cell);
    out += ",\"row_span\":" + std::to_string(c.row_span);
    out += ",\"col_span\":" + std::to_string(c.col_span);
    out += ",\"v_align\":" + std::to_string(static_cast<int>(c.v_align));
    out += ",\"first_block\":" + std::to_string(c.first_block) + "}";
    return out;
}

/**
 * 表格结构。
 * @param t 表格
 * @returns JSON 对象
 */
std::string tableJson(const LayoutTable& t) {
    std::string out = "{\"handle\":" + std::to_string(t.handle);
    out += ",\"width\":" + widthJson(t.width);
    out += ",\"align\":" + std::to_string(static_cast<int>(t.align));
    out += ",\"rows\":" + std::to_string(t.rows);
    out += ",\"cols\":" + std::to_string(t.cols);
    out += ",\"col_widths\":" + arrayJson(t.col_widths, widthJson);
    out += ",\"row_specs\":" + arrayJson(t.row_specs, rowSpecJson);
    out += ",\"cells\":" + arrayJson(t.cells, cellJson) + "}";
    return out;
}

/**
 * 浮动图的排版输入。
 * @param f 浮动
 * @returns JSON 对象
 */
std::string floatJson(const LayoutFloat& f) {
    std::string out = "{\"handle\":" + std::to_string(f.handle);
    out += ",\"para\":" + std::to_string(f.para);
    out += ",\"cp\":" + std::to_string(f.cp);
    out += ",\"w_pt\":" + num(f.w_pt);
    out += ",\"h_pt\":" + num(f.h_pt);
    out += ",\"wrap\":" + std::to_string(static_cast<int>(f.wrap));
    out += ",\"dx_pt\":" + num(f.dx_pt);
    out += ",\"dy_pt\":" + num(f.dy_pt);
    out += ",\"content_hash\":" + std::to_string(f.content_hash) + "}";
    return out;
}

/**
 * 投影诊断。
 * @param d 诊断
 * @returns JSON 对象
 */
std::string diagJson(const CompileDiagnostic& d) {
    return "{\"kind\":\"" + std::string(nodeKindName(d.kind)) +
           "\",\"node\":" + std::to_string(d.node) + ",\"detail\":\"" + esc(d.detail) + "\"}";
}

/**
 * 行内簇。
 * @param c 簇
 * @returns JSON 对象
 */
std::string clusterJson(const LineCluster& c) {
    std::string out = "{\"cp\":" + std::to_string(c.cp);
    out += ",\"inline_pt\":" + num(c.inline_pt);
    out += ",\"placeholder\":" + std::string(boolJson(c.placeholder));
    out += ",\"bracket_side\":\"" + std::string(bracketName(c.bracket_side)) + "\"";
    out += ",\"read_only\":" + std::string(boolJson(c.read_only));
    out += ",\"bracket_font\":" + std::to_string(ptrJson(c.bracket_font));
    out += ",\"owner_control\":" + std::to_string(c.owner_control);
    out += ",\"slot\":" + std::to_string(c.slot);
    out += ",\"atom\":\"" + std::string(atomName(c.atom)) + "\"";
    out += ",\"atom_h_pt\":" + num(c.atom_h_pt);
    out += ",\"control_hint\":" + std::string(boolJson(c.control_hint));
    out += ",\"content_hash\":" + std::to_string(c.content_hash) + "}";
    return out;
}

/**
 * 行盒里的一段横向区间。
 * @param sp 区间
 * @returns JSON 对象
 */
std::string spanJson(const LineBox::Span& sp) {
    return "{\"lo_pt\":" + num(sp.lo_pt) + ",\"hi_pt\":" + num(sp.hi_pt) + "}";
}

/**
 * 行盒。
 * @param lb 行盒
 * @returns JSON 对象
 */
std::string lineJson(const LineBox& lb) {
    std::string out = "{\"paragraph\":" + std::to_string(lb.paragraph);
    out += ",\"line\":" + std::to_string(lb.line);
    out += ",\"page\":" + std::to_string(lb.page);
    out += ",\"vertical\":" + std::string(boolJson(lb.vertical));
    out += ",\"sideways\":" + std::string(boolJson(lb.sideways));
    out += ",\"size_pt\":" + num(lb.size_pt);
    out += ",\"block_lo_pt\":" + num(lb.block_lo_pt);
    out += ",\"lead_top_pt\":" + num(lb.lead_top_pt);
    out += ",\"block_hi_pt\":" + num(lb.block_hi_pt);
    out += ",\"ascent_pt\":" + num(lb.ascent_pt);
    out += ",\"descent_pt\":" + num(lb.descent_pt);
    out += ",\"advance_pt\":" + num(lb.advance_pt);
    out += ",\"clip_text\":" + std::string(boolJson(lb.clip_text));
    out += ",\"inline_origin_pt\":" + num(lb.inline_origin_pt);
    out += ",\"inline_end_pt\":" + num(lb.inline_end_pt);
    out += ",\"first_cp\":" + std::to_string(lb.first_cp);
    out += ",\"last_cp\":" + std::to_string(lb.last_cp);
    out += ",\"cell_lo_pt\":" + num(lb.cell_lo_pt);
    out += ",\"cell_hi_pt\":" + num(lb.cell_hi_pt);
    out += ",\"cell_box_lo_pt\":" + num(lb.cell_box_lo_pt);
    out += ",\"cell_box_hi_pt\":" + num(lb.cell_box_hi_pt);
    out += ",\"cell_top_pt\":" + num(lb.cell_top_pt);
    out += ",\"cell_bottom_pt\":" + num(lb.cell_bottom_pt);
    out += ",\"bracket_font\":" + std::to_string(ptrJson(lb.bracket_font));
    out += ",\"bracket_axis_pt\":" + num(lb.bracket_axis_pt);
    out += ",\"spans\":" + arrayJson(lb.spans, spanJson);
    out += ",\"clusters\":" + arrayJson(lb.clusters, clusterJson) + "}";
    return out;
}

/**
 * 一个已落位的字形。
 * @param g 字形
 * @returns JSON 对象
 */
std::string glyphJson(const PlacedGlyph& g) {
    std::string out = "{\"glyph_id\":" + std::to_string(g.glyph_id);
    out += ",\"font\":" + std::to_string(ptrJson(g.font));
    out += ",\"x_pt\":" + num(g.x_pt);
    out += ",\"y_pt\":" + num(g.y_pt);
    out += ",\"italic\":" + std::string(boolJson(g.italic));
    out += ",\"underline\":" + std::string(boolJson(g.underline));
    out += ",\"size_pt\":" + num(g.size_pt);
    out += ",\"advance_pt\":" + num(g.advance_pt);
    out += ",\"weight\":" + num(g.weight);
    out += ",\"page\":" + std::to_string(g.page);
    out += ",\"line\":" + std::to_string(g.line);
    out += ",\"vertical\":" + std::string(boolJson(g.vertical));
    out += ",\"rotate_deg\":" + num(g.rotate_deg);
    out += ",\"cluster\":" + std::to_string(g.cluster);
    out += ",\"paragraph\":" + std::to_string(g.paragraph) + "}";
    return out;
}

/**
 * 块 → 行的索引，附排版走到这块起点时的状态。
 * @param p 索引项
 * @returns JSON 对象
 */
std::string paraIndexJson(const ParaIndex& p) {
    std::string out = "{\"line_begin\":" + std::to_string(p.line_begin);
    out += ",\"line_end\":" + std::to_string(p.line_end);
    out += ",\"glyph_begin\":" + std::to_string(p.glyph_begin);
    out += ",\"glyph_end\":" + std::to_string(p.glyph_end);
    out += ",\"cluster_count\":" + std::to_string(p.cluster_count);
    out += ",\"missing_count\":" + std::to_string(p.missing_count);
    out += ",\"font_run_count\":" + std::to_string(p.font_run_count);
    out += ",\"state_at_start\":{\"page_index\":" + std::to_string(p.state_at_start.page_index);
    out += ",\"cursor_y\":" + num(p.state_at_start.cursor_y);
    out += ",\"line_total\":" + std::to_string(p.state_at_start.line_total);
    out += ",\"bands\":[";
    for (size_t i = 0; i < p.state_at_start.bands.size(); ++i) {
        const FloatBand& b = p.state_at_start.bands[i];
        if (i > 0) out += ",";
        out += "{\"x0\":" + num(b.x0) + ",\"x1\":" + num(b.x1) + ",\"f0\":" + num(b.f0) +
               ",\"f1\":" + num(b.f1) + "}";
    }
    out += "]}}";
    return out;
}

/**
 * 页与块的碎片索引。
 * @param f 索引
 * @returns JSON 对象
 */
std::string fragmentIndexJson(const FragmentIndex& f) {
    auto frag = [](const FragmentIndex::Fragment& x) {
        return "{\"block\":" + std::to_string(x.block) + ",\"page\":" + std::to_string(x.page) +
               ",\"first_line\":" + std::to_string(x.first_line) +
               ",\"last_line\":" + std::to_string(x.last_line) + "}";
    };
    auto ints = [](const std::vector<int>& v) { return intsJson(v); };
    auto nested = [&](const std::vector<std::vector<int>>& v) {
        std::string out = "[";
        for (size_t i = 0; i < v.size(); ++i) {
            if (i > 0) out += ",";
            out += ints(v[i]);
        }
        out += "]";
        return out;
    };
    std::string out = "{\"page_lines\":" + nested(f.page_lines);
    out += ",\"fragments\":" + arrayJson(f.fragments, frag);
    out += ",\"page_fragments\":" + nested(f.page_fragments);
    out += ",\"block_lines\":" + nested(f.block_lines);
    out += ",\"page_glyphs\":" + nested(f.page_glyphs) + "}";
    return out;
}

/**
 * 已落位的表行。
 * @param r 行
 * @returns JSON 对象
 */
std::string placedRowJson(const PlacedRow& r) {
    std::string out = "{\"row\":" + std::to_string(r.row);
    out += ",\"page\":" + std::to_string(r.page);
    out += ",\"y\":" + num(r.y);
    out += ",\"h\":" + num(r.h);
    out += ",\"cont_top\":" + std::string(boolJson(r.cont_top));
    out += ",\"cont_bottom\":" + std::string(boolJson(r.cont_bottom)) + "}";
    return out;
}

/**
 * 已落位的表格。
 * @param t 表格
 * @returns JSON 对象
 */
std::string placedTableJson(const PlacedTable& t) {
    std::string out = "{\"handle\":" + std::to_string(t.handle);
    out += ",\"first_block\":" + std::to_string(t.first_block);
    out += ",\"x\":" + num(t.x);
    out += ",\"w\":" + num(t.w);
    out += ",\"rows\":" + std::to_string(t.rows);
    out += ",\"cols\":" + std::to_string(t.cols);
    out += ",\"col_x\":[";
    for (size_t i = 0; i < t.col_x.size(); ++i) {
        if (i > 0) out += ",";
        out += num(t.col_x[i]);
    }
    out += "]";
    out += ",\"cells\":" + arrayJson(t.cells, cellJson);
    out += ",\"placed\":" + arrayJson(t.placed, placedRowJson) + "}";
    return out;
}

/**
 * 已落位的浮动。
 * @param f 浮动
 * @returns JSON 对象
 */
std::string placedFloatJson(const PlacedFloat& f) {
    std::string out = "{\"handle\":" + std::to_string(f.handle);
    out += ",\"page\":" + std::to_string(f.page);
    out += ",\"x\":" + num(f.x);
    out += ",\"y\":" + num(f.y);
    out += ",\"w\":" + num(f.w);
    out += ",\"h\":" + num(f.h);
    out += ",\"wrap\":" + std::to_string(static_cast<int>(f.wrap));
    out += ",\"content_hash\":" + std::to_string(f.content_hash) + "}";
    return out;
}

/**
 * 排版统计。
 * @param s 统计
 * @returns JSON 对象
 */
std::string statsJson(const LayoutStats& s) {
    std::string out = "{\"page_count\":" + std::to_string(s.page_count);
    out += ",\"glyph_count\":" + std::to_string(s.glyph_count);
    out += ",\"placed_line_count\":" + std::to_string(s.placed_line_count);
    out += ",\"cluster_count\":" + std::to_string(s.cluster_count);
    out += ",\"missing_glyph_count\":" + std::to_string(s.missing_glyph_count);
    out += ",\"font_run_count\":" + std::to_string(s.font_run_count);
    out += ",\"shape_ms\":" + num(s.shape_ms);
    out += ",\"layout_ms\":" + num(s.layout_ms) + "}";
    return out;
}

/**
 * 导出投影层：按内存形状输出一次投影的全部产物。
 *
 * 字段顺序照抄 compile::Projection 的声明；数组一项一行，不折叠成"每块一行"的合成视图。
 * @param s 快照
 * @param out 目标串
 */
void emitProjectLayer(const Snapshot& s, std::string& out) {
    const doc::Projection& pj = *s.proj;

    out += "  \"project\": {\n";
    out +=
        "    \"shape_rule\": \"与内存同构：compile::Projection{keys, extents, blocks, reused, "
        "controls, slots, tables, floats, diagnostics, style_version}；枚举给内存里的整数值，"
        "指针字段 0/1 表示空/非空\",\n";
    out +=
        "    \"resident_note\": \"引擎常驻的那份是 ProjectionService：keys 落到 block_src、"
        "extents 落到 block_extents，绝对流位置另存 block_flow / block_flow_span；这里导的是 "
        "project() 的返回结构\",\n";
    out += "    \"style_version\": " + std::to_string(pj.style_version) + ",\n";
    out += "    \"reused\": " + std::to_string(pj.reused) + ",\n";
    out += "    \"keys\": " + arrayJson(pj.keys, keyJson) + ",\n";
    out += "    \"extents\": " + arrayJson(pj.extents, extentJson) + ",\n";
    out += "    \"blocks\": " + arrayJson(pj.blocks, blockSpecJson) + ",\n";
    out += "    \"controls\": " + arrayJson(pj.controls, controlJson) + ",\n";
    out += "    \"slots\": " + arrayJson(pj.slots, slotJson) + ",\n";
    out += "    \"tables\": " + arrayJson(pj.tables, tableJson) + ",\n";
    out += "    \"floats\": " + arrayJson(pj.floats, floatJson) + ",\n";
    out += "    \"diagnostics\": " + arrayJson(pj.diagnostics, diagJson) + "\n";
    out += "  },\n";
}

/**
 * 导出行内对象在块内的位置，供块流那一层与排版层对照。
 * @param s 快照
 * @param out 目标串
 */
void emitObjectMap(const Snapshot& s, std::string& out) {
    out += "  \"object_map\": [\n";
    bool first = true;
    const std::vector<BlockSpec>& blocks = *s.blocks;
    for (size_t i = 0; i < blocks.size(); ++i) {
        for (const InlineObject& o : blocks[i].objects) {
            if (!first) out += ",\n";
            first = false;
            ind(out, 2);
            const int cp = static_cast<int>(o.cp);
            // 同一码点上可以压着好几枚边界，slot 就是它排在第几枚：只加 before 会让两枚
            // 边界拿到同一个 local，块 11 那种空控件正是这种情形。
            const int at = cp + objectsBefore(blocks[i].objects, cp) + o.slot;
            out += "{\"owner\":" + std::to_string(o.owner);
            out += ",\"kind\":\"" + std::string(objKindName(o.kind)) + "\"";
            out += ",\"block\":" + std::to_string(i);
            out += ",\"cp\":" + std::to_string(cp);
            out += ",\"slot\":" + std::to_string(o.slot);
            out += ",\"local\":" + std::to_string(at);
            out += ",\"flow\":" + std::to_string(s.starts[i] + at);
            out += "}";
        }
    }
    out += "\n  ],\n";
}

/**
 * 导出排版层：按内存形状输出整份 LayoutResult。
 *
 * 行盒与簇的字段一个不挑；只有 flow_derived 是现算的，单独标出来。
 * @param s 快照
 * @param out 目标串
 */
void emitLayoutLayer(const Snapshot& s, std::string& out) {
    const LayoutResult& L = *s.layout;

    out += "  \"layout\": {\n";
    out +=
        "    \"shape_rule\": \"与内存同构：LayoutResult{fragments, glyphs, lines, para_index, "
        "para_cluster_starts, placed_tables, placed_floats, stats}\",\n";
    out +=
        "    \"derived_rule\": \"lines[].flow_derived 是导出时按块起点加块内偏移现算的，"
        "行盒里没有\",\n";
    out += "    \"fragments\": " + fragmentIndexJson(L.fragments) + ",\n";
    out += "    \"glyphs\": " + arrayJson(L.glyphs, glyphJson) + ",\n";

    out += "    \"lines\": [";
    for (size_t i = 0; i < L.lines.size(); ++i) {
        const LineBox& lb = L.lines[i];
        if (i > 0) out += ",";
        out += "\n";
        ind(out, 3);

        std::string item = lineJson(lb);
        item.pop_back();  // 去掉结尾的 '}'，好把派生字段塞进去

        // 行盒自己不存绝对流位置：这两个数是拿块起点加块内偏移现算的。
        const size_t bi = static_cast<size_t>(lb.paragraph);
        if (bi < s.starts.size()) {
            const std::vector<InlineObject>& objs = (*s.blocks)[bi].objects;
            int lo_at = 0;
            int hi_at = 0;
            for (const InlineObject& o : objs) {
                if (static_cast<int>(o.cp) < static_cast<int>(lb.first_cp)) ++lo_at;
                if (static_cast<int>(o.cp) < static_cast<int>(lb.last_cp)) ++hi_at;
            }
            const int lo_local = static_cast<int>(lb.first_cp) + lo_at;
            int hi_local = static_cast<int>(lb.last_cp) + hi_at;
            // 断行不会切开占位簇：同码点上的边界只在"这一行到段末"时才归它。
            if (static_cast<size_t>(lb.last_cp) == (*s.blocks)[bi].cp_text.size()) {
                for (const InlineObject& o : objs) {
                    if (static_cast<int>(o.cp) == static_cast<int>(lb.last_cp)) ++hi_local;
                }
            }
            item += ",\"flow_derived\":[" + std::to_string(s.starts[bi] + lo_local) + "," +
                    std::to_string(s.starts[bi] + hi_local) + "]";
        }
        item += "}";
        out += item;
    }
    out += (L.lines.empty() ? "],\n" : "\n    ],\n");

    out += "    \"para_index\": " + arrayJson(L.para_index, paraIndexJson) + ",\n";

    out += "    \"para_cluster_starts\": [";
    for (size_t i = 0; i < L.para_cluster_starts.size(); ++i) {
        if (i > 0) out += ",";
        out += "[";
        const std::vector<uint32_t>& v = L.para_cluster_starts[i];
        for (size_t k = 0; k < v.size(); ++k) {
            if (k > 0) out += ",";
            out += std::to_string(v[k]);
        }
        out += "]";
    }
    out += "],\n";

    out += "    \"placed_tables\": " + arrayJson(L.placed_tables, placedTableJson) + ",\n";
    out += "    \"placed_floats\": " + arrayJson(L.placed_floats, placedFloatJson) + ",\n";
    out += "    \"stats\": " + statsJson(L.stats) + "\n";
    out += "  },\n";
}

/**
 * 三层并排：取若干流位置，各给它在三层里的说法。
 * @param s 快照
 * @param out 目标串
 */
void emitCrossView(const Snapshot& s, std::string& out) {
    std::vector<FlowPos> picks;
    const int total = s.fi->size();
    for (size_t i = 0; i < s.starts.size(); ++i) {
        picks.push_back(s.starts[i]);
        picks.push_back(s.starts[i] + s.spans[i] - 1);
        picks.push_back(s.starts[i] + s.spans[i]);
    }
    for (size_t i = 0; i < s.blocks->size(); ++i) {
        for (const InlineObject& o : (*s.blocks)[i].objects) {
            const int at = static_cast<int>(o.cp) +
                           objectsBefore((*s.blocks)[i].objects, static_cast<int>(o.cp)) + o.slot;
            picks.push_back(s.starts[i] + at);
        }
    }
    const int step = total > 24 ? total / 16 : 1;
    for (int f = 0; f < total; f += step) picks.push_back(f);
    picks.push_back(total - 1);
    std::sort(picks.begin(), picks.end());
    picks.erase(std::unique(picks.begin(), picks.end()), picks.end());

    out += "  \"cross_view\": [\n";
    bool first = true;
    for (FlowPos flow : picks) {
        if (flow < 0 || flow >= total) continue;
        if (!first) out += ",\n";
        first = false;
        ind(out, 2);
        out += "{\"flow\":" + std::to_string(flow);

        const Pos p = s.fi->posAt(flow);
        out += ",\"doc\":{\"node\":" + std::to_string(p.container);
        out += ",\"offset\":" + std::to_string(p.offset);
        int nf = 0;
        int ne = 0;
        if (s.fi->intervalOf(p.container, &nf, &ne)) {
            out += ",\"node_flow\":[" + std::to_string(nf) + "," + std::to_string(ne) + "]";
        }
        out += "}";

        int local = 0;
        const int b = blockOfFlow(s, flow, &local);
        if (b >= 0) {
            const std::vector<InlineObject>& objs = (*s.blocks)[static_cast<size_t>(b)].objects;
            const int cp_len = static_cast<int>((*s.blocks)[static_cast<size_t>(b)].cp_text.size());
            int cp = 0;
            const int side = localToCp(objs, local, cp_len, &cp);
            out += ",\"project\":{\"block\":" + std::to_string(b);
            out += ",\"local\":" + std::to_string(local);
            out += ",\"cp\":" + std::to_string(cp);
            out += ",\"side\":" + std::to_string(side) + "}";

            // 排版层：这一块里覆盖该码点的那一行，以及该码点上最后一个簇。
            int line_i = -1;
            int cluster_i = -1;
            float inline_pt = 0.0f;
            for (size_t li = 0; li < s.lines->size(); ++li) {
                const LineBox& lb = (*s.lines)[li];
                if (lb.paragraph != b) continue;
                const bool covers = static_cast<uint32_t>(cp) >= lb.first_cp &&
                                    static_cast<uint32_t>(cp) < lb.last_cp;
                const bool tail = static_cast<uint32_t>(cp) == lb.last_cp;
                if (!covers &&
                    !(tail && li + 1 < s.lines->size() && (*s.lines)[li + 1].paragraph != b)) {
                    continue;
                }
                line_i = static_cast<int>(li);
                for (size_t ci = 0; ci < lb.clusters.size(); ++ci) {
                    if (static_cast<int>(lb.clusters[ci].cp) <= cp) {
                        cluster_i = static_cast<int>(ci);
                        inline_pt = lb.clusters[ci].inline_pt;
                    }
                }
                break;
            }
            if (line_i >= 0) {
                out += ",\"layout\":{\"line\":" + std::to_string(line_i);
                out += ",\"cluster\":" + std::to_string(cluster_i);
                out += ",\"inline_pt\":" + std::to_string(inline_pt) + "}";
            } else {
                out += ",\"layout\":null";
            }
        } else {
            // 块前的界：段落标记那一位，或表格格的进出两位。
            out += ",\"project\":{\"block\":null,\"local\":null}";
            out += ",\"layout\":null";
        }
        out += "}";
    }
    out += "\n  ],\n";
}

}  // namespace

/**
 * 命令行：输入文档 JSON、输出快照 JSON。
 * @param argc 参数个数
 * @param argv 参数表
 * @returns 0 = 导出成功
 */
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        std::fprintf(stderr, "用法：probe_layers <文档.json> [输出.json]\n");
        return 1;
    }

    const std::string text = readFile(argv[1]);
    if (text.empty()) {
        std::fprintf(stderr, "读不到文件：%s\n", argv[1]);
        return 1;
    }

    doc::Doc d;
    heditor::StyleSheet sheet;
    const doc::DeserializeResult r = doc::deserialize(text, &d, &sheet);
    if (!r.ok) {
        std::fprintf(stderr, "解析失败：%s\n", r.error.c_str());
        return 1;
    }

    const doc::FlowIndex fi(d, FlowVisibility::Design);

    EditorEngine eng;
    if (!eng.init({std::string(HEDITOR_NATIVE_ASSET_DIR) + "/fonts/NotoSansSC-VF.ttf",
                   std::string(HEDITOR_NATIVE_ASSET_DIR) + "/fonts/NotoSans-Latin-VF.ttf"})) {
        std::fprintf(stderr, "字体加载失败\n");
        return 2;
    }
    EngineConfig cfg;
    cfg.density = 1.5f;
    eng.setConfig(cfg);
    eng.replaceDocument(d, sheet, false);
    eng.relayout();

    // 投影产物单跑一次拿全：project() 不给 blocks 参数时整份产物都装在返回值里。
    // 与引擎手里那份同源同参数（同一份 doc、同一张样式表、同一个可见性口径）。
    const doc::Projection pj = doc::project(d, sheet);

    Snapshot s;
    s.fi = &fi;
    s.root = &d.root;
    s.doc = &d;
    s.blocks = &eng.blocks();
    s.lines = &eng.layout().lines;
    s.proj = &pj;
    s.layout = &eng.layout();
    for (size_t i = 0; i < s.blocks->size(); ++i) {
        s.starts.push_back(eng.blockFlowStart(static_cast<int>(i)));
        s.spans.push_back(eng.blockFlowSpan(static_cast<int>(i)));
    }

    std::string out;
    out += "{\n";
    out += "  \"source\": \"" + esc(argv[1]) + "\",\n";
    out += "  \"layer_contract\": {\n";
    out +=
        "    \"doc\": {\"coord\": \"Pos{node, offset}\", \"stores\": [\"每个节点的 id / kind / "
        "hidden / paras / paras_display / payload / children / 自身哈希，按内存树形嵌套\"], \"not_stored\": [\"全局流位置\", "
        "\"节点内偏移对应的流位置\"]},\n";
    out +=
        "    \"project\": {\"coord\": \"块号加块内码点\", \"stores\": [\"BlockSpec：文本码点、"
        "行内对象表、段落格式\", \"BlockExtent：本块内容占几位、块前那道界占几位\", "
        "\"BlockKey：内容哈希与来源节点\"], \"not_stored\": [\"块的绝对流位置\"]},\n";
    out +=
        "    \"layout\": {\"coord\": \"块号加行号加块内码点\", \"stores\": [\"LineBox：所属块、"
        "页号、first_cp/last_cp、行盒几何、簇表\", \"LineCluster：cp、slot、inline_pt、占位标记\"], "
        "\"not_stored\": [\"任何流位置\"]},\n";
    out +=
        "    \"flow\": \"一维下标，容器两端各一位，文本按码点，原子与段落标记各一位，根不占位；"
        "由 FlowIndex 或投影的前缀和现算\"\n";
    out += "  },\n";
    int nodes = 0;
    std::string doc_part;
    nodes = emitDocLayer(s, doc_part);
    out += doc_part;

    std::string proj_part;
    emitProjectLayer(s, proj_part);
    out += proj_part;

    std::string obj_part;
    emitObjectMap(s, obj_part);
    out += obj_part;

    std::string lay_part;
    emitLayoutLayer(s, lay_part);
    out += lay_part;

    std::string cross_part;
    emitCrossView(s, cross_part);
    out += cross_part;

    out += "  \"summary\": {\n";
    out += "    \"nodes\": " + std::to_string(nodes) + ",\n";
    out += "    \"flow_size\": " + std::to_string(fi.size()) + ",\n";
    out += "    \"blocks\": " + std::to_string(s.blocks->size()) + ",\n";
    out += "    \"lines\": " + std::to_string(s.lines->size()) + "\n";
    out += "  }\n";
    out += "}\n";

    const char* out_path = (argc >= 3) ? argv[2] : "layers.json";
    std::ofstream f(out_path, std::ios::binary);
    if (!f) {
        std::fprintf(stderr, "写不了：%s\n", out_path);
        return 1;
    }
    f.write(out.data(), static_cast<std::streamsize>(out.size()));
    std::printf("节点 %d，流位置 %d，块 %zu，行 %zu -> %s\n", nodes, fi.size(), s.blocks->size(),
                s.lines->size(), out_path);
    return 0;
}
