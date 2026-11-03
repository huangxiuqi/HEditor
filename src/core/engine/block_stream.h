/**
 * 块流与它的派生量：同长同序由收口保证的容器组。
 *
 * 块流（BlockSpec）、每块的派生量（BlockEntry）与"筛过括号的对象表"原本是三个平行容器
 * 加一个散落的开关，"下标 i 是同一块"只写在注释里：更新一处忘了另一处也能编译通过，
 * 错位只表现为光标落偏或审计报 1000。收成一个类型之后，块流的唯一写入口是 project
 * （投影更新块流与换派生量是同一步），对象表的唯一写入口是 setFilter —— 长度错位
 * 没有可以表达的地方。
 */
#pragma once

#include <cstddef>
#include <vector>

#include "core/compile/api/project.h"
#include "core/doc/api/document.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/style.h"
#include "core/engine/block_entry.h"
#include "core/layout/api/layout.h"

namespace heditor {

class BlockStream {
public:

    /**
     * 跑一轮投影：全量块流就地增量更新，派生量与内容起点由同一轮的产物对齐。
     *
     * 块流既是上一轮的输入（区间之外的块原地保留）也是这一轮的输出，没有第二份拷贝。
     * @param doc 修订
     * @param sheet 样式表
     * @param vp 投影参数（隐藏控件的可见性口径）
     * @param prev 上一轮的身份账（可为 nullptr）
     * @param dmg 损伤区间（可为 nullptr，表示整篇重算）
     * @return 投影产物（keys 仍归调用方持有，作为下一轮的身份账）
     */
    doc::Projection project(const doc::Doc& doc, const StyleSheet& sheet, doc::ViewParams vp,
                            const doc::BlockHistory* prev, const doc::BlockDamage* dmg);

    /**
     * 摆显示名单：active 为真时对象表按"只留原子"另算一份，为假时清掉。
     *
     * 名单只有"全部或没有"两档（见 EngineConfig::show_brackets）。块流本身不筛：
     * 文本与样式与显示名单无关，被筛掉的括号要能回来，靠的就是全量那份没动。
     * @param active true = 排版与后缀复用读筛过的对象表
     */
    void setFilter(bool active);

    /**
     * 全量块流。文本、样式与全量对象表都在这里，是编译产物在引擎里的唯一一份。
     * @return 全量块流
     */
    const std::vector<BlockSpec>& full() const { return full_; }

    /**
     * 每块的派生量：局部尺寸、内容起点、来源身份。与 full() 同长同序。
     * @return 派生量
     */
    const std::vector<BlockEntry>& entries() const { return entries_; }

    /**
     * 筛过的对象表（与 full() 同长同序）；没有筛时返回 nullptr。
     *
     * 排版入口拿它当"块 + 另一份对象表"用：非空时它取代每块自己的 objects。
     * @return 筛过的对象表，或 nullptr
     */
    const std::vector<std::vector<InlineObject>>* objectOverride() const {
        return filter_active_ ? &filtered_objects_ : nullptr;
    }

    /**
     * 第 para 块的行内对象表：筛过名单的那一份（没有筛时即全量那份）。
     *
     * 读侧按用途挑：算流位置要按全部对象数（含被隐藏的括号）的走 full()；判断
     * "排版输入里有什么"的走这里 —— 两者的差别就是"隐藏的括号占不占流位置"。
     * @param para 块下标
     * @return 对象表；越界时为空表
     */
    const std::vector<InlineObject>& objectsFor(size_t para) const;

    /**
     * 名单筛现在生效吗。
     * @return true = objectsFor / objectOverride 给的是筛过的那份
     */
    bool filterActive() const { return filter_active_; }

private:

    /**
     * 全量块流：编译产物的唯一一份。
     */
    std::vector<BlockSpec> full_;

    /**
     * 每块的派生量，与 full_ 同长同序。只能在 project 里换。
     */
    std::vector<BlockEntry> entries_;

    /**
     * 筛过的对象表（每块只留原子），与 full_ 同长同序；未筛时为空。
     */
    std::vector<std::vector<InlineObject>> filtered_objects_;

    /**
     * 名单筛是否生效。
     */
    bool filter_active_ = false;
};

}  // namespace heditor
