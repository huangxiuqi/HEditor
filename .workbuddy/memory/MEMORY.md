# 项目长期记忆（HEditor）

**铁律**：git 写可用，`git stash` 禁止；不动 `.git`；`memory/` 只追加；开发期不留向后兼容。
**索引**：`docs/`（语义权威，入口 `docs/README.md`）· `AGENTS.md`（硬规则）。

## 节奏与闸

- 写码 → 针对判据 → 注释与格式化 → 收尾全量一次。没判据的改动先补一条。
- 闸：`format.ps1 -Check`、`cd web && npm run check` 全 0（含分层与 native 扫描）。
  改 wasm 或 `engine/api.ts` 后 `npm run build:worker`；构建与判据不并发。
- 判据红了先排构建（中文 VS `/showIncludes`）。

## 判据

- native 只写计算类；键鼠、坐标、视口、DPR、IME 只认浏览器侧（native 绿不反驳交互问题）。
  `audit*` 也是浏览器专用。
- 读像素读页画布（`PIX()` / `PIXH()`）；`screenVsEngineDiffPx === 0`。
- 位置只能来自引擎（`caret()` / `EditOutcome.caret` / `hitTestPt` 的 `pos`）加语义移动，
  测试不自己换算（段号是投影下标，插表全变）。
- 断结构读文档模型 / `paragraphs()`，断可见读 `tableGrid` / 页像素；不读 `blocks_` /
  `block_entries_` / `structure_` 这类投影派生态。

## 不变量（细则见 docs）

- 数据流：修订 → `blocks_` → `layout_` → 页位图 → 画布；光标真源 `selection_`，写入口
  `setCaretRel`；改帧必须是命令；块流只有一份，脏区带右端。
- 行内簇 `LineClusterKind`：读走 `bracketOf`/`atomOf`/`hintOf`/`slotOf`/`ownerOf`，
  构造点只有 `lineClusterOf`。
- 页指纹必须含行盒 `clip_text` / `advance_pt` / `lead_top_pt`（漏了 = 命令成功画面不动）。
- `caret().rect` 是设备像素；`selection().rects` 与控件矩形是磅（乘 `ZOOM`）。空段也有行盒。
- 行距 `line_240`（240 = 单倍），JSON `"lf"` 写整数；`exact` 矮于墨迹时 `clip_text` 为真，
  裁剪用 `clipMark/restoreToMark`。
- 块轴两套坐标（分页 = 页内 y，连页 = 累加 y）不能混；`FlowCursor` 只有一份（正文与格内
  共用），各持副本会在跨页处错开。
- 删除落点取被删节点起点，不取选区起点；复制与删除同一把尺子（`eraseFlowSteps`，
  不另开旁路）。
- 删除区间先夹进块流范围：文档首尾的容器边界位不是内容，不夹掉会被安全阀整条拒绝。
- 段落标记位置 = 本块 `blockEnd`，不是"下一块起点减一"（中间夹表格结构位时落到格边界，
  覆盖少一格 → 整条删除被拒）。格内最后一段的标记不许删（格不能删空），`DeleteRange`
  快路与 `RemoveParaMark` 慢路都要挡。
- 控件区间只查 `control_spans.h`；空控件提示是排版槽不是流位置，数槽处都跳过。
- 控件边界每侧**恒占一个流位**（文本可多字符、可空，空串仍占位）；边界文本进载荷哈希与
  绘制摘要（等宽换字也要重画）。
- 表格：右边与底边也是格线；改格一律整份 `CellSpec`，新格带 `ParagraphMark`；文档不能以
  表格结尾；块↔格只有 `CellIndex`；整格选区盖满全部格位 = 选整张表。
- 列号只有 `LayoutCell::col`（`cell` 是行内下标，合并后不等）。格线是**邻接关系**，
  `colLineAt`/`rowLineAt` 是唯一判据（各写一版 → 一个画错、一个拖得动）。表边上下键两侧
  都走表（`stepOutOfTable`/`stepIntoTable`，按横坐标选格），不许退回行盒数组下标。
  纵向合并格的框按行带求和（`cellBoxOnPage`）。
- 纵向合并格的内容属于整个跨度：内容高由最后一行兜住（锚点行不撑开，`SpanNeed`）；
  一页装得下就整块挪页，别按行带硬切。
- 选区粒度是选区的投影：任何改两端的入口（含撤销/重做恢复）都要 `syncCellSelection`，
  只恢复流区间会退回文字粒度。
- 选择类内容可停不可写：`content_locked` 只挡编辑不挡定位 —— `stoppableAtFlow` 决定画不画
  光标，`insertableAtFlow` 才看它；夹取只在表单模式。
- 复制粒度：格是单位，表与行只是过道（`pickRoot`）；嵌套表按格宽排（`openTable`）。
- 图片：字节不进文档；浮动图用 `previewImageMove`；图框夹进版心；`cellAtPt` 是"点 → 格"
  的唯一实现。

## 分层与公开面

- 契约头在 `core/<层>/api/`（层根是内部头）；跨层只 include `api/`，宿主只用
  `engine`/`utils` 的 api（闸 `check_layers.mjs`）；公开面只经 `engine/api/engine.h`。
