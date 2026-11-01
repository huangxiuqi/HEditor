/**
 * 枚举与名字的互转：落盘格式的实现。
 *
 * 序列化只写名字（读的人不依赖枚举数值），不认识的名字一律拒绝而不是猜一个默认值。
 * 这些函数是导出面的实现细节 —— 产品面拿到的已经是枚举，只有写盘/读盘需要字符串。
 * 所以它们集中在内部，api/ 里的头只有枚举本身。
 *
 * 新增一个要落盘的枚举时，名字表加在这里，而不是加回 api/。
 */
#pragma once

#include "core/doc/api/control_spec.h"
#include "core/doc/api/field_spec.h"
#include "core/doc/api/formula_spec.h"
#include "core/doc/api/image_spec.h"
#include "core/doc/api/section_spec.h"
#include "core/doc/api/table_spec.h"

namespace heditor {

/**
 * 下划线档的名字。
 * @param u 档位
 * @return 名字
 */
const char* underlineName(Underline u);

/**
 * 值形态名 → 值形态。不认识的名字返回 false。序列化按名字落盘（理由见 nodeKindFromName）。
 * @param name 名字
 * @param out 写回值形态
 * @return true = 名字认识
 */
bool valueShapeFromName(const std::string& name, ValueShape* out);

/**
 * 名字转下划线档。
 * @param name 名字
 * @param out 写回档位
 * @return true = 名字认识
 */
bool underlineFromName(const std::string& name, Underline* out);

/**
 * 名字转对齐方式。
 * @param name 名字
 * @param out 写回对齐
 * @return true = 名字认识
 */
bool alignFromName(const std::string& name, Align* out);

/**
 * 名字转线型。
 * @param name 名字
 * @param out 写回线型
 * @return true = 名字认识
 */
bool borderStyleFromName(const std::string& name, BorderStyle* out);

/**
 * 名字转超出档。
 * @param name 名字
 * @param out 写回档位
 * @return true = 名字认识
 */
bool overflowFromName(const std::string& name, Overflow* out);

/**
 * 对齐方式的名字。
 * @param a 对齐
 * @return 名字
 */
const char* alignName(Align a);

/**
 * 属性名，用于诊断与报告。
 * @param prop 属性
 * @return 名字
 */
const char* controlPropName(ControlProp prop);

/**
 * 种类名，用于诊断与报告。
 * @param shape 值形态
 * @return 名字
 */
const char* valueShapeName(ValueShape shape);

/**
 * 线型的名字。
 * @param s 线型
 * @return 名字
 */
const char* borderStyleName(BorderStyle s);

/**
 * 超出档的名字，用于诊断与落盘。
 * @param o 档位
 * @return 名字
 */
const char* overflowName(Overflow o);

/**
 * 行高规则与单元格垂直对齐的文本形式。序列化与宿主共用同一份名字，
 * 两边各写一遍必然分叉（一个写 "atLeast"、另一个写 "at_least"）。
 * @param rule 行高规则
 * @return 名字
 */
const char* heightRuleName(HeightRule rule);

/**
 * 名字转行高规则。
 * @param name 名字
 * @param out 写回规则
 * @return true = 名字认识
 */
bool heightRuleFromName(const std::string& name, HeightRule* out);

/**
 * 格内垂直对齐的名字。
 * @param align 对齐
 * @return 名字
 */
const char* cellVAlignName(CellVAlign align);

/**
 * 名字转格内垂直对齐。
 * @param name 名字
 * @param out 写回对齐
 * @return true = 名字认识
 */
bool cellVAlignFromName(const std::string& name, CellVAlign* out);

/**
 * 方向的名字。
 * @param o 方向
 * @return 名字
 */
const char* orientationName(Orientation o);

/**
 * 名字转方向。
 * @param text 名字
 * @param out 写回方向
 * @return true = 名字认识
 */
bool orientationFromName(const std::string& text, Orientation* out);

/**
 * 分节方式的名字。
 * @param b 分节方式
 * @return 名字
 */
const char* sectionBreakName(SectionBreak b);

/**
 * 名字转分节方式。
 * @param text 名字
 * @param out 写回分节方式
 * @return true = 名字认识
 */
bool sectionBreakFromName(const std::string& text, SectionBreak* out);

/**
 * 垂直分布的名字。
 * @param a 分布
 * @return 名字
 */
const char* verticalAlignName(VerticalAlign a);

/**
 * 名字转垂直分布。
 * @param text 名字
 * @param out 写回分布
 * @return true = 名字认识
 */
bool verticalAlignFromName(const std::string& text, VerticalAlign* out);

/**
 * 页码格式的名字。
 * @param f 格式
 * @return 名字
 */
const char* pageNumberFormatName(PageNumberFormat f);

/**
 * 名字转页码格式。
 * @param text 名字
 * @param out 写回格式
 * @return true = 名字认识
 */
bool pageNumberFormatFromName(const std::string& text, PageNumberFormat* out);

/**
 * 名字与枚举的互换。落盘只写名字（第六节：格式里的枚举用字符串），
 * 于是加一档不改格式、旧文件读得回来。
 * @param a 浮动方式
 * @return 名字
 */
const char* imageAnchorName(ImageAnchor a);

/**
 * 绕排方式的名字。
 * @param w 绕排方式
 * @return 名字
 */
const char* imageWrapName(ImageWrap w);

/**
 * 名字转浮动方式。
 * @param name 名字
 * @param out 写回方式
 * @return true = 名字认识
 */
bool imageAnchorFromName(const std::string& name, ImageAnchor* out);

/**
 * 名字转绕排方式。
 * @param name 名字
 * @param out 写回方式
 * @return true = 名字认识
 */
bool imageWrapFromName(const std::string& name, ImageWrap* out);

/**
 * 名字与枚举的互换。落盘只写名字，理由同 image_spec.h。
 * @param b 后端
 * @return 名字
 */
const char* formulaBackendName(FormulaBackend b);

/**
 * 名字转公式后端。
 * @param name 名字
 * @param out 写回后端
 * @return true = 名字认识
 */
bool formulaBackendFromName(const std::string& name, FormulaBackend* out);

/**
 * 域种类的名字。
 * @param kind 种类
 * @return 名字
 */
const char* fieldKindName(FieldKind kind);

/**
 * 名字转域种类。
 * @param name 名字
 * @param out 写回种类
 * @return true = 名字认识
 */
bool fieldKindFromName(const std::string& name, FieldKind* out);

}  // namespace heditor
