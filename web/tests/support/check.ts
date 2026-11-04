// 断言口：一次性求值，不许重试。
//
// 引擎状态判据必须"调用返回后立刻读"。同线程宿主是同步的，把这条性质改成异步是本项目
// 反复回归的一类问题，而 Playwright 的 expect.poll 与 locator 断言会自动重试 ——
// 用在这类判据上等于把红改成绿。所以这里只留 expect.soft 的一次性形态。
//
// 三个入口对应三个现成匹配器，谁都不实现比较语义：
//   check 收任意谓词的那个布尔，eq 比等值，near 比偏差与容差。
import { expect } from '@playwright/test';

/**
 * 收一条谓词判据；失败也继续把本节的其余判据跑完。
 *
 * 谓词是匹配器表达不了的那一类：像素扫描结果、两个量的比值、区间与存在性。
 * 能写成等值时用 eq，能写成绝对容差时用 near —— 它们的失败信息比一个布尔多得多。
 *
 * @param name 断言名，报告里原样显示
 * @param ok 判定结果
 * @param detail 复现用的读数，接在断言名后面
 */
export function check(name: string, ok: boolean, detail?: string): void {
  expect.soft(ok, detail ? name + '（' + detail + '）' : name).toBe(true);
}

/**
 * 等值判据：失败时给出两边的值与结构差异。
 *
 * 用 toEqual 而不是 toBe：后者走 Object.is，比的是引用，对象与数组永远不等。
 * 也不用 toStrictEqual：读数是跨进程 JSON 来的，undefined 字段在序列化时已经消失，
 * 更严的比较在这条管道里没有额外保护。
 *
 * @param name 断言名
 * @param actual 实测值
 * @param expected 期望值
 */
export function eq<T>(name: string, actual: T, expected: T): void {
  // 显式给 unknown：Playwright 的 MakeMatchers 按 T 的条件类型挑匹配器族，
  //   自由泛型解析不出分支，toEqual 会不在可见成员里。
  expect.soft<unknown>(actual, name).toEqual(expected);
}

/**
 * 容差判据：偏差在容差内算通过。
 *
 * 比的是偏差与容差，不是一个布尔：失败输出直接是 Expected: <= 2 / Received: 3.4，
 * 一眼分得清"刚超一点"与"完全错了"。容差是物理量（设备像素、磅），不是小数位数，
 * 所以不用 toBeCloseTo —— 它的 0.5 x 10^-n 表达不了 2、1.5、12 这类取值。
 *
 * @param name 断言名
 * @param actual 实测值
 * @param expected 期望值
 * @param tol 允许偏差，与两个实测值同单位
 */
export function near(name: string, actual: number, expected: number, tol: number): void {
  expect.soft(Math.abs(actual - expected), name + '（' + actual + ' 对 ' + expected + '）')
    .toBeLessThanOrEqual(tol);
}
