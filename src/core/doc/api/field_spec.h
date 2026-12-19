/**
 * 域：值在排版或导出时才确定的内容（见 docs/文档模型设计.md 第八节）。
 *
 * 按值的来源分两类，只有第一类是本次排版的结果，也是唯一会产生迭代的一类：页码与总页数
 * 依赖上一轮的页数，页脚同时写页码与总页数时两者会互相追着跑；打印日期与文档属性来自
 * 文档之外，取出来就固定。患者姓名这类信息不是域，而是绑定业务 key 的控件值（第七节），
 * 所以域只剩这两类。
 *
 * 两条纪律：求值只写缓存值、不产生编辑步骤，否则打开文档就会往撤销栈里塞东西；
 * 域元素在流里是原子，占一个位置、参与断行，不可被拆开。
 *
 * 与 para / marks / control 一样挂在节点上、只对 Field 有意义：求值要按流顺序走一遍树，
 * 而流顺序就是树的顺序。
 */
#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "core/doc/api/char_format.h"
#include "core/doc/api/node_id.h"

namespace heditor {

/**
 * 域的种类。排版结果类需要迭代，运行时刻类不需要。PrintDate 的语义是导出或打印那一刻，
 * 不是打开那一刻，否则昨天打开的文档会一直显示昨天的日期；DocProperty 取文档属性表里的
 * 一个命名值。
 */
enum class FieldKind : uint8_t { PageNumber = 0, PageCount = 1, PrintDate = 2, DocProperty = 3 };

struct FieldSpec {
    /**
     * 域的种类。
     */
    FieldKind kind = FieldKind::PageNumber;

    /**
     * 文档属性名，只对 DocProperty 有意义。其余种类读它没有定义。
     */
    std::string name;

    /**
     * 缓存值：上一次求值算出来的文本。它随域落盘（重新打开时先显示已有的值而不是空），
     * 但它是派生值，编辑步骤不产生它 —— 由求值函数写入。
     */
    std::string cache;

    /**
     * 直接字符格式（字体、字号、粗细、颜色、下划线、高亮等）。以段落默认与样式为底盖在上面；
     * 域的排版与绘制按这一份取字体与颜色，不再借相邻文本的 run。缓存值不进这里。
     */
    CharFormat marks;

    /**
     * 字符样式引用名（空 = 没有）。与文本节点同一条解析链。
     */
    std::string style;

    bool operator==(const FieldSpec& o) const = default;
};

}  // namespace heditor
