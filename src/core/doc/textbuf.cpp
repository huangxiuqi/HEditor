#include "core/doc/textbuf.h"

#include <algorithm>

namespace heditor {

namespace textbuf {

void insertAt(std::vector<uint32_t>& buf, size_t offset, const uint32_t* cps, size_t n) {
    if (!cps || n == 0) return;
    if (offset > buf.size()) offset = buf.size();
    buf.insert(buf.begin() + static_cast<std::ptrdiff_t>(offset), cps, cps + n);
}

void insertAt(std::vector<uint32_t>& buf, size_t offset, const std::vector<uint32_t>& cps) {
    insertAt(buf, offset, cps.data(), cps.size());
}

size_t eraseRange(std::vector<uint32_t>& buf, size_t begin, size_t end) {
    if (begin > buf.size()) begin = buf.size();
    if (end > buf.size()) end = buf.size();
    if (begin >= end) return 0;
    buf.erase(buf.begin() + static_cast<std::ptrdiff_t>(begin),
              buf.begin() + static_cast<std::ptrdiff_t>(end));
    return end - begin;
}

}  // namespace textbuf

size_t clusterFloor(const std::vector<uint32_t>& starts, size_t offset) {
    // 二分：找最后一个 <= offset 的元素
    size_t best = 0;
    size_t lo = 0, hi = starts.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (starts[mid] <= offset) {
            best = starts[mid];
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return best;
}

size_t clusterCeil(const std::vector<uint32_t>& starts, size_t offset) {
    // 二分：找第一个 > offset 的元素
    size_t lo = 0, hi = starts.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (starts[mid] <= offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < starts.size() ? starts[lo] : offset;
}

}  // namespace heditor
