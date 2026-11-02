// 异步链的三件工具：同步值与 Promise 同形、判定、以及"在途一个 + 只留最新"。
//
// 为什么放在一处：宿主有两套传输（单线程同步、Worker 往返），同一段逻辑要同时吃得下
//   "当场就有值"和"过一会儿才有值"。判定散开写，迟早有一处漏判 —— 漏判的表现是
//   把 Promise 当成值用（[object Promise] 一路流进判据，看起来只是"这个字段没有值"）。
//
// 一条纪律：同步值当场回调，不推进微任务。单线程宿主靠"调用即生效"当对照物，
//   那条性质不能为了统一形状而丢掉（一轮下来耗时数倍、增量断言变红）。

/**
 * 同步值或 Promise。两套传输共用一套判定，差别只在返回的是哪一种。
 */
export type Maybe<T> = T | Promise<T>;

/**
 * 是不是 thenable（含 Promise）。
 *
 * 只判 then 不看构造函数：跨 realm（iframe、Worker）的 Promise 不满足
 *   instanceof Promise，而它照样能 await。
 * @param v 任意值
 * @returns 是异步值则为真
 */
export function isThenable<V>(v: unknown): v is Promise<V> {
  return !!v && typeof (v as Promise<V>).then === 'function';
}

/**
 * 把同步值与 Promise 折成一条链。
 *
 * 不用 Promise.resolve 包一层：那会把同步宿主也推进微任务，于是"输入事件处理完
 *   就已生效"这条性质消失，探针的同步假设连带失效（一轮下来耗时数倍、增量断言变红）。
 *   同步值当场回调，Promise 才等 —— 两个宿主的执行时序各自保持原样。
 * @param v 同步值或 Promise
 * @param fn 拿到值之后做什么
 * @returns 同步值或 Promise（与输入同形）
 */
export function then1<V, R>(v: Maybe<V>, fn: (v: V) => Maybe<R>): Maybe<R> {
  return isThenable<V>(v) ? v.then(fn) : fn(v as V);
}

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
 * @param run 处理一份（可以是同步的，也可以返回 Promise）
 * @param onResult 拿到结果之后做什么（失败不调）
 * @param onIdle 在飞结束且没有待发时调
 * @returns 队列
 */
export function latestOnly<T, R = unknown>(
  run: (v: T) => Maybe<R>,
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
    let r: Maybe<R>;
    try {
      r = run(v);
    } catch (e) {
      busy = false;
      throw e;
    }
    if (isThenable<R>(r)) {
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
      return;
    }
    onResult?.(r as R);
    settle();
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
