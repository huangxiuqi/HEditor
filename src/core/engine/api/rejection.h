/**
 * 一次编辑被拒的记账（契约）。
 *
 * 宿主读 blockedEdits / lastRejection 时拿到的是这里的两样东西：拒的类别、原话、拒在哪。
 *   这两个类型只在宿主面的返回值里出现，所以必须住在导出目录；与命令层的 Step / EditView
 *   混在同一个头里时，宿主面返回 Rejection 就等于把引擎内部实现带进了每个 include 者。
 */
#pragma once

#include <cstdint>
#include <string>

#include "core/doc/api/capability.h"
#include "core/doc/api/flow_types.h"

namespace heditor {

/**
 * 一次被拒的编辑。
 *
 * reason 是给宿主分支用的类别，detail 是策略层算出来的那句原话（谁拒的、哪个字段）。
 *   两者都要：界面按 reason 决定怎么提示，detail 让"只读字段上敲字没反应"变成
 *   "patient_name 是只读字段"。at / control 给的是"拒在哪里"，宿主用它定位到具体字段。
 */
struct Rejection {
    /**
     * 为什么拒。None 表示还没有拒过。
     */
    doc::BlockReason reason = doc::BlockReason::None;

    /**
     * 策略层给的原话（可能为空）。
     */
    std::string detail;

    /**
     * 拒的时候光标在哪（流位置）。
     */
    FlowPos at = 0;

    /**
     * 光标所在控件下标（-1 = 不在控件里）。
     */
    int control = -1;

    /**
     * 单调序号：宿主比它就知道"这一下又被拒了没有"。
     */
    long long seq = 0;
};

/**
 * 被拒记账：计数 + 最近一次。
 *
 * 计数是诊断量，最近一次是给宿主反馈的。两者一起更新，避免"计数涨了
 *   但读不到原因"。
 */
struct RejectionSink {
    /**
     * 累计被拒次数。
     */
    long long count = 0;

    /**
     * 最近一次被拒的细节。
     */
    Rejection last;
};

}  // namespace heditor
