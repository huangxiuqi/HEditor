/**
 * 剪贴板片段：从修订里取出一段内容，变成可移植的值，再插回去。
 *
 * 与 Fragment（扁平的内容片段，只装文本与段落标记）分工不同：这里装的是结构，
 * 用 NodeSpec 递归表达，于是控件、表格、图片、公式都能原样复制 —— 剪贴板要的是
 * "粘回来一模一样"，而不只是文字。
 *
 * 三件事各自独立：captureRange 定"取哪一段、取成什么形状"；writeFragment / readFragment
 * 是落盘格式（跨实例、跨标签页靠它）；插回去由命令层按 InsertNode 做，本模块不碰文档。
 *
 * 粒度：端点落在容器内部时整块复制（半个控件不是内容），文本节点例外，按码点截断。
 * 表格与行不是复制单位，只是过道 —— 内容落在一个格里时复制的是那一格，跨过格边界才
 * 加宽到整张表。节与文档是外壳，复制时下沉一层把内容提上来。
 */
#pragma once

#include <string>
#include <vector>

#include "core/doc/api/document.h"
#include "core/doc/api/flow_types.h"
#include "core/doc/api/serialize.h"
#include "core/doc/api/subtree.h"

namespace heditor::doc {
/**
 * 取内容的结果。失败时 nodes 为空、error 写明原因（没有选中内容、区间越界、含节）。
 */
struct ClipCapture {
    /**
     * 取到的节点，按流顺序。第一个与最后一个可能是截断过的文本节点。
     */
    std::vector<NodeSpec> nodes;

    /**
     * 实际取用的流区间。可能比入参宽 —— 端点落在容器内部时向外扩到了整块。
     */
    FlowPos lo = 0;

    /**
     * 实际取用区间的终点（不含）。
     */
    FlowPos hi = 0;

    /**
     * 这一段的纯文本投影：段落标记折成换行，表格格之间是制表符。
     * 给系统剪贴板的 text/plain 用，也给"粘贴纯文本"这条退路用。
     */
    std::string text;

    /**
     * 取到了没有。
     */
    bool ok = false;

    /**
     * 失败原因。
     */
    std::string error;
};

/**
 * 取流区间 [lo, hi) 里的内容。
 * @param doc 修订
 * @param vis 这一对位置按哪种可见性算（与投影同一口径）
 * @param lo 区间起点
 * @param hi 区间终点（不含）
 * @return 取到的内容；空区间或越界时失败并带原因
 */
ClipCapture captureRange(const Doc& doc, FlowVisibility vis, FlowPos lo, FlowPos hi);

/**
 * 写片段的结果。
 */
struct ClipWriteResult {
    /**
     * 写成功了没有。
     */
    bool ok = false;

    /**
     * JSON 文本（无空白）。
     */
    std::string text;

    /**
     * HTML 文本：给系统剪贴板的 text/html。
     *
     * 它不是段内往返的通道（那是上面的 JSON），只为"粘到别的应用里还带着格式"而存在 ——
     *   只写纯文本的话，粘进 Word 或浏览器就是一段裸字。
     */
    std::string html;

    /**
     * 失败原因（某个字符串不是合法 UTF-8、或某个节点种类装不进 NodeSpec）。
     */
    std::string error;
};

/**
 * 把片段写成 JSON 文本。
 *
 * 格式自带字符串表与字体表，与文档落盘同一套记录级编码（record_json）：换一个进程、
 * 换一整套字体装载顺序，读回来仍然是同一段内容。没有字体表的话，"第 2 号字体"在另一个
 * 实例里就是另一张脸 —— 而两边看起来都"成功了"。
 * @param nodes 片段
 * @param opt 字体身份（与文档落盘同一份回调）
 * @return JSON 文本
 */
ClipWriteResult writeFragment(const std::vector<NodeSpec>& nodes, const SerializeOptions& opt = {});

/**
 * 读片段的结果。
 */
struct ClipReadResult {
    /**
     * 读成功了没有。
     */
    bool ok = false;

    /**
     * 读出来的片段。
     */
    std::vector<NodeSpec> nodes;

    /**
     * 读不下去的那一处。
     */
    std::string error;
};

/**
 * 从 JSON 文本读片段。读到坏数据时 nodes 为空 —— 不交出一段半截的内容。
 * @param text JSON 文本
 * @param opt 字体身份换成本机下标
 * @return 读出来的片段
 */
ClipReadResult readFragment(const std::string& text, const DeserializeOptions& opt = {});

}  // namespace heditor::doc
