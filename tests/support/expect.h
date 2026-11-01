/**
 * 判据的公共断言口与文档装载口。
 *
 * 两份判据 TU 各自写过一份 expectTrue / expectNear 与计数，一份东西两处维护 —— 改一处忘一处。
 * 这里收成一份。openDoc 也放这里：它把"装文档"固定成产品的那条路（序列化 → loadDocument），
 * 判据没有第二个办法把一棵树塞进引擎。
 */
#pragma once

#include <cmath>
#include <cstdio>
#include <string>

#include "core/doc/api/serialize.h"
#include "core/engine/api/engine.h"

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
 * 装一份修订：按产品的存盘格式写出来，再走打开的那条入口。
 *
 * 宿主手里只有 JSON 与命令两条路，判据不能把树直接塞进引擎。序列化顺带当一道闸：
 *   树里有写不出来的形状（节点号重复、结构坏了）在这里当场红，而不是等排版给出怪结果。
 * @param e 引擎
 * @param doc 修订
 * @param sheet 样式表
 */
inline void openDoc(heditor::EditorEngine& e, heditor::doc::Doc doc,
                    const heditor::StyleSheet& sheet = {}) {
    const heditor::doc::SerializeResult written = heditor::doc::serialize(doc, sheet);
    expectTrue(written.ok, "夹具文档能按产品格式写出来：" + written.error);
    const heditor::doc::DeserializeResult opened = e.loadDocument(written.text);
    expectTrue(opened.ok, "夹具文档能按产品入口打开：" + opened.error);
}

}  // namespace testutil
