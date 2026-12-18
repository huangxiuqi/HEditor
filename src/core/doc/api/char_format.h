/**
 * 字符属性（marks）：字符级的样式集合，挂在文本节点上（第二节）。
 *
 * 每个字段都是三态的：未设置（继承样式层的值，见 1.6）、或已设为某个具体值。为什么不能给个
 * 默认值了事：run 上的属性表达的是"相对样式层的一次覆盖"，只有区分"没写"与"写成了默认值"，
 * 继承才算得对。依据：OOXML 的 w:rPr 就是"属性出现与否"的表达，不出现即继承。
 *
 * 标记刻意不带 ID（第二节）：它是文本节点上的属性集合，随规范化自动合并与拆分。把标记做成
 * 带 ID 的节点，"合并相邻同格式文本"这条不变量就无法成立 —— 合并会让两个身份变成一个。
 *
 * 字段形状是"结构体 + 可选字段"而不是键值列表：无重复、顺序固定这两条因此不可违反，
 * 不需要另立规则去查（1.6 引入样式引用时会再决定要不要变成表）。
 */
#pragma once

#include <optional>
#include <string>
#include <tuple>

#include "core/doc/api/length.h"
#include "core/utils/api/types.h"

namespace heditor {

/**
 * 字符的竖向位置：正常基线、上标、下标。
 *
 * 三态由外层的 optional 表达：缺席 = 继承样式层，Normal = 显式回到基线（覆盖样式层）。
 */
enum class VertAlign : uint8_t { Normal = 0, Superscript = 1, Subscript = 2 };

/**
 * 竖向位置的字面量（记录 JSON 与宿主载荷共用）。
 * @param a 档位
 * @return normal / superscript / subscript
 */
inline const char* vertAlignName(VertAlign a) {
    if (a == VertAlign::Superscript) return "superscript";
    if (a == VertAlign::Subscript) return "subscript";
    return "normal";
}

/**
 * 按字面量认竖向位置。
 * @param name 字面量
 * @param out 解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool vertAlignFromName(const std::string& name, VertAlign* out) {
    if (name == "normal") {
        *out = VertAlign::Normal;
        return true;
    }
    if (name == "superscript") {
        *out = VertAlign::Superscript;
        return true;
    }
    if (name == "subscript") {
        *out = VertAlign::Subscript;
        return true;
    }
    return false;
}

/**
 * 下划线的线型。
 *
 * 线型与开关合为一个字段：旧写法拆成 bool + 样式时，"样式是双线但开关是关的"是一个
 * 能写出来的状态，而它没有语义。缺席 = 继承样式层，None = 显式取消（覆盖样式层）。
 */
enum class UnderlineStyle : uint8_t {
    None = 0,
    Single = 1,
    Double = 2,
    Dotted = 3,
    Dashed = 4,
    Wavy = 5,
};

/**
 * 线型的字面量（记录 JSON 与宿主载荷共用）。
 * @param s 线型
 * @return none / single / double / dotted / dashed / wavy
 */
inline const char* underlineStyleName(UnderlineStyle s) {
    switch (s) {
        case UnderlineStyle::Single:
            return "single";
        case UnderlineStyle::Double:
            return "double";
        case UnderlineStyle::Dotted:
            return "dotted";
        case UnderlineStyle::Dashed:
            return "dashed";
        case UnderlineStyle::Wavy:
            return "wavy";
        case UnderlineStyle::None:
            break;
    }
    return "none";
}

/**
 * 按字面量认线型。
 * @param name 字面量
 * @param out 解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool underlineStyleFromName(const std::string& name, UnderlineStyle* out) {
    if (name == "none") {
        *out = UnderlineStyle::None;
        return true;
    }
    if (name == "single") {
        *out = UnderlineStyle::Single;
        return true;
    }
    if (name == "double") {
        *out = UnderlineStyle::Double;
        return true;
    }
    if (name == "dotted") {
        *out = UnderlineStyle::Dotted;
        return true;
    }
    if (name == "dashed") {
        *out = UnderlineStyle::Dashed;
        return true;
    }
    if (name == "wavy") {
        *out = UnderlineStyle::Wavy;
        return true;
    }
    return false;
}

struct CharFormat {
    /**
     * 加粗；没设置表示继承。
     */
    std::optional<bool> bold;

    /**
     * 斜体。
     */
    std::optional<bool> italic;

    /**
     * 下划线的线型（含开关）。未设置 = 继承，None = 显式取消。
     */
    std::optional<UnderlineStyle> underline;

    /**
     * 下划线颜色。未设置 = 继承；alpha 0 = 显式自动（跟随文字颜色）。
     */
    std::optional<Color> underline_color;

    /**
     * 删除线。与下划线同样只由绘制层按行进画线，不参与排版度量。
     */
    std::optional<bool> strikeout;

    /**
     * 上标 / 下标。排版权按 0.65 倍字号取字形并抬降原点；模型字号与行高不变。
     */
    std::optional<VertAlign> vert_align;

    /**
     * 高亮（文字背景色）。四通道颜色：alpha 0 表示显式取消，未设置表示继承样式层。
     */
    std::optional<Color> highlight;

    /**
     * 字体（引擎侧是字体库下标；字体名与回退链到 1.6 的样式表再定）。
     */
    std::optional<int> font_index;

    /**
     * 字号。用 Length 而不是磅值：绝对长度按 EMU 存，与段落格式同一套表示（第十一节）。
     */
    std::optional<Length> size;

    /**
     * 字色。
     */
    std::optional<Color> color;

    /**
     * 字间距（字符之后的附加空白）。未设置 = 继承样式层；0 = 显式取消；正值放宽、负值收紧。
     * 只接受绝对长度（排版层折成磅；非绝对长度在编译期记诊断）。
     */
    std::optional<Length> letter_spacing;

    /**
     * 超链接目标。未设置 = 继承；空串 = 显式取消；非空 = 链接目标（URL 或以 # 开头的
     *   文档内锚点）。链接挂在字符标记上：它随文本节点归属，自然不跨段落，剪辑与替换
     *   也随字符格式走同一条路。绘制时非空链接覆盖为蓝字加单下划线（显式字色与线型优先）。
     */
    std::optional<std::string> link;

    /**
     * 一个属性都没设置吗。规范化靠它判断"标记集合是否相同"，编译靠它判断"有没有被丢掉的
     * 字符样式"。
     * @return true = 一个属性都没设置（等于"全部继承"）
     */
    bool empty() const {
        return !bold.has_value() && !italic.has_value() && !underline.has_value() &&
               !underline_color.has_value() && !strikeout.has_value() && !vert_align.has_value() &&
               !highlight.has_value() && !font_index.has_value() && !size.has_value() &&
               !color.has_value() && !letter_spacing.has_value() && !link.has_value();
    }

    /**
     * 逐字段相等就是"标记集合相同"。合并相邻文本节点的判据正是它，所以必须是全字段比较，
     * 不能只看其中几个。
     */
    bool operator==(const CharFormat& o) const = default;
};

/**
 * 字段表：内容哈希从这一份生成（见 document.cpp 的 hashCharFormat）。
 *
 * 为什么不直接抄一遍：手抄的字段顺序与 operator== 之间没有任何闸 —— 加一个字段、
 * 忘了在哈希里补，症状是"改了这个属性，修订哈希没变"，缓存与撤销都会当成没发生。
 * 表与 operator== 仍然可能各漏一次，但两者都只在这里改一行，不会再出现"一处改了一处没改"。
 */
inline constexpr auto kCharFormatFields = std::tuple{
    &CharFormat::bold,           &CharFormat::italic,
    &CharFormat::underline,      &CharFormat::underline_color,
    &CharFormat::strikeout,      &CharFormat::vert_align,
    &CharFormat::highlight,      &CharFormat::font_index,
    &CharFormat::size,           &CharFormat::color,
    &CharFormat::letter_spacing, &CharFormat::link,
};

/**
 * 逐字段合并：over 里设置了的覆盖 under，没设置的保留 under 的。
 *
 * 样式链的三层解析就是它按"从根到叶"的顺序叠加，内联 marks 最后叠一次。放在这一层而不是
 * 样式层，是因为它只认这六个字段，与样式表没有关系。
 * @param under 下层（被覆盖）
 * @param over 上层（设置了的覆盖下层）
 * @return 合并结果
 */
CharFormat mergeCharFormat(const CharFormat& under, const CharFormat& over);

/**
 * 逐字段取"两个标记都认同的部分"：不相等的那一项清成未设置。
 *
 * 它是回显用的：工具栏要回答"选中这一段是什么格式"，而一段里可能有一半是粗体。三态在这里
 * 正好合适 —— 缺席就表示"这一段没有统一的值"，按钮不点亮，用户按下去等于给它统一成粗体。
 * @param a 第一个标记
 * @param b 第二个标记
 * @return 共同值
 */
CharFormat intersectCharFormat(const CharFormat& a, const CharFormat& b);

}  // namespace heditor
