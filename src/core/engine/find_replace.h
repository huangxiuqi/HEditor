/**
 * 查找替换的引擎状态：查找词、全部命中、当前命中、高亮矩形与其缓存键。
 *
 * 查找命中是内容流坐标（流位置只在同一条流里有意义），所以每条命中都带它属于哪条流；
 *   高亮矩形与几何缓存放在这里，覆盖层收集与结果 JSON 共用同一份。
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/doc/api/flow_types.h"
#include "core/doc/api/story.h"
#include "core/utils/api/types.h"

namespace heditor {

/**
 * 一处命中：内容流、流区间与起始页。
 */
struct FindMatch {
    /**
     * 命中所属流。
     */
    doc::StoryId story{};

    /**
     * 命中起点（该流的流位置，含）。
     */
    FlowPos lo = 0;

    /**
     * 命中终点（该流的流位置，不含）。
     */
    FlowPos hi = 0;
};

/**
 * 命中高亮的一块矩形。
 */
struct FindRect {
    /**
     * 属于第几个命中。
     */
    int match = -1;

    /**
     * 页号；-1 = 片段命中，按变体规则铺到显示它的每一页。
     */
    int page = -1;

    /**
     * 页内矩形（页面坐标，磅）。
     */
    Rect r_pt{};
};

/**
 * 查找替换的当前状态与缓存。
 */
struct FindState {
    /**
     * 查找词（UTF-8）。
     */
    std::string query;

    /**
     * 查找词码点。
     */
    std::vector<uint32_t> query_cps;

    /**
     * 是否区分大小写。
     */
    bool match_case = false;

    /**
     * 是否有生效的查找（查找词非空）。
     */
    bool active = false;

    /**
     * 全部命中（文档顺序）。
     */
    std::vector<FindMatch> matches;

    /**
     * 当前命中下标；-1 = 没有当前命中。
     */
    int current = -1;

    /**
     * 最近一次替换真正替换的处数。
     */
    int last_replaced = 0;

    /**
     * 命中缓存算过了没有。
     */
    bool matches_ready = false;

    /**
     * 命中缓存对应的文档内容哈希低 64 位。
     */
    uint64_t cache_doc_lo = 0;

    /**
     * 同上，高 64 位。
     */
    uint64_t cache_doc_hi = 0;

    /**
     * 命中缓存对应的编辑模式。
     */
    int cache_mode = -1;

    /**
     * 命中缓存对应的页眉页脚有效位与摘要。
     */
    bool cache_hf_valid = false;

    /**
     * 同上，页眉页脚摘要。
     */
    uint64_t cache_hf_sig = 0;

    /**
     * 高亮矩形缓存算过了没有。
     */
    bool rects_ready = false;

    /**
     * 矩形缓存对应的排版代号。
     */
    uint64_t rects_layout_epoch = 0;

    /**
     * 矩形缓存对应的密度（设备像素 / 磅）。
     */
    float rects_density = 0.0f;

    /**
     * 高亮矩形。
     */
    std::vector<FindRect> rects;
};

}  // namespace heditor
