/**
 * 能力裁剪表：三档模式下"光标能落在哪、一次编辑能不能发生、控件能不能被结构操作"。
 *
 * 三档模式都不改文档结构（见 docs/文档模型设计.md 第七节）：表单模式只是裁掉哪些位置可编辑，
 * 而不是把不可编辑的部分从文档里挖掉。所以这一层是一组纯查询，全部只读修订。
 *
 * 落点判定只在表单模式下受限。可编辑集合是一个交集：包住这个位置的每一层内容控件都允许，位置
 * 才可编辑，于是只读控件里再嵌一个可编辑控件时那个内层位置仍不可编辑。方向键普通移动与 Tab 的
 * 目标都必须落在集合内，点击落在集合外时不移动光标。选区与复制不受限 —— 端点是读的需求，可以
 * 跨出控件，与能不能写无关。
 *
 * 位置是流位置，坐标口径随模式变：表单与只读模式下隐藏的控件整棵子树不在流里，所以这一层按
 * 模式取可见性（编辑态用 Design，其余用 Display）换算。
 */
#pragma once

#include <string>

#include "core/doc/api/document.h"
#include "core/doc/api/edit_mode.h"
#include "core/doc/api/flow.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/node_id.h"
#include "core/doc/api/range.h"
#include "core/doc/api/step_types.h"
#include "core/utils/api/api_codes.h"

namespace heditor::doc {
/**
 * 一次编辑为什么没被允许。
 *
 * 宿主按它决定怎么提示（只读要灰按钮、模式不对要提示切换、锁住要说清是哪个字段），
 *   reason 那句原话只是给人看的补充 —— 判据与界面都不该去解析那句话。
 */
enum class BlockReason : uint8_t {
    /**
     * 没有被拒（或者这一层不知道原因）。
     */
    None = 0,

    /**
     * 只读模式：整篇都不接受编辑。
     */
    ReadOnly,

    /**
     * 表单模式：只许填值，不许改结构（表、图片版式、页面设置）。
     */
    FormMode,

    /**
     * 目标被锁：只读控件、结构锁、整块被包住的只读控件。
     */
    Locked,

    /**
     * 这里没有可编辑的内容：控件外、光标屏障里、过滤器挡下的输入。
     */
    NotEditable,

    /**
     * 下标或位置越界。
     */
    OutOfRange,

    /**
     * 这里没有那条操作的对象（不在表里、不是控件、没有整格选区）。
     */
    NotApplicable,

    /**
     * 光标不在表格里。
     */
    NotInCell,

    /**
     * 这里没有表格（光标所在处不在一张表上）。
     */
    NotInTable,

    /**
     * 区间跨了控件边界：一次编辑不许跨两个字段。
     */
    CrossesControl,

    /**
     * 模型层拒绝：合并不成立、删到最后一列、值不合法。
     */
    ModelRefused,

    /**
     * 删完文档就空了（表是唯一内容、最后一个段落）。
     */
    WouldEmptyDocument,

    /**
     * 步骤没提交成功（宿主那一侧失败）。
     */
    HostRefused,

    /**
     * 文档是空的。
     */
    EmptyDocument,
};

// 序号就是协议：宿主按整数分支提示，枚举一改就会静默错位。
static_assert(static_cast<int>(BlockReason::None) == codes::kBlockReasons[0].code &&
                  static_cast<int>(BlockReason::EmptyDocument) == codes::kBlockReasons[13].code,
              "BlockReason 的首末项与 codes::kBlockReasons 不一致");
static_assert(codes::kBlockReasonCount == 14, "codes::kBlockReasons 的项数与 BlockReason 不一致");

/**
 * 一次判定的回执。不允许时给出原因，说明是哪一层挡住的 —— 越界交互要靠它反馈，
 * 静默拒绝会让"点了没反应"变成 bug。
 */
struct EditCheck {
    /**
     * 允不允许。
     */
    bool allowed = false;

    /**
     * 不允许的类别（宿主按它分支）。
     */
    BlockReason code = BlockReason::None;

    /**
     * 不允许的原因原话（给人看，不要解析）。
     */
    std::string reason;
};

/**
 * 这个流位置是不是落在"光标屏障"控件的内容里。
 *
 * 四种选择控件（单选、复选、单选组、复选组）是一整块：它们的内容是"图形 + 标签"的投影，
 * 不是可以打字的正文，所以光标不许停在里面 —— 三档模式都成立。选区不受限：端点走到屏障
 * 内部是读的需求（复制一个标签片段），与能不能写无关。
 *
 * 判的是内容区间 [开括号之后, 闭括号之前]，两枚括号本身不在里面：光标停在开括号之前、
 * 闭括号之后都合法，那正是"贴着这一块的前后"两个插入点。
 *
 * 索引必须由调用方给：流位置的口径随可见性变（表单模式摘掉隐藏子树），拿另一份索引
 * 去查等于拿两个坐标系对位。
 * @param doc 修订
 * @param idx 与调用方同一口径的流索引
 * @param pos 流位置
 * @return true = 落在屏障内容里
 */
bool caretBarrierAt(const Doc& doc, const FlowIndex& idx, FlowPos pos);

/**
 * 某个位置能不能落编辑（表单模式下要落在可编辑集合内）。
 * @param doc 修订
 * @param mode 编辑模式
 * @param pos 流位置
 * @return 允许不允许，不允许时带原因
 */
EditCheck canEditAt(const Doc& doc, EditMode mode, FlowPos pos);

/**
 * 一个区间能不能整段删掉（两端都要在可编辑集合内）。
 * @param doc 修订
 * @param mode 编辑模式
 * @param range 区间
 * @return 允许不允许，不允许时带原因
 */
EditCheck canEditRange(const Doc& doc, EditMode mode, Range range);

/**
 * 方向键普通移动一步。表单模式下若相邻位置落在可编辑集合外，就沿该方向找到最近的可编辑
 * 位置；找不到则原地不动。
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param dir 方向（负 = 向前）
 * @return 最近的可编辑位置；找不到时为原地
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param dir 方向（负 = 向前）
 * @return 最近的可编辑位置；找不到时为原地
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param dir 方向（负 = 向前）
 * @return 最近的可编辑位置；找不到时为原地
 */
FlowPos stepEditable(const Doc& doc, EditMode mode, FlowPos from, int dir);

/**
 * Tab 的目标。
 */
struct TabStop {
    /**
     * 编辑器消费了这个 Tab 没有。
     */
    bool handled = false;

    /**
     * handled 为真时的目标位置。
     */
    FlowPos target = 0;

    /**
     * 目标所属的控件。共享边界上"前一个控件的末尾"与"这个控件的开头"是同一个码点偏移，
     * 只给位置的话调用方再推一次归属会推成前一个控件。
     */
    NodeId owner = kInvalidNodeId;
};

/**
 * Tab 从当前位置去哪儿（到最后一个可编辑控件就放行，不绕回）。
 * @param doc 修订
 * @param mode 编辑模式
 * @param from 当前位置
 * @param backward true = Shift+Tab（往前找）
 * @return 消费没有、目标位置与归属
 */
TabStop tabFrom(const Doc& doc, EditMode mode, FlowPos from, bool backward);

/**
 * 结构操作（删除控件自身这类）能不能做。文档模式放行，只读模式一律拒绝，
 * 表单模式要求控件显式开放（structureLock 为 false）。
 * @param doc 修订
 * @param mode 编辑模式
 * @param id 控件节点号
 * @return 允许不允许，不允许时带原因
 * @param doc 修订
 * @param mode 编辑模式
 * @param id 控件节点号
 * @return 允许不允许，不允许时带原因
 */
EditCheck canDoStructureOp(const Doc& doc, EditMode mode, NodeId id);

/**
 * 一个具体步骤能不能做。把落点判定接到步骤上，于是"改一个字"与"删掉一个控件"共用同一套
 * 权限。步骤本身只回答"结构上能不能应用"，权限与它分开，两件事互不代替。
 * @param doc 修订
 * @param mode 编辑模式
 * @param step 一步编辑
 * @return 允许不允许，不允许时带原因
 */
EditCheck canEditStep(const Doc& doc, EditMode mode, const Step& step);

}  // namespace heditor::doc
