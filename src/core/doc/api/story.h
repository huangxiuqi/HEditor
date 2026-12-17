/**
 * 内容流（story）：一份文档里能放光标的地方不止一处。
 *
 * 正文是一条，页眉页脚各三条变体（首页 / 奇数页 / 偶数页）。每条流有自己的流位置编号、
 * 编译产物与排版结果 —— 流位置只在同一条流内有意义，跨流比较没有定义。
 *
 * 一条事务只属于一条流：打字、删选区、改格式都是。改节记录那条步骤（SetSectionSpec /
 * SetHeaderFooter）不涉及流位置，它是唯一能出现在别的流的事务里的步骤。
 *
 * 为什么把它做成值而不是"根节点号"：片段会被整组替换（改一次页眉就换一个新的根），
 * 而"我正在编辑页眉"这个身份不该跟着根一起换 —— 光标、撤销记录、引擎的那七个槽都要一个
 * 稳定的键。根节点号只在换算位置那一刻去查（见 storyRoot）。
 *
 * 只认第一节：段的页码、多节各自的页度量都还没进排版（见 checkSupportedLayout）。
 * section 字段跟着留着 —— 按节展开时，这个类型的比较与下标不必重写。
 */
#pragma once

#include <cstdint>

#include "core/doc/api/node_id.h"
#include "core/doc/api/section_spec.h"

namespace heditor::doc {
struct Doc;

/**
 * 流的种类。
 */
enum class StoryKind : uint8_t {
    Body = 0,
    Header = 1,
    Footer = 2,
};

/**
 * 槽位数：正文占 0，页眉 1..3，页脚 4..6。
 */
inline constexpr int kStorySlotCount = 1 + 2 * kHeaderFooterVariantCount;

/**
 * 一条内容流的身份。
 */
struct StoryId {
    /**
     * 正文还是页眉页脚。
     */
    StoryKind kind = StoryKind::Body;

    /**
     * 第几节（0 起）。今天只支持 0，其余值在装载时就被拒。
     */
    uint16_t section = 0;

    /**
     * 变体（首页 / 奇数页 / 偶数页）。正文不用它。
     */
    HfVariant variant = HfVariant::Odd;

    /**
     * 是不是正文流。
     * @return true = 正文
     */
    bool isBody() const { return kind == StoryKind::Body; }

    /**
     * 两条流是不是同一条。
     * @param o 另一条
     * @return true = 相同
     */
    bool operator==(const StoryId& o) const {
        return kind == o.kind && section == o.section && (isBody() || variant == o.variant);
    }

    /**
     * 两条流是不是不同的。
     * @param o 另一条
     * @return true = 不同
     */
    bool operator!=(const StoryId& o) const { return !(*this == o); }
};

/**
 * 正文流。
 * @return 正文
 */
StoryId bodyStory();

/**
 * 一条页眉或页脚。
 * @param kind Header 或 Footer
 * @param section 第几节
 * @param variant 变体
 * @return 这条流
 */
StoryId headerFooterStory(StoryKind kind, uint16_t section, HfVariant variant);

/**
 * 这条流在引擎里的固定槽位：0 正文、1..3 页眉、4..6 页脚。
 *
 * 它是"每条流一份光标状态"那张表的键。按节展开之后这个下标不再成立，那时要换成按
 * (kind, section, variant) 查表 —— 所以调用它之前先问一句是不是第一节。
 * @param story 流
 * @return 槽位；不是第一节时为 -1
 */
int storySlot(StoryId story);

/**
 * 这条流的根节点：正文是文档根，页眉页脚是片段根。
 *
 * 流位置的一切换算都以它为顶层（见 FlowIndex 的按根构造）。无效值表示这条流没有内容 ——
 * 正文不会出现这种情况，页眉页脚没有写过时就是。
 * @param doc 修订
 * @param story 流
 * @return 根节点号；没有内容时为 kInvalidNodeId
 */
NodeId storyRoot(const Doc& doc, StoryId story);

}  // namespace heditor::doc
