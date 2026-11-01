/**
 * document 的内部补充。
 *
 * 公开部分在 api/document.h。这里只放本层用的声明，上层不许 include 本头。
 */
#pragma once

#include "core/doc/api/document.h"

namespace heditor::doc {

/**
 * 从只读孩子表构造节点；未改动的块可以共享。
 * @param id 节点号
 * @param kind 种类
 * @param payload 载荷
 * @param children 只读孩子表
 * @param hidden 作者设定的默认可见性
 * @returns 节点
 */
Ref makeNodeFromChildren(NodeId id, NodeKind kind, Payload payload, Children children,
                         bool hidden = false);

/**
 * 删掉第 para 段从第 cp 个码点起的 count 个码点。
 *
 * 只在本段内删：够不到就删到段末为止，不跨过段落标记。跨段删除是"删一段"的另一种语义，
 * 由调用方拆成"删本段余下"加"删下一段整段"，不该由这里替它猜。
 * @param doc 修订
 * @param para 段号
 * @param cp 起始码点位置
 * @param count 删几个码点
 * @return 结果（失败时带原因，修订不动）
 */
EditResult eraseText(const Doc& doc, int para, int cp, int count);

/**
 * 在第 para 段的第 cp 个码点之前插入文本。
 *
 * cp 的取址空间是这一段自己的码点序列（含控件内部的文字），[0, 段长] 都合法。插入的文本
 * 继承插入点的字符属性（打在加粗的 run 里就该是加粗的），所以并进那个 run、不新起一个。
 * 位置在控件内部时，改的是控件那一层的孩子表，容器之外的孩子一个都不复制。
 * @param doc 修订
 * @param para 段号
 * @param cp 段内码点位置
 * @param text 要插入的文本
 * @return 结果（失败时带原因，修订不动）
 */
EditResult insertText(const Doc& doc, int para, int cp, const std::u32string& text);

/**
 * 在第 para 段的第 cp 个码点处断开，插入一个段落标记。
 *
 * cp 取 0 或段长都合法，结果是多出一个空段。新段落标记默认没有内联覆盖与样式引用。
 * 位置在控件内部时那枚标记也落在控件里 —— 控件因此跨段（投影里它的起止在不同块）。
 * @param doc 修订
 * @param para 段号
 * @param cp 断开处的段内码点位置
 * @return 结果（失败时带原因，修订不动）
 */
EditResult splitPara(const Doc& doc, int para, int cp);

/**
 * 建一个节点：哈希与段落数由孩子算出来，调用方给的是内容与身份，不是派生量。
 *
 * 派生量不从外面填，是不给"第二个可写真相"留口子：节点若能带着别人算好的哈希建出来，
 * 就多了一处能对不上的地方。反序列化与"从模型导出修订"用它。
 * @param id 节点号
 * @param kind 节点种类
 * @param payload 这一支种类自己的记录
 * @param children 孩子（共享引用）
 * @param hidden 作者设定的默认可见性
 * @return 新节点（哈希与段落数已由孩子算好）
 */
Ref makeNode(NodeId id, NodeKind kind, Payload payload, std::vector<Ref> children,
             bool hidden = false);

/**
 * 把第 para 段与下一段合并：删掉它们之间的段落标记。
 *
 * 两段各自的 run 保持原样（不合并同属性的相邻 run），文本拼接的结果与逐段读出再相加相同。
 * @param doc 修订
 * @param para 要并入下一段的段号
 * @return 结果（失败时带原因，修订不动）
 */
EditResult mergePara(const Doc& doc, int para);

/**
 * 正文那一节的子序列（本切片不分节）。没有正文时返回 nullptr。
 * @param doc 修订
 * @return 正文那一节的孩子表；没有正文时为 nullptr
 */
const Children* bodyOf(const Doc& doc);

/**
 * 段落数（等于流里段落标记的个数，含控件内部的标记）。
 *
 * 直接读根的 paras。现数一遍的写法在 locate 的循环里就是 O(段数 × 每段节点数)——
 * "定位一段"与整篇规模挂钩，而它每敲一个字都要跑一次。
 * @param doc 修订
 * @return 段落数（含控件内部的标记）
 */
int paraCount(const Doc& doc);

/**
 * 每段的文本。只拼 run 的码点，不还原字符属性与段落格式；控件里的文字按流顺序并入。
 * @param doc 修订
 * @return 每段的文本（只拼 run 的码点）
 */
std::vector<std::u32string> paraTexts(const Doc& doc);

/**
 * 设置一个节点的隐藏标记（作者意图，只在呈现态生效）。节点不存在时返回失败。
 * @param doc 修订
 * @param id 节点号
 * @param hidden true = 隐藏
 * @return 结果（节点不存在时失败）
 */
EditResult setHidden(const Doc& doc, NodeId id, bool hidden);

/**
 * 在第 para 段的第 cp 个码点之前插入一个内容控件，内容是一段文本。
 *
 * 括号由投影按边界产生，不占文本位置（见 compile.cpp 里控件那一段的次序说明）。
 * label 为空时控件里没有内容，投影出来是一对相邻的边界。created 非空时写回新控件的节点号 ——
 * 紧接着要设隐藏或回填值的调用方不该再去树里按形状把它找一遍。
 * @param doc 修订
 * @param para 段号
 * @param cp 插入处的段内码点位置
 * @param spec 控件记录
 * @param label 控件里的内容
 * @param created 写回新控件的节点号（可为 nullptr）
 * @return 结果（失败时带原因，修订不动）
 */
EditResult insertControl(const Doc& doc, int para, int cp, const ControlSpec& spec,
                         const std::u32string& label, NodeId* created = nullptr);

}  // namespace heditor::doc
