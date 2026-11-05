/**
 * 诊断：把内部状态摊平成可读文本，供宿主与探针取证。
 *
 * 与审计的区别：审计给"符不符合"的判定，这里给"现在长什么样"的原始材料，人看的是它。
 * 所以口径是尽量多、尽量直白，不做取舍。
 */

#include "core/engine/api/engine.h"
#include "core/engine/api/payload_schema.h"
#include "core/engine/engine_impl.h"

#include "core/utils/api/hash.h"
#include "core/utils/api/time.h"
#include "core/utils/api/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>

namespace heditor {

std::string EditorEngine::describeControls() const {
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(2);
    os << "edit-mode=" << editModeName(impl_->mode_)
       << "  controls=" << impl_->body_.controls.size()
       << "  blocked-edits=" << impl_->rejections_.count << "\n";
    for (int i = 0; i < impl_->body_.controls.size(); ++i) {
        const Control& c = impl_->body_.controls.at(i);
        os << "  #" << i << " " << controlKindName(c.kind) << " id=" << (c.id.empty() ? "-" : c.id)
           << " range=[" << c.range.start << "," << c.range.end << ")"
           << (c.read_only ? " read-only" : " editable") << " depth=" << c.depth
           << " parent=" << c.parent << " boxes=" << controlRects(i).size() << "\n";
    }
    os << "  caret-control="
       << (impl_->body_.controls.empty() ? -1 : innermostControlAt(caretFlowPos())) << "\n";
    return os.str();
}

/**
 * 诊断：把内部状态摊平成可读文本，供宿主与探针取证。
 */

std::string EditorEngine::describeCaret() const {
    std::ostringstream os;
    os.setf(std::ios::fixed);
    os.precision(3);
    os << "caret: flow=" << caret() << " 全文下标=" << impl_->edit_stats_.caret_index
       << " 全文码点=" << documentCodepoints() << "\n";

    const LineBox* lb = impl_->caret_.findLineFor(caret());
    if (!lb) {
        os << "  找不到行盒（该段没有可排内容）\n";
        return os.str();
    }
    os << "  行盒: line=" << lb->line << " page=" << lb->page << (lb->vertical ? " 竖排" : " 横排")
       << (lb->sideways ? "(侧倒)" : "") << "\n";
    os << "  段内码点范围=[" << lb->first_cp << ", " << lb->last_cp
       << ")  簇数=" << lb->clusters.size() << "\n";
    os << "  块轴=[" << lb->block_lo_pt << ", " << lb->block_hi_pt
       << "] pt  行内起点=" << lb->inline_origin_pt << " pt  行内末位=" << lb->inline_end_pt
       << " pt\n";
    os << "  簇表(cp→沿轴相对位置):";
    for (size_t i = 0; i < lb->clusters.size() && i < 12; ++i)
        os << " [" << lb->clusters[i].cp << "→" << lb->clusters[i].inline_pt << "]";
    if (lb->clusters.size() > 12) os << " ...";
    os << "\n";
    os << "  本偏移的沿轴位置="
       << lb->offsetAtSide(static_cast<uint32_t>(impl_->caret_.cpAtFlow(caret())), caretSide())
       << " pt\n";

    Rect r{};
    if (caretRectPt(&r))
        os << "  光标矩形(页面磅): x=" << r.x << " y=" << r.y << " w=" << r.w << " h=" << r.h
           << "\n";
    int pg = -1;
    const Rect px = caretRectPx(&pg);
    os << "  光标矩形(页内像素): 第 " << pg << " 页 x=" << px.x << " y=" << px.y << " w=" << px.w
       << " h=" << px.h << "\n";
    return os.str();
}

/**
 * 结构快照：块流 + 每张表的格（含跨度与它占哪几个块）。
 *
 * 测试用它把"第二个表格第二行第二列"翻译成流位置。位置必须由引擎给：测试侧按段落
 *   长度累加在有控件、图片、合并的地方都会偏，而偏了之后断言是假绿 —— 它落在别处，
 *   只是恰好也满足那几个数。
 *
 * 只投影排版已经算好的三份记录，不新增概念：块流给 flow / span，LayoutTable::cells
 *   给行列与跨度，CellIndex 给的块区间由格自己带着（first_block / block_count）。
 *   三者本来就是同一次编译的产物，这里只做一次序列化。
 *
 * @return {"blocks":[{flow,span}],"tables":[{rows,cols,cells:[…]}]}
 */
std::string EditorEngine::docTreeJson() const {
    const std::vector<BlockEntry>& entries = impl_->body_.stream.entries();
    std::ostringstream o;
    o << "{\"blocks\":[";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i != 0) o << ",";
        o << "{\"flow\":" << entries[i].flow << ",\"span\":" << entries[i].extent.span << "}";
    }
    o << "],\"tables\":[";
    for (size_t ti = 0; ti < impl_->body_.tables.size(); ++ti) {
        const LayoutTable& t = impl_->body_.tables[ti];
        if (ti != 0) o << ",";
        o << "{\"rows\":" << t.rows << ",\"cols\":" << t.cols << ",\"cells\":[";
        for (size_t ci = 0; ci < t.cells.size(); ++ci) {
            const LayoutCell& c = t.cells[ci];
            if (ci != 0) o << ",";
            // 跨度按至少 1 报：0 在结构上不成立，报出来只会让读的一侧再判一次。
            o << "{\"row\":" << c.row << ",\"col\":" << c.col
              << ",\"rowSpan\":" << std::max(c.row_span, 1)
              << ",\"colSpan\":" << std::max(c.col_span, 1) << ",\"first\":" << c.first_block
              << ",\"count\":" << c.block_count << "}";
        }
        o << "]}";
    }
    o << "]}";
    return pk::checked(pk::doc_tree::kSpec, o.str());
}

}  // namespace heditor
