// 宿主侧的几何算式：页步距、页号到文档纵坐标、光标盒、光标在不在窗口里。
//
// 这几条都只由页度量与光标读数决定，所以各写一遍就等于各错一遍：抄错的代价不是
//   "差一点"，而是整块覆盖物偏一页 —— IME 承接层、组合串、拖动落点竖条各偏各的，
//   而 DPR = 1 的判据看不出来。
//
// 取整规则不并进来：scrollTop 到可见页的三处分别用 floor、-1、round，各有理由
//   （见各调用点的注释），统一了会让页在滚动中抖。

import type { PageGeometry } from './pages';

/**
 * 页步距（设备像素）：一页高加页间隙。
 *
 * 分页与连页共用这一个式子 —— 连页时间隙是 0，正好退化成整页高。
 * @param g 页几何
 * @returns 相邻两页顶边的距离（设备像素）
 */
export function pageStep(g: PageGeometry): number {
  return g.pageH + g.gap;
}

/**
 * 页号 -> 该页顶边的文档纵坐标（设备像素）。
 *
 * 只算到页顶，页内的偏移由调用方自己加：一半调用方的 y 是磅、另一半是设备像素，
 *   把加法吞进来就得给两种单位各写一个版本。
 * @param page 页号（0 起）
 * @param g 页几何
 * @returns 页顶边的文档 y（设备像素）
 */
export function pageTopPx(page: number, g: PageGeometry): number {
  return page * pageStep(g);
}

/**
 * 光标读数里与"在哪一页"有关的那三个字段。
 */
export interface CaretPage {
  /**
   * 光标所在页。
   */
  caretPage: number;

  /**
   * 窗口首页。
   */
  windowFirstPage: number;

  /**
   * 窗口页数。
   */
  windowPages: number;
}

/**
 * 光标在窗口里吗。
 *
 * 窗口外的光标没有画布可落 —— 覆盖物摆出去会挂在页间空白或者别的页上。
 * @param s 光标读数
 * @returns 在窗口内为真
 */
export function caretInWindow(s: CaretPage): boolean {
  return s.caretPage >= s.windowFirstPage && s.caretPage < s.windowFirstPage + s.windowPages;
}

/**
 * 光标的位置与高度（设备像素）。
 */
export interface CaretPx {
  /**
   * 光标所在页。
   */
  caretPage: number;

  /**
   * 页内横坐标（设备像素）。
   */
  caretX: number;

  /**
   * 页内纵坐标（设备像素）。
   */
  caretY: number;

  /**
   * 行高（设备像素）。
   */
  caretH: number;
}

/**
 * 覆盖物（IME 承接层、组合串）的盒子，页容器坐标系、CSS 像素。
 */
export interface CaretBox {
  /**
   * 页容器内的横坐标（CSS 像素）。
   */
  left: number;

  /**
   * 页容器内的纵坐标（CSS 像素）。
   */
  top: number;

  /**
   * 行高（CSS 像素，已取下限）。
   */
  lineH: number;

  /**
   * 字号（CSS 像素）。承接层与组合串用它把文字压到行内。
   */
  fontSize: number;
}

/**
 * 光标盒：把设备像素的光标读数折成页容器里的 CSS 像素。
 *
 * 行高下限 12 px、字号取行高的 0.62 且不小于 10 px：这两个数是"看得见"的下限，
 *   与小字号正文无关 —— 小到 6 px 的框里既打不进字也看不见组合串。
 * @param s 光标读数（设备像素）
 * @param g 页几何
 * @param dpr 屏幕像素比
 * @returns 页容器坐标系里的盒子
 */
export function caretBoxInPage(s: CaretPx, g: PageGeometry, dpr: number): CaretBox {
  const lineH = Math.max(12, Math.round(s.caretH / dpr));
  return {
    left: s.caretX / dpr,
    top: (pageTopPx(s.caretPage, g) + s.caretY) / dpr,
    lineH,
    fontSize: Math.max(10, Math.round(lineH * 0.62)),
  };
}
