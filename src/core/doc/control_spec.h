/**
 * control_spec 的内部补充。
 *
 * 公开部分在 api/control_spec.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/control_spec.h"

namespace heditor {

/**
 * 串是不是一个合法的 ISO 日期时间（YYYY-MM-DDTHH:MM:SS，范围含闰年）。空串算合法。
 * @param iso ISO 串
 * @return true = 空串或合法日期时间
 */
bool isoDateTimeValid(const std::string& iso);

/**
 * 取自定义特有层；不是自定义类型返回 nullptr。
 * @param spec 控件记录
 * @return 自定义特有层
 */
const CustomDetail* customOf(const ControlSpec& spec);

/**
 * 把 ISO 串按格式串折成显示文字。
 *
 * 值是 ISO 串（YYYY-MM-DDTHH:MM:SS），显示才是格式串 —— 存与显分开，换格式不改数据。
 * 认的记号是 yyyy / MM / dd / HH / mm / ss，其余字符原样输出。解析不了就原样返回输入，
 * 不猜、不补零：把一份坏的日期显示成"看起来正常"的日期，比显示原文更危险。
 * @param iso ISO 串（YYYY-MM-DDTHH:MM:SS）
 * @param pattern 格式串（空 = 默认格式）
 * @return 显示文字
 */
std::string formatControlDate(const std::string& iso, const std::string& pattern);

/**
 * 控件外观的摘要（括号颜色、边框粗细、记号颜色与尺寸）。
 *
 * 放进块流对象的内容指纹里：边界不占字形，改这些属性时位置一个都不动，行指纹若不比
 * 它，那一页就被判成新鲜 —— 命令成功了、读回的值也对，画面却停在旧帧（TRAPS 195 同族）。
 * 两个编译入口（模型树与投影）共用这一份，免得两处各写一份、迟早只改一处。
 * @param a 控件外观
 * @return 摘要
 */
uint64_t controlAppearanceDigest(const Appearance& a);

/**
 * 日期值的默认格式。与 docs 里那条一致：2026年10月26日 01时57分41秒。
 */
inline constexpr const char* kDefaultDateFormat = "yyyy年MM月dd日 HH时mm分ss秒";

}  // namespace heditor
