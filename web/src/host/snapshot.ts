// 主线程上那份引擎状态的唯一副本：Worker 每推一条状态就整份换掉。
//
// 为什么必须有一份而不能每次现问：有三处在同步栈里。方向键的 keydown 要在
//   preventDefault 之前知道是不是竖排文档；IME 摆位与滚动跟随按光标矩形定位；
//   变更事件的 text 是同步属性。一次 await 往返（约 0.2 ms）之后浏览器已经滚过或
//   挪过光标，那些判断就都做在旧位置上。
//
// 除此之外的读一律走 EngineLink.fresh（现问引擎）。字段表本身由
//   scripts/idl_check.mjs 与 Worker 侧的 sendState 对账：多一个少一个都会被报出来。

/**
 * 引擎这一拍推给宿主的状态。
 *
 * 只有真正在同步栈里被读的字段留在这里，每一条都附了消费方 —— 没有消费方的字段
 *   应该删掉，而不是"先推着"。消息封套（t / ts / label / changed）不属于状态：
 *   它们是这一条消息自己的属性。
 */
export interface HostSnapshot {
  /**
   * 编辑账（editStats）。光标矩形、窗口、选区两端、总页数都在里面。
   */
  stats: any;

  /**
   * 页度量与窗口（设备像素）。指针落点与 rAF 里的页布局要当场算。
   */
  geom: any;

  /**
   * 排版账（statsJson）。诊断面读页数、字形 run 数，只有这一本账带这些字段。
   */
  layout: any;

  /**
   * 选区取证（selectionReport）：两端流位置与每页矩形。
   */
  selection: any;

  /**
   * 控件表。点控件是同步栈，值、类型、只读位都从这一份里取。
   */
  controls: any;

  /**
   * 整篇纯文本。变更事件的 text 是同步属性，读的那一刻引擎可能已经在另一条线程上。
   */
  textAll: string;

  /**
   * 被拒的编辑次数。诊断面拿它证"文档一字未动"。
   */
  blockedEdits: number;

  /**
   * 这一拍写了哪几页。诊断面读，与贴图账一起判"只重画了脏页"。
   */
  pagesWrittenThisFrame: number[];

  /**
   * 光标取证字符串（诊断面读）。
   */
  caretReport: string;

  /**
   * 引擎实时光标流位置：与编辑账里的光标位置比，就能查出"哪个入口忘了收尾"。
   */
  caretLive: number;

  /**
   * 光标在竖排文档里。键位映射按它选左右还是上下。
   */
  caretVertical: boolean;

  /**
   * 光标所在块的书写方向与直观相反。方向键要跟着反。
   */
  caretBlockReversed: boolean;

  /**
   * 已注册的字体清单。发命令之前要按名字查出下标，那一步是同步的。
   */
  fonts: any[];

  /**
   * wasm 堆占用（MB），诊断面读。
   */
  heapMB: number;

  /**
   * 这一拍贴了几页、写了多少像素、花了多少毫秒。账在贴图那一侧，主线程记不到。
   */
  blit: { ms: number; pages: number; px: number };

  /**
   * 引擎把滚动位置归零了（装载类操作）。一次性信号，宿主消费即清。
   */
  scrollReset: boolean;
}

/**
 * 快照能同步回答的读命令名 → 值。
 *
 * 与 HostSnapshot 的字段不是一一对应：editStats 取 stats、stats 取 layout，
 *   heap 由 MB 折成字节。表放在这里，是因为"哪些读是同步的"由主线程这份快照
 *   决定，不由调用方猜。
 */
export interface SnapshotReads {
  /**
   * 编辑账（光标矩形、窗口、选区两端、总页数）。
   */
  editStats: any;

  /**
   * 排版账（页数、字形 run 数）。
   */
  stats: any;

  /**
   * 整篇纯文本。
   */
  textAll: string;

  /**
   * 选区取证（两端流位置与每页矩形）。
   */
  selectionReport: any;

  /**
   * 控件表。
   */
  controls: any;

  /**
   * 被拒的编辑次数。
   */
  blockedEdits: number;

  /**
   * 这一拍写了哪几页。
   */
  pagesWrittenThisFrame: number[];

  /**
   * 光标取证字符串。
   */
  caretReport: string;

  /**
   * 引擎实时光标流位置。
   */
  caretFlowLive: number;

  /**
   * 光标在竖排文档里。
   */
  caretVerticalNow: boolean;

  /**
   * 光标所在块的书写方向与直观相反。
   */
  caretBlockReversedNow: boolean;

  /**
   * 已注册的字体清单。
   */
  fontList: any[];

  /**
   * wasm 堆占用（字节）。
   */
  heap: number;
}

/**
 * Worker 推来的一条状态消息：快照的全部字段，加四个封套字段。
 */
export interface StateMessage extends HostSnapshot {
  /**
   * 消息类型，固定是 state。
   */
  t: string;

  /**
   * 这条状态在回哪一条写命令（0 = 不是回话）。
   */
  ts?: number;

  /**
   * 产生这一拍的命令名，调试时用于认帧。
   */
  label?: string;

  /**
   * 这条命令有没有真的改动。写命令的返回值为它。
   */
  changed?: boolean;
}

/**
 * 第一帧到达之前的那一份。
 *
 * 读它的地方都先判空（stats / geom 为 null），与"引擎还没装载"是同一个语义。
 */
export const EMPTY_SNAPSHOT: HostSnapshot = {
  stats: null,
  geom: null,
  layout: null,
  selection: null,
  controls: null,
  textAll: '',
  blockedEdits: 0,
  pagesWrittenThisFrame: [],
  caretReport: '',
  caretLive: -1,
  caretVertical: false,
  caretBlockReversed: false,
  fonts: [],
  heapMB: 0,
  blit: { ms: 0, pages: 0, px: 0 },
  scrollReset: false,
};

/**
 * 取一个字段，缺了就当场抛。
 *
 * 不退回上一拍：字段缺只有一个来源 —— 两侧的字段表不同步。留着旧值之后，症状会出现在
 *   几十行之外（方向键按错分支、IME 摆到上一处），而那时已经看不出是消息少了一格。
 * @param m 状态消息
 * @param key 字段名
 * @returns 该字段的值
 */
function need<K extends keyof HostSnapshot>(m: StateMessage, key: K): HostSnapshot[K] {
  const v = m[key];
  if (v === undefined) {
    throw new Error('状态消息缺字段 ' + String(key) + '：宿主与 Worker 的字段表不同步');
  }
  return v;
}

/**
 * 把一条状态消息收成快照：整份替换，不逐字段合并。
 * @param m 状态消息
 * @returns 这一拍的快照
 */
export function snapshotOf(m: StateMessage): HostSnapshot {
  return {
    stats: need(m, 'stats'),
    geom: need(m, 'geom'),
    layout: need(m, 'layout'),
    selection: need(m, 'selection'),
    controls: need(m, 'controls'),
    textAll: need(m, 'textAll'),
    blockedEdits: need(m, 'blockedEdits'),
    pagesWrittenThisFrame: need(m, 'pagesWrittenThisFrame'),
    caretReport: need(m, 'caretReport'),
    caretLive: need(m, 'caretLive'),
    caretVertical: need(m, 'caretVertical'),
    caretBlockReversed: need(m, 'caretBlockReversed'),
    fonts: need(m, 'fonts'),
    heapMB: need(m, 'heapMB'),
    blit: need(m, 'blit'),
    scrollReset: need(m, 'scrollReset'),
  };
}
