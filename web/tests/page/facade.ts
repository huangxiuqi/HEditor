// 页面侧门面的装配点。
//
// 它是 esbuild 的入口：打成一个 IIFE，由探针页 open 时注入。装配顺序是显式的 ——
// 定位器要读数层的 H / D / CARET，所以先装读数层再把它传进去。
//
// 为什么装配成全局而不是逐个导出：判据跑在 Node 里，页面函数跨进程只能靠自己取全局。
// 类型从两个装配函数的返回值推出来，改实现时类型自动跟着走，不会与实现分叉。

import { installPrelude, type Prelude } from './prelude';
import { installScenario, type Scenario } from './scenario';

/**
 * 页面侧门面的完整形状：读数层与定位器的交叉。
 */
export type TestApi = Prelude & Scenario;

const prelude = installPrelude();
const api: TestApi = { ...prelude, ...installScenario(prelude) };
window.__T = api;

// 判据片段原本在字符串前言里解构这些名字（H / D / CARET / …）。把它们一并装成页面全局，
//   同一段文字就能逐字搬进 run 的函数体 —— 搬迁不改语义，也不用逐处改名成 window.__T.xxx。
// 只发生在探针页上：注入的就是这一份产物，产品页面不受影响。
Object.assign(globalThis, api, { SC: api });

declare global {
  interface Window {
    __T: TestApi;
  }

  // 页面函数体的取值口。函数体被序列化到页面里重建，外部作用域一概不可见，
  //   所以判据里出现的每个页面侧名字都必须是页面全局 —— 类型在这里声明一次。
  // SC 是定位器的旧入口名，保留它只为让已有片段一字不改（随 read 一起删）。
  const H: TestApi['H'];
  const D: TestApi['D'];
  const EL: TestApi['EL'];
  const Q: (sel: string) => HTMLElement;
  const QA: (sel: string) => HTMLElement[];
  const IME: TestApi['IME'];
  const MODES: TestApi['MODES'];
  const CARET: TestApi['CARET'];
  const SEL: TestApi['SEL'];
  const DPR: TestApi['DPR'];
  const ZOOM: TestApi['ZOOM'];
  const CSSPT: TestApi['CSSPT'];
  const VIEWPORT: TestApi['VIEWPORT'];
  const FRAME: TestApi['FRAME'];
  const PIX: TestApi['PIX'];
  const PIXH: TestApi['PIXH'];
  const TYPE: TestApi['TYPE'];
  const CPLEN: TestApi['CPLEN'];
  const cplen: TestApi['cplen'];
  const markInk: TestApi['markInk'];
  const inkCount: TestApi['inkCount'];
  const inkCountAt: TestApi['inkCountAt'];
  const inkStats: TestApi['inkStats'];
  const inkBox: TestApi['inkBox'];
  const openFixture: TestApi['openFixture'];
  const snapshot: TestApi['snapshot'];
  const auditSnapshot: TestApi['auditSnapshot'];
  const buildCrossPageTable: TestApi['buildCrossPageTable'];
  const clickAtPt: TestApi['clickAtPt'];
  const until: TestApi['until'];
  const caretPixel: TestApi['caretPixel'];
  const selSeamScan: TestApi['selSeamScan'];
  const lastInkSpan: TestApi['lastInkSpan'];
  const MOVE: TestApi['MOVE'];
  const FOCUSED: TestApi['FOCUSED'];
  const loaded: TestApi['loaded'];
  const DOC_MODE: TestApi['DOC_MODE'];
  const LOAD: TestApi['LOAD'];
  const SET_MODE: TestApi['SET_MODE'];
  const SET_BRACKETS: TestApi['SET_BRACKETS'];
  const SET_DOTS: TestApi['SET_DOTS'];
  const UNDO_LIMIT: TestApi['UNDO_LIMIT'];
  const CARET_STYLE: TestApi['CARET_STYLE'];
  const SEL_STYLE: TestApi['SEL_STYLE'];
  const SELECT: TestApi['SELECT'];
  const at: TestApi['at'];
  const docTree: TestApi['docTree'];
  const outline: TestApi['outline'];
  const caretCell: TestApi['caretCell'];
  const SC: TestApi;
}
