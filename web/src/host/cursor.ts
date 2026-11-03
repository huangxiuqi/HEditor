// 指针形状的唯一归属。
//
// 为什么要收成一处：形状原先由三个地方各写一次（悬停命中、输入层的悬停、输入层的收尾），
//   而空串又同时表示"没有特殊形状"与"正文 I 型"。于是按下格线之后，输入层收尾那一句把
//   col-resize 写回 text；缩图的把手同理；页外的灰缝也照样是 I 型。
//
// 这里只回答一个问题：此刻该显示哪一种形状。答案由三样派生 ——
//   谁在接管指针（模式）、指针下面压着什么（命中）、指针在不在纸上。
import type { Hit } from '../input/keymap';

/**
 * 谁在接管指针。空闲之外的三档都由一次手势独占，手势结束才交还。
 */
export type PointerMode = 'idle' | 'move' | 'resize-image' | 'grid';

/**
 * 图片把手序号转光标。0 左上起顺时针（见 ImageHit::handle）：角上是对角缩放，
 * 四条边各管一个轴。认方向而不认具体把手，与尺寸推导用的是同一份序号约定。
 * @param handle 把手序号（0..7）
 * @returns CSS cursor 值；不认识的序号给空串
 */
export function cursorOfHandle(handle: number): string {
  switch (handle) {
    case 0:
    case 4:
      return 'nwse-resize';
    case 2:
    case 6:
      return 'nesw-resize';
    case 1:
    case 5:
      return 'ns-resize';
    case 3:
    case 7:
      return 'ew-resize';
    default:
      return '';
  }
}

/**
 * 空闲时"这一点该显示什么"。
 *
 * 命中给出的字段就是全部依据：压在图片把手上按把手方向，压在格线上按格线方向，
 * 其余落在纸上的地方都是正文。不在纸上（页间隙、页外）是默认箭头 —— 那里点下去
 * 什么都不会发生，I 型光标是个假承诺。
 * @param hit 命中结果（可为 null）
 * @param overPage 指针在不在页上
 * @returns CSS cursor 值
 */
export function cursorFor(hit: Hit | null | undefined, overPage: boolean): string {
  if (!overPage) return 'default';
  if (hit) {
    const handle = typeof hit.imgHandle === 'number' ? hit.imgHandle : -1;
    if (handle >= 0) return cursorOfHandle(handle) || 'default';
    if (typeof hit.gridCol === 'number' && hit.gridCol > 0) return 'col-resize';
    if (typeof hit.gridRow === 'number' && hit.gridRow >= 0) return 'row-resize';
  }
  return 'text';
}

/**
 * 指针形状控制器。
 */
export interface CursorController {
  /**
   * 进入某一档模式（手势开始时调）。
   * @param mode 模式
   * @param cursor 这一档要显示的形状；不传按模式取默认值
   */
  setMode(mode: PointerMode, cursor?: string): void;

  /**
   * 交还某一档模式：只有当前就是它时才回到空闲。
   *
   * 收起时要认模式，不能无条件清空 —— 一次按下里输入层的收尾与宿主的手势是两件事，
   * 谁后跑不该决定形状（格线上点一下变 I 型就是这么来的）。
   * @param mode 要交还的模式
   */
  clearMode(mode: PointerMode): void;

  /**
   * 空闲时的悬停读数。手势进行中不采纳：那时形状由手势定。
   * @param hit 命中结果（可为 null）
   * @param overPage 指针在不在页上
   */
  hover(hit: Hit | null | undefined, overPage: boolean): void;

  /**
   * 指针离开页容器：回默认箭头。
   */
  leave(): void;
}

/**
 * 造一个形状控制器。它是这个元素上 style.cursor 的唯一写者。
 * @param el 页容器
 * @returns 控制器
 */
export function createCursor(el: HTMLElement): CursorController {
  let mode: PointerMode = 'idle';
  let own = '';
  let lastHit: Hit | null = null;
  let overPage = false;

  const apply = (): void => {
    let want: string;
    if (mode !== 'idle') {
      want = own || (mode === 'move' ? 'move' : 'default');
    } else {
      want = cursorFor(lastHit, overPage);
    }
    if (el.style.cursor !== want) el.style.cursor = want;
  };

  return {
    setMode(next: PointerMode, cursor?: string): void {
      mode = next;
      own = cursor ?? '';
      apply();
    },
    clearMode(prev: PointerMode): void {
      if (mode !== prev) return;
      mode = 'idle';
      own = '';
      apply();
    },
    hover(hit: Hit | null | undefined, inside: boolean): void {
      lastHit = hit ?? null;
      overPage = inside;
      if (mode === 'idle') apply();
    },
    leave(): void {
      lastHit = null;
      overPage = false;
      if (mode === 'idle') apply();
    },
  };
}
