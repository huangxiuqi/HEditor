# 项目长期记忆（HEditor）

**铁律**：git 写可用，`git stash` 禁止；不动 `.git`；`memory/` 只追加；开发期不留向后兼容。
**索引**：`docs/`（语义权威，入口 `docs/README.md`）· `AGENTS.md`（硬规则）。

## 节奏与闸

- 写码 → 针对判据 → 注释与格式化 → 收尾全量一次。没判据的改动先补一条。
- 闸：`format.ps1 -Check`、`cd web && npm run check` 全 0（含分层与 native 扫描）。
  改 wasm 或 `engine/api.ts` 后 `npm run build:worker`；构建与判据不并发。判据红了先排构建。
- 页面侧读数在 `web/tests/page/`（真 TS），改完 `npm run build:testapi`（`pretest` 已带）。
  门面把 H / D / CARET / LOAD / at / SC 挂成**页面全局**，函数体直接写这些名字；
  引用 Node 侧变量或拼错名字由 `typecheck:tests` 当场报。
- 功能只要需要用户在界面上操作，必须同步补示例页入口（`web/app/main.ts` 动作表 + `web/app/icons/`）与 `smoke.spec` 工具栏判据；只到公开 API 算没做完（2026-12-18 用户要求）。
- 功能尽量做成工具条按钮 / 面板直接可测，别只挂 API 或组合键；用户要能在工具栏直接点开验证（2026-12-19 重申）。
- 示例页宽组（字体 / 段落）用 `Group.rows: Item[][]` 拆两排；行高预算 56（54 大按钮 = 27+2+27 两排小按钮），不增高功能区。
- 页面代码只走 `probe.run(fn, arg)`（`read`/`ev` 已删）：值当参数传，不拼进源码；
  片段里的 `\\n` 搬成真代码要解一层。没有 `debug=1` 的页面没有门面，只能用
  `window.__demo` 与 `Q`/`QA`（`H`/`EL` 在那里未定义）。
- **git 提交信息只描述功能**（2026-12-18 用户要求）：不带 `S1-xx` 等阶段编号与阶段字样，
  直接写功能与要点。

## 判据

- native 只写计算类；键鼠、坐标、视口、DPR、IME、`audit*` 只认浏览器侧（native 绿不反驳）。
- 读像素读页画布（`PIX()` / `PIXH()`）；`screenVsEngineDiffPx === 0`。
- 位置只能来自引擎（`caret()` / `EditOutcome.caret` / `hitTestPt` 的 `pos`）加语义移动，
  测试不自己换算（段号是投影下标，插表全变）。
- 断结构读文档模型 / `paragraphs()`，断可见读 `tableGrid` / 页像素；不读 `blocks_` /
  `block_entries_` / `structure_` 这类投影派生态。

## 不变量（细则见 docs）

- 数据流：修订 → `blocks_` → `layout_` → 页位图 → 画布；光标真源 `selection_`，写入口
  `setCaretRel`；改帧必须是命令；块流只一份，脏区带右端；页指纹须含 `clip_text` /
  `advance_pt` / `lead_top_pt`。
- 行内簇读走 `bracketOf`/`atomOf`/`hintOf`/`slotOf`/`ownerOf`，构造点只有 `lineClusterOf`。
- `caret().rect` 是设备像素；`selection().rects` 与控件矩形是磅（乘 `ZOOM`）。空段也有行盒。
- 块轴两套坐标（分页 = 页内 y，连页 = 累加 y）不能混；`FlowCursor` 只有一份（正文与格内
  共用），各持副本会在跨页处错开。
- 正文可排范围**按页给**（`BodyAreas` 首页/奇偶三档）：翻页后落到新那一页的上沿。范围变了
  只能整篇重排（`markBodyDirtyIfBandsChanged`）；改页眉不走 `relayout` 的那两条路要自己补。
- 删除：落点取被删节点起点（复制同一把尺子 `eraseFlowSteps`）；区间先夹进块流范围（文档
  首尾的容器位不是内容）。**段落标记位置 = 本块 `blockEnd`**，不是"下一块起点减一"；
  格内最后一段的标记不许删，`DeleteRange` 快路与 `RemoveParaMark` 慢路都要挡。
- 控件：区间只查 `control_spans.h`；提示是排版槽不是流位置；边界每侧**恒占一个流位**，
  边界文本进哈希与绘制摘要。选择类内容可停不可写（`stoppableAtFlow` vs `insertableAtFlow`）。
- 控件查询（`controlViews` / `controls` / 区间 / 归属 / 可停性 / `confineCaret`）一律读
  `Impl::activeContent()`，**下标空间是当前那条流**；写死 `body_` 的后果是页眉里点字段
  切到正文同号控件。`doc::canEditAt` 的控件链必须从 `storyRoot` 往下走（从文档根走
  在片段里一个区间都取不到）。
- 页眉页脚区里没有正文落点：`hitTestPt` 按 `bandsOn` 挡住（`has_header/footer` 才挡，
  拖选那一路不挡）。表单模式进片段只认"落在控件内容里"，不新建、不因只读或选择类拒绝。
- 表格：右边与底边也是格线；改格整份 `CellSpec`；文档不能以表结尾；块↔格只有 `CellIndex`；
  列号只有 `LayoutCell::col`，格线是**邻接关系**（`colLineAt`/`rowLineAt` 唯一判据）；
  表边上下键按横坐标选格（`stepIntoTable`/`stepOutOfTable`）；纵向合并格的内容属于整个
  跨度（内容高由最后一行兜住），一页装得下就整块挪页。
- 选区粒度是选区的投影：任何改两端的入口（含撤销恢复）都要 `syncCellSelection`。
- 复制：格是单位，表与行只是过道（`pickRoot`）；嵌套表按格宽排。图片字节不进文档，
  浮动图走 `previewImageMove`，`cellAtPt` 是"点 → 格"的唯一实现。
- 片段：`rebuildOne` 先比片段根整树哈希（`Node::hashLo/hashHi` 含孩子聚合），没变连 `project`
  都不跑；改片段的三处入口统一走 `syncFragmentsAfterChange`；片段坐标对外加 `dy_pt` 与
  `story_page_`（光标、选区、控件矩形三处收口）。

## 分层

- 契约头在 `core/<层>/api/`（层根是内部头）；跨层只 include `api/`，宿主只用
  `engine`/`utils` 的 api（闸 `check_layers.mjs`）；公开面只经 `engine/api/engine.h`。
