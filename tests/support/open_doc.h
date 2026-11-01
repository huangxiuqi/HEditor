/**
 * 把一份修订装进引擎：固定走产品那条路（序列化 → loadDocument）。
 *
 * 宿主手里只有 JSON 与命令两条路，判据不能把树直接塞进引擎。序列化顺带当一道闸：
 *   树里有写不出来的形状（节点号重复、结构坏了）在这里当场红，而不是等排版给出怪结果。
 *
 * 单独一个头是因为它需要引擎：模型层单测只用断言，不该被这条依赖带上上层。
 */
#pragma once

#include "core/doc/api/serialize.h"
#include "core/engine/api/engine.h"

#include "support/expect.h"

namespace testutil {

/**
 * 装一份修订。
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
