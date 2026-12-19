# 外部 API 设计

这是 TS 库对外契约的设计说明。契约的**权威集合**是 `web/src/types.ts` 里的 `Editor` 接口，
成员数由 `npm run check` 打印，逐条核对由 `scripts/gen_public_members.py --check` 与
`scripts/api_check.mjs` 完成 —— 本文解释为什么长成这样，不重复抄签名；签名以类型定义为准。

形状由四条判断定下来：

1. **实例化只管"挂在哪、怎么配"**，内容走 `open()` / `setText()`，`doc` / `text` 不进构造参数。
2. **光标移动、键盘、快捷键、IME、拖选是库的事**，外部不该写任何 `addEventListener`。
3. **类型分三层出，不搞大一统 schema**：wasm 用 `emcc --emit-tsd`、载荷用 C++ 投影出的
   schema、对外契约是 TS 源码（`src/types.ts` 的 `export interface`，`.d.ts` 由
   `tsc --declaration` 生成，只导出接口不导出实现类）。tsc 进 CMake 且是硬依赖。
4. **公开面是白名单**：`createEditor()` 返回冻结的 Proxy，未知成员抛；其余全是私有。

---

## 1. 现实应用：谁在用、在哪用

方法表不是从现有 101 个公开成员里往外挑，而是从五个用例往回推。**没有一个用例用到的，不进产品面。**

| 场景 | 典型宿主 | 用到的成员 |
| --- | --- | --- |
| **A 只读展示** | 合同预览、报告归档页 | `createEditor` `open` `geometry` `scrollTo` `configure({mode:'readOnly'})` `on('error')` `destroy` |
| **B 表单填写** | 病历、审批单、报关单 | `open` `focusControl` `setControlProp` `form` `on('change')` `save` `destroy` |
| **C 富文本编辑** | 笔记、工单、模板 | `open` `setText` `type` `deleteBackward/Forward` `splitParagraph` `mergeParagraph` `undo/redo` `setIndent` `insertTab` `caret` `setCaret` `moveCaret` `select` `selectAll` `selection` `insertText` `on('change'/'selection'/'caret')` `save` |
| **D 数据填充** | 批量生成合同、套打 | `open` `insertText(flow, text)` `setControlProp` `save` |
| **E 自动化与测试** | 无头探针、审计 | `editor.diag.*` |

由此得出两条取舍：

- **`clickAt` / `selectCell` / `hit` 不是产品 API**。现实里没有人"用坐标点一下"，那是输入层的活；
  自动化要的是 `setCaret(flow)` 与 `focusControl(index)`。它们进 `diag`。
- **`insertText(flow, text)` 是产品 API**（场景 D）—— 位置就是流位置，一次调用完成插入、
  一步撤销、画面立刻更新。模板填充是最常见的集成方式，缺了它，使用者只能"先 setCaret 再 type"。

---

## 2. 为什么要有白名单

公开面曾经是一个把产品动作、诊断账本、宿主内部件与演示入口平铺在一起的实例对象，
而输入层（键位、拖选、IME）还散落在宿主里。现在三层边界都收进了库里：

- 产品动作是 `Editor` 接口上的 101 个公开成员（名单由 `web/src/public_members.gen.ts` 生成）；
- 诊断面挂在 `diag` 上，只在 `debug: true` 时可见；
- 输入层、传输与 wasm 胶水都在库内部，外部不写一行 `addEventListener`。

`createEditor()` 返回冻结的 Proxy（`web/src/guard.ts`），只放行白名单成员；未知成员与
未开 debug 时的 `diag` 当场抛 `TypeError`。

---

## 3. 分层

```
L3  Editor        产品面：Editor 接口的 101 个公开成员 + debug 下的 diag
L2  输入层        web/src/input/：键盘 / IME / 指针 / 拖选 / 滚动 / 焦点 —— 库内部
L2' 宿主实现      web/src/host/ 与 web/app/：画布、贴图、DOM 结构
L1  engine_api    web/src/engine/api.ts：命令表 + 收尾 + 宿主回调。只对"自己写宿主"的人开放
L0  wasm          src/wasm/wasm_main.cpp：167 个导出
```

L2 与 L2' 的分界是本版的核心：**判定进库，像素归属留在传输**。
输入层要知道"这一下该走哪个命令、落点在哪、要不要扩选"，这些是库的判断；它不该知道
"画布在 DOM 的哪一层、贴图怎么搬"。

---

## 4. 创建与内容

```ts
const editor = await createEditor({
  container: el,                  // 只管挂在哪
  assets: { glue?, wasm? },       // 资源定位，默认按当前脚本地址推
  fonts: ['/f/思源黑体.otf'],      // 可给一项或一整串；不给用内置的三份 Noto
  config: { mode: 'readOnly' },   // 初始配置
  chrome: false,                  // 是否画工具条
});

await editor.open(savedJson);     // 内容走方法，不走构造参数
```

### 4.1 字体：注册一次，按名字选

```ts
await editor.addFont(file);                       // File / Blob / ArrayBuffer / 地址串都行
await editor.addFont({ url: '/f/a.otf', lazy: true, role: 'cjk', label: '宋体' });
editor.fonts();     // [{index, family, label, postScript, file, url, lazy, role}]
await editor.format({ font: '宋体' });             // 显示名 / 族名 / PostScript 名 / 文件名 / 下标
```

四条约束：

- **名字由字体文件自己报**（name 表的族名），**显示名由宿主给**（`label`）。两者的分工是
  "身份 vs 界面"：字体文件里没有中文名（Noto 这三份只有英文族名），而选字体那一格给人看的
  是中文，所以中文名只能由注册的一方写。不传 `label` 时显示名等于族名。
- **名字在主线程先折成下标**再下发（引擎只认下标）。引擎那一侧判"名字不存在"在 Worker
  传输下是一条 15 秒超时，报出来是"命令超时"而不是"字体没注册"。
- **注册不重排**：已经排好的内容不会因为多装一份字体而变样，新字体从下一次
  `format` / `paragraphFormat` 起生效，所以它是"写状态、不碰帧"那一档。
- **同一份只装一次**（键 = 装载方式 + 地址或文件名）。重复注册回同一个下标；
  存盘用的身份仍是 PostScript 名（退到族名、再退到文件名）。

角色（`cjk` / `mongol` / `latin`）只决定"新文档的正文用哪一份、样例里那几段用哪一份"，
不是装载的前提：只给一份字体时，正文就是它，蒙文跟随正文，拉丁关掉回退。

**`doc` / `text` 移出构造参数**的理由：

- 构造参数的语义是"这个东西长什么样"，而内容是会换的（打开另一份、清空、批量套打）。
- 内容可能在实例化之后才到（网络、权限、用户选择），构造参数会逼出"先等再创建"的假同步。
- 构造期只有一次；`open()` 可以被调很多次，且**失败时引擎状态不变**（现在的 `loadDocument`
  已经是这个语义，正好对上）。

`open()` 一个入口，格式自辨：

```ts
open(data: string, opts?: { format?: 'json' | 'text' }): Promise<void>
setText(text: string, opts?: { repeat?: number }): Promise<void>   // 明确用纯文本重置
```

判定规则：首字符 `{` 且能解析出版本头 → 按 JSON；否则按纯文本。解析失败抛 `TypeError`，
引擎不动。纯文本恰好以 `{` 开头时用 `format: 'text'` 兜底。

---

## 5. 方法表（按域分组）

### 5.1 内容

| 签名 | 用在 | 备注 |
| --- | --- | --- |
| `open(data, opts?)` | A B C D | 失败时引擎不变 |
| `setText(text, opts?)` | C | `repeat` 复用同一段（压测） |
| `text()` | C | **整篇**（段间 `\n`）；单段用 `paragraph(i)` |
| `paragraph(i)` | D | 越界返回 `''`，读操作不抛 |
| `paragraphs()` | D | 分段数组（导出 / 统计） |
| `outline()` | 宿主目录 | 正文标题大纲 `[{ level, text, pos, page }]`（按文档顺序；不含表格格内与页眉页脚；`pos` 可传给 `setCaret`） |
| `save()` | A B C D | 序列化成 JSON 文本 |
| `insertText(flow, text)` | **D** | 在指定位置插入，进撤销栈 |

### 5.2 编辑（用户输入由输入层走同一条路）

| 签名 | 备注 |
| --- | --- |
| `type(text)` | 在光标处插入（等价用户打字） |
| `deleteBackward(n = 1)` / `deleteForward(n = 1)` | 一次删 n 个，不是发 n 条命令 |
| `splitParagraph()` / `mergeParagraph(dir = 'prev')` | 回车 / 退格的段落语义 |
| `undo()` / `redo()` | |
| `insertTab()` | 在光标处插入一枚制表符原子（有选区时替换选区）；宽度按段落制表位与默认 36 磅网格算 |
| `setIndent(levels)` | 正数插一枚制表符原子、负数删掉一格（制表符原子，或最多 `tab_spaces` 个空格；按档执行，有选区时先收到选区左端） |
| `copy()` / `cut()` / `paste()` | 系统剪贴板；片段带样式、控件、表格（见 15.1） |

### 5.3 格式（选中即改，回显走查询）

| 签名 | 备注 |
| --- | --- |
| `format(patch)` | 字符格式：`bold` / `italic` / `underline`（`true` = 单线、`false` = 显式取消，或 `'none'` / `'single'` / `'double'` / `'dotted'` / `'dashed'` / `'wavy'`）/ `underlineColor`（`[r,g,b]` 或 `null` 显式自动跟随文字颜色）/ `strikeout` / `vertAlign`（`'normal'` / `'superscript'` / `'subscript'`）/ `highlight`（`[r,g,b]` 或 `null` 显式取消）/ `font` / `size`（磅）/ `color`（`[r,g,b]`）/ `letterSpacing`（磅，正值放宽、负值收紧，`0` 显式取消，参与断行与行宽）；只写补丁里出现的键 |
| `paragraphFormat(patch)` | 段落格式：`font` / `size` / `align`（`left` / `center` / `right` / `justify`，两端对齐只拉伸非末行、不改断行与行高）/ `lineSpacing`（`{ rule: 'auto' \| 'exact' \| 'atLeast', factor?, exact? }`）/ `spaceBefore` / `spaceAfter`（磅）/ `pageBreakBefore` / `heading`（`0` = 正文，`1`..`6` = 一至六级标题：既是内置标题样式的开关（字号 26 / 24 / 22 / 20 / 18 / 16 磅加粗），也是大纲级别；应用或重新应用标题级别时清掉该段内直接写着的字号与字重覆盖（段落级与文本 run），其余字符格式保留，之后再设段落字号或显式字符格式仍可覆盖；段尾回车新起的段回到正文）/ `list`（`none` 显式取消 / `disc` / `circle` / `square` 无序 / `decimal` 有序）/ `listLevel`（0..8，每级缩进 24 磅）/ `listStart`（有序列表起始编号，不小于 1，本段作为该级新首项时采用）/ `tabStops`（`[{ pos, align? }]`，`pos` 为自段落内容左沿起算的磅值，`align` 缺省 `left`，可选 `left` / `center` / `right`；整表覆盖，空数组显式清除所有显式制表位；Tab 字符停在当前笔位之后第一个显式制表位，没有则按默认 36 磅网格跳到下一个整数倍，居中 / 右对齐按 tab 之后到下一个 tab 或段尾的文字宽度定位）；列表段尾回车新段继承列表，空列表项回车退出列表 |
| `formatAt(opts?)` | 选区的共同字符格式；字段**缺席 = 没有统一的值**（空选区时是光标处的标记），`false` = 显式取消。`{effective:true}` 改报**实际生效的那一份**（样式链与默认值都算进去，字体字号永远有值） |
| `paragraphFormatAt()` | 选区起点所在段落的格式覆盖 |

三条约定：一是**三态**（缺席 / `true` / `false`），所以"取消加粗"必须写 `false`，不能省字段 ——
省字段是"别动它"。二是**幂等**：值本来就一样时返回 `false`，不产生撤销记录，所以
"点两下 B"之后一次撤销就回到加粗之前。三是**只改选区覆盖的那一段文字**：字符标记挂在文本节点
上，所以落下去时会按选区的两端把节点切开（留下的、要改的、被切出去的三段），选区之外的字
一个都不动。

回显与动作分开：`formatAt()` 是查询（Worker 下是一次往返，`await` 之后拿到补丁），界面在
光标 / 选区 / 内容事件之后读一次，再决定按钮点亮与否。有选区时它报的是**这些字共同的标记**
（一半粗一半不粗就报"没有统一值"，按钮不点亮），所以"按一下 B"永远等于"把这一段统一成粗体"。

回显有两份口径，别混：`formatAt()` 报"这一处**显式写了**什么"（三态，所以能分清"没设过"与
"显式关掉"）；`formatAt({effective:true})` 报"**实际生效**的是什么" —— 值取自排版产物里覆盖
落点的那个 run，字体与字号永远有值（正文一个字没改过也有字体有字号），加粗按字重判（≥600
算粗）。工具栏上"当前字体 / 字号"两个下拉框必须读后者：读前者时正文只有缺席，控件显示空白，
看起来就像"没有回显"。落点取的是**左边那个字**（段首取第一个），与"接着敲字会沿用哪一份"
同一条约定 —— 于是下拉框显示的与敲出来的永远是一份。

界面这一侧有两条硬要求，写在示例页的 `main.ts` 里：**读改写型动作要排队**（两次点击不排队，
第二次读到的是第一次写之前的值，于是连点两下只走一档）；**取反现读、不用缓存**（按钮亮不亮
取决于缓存何时刷新完，不该决定点下去生效不生效）。读写用同一套键名（`b/i/u/uc/s/va/hl/fi/sz/col` 与
`lf/sa/pbb`），与落盘那份是同一套 —— 界面不需要为"显示"再学一种表示。第三条在组件那一侧：
工具栏按钮**按下时不许抢焦点**（`button.ts` 的 `mousedown` 拦一次），下拉框选完要把焦点交回
编辑器（外壳那层的 click 收尾必须跳过 select / input / label —— 原生下拉靠焦点展开，
在它上面抢焦点就是"点开就收回去"，一个选项都选不了） —— 焦点一离开键盘承接层，之后敲字与快捷键就全落进按钮里，用户看到的是"点了加粗，
然后键盘没反应了"。

两条用户能直接看见的语义：

- **改完格式，画面立刻跟着变**。斜体（合成倾斜）、下划线（另画一条线）、字号与字重都可能
  "只改画出来的样子、不改字形位置"，页面的重画判据必须包含它们，否则就是"命令成功、读回
  也对、画面停在旧帧"。判据在 `format.spec` 的"画面重画"那一条（比截图，不比返回值）。
- **敲字沿用落点旁边的格式**：先看左边（同层前一个文本节点），左边没有才看右边（段落开头）。
  段落末尾那一下落点其实在**段落标记**上（它不占字符、占一个流位置），所以"取同层文本兄弟"
  这一步不能只按容器的槽做 —— 少了它，在粗体后面敲出的字是普通的。判据在 `format.spec` 的
  "敲字继承"那一条。

### 5.4 光标与选区（程序化定位）

| 签名 | 备注 |
| --- | --- |
| `caret()` | 同步读本地镜像 |
| `setCaret(flow, opts?)` | `{ plain?: boolean, line?: 'first'\|'last' }` —— 缺省只挪位置、不夹回字段 |
| `moveCaret(step)` | `'left'\|'right'\|'up'\|'down'\|'lineStart'\|'lineEnd'\|'docStart'\|'docEnd'`，合并 6 个 |
| `select(anchor, focus, affinity?)` / `selectAll()` / `clearSelection()` | 两端是流位置，第三个是焦点端行别 |
| `focus()` | 把键盘焦点交回编辑器（工具栏、菜单用完要还回来；不滚视口） |
| `selection()` | 同步读，含跨页矩形与单元格区间 |

### 5.5 控件（表单）

| 签名 | 备注 |
| --- | --- |
| `focusControl(index)` | |
| `setControlProp(index, prop, value)` | `prop` 是运行态开关号（0 隐藏 / 1 只读 / 2 必填 / 3 结构锁），值是布尔 |
| `form()` | 精简视图：`[{ index, kind, label, value, focused }]`，给"整表读一遍"的宿主 |

| `removeControl(index, { keepContent? })` | 删控件；`keepContent` 为真时拆壳留内容。只在文档模式可用 |

删控件走进产品面，是因为它有一个宿主要画出来的入口（右键菜单）。它仍然受模式约束：
表单模式里控件的结构默认锁住，调用返回 false 且文档不动。

八种基础控件由 `insertControl({ type })` 插入，`type` 是 `text` / `number` / `radioButton` /
`checkBox` / `radioGroup` / `checkBoxGroup` / `dropdownList` / `date`；选项、互斥组、日期格式、
可选单位与记号颜色都在同一个入参里（`options` / `group` / `format` / `dateUnits` / `glyphColor`，
颜色是 `[r, g, b, a]`，不给就跟随文字颜色）。记号颜色对四种选择类都生效（单选、复选、
单选组、复选组）。插入选择类控件之后光标落在整块之后。

`placeholder` 是提示文字：值（内容）为空时以灰字画在控件里，填了字就消失，不进内容也不
进值；只读与打印态不画。`label` 与它是两件事 —— 文本类的 `label` 直接成为内容。

| 签名 | 备注 |
| --- | --- |
| `form()` | 每个控件一条：`type` / `key` / `label` / `group` / `text`（内容）/ `placeholder`（提示文字）/ `value`（记录上的值）/ `options` / `glyphColor` / `format` / `dateUnits` / `readonly` / `required` / `freeInput` / `start`、`end`（区间）/ `focused` |
| `setControlValue(index, { flag?, text?, items? })` | 改值并按类型重建显示内容；选择类与下拉、日期的内容是值的投影 |
| `toggleControl(index, option?)` | 切换一个选项（单控件传 -1）；互斥与多选规则在引擎里，整批一次撤销 |
| `updateControl(index, { type?, key?, label?, placeholder?, options?, group?, freeInput?, format?, dateUnits?, glyphColor?, readonly?, required? })` | 改定义与两个运行态开关：只改给出的项；改完按新定义重建内容，指向已删选项的值跟着清空，同属一步撤销 |
| `describeControl(control)` | 把一个控件摊成属性面板的字段表（哪种类型有哪些项、当前值是什么）；纯数据。日期给一个 `kind: 'datetime'` 字段：`inputType`（`date` / `time` / `datetime-local`）与 `step` 由精度算出，`value` 已按该类型裁好长度 |
| `applyControlForm(index, values)` | 按一份面板值改控件：值走内容、定义与开关走各自的入口，只提交真的变了的项。日期只给片段（`2026-10-26`）即可，补成完整 ISO 归库 |

`updateControl` 的 `type` 只能与当前一致（换类型请删掉重插）；给这个控件不收的字段
（例如给文本控件送 `options`）整份拒绝，不静默忽略。

选择类控件"点一下就切"由输入层完成：命中给出控件下标与选项下标，宿主的前置回调
（`createEditor({ onBeforeControlChange })`）可以返回 boolean 或 Promise&lt;boolean&gt;，
拒绝时文档与光标都不动。下拉的选项列表与日期的选择面板归宿主画（`onControlTap`）。

`onControlTap(index, rect, readonly)` 的第三项是业务只读位：宿主据此决定弹不弹 —— 但
**写回去的路已经在引擎里封住了**。`setControlValue` 与 `toggleControl` 对 `readonly` 为真的
控件一律返回 false，与"光标停不进去"是两条独立的线：前者管直接换值（弹层、脚本），
后者管键入。只读因此不再兼职表达"内容只是投影"——那件事由值形态决定（值在记录上的
控件，内容本来就不是可编辑正文）。

右键也一样归宿主：`createEditor({ onContextMenu(target, at) })`。库在这一下里做两件事 ——
拦掉浏览器自己的菜单、把插入点搬到指的地方（点图片则选中它，走的是与左键同一条落点路径）；
然后把落点归属交出去（`target.kind` 是 `'text'` / `'table'` / `'control'` / `'image'` /
`'none'`，带 `pos`、格坐标、控件下标与图片下标，`at` 是指针的客户端坐标）。
不给这个回调时库完全不拦右键 —— 拦掉一个宿主没打算接的手势，等于把一个能用的功能变成不能用。

链接同理：`createEditor({ onExternalLink(target) })` 在按住 Ctrl/Cmd 单击链接文字落到外部
URL 时通知宿主自己打开；文档内 `#name` 锚点由引擎直接定位正文书签。普通单击链接文字仍是落
光标与选字，不抢编辑。不给 `onExternalLink` 时只落光标、不弹窗。示例页面板的「跟随」按钮是
宿主自己的组件，外部目标同样由宿主 `window.open` 打开。

### 5.5.1 图片（字节外置，文档只存资源 id）

| 签名 | 备注 |
| --- | --- |
| `registerImage({ id, width, height, data })` | 宿主解码后的 RGBA；重复注册同一个 id 表示换图，相关页重光栅 |
| `dropImage(id)` | 删像素，文档里的引用保留（画面退回占位框） |
| `insertImage({ resourceId, pxWidth, pxHeight, dpi?, width?, height? })` | 光标处插一张图；像素尺寸与显示尺寸至少给一组 |
| `images()` | 文档里每张图的下标、资源 id、显示尺寸与落页矩形 |
| `imageHit(x, y)` | 文档坐标（磅）命中哪张图的哪个把手；没命中 index 为 -1 |
| `selectImage(index)` | 选中出拖拽框与八个把手（-1 取消）；与文本选区互斥，选中期间不画文本光标 |
| `resizeImage(index, wPt, hPt, { merge? })` | 改显示尺寸；拖拽的后续帧带 `merge: true`，一次拖拽只留一步撤销 |
| `setImageLayout(index, layout)` | 换环绕方式：`'inline'` / `'square'` / `'topAndBottom'` / `'behind'` / `'inFront'`。前两种占版面（四周型让两侧文字绕开、上下型把文字下推），后两种只影响叠放次序；改的是断行，所以会重排。**图不会因此移动**：从行内转浮动时按当前几何反算偏移，浮动之间只换环绕 |

把手序号从左上顺时针 0..7。四个角按原图比例缩放（按住 Shift 解除），四条边只动一个轴。
把手命中区就是画出来的那个方块（不沿边线拉长）：边线上离把手远处点下去仍按图身算。
选中图片时 `caret().visible` 读回 false —— 对象选区与文本光标是两套互斥的选区。

### 5.5.2 表格（结构命令 + 三层记录）

八条结构命令只有动词不同：主语都是"光标所在的那一格 / 那一行 / 那一列"，被拒的条件也都在
引擎里判（模式、只剩一行一列、行里有纵向合并、合并区域不是矩形）。

| 签名 | 备注 |
| --- | --- |
| `tableOp(op)` | `'insertRowAbove'` / `'insertRowBelow'` / `'removeRow'` / `'insertColumnLeft'` / `'insertColumnRight'` / `'removeColumn'` / `'mergeCells'` / `'splitCell'` / `'removeTable'` |
| `setTableCell({ vAlign? })` | 格记录：垂直对齐（`'top'` / `'middle'` / `'bottom'`） |
| `setTableRow({ header?, split?, breakBefore?, heightPt?, heightRule? })` | 行记录：标题行、跨页断行、行前分页、行高与规则（`'auto'` / `'atLeast'` / `'exact'`） |
| `setTable({ widthPt?, align? })` | 表记录：宽度（0 = 自动）与水平位置（`'start'` / `'center'` / `'end'`） |
| `tableState()` | 一次读全：`inTable` / `rows` / `cols` / 表宽与位置 / 标题行数 / 当前行的四个开关与行高 / 当前格的坐标与两个跨度 / 整格选区的格数行列数 / 七条结构命令的可用性（`canInsertRow` 等，引擎试造一遍步骤再回答） |
| `describeTable(state)` | 把现状摊成属性面板的字段表（表 / 行 / 格三层在一张里）；纯数据，不读写文档 |
| `applyTableForm(values)` | 按一份面板值改表格：只提交真的变了的层，一层里改几项也只算一次提交 |
| `tableGrid(xPt, yPt)` | 点所在的表的栅格：表的身份、横向范围、列边界序列、**这一页**的行片段。拖列宽 / 行高要用它把指针位置换算成"哪一条线、拖到哪儿" |
| `setTableColBoundary(grid, boundary, dxPt)` | 拖一条列边界：`boundary` 是第几条（1 起，等于列数表示右边框），`dxPt` 是磅位移。相邻两列总宽不变、最右那条只加宽最后一列、列宽下限都在引擎里判 |
| `setTableRowBoundary(grid, row, dyPt)` | 拖一条行边界：`row` 是逻辑行号，`dyPt` 是磅位移。行高落成"不小于"，同样有下限 |

三条边界，都不是"暂不支持"而是设计选择：合并要求选中的格子正好铺满一个矩形，且除左上角
那一格以外都是空的（合并会删掉它们，有内容就是丢数据）；删行遇到行内纵向合并时拒绝（内容会
随行消失，而下面几行会凭空少一格）；删最后一列 / 最后一行拒绝。

`tableOp` 返回 false 时文档一个字节都不动。一次命令 = 一步撤销（插行与随之的跨度调整是同一
批步骤）；改属性是幂等的 —— 值与现状相同返回 true 但不产生步骤。

### 5.5.3 水印（衬于正文下方）

水印是**节的属性**，不是一条内容流：它不占版面、不进断行、不改任何块的内容哈希，所以改它
只重光栅、不重排。

| 签名 | 备注 |
| --- | --- |
| `setWatermark({ enabled?, text?, sizePt?, color?, angleDeg? })` | 只给要改的项。`color` 带 alpha（`[128,128,128,128]` 就是半透明灰），倾角默认 -45 |
| `watermark()` | 当前水印记录；没设置时 `enabled` 为假 |

半透明只有一条表达：颜色里的 alpha。不另设 `opacity` —— 两个量乘起来的语义（46% 的 46%
是多少）没有用户能说清，而渲染端本来就要按 alpha 合成。它是设计动作：文档模式放行，
表单与只读拒绝，一步撤销。

### 5.5.4 页眉页脚（节的另一条内容流）

页眉页脚是节的子树，不在正文流里：不产生正文块、不占正文流位置、不进段落计数。所以写它
**不重排正文**，只重排这一份片段并把页上那一条带画新；一步撤销（摘旧片段、挂新片段与记录里
的 `root` 落在同一批步骤里）。

| 签名 | 备注 |
| --- | --- |
| `headerFooter()` | 六组：`headers` / `footers` 各三项，顺序是首页、奇数页、偶数页；每项 `{ text, distancePt }` |
| `setHeaderFooter({ part, variant?, text?, distancePt? })` | `part` 是 `'header'` 或 `'footer'`，`variant` 省略按 `'odd'`；只给要改的项。文本按纯文本折行（换行分段），空串清空这一组 |

三组变体的取舍只在绘制时按页号发生：首页那一组非空就管第 0 页；其余页按奇偶取奇数页或
偶数页那一组，偶数页那一组为空时沿用奇数页那一组（模型没有单独的"奇偶页不同"开关，
偶数页那一组有没有内容就是那个开关）。引擎只认第一节的记录（与页度量、水印同一档），
其余节继承；连页没有"页"，都不画。有内容的组新建时距离省略按 1.25 厘米；已经有内容时
省略就是保持现状。

片段的内容范围与正文相同：段落与字符格式、表格、图片、公式、控件与域都排得进、画得出、
点得中（域只能插在页眉页脚里，见第 5.5.6 节）。

编辑入口是一个手势，不是一条命令：**双击**页顶边距进页眉、页底边距进页脚、正文区退回
正文，Esc 也退回正文。进的是这一页实际用的那一组变体（首页 / 奇数页 / 偶数页）；那一组
还没有内容就先建一个空段落，因为片段必须有"第一段"这个位置才放得下光标。文档模式放行；
表单模式只借它填已有控件 —— 落点不在控件之内就不换流，也不替用户新建一组；只读不进。
光标与打字跟着当前流走：在页眉里打字，正文一个字都不动。

这一块的几何只有一处来源（`bandsOn`）：页眉区上界是"距顶端"（纸顶到它之间是天头，
不属于页眉），下界是 max(上边距, 内容底)；页脚上下界对称。非编辑时只在分界上留一条
极淡的虚线，页面不压任何底色；编辑时那一圈画虚线框，其余内容压白淡化（纸仍是白的，
黑字变浅），与 Word 一致。区域只进覆盖层，不进页位图 —— 进出编辑模式不重画正文页，
只重合成一次。

### 5.5.5 超链接与书签

| 签名 | 备注 |
| --- | --- |
| `linkAt()` | 光标（或选区起点）所在链接：`{ target, text, from, to }`，不在链接里为 `null`；只在当前活动流里查 |
| `setLink(target, text?)` | 选区 + 无 `text` 给选区设链接；选区 + `text` 用 `text` 替换选区并带链接（一步撤销）；无选区 + `text` 在落点插入带链接的文字；无选区 + 无 `text` 改光标所在整段链接的目标。仅文档模式；目标不能为空或含控制字符，`text` 不能含换行 / 制表符 |
| `removeLink()` | 清选区覆盖或光标所在整段链接的标记；仅文档模式 |
| `followLink()` | 跟随当前链接：`#name` 定位到正文书签（切页并滚进视野）；外部 URL 返回 `false`，宿主按 `linkAt()` 自行打开 |
| `insertBookmark(name)` | 在选区起点（不删选区）插零宽书签、光标落到其后；仅文档模式且在正文流里；名字非空不含空白 / 控制字符且正文内唯一 |
| `removeBookmark(name)` | 删除正文里的命名书签，选区按流位置前移；仅文档模式且在正文流里 |
| `bookmarks()` | 正文书签列表 `[{ name, pos, page }]`，按流位置升序 |
| `gotoBookmark(name)` | 切到正文流并把光标放到书签名下的流位置、滚进视野 |

目录锚点不另设方法：`outline()` 已对每个标题段给出 `pos`（可直接交给 `setCaret`）与 `page`，
宿主据此画目录并跳转（示例页提供「目录」面板）。链接显示默认蓝字单下划线（显式字色 / 线型优先），
书签零宽不占文字位但页面上有琥珀色竖条标记，两者都随文档与剪贴板片段往返；做法见第 15.3 节。
按住 Ctrl/Cmd 单击链接跟随（`#name` 跳书签，外部 URL 回调 `onExternalLink`），普通单击仍落光标。

### 5.5.6 域（页眉页脚里的动态文字）

域是页眉页脚里的行内原子（种类 + 缓存值），由引擎在排版时求值写回缓存、按页绘制。

| 签名 | 备注 |
| --- | --- |
| `insertField(kind, name?)` | 在当前流（选区起点）插一枚域，光标落到域之后，一步撤销；仅文档模式且当前流是页眉页脚；`docProperty` 要求非空属性名 |
| `fields()` | 文档里全部域 `[{ kind, name, cache, slot }]`，文档顺序；`slot` 与 `activeStorySlot()` 同一套（0 正文、1..3 页眉、4..6 页脚） |
| `setFieldContext(patch?)` | 设宿主上下文（`printDate` 与 `docProperties` 属性表），变了就重排求值并刷新缓存；相同返回 `false` 不重排，属性值不是字符串时拒绝且状态不动 |

四种域：`pageNumber`（页码）、`pageCount`（总页数）、`printDate`（打印日期）、`docProperty`（文档属性）。
求值与迭代做法见第 15.6 节；页码的格式与起始页码见第 5.5.7 节。

### 5.5.7 页码格式与起始页码

| 签名 | 备注 |
| --- | --- |
| `pageNumbering()` | 当前页码设置 `{ format, start, restart }`（第一节）：`format` 为 `'arabic' \| 'romanUpper' \| 'romanLower' \| 'chinese'` |
| `setPageNumbering(patch?)` | 改第一节的页码格式 / 起始页码（1..9999）/ 是否重新编号，省略的沿用现状；一步撤销，变了重排并按新设置更新页码域缓存；相同或非法返回 `false` 且文档不动；仅文档模式 |

页码格式作用于 `pageNumber` 域，`pageCount` 仍显示阿拉伯数字；引擎沿用"只认第一节记录"
的口径（页度量、水印、页眉页脚同一档），其余节必须保持默认页码设置。做法见第 15.7 节。

### 5.6 视图与配置

| 签名 | 备注 |
| --- | --- |
| `geometry()` | 页尺寸 / 间距 / 页数 / 滚动高度 / 当前窗口 |
| `scrollTo({ page?, y? })` | |
| `setZoom(z)` | 转发 `configure({ zoom })`，为可读性保留 |
| `configure(patch)` | 唯一配置写入口（§7） |
| `config()` | 只读快照 |
| `counts()` | `{ chars, words }`：码点数与非空白码点数。口径在引擎里（换宿主同一个数），读它不额外往返 |
| `toggleFormat(field)` | 点一下开关（粗体 / 斜体 / 下划线 / 删除线）：按光标处实际生效的值取反，连点两下按顺序落地；下划线开启落成 `'single'`、关闭写 `'none'` |
| `stepFontSize(dir, sizes)` | 按宿主给的阶梯把字号调大一档 / 小一档；已在两端时返回 false |
| `describePageSetup()` | 把页面设置摊成属性面板的字段表（厘米）；固定纸张下宽高两项带 `disabled` |
| `applyPageSetupForm(values)` | 按一份面板值改页面设置；与现状相同就不调 `configure`（省掉那次整篇重排） |

### 5.7 生命周期与事件

`on(event, cb)` · `flush()` · `destroy()` · `element` · `diag`

`flush()` 等所有在途命令的回话落地：批量 fire-and-forget 之后用它一次，比每个方法都
`await` 便宜。

---

## 6. 内部输入层

**外部不写一行 DOM 事件。** 库内部要负责：

| 类别 | 内容 | 现在在哪 |
| --- | --- | --- |
| 键盘 | 字符、方向键（含竖排方向翻转）、Home/End、Backspace/Delete、Enter、Tab | `web/src/input/keymap.ts` 的 `keyToOp` |
| 快捷键 | Ctrl/Cmd+Z / Y / Shift+Z、Ctrl+A、Ctrl+Home/End | `web/src/input/keymap.ts` |
| IME | `compositionstart/update/end`、候选窗定位、组合期间抑制排版 | `web/src/input/input.ts` |
| 指针 | 点选、拖选（含自动滚动）、双击选词、三击选段、跨页拖动、按住已选内容拖动搬家 | `web/src/input/input.ts` + `drag.ts` |
| 表格 | 单元格命中 → 选格、格内光标、拖内部格线改列宽行高 | `web/src/input/input.ts` + `web/src/host/dom.ts` |
| 图片 | 八个把手改尺寸、按住已选中的图拖动换位置 | `web/src/input/input.ts` |
| 滚动 | 滚轮、滚动条、窗口跟随、连页重贴 | `web/src/host/dom.ts` |
| 焦点 | focus/blur、隐藏输入框、Tab 顺序 | `web/src/host/dom.ts` |

输入层的结构：

1. 事件接线与判定都在库里的 `InputLayer`：判定（键 → 命令、点 → 落点/选区）与接线
   （`addEventListener` 挂在哪个元素）不留给宿主；
2. 对外只有一个构造选项：`input: false` 给"我要自己驱动"的宿主（无头探针就是这种），
   默认 `true` —— 使用者什么都不用做；它只在创建时读取一次，不随 `configure` 改；
3. 宿主实现（`web/src/host/dom.ts`）只做像素与 DOM：画布、贴图、滚动容器、剪贴板，
   `api_check.mjs` 禁止示例页自己接键盘/指针事件。

判定写在这里，像素归属留在传输——这是输入层与宿主的分界。

### 6.1 三次踩出来的纪律（移植输入层时别绕过）

**一、按下这一下只问一次命中。** "落在哪""能不能起一次拖拽移动""是不是压在表格内部的格线
上"是同一个瞬间的三个问题，答案都在 `hit` 那一份读数里（`drag` / `dragImage` /
`gridTable` / `gridCol` / `gridRow`）。拆成三条命令问，宿主就要三次往返才轮得到落光标 ——
而按下到第一次移动之间往往只隔几毫秒：拖选会拖到一半就断，图片把手一磅都不动。

**二、凡是"跟着指针走"的东西，监听必须在按下那一拍挂上。** 一次快速单击是"按下、抬起"
背靠背，命中在异步宿主上要一次往返；等它回来再挂监听，那次抬手永远收不到 —— 于是这一下
既没落光标也没搬家（症状：点控件内部清不掉已有选区）。做法是先挂、按"还没确定"起手，
命中回来再由 `arm` / `cancel` 补上那半句；已经抬手了就在 `arm` 里当场收尾。

**三、单击、双击、三击是三种粒度，拖拽是同一条。** 双击选词、三击选段之后仍要挂上拖选：
"双击再往外拖"表达的是从这儿开始选。同理，**选区起点那一格不算"内部"** —— 否则从选区
开头起手往外拖会被判成搬家，反向拖选再也拖不出来。整格选区与压到表格的选区都不搬：
搬一串格子在结构上没有语义，命令层本来就会拒绝，界面不该起手。

**四、连击优先于搬运（图片例外）。** 第二下、第三下落在一个已有的选区里是常态（双击选词、
三击选段的第一下就把光标摆在那儿了）。只有**第一击**之后的拖动才判搬运 —— 否则双击永远
选不出词、三击永远选不出段，而现象只是"双击没反应"。**图片不受这条限制**：图上没有"双击
选词"这回事，先点一下选中再拖的那第二下必须照样能拖（按连击卡的话，想拖一张图得先等半秒）。

**五、搬运时只留一个光标。** 被搬的选区留在原处，所以落点得另画一条
竖线 —— 而这时正文那颗闪烁光标还亮着，页面上就是两个光标。起手的那一刻把光标连相位一起
收起来（`setCaretPhase(false)`，它背后是 `phase` 命令 + 一次呈现），松手再放回去；
竖条的宽度直接问引擎要（`dropSpot` 载荷里的 `w`），写死一个像素值总比正文光标粗一档。

**六、拖动浮动图发的是位移，不是落点。** 鼠标抓在图身上哪一点都行，要的是整张图跟着指针
走了多远（`moveImage` 带 `rel`）。发落点的话，图的左上角会"瞬移"到指针那儿，看起来像
图跳了一下；而浮动图的锚点本来就不该跟着手指换（换锚点会让图在段落之间跳）。
拖动期间图跟手，**文字也当场让开**：`previewImageMove` 把位移叠进浮动图表、整篇重排一次
（`ImagePreview` / `FloatPreview`），于是 `placed_floats` 就是预览后的版面 —— 绘制、命中、选中框
全读那一份，不必再叠一次位移。松手那一次 `moveImage` 只是把同一个位移落进文档。
衬于文字下方 / 浮于文字上方不占版面，那两档仍只挪绘制位置、只标它盖住的那一页 ——
排一次版对它们没有任何影响。浮动图不占文字流，所以拖动中不画落点竖条（`hit.drag` 为 3）；
行内图仍在流里，按 2 走落点提示、松手才落位。

**图不出界，靠的是"同一道夹取"。** 版心之外那一截画不进页位图：图会被页边界切掉一块，
看着像被压扁了。所以浮动框在排的时候夹一次（左右沿贴住版心、上下沿贴住版心的上下沿），
拖动结束写进文档的偏移也夹一次 —— 只夹预览的话，存下来的是出界值，下次拖动得先空走
那一段图才动。

**七、一帧只该重画真的变了的那几页，请求只留最新一个。** 两件事各占一半：
衬于下方 / 上方那种图不占版面，挪它只影响它盖住的那一页 —— 而按 `markPagesChangedFrom(p)`
标脏是"从这一页标到末尾"，视口里每一页都会重光栅、每一页位图都回传，所以用 `notePageDirty(page, rect)` 逐页标。
另一半在输入层：指针 125 Hz 的事件比一帧还密，每个事件发一条预览就会在 Worker 前面排队 ——
**图落后指针好几秒才跟上，是队列长度，不是单帧慢**，只留最新坐标（上一个回来再发下一个）。
80 页 / 80 张浮动图的文档上：拖动一帧从"重画 5 页、光栅 9.2 ms"降到"重画 1 页、
光栅 2.5 ms"，100 个事件连发也能在 60 ms 内消化完。
四周型与上下型要真重排（文字必须绕开），那一趟随文档长度线性涨（4000 段 ≈ 15 ms）——
要再快得做浮动图的增量排版（脏区收到图覆盖的段 + 后缀平移），当前刻意没做。

**八、指针停在哪就换什么形状，而且形状只有一个写者。** 格线只有细细一条，与正文区长得一样
—— 不给 `col-resize` / `row-resize`，用户根本不知道那里能拖。判定复用 `hit`（它一次就把
格线三格与图片把手带回来），按帧节流。

形状的归属收在 `host/cursor.ts` 一处：模式（空闲 / 搬移 / 缩图 / 拖格线）由手势给，空闲时
由命中与"在不在纸上"派生。三处各写一次 `style.cursor` 的写法会互相覆盖 —— 按下格线之后
输入层收尾那句把 `col-resize` 写回正文 I 型，缩图的把手同理；而空串同时表示"没有特殊形状"
与"正文光标"，页间隙与页外也一并变成 I 型，等于承诺一个点下去什么都不会发生的位置可以打字。
现在只有这一处写，`''` 的含义是"按位置取默认值"（页内正文、页外箭头）。

---

## 7. 动态配置

### 7.1 三分类

| 类别 | 项 | 为什么 |
| --- | --- | --- |
| 构造期固定 | `container` `assets` `input` | 换容器要重建 DOM；换 Worker 壳要重建引擎；输入监听只在创建时按 `input` 挂载 |
| 运行期可改 | `zoom` `pageMode` `page` `mode` `showBrackets` `showControlDots` `showMarks` `marginMarks` `undoLimit` `caretStyle` `selectionStyle` | 有明确语义，代价可分级 |
| 追加式 | `fonts` | 字体可以在任何时刻注册（`addFont`），只加不改 —— 已排好的内容不受影响 |
| 只读 | `pages` `geometry` `caret` `selection` | 从引擎状态推出来 |

### 7.2 一个入口，不是 14 个 setter

```ts
await editor.configure({ zoom: 1.5, pageMode: 'continuous' });
const c = editor.config();     // 生效后的值（越界已夹取）
```

1. **写入口只留一个**：14 个 setter 就是 14 条路，迟早与提交路径分叉。
2. **原子**：`zoom` 与 `pageMode` 各自都要重排，分两次调用 = 两次重排 + 两次呈现。
3. **能夹取并回报**：引擎会夹缩放、取整页间隙；返回值就是真相。
4. **能声明代价**：`configure` 只做最贵的那一档。

### 7.3 成本标签

| 标签 | 项 |
| --- | --- |
| `none` | `undoLimit`、`fonts`（`addFont` 只加脸、不重排也不重画） |
| `paint` | `showControlDots` `showMarks` `marginMarks` `caretStyle` `selectionStyle` |
| `relayout` | `zoom` `pageMode` `page` `showBrackets` `mode` |

`mode` 是三档而不是 `readOnly: boolean`：`document` / `form` / `readOnly`。表单模式（光标只在
可编辑控件里，只有那些字改得动）是填表这个场景的主路径，布尔值表达不了它。三档都要落到引擎
（`setEditMode 0/1/2`）—— 宿主侧那道拦截只保护库自己的方法，键盘走输入层，绕得过去（实测过）。
切模式要按新的可见性口径重编译并整篇重排，所以它和 `page` 同一档。
三档的落点口径：选区（拖选、Shift 扩展、全选）三种模式都自由；插入点只出现在能打字的地方
—— 表单模式限于可编辑控件的内容，只读模式一个都不出现。

### 7.4 规范化与错误

类型不符 / 枚举越界 / `NaN` / 未声明的键 / 只读项 → **同步抛**（入队之前）。
数值越界（`zoom: 100`）→ 夹取，返回值里给生效后的数。

---

### 7.5 编辑标记（不可见字符）

`showMarks` 三档：`'none'` 全不显示、`'paragraph'` 只显示段落标记（默认）、`'all'` 连空格与
制表符一起显示（空格里画中点、制表符画箭头）。标记画成 ↵ 的形状（一横 + 左端箭头 + 右端
上折一竖），位置在每一段最后一行的行末。

三条约束，都写进了实现：标记**不占宽度**（不进流位置、不改断行，于是开关它只重光栅）；
**不进页内容指纹**（它不是内容），所以档位与"只读态画不画"都混进了光栅签名 ——
签名是"这一页像素还作不作数"的唯一判据，漏一项就是"改档位屏幕不动"；
**只读模式不画**（那是呈现态，标记会被印出来，与表单括号同一条）。
形状用矩形与三角形拼、不借字体字形：这三份字体里都没有 U+21B5，借字形会在缺字的行上
静默消失；顶点对齐到整数像素并且不开抗锯齿 —— 分带与整带的画布高度不同，AA 的覆盖率会
差出一两个色阶，而连页接缝的判据是逐字节相同。

---

### 7.6 页边距裁剪标记

`marginMarks`：正文可用区四角的短角线（与文字处理软件里的"显示裁剪标记"同一件事），默认打开
—— 它是"页边距设对了没有"的直接读数。标的是页边距的内沿，不是页框 —— 它回答"这一页能写到哪里"。
臂长固定 18 磅（1/4 英寸，印刷裁切线的惯例）：它是物理尺寸，不跟字号、页边距、缩放走；
边距比它窄时按边距的一半收，免得越进正文。连页下不画：那里没有页。

与 `showMarks` 同一条成本标签（`paint`）：画进页位图、不占宽度、不进流位置，所以只重光栅。
颜色与页框分开一项（`EngineConfig::margin_mark_color`，比页框浅一档）：它是辅助线，
不该比正文与页框更显眼。

---

### 7.7 页面设置

```ts
await editor.configure({
  page: { paper: 'A3', landscape: true, margins: { top: 72, right: 72, bottom: 72, left: 72 } },
});
// 自定义宽高：'Custom' 时 custom 必填（磅，纵向口径；横排由 paperSizePt 对调）
await editor.configure({
  page: { paper: 'Custom', custom: { w: 566.93, h: 850.39 }, margins: { top: 56.7, right: 56.7, bottom: 56.7, left: 56.7 } },
});
```

`page` 是 `{ paper, landscape, custom?, margins }`：纸张列 A4 / A3 / A5 / B5 / Letter / Legal
六档固定规格（`PAPER_PT` 表，磅）外加 `'Custom'`，方向是布尔，四边页边距分开给（磅，
1 厘米 = 28.35 磅）。自定义宽高限 36 ~ 5000 磅：再小放不下一行字，再大只是把排版撑爆。
`custom` 在换成固定规格之后仍然留着，再切回 `'Custom'` 不用重新输。代价标签是
`relayout`：断行的可用宽度就是它算出来的，改一次整篇重排。

为什么纸张规格不进引擎：规格只是"一组宽高"，抄进引擎就是第二个真相。库按表算出宽高，
再以 `pageSetup` 命令下发六个浮点数（页宽、页高、上右下左边距）。引擎只认这六个数，
宿主也可以绕开规格名直接给宽高（`configure` 里 `paper` 仍要填，它是这条配置的身份）。

四边边距各有上限（"一半再减 1 磅"）：再大就不给正文留地方了，`contentWidthPt` 会变成 0，
断行的可用范围为零。越界按上限收，返回值里是收过的那一份。

---

## 8. 事件

```ts
interface ChangeEvent {
  source: 'user' | 'api';
  version: number;              // 内容版本，每次变更 +1
  text: string;                 // 整篇纯文本（引擎里坐着的，几乎零成本）
  /** 方法而不是属性：调它才序列化整篇，同一版本只算一次；大文档别在每次 change 里读。 */
  json(): Promise<string>;
}

interface EditorEvents {
  change: ChangeEvent;
  selection: Selection;
  caret: Caret;
  render: { pages: number; ms: number };
  configchange: { changed: Partial<EditorConfig>; config: EditorConfig };
  error: { message: string; fatal: boolean };
  rejected: RejectedEdit;
}
```

`rejected` 是一次编辑被拒（命令未生效、文档未变）时的通知：`reason` 是类别、`detail` 是引擎
原话、`control` 是拒在哪个字段上（-1 表示不在字段里）、`seq` 单调递增；它与"成功但无改动"分开。

**为什么 `json` 是惰性而不是普通字段**：2000 段文档序列化一次 55.7 ms（实测），一次敲键若都带上，
键盘输入会直接卡住。做成方法之后：不用的人付 0；用的人第一次 await 付一次，同一版本后续读是缓存。
写成方法而不是 getter 是为了让"读它"显式：属性会被 `JSON.stringify(ev)` 顺带算出来。文档里必须
写清这一条，否则使用者会以为 `change.json()` 是免费的。

大文档的正确用法是 `change` 里只标脏、由宿主 debounce 后调 `await editor.save()`；
小文档（表单、模板）直接 `await change.json()` 就够。

**为什么不再推那 25 个字段**：那是诊断账本（贴图字节、打包毫秒、堆占用…）。产品只需要
"内容变了 / 选区变了 / 光标动了 / 画完了 / 出错了"。原始账本留在 `diag` 里按需读。

---

## 9. 错误模型

| 类别 | 例子 | 表现 |
| --- | --- | --- |
| 用法错误 | 未知事件名、`pos` 越界、`configure` 拼错键 | **同步抛**，无副作用 |
| 编辑被拒 | 只读、光标在不可编辑区、表格边界 | 返回 `false`，不是错误 |
| 环境错误 | 装载失败、Worker 死、wasm 崩 | `error` 事件（`fatal: true`）+ 后续调用 reject |

---

## 10. 类型：谁产生真相，谁出类型

三条实测事实决定了方案只能长成这样：

| 层 | 真相在哪 | 能自动出类型吗 | 实测 |
| --- | --- | --- | --- |
| wasm 导出（167 个） | C++ 的 `emscripten::function` 表 | **能** | `--emit-tsd` 出带签名的函数声明（约 16 KB） |
| JSON 载荷（30 份 / 262 键） | C++ 的写出函数（wasm_main / engine_audit / engine_diag / engine_table / engine_image） | **能出形状，出不了语义** | 键名与粗种类（num / str / bool / arr / obj）可抽；int 还是小数位、哪个键会缺席，抽不出 |
| 对外契约（101 个公开成员） | 设计 | **不能** | 从实现反推，只会把实现成员冻成标准 |

所以：**每层用它自己的真相出类型，不搞一份大一统 schema。** 三份声明、三条路径、四条判据。

### 10.1 wasm 层：emcc 直接出，不手写

链接时加 `--emit-tsd=<file>`（emcc 6.0.12 实测）：

```ts
type EmbindString = ArrayBuffer | Uint8Array | Uint8ClampedArray | Int8Array | string;
interface EmbindModule {
  typeText(_0: EmbindString): boolean;
  loadDocument(_0: EmbindString): string;
  editStatsJson(): string;
  frameRgba(): any;
}
export default function MainModuleFactory(options?: unknown): Promise<MainModule>;
```

三条局限，这正是它**只给库内部用**、不进公开契约的原因：

- 参数名是 `_0/_1` —— C++ 签名里没有名字；
- 返回 typed array 的是 `any`（embind 表达不了）；
- **JSON 字符串内部看不见**：`editStatsJson(): string` 仍然是 string —— 载荷形状得靠下一节。

产物是 ESM 形状（`export default factory`），而胶水仍按 `<script>` / `importScripts` 加载，所以加一层八行的 shim：

```ts
// web/types/wasm.shim.d.ts（手写）
declare const CreateHEditor: typeof import('./wasm.gen').default;
```

### 10.2 载荷层：schema 是 C++ 的投影，不是第二份真相

```text
C++ 的写出函数（wasm_main / engine_audit / engine_diag / engine_table / engine_image）
   │  scripts/gen_payloads.py —— 抽键名 + 粗种类
   ├─→ docs/api/payloads.json                    入库；唯一被人 review 的那一份
   ├─→ src/core/engine/payload_schema.gen.h      constexpr 键表（C++ 运行时用）
   └─→ web/types/payloads.gen.d.ts               interface EditStats { … }
```

**为什么不是 schema-first**：262 个键要在 JSON 里重抄一遍，而 C++ 的表达式仍得手写 —— 等于两份真相。这个仓库最贵的错从来不是"名字取得不好"，是"两边不一致"；再引入一份手写的 schema，只是把不一致的可能从两处变成三处。

**为什么不是 C++ 反射**：本机没有 `clang.exe`（`VC/Tools/Llvm/bin` 只有 clang-format 与 clang-tidy）；而且 `editStats` 里的键只有一部分是字段名的机械 camelCase，重命名、派生与跨结构拼出的键反射也推不出来。

**C++ 侧怎么被守**：三档，这次只做第一档。

| 档 | 做法 | 覆盖什么 | 成本 |
| --- | --- | --- | --- |
| 1（做） | 每个写出函数末尾一行 `return pk::checked(pk::edit_stats, o.str());` —— 扫顶层键，与生成表比数量 / 名字 / 顺序，不符抛 | **运行时真实输出**，含分支与动态键 | ~1 µs/份，常开 |
| 2（不做） | 生成 `Key<Kind>` 常量，替换 262 处字符串字面量 | 编译期 | 262 处改动 + 可读性下降 |
| 3（不做） | 宏 / 反射（glaze、`BOOST_DESCRIBE`） | 编译期 | 引依赖，且只覆盖一部分字段 |

第 2 档不做不是因为难，是因为它**不增加覆盖**：第 1 档已经能抓住"写出来的与声明的不同"，第 2 档只是把它提前到编译期。等 `payloads.json` 稳定了再谈。

**JS 侧校验**：`readPayload(name, text)` 用生成的键表，默认关；`?strict=1` 与探针里开 ——
默认开会让每拍多一次键表校验。

### 10.3 契约层：TS 源码就是真相

契约是 `src/types.ts` 里的 `export interface Editor`。`dist/index.d.ts` 由
`tsc --declaration` 生成，没有人手写第二份。

| 环节 | 在哪 | 谁保证实现不越界 |
| --- | --- | --- |
| 定义 | `web/src/types.ts` 的 `export interface Editor` | `createEditor(): Promise<Editor>` 显式返回类型 |
| 生成 | `web/dist/index.d.ts`（`npm run build:types`） | `src/index.ts` **只导出契约，不导出实现** |
| 核对 | `public_members.gen.ts` + `api_check.mjs` | 成员集合多一个少一个都红 |

**决定性的不是"手写还是生成"，是导出什么。** TypeScript 里 `export` 就是公开面：

```ts
// src/index.ts —— 公开面就这两行
export { createEditor } from './editor';
export type * from './types';

// src/editor.ts
const editor: Editor = { /* 只放契约里的成员 */ };
export async function createEditor(o: EditorOptions): Promise<Editor> {
  return guard(editor, !!o.debug) as Editor;       // ← 返回类型是 Editor，不是实现类型
}
```

三条理由说明为什么必须这么写 —— 这也正是"自带类型"最容易踩的坑：

1. **导出类 = 把实现也导出去了。** `class EditorImpl` 只要 `export`，它所有非 `private` 的成员都会
   进 `dist/index.d.ts` —— 那就是把实现细节变成公开契约。不导出，它一个都进不来。
2. **`implements` 只查"至少满足"**：实测把一个多出 4 个成员的对象赋给两方法的接口，tsc 一声不响。
   真正的闸是**返回类型显式标成 `Editor`** —— 调用方拿到的只有契约，实现多出来的成员不可见。
3. **对象字面量会查多余属性**。所以实现是一个标成 `: Editor` 的对象字面量，多一个成员当场
   编译错；换成 class 的话结构化类型不拦，得另写断言（§10.3.1）。

### 10.3.1 多出来的成员靠对象字面量查

实现是一个标成 `: Editor` 的对象字面量（`web/src/editor.ts`）：

```ts
const editor: Editor = { /* ... */ };
return guard(editor, !!opts.debug) as Editor;
```

TypeScript 对带类型标注的对象字面量做多余属性检查：多一个成员当场编译错。`implements` 只查
"至少满足"，所以不写 class；少了方法或签名不符由 `Editor` 标注与 `tsc --noEmit` 拦。

**公开成员集合要有判据**：名单由 `gen_public_members.py` 从 `web/src/types.ts` 生成到
`web/src/public_members.gen.ts`，`--check` 与 `api_check.mjs` 保证实现、白名单与契约一致
（顺序 + 名字）。改契约必须同步重生成，不能只在实现里多挂一个方法。

**契约会不会被顺手改？** 会。所以 `src/types.ts` 顶部写死一条"这个文件只写承诺"，
`gen_public_members.py --check` 锁公开成员的有序名单（成员名单改动即红），签名与实现是否
相符由 `tsc --noEmit` 与 `api_check.mjs` 守。

`strict` 一开始会有噪声 —— 只对 `web/src/` 开；旧宿主文件不进来，等它们被搬进 `src/` 时逐文件打开。

### 10.4 几种漂移，分别红在哪

| 漂移 | 红在哪 | 什么时候 |
| --- | --- | --- |
| C++ 改了键名，忘了重生成 | `gen_payloads.py --check` | 提交前 / CI |
| 重生成之后 JS 还读旧名 | `tsc --noEmit`（类型上没有这个属性） | 同上 |
| 键只在某条分支里出现（静态抽取看不见） | `pk::checked` 运行时抛 | 第一次走到那条分支 |
| 实现多长出一个公开方法 | `tsc`（§10.3.1 的 ②）+ `api_check.mjs` | 同上 |
| 实现少一个契约方法 | `tsc`（`Editor` 不满足） | 同上 |
| wasm 新增导出没登记 | `idl_check.mjs`（已有） | 同上 |

这张表的意义是：**没有一种漂移是静默的**。现在的状况正好相反 —— 改个键名，C++ 编译过、native 判据全绿、探针读到 `undefined`，一切看着正常。

### 10.5 四条命令

```bash
python scripts/gen_payloads.py --check     # schema 与 C++ 一致
node scripts/idl_check.mjs                 # 命令面与导出（已有）
node scripts/api_check.mjs                 # 公开面：demo 只调白名单
tsc --noEmit -p .                          # 契约 vs 实现
```

前两条**不需要构建产物、不需要浏览器**：打开浏览器之前就红。

---

## 11. 边界：公开面是白名单，其余私有

### 11.1 现在外部能摸到什么

库产物只导出一个工厂：ESM 的 `createEditor`（IIFE 构建挂在全局 `HEditor.createEditor`）；
wasm 导出、命令表与传输都在库内部使用。示例页把编辑器实例挂在 `window.__demo` 上供判据读，
全局没有 `window.__heditor`、`window.createEditor`、`window.createWorkerEditor` 这些内部入口
（`web/tests/specs/demo.spec.ts` 逐条断过）。

### 11.2 五道闸

| # | 闸 | 落在哪 | 拦什么 |
| --- | --- | --- | --- |
| 1 | 产物隔离 | `web/src/index.ts` 只导出 `createEditor` 与契约类型 | 页面顺走内部工厂与实现类 |
| 2 | 实例白名单 | `createEditor()` 返回冻结的 Proxy（`web/src/guard.ts`）；未知属性 `get` 抛 `TypeError` | 从实例上摸内部成员 |
| 3 | 静态检查 | `scripts/api_check.mjs` 扫 `web/index.html`、`web/multi.html` 与 `web/app` 全部 TS | 内部标识符；契约里没有的方法；demo 自己接输入事件 |
| 4 | 运行时探针 | `web/tests/specs/demo.spec.ts` | 全局泄漏、实例多出成员、未知成员抛 `TypeError` |
| 5 | 编译检查 | `tsc --noEmit`（§10.3） | 实现与契约不一致 |

**闸 2 的放行清单**：`then`（await 探测 thenable）、`toJSON`（JSON.stringify）、`constructor`
（类型判断）与 Symbol 必须放行，否则守卫会把正常用法也拦掉。`diag` 只在 `debug: true` 时进
白名单。

**闸 3 的规则**（每条都有具体理由）：

| 规则 | 为什么 |
| --- | --- |
| 不许 `__heditor` / `EngineApi` / `CreateHEditor` / `mod` / `HEAP` / `FS` / `importScripts` | 这些是绕过公开面的具体路径 |
| `editor.X` 的 X 必须在 `Editor` 接口里 | 抓"实现有、契约没写"的成员 |
| `HEditor.X` 的 X 必须是库真正导出的（只有 `createEditor`） | 同上，入口那一层 |
| 不许 `addEventListener('keydown' / 'pointerdown' / 'compositionstart')` | 输入层在库里；demo 自己接等于把 §6 又做一遍 |
| 不许自己 fetch `.wasm` / 胶水 | 资源定位是库的事（`assets`） |

**闸 4 的断言**（都在 `demo.spec.ts` 里）：

- `window.__heditor === undefined`、`window.createWorkerEditor === undefined`、
  `window.createEditor === undefined`（或读它抛旧 getter 的 `TypeError`）；
- `Object.keys(editor)` 不含 `auditFrame` / `markCheck` 这类诊断成员，读未知成员抛 `TypeError`；
- 用公开方法走一遍：`setText` → `text()` → `type` → `save()` → `undo`。

### 11.3 diag 的定位

`diag` 不是"公开但没人管"，而是 **debug 开关下的公开面**：只有 `createEditor({ debug: true })` 才有，否则访问 `editor.diag` 抛。探针一律带 `debug: true`，产品 demo 不带 —— "能不能依赖 diag"在代码里是显式的。

### 11.4 内部验证台不在此列

`web/tests/specs/` 与 `web/tests/page/` 是判据与门面（`debug=1` 的页面才有 `H` / `D`），
不在公开面检查范围内；`api_check.mjs` 只扫两个示例页与 `web/app`。

---

## 12. 构建：tsc 是硬依赖，缺了在 configure 期就报错

### 12.1 为什么不能等到链接

`--emit-tsd` 是**链接阶段**调 `tsc` 的（`tools/emscripten.py` 里：先找 `<emscripten>/node_modules/.bin/tsc`，再找 PATH，都没有就 `exit_with_error`）。这条链上有两个坑：

- **链接失败会留下未优化的 wasm**：实测 4.66 MB vs 4.02 MB（`-O3` 没跑完）。文件在那儿、大小也像回事，最容易被人拿去做性能账。
- 报错出现在"编译到 99%"的时候，而真正的原因（环境里缺 tsc）在第一条命令里就该说清。

⇒ 检查提前到 **configure**：找不到就 `FATAL_ERROR`，连构建目录都不生成。

### 12.2 CMake 里长什么样

`if(EMSCRIPTEN)` 里先找 tsc，再决定要不要配置：

- 先按文件在不在取 `<emscripten>/node_modules/.bin/tsc.cmd`（Windows）或 `tsc`（其它），
  没有才回落到 PATH；Windows 上命中的不是 `.cmd` / `.exe` / `.bat` 的一律当作没找到
  （npm 的 `.bin` 里同时有 POSIX shell 脚本，它在 Windows 上跑不起来）。
- 找不到就 `FATAL_ERROR` 并指向 `scripts/deps_tsc.ps1`，连构建目录都不生成。
- 版本从旁边 `typescript/package.json` 读（不去执行 `.cmd`），低于 5.0 报错；
  PATH 找到的没有 `package.json` 时版本记 unknown，只提示不拦。
- 链接选项用绝对路径 `--emit-tsd=${CMAKE_SOURCE_DIR}/web/types/wasm.gen.d.ts`：emcc 里是
  `os.path.join(dirname(js_target), filename)`，相对路径会拼到 `build/wasm/web/` 下。

native 构建不受影响（整段在 `if(EMSCRIPTEN)` 里）—— 单测与审计宿主不需要 tsc。

### 12.3 产物与入库

`web/types/wasm.gen.d.ts` **生成、不入库**（`.gitignore` 加 `web/types/*.gen.*`），理由与 `build/` 一样：它是 wasm 的镜像，入库只会让每次 diff 夹着十几 KB 机器文本。

代价：`tsc --noEmit` 依赖一次 wasm 构建。可接受 —— 库本来就要 wasm 才能跑；`gen_payloads.py --check` 与 `idl_check.mjs` 才是"不构建也能红"的那一档。

### 12.4 新机器

`scripts/deps_tsc.ps1` 把 TypeScript 装进 `.toolchain/emsdk/upstream/emscripten`：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\deps_tsc.ps1
```

版本默认 `5.6`，已装版本 >= 5.0 时幂等返回。装在那里是因为 emcc 的 `--emit-tsd` 只找
`<emscripten>/node_modules/.bin/tsc` 与 PATH，装进仓库自己的 `node_modules` 它看不见。

---

## 13. vite：库构建 + 开发服务器 + demo



### 13.1 目标

- `npm run build` → `dist/`：ESM（`heditor.mjs`）+ IIFE（`heditor.iife.js`，全局 `HEditor`）+
  `.d.ts`（`build:types`）+ Worker 壳（`heditor_worker.js`）；wasm 由 CMake 产出在
  `build/wasm/web/`，由库按 `assets` 在运行期定位，不进 bundle。
- `npm run dev` → 开发服务器：`index.html` / `multi.html` 直接跑 `web/app/main.ts`，改 `src/` 热更新。
- 示例页（`web/app/`）只走库的公开面（`createEditor`），不知道 wasm、胶水与命令表的存在。

三件事的边界要分清：**CMake 管 wasm 与它的声明**、**vite 管库与示例页**、**tsc 管类型检查**。
vite 不做类型检查（只擦除类型），所以 `npm run build` 之后必须再跑一次 `tsc --noEmit`。

### 13.2 目录

```
web/
  package.json        exports / types / files / sideEffects / private
  tsconfig.json       strict，noEmit（类型检查与构建分开）
  tsconfig.build.json 声明产物：src/index.ts -> dist/*.d.ts
  vite.lib.config.ts  库产物 -> dist/（ESM + IIFE）
  vite.config.ts      示例页（index.html / multi.html）-> dist-app/
  vite.worker.config.ts  src/transport/worker_main.ts -> dist/heditor_worker.js
  src/
    index.ts          唯一出口：createEditor 与契约类型
    editor.ts         Editor 实现（编排，不含 DOM 细节）
    guard.ts          公开面白名单 Proxy
    diag.ts           诊断面（debug 模式才挂上）
    types.ts          契约
    engine/           命令表（IDL）与 worker 通信
    host/             DOM 骨架、画布、滚动、剪贴板、几何换算
    input/            键盘、指针、拖选、输入法、连击
    transport/        素材定位与 Worker 壳
```

目录只列到职责这一层：具体有哪些文件去 `ls`，别在这里抄一份会过期的清单。

### 13.3 几条必须处理的约束

1. **资源定位**。库里不能靠 `?wasm=`（那是 demo 页的约定）。`assets` 选项 + 默认
   `new URL('./heditor.wasm', import.meta.url)`（ESM 下可用；IIFE 下不可用，必须显式给）。
   胶水仍由 `host.loadGlue` 加载（`importScripts` 或 `<script>`），**不需要** `-sEXPORT_ES6`。
2. **module worker 不支持 `importScripts`**。本版仍用 **classic worker + importScripts**，
   vite 用 `?worker&url` 拿 URL；要改 ESM 就得同时改 wasm 构建，那是另一笔。
3. **wasm 不进 bundle**。它由 Emscripten 构建、约 1 MB 起，打进 JS 会拖慢首屏解析；作为独立
   资源随包发布，`assets.wasm` 指过去。
4. **构建顺序**：`web/types/wasm.gen.d.ts` 由 **CMake 的 wasm 链接**产出 —— 所以
   `npm run build` 之前必须先跑一次 wasm 构建，否则类型检查读不到它。worker 壳的构建排在
   库产物（`build:lib`）之后：后者会清空 `dist/`，反过来会把 `heditor_worker.js` 擦掉。

### 13.4 示例页的外壳：组件与图标

示例页的顶部功能区与底部状态栏拆成一件组件一个文件（`web/app/ui/`）：

| 文件 | 管什么 |
| --- | --- |
| `types.ts` | 描述层：按钮 / 下拉框 / 竖排按钮列 / 组 / 页签 / 组件 / 外壳 |
| `icons.ts` | 按文件名取图标（`import.meta.glob('?raw')`，加一个图标不用改代码） |
| `button.ts` `choice.ts` `stack.ts` `group.ts` | 按钮、下拉框、竖排按钮列、若干排动作 + 组名 |
| `ribbon.ts` | 页签条与面板（全部面板都在 DOM 里，切页签只改一个类） |
| `statusbar.ts` | 底部状态栏（状态文字 + 缩放） |
| `find-panel.ts` | 查找替换面板（查找 / 替换输入、定位与替换按钮、命中计数） |
| `link-panel.ts` | 链接与书签面板（链接目标 / 文字、设定 / 取消 / 跟随、书签插入 / 删除 / 定位、书签列表与提示） |
| `outline-panel.ts` | 目录面板（按标题级别缩进、标题文本、页号；点击定位、刷新、空态） |
| `field-panel.ts` | 域面板（当前流提示、四类域插入、打印日期与文档属性上下文「应用并刷新域」、页码格式 / 起始页码与「应用页码」、域列表与缓存回显） |
| `chrome.ts` | 装配：摆位置、连回调、把 refresh 转发下去 |

两条约定：

- **刷新是重读回显，不是重建 DOM**。重建会丢焦点与按下态，而光标每移动一次都要刷一遍。
- **描述与渲染分开**。加一个按钮只改动作表（`main.ts`），不动 DOM 与事件 —— 动作表同时是
  "这一页能做什么"的清单，没有浏览器也能读。

图标是 `web/app/icons/*.svg`，一个图形一个文件，同一套画法：16×16 视窗、内容占 2..14、
描边 1.25（加粗那一个 2.2）、圆头圆角、一律不填充、颜色只有 `currentColor`。
统一口径不是洁癖 —— 一排图标里混着填充与细线时，总有几个看着比别的"重"，而那种不齐
在 16 px 上比在 40 px 上更明显。

---

## 15. 已知缺口

| 缺口 | 现状 |
| --- | --- |
| **多实例共享字体字节** | 每个实例各读一份字体，不共享 |

查找替换、插入图片、字符格式、运行期改页度量、双击选词、超链接、书签与目录锚点、域与页码
格式已经补齐，不再是缺口：`find` / `findNext` / `findPrev` / `replaceCurrent` / `replaceAll` /
`clearSearch`（见第 15.2 节）、`setLink` / `removeLink` / `linkAt` / `followLink` 与
`insertBookmark` / `removeBookmark` / `bookmarks` / `gotoBookmark`（见第 15.3 节）、
`insertField` / `fields` / `setFieldContext`（见第 15.6 节）、`pageNumbering` /
`setPageNumbering`（见第 15.7 节）、`insertImage` / `insertControl`、`format` / `paragraphFormat`、
`configure({ page })` 与输入层双击分别覆盖它们。公式插入只有模型与排版原子（`NodeKind::Formula`），
公开面还没有插入入口。

**剪贴板**：`copy()` / `cut()` / `paste()` 三个方法，加上键盘的 Ctrl+C / X / V。
做法见第 15.1 节。

**查找替换**：`find()` / `findNext()` / `findPrev()` / `replaceCurrent()` / `replaceAll()` /
`clearSearch()` 六个方法，加示例页「查找替换」面板。做法见第 15.2 节。

**超链接与书签**：`linkAt()` / `setLink()` / `removeLink()` / `followLink()` 与 `insertBookmark()` /
`removeBookmark()` / `bookmarks()` / `gotoBookmark()` 八个方法，加示例页「链接与书签」面板；
目录锚点复用 `outline()` 的起始流位置与页号，示例页已提供目录面板。做法见第 15.3 / 15.4 节。

**域**：`insertField()` / `fields()` / `setFieldContext()` 三个方法，加示例页「域」面板，
覆盖页码、总页数、打印日期与文档属性四类域。做法见第 15.6 节。

**页码格式与起始页码**：`pageNumbering()` / `setPageNumbering()` 两个方法，域面板内提供
格式与起始页码设置。做法见第 15.7 节。

### 15.1 剪贴板：一份片段，两条通道

片段是**结构**而不是文字：`doc::captureRange` 按区间取出来的是一串 `NodeSpec`（文本节点、
段落标记、控件、表格、图片、公式连同各自的记录），`doc::writeFragment` 把它写成一段自带
字符串表与字体表的 JSON。字体表与文档落盘同一份（PostScript 名 → 族名 → 文件名），
于是**跨实例、跨标签页**粘回来是同一段内容，不依赖节点号，也不依赖两边的字体装载顺序。

三条粒度规则，都是"宁可整块"：

- 端点落在控件内部 → 整块控件一起复制；
- **碰到表格的一部分就复制整张表** —— 行与格离开表格不是可粘贴的内容，而"半张表"没有
  可表达的形状；要支持"复制几格"得先有"按格裁剪一张表"的构造；
- 节与文档是外壳，不复制成节点，碰到就下沉一层，把内容提上来。

两条通道按数据从哪来分：

- `application/x-heditor-fragment` 给本编辑器：copy / cut 事件里写进 `clipboardData`
  （同线程传输，同步拿到载荷），Worker 传输拿不到事件的 DataTransfer，退到
  `navigator.clipboard.write` 的 `ClipboardItem`；
- `text/plain` 给别的应用：段落标记折成换行、表格格之间是制表符；反过来粘贴时按
  CRLF / CR / LF 拆段（`pastePlainText`）。

粘贴与删选区都是命令（自带重排与呈现），与打字同一条落点判定；**粘一次是一条事务**，
撤销一次就回到粘贴之前。块级元素（表格）进不了段落内部，粘贴时会在它前后各补一枚段落
标记，让它自成段 —— 已经落在段首 / 段尾时不补，免得凭空多出空段落。

判据：`doc_test` 里片段往返那一段（控件不被摊平、纯文本投影、写两遍字节相同、读回来再写一遍
字节相同、插进空文档后段数与文本都与来源相同、表格扩到整张表）；`clipboard` spec 覆盖文字、
段落标记、控件保真、剪切、外部纯文本、撤销、键盘、跨实例与空选区。


### 15.2 查找替换：命中来自引擎，高亮是瞬态覆盖层

命中口径（`src/core/engine/find_text.cpp`）：

- 只落在同一段的连续文字里：不跨段落标记、表格格边界、控件边界、行内原子（图片 / 公式）
  与制表符；区间两端是字符槽，不含控件括号占位。跨过这些位置的候选直接不成立，所以替换
  不会碰到结构位。
- 正文（含表格格）→ 页眉（首页 / 奇数 / 偶数）→ 页脚（同一顺序）按槽位逐条查；每处命中
  带槽位（与 `activeStorySlot()` 同一套）、流区间与起始页（页眉页脚取显示该变体的第一页）。
- 不区分大小写只折 ASCII 字母 A-Z（默认）；`matchCase: true` 按原样比较。非重叠扫描。

状态与高亮：引擎持有查找词、全部命中、当前命中与最近一次替换处数，命中按文档内容哈希、
模式与页眉页脚摘要缓存，文档或模式变了就重算、当前下标归 -1。高亮矩形用临时
`CaretResolver` 借对应流（正文 / 六个片段）的行盒算选区矩形；片段命中按变体铺到显示它的
每一页，连页跨带与选区同一条补法。覆盖层新增 `FindMatch` / `FindCurrent` 两层（在选区
之下），配色在 `EngineConfig::find_match_color` / `find_current_color`；只进导出瞬态，
不改页位图。

定位与替换：

- `find` 只算命中、高亮，不移动光标与选区；空串清掉状态。`findNext` / `findPrev` 选中命中
  并切到它所在的流（页眉页脚钉到显示该变体的页），到头绕回。
- `replaceCurrent` 把当前命中替换成一段文本并定位到下一处；`replaceAll` 按流批量替换，
  跨流的多处替换用 `MergeRun::Start / Continue` 并成一步撤销。替换文本经
  `nodesFromPlainText` 折节点（换行即段落标记），字符格式取命中起点的 run 格式、新段落
  标记继承原段落格式；被删除策略拒绝的命中跳过。一次替换就是一步撤销。

判据：`doc_test` [36] 覆盖纯匹配（跨段 / 跨控件 / 跨原子 / 制表符不命中、流位置、大小写）；
`find.spec` 覆盖引擎结果、边界与控件保真、导航切流、高亮像素与还原、替换当前 / 全部替换 /
跨流一步撤销与表单拒绝；`smoke.spec` 覆盖「查找替换」面板与公开面调用。示例页面板在
`web/app/ui/find-panel.ts`，图标 `find-replace.svg`。

### 15.3 超链接与书签：链接是字符标记，书签是零宽原子

超链接挂在字符标记上（`CharFormat::link`，三态：缺省继承、空串显式取消、非空为目标），
不新增容器节点：选中的文字设目标就是给这些文本节点加上链接标记，按两端切分文本节点与
字符格式同一条路；段落标记不挂链接，所以链接天然不跨段落，复制、查找与替换沿既有字符
标记路径走。`linkAt()` 把当前活动流里相邻同目标的文本节点合成一个区间，返回目标、文字
与流区间；光标停在链接末尾也算在其中。

- `setLink(target, text?)`：选区非空且不传 `text` 只改选区文字的链接标记；选区非空且给
  `text` 用 `text` 替换选区并带链接（一步撤销）；无选区且给 `text` 在落点插入带链接的文字；
  无选区且不给 `text` 改光标所在整段链接的目标。只在文档模式生效；目标非空且不含控制字符，
  `text` 不含换行或制表符；被拒时文档不动。
- `removeLink()`：清选区覆盖或光标所在整段链接的标记。
- `followLink()`：只跟文档内锚点（目标以 `#` 开头 → 按名字定位正文书签并切页/滚进视野）；
  外部 URL 由宿主用 `linkAt()` 读目标自行打开，引擎不替宿主开页面。
- 显示样式由编译映射派生：有效格式里链接目标非空且字色 / 下划线缺省时给主题蓝
  `rgb(5, 99, 193)` 与单下划线；显式字色与线型（含样式层给的）优先。链接不参与排版度量。

书签是 `NodeKind::Bookmark` 原子节点（载荷 `BookmarkSpec{name}`）：占一个流位置、零宽、
不参与断行、不产生字形，投影成 `InlineAtom::Bookmark`；名字非空且不含空白 / 控制字符，
正文里不允许重名。`insertBookmark(name)` 插在选区起点（不删选区）、光标落到书签之后；
`removeBookmark(name)` 删除节点并按流位置前移选区；`bookmarks()` 按流位置升序列出
`{name, pos, page}`；`gotoBookmark(name)` 切到正文流并把光标落到书签位置。书签只在正文流
里管理，但随文档序列化（键 `bm`）与剪贴板片段往返保留。目录锚点复用 `outline()`：
每个标题段的 `pos` 可直接交给 `setCaret`，`page` 用于目录面板显示。

**点击跟随**：按住 Ctrl/Cmd 单击链接文字，输入层把这一下交给宿主的 `clickLink`：落光标、
读 `linkAt`，是文档内 `#name` 就调引擎跟随（切页并把光标落到书签位置），是外部 URL 就回调
`EditorOptions.onExternalLink(target)`；非链接处等价普通落点。普通单击仍是落光标 / 选字，
不改文档、不触发 change。示例页把外部目标交给 `window.open`。

**书签标记**：覆盖层新增 `OverlayLayer::Bookmark`（在查找高亮与选区之间）。引擎按正文流里每
个书签的流位置，用 `CaretResolver` 的行盒算式取页号与页内矩形，画一条固定宽度的琥珀色竖条
（配色 `EngineConfig::bookmark_color`，默认 `Color{245,158,11,210}`）；标记只进覆盖层瞬态，
不改页位图、不占字位、不影响排版与打印。删除书签后覆盖层差集自动还原。示例页面板在书签
按钮下方列出 `bookmarks()` 的条目（名字 + 页号），点击定位、点「删除」移除。

判据：`doc_test` [30] / [37] 覆盖书签与链接标记的记录往返、合并 / 交集三态、文档哈希、
链接样式派生（默认蓝 / 单下划线 / 显式优先 / 空串取消）、序列化往返与零宽投影；
`shaping_test` [24] 覆盖书签零宽原子在排版里占一簇、不占宽、不改行高与无字形；
`link.spec` 覆盖链接编辑与拒绝、像素颜色与还原、书签全生命周期与跨页定位、锚点跟随、
落盘往返、Ctrl+单击跟随与外部回调、书签标记像素与还原、目录锚点；`smoke.spec` 覆盖
「链接与书签」面板（含列表定位 / 删除与外部跟随）与公开面八个方法。

### 15.4 目录面板：数据来自 outline，宿主只画列表

`web/app/ui/outline-panel.ts` 把 `outline()` 的条目画成按钮列表：按 `level` 缩进
（`8 + (level-1)×14` px）、左侧标题文本、右侧 `第 N 页`；点击条目走 `editor.setCaret(pos)`
（自带滚进视野），面板保持打开便于连续跳转；「刷新」重新读大纲，没有标题时显示空态提示。
示例页在「开始」页签新增「目录」组与大按钮（图标 `toc.svg`）。目录仍是宿主组件，引擎只提供
大纲数据与 `setCaret`。

判据：`outline.spec` 覆盖多级缩进、页号、跨页点击定位与滚动、空态与刷新；`smoke.spec`
覆盖 `toc-outline` 工具栏入口、条目定位与关闭。

### 15.5 工具条双排：宽组拆两排，行高预算不变

「开始」页签的字体组与段落组各拆成两排：字体上排是字体 / 字号 / 增大 / 减小 / 字间距，下排
是加粗、斜体、下划线、下划线样式、下划线颜色、删除线、上标、下标、字体颜色、字体背景；段落
上排是标题级别、行距、段后、制表位四个下拉，下排是四个对齐、两个列表、列表级别下拉、制表符
与减少 / 增加缩进按钮。

- `Group` 描述层允许两种写法：单排 `items: Item[]`（其余组不动），或分排 `rows: Item[][]`
  从上到下给出；两者在类型上互斥。
- `createGroup` 统一包一层 `.heditor-ribbon__rows` 排容器，每排是 `.heditor-ribbon__items`；
  `update` 仍转发到组内全部项，DOM 不重建。
- 行高预算仍是 56 像素：大按钮 54，两排小按钮 27 + 2 + 27；组名与分隔线位置不变，功能区高度
  不变。两排把字体组从约 600、段落组从约 660 收窄到 390 像素以内，1440 视口下整条「开始」
  页签不再溢出到视口外。

判据：`ui.spec`「字体与段落组各排两排」覆盖两排的项序、左对齐与不重叠、排高约 27、组高与
单排大按钮组一致、宽度不超过 390 像素、1440 视口无横向溢出，以及两排控件的真实点击生效；
原有「三个页签都是一行高」与 `smoke.spec` 工具条全景保持通过。

### 15.6 域：按页求值写缓存，缓存不进节点哈希

域是 `NodeKind::Field` 原子节点（载荷 `FieldSpec{kind, name, cache}`），四类：`pageNumber`、
`pageCount`、`printDate`、`docProperty`。模型与求值在 `src/core/doc/api/field_eval.h`
（`fieldValue` / `writeFieldCaches` / `isLayoutResult`）。缓存值不是内容：不进节点哈希，
`writeFieldCaches` 只做路径复制换 `cache`；`Session::adoptDerived` 按根指针判断是否换掉
当前修订，不压撤销栈、不清重做栈、不动状态代号。

域自己的字符格式挂在 `FieldSpec::marks`（可选字符样式 `style`），与文本 run 走同一条
解析链（段落默认 / 样式 / 直接格式），`SetFieldFormat` 位置映射恒等；`insertField` 用
`marksAtFlow` 接住插入点格式，`applyCharFormat` / `charFormatAtCaret` 把选区盖住的域纳入
修改与求交，`effectiveFormatAtJson` 读当前内容流并让域原子参与求交（工具栏回显一致）。

排版层把域投影成 `InlineAtom::Field` 原子：占一个流位置、按 `atom_text`（缓存值）在
`InlineObject::atom_style`（编译期解析好的字体/字号/字重/颜色/装饰）下量宽，`pageCount`
按四位 "0000" 预留宽度以免值变宽挤动版面；不贡献段内码点，行高按域自己的字号取。纯域段
（一段只有域、没有文本 run）走空内容分支，同样按域字号取行度量、按段落对齐算行起点
（原先硬编码左沿，居中 / 右对齐不动）。绘制层在 `drawAtomBox` 按当前页的页码设置与总页数
用 `FieldContext` 求值再逐字画字形，并支持斜体、上下标基线、高亮底纹、下划线 / 删除线与
字间距；片段里的 `pageNumber` 缓存取"显示该变体的各页里最宽的格式化页码文本"（按码点数
比较，同宽取靠后页；兼作宽度预留），正文里的按排版行盒所在页取。`evaluateFieldCaches` 在
每次 `relayout` 后扫域重算，最多 3 轮迭代：值变了就写回缓存、`refreshViews`、
`rebuildProjection`，并清空 `hf_` 让片段那一侧重建（缓存不进子树哈希，片段快路径判不出值
变了；片段重建判据另比 `field_cache_sig`——片段子树里域缓存的摘要——撤销恢复快照时缓存
已对而片段还可能留着旧文本），再排下一轮。

`insertField` 命令只在文档模式且当前流是页眉页脚时放行（正文拒绝），`docProperty` 要求
非空名字；一步撤销。`fieldsJson` 按文档顺序给出 `{kind, name, cache, slot}`，`slot` 与
`activeStorySlot()` 同口径。`setFieldContext(print_date, props_json)` 校验属性表 JSON
（必须是对象、值必须是字符串），非法时返回错误且状态不动；相同则空 `EditOutcome`；变了
重排并 `Present::Repaint`。页眉页脚片段文本投影（`headerFooter().headers[i].text`）按
码点穿插域缓存值，剪贴板纯文本片段同样用缓存值。

示例页在「开始」页签新增「域」组与大按钮（图标 `field.svg`），面板 `field-panel.ts`
按「插入到页眉 / 页脚 → 域显示的内容（由你填写） → 页码设置 → 已插入的域」分节：四类域
插入、「应用并刷新域」（维护已知属性映射整体提交，不冲掉之前设过的属性）、页码格式与
起始页码、「应用页码」以及域列表（种类、名字、缓存值、所在流）。

判据：`doc_test` [38] 覆盖四类域求值、缺失属性空串、`writeFieldCaches` 只改缓存且不动
节点号 / 哈希 / 其余字段、域占一个流位置、`captureRange` 纯文本投影，[15] / [26] 覆盖
域原子投影与装载，域记录 JSON 往返带字符格式；`shaping_test` [25] 覆盖域按缓存文本与
自己的字符格式占宽 / 24 磅撑高行高 / 总页数四位预留 / 纯域段居中算余量 / 样式字段进原子；
`field.spec` 覆盖页脚按页求值 / 绘制像素不同 / 一步撤销只退插入、页数变化缓存自动更新
与撤销恢复、打印日期与文档属性上下文更新 / 非法值拒绝 / 清空、面板插入与选区替换域原子、
纯域页脚居中与字号 / 加粗 / 颜色 / 下划线 / 高亮 / 斜体 / 字距读数与像素一致且逐次撤销；
`smoke.spec` 覆盖「域」面板（正文拒绝提示、上下文应用、关闭）与公开面三个方法。

### 15.7 页码格式与起始页码：第一节的 PageNumbering 进求值与绘制

模型早有 `PageNumbering{format, start, restart}`（`SectionSpec::numbering`，落盘键 `fmt` /
`start` / `restart` 用中文名），此前只存不生效。现在引擎把它接进求值与绘制：

- 纯函数（`section_spec.{h,cpp}`）：`pageNumberFormatKey` / `pageNumberFormatFromKey` 给对外
  键名 `arabic` / `romanUpper` / `romanLower` / `chinese`（与落盘中文名互不影响）；
  `pageNumberAt` 按 `restart ? start : 1` 起算、逐页加一；`formatPageNumber` 支持阿拉伯十进制、
  大小写罗马数字（标准减式写法，千位重复 M）、中文数字（十 / 十一 / 二十 / 一百零一 /
  一千零一十，超出 9999 退回阿拉伯数字）。
- `FieldContext` 增加 `page_format`；`fieldValue` 的 `pageNumber` 按 `formatPageNumber`
  格式化，`pageCount` 仍按阿拉伯数字。`evaluateFieldCaches` 按第一节的 `PageNumbering`
  求页码：正文域取所在页格式化值；片段域取显示该变体的各页里最宽的格式化文本（按码点数
  比较，同宽取靠后页）作为缓存与宽度预留。`RenderInput` 带当前 `PageNumbering`，
  `drawAtomBox` 按页号算数值后格式化逐字绘制。
- `EditorEngine::pageNumbering()` 读第一节 `numbering`；`setPageNumbering(format, start,
  restart)` 仅文档模式、`start` 限 1..9999、相同值无操作；走 `EditCommand::setPageNumbering`
  （`SetSectionSpec` 一步撤销），变了 `relayout()` 重排求值并 `Present::Repaint`。装载检查
  允许第一节 `numbering` 非默认，其余节仍要求默认（"按节页码设置尚未参与排版"）。
- 片段重建判据加入 `field_cache_sig`（片段子树里域缓存摘要）：撤销恢复快照时文档里的缓存
  已对，但片段整树哈希（不含缓存）不变，不比重算会留着旧文本。
- 公开面：`pageNumbering()` / `setPageNumbering(patch?)`，TS 类型 `PageNumberFormat` /
  `PageNumberingInfo` / `PageNumberingPatch`；wasm 导出 `pageNumberingJson` /
  `setPageNumbering`；域面板 `field-panel.ts` 增加格式下拉、起始页码输入与「应用页码」。

判据：`doc_test` [39] 覆盖格式键名往返、四类格式边界值（含罗马减式与中文零 / 十省写）、
`pageNumberAt` 的 `restart` 语义、`fieldValue` 按格式输出且 `pageCount` 不受格式影响，[30]
覆盖节记录页码字段往返；`numbering.spec` 覆盖小写罗马 + 起始 3 的缓存 / 页脚绘制像素差异 /
同值再设不算改动 / 一步撤销恢复、中文数字与 `restart=false` 忽略起始值且 `pageCount` 保持
阿拉伯数字、存盘往返保留设置并重新求值一致、域面板设置 / 列表与新缓存回显 / 非法起始值 0
被拒；`smoke.spec` 覆盖面板页码控件与公开面两个方法。

---

## 16. 开放问题

1. `open()` 的格式自辨够不够稳？"纯文本以 `{` 开头"会误判 —— 用 `format` 选项兜底。
2. `change` 是否也合批（连续输入）？倾向不合批（每次变更都要知道），但文档要写清
   "一次输入法提交可能产生一次 change"。
3. `payloads.json` 的粒度只到顶层键：嵌套对象在 `.d.ts` 里是 `Record<string, unknown>`。
   `sheet` / `table` 那几份嵌套是有形状的，要不要补一层 overlay，等真正用到 `diag` 的人出现再说。
4. `pk::checked` 在生产构建里也抛吗？倾向抛 —— 它是 bug，不是用户输入；但要在 wasm 边界
   留一条"抛出会被包成 JS 异常"的说明，别让宿主把它当成可恢复错误。
