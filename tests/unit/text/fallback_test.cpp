/**
 * 字体回退的判定：哪些码点必须跟随基字的字体。
 *
 * 这一条是整形算法的内部规则（组合标记、变体选择符不能与基字拆到两个字体里），所以它属于
 * text 层的单测；排版层的判据只该看切段结果，不该直接调这个判定。
 */
#include <cstdint>
#include <cstdio>

#include "core/text/detail.h"

#include "support/expect.h"

using namespace heditor;
using testutil::expectTrue;
using testutil::g_checks;
using testutil::g_failures;
using testutil::runCase;

namespace {

constexpr uint32_t kSup9Cp = 0x2079;
constexpr uint32_t kMongolFvs1 = 0x180B;
constexpr uint32_t kCombiningAcute = 0x0301;
constexpr uint32_t kZwj = 0x200D;

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== 字体回退的码点判定 ===\n");

    runCase("[1] 哪些码点要自己的字形", [&] {
        expectTrue(needsOwnGlyph(kSup9Cp), "U+2079 需要自己的字形");
        expectTrue(!needsOwnGlyph(kMongolFvs1), "蒙文 FVS U+180B 不需要独立字形（跟随基字）");
        expectTrue(!needsOwnGlyph(kCombiningAcute), "组合重音 U+0301 不需要独立字形（跟随基字）");
        expectTrue(!needsOwnGlyph(kZwj), "ZWJ U+200D 不需要独立字形（跟随基字）");
    });

    std::printf("\n结果：%d 项断言，%d 项失败\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
