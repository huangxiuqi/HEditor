# 项目长期记忆（HEditor）

**铁律**：git 写可用，`git stash` 禁止；不动 `.git`；`memory/` 只追加；开发期不留向后兼容。
**索引**：`docs/`（架构与语义权威，入口 `docs/README.md`）· `AGENTS.md`（硬规则）。
这里只留"不做就会错"的那一句。

## 节奏与闸

- 写代码 → 只跑针对的判据 → 注释与格式化 → 收尾全量一次。没判据的改动先补一条。
- 闸：`format.ps1 -Check`；`cd web && npm run check` 全 0（含分层与 native 判据扫描）。
  改 wasm 或 `engine/api.ts` 后 `npm run build:worker`；构建与跑判据不并发。
- 判据红了先排除构建：中文 VS 的 `/showIncludes` 让 ninja 头依赖恒为 0（见
  `docs/依赖与工具链管理.md`）。

## 判据

- **native 只写计算类**（模型 / 排版 / 编译 / 序列化）；键鼠、坐标换算、视口、DPR、IME
  只认浏览器侧。native 绿不得反驳交互问题。审计面（`audit*`）也是浏览器专用。
- 读像素读**页画布**（`PIX()` / `PIXH()`）；`screenVsEngineDiffPx === 0` 证明"画布 == 引擎输出"。
- **位置只能来自引擎**：`caret()` / `EditOutcome.caret` / `hitTestPt` 的 `pos` 加语义移动，
  测试不自己换算（段号是投影下标，插表全变）。括号是可停位置，不为测试改语义。
- 断结构读文档模型 / `paragraphs()`，断可见读 `tableGrid` / 页像素；不读 `blocks_` /
  `block_entries_` / `structure_` 这类投影派生态。

## 不变量（细则见 docs）

- 数据流：修订 → `blocks_` → `layout_` → 页位图 → 画布；光标真源 `Range selection_`，
  写入口 `setCaretRel`；改帧必须是命令；块流只有一份，脏区带右端。
- 行内簇是 `LineClusterKind`（Glyph / Bracket / Atom / Hint 的 variant）；读侧只走
  `bracketOf` / `atomOf` / `hintOf` / `slotOf` / `ownerOf`，构造点只有 `lineClusterOf`。
- 页指纹必须含行盒的 `clip_text` / `advance_pt` / `lead_top_pt`（漏了 = 命令成功画面不动）。
- `caret().rect` 是设备像素，`selection().rects` 与控件矩形是磅（乘 `ZOOM`；`stats().zoom`
  只是倍数）；空段也有行盒。
- 行距 `line_240`（240 = 单倍），JSON 的 `"lf"` 写整数；`exact` 矮于墨迹时 `clip_text` 为真，
  裁剪用 `clipMark/restoreToMark`；`block_lo/hi` 是字面盒，`slotLoPt()` 起是行槽。
- 块轴两套坐标（分页 = 页内 y，连页 = 整篇累加 y）不能混；游标只有一份（`TablePager`
  持 `FlowCursor`，正文与格内共用），各持副本会在跨页处错开。
- 删除落点取被删节点的起点，不取选区起点；复制与删除同一把尺子（`eraseAcrossControls`）。
- 控件区间只查 `control_spans.h`；空控件提示是排版槽不是流位置，数槽处都跳过。
- 控件边界（`Appearance::boundaryOpen/Close`）每侧**恒占一个流位**：文本可多字符、可空，
  空串仍占位（宽 0）。内容区间、空判定、越界判据全按"每侧一位"算。边界文本要进载荷哈希
  与绘制摘要（等宽换字也要重画）。
- 表格：右边与底边也是格线；改格一律整份 `CellSpec`，新格带 `ParagraphMark`；文档不能以
  表格结尾；块↔格只有 `CellIndex`；整格选区盖满全部格位 = 选整张表。
- **列号只有一份 `LayoutCell::col`**；`cell` 是行内下标，合并后两者不等。
  格线是**邻接关系**不是网格坐标：两侧同一个格就没有线，`PlacedTable::colLineAt/rowLineAt`
  是唯一判据，绘制与拖拽命中都读它（各写一版 → 一个画错、一个拖得动）。
  表边上下键两侧都走表：`stepOutOfTable` / `stepIntoTable`（列位按横坐标选格），任何一侧
  都不许退回行盒数组下标（格优先序）。纵向合并格的框按行带求和（`cellBoxOnPage`）。
- **选择类内容可停不可写**：`content_locked` 只挡编辑，不挡定位 —— `stoppableAtFlow` 决定
  画不画光标，`insertableAtFlow` 才看它；夹取只在表单模式。内容两端那两格是"字落在控件
  之前/之后"，不算不可写区间。
- 复制粒度：格是单位，表与行只是过道（`pickRoot`）；嵌套表按格宽排（`openTable` 用当前
  行内盒，不用页内容区）。
- 图片：字节不进文档；浮动图用 `previewImageMove`（四周/上下型真重排，衬于下方/上方只挪
  绘制）；图框夹进版心。`PlacedTable::cellAtPt` 是"点 → 格"的唯一实现。

## 分层与公开面

- 契约头在 `core/<层>/api/`，层根目录的是内部头；跨层只能 include `api/`，宿主只能
  include `engine` 与 `utils` 的 api（闸 `scripts/check_layers.mjs`）。新头不进 `api/`
  就自动是内部的。公开面只经 `core/engine/api/engine.h`（pimpl）。

## 评审纪律

- 改动成本不作驳回理由：代价可以陈述，不参与选型。一个东西写两遍、一个概念定义两次、
  同物不同名，优先级高于一切风格问题。
