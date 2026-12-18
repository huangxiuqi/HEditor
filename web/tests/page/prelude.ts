// 页面侧读数层：把公开面与诊断面摊平成判据要的形状。
//
// 为什么需要这一层：公开面给的是"库的语义"，而判据是按"扁平读数 + 全局流位置"写的 ——
// 光标要段号/偏移/页号/页内矩形一起读，选区要两端流位置（是数字，不是 Pos），缩放要
// 密度（设备像素 / 磅）而不是倍数。这些摊平属于"测试决定自己要看什么"，所以放在测试侧。
//
// 这一层是页面代码：由 esbuild 打成 dist/testapi.js 注入探针页，不在 Node 里执行。
// 与旧形态的差别只有一处 —— 它现在是真 TS，接受 tsc 检查；名字挂在 window.__T 上，
// 682 处判据才拿得到类型。代价是页面里多一个全局，因此它只能出现在带 debug=1 的探针页。
//
// 页面上的入口只有两个：示例页自己挂的 window.__demo（真实使用者的句柄），以及它的
// diag 属性 —— 后者需要页面带 debug=1 打开。

import type { Editor } from '../../src/types';

/**
 * 编辑那本账。字段表是引擎载荷 editStats 的镜像，权威来源是
 * src/core/engine/api/payload_schema.gen.h 的 edit_stats 命名空间。
 */
export interface EditStats {
  layoutRan: boolean;
  relaidLines: number;
  totalLines: number;
  relaidParagraphs: number;
  reusedParagraphs: number;
  suffixShifted: boolean;
  totalParagraphs: number;
  layoutWasFull: boolean;
  dirtyPageCount: number;
  tablesRelaid: number;
  repaintedPages: number;
  totalPages: number;
  windowPages: number;
  windowFirstPage: number;
  bandY0: number;
  bandY1: number;
  repaintedPixels: number;
  repaintedX: number;
  repaintedY: number;
  repaintedW: number;
  repaintedH: number;
  frameW: number;
  frameH: number;
  framePixels: number;
  layoutMs: number;
  rebuildCompileMs: number;
  rebuildReused: number;
  rebuildFlowMs: number;
  rebuildFlowPosMs: number;
  rebuildCopyMs: number;
  rebuildControlsMs: number;
  rebuildPath: number;
  rebuildReject: number;
  pageFpMs: number;
  paintMs: number;
  totalMs: number;
  caretFlow: number;
  glyphCount: number;
  missingGlyphCount: number;
  fontCacheHits: number;
  fontCacheMisses: number;
  fontStorageReads: number;
  fontStorageBytes: number;
  fontIoMs: number;
  fontResidentBytes: number;
  fontStorageFailures: number;
  fontStorageEofs: number;
  caretIndex: number;
  docCodepoints: number;
  wordCount: number;
  caretLineAff: number;
  selectionAnchor: number;
  selectionFocus: number;
  caretVertical: boolean;
  caretBlockReversed: boolean;
  caretPage: number;
  caretVisible: boolean;
  caretX: number;
  caretY: number;
  caretW: number;
  caretH: number;
  editMode: number;
  controlCount: number;
  caretControl: number;
  blockedEdits: number;
}

/**
 * 扁平光标：流位置 + 页号 + 页内插入点矩形 + 全文码点数。
 *
 * 全部取自 editStats 的快照，不经公开面的 caret()：读数前言必须同步，而公开面
 * 那批读方法已经是 Promise —— 改成异步之后，漏一个 await 就是"字段是 undefined
 * 而断言照过"。公开面的 caret() 本来就由这份快照拼成，读数一致。
 */
export interface Caret {
  flow: number;
  page: number;
  x: number;
  y: number;
  w: number;
  h: number;
  visible: boolean;
  docCodepoints: number;
}

/**
 * 一段反白矩形，磅坐标；page 是它落在第几页。
 */
export interface Rect {
  x: number;
  y: number;
  w: number;
  h: number;
  page: number;
}

/**
 * 扁平选区：判据比较的是全局流位置，公开面的 selection() 给的是两端 Pos。
 */
export interface Sel {
  anchor: number;
  focus: number;
  empty: boolean;
  rects: Rect[];
}

/**
 * 页度量，设备像素。
 */
export interface PagePx {
  w: number;
  h: number;
  gap: number;
}

/**
 * 窗口与可见页。滚动没动窗口时（还在余量内）两者会不一样，判据要能分别看。
 */
export interface ViewportInfo {
  engineFirst: number;
  engineCount: number;
  canvases: number;
  visible: { first: number; last: number };
}

/**
 * 帧在屏幕上占的那块矩形，与 Element 的几何接口同形，便于直接喂给 elementFromPoint。
 */
export interface FrameLike {
  width: number;
  height: number;
  getBoundingClientRect(): {
    left: number;
    top: number;
    right: number;
    bottom: number;
    width: number;
    height: number;
    x: number;
    y: number;
  };
  dispatchEvent(ev: Event): boolean;
}

/**
 * 按窗口坐标拼出的一整帧像素：宽 w、高 h，RGBA。
 */
export interface PixelFrame {
  w: number;
  h: number;
  data: Uint8ClampedArray;
}

/**
 * 结构快照里的一个块位：起点流位置与跨度。
 */
export interface BlockRef {
  flow: number;
  span: number;
}

/**
 * 结构快照里的一个格：逻辑网格坐标（0 基）与它占的块区间。
 */
export interface TableCell {
  row: number;
  col: number;
  rowSpan: number;
  colSpan: number;
  first: number;
  count: number;
}

/**
 * 结构快照里的一张表。
 */
export interface TableSnap {
  rows: number;
  cols: number;
  cells: TableCell[];
}

/**
 * docTree 的原始载荷。
 */
export interface DocTreeRaw {
  blocks: BlockRef[];
  tables: TableSnap[];
}

/**
 * 控件快照里的一项。rects 是它在各页上的矩形，i 是控制类控件的下标。
 *
 * ro 是只读标志，parent 是父控件的下标（嵌套控件的外层），顶层为 -1 或不出现。
 */
export interface ControlItem {
  i: number;
  kind: string;
  type: string;
  key: string;
  id: string;
  label: string;
  group: string;
  // text 是内容，ph 是提示（空控件上画的那一句），bo/bc 是两侧边界文本。
  text: string;
  ph: string;
  bo: string;
  bc: string;
  ro: boolean;
  req: boolean;
  fmt: string;
  du: number;
  glyphColor: [number, number, number, number];
  multi: boolean;
  free: boolean;
  flag: boolean;
  sel: string;
  selItems: string[];
  opts: [string, string][];
  depth: number;
  parent: number;
  // s/e 是内容区间的流位置；空控件给 -1/-1。
  s: number;
  e: number;
  rects: Rect[];
}

/**
 * 一对括号投影里的一枚：owner 是它归属的控件下标，side 是开（1）闭（0）。
 */
export interface BracketSlot {
  para: number;
  line: number;
  cp: number;
  // side: 0 = 不是括号（提示文字 / 行内原子），1 = 开，2 = 闭。
  side: number;
  // atom: 0 = 不是原子，1 = 图片，2 = 公式。括号的 side 不会为 0，
  //   所以 side 0 + atom 0 唯一地标识"空控件的提示文字那一枚槽"。
  atom: number;
  ro: boolean;
  owner: number;
  h: number;
  x: number;
}

/**
 * 两条渲染路径的逐字节对账结果。diff 为 0 表示两边一致，box 是差异像素的包围盒。
 */
export interface AuditDiff {
  diff: number;
  box?: [number, number, number, number];
  hover?: number;
}

/**
 * 增量排版与全量重排的逐字段对照。diff 为 0 表示两边一致。
 */
export interface AuditLayout {
  note: number;
  diff: number;
  glyphDiff: number;
  lineDiff: number;
  paraDiff: number;
  startsDiff: number;
  tableDiff: number;
  statsSame: boolean;
  first: unknown;
  glyphs: number;
  lines: number;
  paras: number;
  relaidParagraphs: number;
  relaidLines: number;
  layoutWasFull: boolean;
  curMs: number;
  fullMs: number;
}

/**
 * 帧自审的结果：屏幕上每一页画布的像素与引擎导出的那一帧逐点比。
 */
export interface SelfCheck {
  screenVsEngineDiffPx: number;
  // 没有差异时是 null（引擎只在 diff > 0 时给包围盒）。
  screenVsEngineDiffBox: [number, number, number, number] | null;
  framePx: [number, number];
  dpr: number;
  density: number;
  backend: string;
  window: { first: number; count: number; comparedPages: number };
  pages: { backing: [number, number]; cssSize: unknown; rectPx: unknown };
  pageCanvases: number;
  caret: { visible: boolean; flow: number; x: number; y: number; w: number; h: number; page: number };
  text: string;
  docCodepoints: number;
  repainted: { pages: number; pixels: number; w: number; h: number };
  diff: number;
  compared: number;
  missing: number;
  sizeBad: number;
  ratio: number;
}

/**
 * 段落标记自审：每个可编辑字段的段落标记都在它该在的流位置上。
 */
export interface MarkCheck {
  allOk: boolean;
  showBrackets: boolean;
  rows: unknown[];
}

/**
 * 拖选的实时状态（镜像 src/input/drag.ts 的 DragState）：拖动中诊断面靠它自述。
 */
export interface DragState {
  active: boolean;
  armed: boolean;
  moved: boolean;
  extends: number;
  autoScroll: boolean;
  x: number;
  y: number;
  scrollTop: number;
}

/**
 * 表格结构自审：diff 是各类问题的总数（0 表示结构与格线都自洽）。
 */
export interface TableAudit {
  diff: number;
  cells: number;
  emptyCell: number;
  badRange: number;
  overlap: number;
  noMark: number;
  badSpan: number;
  firstCell: number;
}

/**
 * 引擎侧的统计快照：字形/行/字体缓存这些记账。判据只读其中一部分字段。
 */
export interface Stats {
  pageCount: number;
  glyphCount: number;
  placedLines: number;
  clusters: number;
  faces: number;
  fontInstances: number;
  fontRunCount: number;
  missingGlyphCount: number;
  fontCacheHits: number;
  fontCacheMisses: number;
  density: number;
  [key: string]: number;
}

/**
 * 单页自审：diff 为 0 表示这一页的位图与从零光栅一致；w/h 是页位图尺寸。
 */
export interface AuditPage extends AuditDiff {
  w: number;
  h: number;
  page: number;
  cached: number;
}

/**
 * 命中测试给出的落点：position 是流位置，其余是命中认出来的东西（没有就不出现）。
 */
export interface HitResult {
  position: { flow: number; page?: number; x?: number; y?: number };
  // field 在载荷表里是必填的：-1 表示没落进任何控件（正文或原子）。
  //   其余带 ? 的是"认出来才出现"（payload_schema.gen.h 的 hit_test 标了 optional）。
  field: number;
  opt?: number;
  cellPara?: number;
  img?: number;
  gridCol?: number;
  gridRow?: number;
}

/**
 * 诊断面的测试侧视图。
 *
 * 公开契约里 diag 的方法返回 unknown（src/types.ts 的 Diag，不承诺跨版本稳定）。
 * 这里声明判据实际要用的形状 —— 与"测试决定自己要看什么"同一条立场：形状由测试钉住，
 * 引擎改载荷时该红的是判据，不是类型推断。
 */
export interface DiagProbe {
  editStats(): EditStats;
  stats(): Stats;
  simd(): { supported: boolean; probe: number[] };
  selectionRaw(): { anchor: number; focus: number; empty: boolean; rects: Rect[] };
  docTree(): DocTreeRaw;
  controls(): { mode: number; items: ControlItem[]; caret: number; count: number };
  bracketSlots(): BracketSlot[] | null;
  caretReport(): string;
  caretLive(): number;
  pagePx(): PagePx;
  pageCanvases(): number;
  pageMetrics(): { widthPt: number; heightPt: number; margins: { top: number; right: number; bottom: number; left: number } };
  pageCanvasList(): HTMLCanvasElement[];
  env(): { ua: string; url: string; dpr: number; heapMB: number };
  blitStats(): { ms: number; pages: number; px: number };
  dragState(): DragState | null;
  dragSettled(): Promise<void>;
  blockedEdits(): number;
  errors(): string[];
  focus(): void;
  startBlink(): void;
  stopBlink(): void;
  showCaret(on: boolean): Promise<unknown>;
  auditLayout(): AuditLayout;
  auditCompile(): { note: number; diff: number; paras: number; curMs: number; fullMs: number };
  auditBase(): AuditDiff | null;
  auditPage(page: number): AuditPage | null;
  auditFrame(): AuditDiff | null;
  auditTables(): TableAudit;
  auditControls(): AuditDiff | null;
  // 按坐标点一下（自动化用）：产品面不该用它替代 setCaret。
  clickAt(pt: { x: number; y: number }): Promise<void>;
  // 选中这个位置所在的那一格（格内任一个流位置）。
  selectCell(flow: number): Promise<void>;
  // 这一拍写了哪几页（格内编辑只该重画它盖住的那一页）。
  pagesWrittenThisFrame(): number[];
  markCheck(): MarkCheck | null;
  selfCheck(): SelfCheck;
  reloadFonts(mode?: string): Promise<{ mode: string; bytes: number }>;
  setFontCacheConfig(blockSize: number, blocks: number): Promise<unknown>;
  setViewportAnchor(first: number, count: number): Promise<EditStats | null>;
  removeControl(index: number, keepContent?: boolean): Promise<boolean>;
  hit(x: number, y: number): HitResult | null;
  controlAt(x: number, y: number): unknown;
  present(): void;
}

/**
 * 装载夹具的四种来源，返回的都是那一拍的账 —— 判据拿它当分母。
 */
export interface LoadApi {
  short(zoom?: number): Promise<EditStats>;
  long(zoom?: number): Promise<EditStats>;
  bulk(paras: number, chars: number, zoom?: number): Promise<EditStats>;
  form(variant: number, zoom?: number): Promise<EditStats>;
  sample(id: string, repeat?: number, zoom?: number): Promise<EditStats>;
  /**
   * 纯文本重置。只当命令用 —— 公开面的 setText 不返回账，需要分母时用 short / long / bulk。
   */
  text(t: string, repeat?: number): Promise<void>;
}

/**
 * 下拉的页面内工具。下拉不是原生 select —— 值是触发器上的字，选项在浮层里。
 */
export interface SelectApi {
  selected(act: string): string;
  value(act: string): string;
  pick(act: string, value: string | number): boolean;
}

declare global {
  interface Window {
    __demo: Editor;
    __demoA?: Editor;
    __demoB?: Editor;
    __samples?: {
      // 样例清单（id 顺序就是菜单里的顺序）。
      list: string[];
      run(id: string, opts?: { repeat?: number }): Promise<void>;
      // 样例是几十条命令搭出来的：等它整份落地再往下点。
      settled(): Promise<void>;
    };
    // 示例页自己的界面状态（保存提醒等）：探针读它那份开关，不读 DOM 上的痕迹。
    __demoState?: { unsavedPrompt?: boolean };
    // 旧宿主挂在 window 上的内部工厂：判据要验"它们已经不在了"，
    //   所以类型必须是可选的 unknown，读它不该被 tsc 当成错误。
    // 启动失败的原因（示例宿主写在 window 上）：错误面判据要读它。
    __demoStartError?: string;
    __heditor?: unknown;
    createWorkerEditor?: unknown;
    createEditor?: unknown;
  }
}

/**
 * 装配页面侧读数层。
 *
 * @returns 读数、装载、下拉三组工具，挂在 window.__T 上供判据调用
 */
export function installPrelude() {
  const H = window.__demo;
  const D = window.__demo.diag as unknown as DiagProbe;
  // 宿主骨架全部从公开面的 element 里找，不认页面容器叫什么 id ——
  //   .heditor-stage / .heditor-pages / .heditor-ime 是库自己造的（src/host/dom.ts 的
  //   ensureMarkup），外层容器是页面的，测试不该知道它叫 #ed。
  // 页面元素。找不到就当场抛：判据拿 null 只会得到一句"某个地方读了 null"，
  //   而缺元素本身才是要报的那件事。
  const EL = (sel: string): HTMLElement => {
    const el = H.element.querySelector(sel);
    if (!el) throw new Error('页面上没有这个元素：' + sel);
    return el as HTMLElement;
  };
  // 承接层：键盘与合成事件都落在这个 textarea 上。
  const IME = () => EL('.heditor-ime') as HTMLTextAreaElement;
  const MODES = ['document', 'form', 'readOnly'] as const;

  const CARET = (): Caret => {
    const st = (D.editStats() || {}) as Partial<EditStats>;
    return {
      flow: st.caretFlow!,
      page: st.caretPage!,
      x: st.caretX!,
      y: st.caretY!,
      w: st.caretW!,
      h: st.caretH!,
      visible: !!st.caretVisible,
      docCodepoints: st.docCodepoints!,
    };
  };

  const SEL = (): Sel => {
    const r = D.selectionRaw() || ({} as Partial<Sel>);
    return { anchor: r.anchor!, focus: r.focus!, empty: !!r.empty, rects: r.rects || [] };
  };

  // 设备像素比：主线程这个值与引擎上报的同源，读它不必过公开面。
  const DPR = (): number => D.env().dpr || 1;

  // 密度：设备像素 / 磅。按原始倍数折回来，不读 diag 的 density —— 那是 float32，
  //   末位差异会让压在字符边界上的采样点翻到另一侧（横扫判据会随机红一个点）。
  const ZOOM = (): number => H.config().zoom * (4 / 3) * DPR();

  // 一磅占多少 CSS 像素：密度除以 DPR。鼠标坐标与 DOM 覆盖物位置都用它，别拿 ZOOM 直接算。
  const CSSPT = (): number => ZOOM() / DPR();

  // 窗口与可见页：引擎装着的窗口来自 editStats，可见页按滚动位置与页步距算 ——
  //   滚动没动窗口时（还在余量内）两者会不一样，判据要能分别看。滚动在 .heditor-stage 上，
  //   它由库的骨架提供，不是页面的滚动容器。
  const VIEWPORT = (): ViewportInfo => {
    const px = D.pagePx();
    const st = (D.editStats() || {}) as Partial<EditStats>;
    const step = (px.h + px.gap) / DPR();
    const sc = EL('.heditor-stage');
    const top = sc ? sc.scrollTop : 0;
    const h = sc ? sc.clientHeight : 0;
    return {
      engineFirst: st.windowFirstPage!,
      engineCount: st.windowPages!,
      canvases: D.pageCanvases(),
      visible: {
        first: Math.floor(top / Math.max(step, 1)),
        last: Math.floor((top + Math.max(h - 1, 0)) / Math.max(step, 1)),
      },
    };
  };

  // 帧：窗口那一整块在屏幕上占的矩形（顶边是窗口首页的顶边）。
  //   库没有帧元素（帧是本轮页位图的读视图），可整条坐标链都是按"帧在屏幕上那块"建立的。
  //   宽高由页度量算：帧宽就是页宽，帧高就是窗口页数 x 步距（见引擎的 frameHeight）。
  const FRAME = (): FrameLike => {
    const pages = EL('.heditor-pages') as HTMLElement;
    const r = pages.getBoundingClientRect();
    const px = D.pagePx();
    const st = (D.editStats() || {}) as Partial<EditStats>;
    const dpr = DPR();
    const count = Math.max(1, st.windowPages!);
    const pixelH = count * (px.h + px.gap);
    const top = r.top + (st.windowFirstPage! * (px.h + px.gap)) / dpr;
    const width = px.w / dpr;
    const height = pixelH / dpr;
    return {
      width: px.w,
      height: pixelH,
      getBoundingClientRect() {
        return {
          left: r.left,
          top,
          right: r.left + width,
          bottom: top + height,
          width,
          height,
          x: r.left,
          y: top,
        };
      },
      dispatchEvent(ev: Event) {
        return pages.dispatchEvent(ev);
      },
    };
  };

  // 窗口像素：逐页从画布取，按"页号 x 步距"摆成与旧帧同形的一张。
  //   为什么不再有 PIX 之外的"帧"：引擎那条 frame 导出是"把页位图拼起来"的派生物 ——
  //   判据读它等于让被测对象自述。画布跨了 wasm 拷贝、Worker 传递、putImageData 三层，
  //   才是用户看见的那一层。判据按帧坐标写的（扫行、扫列、逐字节比），所以这里拼回同形，
  //   断言逻辑一个字不用改。页间隙填白：引擎导出图那一格填的是背景色，默认就是白。
  const PIX = async (): Promise<PixelFrame> => {
    // 呈现挂在 rAF 上：不等两帧读到的是上一拍。selfCheck 比"画布 vs 引擎页像素"时
    //   两边都旧，差额也是 0 —— 判据会假绿，所以这个等待不是保守，是必要条件。
    await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
    const px = D.pagePx();
    const st = (D.editStats() || {}) as Partial<EditStats>;
    const first = st.windowFirstPage! | 0;
    const step = px.h + px.gap;
    const count = Math.max(1, st.windowPages!);
    const w = px.w;
    const h = count * step;
    const out = new Uint8ClampedArray(w * h * 4).fill(255);
    const byPage: Record<string, HTMLCanvasElement> = {};
    const pagesEl = EL('.heditor-pages') as HTMLElement;
    for (const c of pagesEl.querySelectorAll('canvas')) {
      byPage[c.dataset.page as string] = c;
    }
    for (let p = first; p < first + count; ++p) {
      const el = byPage[p];
      if (!el) throw new Error('窗口内缺页画布：' + p);
      if (el.width !== w) throw new Error('页画布宽 ' + el.width + ' 与页度量 ' + w + ' 不一致');
      const t = document.createElement('canvas');
      t.width = el.width;
      t.height = el.height;
      const c2 = t.getContext('2d') as CanvasRenderingContext2D;
      c2.drawImage(el, 0, 0);
      const d = c2.getImageData(0, 0, el.width, el.height).data;
      const base = (p - first) * step;
      for (let y = 0; y < el.height && base + y < h; ++y) {
        out.set(d.subarray(y * w * 4, (y + 1) * w * 4), (base + y) * w * 4);
      }
    }
    return { w, h, data: out };
  };

  // 帧指纹（FNV-1a，只算 RGB）：回答"同一个状态重画一次，屏幕上是不是一个字都没变"。
  //   判据只比较两次取值是否相等，所以算法本身不必与任何引擎侧的口径一致。
  const PIXH = async (): Promise<number> => {
    const f = (await PIX()).data;
    let h = 2166136261;
    for (let i = 0; i + 3 < f.length; i += 4) {
      h ^= f[i];
      h = Math.imul(h, 16777619);
      h ^= f[i + 1];
      h = Math.imul(h, 16777619);
      h ^= f[i + 2];
      h = Math.imul(h, 16777619);
    }
    return h >>> 0;
  };

  // 输入一个字符串，交回这一拍的记账（判据要读重排段数 / 后缀平移）。
  const TYPE = async (s: string): Promise<EditStats | null> => {
    const ok = await H.type(s);
    return ok ? D.editStats() : null;
  };

  // 表格/表单里"标记亮蓝"的判据：蓝通道明显高于红、且足够亮。
  //   光标色 r=31 被排除 —— 判据要区分"标记墨迹"与"光标自己那一竖"。
  const markInk = (r: number, g: number, b: number): boolean => r > 45 && b - r > 60 && b > 140;

  // 整页的标记像素数：回答"标记到底画没画、画了多少"。
  const inkCount = async (): Promise<number> => {
    const f = (await PIX()).data;
    let n = 0;
    for (let i = 0; i + 3 < f.length; i += 4) {
      if (markInk(f[i], f[i + 1], f[i + 2])) ++n;
    }
    return n;
  };

  // 轮询到条件成立（毫秒上限，25ms 一步）。
  //   只在"异步宿主把命令走到引擎"这类真等待上用；确定的同步读数不许拿它兜。
  const until = async (fn: () => boolean | Promise<boolean>, ms = 1000): Promise<void> => {
    const n = Math.ceil(ms / 25);
    for (let i = 0; i < n; ++i) {
      if (await fn()) return;
      await new Promise((r) => setTimeout(r, 25));
    }
  };

  // 在页面上点某个"帧磅坐标"：走真实的 mousedown，就是用户点画布那条路。
  //   磅 → 帧像素（× zoom）→ 客户端像素（× CSS 缩放），两道换算缺一不可。
  const clickAtPt = async (
    xPt: number,
    yPt: number,
    mods?: { ctrlKey?: boolean; metaKey?: boolean },
  ): Promise<true> => {
    const cv = FRAME();
    const r = cv.getBoundingClientRect();
    const z = ZOOM();
    const x = r.left + (xPt * z) * (r.width / cv.width);
    const y = r.top + (yPt * z) * (r.height / cv.height);
    cv.dispatchEvent(new MouseEvent('mousedown', {
      clientX: x,
      clientY: y,
      bubbles: true,
      cancelable: true,
      button: 0,
      ctrlKey: !!mods?.ctrlKey,
      metaKey: !!mods?.metaKey,
    }));
    return true;
  };

  // 一步的取证：先画布自审、再引擎帧自审，最后取记账。
  //   顺序要紧：auditFrame 会把这一帧修成真值，放在 selfCheck 之前跑会顺带把上屏错误治好。
  const auditSnapshot = async (): Promise<{
    screen: number; screenBox: number[] | null; frame: number; frameBox: number[] | null;
    caretBox: number[]; repaint: SelfCheck['repainted']; caretCtrl: number;
    caretFlow: number; pages: number;
  }> => {
    const sc = await D.selfCheck();
    const au = await D.auditFrame();
    // auditFrame 给 null 说明引擎那边没能搭出对照组 —— 那是诊断面自己坏了，
    //   不是"帧一致"，所以不折算成 0。
    if (!au) throw new Error('auditFrame 返回 null：诊断面拿不到对照组');
    const st = D.editStats();
    const ct = D.controls();
    const c = CARET();
    return { screen: sc.screenVsEngineDiffPx, screenBox: sc.screenVsEngineDiffBox,
             frame: au.diff, frameBox: au.box ?? null,
             caretBox: [c.x, c.y, c.x + c.w, c.y + c.h],
             repaint: sc.repainted, caretCtrl: ct ? ct.caret : -1,
             caretFlow: c.flow, pages: st.repaintedPages };
  };

  // 造一张会跨页的表：3x3，第一格塞一段很长的文字，其余格空着。
  //   为什么用"一段长文字"而不是"多按几次回车"：要跨页，这一行必须比一整页还高，
  //   而多段要几十次往返 —— 一段长文字一次输入就够，折行会把它撑到一页以上。
  const buildCrossPageTable = async (text: string): Promise<void> => {
    await H.setText('首段');
    await H.setCaret(3);
    await H.flush();
    await H.insertTable({ rows: 3, cols: 3 });
    await H.flush();
    await H.type(text);
    await H.flush();
  };

  // 存盘/打开判据用的快照：帧指纹 + 正文 + 页数。
  //   取样前先停表并把光标钉在文首：闪烁相位与光标位置都会进指纹，
  //   不钉住的话"同一个文档"两次取样也读不到同一个值。
  const snapshot = async (): Promise<{ digest: string; text: string; pages: number }> => {
    D.stopBlink();
    await H.setCaret(1);
    D.present();
    await H.flush();
    return { digest: String(await PIXH()), text: await H.text(), pages: (await H.geometry()).pages };
  };

  // 页面的墨迹包围盒：只算"明显不是背景"的像素（阈值 120 排掉页框线，
  //   正文是深灰、框线是浅灰，只看深墨就只剩文字）。
  const inkBox = async (): Promise<{
    minx: number; miny: number; maxx: number; maxy: number;
    w: number; h: number; boxW: number; boxH: number;
    // total 是墨迹像素总数（密度），step 是连页下相邻两页的步距 ——
    //   判"第一页 / 最后一页有没有画出东西"要拿它当分界。
    total: number; step: number;
  }> => {
    const f = await PIX();
    let minx = 1e9, miny = 1e9, maxx = -1, maxy = -1, total = 0;
    for (let y = 0; y < f.h; ++y) {
      for (let x = 0; x < f.w; ++x) {
        const o = (y * f.w + x) * 4;
        if (f.data[o] < 120 && f.data[o + 1] < 120 && f.data[o + 2] < 120) {
          ++total;
          if (x < minx) minx = x;
          if (x > maxx) maxx = x;
          if (y < miny) miny = y;
          if (y > maxy) maxy = y;
        }
      }
    }
    const px = D.pagePx();
    return { minx, miny, maxx, maxy, w: f.w, h: f.h,
             boxW: maxx - minx + 1, boxH: maxy - miny + 1,
             total, step: px.h + px.gap };
  };

  // 打开一份夹具：走产品的"打开文件"这条唯一的路。
  //   竖排只可能从文档里来（宿主面没有"切换书写模式"的命令），所以这条路径是判据本身。
  const openFixture = async (name: string): Promise<void> => {
    await DOC_MODE();
    const res = await fetch('/assets/samples/fixtures/' + name, { cache: 'no-store' });
    if (!res.ok) throw new Error('夹具读取失败：' + name);
    await H.open(await res.text());
  };

  // 整页的墨迹与偏蓝像素计数。选区判据的尺子：偏蓝变多说明有东西被涂上去，
  //   墨迹基本不涨说明涂的是"洗"而不是"块"（两条各自只钉一件事，能独立翻红）。
  // firstPageOnly 只扫窗口里的第一页：判据比"同一页换了字体"时，
  //   把下面几页也算进来会让两边的分母跟着窗口变。
  const inkStats = async (firstPageOnly = false): Promise<{ ink: number; blue: number }> => {
    const F = await PIX();
    const f = F.data;
    const end = firstPageOnly ? Math.min(f.length, F.w * D.pagePx().h * 4) : f.length;
    let ink = 0, blue = 0;
    for (let i = 0; i + 3 < end; i += 4) {
      const r = f[i], g = f[i + 1], b = f[i + 2];
      if (r < 200 || g < 200 || b < 200) ++ink;
      if (b - r >= 8 && r >= 170) ++blue;
    }
    return { ink, blue };
  };

  // 反白之间有没有白缝：从第一条矩形顶部扫到第二条底部，逐行数"偏蓝"的像素。
  //
  //   取两条反白的公共 x 区间 —— 短的那一行不会让另一行的涂色越界。
  //   按字面盒画反白时，中间那段行距是一条纯白的横带，逐行计数当场掉到 0。
  const selSeamScan = async (): Promise<{
    inkRows: number; rows: number; least: number;
    x0: number; x1: number; y0: number; y1: number; z: number; n: number;
  }> => {
    await H.selectAll();
    await H.flush();
    const z = ZOOM();
    const r = SEL().rects;
    const a = r[0], b = r[1];
    const step = D.pagePx().h + D.pagePx().gap;
    const first = D.editStats().windowFirstPage;
    const F = await PIX();
    const f = F.data;
    const w = F.w;
    const x0 = Math.max(0, Math.floor(Math.max(a.x, b.x) * z));
    const x1 = Math.min(w, Math.ceil(Math.min(a.x + a.w, b.x + b.w) * z));
    const y0 = Math.floor(a.y * z);
    const y1 = Math.ceil((b.y + b.h) * z);
    const top = Math.floor((a.page - first) * step);
    let inkRows = 0, least = 1e9;
    for (let y = y0; y < y1; ++y) {
      let n = 0;
      for (let x = x0; x < x1; ++x) {
        const i = ((top + y) * w + x) * 4;
        if (f[i + 2] > f[i] + 20) ++n;
      }
      if (n > 0) ++inkRows;
      if (n < least) least = n;
    }
    return { inkRows, rows: y1 - y0, least, x0, x1, y0, y1, z, n: r.length };
  };

  // 光标所在位置那一个像素（RGBA）。判据用它钉"光标画没画、画的是什么颜色"。
  const caretPixel = async (): Promise<number[] | null> => {
    const F = await PIX();
    const f = F.data;
    const w = F.w, h = F.h;
    const cr = CARET();
    const x = cr.x + Math.max(0, Math.floor(cr.w / 2));
    const y = cr.y + Math.min(3, Math.max(0, cr.h - 1));
    if (!(x >= 0 && y >= 0 && x < w && y < h)) return null;
    const i = (y * w + x) * 4;
    return [f[i], f[i + 1], f[i + 2], f[i + 3]];
  };

  // 某条竖带里的标记像素数（磅坐标 [cx-10, cx-1]，全部落在控件左缘外侧）。
  //
  //   窗口是量出来的，不是按几何直觉估的：括号 pen_x = 左缘 - adv - gap，
  //   而 adv 随字号走（14pt 下约 4.2pt，加 1.5pt 的 gap ⇒ 左缘左侧约 6pt 起步）。
  //   取 [cx-4, cx+1] 会恰好差 1 像素没框住括号，断言红而画面其实是对的；
  //   上限取 cx-1 而不是 cx+2，是为了不碰前一个字段的右括号 ——
  //   那会让"非聚焦字段左缘应为空"这条假阳性。
  const inkCountAt = async (cxPt: number): Promise<number> => {
    const F = await PIX();
    const f = F.data;
    const fw = F.w;
    const z = ZOOM();
    const lo = Math.round((cxPt - 10) * z);
    const hi = Math.round((cxPt - 1) * z);
    let n = 0;
    for (let i = 0; i + 3 < f.length; i += 4) {
      const x = (i >> 2) % fw;
      if (x < lo || x > hi) continue;
      if (markInk(f[i], f[i + 1], f[i + 2])) ++n;
    }
    return n;
  };

  // 最后一簇墨迹的左右缘（设备像素）。
  //
  //   判据拿右缘比：左缘会随分组变化（字距一变，字与前一个字从"同一组"变成"两组"），
  //   拿一个会重组的东西当尺子量不出让位；右缘只跟"最后一个字画在哪"有关，是单调的。
  const lastInkSpan = async (): Promise<{ left: number; right: number }> => {
    const F = await PIX();
    const f = F.data;
    const W = F.w;
    const Hh = F.h;
    const at = (x: number, y: number): number[] => {
      const i = (y * W + x) * 4;
      return [f[i], f[i + 1], f[i + 2]];
    };
    const dark = (r: number, g: number, b: number): boolean => r < 120 && g < 120 && b < 120;
    const rows: number[] = [];
    for (let y = 0; y < Hh; ++y) {
      let n = 0;
      for (let x = 0; x < W; ++x) {
        const [r, g, b] = at(x, y);
        if (dark(r, g, b)) ++n;
      }
      rows.push(n);
    }
    // 行带：连续有墨的行。取第一条高度 > 4 的（跳过标尺/分隔线那种单像素带）。
    let s = -1;
    const bands: [number, number][] = [];
    for (let y = 0; y < Hh; ++y) {
      if (rows[y] > 0) {
        if (s < 0) s = y;
      } else if (s >= 0) {
        bands.push([s, y - 1]);
        s = -1;
      }
    }
    if (s >= 0) bands.push([s, Hh - 1]);
    const band = bands.find((g) => g[1] - g[0] > 4) || bands[0] || [0, 0];
    const xs: number[] = [];
    for (let x = 0; x < W; ++x) {
      let hit = false;
      for (let y = band[0]; y <= band[1]; ++y) {
        const [r, g, b] = at(x, y);
        if (dark(r, g, b)) {
          hit = true;
          break;
        }
      }
      if (hit) xs.push(x);
    }
    if (!xs.length) return { left: -1, right: -1 };
    // 从最右一列往回走，遇到 >3px 的空隙就停：得到的是"最后一组字"的左缘。
    let a = xs[xs.length - 1];
    let p = xs[xs.length - 1];
    for (let i = xs.length - 2; i >= 0; --i) {
      if (p - xs[i] > 3) break;
      a = xs[i];
      p = xs[i];
    }
    return { left: a, right: xs[xs.length - 1] };
  };

  // 段落码点数。不能用 .length：那是 UTF-16 码元数，星平面字符会与码点数不等。
  const CPLEN = async (i: number): Promise<number> => cplen(await H.paragraph(i));

  // 字符串的码点数。判据要把"文档里几个字"与源串对账，两边得用同一把尺子。
  const cplen = (s: string): number => Array.from(s).length;

  // 移动光标：引擎没动就交回 null —— "没动就不该重绘"是从这个 null 读出来的。
  const MOVE = async (n: number): Promise<EditStats | null> => {
    const before = D.caretLive();
    await H.moveCaret(n < 0 ? 'left' : 'right');
    return D.caretLive() === before ? null : D.editStats();
  };

  // 装载之后把焦点放回 IME 承接层：真实按键没有焦点一个都到不了输入层，
  //   而库不在装载时抢焦点（那是产品语义，不是缺陷）。四类装载都要补。
  const FOCUSED = async <T>(p: Promise<T>): Promise<T> => {
    const r = await p;
    D.focus();
    return r;
  };

  // 装载：全部走公开面。
  //   夹具 = 一份 .json 文档 + open()（用户"打开文件"就是这条路）；
  //   样例 = 页面上那组用公开方法搭出来的文档（见 app/samples/）；
  //   批量 = setText 的 repeat（压测用的就是它的产品语义）。
  //   返回的都是这一拍的账 —— 判据拿它当分母。
  const loaded = async (run: () => Promise<unknown>): Promise<EditStats> => {
    await run();
    return D.editStats();
  };

  // 换文档先回"文档模式"：只读/表单模式下 open 与编辑命令都会被策略拒掉（这是编辑策略的
  //   本意，不是缺陷），而"装载"这件事与当前模式无关。各 LOAD 自己按需要再切回去。
  const DOC_MODE = () => H.configure({ mode: 'document' });

  const LOAD: LoadApi = {
    // 短文档夹具：一段 14 磅正文（判据要"一页放得下"的那份）。
    short: (z) => FOCUSED(loaded(async () => {
      await DOC_MODE();
      const res = await fetch('/assets/samples/fixtures/scenario-6.json', { cache: 'no-store' });
      if (!res.ok) throw new Error('夹具读取失败：scenario-6');
      await H.open(await res.text());
      if (z !== undefined) await H.configure({ zoom: z });
    })),
    // 长文档：2000 段，用 setText 的 repeat 铺（与压测同一条产品语义）。
    long: (z) => FOCUSED(loaded(async () => {
      await DOC_MODE();
      await H.setText('患者主诉：反复心悸三天，加重一天。', { repeat: 2000 });
      if (z !== undefined) await H.configure({ zoom: z });
    })),
    // 批量：paras 段、每段 chars 个字。
    bulk: (paras, chars, z) => FOCUSED(loaded(async () => {
      await DOC_MODE();
      const one = '字'.repeat(Math.max(1, chars | 0));
      await H.setText(one, { repeat: Math.max(1, paras | 0) });
      if (z !== undefined) await H.configure({ zoom: z });
    })),
    // 表单夹具：四份 .json（区间与只读位都在文件里，不是靠"载入场景"造的）。
    //   打开之后切到表单模式：夹具只描述文档，模式是宿主的配置，两件事分开。
    form: (v, z) => FOCUSED(loaded(async () => {
      await DOC_MODE();
      const res = await fetch('/assets/samples/fixtures/form-' + (v | 0) + '.json',
                              { cache: 'no-store' });
      if (!res.ok) throw new Error('夹具读取失败：form-' + v);
      await H.open(await res.text());
      await H.configure({ mode: 'form' });
      if (z !== undefined) await H.configure({ zoom: z });
    })),
    // 页面上的样例：与菜单里点出来的是同一段代码。
    sample: (id, repeat, z) => FOCUSED(loaded(async () => {
      await DOC_MODE();
      await window.__samples!.run(id, repeat === undefined ? undefined : { repeat });
      if (z !== undefined) await H.configure({ zoom: z });
    })),
    text: (t, r) => FOCUSED(H.setText(t, { repeat: r })),
  };

  // 编辑模式：旧接口收 0/1/2，公开面收三个名字。
  const SET_MODE = (m: number) => H.configure({ mode: MODES[Number(m)] || 'document' });
  const SET_BRACKETS = (on: boolean) => H.configure({ showBrackets: !!on });
  const SET_DOTS = (on: boolean) => H.configure({ showControlDots: !!on });
  const UNDO_LIMIT = async (n: number) => (await H.configure({ undoLimit: Number(n) })).undoLimit;

  // 样式 setter 收的是"只给要改的字段"，configure 是整份替换，这里补全。
  //   交回这一拍的记账：判据要读它有没有引起重排 / 重画。
  const CARET_STYLE = async (s: Record<string, unknown>): Promise<EditStats> => {
    await H.configure({ caretStyle: Object.assign({}, H.config().caretStyle, s || {}) });
    return D.editStats();
  };

  const SEL_STYLE = async (s: Record<string, unknown>): Promise<EditStats> => {
    await H.configure({ selectionStyle: Object.assign({}, H.config().selectionStyle, s || {}) });
    return D.editStats();
  };

  const SELECT: SelectApi = {
    selected(act) {
      const t = document.querySelector(
        '.heditor-select[data-act="' + act + '"] .heditor-select__text',
      );
      return t ? t.textContent! : '';
    },
    value(act) {
      const el = document.querySelector('.heditor-select[data-act="' + act + '"]') as
        HTMLElement | null;
      return el ? el.dataset.value || '' : '';
    },
    pick(act, value) {
      const trig = document.querySelector('.heditor-select[data-act="' + act + '"]');
      if (!trig) throw new Error('没有这个下拉：' + act);
      trig.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, button: 0 }));
      const item = document.querySelector(
        '.heditor-select__item[data-value="' + String(value).replace(/"/g, '\\"') + '"]',
      );
      if (!item) throw new Error('下拉里没有这一项：' + act + ' = ' + value);
      item.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, button: 0 }));
      return true;
    },
  };

  return {
    H, D, EL, IME, MODES, CARET, SEL, DPR, ZOOM, CSSPT, VIEWPORT, FRAME, PIX, PIXH,
    TYPE, CPLEN, cplen, markInk, inkCount, inkCountAt, inkStats, inkBox, openFixture, snapshot, auditSnapshot, buildCrossPageTable, clickAtPt, until, caretPixel, selSeamScan, lastInkSpan, MOVE, FOCUSED, loaded, DOC_MODE, LOAD, SET_MODE, SET_BRACKETS, SET_DOTS,
    UNDO_LIMIT, CARET_STYLE, SEL_STYLE, SELECT,
  };
}

/**
 * 读数层的完整形状，由装配函数的返回值推出 —— 改实现时类型自动跟着走。
 */
export type Prelude = ReturnType<typeof installPrelude>;
