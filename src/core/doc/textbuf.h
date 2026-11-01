/**
 * 文档编辑原语：按码点下标插入与删除。
 *
 * 只在本层用 —— 上层要改内容走命令（Step / Session），不直接改码点数组。
 * 簇吸附那组换算在 api/cluster.h，那是跨层契约。
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace heditor {
namespace textbuf {

/**
 * 在 offset 处插入。offset 会被夹到 [0, buf.size()]。
 */
void insertAt(std::vector<uint32_t>& buf, size_t offset, const uint32_t* cps, size_t n);
void insertAt(std::vector<uint32_t>& buf, size_t offset, const std::vector<uint32_t>& cps);

/**
 * 删除 [begin, end)。区间会被夹到合法范围；begin >= end 时什么都不做。
 * 返回实际删掉的码点数。
 */
size_t eraseRange(std::vector<uint32_t>& buf, size_t begin, size_t end);

}  // namespace textbuf
}  // namespace heditor
