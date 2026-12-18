/**
 * 段落格式：段落级属性的集合，挂在段落结束标记上（第三节：段落属性的唯一宿主）。
 *
 * 0.4 时字段形状整体借用 BlockSpec 的块级字段，因为那一步的判据是"编译结果与现有
 * BlockSpec 路径逐字段一致"。0.5 把其中两个长度字段换成模型自己的表示（Length，EMU 定点），
 * 编译时做一次换算 —— 引擎仍然只吃磅值，所以那条判据依然成立，而且它现在顺带证明了
 * 长度换算的精确性。
 *
 * 本结构是解析之后的完整形式：节点上挂的是 ParaFormatPatch（只存与样式不同的那些属性），
 * 编译时按"文档默认值 → 样式链 → 内联覆盖"三层解析出它（1.6）。引擎只吃这里的结果，
 * 不认识样式表。
 *
 * 为什么不另建一张"段落格式表"：编译要按流顺序取它，而流顺序就是树的顺序，
 * 与 Node.hidden 同理（挂在节点上，树一改自然跟着变）。
 */
#pragma once

#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "core/doc/api/length.h"
#include "core/utils/api/types.h"
#include "core/utils/api/writing_mode.h"

namespace heditor {
/**
 * 行距规则。与 OOXML 的 w:lineRule 一一对应，也是 Word 段落面板上那三档。
 *
 * 三态的差别只在"行高怎么定"：auto 按单倍行高的倍数；exact 就是那个磅值，内容更高时
 * 裁掉（Word 也是裁，不是溢出）；atLeast 取固定值与内容高的较大者。
 */
enum class LineSpacingRule : uint8_t {
    /**
     * 倍数行距：行高 = 单倍行高 × 倍数。默认档。
     */
    Auto = 0,

    /**
     * 固定值：行高就是给定磅值，内容超出部分裁掉。
     */
    Exact = 1,

    /**
     * 最小值：行高不小于给定磅值，内容更高时跟着长。
     */
    AtLeast = 2,
};

/**
 * 行距规则的字面量。文档 JSON 与宿主载荷共用这一份，读回来也认它。
 * @param r 规则
 * @return auto / exact / atLeast
 */
inline const char* lineSpacingRuleName(LineSpacingRule r) {
    if (r == LineSpacingRule::Exact) return "exact";
    if (r == LineSpacingRule::AtLeast) return "atLeast";
    return "auto";
}

/**
 * 按字面量认行距规则。
 * @param name 字面量
 * @param out  解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool lineSpacingRuleFromName(const std::string& name, LineSpacingRule* out) {
    if (name == "auto") {
        *out = LineSpacingRule::Auto;
        return true;
    }
    if (name == "exact") {
        *out = LineSpacingRule::Exact;
        return true;
    }
    if (name == "atLeast") {
        *out = LineSpacingRule::AtLeast;
        return true;
    }
    return false;
}

/**
 * 倍数行距的刻度：240 分之一行。
 *
 * 与 OOXML 的 w:line 同一口径（lineRule 为 auto 时它就是 240 分之一行），240 即单倍。
 * 整数刻度让"1.3 倍"这类十进制说法原样存下来：1.3 存 312，写盘读回还是 312。用浮点存
 * 则 1.3f 只是 1.29999995，最短十进制文本虽然仍是 1.3，二进制里已经不是一个精确的
 * 十进制值，任何一层按数值比较都会得到"不等于 1.3"。
 */
inline constexpr int kLineFactorUnits = 240;

/**
 * 刻度值换算成排版用的浮点倍数。
 * @param units 刻度值（240 = 单倍）
 * @return 倍数（编译产物的表示，文档里不存浮点）
 */
inline float lineFactorFloat(int units) {
    return static_cast<float>(units) / static_cast<float>(kLineFactorUnits);
}

/**
 * 段落对齐：左 / 居中 / 右 / 两端对齐。
 *
 * 两端对齐只在排版落位时把非末行的余量按断行机会均分，断行与行高不变。
 */
enum class ParaAlign : uint8_t { Left = 0, Center = 1, Right = 2, Justify = 3 };

/**
 * 段落对齐的字面量（记录 JSON 与宿主载荷共用）。
 * @param a 对齐档位
 * @return left / center / right / justify
 */
inline const char* paraAlignName(ParaAlign a) {
    if (a == ParaAlign::Center) return "center";
    if (a == ParaAlign::Right) return "right";
    if (a == ParaAlign::Justify) return "justify";
    return "left";
}

/**
 * 按字面量认段落对齐。
 * @param name 字面量
 * @param out 解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool paraAlignFromName(const std::string& name, ParaAlign* out) {
    if (name == "left") {
        *out = ParaAlign::Left;
        return true;
    }
    if (name == "center") {
        *out = ParaAlign::Center;
        return true;
    }
    if (name == "right") {
        *out = ParaAlign::Right;
        return true;
    }
    if (name == "justify") {
        *out = ParaAlign::Justify;
        return true;
    }
    return false;
}

/**
 * 标题级别的上限：一至六级标题，0 表示正文。
 */
inline constexpr int kMaxHeadingLevel = 6;

/**
 * 制表位的对齐方式：左对齐 / 居中 / 右对齐。
 *
 * 左对齐把后续文字的左沿停在制表位上；居中与右对齐按"制表符之后到下一个制表符（或段尾）"
 * 那一段文字的宽度反推起点，使文字中点或右沿落在停靠位上。
 */
enum class TabAlign : uint8_t { Left = 0, Center = 1, Right = 2 };

/**
 * 制表位对齐的字面量（记录 JSON 与宿主载荷共用）。
 * @param a 对齐方式
 * @return left / center / right
 */
inline const char* tabAlignName(TabAlign a) {
    if (a == TabAlign::Center) return "center";
    if (a == TabAlign::Right) return "right";
    return "left";
}

/**
 * 按字面量认制表位对齐。
 * @param name 字面量
 * @param out 解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool tabAlignFromName(const std::string& name, TabAlign* out) {
    if (name == "left") {
        *out = TabAlign::Left;
        return true;
    }
    if (name == "center") {
        *out = TabAlign::Center;
        return true;
    }
    if (name == "right") {
        *out = TabAlign::Right;
        return true;
    }
    return false;
}

/**
 * 一个制表位：位置（自段落内容左沿起算的绝对长度）与对齐方式。
 */
struct TabStop {
    /**
     * 制表位位置（通常是绝对值；编译期要求绝对长度）。
     */
    Length pos = Length::abs(0);

    /**
     * 对齐方式，默认左对齐。
     */
    TabAlign align = TabAlign::Left;

    bool operator==(const TabStop& o) const = default;
};

/**
 * 列表样式：无列表 / 无序三档 / 有序（阿拉伯数字）。
 *
 * None 是显式取消（三态里的"设成没有"）；Disc / Circle / Square 是无序列表的三种符号，
 * Decimal 是有序列表。样式本身已定有序无序，不再另设 kind 字段 —— 两处各存一半能写出
 * "有序但用圆点"这种没有语义的状态。
 */
enum class ListStyle : uint8_t { None = 0, Disc = 1, Circle = 2, Square = 3, Decimal = 4 };

/**
 * 列表样式的字面量（记录 JSON 与宿主载荷共用）。
 * @param s 样式
 * @return none / disc / circle / square / decimal
 */
inline const char* listStyleName(ListStyle s) {
    if (s == ListStyle::Disc) return "disc";
    if (s == ListStyle::Circle) return "circle";
    if (s == ListStyle::Square) return "square";
    if (s == ListStyle::Decimal) return "decimal";
    return "none";
}

/**
 * 按字面量认列表样式。
 * @param name 字面量
 * @param out  解析结果（认得出时才写）
 * @return true = 认得这个名字
 */
inline bool listStyleFromName(const std::string& name, ListStyle* out) {
    if (name == "none") {
        *out = ListStyle::None;
        return true;
    }
    if (name == "disc") {
        *out = ListStyle::Disc;
        return true;
    }
    if (name == "circle") {
        *out = ListStyle::Circle;
        return true;
    }
    if (name == "square") {
        *out = ListStyle::Square;
        return true;
    }
    if (name == "decimal") {
        *out = ListStyle::Decimal;
        return true;
    }
    return false;
}

/**
 * 列表层级的上限：0 是顶层，8 是最深一级（共 9 级）。
 */
inline constexpr int kMaxListLevel = 8;

/**
 * 标题级别对应的内置标题字号（磅）。
 *
 * 一至六级是 26 / 24 / 22 / 20 / 18 / 16 磅，与旧核心的标题预设同档；其余值返回 0。
 * 标题样式只有字号与加粗两项，加粗在编译层落成块级字重（段落格式里没有字重字段）。
 * @param level 标题级别
 * @return 字号（磅）；正文或越界返回 0
 */
inline float headingFontSizePt(int level) {
    switch (level) {
        case 1:
            return 26.0f;
        case 2:
            return 24.0f;
        case 3:
            return 22.0f;
        case 4:
            return 20.0f;
        case 5:
            return 18.0f;
        case 6:
            return 16.0f;
        default:
            return 0.0f;
    }
}

/**
 * 段落格式。只对段落结束标记（ParagraphMark）有意义，其余种类读它没有定义。
 *
 * 默认值取自 BlockSpec 的默认值（12 磅字号、单倍行距、6 磅段后距）：于是"末尾还没有
 * 结束标记的那一段"直接用默认格式编译，不需要再引一层文档默认格式（1.6 的样式表才需要）。
 */
struct ParaFormat {
    /**
     * 主字体（FontLibrary 里的下标）。
     */
    int font_index = 0;

    /**
     * 字号。绝对长度（EMU），默认 12 磅。字号必须是绝对长度 —— 相对字号算不出磅值，
     * 编译期会拒绝非绝对的字号并给诊断。
     */
    Length size = Length::abs(ptToEmu(12.0));

    /**
     * 书写模式（横排 / 竖排与列序）。
     */
    WritingMode wm = WritingMode::HorizontalTB();

    /**
     * 行距规则（auto / exact / atLeast）。值在下面两栏：auto 只看倍数，
     * exact 与 atLeast 只看磅值。默认 auto。
     */
    LineSpacingRule line_rule = LineSpacingRule::Auto;

    /**
     * 倍数行距的刻度值（240 分之一行，240 即单倍，见 kLineFactorUnits）。
     *
     * 相对单倍行高（字体的 ascent + descent + lineGap）：240 与 Word 的单倍行距同口径，
     * 312 就是 1.3 倍。只在 line_rule 是 auto 时有意义。
     */
    int line_240 = kLineFactorUnits;

    /**
     * 固定值 / 最小值的磅值（EMU）。0 视为没设，按 auto 处理。
     * 只在 line_rule 是 exact 或 atLeast 时有意义。
     */
    Length line_exact = Length::abs(0);

    /**
     * 段前距。绝对长度（EMU），默认 0 磅。
     *
     * 与段后距各算各的：Word 里相邻两段的 6 磅 + 6 磅是 12 磅，不折叠（CSS 的 margin
     * 会折叠成 6，那是唯一一处不能照抄浏览器的段落属性）。页顶让出的那一段不加
     * —— 分页之后段首的那截空白属于页边距，不属于段落。
     */
    Length space_before = Length::abs(ptToEmu(0.0));

    /**
     * 段后距。绝对长度（EMU），默认 6 磅（与 BlockSpec 同一档，比 10 磅紧凑一档）。
     */
    Length space_after = Length::abs(ptToEmu(6.0));

    /**
     * 这一段之前强制分页。
     */
    bool page_break_before = false;

    /**
     * 语言标签（BCP 47，例如 zh / mn）。指向驻留字符串（interned），静态生存期，
     * 与 HarfBuzz 的 hb_language_t 是同一个约定；nullptr 表示不指定。
     * 为什么不拿 std::string 存：编译产物里的语言标签要能安全地活过这一次编译，
     * 而 BlockSpec 用的是裸指针（见 layout.h），驻留字符串是两边都能接受的形状。
     */
    const char* language = nullptr;

    /**
     * 默认字色。
     */
    Color color = Color::rgb(24, 24, 24);

    /**
     * 字体回退链（在主字体之后依次尝试）。
     */
    std::vector<int> fallback_font_indices;

    /**
     * 本段的对齐方式。
     */
    ParaAlign align = ParaAlign::Left;

    /**
     * 标题级别：0 = 正文，1..6 = 一至六级标题。既是内置标题样式的开关，也是大纲级别。
     */
    int heading = 0;

    /**
     * 列表样式：None = 不是列表，其余为无序 / 有序列表。
     */
    ListStyle list = ListStyle::None;

    /**
     * 列表层级：0 是顶层，0..8。
     */
    int list_level = 0;

    /**
     * 有序列表的起始编号（本段作为所在层级的新首项时采用）。
     */
    int list_start = 1;

    /**
     * 显式制表位（按作者给定顺序存，编译期按位置排序；空 = 只用默认间隔）。
     */
    std::vector<TabStop> tab_stops;
};

/**
 * 段落格式的"只写了差异"形式：未设置的字段表示继承，设置了的表示覆盖。
 *
 * 元素只存样式引用加与样式不同的那些属性（第六节），所以节点上挂的是本结构而不是完整的
 * ParaFormat —— 完整形式带着全部默认值，一挂上就"处处都是内联覆盖"，样式再也起不了作用。
 * 它与 CharFormat 是同一个口径（三态、随规范化比较），只是字段集是段落级的那一组。
 *
 * 为什么可选的是 language 而不是让裸指针兼表"未设置"：裸指针的 nullptr 在 ParaFormat 里
 * 表示"不指定语言"，那是设置成了空，与"这一层没说"不是一回事。混起来就没法把某个语言
 * 从下层继承的值上取消掉。
 */
struct ParaFormatPatch {
    /**
     * 覆盖主字体；没设置表示继承。
     */
    std::optional<int> font_index;

    /**
     * 覆盖字号（必须是绝对长度）。
     */
    std::optional<Length> size;

    /**
     * 覆盖书写模式。
     */
    std::optional<WritingMode> wm;

    /**
     * 覆盖行距规则。
     */
    std::optional<LineSpacingRule> line_rule;

    /**
     * 覆盖行距倍数的刻度值（240 分之一行，只在 auto 档生效）。
     */
    std::optional<int> line_240;

    /**
     * 覆盖行距的固定值（exact / atLeast 档，必须是绝对长度）。
     */
    std::optional<Length> line_exact;

    /**
     * 覆盖段前距。
     */
    std::optional<Length> space_before;

    /**
     * 覆盖段后距。
     */
    std::optional<Length> space_after;

    /**
     * 覆盖"段前分页"。
     */
    std::optional<bool> page_break_before;

    /**
     * 覆盖语言标签。外层是 optional、内层才是裸指针：nullptr 表示"指定为空"，与"这一层没说"是两件事。
     */
    std::optional<const char*> language;

    /**
     * 覆盖字色。
     */
    std::optional<Color> color;

    /**
     * 覆盖回退链。
     */
    std::optional<std::vector<int>> fallback_font_indices;

    /**
     * 覆盖对齐方式。
     */
    std::optional<ParaAlign> align;

    /**
     * 覆盖标题级别：0 = 正文显式取消，1..6 = 一至六级标题。
     */
    std::optional<int> heading;

    /**
     * 覆盖列表样式：None 显式取消，其余设列表样式。
     */
    std::optional<ListStyle> list;

    /**
     * 覆盖列表层级：0..8。
     */
    std::optional<int> list_level;

    /**
     * 覆盖有序列表的起始编号（≥1）。
     */
    std::optional<int> list_start;

    /**
     * 覆盖显式制表位：整表覆盖；空数组表示显式清除所有显式制表位（只留默认间隔）。
     */
    std::optional<std::vector<TabStop>> tab_stops;

    /**
     * 一个字段都没设置吗。规范化与诊断靠它判断"这一段有没有内联覆盖"。
     * @return true = 一个字段都没设置（没有内联覆盖）
     */
    bool empty() const {
        return !font_index.has_value() && !size.has_value() && !wm.has_value() &&
               !line_rule.has_value() && !line_240.has_value() && !line_exact.has_value() &&
               !space_before.has_value() && !space_after.has_value() &&
               !page_break_before.has_value() && !language.has_value() && !color.has_value() &&
               !fallback_font_indices.has_value() && !align.has_value() && !heading.has_value() &&
               !list.has_value() && !list_level.has_value() && !list_start.has_value() &&
               !tab_stops.has_value();
    }

    bool operator==(const ParaFormatPatch& o) const = default;
};

/**
 * 字段表：内容哈希从这一份生成（见 document.cpp 的 hashParaPatch）。
 *
 * 顺序就是混进哈希的顺序。理由与 kCharFormatFields 同：手抄的字段集合与
 * operator== 之间没有闸，漏一个的症状是"改了段落格式，修订哈希没变"。
 */
inline constexpr auto kParaFormatPatchFields = std::tuple{
    &ParaFormatPatch::font_index,
    &ParaFormatPatch::size,
    &ParaFormatPatch::wm,
    &ParaFormatPatch::line_rule,
    &ParaFormatPatch::line_240,
    &ParaFormatPatch::line_exact,
    &ParaFormatPatch::space_before,
    &ParaFormatPatch::space_after,
    &ParaFormatPatch::page_break_before,
    &ParaFormatPatch::language,
    &ParaFormatPatch::color,
    &ParaFormatPatch::fallback_font_indices,
    &ParaFormatPatch::align,
    &ParaFormatPatch::heading,
    &ParaFormatPatch::list,
    &ParaFormatPatch::list_level,
    &ParaFormatPatch::list_start,
    &ParaFormatPatch::tab_stops,
};

/**
 * 逐字段合并两个 patch：over 里设置了的覆盖 under，没设置的保留 under 的。
 * 样式链的解析就是它按"从根到叶"的顺序叠加。
 * @param under 下层
 * @param over 上层（设置了的覆盖下层）
 * @return 合并结果
 */
ParaFormatPatch mergeParaFormatPatch(const ParaFormatPatch& under, const ParaFormatPatch& over);

/**
 * 驻留一个语言标签，返回静态生存期的指针。
 *
 * ParaFormat 的 language 是裸指针（引擎侧的 BlockSpec 也用它），所以标签必须活过任何一次
 * 编译。从文件读回来时字符串是临时的，只能靠驻留把它钉住 —— 这也是"驻留字符串"这个约定
 * 在序列化（1.10）这一侧的唯一落点。空标签返回 nullptr（表示不指定语言）。
 * @param tag 语言标签
 * @return 静态生存期的指针；空标签为 nullptr
 */
const char* internLanguage(const std::string& tag);

}  // namespace heditor
