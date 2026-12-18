/**
 * 节点种类与种类判定：不属于树结构，只描述结构语义。
 *
 * 这些判定只描述结构语义，被修订投影与编辑命令共用。
 */
#pragma once

#include <cstdint>
#include <string>

namespace heditor {

/**
 * 节点种类：只回答"结构上怎么处理"这一个问题。
 */
enum class NodeKind : uint8_t {
    /**
     * 容器：持有子节点序列，在流里表现为「起始边界 … 内容 … 结束边界」
     */
    Document = 0,
    Section,
    Table,
    TableRow,
    TableCell,
    ContentControl,
    Quote,
    CodeBlock,
    ListItem,
    /**
     * 页眉页脚内容片段根。
     */
    HeaderFooter,
    /**
     * 原子：不可再分，在流里是一个带宽度、参与断行的叶子
     */
    Image,
    Formula,
    Break,
    PageBreak,
    Tab,
    Field,
    Bookmark,
    /**
     * 文本：一段共享同一套标记的连续文本。
     */
    TextRun,
    /**
     * 段落标记。
     */
    ParagraphMark,
};

/**
 * 是否持有子节点。
 * @param kind 节点种类
 * @returns true = 持有子节点
 */
bool isContainer(NodeKind kind);

/**
 * 是否为文本节点。
 * @param kind 节点种类
 * @returns true = 文本节点
 */
bool isText(NodeKind kind);

/**
 * 是否为段落标记。
 * @param kind 节点种类
 * @returns true = 段落标记
 */
bool isParagraphMark(NodeKind kind);

/**
 * 是否为原子。
 * @param kind 节点种类
 * @returns true = 原子
 */
bool isAtom(NodeKind kind);

/**
 * 是否参与正文流。页眉页脚内容片段挂在节下，但它们有自己的编译与排版路径：
 * 不产生正文块、不占正文流位置、不进段落计数。三个派生量读同一份判定，
 * 分开写就会出现"块流少一段、流位置多一位"这类只在增量排版时才暴露的错位。
 * @param kind 节点种类
 * @returns true = 属于正文流
 */
bool inBodyFlow(NodeKind kind);

/**
 * 种类名。
 * @param kind 节点种类
 * @returns 名字
 */
const char* nodeKindName(NodeKind kind);

}  // namespace heditor
