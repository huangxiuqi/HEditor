#include "core/engine/page_geometry.h"

#include <algorithm>
#include <cmath>

namespace heditor {

PageRef pageRefAt(float y_pt_doc, const PageGeometry& g) {
    PageRef ref;
    ref.local_pt = y_pt_doc;
    const int step_px = g.page_px_h + g.gap_px;
    if (step_px <= 0 || !(g.density > 0.0f)) return ref;
    ref.scaled = true;
    const float y_px = y_pt_doc * g.density;
    ref.page = std::max(0, static_cast<int>(std::floor(y_px / static_cast<float>(step_px))));
    ref.local_px = y_px - static_cast<float>(ref.page) * static_cast<float>(step_px);
    ref.local_pt = ref.local_px / g.density;
    ref.in_page = ref.local_px >= 0.0f && ref.local_px <= static_cast<float>(g.page_px_h);
    return ref;
}

}  // namespace heditor
