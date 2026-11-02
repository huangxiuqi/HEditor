// 异步链的合流工具："在途一个 + 只留最新"。
//
// 只认 Promise：宿主只剩 Worker 一条传输，写与查询都在另一条线程上 ——
//   "当场就有值"那条路已经不存在了，判定同步值的那一层一并收掉。

/**
 * "在途一个 + 只留最新"的合流队列。
 */
export interface LatestOnly<T> {
  /**
   * 交一份。已有在飞时只记住这一个（覆盖上一个待发的），不回压、不排队。
   * @param v 这一次的值
   */
  push(v: T): void;

  /**
   * 作废：丢掉待发的一份，并让在飞的那份回包不再交给 run。
   *
   * 手势结束、指针离开画布、换了文档 —— 这些时刻在途的那一份已经属于过去。
   *   不重置的话，它回来会按旧状态再动一次（图在松手之后再跳一下、光标回到旧样式）。
   */
  reset(): void;

  /**
   * 在飞或待发。
   * @returns 还有没落地的工作
   */
  busy(): boolean;
}

/**
 * 造一个"在途一个 + 只留最新"的队列。
 *
 * 只做这两件事，阈值、节流、边缘滚动一概不吞：drag.ts 有 3 CSS 像素的起拖阈值与
 *   自动滚动节拍，图片预览那条有"每帧一次"，把它们塞进来会让这个函数长成第二份
 *   业务逻辑。
 *
 * 失败的处理是丢弃待发、不重试：会失败的是跨边界的那一趟（销毁时在途的被拒），
 *   补发下一份只会再被拒一次，而每次都补就是一条停不下来的循环。
 * @param run 处理一份
 * @param onResult 拿到结果之后做什么（失败不调）
 * @param onIdle 在飞结束且没有待发时调
 * @returns 队列
 */
export function latestOnly<T, R = unknown>(
  run: (v: T) => Promise<R>,
  onResult?: (r: R) => void,
  onIdle?: () => void,
): LatestOnly<T> {
  let busy = false;
  let gen = 0;
  let has = false;
  let next!: T;

  const settle = (): void => {
    busy = false;
    // 待发的一律接着发；发完才是空闲。onIdle 只在内层（真正见了底）调一次。
    if (has) pump();
    else onIdle?.();
  };

  const pump = (): void => {
    if (busy || !has) return;
    const v = next;
    has = false;
    busy = true;
    const g = gen;
    let r: Promise<R>;
    try {
      r = run(v);
    } catch (e) {
      busy = false;
      throw e;
    }
    r.then(
      (ok) => {
        if (g !== gen) return;
        onResult?.(ok);
        settle();
      },
      () => {
        if (g !== gen) return;
        has = false;
        settle();
      },
    );
  };

  return {
    push(v: T): void {
      next = v;
      has = true;
      pump();
    },
    reset(): void {
      ++gen;
      has = false;
      busy = false;
    },
    busy: (): boolean => busy || has,
  };
}
