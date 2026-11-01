# 项目长期记忆（HEditor）

**约束**：git 写操作可用，但 `git stash` 绝对禁止（沙箱已拦，勿等价模拟）；不动 `.git`；
`memory/` 只追加；开发期不留向后兼容（判据与文档同步改）。
**索引**：`TRAPS.md` · `ARCH-NOTES.md` · `ENV.md`；语义权威见 `docs/`；
数据流与特例面的现状见 `docs/架构复核-数据流与特例面-2026-10-27.md`（取代 10-19 那份的数据流部分）；
位置与坐标的契约见 `docs/位置与坐标-契约.md`（flow 是文档坐标、affinity 是本地视图态）；
页号与页内磅的折算只有 `engine/page_geometry` 的 `pageRefAt` 一处实现（命中、图片、表格共用）。

## 节奏与闸

- 写代码 → 只跑针对的判据 → 注释与格式化 → 收尾全量一次。
  **全量不是保险**：只覆盖已有判据；没判据的改动先补一条。
- **native 只写计算类判据**（模型 / 排版 / 编译 / 序列化）。用户操作与画布呈现 —— 键鼠事件、
  clientX 到磅的换算、滚动与视口、脏区重贴、DPR 与缩放下的落点、IME —— 只认浏览器侧：
  native 的密度恒 1.5，碰不到这些取值。**引用 native 绿不得用于反驳交互类问题**
  （判据见 AGENTS「判据的分工」）。
- 闸：`format.ps1 -Check` 全合规；`cd web && npm run check` 全 0。构建 wasm 与跑判据不并发；
  跑判据期间不动 `web/`；改 wasm 或 `web/src/engine/api.ts` 后必须 `npm run build:worker`
  （映射表在 Worker 壳里；漏了的表现是「命令生效、读回的字段却是旧的」）。
- **判据红了先排除构建**：中文 VS 的 `/showIncludes` 前缀是「注意: 包含文件:」，CMake 只认
  英文 → ninja 头依赖恒为 0（同一份代码三次跑出 28/7/2 项失败）。已在 `CMakeLists.txt` 用
  `CMAKE_DEPENDS_USE_COMPILER OFF` 让 CMake 自己扫 `#include`；核对：`ninja -t deps <obj>`
  应 `#deps > 0`。
- 探针：`p.read` 才拼 H/D 前言；`showCaret` 是静默写。读页像素要 `H.flush()` + 两帧 rAF，
  页画布是 OffscreenCanvas（`drawImage` 出来再读）。
- 判据按**功能域**建 spec：一域一份，域内 `describe` 分节；新功能与修缺陷都加进所属域，
  不建按批次命名的文件（`feature` / `fixes` 已拆）。域够大就单开（`image` / `table` /
  `view` / `clipboard` / `format`），`edit-*` 七片只是"一份太大"的切分。
- 分工有机械闸：`scripts/check_native_tests.mjs`（在 `npm run check` 里）扫 `tests/`，
  命中读帧像素/光栅入口/事件模拟当场红；豁免表已清空。native 要验"画了没有"就改问数据层：
  `auditPageJson` 的 `diff:0`（缓存页 == 当前状态从零光栅）、`digestOf`、
  `PlacedRow.cont_top/cont_bottom`。浏览器侧读像素读**页画布**，用测试侧的 `PIX()` / `PIXH()`
  （`readings.ts`：等两帧 → 逐页 drawImage → 按页号拼窗口视图）；引擎那条 frame 导出已删，
  再向引擎要一份拼好的画面就是循环论证。`selfCheck().screenVsEngineDiffPx === 0` 是
  "画布 == 引擎当前输出"的显式证明（它收尾时先 blitPages，等两帧不等于已贴）。

## 不变量

- web（wasm）主线，native 只当单测宿主；判据必须含反向一半；改帧的入口必须是命令。数据流：
  修订 → `blocks_` → `layout_` → 页位图 → 画布；光标真源 `Range selection_`，写入口 `setCaretRel`。
- 块流只有一份；脏区必须带右端；后缀复用只重排 `[from, from+count)`；`blocks_` 不是块流真源。
- 样例文档归宿主（`web/app/samples`，全用公开方法搭），判据跑同一段代码（`window.__samples`,
  可用 `settled()` 等它落地）；结构固定的夹具是 `assets/samples/fixtures/*.json` + `open()`。
  C++ 侧既没有"载入场景"入口也不放样例正文（wasm 只链 core）；`tests/fixtures/doc_fixtures.h`
  只管"块流 + 字段 → 修订"，只进测试二进制。
- 页指纹混行盒指纹与 `controlPaintDigest`；`rasterSignature` 管档位/底色/缩放/资源代际。
  行指纹必须含"画的时候才用到"的行盒字段（`clip_text`、`advance_pt`、`lead_top_pt`），
  漏一项就是「改完行距命令成功、画面不动」（TRAPS 232，同族 195）。覆盖层的**配色**
  （光标/选区/图片手柄）也要进 `OverlayScene.style` 并混进 `overlayRoot`：颜色变了而
  矩形没变时差集为空 ⇒ 脏区为空 ⇒ 画布停在旧色上（读引擎帧看不见，帧是现场拼的）。
- 单位：`caret().rect` 是设备像素，`selection().rects` 与控件矩形是磅（读像素 / 点控件先乘
  `ZOOM` = zoom×4/3×dpr，`D.stats().zoom` 只是倍数不是密度）；行距基准是单倍行高，空段也要有行盒。
- 行距倍数是 1/240 行的整数（`ParaFormat::line_240`，OOXML `w:line` 同口径，240 = 单倍）；
  文档 JSON 的 `"lf"` 写整数，公开面仍是小数，折算只在 `web/src/editor.ts` 与 `format_map.cpp`。
- 行距三态（auto/exact/atLeast）在 `BlockSpec.line_spacing`，行高统一走 `lineHeightFor`；
  `exact` 比墨迹矮时 `LineBox.clip_text` 为真，绘制侧按行进出裁剪栈 —— 裁剪一律用
  `Bitmap::clipMark/restoreToMark`（按深度退回），布尔配对少退一次会让整块画布一直被裁。
- 多出的空白怎么分，两档不同（`lineLeadTopFor`）：auto 上下对半 —— 字落在行槽中间（Word 在
  文档网格下、CSS 的 line-height 同一口径）；exact/atLeast 贴盒顶、空白全在下方。所以行盒有
  两个纵向范围：`block_lo/hi` 是字面盒（字形、脏区、图片锚点），行槽是 `slotLoPt()..+slotSpanPt()`
  （光标与反白）；段距靠光标矩形行顶差量。改这块要同步 `engine_layout` 的增量平移（按 lead 重算基线）。
- 零宽选区只在"本行段落标记真被选中"时补窄条；软换行处起选（上一行行末 / 下一行行首）不补，
  否则上一行末尾凭空多一个小方块。
- 块轴两套坐标：分页是页内 y（放不下就翻页、块轴回页顶），连页是整篇累加的绝对 y（页号与页内
  y 由位置现算）。按行推进块轴的写法（后缀平移）必须分两套，否则第二页起的后缀被拽回条带顶。
- 删除后的落点：整表 / 整块删取被删节点的起点，不取选区起点（起点在被删范围内部，删完会被
  后面的内容顶上来，光标就落在段中间）。
- 复制 / 删除同一把尺子：完整包住的控件整块走，只包住一部分的文本控件只取选区那几段文字
  （控件壳剔除、括号位跳过，见 `eraseAcrossControls`）。
- 控件区间只查 `control_spans.h`；"文字位置 + 侧别 = 流位置"有唯一实现。
- 表格命令的主语是"光标所在那一格"，拒绝条件全在引擎；改格记录一律整份 `CellSpec`；新格必须带
  `ParagraphMark`；文档不能以表格结尾（末尾补空段）。
- 块↔格只有一份记录：`CellIndex` 从 `LayoutTable::cells` 的块区间反推（`BlockSpec` 不带
  `cell_path`，`StructureIndex` 只是它的视图）。要问"这一段在哪一格"就查 `cellIndex()`。
- 整格选区盖满某张表的**全部格位** = 选的是这张表（拖选整表即此形态）⇒ 删整表删节点；只盖
  一部分才逐格清空（逐格比块区间，空格流长度为 0）。表是文档唯一内容时不动结构。
- 值是投影的控件（选择类 / 下拉 / 日期）：空值投影成提示、光标屏障生效（否则连插两个会嵌套）；
  下拉与日期贴它退格**先清值**再删块。
- 空控件提示是排版槽不是流位置（`InlineObject::hint` → 一枚 `control_hint` 簇，宽
  `hintAdvancePt`、上限容器宽）：数槽 = 数位置处都跳过它（`bracketCountAt`、`offsetAtSide`、
  `hitTestInLine`）；不进流，判空仍按 `hi-lo==2`，没有码点时 `controlRects` 用提示槽。
- 图片：字节不进文档；改尺寸只更新预览框、松手才 `resizeImage`；浮动图拖动用
  `previewImageMove`：四周型 / 上下型把位移叠进 `floatsForLayout()` 的副本**真重排**，
  文字当场绕开；衬于下方 / 上方不占版面，仍只挪绘制（`ImagePreview::placed` 区分两者，
  已排进版面的位移 `imagePreviewPos` 不再叠第二次）；松手才 `moveImage`，不画插入点
  （`hit.drag` 为 3）；行内图在流里，按 2 走落点提示。进格的图按格宽限宽。
- 「点 → 格」只有一处实现（`PlacedTable::cellAtPt`）：命中、悬停栅格、格线拖动都读它。
  容差是两个值不是一值：横向 0.5 抓边框、纵向 0.01 保表外那一点。网格列按占位推
  （`gridColStarts`），不按本行累加 —— 跨行合并后下面几行的列会整体左移。
- 续排锚点必须带排除带（`ReflowState::bands`）：从中间续排看不到前面段落的浮动图，
  没有这份快照，行宽与整篇排版不同。拼接那条路仍不带有图文档（带是绝对位置）。
- 浮动图摘要与绘制、命中、选中框一律走 `imagePreviewPos`：各写一份的话拖动中框与图错开。
- 拖动预览只标图那一页（`markPageDirty`），别用 `markPagesChangedFrom`：后者从该页标到
  末尾，视口每页都重光栅、每帧回传十几兆。输入层必须只留最新坐标（上一个预览回来再发
  下一个）—— 事件比一帧密，逐个发就在 Worker 前排队，症状是图落后指针几秒，不是单帧慢。
- `afterEdit` 之后只在**光标真的挪了**时才滚视口（`caretPara/Offset/Page` 有一项变）。
  否则搬图、改格式、提交表单都会把视口拽回旧光标处 —— 那是"松手页面自己跳了"。
- 一行可多片段（四周型图在中间）：`LineBox::spans` 只在段数 > 1 时填，簇的 `inline_pt`
  在空隙处直接跳过；绘制、命中、光标全按簇走，只有选区要按 spans 切。行高与基线取各段
  最大值，`advance_pt` 也是。一段都放不下时下推到框底（与上下型同一条规则）。
- `.heditor-ime` 必须 `pointer-events:none`。右键菜单归宿主：库只拦浏览器菜单 +
  `placeAt({tap:false})` + 回 `onContextMenu(target)`（种类 -1/0/1/2/3）；UI 建在 `ui/layer.ts` 上。
- 属性面板：字段表归库（`describe*`），提交走 `apply*Form`（只发变化量）；翻 readonly / required
  走 `setControlProp`。新增 host JSON 读写进 `gen_payloads.py` 的 FILES 并在 `api.ts` 折返。
- 注释硬线 = `lint_comments.py` 违规 0（R1~R13，`web/app` 也在扫描集）。
- 浮动图框一律夹进版心（`clampFloatBoxToTextArea`）：排版、`imagePreviewPos`、写偏移三处共用；
  只夹预览会把出界值存进文档，下次拖动先空走。
- 表格右边框 / 底边框也是格线（`i ∈ [1,n]` / `[0,n-1]`）；`setTableGridCols` 同时钉表宽。
- 拖格线的规则全在模型层（`doc::shiftTableColumnBoundary` / `shiftTableRowHeight`）：相邻两列
  总宽不变、最右那条只加宽最后一列、列宽 12 磅 / 行高 8 磅下限。命令收"第几条边界 + 位移"
  （`setTableColBoundary` / `setTableRowBoundary`），宿主只报指针走了多少；指示线的位置问
  `tableColShift` / `tableRowShift`（同一个函数算出的实际位移，拖到下限时线停住）。
- 连页的条带边界按设计会切开一行：别想"把行挪到下一条带顶"来消掉 —— 那条规则让排版依赖
  页高，`edit_test` 的「分带与整带逐字节相同」会红，缝上还会行距变窄。脏页指纹要
  `dirty_hi + 1`（接缝那半行画在下一页）。
- 接缝两半用同一个位移拼，位移必须取整像素（`spill_dy = -pagePxHeight()`）。用
  `slab_pt * zoom` 会带小数（A4 下 1122.7，位图 1123 行），段落标记的横笔正好压在
  两行之间、被抗锯齿摊成两行浅灰 —— 看着比别的标记粗一档（`view` 的接缝用例钉住它）。
- 开发期没有热更（`server.hmr:false`），改完手动刷新。判据侧 `reuseExistingServer:true`：
  5173/8781 上残留的旧 dev server 会一直发旧转译（症状是"改了宿主的字段映射却不生效"），
  跑之前先确认端口干净。

## 公开面与类型约定（2026-10-31）

- `engine.h` 公开段 = 宿主面；判据/审计面（`blocks` / `layout` / `tableSpecs` / `cellIndex` /
  `audit*`）在同一段里，注释写明它不是宿主 API。改页度量只走 `setConfig`（`setPage` 已删）。
- 内部入口留在私有段：`barrierAtFlow` / `barrierSpanAt` / `confineCaret` / `applyDragAnchor` /
  `syncInlineObjects` / `repaintAfterEdit`。新加"只给自己另一个 .cpp 用"的函数也放私有段。
- `Text` 不隐式转 vector：读 UTF-8 用 `utf8()`，要可写副本用 `toVector()`，拼接用
  `Text::concat`（单段共享缓冲区）。`Node` 的哈希与段数是私有派生量，读
  `hashLo()` / `hashHi()` / `paras()` / `parasDisplay()`。
- 正文读口在引擎（`paragraphText` / `textAll`），宿主不得按块流自己拼 —— 段间 \n 与
  "段内不含换行"是一条契约。

## 2026-11-01 审查收尾后的新约定

- 坐标折算只有 `pageRefAt`（`page_geometry.h`）：命中、图片落点、表格定位全走它。
- 命中不再是七个出参：`HitResult hitTestPt(x, y, clamp)`，`ok/pos/owner/line_aff/cell_para`。
  判据侧要出参形态用 `tests/hit_probe.h` 的 `hitAt()`。
- 归属句柄一律 `NodeId`（`InlineObject::owner`、`LineCluster::owner_control`、
  `owner_index_` 的键）：编译层原来 `static_cast<int>` 截断，水位过 2^31 会串字段。
- 拒绝编辑：`EditCheck{allowed, code, reason}`，`code` 是 `doc::BlockReason`（与
  `codes::kBlockReasons` 由 static_assert 钉住）。命令层 104 个拒绝点**必须**带原因，
  `noteBlocked()` 不接受无参调用；引擎留 `lastRejection()`（类型+原话+位置+控件+序号）。
- 被拒**不抛异常**：公开面返回 false + 发 `rejected` 事件（`EditRejected` 类是试过又撤掉的
  —— `insert.spec` 的「不抛错」与 `props.spec` 的「只读返回 false」是写在判据里的契约）。
  `@throws` 只写系统失败；`check_docs.mjs` 对 `web/src/types.ts` 的 `Promise<boolean>` 强制它。
- wasm 审计面只有一条 `auditCall(name, arg)`；`engine.h` 里它自成一个 public 段。

## 2026-11-01 读方法异步化（S2）

- 公开面 9 个读方法是 Promise：text / paragraph / paragraphs / counts / fonts / caret /
  selection / geometry。实现走 `link.fresh(name)`（一次 ask 往返，postMessage 保序 ⇒ 排在
  之前的写之后）。`link.read` 仍读镜像，只给内部同步通道（diag、事件推送）。
- `geometry()` 走新读命令 `viewGeometry`（`geom()` 少 totalPages，这条一并带回）；
  Worker 侧 `toHostView(g, stats)` 是"引擎形状 → 宿主视图"的唯一映射，镜像与往返共用。
- `describeTable` / `describeControl` / `describePageSetup` 保持同步：纯数据、不读引擎，
  改成 Promise 只会逼三个同步 UI 工厂一起变 async。
- 判据前言（`web/tests/support/readings.ts`）不碰公开面：CARET / VIEWPORT / ZOOM / CSSPT /
  FRAME / PIX 全部走 `D.editStats()` / `D.pagePx()` / `D.env().dpr`。判据里 `CARET()` 91 处、
  `ZOOM()` 59 处，前言一旦异步就是"字段 undefined 而断言照过"。
- 判据里调公开面读方法的三种别名都要扫：`H.`、`window.__demo.`、`e./a./b.`。后缀是 `.` 或
  `[` 时必须写 `(await x.m())`；箭头函数体里带 await 的把箭头改 async（`until(() => ...)`）。
- 判据等"某个值变了"不够：`configure` 的尾巴是 `config.page = await syncPageSetup(...)`，
  引擎先变、影子后同步。等条件要同时看影子，否则紧接着按差集算的 configure 是空操作。

## 2026-11-01 主线程状态收敛（S10 / S8）

- 主线程的引擎状态只有一份：`web/src/host/snapshot.ts` 的 `HostSnapshot`，`onState` 整份替换；
  `snapshotOf` 逐字段 `need()`，缺一格就抛（不退回上一拍）。字段表与 `sendState` 由
  `scripts/idl_check.mjs` 第七项对账，封套 t/ts/label/changed 不算状态。
- 快照只装同步栈真的要读的：caretVertical / caretBlockReversed / geom / 光标矩形与窗口 /
  scrollReset / 选区与控件表（输入层点控件）/ textAll（变更事件的 text 是同步属性）/ fonts
  （fontIndexOf 同步）/ 诊断面那几本账。加字段前先问"谁在同步栈里读它"。
- 上一拍只留派生值，不留整份读数：`scrollFlow`（滚视口只看流位置）、`caretKey`（caret 事件
  看流位置+行别+页+相位）、`lastSelKey`。`finish` / `scrollCaretIntoView` / `noteCaret` 不收
  状态参数，读数只从快照取。
- 宿主本机状态收在 `dom.ts` 的 `DomState`（实例 `own`）：快照 = 引擎这一刻是什么，
  own = 我这一侧正在做什么。
- 改 `engine/api.ts` 之后必须 `npm run build:worker`：单跑 playwright 不跑 pretest，旧壳的
  症状是"状态消息缺字段 X"。

## 2026-11-01 判据的位置从哪来（N14）

- **判据的位置只能来自引擎**：`caret()` / 写命令返回的 `EditOutcome.caret` / `hitTestPt` 的
  `pos`，再配语义移动（`moveCaretBy` / `moveCaretToLineStart`…）。**不许测试自己把结构换算成
  位置**（`blockFlowStart(p) + k`）：那是第二份换算（唯一实现是 `doc::FlowIndex::flowAt`），
  且有控件时算错 —— 括号占流位置，判据取的 `cp_text.size()` 不含它们。
- **段号不是坐标**：`para` 是 `projection_.block_extents` 的下标，表格摊平后可能是格里的块，
  插一张表全变。产品面 `3fa4c88` 已删段偏移入口，**不加回来**。
- **括号是可停位置**：`moveCaretBy` 按流位置走，会停在括号上（`caret.cpp:978` 故意如此）。
  判据跨控件就多走一步；不为测试方便改产品语义。
- 判据读口准入：断结构读文档模型 / `paragraphs()` / `textAll()`；断可见读 `tableGrid` / 页面
  像素；**不读 `projection_.*`** —— 换个正确的排版实现它就红，而文档根本没变。
- 方案：写命令 `bool` → `EditOutcome{ok, caret, lo, hi}`；删 `blockFlowStart` / `tableSpecs`；
  fuzz 改随机动作（Type/Backspace/Enter/方向键/Home/End/Undo）。详见
  `docs/代码审查-坏味道与结构债-2026-11-01.md` 的 N14。
- 评审不许用改动成本做驳回理由（用户级记忆同条）：代价可以陈述，不参与选型。
