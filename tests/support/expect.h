/**
 * 判据的公共断言口。
 *
 * 两份判据 TU 各自写过一份 expectTrue / expectNear 与计数，一份东西两处维护 —— 改一处忘一处。
 * 这里收成一份。它只依赖标准库：模型层单测不该为了拿一条断言就把引擎头拉进来
 * （装文档那一条在 support/open_doc.h，那里才需要引擎）。
 */
#pragma once

#include <cmath>
#include <cstdio>
#include <string>

namespace testutil {

/** 断言总数（每个 TU 一份，进程级）。 */
inline int g_checks = 0;

/** 失败断言数。 */
inline int g_failures = 0;

/**
 * 记一条断言。
 * @param cond 成立条件
 * @param what 说明
 */
inline void expectTrue(bool cond, const std::string& what) {
    ++g_checks;
    if (cond) {
        std::printf("  [PASS] %s\n", what.c_str());
        return;
    }
    ++g_failures;
    std::printf("  [FAIL] %s\n", what.c_str());
}

/**
 * 记一条带容差的比较。
 * @param a 实际值
 * @param b 期望值
 * @param tol 允许偏差
 * @param what 说明
 */
template <typename A, typename B>
void expectNear(A a, B b, double tol, const std::string& what) {
    ++g_checks;
    const double diff = std::fabs(static_cast<double>(a) - static_cast<double>(b));
    if (diff <= tol) {
        std::printf("  [PASS] %s   (%.4f ≈ %.4f)\n", what.c_str(), static_cast<double>(a),
                    static_cast<double>(b));
        return;
    }
    ++g_failures;
    std::printf("  [FAIL] %s   期望 %.4f，实际 %.4f（偏差 %.4f > %.4f）\n", what.c_str(),
                static_cast<double>(b), static_cast<double>(a), diff, tol);
}

/**
 * 跑一个具名用例，并把失败归到用例名下。
 *
 * 没有这一层时整个二进制只有一个总数：一条断言红了，日志里只有它的说明，没有"这是哪一
 * 组行为"。包成用例之后，失败至少能缩到"建文档与读出"这一组，不必从头读一遍输出。
 * @param name 用例名（打印用）
 * @param fn 用例体
 */
template <typename F>
void runCase(const char* name, F fn) {
    const int before = g_failures;
    std::printf("\n%s\n", name);
    fn();
    const int failed = g_failures - before;
    if (failed == 0) {
        std::printf("  [CASE PASS] %s\n", name);
        return;
    }
    std::printf("  [CASE FAIL] %s（%d 项）\n", name, failed);
}

}  // namespace testutil
