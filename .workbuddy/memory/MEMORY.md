# 项目长期记忆（HEditor）

**铁律**：git 写可用，`git stash` 禁止；不动 `.git`；`memory/` 只追加；开发期不留向后兼容。
**索引**：`docs/`（架构与语义权威，入口 `docs/README.md`）· `AGENTS.md`（硬规则）。
这里只留"不做就会错"的那一句。

## 节奏与闸

- 写代码 → 只跑针对的判据 → 注释与格式化 → 收尾全量一次。全量只覆盖已有判据，没判据的改动先补一条。
- 闸：`format.ps1 -Check` 合规，`cd web && npm run check` 全 0（含 `check_layers.mjs`、
  `check_native_tests.mjs`）。改 wasm 或 `engine/api.ts` 后必须 `npm run build:worker`；
  构建与跑判据不并发。
- 判据红了先排除构建：中文 VS 的 `/showIncludes` 让 ninja 头依赖恒为 0，判据会莫名红一片
  （细节见 `docs/依赖与工具链管理.md`）。

## 判据

- **native 只写计算类**（模型 / 排版 / 编译 / 序列化）。键鼠、clientX 到磅、视口、DPR、IME
  只认浏览器侧（native 密度恒 1.5）。native 绿不得反驳交互问题。审计面（`audit*`）也是
  浏览器专用（native 0 调用）：它是"增量 == 全量"的唯一对照，不许按产物体积裁掉。
- 浏览器读像素读**页画布**（`PIX()` / `PIXH()`）；`screenVsEngineDiffPx === 0` 是
  "画布 == 引擎输出"的证明。
- **位置只能来自引擎**：`caret()` / `EditOutcome.caret` / `hitTestPt` 的 `pos` 加语义移动。
  测试不许自己换算（`blockFlowStart(p)+k` 有控件时算错：括号占流位置）。段号不是坐标
  （`para` 是投影下标，插表全变）。括号是可停位置，不为测试改产品语义。
- 断结构读文档模型 / `paragraphs()`，断可见读 `tableGrid` / 页像素，不读 `blocks_` /
  `block_entries_` / `structure_` 这类投影派生态。

## 不变量（细则见 docs）

- 数据流：修订 → `blocks_` → `layout_` → 页位图 → 画布；光标真源 `Range selection_`，
  写入口 `setCaretRel`；改帧必须是命令；块流只有一份，脏区带右端。
- 行内簇是 `LineClusterKind`（Glyph / Bracket / Atom / Hint 的 variant）；读侧只走
  `bracketOf` / `atomOf` / `hintOf` / `slotOf` / `ownerOf`，构造点只有 `lineClusterOf`。
- 页指纹必须含行盒的 `clip_text` / `advance_pt` / `lead_top_pt`（漏了 = 命令成功画面不动，
  覆盖层配色也进 `overlayRoot`。
- `caret().rect` 是设备像素，`selection().rects` 与控件矩形是磅（乘 `ZOOM` = zoom×4/3×dpr，
  `stats().zoom` 只是倍数）；空段也有行盒。
- 行距 `line_240`（240 = 单倍），JSON 的 `"lf"` 写整数；`exact` 矮于墨迹时 `clip_text` 为真，
  裁剪用 `clipMark/restoreToMark`；行盒 `block_lo/hi` 是字面盒，`slotLoPt()` 起是行槽。
- 块轴两套坐标：分页是页内 y，连页是整篇累加 y，不能混。块轴游标只有一份（`TablePager`
  持 `FlowCursor`，正文与格内共用）：表格跨页会在一行中间改页号与 y，各持副本就会错开。
- 删除落点取被删节点的起点，不取选区起点；复制与删除同一把尺子（`eraseAcrossControls`）。
- 控件区间只查 `control_spans.h`；空控件提示是排版槽不是流位置，数槽处都跳过。
- 控件边界（`Appearance::boundaryOpen/Close`）每侧**恒占一个流位**：文本可多字符、可空，
  位数不变；空串仍占位（宽度 0）。别按文本长度退格儿 —— 内容区间、空判定、越界判据
  全按"每侧一位"算。边界文本要进载荷哈希与绘制摘要（等宽换字也要重画）。
- 表格：右边与底边也是格线；改格一律整份 `CellSpec`，新格带 `ParagraphMark`；文档不能以
  表格结尾；块↔格只有 `CellIndex`。整格选区盖满全部格位 = 选整张表。
- **列号只有一份 `LayoutCell::col`（网格列）**；`cell` 是行内下标，合并后两者不等。
  格线按"行带 × 列边界"画、合并格内部靠跨度抑制；表边上下键走出表格，不退回行盒下标。
- **控件屏障 = 内容区间**（`barrierSpanAt`），两枚括号位是合法停点；"能不能打字"与
  "画不画光标"分开判（`caretShown` 不许用 `insertableAtFlow`）。
- 复制粒度：格是单位，表与行只是过道（`pickRoot`）；嵌套表按格宽排（`openTable` 用当前
  行内盒，不用页内容区）。
- 图片：字节不进文档；浮动图用 `previewImageMove`（四周/上下型真重排，衬于下方/上方只挪绘制）；
  图框夹进版心。`PlacedTable::cellAtPt` 是"点 → 格"的唯一实现。

## 分层与公开面（2026-11-01）

- 契约头在 `core/<层>/api/`，层根目录的是内部头。跨层只能 include `core/<层>/api/`，
  宿主只能 include `engine` 与 `utils` 的 api（闸 `scripts/check_layers.mjs`）。
  默认安全：新加的头不放进 `api/` 就自动是内部的。
- 公开面只经 `core/engine/api/engine.h`（pimpl），盘点见
  `docs/架构总览.md` 第四节。

## 评审纪律

- 改动成本不作驳回理由：代价可以陈述，不参与选型。一个东西写两遍、一个概念定义两次、
  同物不同名，优先级高于一切风格问题。
