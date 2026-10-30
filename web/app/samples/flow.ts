/**
 * 样例文档的段内位置 -> 全局流位置。
 *
 * 位置入口收的是流位置，库不再做"段号 + 偏移"的换算。样例的文档全由纯段落拼成，
 *   所以流位置就是一枚节边界、前面几段各自的长度、每段一枚段落标记，再加段内偏移。
 * 控件与表格会插进流里、打破这个加法：那种文档要拿命中结果或诊断面的 flowAt 换位置，
 *   不要拿这个函数硬算。
 */

/**
 * 把段内位置换成流位置。
 * @param texts 每一段的文本（按段序）
 * @param para 段号
 * @param offset 段内码点偏移
 * @returns 全局流位置
 */
export function flowOf(texts: string[], para: number, offset: number): number {
  let flow = 1;
  for (let i = 0; i < para; ++i) flow += texts[i].length + 1;
  return flow + offset;
}
