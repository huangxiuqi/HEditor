/**
 * 超链接与书签的只读扫描：把字符标记上的链接拼成区间、把书签节点按文档顺序列出。
 *
 * 链接是字符标记（CharFormat::link），一段链接可以由多个被格式切开的文本节点组成；
 *   这里把同一段落里连续、目标相同的相邻文本节点合成一个区间，端点与文本都来自修订。
 */
#pragma once

#include <string>
#include <vector>

#include "core/doc/api/document.h"
#include "core/doc/api/flow.h"

namespace heditor {

/**
 * 一段完整链接：流区间、目标与文字。
 */
struct LinkExtent {
    /**
     * 区间起点（流位置，含）。
     */
    FlowPos from = 0;

    /**
     * 区间终点（流位置，不含）。
     */
    FlowPos to = 0;

    /**
     * 链接目标。
     */
    std::string target;

    /**
     * 区间内的文字（UTF-8）。
     */
    std::string text;
};

/**
 * 按当前流的流索引收集全部链接区间，按起点升序。
 * @param doc 修订
 * @param idx 某条流的流索引（只收它索引到的文本节点）
 * @return 合并后的链接区间
 */
std::vector<LinkExtent> collectLinkExtents(const doc::Doc& doc, const doc::FlowIndex& idx);

/**
 * 找包含流位置 flow 的链接区间：先按半开区间 [from, to)，没有时认终点等于 flow 的那一段
 *   （光标停在链接末尾也算在链接里）。
 * @param extents collectLinkExtents 的结果
 * @param flow 流位置
 * @return 区间指针；不在任何链接里时为 nullptr
 */
const LinkExtent* linkExtentAt(const std::vector<LinkExtent>& extents, FlowPos flow);

/**
 * 文档里的一个书签节点。
 */
struct BookmarkHit {
    /**
     * 书签节点号。
     */
    NodeId id = kInvalidNodeId;

    /**
     * 书签名字。
     */
    std::string name;
};

/**
 * 按文档顺序收集全部书签节点（含页眉页脚；调用方按流索引过滤是否在目标流里）。
 * @param doc 修订
 * @return 书签列表
 */
std::vector<BookmarkHit> collectBookmarks(const doc::Doc& doc);

/**
 * 按名字查找书签。
 * @param hits collectBookmarks 的结果
 * @param name 书签名字
 * @return 命中的书签；没有时返回 nullptr
 */
const BookmarkHit* findBookmark(const std::vector<BookmarkHit>& hits, const std::string& name);

}  // namespace heditor
