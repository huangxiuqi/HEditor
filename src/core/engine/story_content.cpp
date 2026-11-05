/**
 * 一条内容流的产物里需要在 .cpp 里做的那部分（控件视图的构建）。
 *
 * 为什么单独一个文件：这段逻辑要在正文与页眉页脚两个实例上用同一份实现 —— 复制一份到
 * 片段那边，等于把"第几个字段"的编号规则维护成两处，而两处一旦分叉，界面上只表现为
 * "某个字段锁不住"或"改的是隔壁那个"。
 */
#include "core/engine/story_content.h"

#include <optional>
#include <string>

#include "core/doc/api/control_spec.h"
#include "core/engine/control_spans.h"

namespace heditor {

int StoryContent::buildControls(const std::vector<doc::ControlSpan>& spans) {
    controls.clear();
    owner_index.clear();
    control_node_ids.clear();

    int dropped = 0;
    for (const doc::ControlSpan& s : spans) {
        if (s.node == nullptr) {
            ++dropped;
            continue;
        }
        // 区间从流索引取：两枚括号各占一格，退掉两头就是内容。
        const std::optional<FlowSpan> span =
            flow.has_value() ? controlContentSpanOf(*flow, s.node->id) : std::nullopt;
        if (!span.has_value()) {
            ++dropped;
            continue;
        }
        Control c;
        c.range.start = span->lo;
        c.range.end = span->hi;
        // 标签刻意不填：它是内容。标识、种类与锁定态是节点上的数据。
        if (const auto* spec = std::get_if<ControlSpec>(&s.node->payload)) {
            c.id = spec->key;
            c.kind = controlKindFromBusinessType(spec->controlType);
            c.read_only = spec->readonly;
        }
        const int index = controls.add(c);
        owner_index[s.node->id] = index;
        control_node_ids.push_back(s.node->id);
    }
    controls.normalize();
    return dropped;
}

}  // namespace heditor
