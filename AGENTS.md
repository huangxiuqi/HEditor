# AGENTS.md

本仓库对智能体与人类协作者的约定。改代码前请先读完「注释」一节，本仓库的注释有硬性格式要求。

项目名 **HEditor**。命名一律用这套（改名前叫 ced，别再用旧名）：
C++ 命名空间 `heditor`；CMake 工程 `HEditor`、target 前缀 `heditor_`、变量前缀 `HEDITOR_`；
wasm 产物 `heditor.js` / `heditor.wasm`（emscripten 工厂函数 `CreateHEditor`）；
示例页控制台 API `window.__demo`（编辑器实例；库本身只导出 `createEditor`）。

文档里的名词按层组织（模型层 / 编译层 / 排版层 / 编辑层），层与层同名不同物是设计使然。
对照表见 `docs/名词对照.md` —— 分不清"码点 / 簇 / 流位置 / run"时先查它。

## 注释

### C / C++

函数、结构体、类、成员（含常量）的声明处使用块注释：

```cpp
/**
 * 把 [from_para, to_para) 段排入 out，并返回结束时的续排状态。
 *
 * out 中 from_para 段之前的内容原样保留，本函数只做追加。
 *
 * @param state 第 from_para 段开始时的续排状态；传错不崩溃，但结果会与全量排版不一致
 * @param out   结果缓冲，返回前其 stats 会按段重算为整篇的汇总量
 * @return 第 to_para 段开始时的续排状态，可直接作为下一次续排的入参
 */
ReflowState layoutDocumentRange(FontLibrary& lib, /* ... */ LayoutResult* out);
```

行内与局部说明使用行注释（函数体内部一律用它）：

```cpp
// 间隙必须计入 slot 宽度，否则右括号会贴到相邻的字上
const float slot = bw + kControlBracketSlotGapPt;
```

**分节标签也按声明处处理**：在类、结构体或命名空间里给一族成员分组时，不要写裸标签
（`// 编辑`），写成一句简短的块注释，说明这一族是干什么的：

```cpp
/**
 * 编辑入口：坐标是 (段, 段内码点偏移)，落地前吸附到字素簇边界。
 */
bool insertTextUtf8(int para, size_t offset, const std::string& utf8);
```

**块注释一律多行**：写成 `/** 说明 */` 这种「单行块注释」既不是规范的行注释、
也不是规范的块注释，两边的读者都会误判它的用途。单行说明用 `//`；
需要块注释的地方（声明处）展开成三行 —— `/**`、` * 说明`、` */`。

### JavaScript / TypeScript

顶层函数与导出对象的方法使用 JSDoc；函数内的局部变量与行内说明用 `//`。
同样禁用 markdown 记号与 emoji，同样不写单行块注释（`/** 说明 */` 要展开成三行）。
TypeScript 与 JS 同一套要求：`web/src/**/*.ts` 里的 JSDoc 会原样进 `dist/*.d.ts`，
写坏了直接给使用者看。

**方法必须标参数与返回值**：有参数就有 `@param 名字 一句话`，有返回值就有 `@returns`。
每条注释块与上一个成员之间空一行 —— 整段挨着写，读起来是一堵墙而不是一份清单。
接口与类型里的数据成员不强制逐条写（那层的说明在 `web/src/types.ts` 的契约里，
逐字段复述类型只会变成噪音）。

判据：`node scripts/check_docs.mjs`（在 `npm run check` 里）。它按 AST 判，不看措辞 ——
漏一个 `@param`、少一个空行、方法没有 JSDoc，都会报出文件与行号。

```js
/**
 * 把引擎帧贴到画布。
 * @param {Uint8ClampedArray} px 整帧 RGBA 像素
 * @param {number} w 帧宽（设备像素）
 * @returns {boolean} 是否真的写入了画布
 */
function blitFrame(px, w) {}
```

### 内容要求

- 只写「为什么」与「约束」，不复述代码在做什么；签名已能表达的不要写。
- 简洁。块注释通常一到四行，行内注释一行；超出就拆分或删减。
- 篇幅硬上限：普通块注释不超过 12 行，文件头不超过 20 行，注释行不超过 100 列。
- 禁用 markdown 记号：`**粗体**`、`## 标题`、`- 列表`、反引号包裹。
  引用代码符号时直接写名字。
- 禁用 emoji 与装饰符号：星号标记、对勾、警告符、`───`、`═══` 之类的分隔线。
- **不写编号列表**：不用 `①②③`，也不用行首的 `1)`、`(1)`、`一、`。
  分点写成文字句子，用分号或顿号串联；确需分点时让每点各自成句。
  例外：测试分节标题里的 `[8]`、`(b2)` 这类是交叉引用的锚点，保留。
- **不写口语与俚语**：坑、兜底、顺手、悄悄、搞混、白做、硬塞 之类，
  换成技术说法（「失败点」「保证」「顺带」「静默」「混淆」「无谓重画」）。
- 禁止变更历史与流水账：不写「原来……后来改成……」「第一版是这么写的」
  「实测命中过」，也不写谁在什么时候发现了什么。
  需要保留的教训写成结论句，例如：
  写「括号占位必须计入 advance，否则括号会压在正文上」，
  不写「以前这里忘了算占位，所以括号压字」。
- 行宽不超过 100 列。
- 新增代码一律遵守；改动已有文件时就近把该文件的注释改为合规写法。

## 判据的分工

**native 只写计算类判据**：模型层、排版、编译、序列化 —— 输入一份数据，输出一份数据，
结论与宿主无关。

**用户操作与画布呈现一律以浏览器侧为准**，native 不下结论：键盘与指针事件、坐标换算
（clientX 到磅）、滚动与视口、脏区重贴、设备像素比与缩放下的落点、IME、光标与反白上屏。
这些在 native 上跑得通只证明光栅函数往 Bitmap 里写了字节 —— 从字节到画布还隔着 wasm 边界
拷贝、Worker 往返、putImageData 与视口换算、主画布合成四层，每层都能让"引擎说画了"变成
"屏幕上没动"。

判断一条断言该写在哪：**换个 DPR、换个缩放倍数、换个滚动位置，结论会不会变？** 会变就是
交互类，只能写在 `web/tests/specs/`。native 判据的密度恒为 1.5，碰不到这些取值。

引用判据的结论时要说清它验的是哪一层。**native 绿不能用来反驳交互类问题。**

**判据与页面之间只有一条边界**：`probe.run(fn, arg)`。页面侧代码写在函数体里，参数走第二
实参，返回值由 `tests/page/` 的类型站住；不写源码字符串（`read` / `ev` 已删除），也不把值
拼进代码。函数体在页面里重建，外部作用域一概不可见 —— 能用的名字只有 `window.__T` 装出来
的那一批（`H` / `D` / `CARET` / `LOAD` / `at` …）。改了 `tests/page/` 要 `npm run build:testapi`
（`pretest` 已带）。没有 `debug=1` 的页面没有门面，那里的判据只能碰 `window.__demo` 与
`Q` / `QA`。

这条有机械保证：`scripts/check_native_tests.mjs`（在 `npm run check` 里）扫 `tests/`，
命中读帧像素、光栅入口、事件模拟的断言当场红，豁免表已清空，不设存量。native 侧要验
"画了没有"时，改问数据层：页位图自审（`auditPageJson` 的 `diff:0` = 缓存页 == 当前状态
从零光栅）、排版自审（`auditLayoutJson` 的增量与全量逐字段一致）、`PlacedRow.cont_top/cont_bottom` 这类标志。

浏览器侧读像素优先读**页画布**（用户看得见的那一层），不是引擎导出的窗口帧（那只是一份自述）。
判据要按窗口坐标扫像素时，在测试侧从页画布拼（`web/tests/page/prelude.ts` 的 PIX），
不向引擎要一份拼好的。
需要证明"画布就是引擎当前输出"时同时断 `selfCheck().screenVsEngineDiffPx === 0`；
呈现挂在 rAF 上，读画布前先等两帧，否则两边都旧、差额也是 0。

## 格式化

代码格式由 clang-format 统一，配置在仓库根目录的 `.clang-format`：基准取 Google 家族风格
（WebRTC / Chromium / Skia 同系），仅在与既有代码冲突处显式覆盖并注明理由（4 空格缩进、
100 列、指针靠左、注释与字符串不重排、include 分组保持原样）。

- 就地格式化：`powershell -ExecutionPolicy Bypass -File scripts\format.ps1`
- 只检查（有差异则退出码 1，可用于提交前把关）：
  `powershell -ExecutionPolicy Bypass -File scripts\format.ps1 -Check`
- 交给别人评审前先跑一次格式化；`.clang-format-ignore` 已排除 third_party / .toolchain /
  build / out，脚本本身也只扫 src 与 tests。

## 构建与验证

- 源码依赖（HarfBuzz submodule，钉 tag + 稀疏检出只留 `src/`）：
  `powershell -ExecutionPolicy Bypass -File scripts\deps_init.ps1`
  —— 它会执行 git 写入命令（submodule add / fetch / checkout），按需运行并在跑完后提交 `.gitmodules` 与 gitlink。
- 依赖归路（源码走 submodule、Skia 走脚本化归档）与判断标准见 `docs/依赖与工具链管理.md`。
  本工程不使用包管理器：唯一的非源码依赖面（native 侧的成品库）目前是空集。
- **Skia 的版本是钉住的**，唯一来源 `scripts/skia_rev.ps1`（commit + 根 `BUILD.gn` 的
  blob 哈希）。源码与六个外部依赖由 `scripts/skia_fetch.ps1` 取，那是**唯一的取数入口**
  （只依赖 curl 与 tar，不需要 gn / ninja / emsdk）；`build_skia_wasm.ps1` 与
  `build_skia_native.ps1` 发现树不是这一版都会先调它。要换版本就改那三个常量、重取、
  再把两套库与全部断言重跑一遍。不要绕过它手工换一棵树 —— native 与 wasm 的库必须出自
  同一棵树，否则宏与实现会悄悄分叉且不报错。
- 预设写在 `CMakePresets.json`：`native` / `native-debug` / `wasm` / `wasm-debug`。
  两套都要 `.toolchain` 下的工具链（emsdk / gn / ninja），换机器先跑
  `powershell -ExecutionPolicy Bypass -File scripts\toolchain_init.ps1`：ninja 与 emsdk
  由它下载并校验，gn 只校验版本（那一份没有可下载的制品，见 `docs/依赖与工具链管理.md` 5.2）。
  想连 Skia 源码一起取：给同一个脚本加 `-WithSkia`（否则那步跳过，构建脚本会自己补）。
  `native` 还需要 MSVC 环境与 x64 版 Skia 静态库（`scripts\build_skia_native.ps1`，产物
  `.toolchain/skia/.../out/win-x64/skia.lib`；首次跑会先取那 80 MB 源码）。MSVC 环境由
  `.\scripts\msvc_env.ps1` 进：
  它用 vswhere 找到 VS 实例，再调微软自己的 `Enter-VsDevShell`
  （`Common7\Tools\Microsoft.VisualStudio.DevShell.dll`）—— 跟开始菜单那个
  「Developer PowerShell for VS 2022」是同一件事，环境由 VS 自己算，仓库里没有一个版本号目录。
  **不需要也不再有 `CMakeUserPresets.json`。**
- 原生：`cmake --workflow --preset native`（配置 + 构建 + 跑功能判据，三份并行）。
  只要构建 `cmake --build --preset native`；只要单测 `ctest --preset native`
  （三份并行）。耗时比值判据不在这轮里：改完排版或光栅单独跑
  `ctest --preset native-perf`，它带 RUN_SERIAL，跑的时候机器上不该有别的活。
- WASM：`cmake --workflow --preset wasm`（工具链取仓库内的 `.toolchain/emsdk`）。
- 原生侧只构建判据，不出图也不做交互模拟 —— 呈现与操作看浏览器（见「判据的分工」）。
- 浏览器端测试（Playwright，TS）：`cd web && npm test`。默认跑 Vite 源码直连，
  改一行就能测，只有 Worker 壳需要预先构建（`pretest` 会做，不到一秒）；
  `npm run test:dist` 跑构建产物，那是验收基准。配置在 `web/playwright.config.ts`
  与 `web/tests/support/config.ts`，判据在 `web/tests/specs/`，性能判据在 `web/tests/perf/`。
  **trace 默认关**：它给每个 test 持续截图并抓 DOM 快照，实测让全部用例的耗时之和从
  180 s 涨到 298 s。失败时仍有截图、报错与附件，要回放就设 `HEDITOR_TEST_TRACE=1` 重跑。
  并行度默认 4（本机四个物理核）；六 worker 更慢，而且会把负载敏感的判据顶红。
  性能判据单独一条命令：`npm run test:perf`（源码直连）或 `npm run test:dist:perf`
  （构建产物，先跑过一次 `test:dist`），单 worker 独占。
  **判据文件按功能域建，不按交付批次建**：一个域一份 spec，域内用 `describe` 分节。
  新功能加进所属域；修缺陷也加进引入它的那个域，判据钉住缺陷的后果。不建 `feature` /
  `fixes` / `misc` 这类按时间或批次命名的文件 —— 否则同一个域保证什么要跨几份文件拼，
  旧批次也永远不会再增补。唯一的例外是编辑面：一份太大，按 `edit-*` 切成七片，
  分片按语义划，同样不按时间划。
  判据按功能域分在 `web/tests/specs/`（33 份 spec）：`demo` / `multi` / `samples` / `app` /
  `smoke` 覆盖示例页与宿主；`input` / `error` / `diag` / `stress` 覆盖输入、错误与诊断；
  `edit-*` 七份覆盖编辑面（基准与键盘、表单控件、边界归属、边界总覆盖、长文档与连页增量、
  字体按需读、选区与样式）；`format` / `insert` / `table` / `merged` / `image` / `menu` /
  `props` / `clipboard` / `header-footer` 覆盖格式、插入、表格、图片、菜单、属性面板、
  剪贴板与页眉页脚；`view` / `geometry` / `layout` / `render` / `vertical` / `fonts` /
  `saveload` / `ui` 覆盖视图、几何、排版、渲染、竖排、字体、存盘与界面组件。用例与断言数
  以目录为准，不在本文抄录。
- 两个宿主的分工（详见 `docs/架构总览.md` 第七节）：wasm 是交付物，
  native 只做验证宿主，承担三套断言与内存布局诊断。据此有三条规则：
  **新功能不得只在 native 上实现**，否则它从宿主变成了第二个产品；
  逐像素判据只在同一构建内算数（native 与 wasm 的编译器、SIMD 与 CPU 路径不同），
  线上那一侧仍以浏览器端测试为准；
  光栅只有一个实现 `bitmap_skia.cpp`，两侧都链接它 —— 不要再引入第二个后端，
  跨后端像素比较没有判据意义。
- 注释合规检查：`python scripts/lint_comments.py`（加 `-v` 打印违规原文；违规则退出码 1）。
  扫描 src 与 tests 的 C/C++、scripts 的 .mjs、web 根下的 .js/.ts、web/src 与 web/app 下的 .ts；
  `cd web && npm run check` 里也调它，所以前端那一侧漏不过去 —— 示例页的 web/app 也在里面。
  **违规数必须为 0，不设基线**：新写的注释一旦违规就当场改掉，不要把它记成"基线"留到以后。
  基线这种记账法只会让数字慢慢往上爬 —— 本项目就这么积到过 147 处，最后要一次性清掉。
  共 13 条规则，写在脚本文件头：反引号、装饰分隔线、markdown 强调、流水账用语、
  口语人称、行首列表符号、行宽、块长、声明处必须是块注释、编号列表记号、口语俚语、
  单行块注释、悬空块注释。
- 文档齐不齐另有两份判据（管"有没有"，不管措辞）：
  `node scripts/check_docs.mjs` 按 AST 查 TS 的方法有没有 JSDoc 与 `@param` / `@returns`、
  注释块与上一个成员之间有没有空行（web/src 与 web/app 都扫；**在 `npm run check` 里，当前 0 问题**）。
  `python scripts/check_docs_cpp.py` 查 C++ 头文件：类/结构体成员与命名空间层函数的块注释、
  块与上一条声明之间空一行、公开函数的 `@param` / `@return`、以及"有块又写行尾注释"；
  私有段只要求块注释（内部实现的参数说明写在正文里）。
  **它也在 `npm run check` 里，当前 0 处**（扫描 src 下全部头文件）。判据里刻意不查的几类：
  `*.gen.h`（注释会被下一次生成覆盖）、`= default` / `= delete`、运算符重载、多行续行。
- 改动排版或光栅后，除了单测还要跑浏览器端测试：`stress` 与 `edit` 带像素级与帧自审判据。
- ★ **构建是否成功要看日志里的 `exit=` 行，不能看外层命令的退出码**。用
  `& powershell -File build_*.ps1 *> $log` 包装时，`$LASTEXITCODE` 之后只要再执行任何
  命令（包括写日志的 `Add-Content`）就会被覆盖，于是构建失败也显示成功 ——
  这个坑真实发生过一次，把一次编译失败当成了通过。包装时读完就 `exit $code` 把它传出去；
  直接看日志时以 `exit=0`（且没有"构建失败"与 `error` 行）为准，并且**核对产物时间戳**，
  因为"什么都没编"与"编对了"在输出上长得一样。
- ★ **新加构建 target 必须调 `heditor_target_flags(<tgt>)`**。它按 target 下发 `/utf-8`，
  而源码**都不带 BOM**，所以漏掉它的症状是"中文注释那一行报语法错"
  （C2143 / C2628 / C2059），并且**只在 MSVC 上出现** —— wasm 侧（clang）默认按 UTF-8 读，
  不会报错，于是错误看起来像"native 独有的怪问题"。新增 target 后按
  `grep -c "add_library(<tgt>\|add_executable(<tgt>"` 与 `grep -c "heditor_target_flags(<tgt>)"`
  各应为 1。
- ★ **样例文档归宿主（`web/app/samples/`），装配归测试（`tests/fixtures/`）**：
  演示页那几份文档全部由公开方法搭出来（`setText` / `insertControl` / `insertTable` /
  `paragraphFormat`），判据按编号跑同一段代码（`window.__samples`）。C++ 侧没有"载入场景 N"
  这类入口，也没有样例正文 —— wasm 只链 `heditor_core`。
  判据要一份结构固定的文档时，用 `assets/samples/fixtures/*.json` + `open()`（与用户打开文件
  同一条路）；`tests/fixtures/doc_fixtures.h` 只放"块流 → 修订"的装配，只进测试二进制。
- 比对 git 里的文件与工作区文件时**不要用 md5**：本机 `core.autocrlf=true`，
  工作区是 CRLF 检出，每个换行比 blob 多一字节；要比就比 git 对象标识
  （`git rev-parse HEAD:<path>`），或者给 diff 加 `--strip-trailing-cr`。

## 设计与实现准则

### 方案先有依据

出一个设计方案之前先查资料：最新实践、成熟项目怎么做的、有没有现成的标准或协议。
**不凭记忆下结论**——记忆里的做法可能已经过时，也可能只适用于别的语境。
查到的依据要写进文档（谁怎么做、为什么适用或不适用），后来人才能复核，
而不是只看到一个结论。

### 简单直接优先

默认选最简单、最直接、最易读的实现。设计模式与抽象不是目标：
只有它们确实减少复杂度、消除有意义的重复、或稳定一条边界时才引入。
为"以后可能要扩展"预留的层，往往在需求明确之前就已经腐烂。

### 类与文件

类要做出高内聚低耦合的单元。文件按职责合理拆分，不要出现巨长的文件——
如果已经没法一眼说出这个文件负责什么，那就是该拆了。

### 函数粒度

函数表达一个完整且清晰的职责即可，**不要为了缩短行数而切碎**：
拆成几段、每段只有一个调用点、名字还得靠注释解释，比原来更难读。
函数体内部那些只做一件小事的逻辑，保持内联反而更清楚。

### 动词分工

删东西有五个动词，它们编码的是"哪一层、删什么"，不是同义词：

| 动词 | 含义 | 出现的层 |
| --- | --- | --- |
| `erase` | 按范围拆；调用方保证区间合法 | 引擎的删除原语（`eraseOnTree` / `eraseFlowSteps` / `eraseCellContents`）；容器（`Text::erase` / `PageCache::erase`，与 STL 的 erase/clear 同义） |
| `delete` | 用户看得见的删除命令 | 引擎公开面（`deleteForward` / `deleteSelection`）与 wasm 导出 |
| `remove` | 删一个结构单元（控件、行、列、表、标记） | `doc::removeRow` 产步骤；`EditCommand::removeControl` / `removeTableRow` |
| `clear` | 把状态或容器复位成空，不删结构 | 光标状态、脏标记、缓存 |
| `drop` | 放掉一个登记（图片资源、拖放标记） | 宿主登记与瞬态 |

新加函数先问"它在哪一层、删的是什么"再挑动词。同一层里同一个意思不要出现第二个动词；
`removeRow`（`doc::` 产 `TableSteps`）与 `removeTableRow`（引擎命令）不是重复，是两层。

### 不留占位与伪成功

不提交占位实现、空壳、或伪造的成功路径。典型形态是恒真的返回值、
打印"完成"却什么都没做、用 TODO 撑着的主流程、把未实现的分支接到一条看似正常的返回上。
这些东西比"还没做"更危险：调用方会以为自己拿到了结果。

暂不实现的能力，要么只声明清楚的接口（签名、语义、失败方式），
要么显式返回可识别的"不支持"错误（错误码、异常，或断言级别的拒绝），
让它在第一次被用到时立刻暴露，而不是悄悄给出错误答案。

## 硬性约束

- git 写命令可用（add / commit / branch / merge / rebase）；没要求就不主动提交，改动留在
  工作区并说明改了哪些文件、为什么。
- `git stash` 禁止（会损坏仓库）；`reset --hard` / `push --force` 与改写历史先问；不动
  `.git` 目录。
- `.workbuddy/memory/` 是项目工作日志，只追加、不覆盖。
