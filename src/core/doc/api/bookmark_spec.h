/**
 * 书签：文档里的命名锚点（见 docs/文档模型设计.md）。
 *
 * 书签是零宽的原子节点：它占一个流位置、不占版面、不参与断行，只用来让链接与宿主
 * 定位到一个稳定位置。名字是唯一标识，同一份文档里不允许重名。
 */
#pragma once

#include <string>

namespace heditor {

/**
 * 书签记录。
 */
struct BookmarkSpec {
    /**
     * 书签名字（非空，文档内唯一）。
     */
    std::string name;

    bool operator==(const BookmarkSpec& o) const = default;
};

}  // namespace heditor
