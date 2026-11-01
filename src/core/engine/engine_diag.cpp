/**
 * 诊断：把内部状态摊平成可读文本，供宿主与探针取证。
 *
 * 与审计的区别：审计给"符不符合"的判定，这里给"现在长什么样"的原始材料，人看的是它。
 * 所以口径是尽量多、尽量直白，不做取舍。
 */

#include "core/engine/api/engine.h"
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
    os << "edit-mode=" << editModeName(impl_->mode_) << "  controls=" << impl_->controls_.size()
       << "  blocked-edits=" << impl_->rejections_.count << "\n";
    for (int i = 0; i < impl_->controls_.size(); ++i) {
        const Control& c = impl_->controls_.at(i);
        os << "  #" << i << " " << controlKindName(c.kind) << " id=" << (c.id.empty() ? "-" : c.id)
           << " range=[" << c.range.start << "," << c.range.end << ")"
           << (c.read_only ? " read-only" : " editable") << " depth=" << c.depth
           << " parent=" << c.parent << " boxes=" << controlRects(i).size() << "\n";
    }
    os << "  caret-control=" << (impl_->controls_.empty() ? -1 : innermostControlAt(caretFlowPos()))
       << "\n";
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

    const LineBox* lb = impl_->edit_session_.caret.findLineFor(caret());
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
       << lb->offsetAtSide(static_cast<uint32_t>(impl_->edit_session_.caret.cpAtFlow(caret())),
                           caretSide())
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

}  // namespace heditor
