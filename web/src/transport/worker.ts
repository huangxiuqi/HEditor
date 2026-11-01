// Worker 传输：引擎在另一条线程上，主线程只持一份状态快照与画布。
// 两处与直接调引擎不同的地方都收在 EngineLink 里：结果何时到（命令返回 Promise，
//   worker 推回 state 才 resolve）与片元在哪贴（画布 transfer 给 worker，那一侧自己贴）。
// 快照（host/snapshot.ts）是"同步读"的代价：输入层的键位映射、IME 摆位、滚动跟随都在
//   同步栈里，而跨线程读只能异步 —— 所以 worker 每一拍把那份状态随消息一起推过来
//   （见 api 的 sendState）。其余读一律走 fresh，现问引擎。
import type { DomHost, EngineLink, HostView } from '../host/dom';
import { EMPTY_SNAPSHOT, snapshotOf, type HostSnapshot, type StateMessage } from '../host/snapshot';
import { SlotCanvases, type CanvasStore } from '../host/pages';
import { stageOf } from '../host/parts';
import type { Args } from '../input/keymap';
import type { AssetPaths } from './assets';

const CALL_TIMEOUT_MS = 15000;

export interface WorkerOptions {
  container: HTMLElement;
  assets: AssetPaths;
  dpr: number;

  /**
   * 密度（设备像素 / 磅）。
   */
  density: number;
  empty?: boolean;

  /**
   * 宿主由这一侧造（它需要 link 与画布存储，而两者都由这一侧造）。
   * 画布存储必须延迟到宿主建好标记之后再造 —— 它要往页容器里塞元素。
   * 第三个参数是远端的贴图账（账在 Worker 那边，宿主自己记只会记到零）。
   * @param link 传输层交出来的入口
   * @param canvasStore 画布存储的造法
   * @param blitStats 读远端贴图账
   */
  makeHost(
    link: EngineLink,
    canvasStore: (pagesEl: HTMLElement) => CanvasStore,
    blitStats: () => { ms: number; pages: number; px: number },
  ): DomHost;

  /**
   * 引擎整条不可用了（Worker 崩溃、装载失败）。创建期的失败以 createEditor 拒绝的形式
   * 到达调用方；这里管"起来之后才死"——那时没有 Promise 可拒，只剩这个回调。
   * @param message 失败原因（已格式化）
   */
  onFatal?(message: string): void;
}

/**
 * 造 Worker 传输：引擎在另一条线程上，主线程只持一份状态快照与画布。
 * @param opts 容器、素材、缩放与造宿主的方法
 * @returns link（异步）、host、start 与 destroy
 */
export function createWorker(opts: WorkerOptions): {
  link: EngineLink;
  host: DomHost;
  start(): Promise<void>;
  destroy(): void;
} {
  const { container, assets } = opts;
  const dpr = (): number => window.devicePixelRatio || 1;

  /**
   * 引擎这一拍的状态。整份替换，任何时刻都与最近一条状态消息同源。
   */
  let snap: HostSnapshot = EMPTY_SNAPSHOT;
  /**
   * Worker 报过 ready（它先报 ready 再装载，否则装载里一抛异常宿主就永远等不到）。
   * 这是链路状态，不是引擎状态，所以不进快照。
   */
  let ready = false;

  const workerUrl = assets.worker ?? new URL('heditor_worker.js', document.baseURI).href;
  const worker = new Worker(workerUrl);
  let dead = false;
  let disposed = false;
  let opSeq = 0;
  let askSeq = 0;
  const pending = new Map<
    number,
    { resolve: (m: any) => void; reject: (e: Error) => void; timer: number; name: string }
  >();
  const pendingReply = new Map<
    number,
    { resolve: (v: any) => void; reject: (e: Error) => void; timer: number; name: string }
  >();
  const errors: string[] = [];

  const post = (msg: Args, transfer?: Transferable[]): void => {
    worker.postMessage(msg, transfer ?? []);
  };

  const viewSize = (): { w: number; h: number } => {
    const el = stageOf(container) ?? container;
    return {
      w: Math.max(1, Math.round(el.clientWidth * dpr())),
      h: Math.max(1, Math.round(el.clientHeight * dpr())),
    };
  };

  /**
   * 在途清空时唤醒的等待者（flush 用）。
   *
   * 为什么不轮询：flush 的语义是"等队列排空"，轮询要么多等一拍、要么漏掉刚刚
   *   落地的那一批。这里由回话的处理点直接唤醒，条件一成立就是当前这一拍。
   */
  let idleWaiters: Array<() => void> = [];
  function maybeIdle(): void {
    if (pending.size || pendingReply.size) return;
    const w = idleWaiters;
    idleWaiters = [];
    for (const fn of w) fn();
  }

  /**
   * 把还在等的调用当场拒掉：出错的那一拍不会再有 state / ack 回来。
   */
  function rejectPending(reason: string): void {
    const e = new Error(reason);
    for (const [id, p] of [...pending]) {
      clearTimeout(p.timer);
      pending.delete(id);
      p.reject(e);
    }
    for (const [id, p] of [...pendingReply]) {
      clearTimeout(p.timer);
      pendingReply.delete(id);
      p.reject(e);
    }
    maybeIdle();
  }

  /**
   * 等队列排空：在途的写与查询都收到了回话，且那一条的状态已经落到快照上。
   * @returns 排空时 resolve
   */
  function whenIdle(): Promise<void> {
    if (!pending.size && !pendingReply.size) return Promise.resolve();
    return new Promise<void>((r) => idleWaiters.push(r));
  }

  function waitOp(name: string, msg: Args): Promise<any> {
    if (dead) return Promise.reject(new Error(`引擎已不可用，命令 ${name} 未发送`));
    const id = ++opSeq;
    return new Promise((resolve, reject) => {
      const timer = window.setTimeout(() => {
        if (pending.delete(id)) reject(new Error(`${name} 超时（${CALL_TIMEOUT_MS} ms 没有回话）`));
      }, CALL_TIMEOUT_MS);
      pending.set(id, { resolve, reject, timer, name });
      post({ ...msg, ts: id });
    });
  }

  function ask(name: string, args?: Args): Promise<any> {
    if (dead) return Promise.reject(new Error(`引擎已不可用，查询 ${name} 未发送`));
    const id = ++askSeq;
    return new Promise((resolve, reject) => {
      const timer = window.setTimeout(() => {
        if (pendingReply.delete(id)) reject(new Error(`查询 ${name} 超时`));
      }, CALL_TIMEOUT_MS);
      pendingReply.set(id, { resolve, reject, timer, name });
      post({ t: 'ask', id, name, args: args ?? {} });
    });
  }

  /**
   * 引擎那份几何快照 → 宿主视图。
   *
   * 快照与往返两条入口共用这一份映射：各写一份的话，漏一个字段就是 NaN，
   *   而 NaN 会一路流进滚动高度与页位置，看起来像"页没了"。
   * @param g 引擎报的几何
   * @param stats 这一拍的账（总页数只在它里面）
   * @returns 宿主视图
   */
  function toHostView(g: any, stats?: any): HostView {
    return {
      pw: g?.pageW ?? 0,
      ph: g?.pageH ?? 0,
      gap: g?.gap ?? 0,
      dpr: g?.dpr ?? dpr(),
      totalPages: Math.max(1, Number(g?.totalPages ?? stats?.totalPages ?? 1)),
      first: g?.first ?? 0,
      count: Math.max(1, g?.count ?? 1),
      // 连页的滚动高度按内容底边算（见 pages.sync）；分页下这两个字段都不作数。
      continuous: !!g?.continuous,
      contentPx: Number(g?.contentPx ?? 0),
    };
  }

  const link: EngineLink = {
    read(name: string, args?: Args): any {
      switch (name) {
        case 'editStats':
          return snap.stats;
        case 'stats':
          return snap.layout;
        case 'textAll':
          return snap.textAll;
        case 'selectionReport':
          return snap.selection;
        case 'controls':
          return snap.controls;
        case 'blockedEdits':
          return snap.blockedEdits;
        case 'pagesWrittenThisFrame':
          return snap.pagesWrittenThisFrame;
        case 'caretReport':
          return snap.caretReport;
        case 'caretFlowLive':
          return snap.caretLive;
        // 这两个是键位映射的热读，必须是同步布尔：hot() 拿它分支，而 ask 返回的
        //   Promise 恒为真 —— 少了这两条，Worker 下方向键全部按竖排文档处理
        //   （左右变成上下，位移读数为零），而 API 的 moveCaret 照样正常。
        case 'caretVerticalNow':
          return snap.caretVertical;
        case 'caretBlockReversedNow':
          return snap.caretBlockReversed;
        case 'fontList':
          return snap.fonts;
        case 'heap':
          return snap.heapMB * 1048576;
        case 'pagePxWidth':
          return snap.geom?.pageW ?? 0;
        case 'pagePxHeight':
          return snap.geom?.pageH ?? 0;
        case 'pageGapPx':
          return snap.geom?.gap ?? 0;
        case 'windowFirstPage':
          return snap.geom?.first ?? 0;
        case 'windowPageCount':
          return snap.geom?.count ?? 0;
        case 'hit':
          // 命中是输入层的必经之路，不是诊断：少了它，Worker 模式下单击不落光标、
          //   拖选永远是空的。它必须是一次真往返（ask），不能落进下面的 default。
          return ask('hit', args);
        default:
          // 其余读命令（审计、帧摘要、行格式……）没有本地快照，走一次真往返。
          //   不能返回 null：诊断面在 worker 传输下会整体变成"读到 null 也算成功"，
          //   而 diag 的每个成员只做转发 —— 它没有别的地方能发现自己是空的。
          return ask(name, args);
      }
    },
    fresh(name: string, args?: Args): Promise<any> {
      const p = ask(name, args);
      // 几何要过同一份映射：引擎报的是 pageW/pageH，宿主视图是 pw/ph，字段名漏一个
      //   得到的是 NaN 而不是报错。
      return name === 'viewGeometry' ? p.then((g) => toHostView(g)) : p;
    },
    write(name: string, args?: Args) {
      return waitOp(name, { t: 'do', name, args: args ?? {} }).then((m) => !!m?.changed);
    },
    async settle() {
      // Worker 侧已经在 doOp 的收尾里 present + 贴页 + 回推，这一侧没有收尾可做 ——
      //   但要等那一拍的回推到达：write 是排队 + 回推 state，不等的话这里拿到的是
      //   上一拍的快照（光标位置、页号、窗口全是旧的）。上层拿它决定"要不要滚视口"
      //   与"IME 摆哪"，多页文档上点第二页就会被拽回上一次编辑所在的那一页。
      // 返回值与调用方的期待同形（{ stats } 而不是 true）：收尾拿的是 st.stats，
      //   给一个布尔会让它把 true 当状态读 —— 光标位置、页号全是 undefined。
      await whenIdle();
      return { moved: true, scrolled: false, stats: snap.stats };
    },
    view(scrollY: number) {
      const vs = viewSize();
      return waitOp('view', { t: 'view', scrollY, viewW: vs.w, viewH: vs.h }).then((m) => ({
        moved: !!(m && m.stats),
      }));
    },
    geom(): HostView {
      return toHostView(snap.geom, snap.stats);
    },
    setViewMode(gap: number, continuous: boolean) {
      return waitOp('viewMode', { t: 'viewMode', gap, continuous }).then(() => true);
    },
    serialize() {
      return ask('serialize').then((v) => String(v ?? ''));
    },
    copy() {
      return ask('copy').then((v) => String(v ?? ''));
    },
    async flush() {
      // 排空 = 连"在途命令的续体又发出去的那一条"也等完。
      //
      //   只等当前在途那几条是不够的：命中 → reply 到了之后才决定"要不要落光标"，
      //   而那一条写是在 reply 的回调里（微任务）才发出去的。等在途清空的那一刻
      //   队列确实是空的，可下一微任务就会再塞一条进来 —— 于是 flush 返回时
      //   光标还没落位，调用方读到的是上一拍（这条曾被读成"点击根本不落光标"）。
      //   做法是"空一拍再看一次"：宏任务跑完时，续体已经把它要发的那条发出去了。
      for (let round = 0; round < 64; ++round) {
        if (pending.size || pendingReply.size) {
          await new Promise<void>((r) => idleWaiters.push(r));
        }
        await new Promise<void>((r) => setTimeout(r, 0));
        if (!pending.size && !pendingReply.size) return;
      }
    },
  };

  // 画布（按槽 transfer）

  let store: SlotCanvases | null = null;
  const host = opts.makeHost(link, (pagesEl) => {
    // 槽数上限：与引擎侧 kWindowMaxPages 同值。少建会让两页共用一个槽、那几页永远缺
    //   画布；多建没有意义（窗口不会那么长）。
    const s = new SlotCanvases(pagesEl, 8);
    s.onCreated = (slot, el, n) => {
      const off = el.transferControlToOffscreen();
      // 转移列表必须带上 —— 不带会抛 DataCloneError（OffscreenCanvas 不能按值克隆）。
      post({ t: 'pageCanvas', ts: 0, slot, slots: n, canvas: off, dpr: dpr() }, [off]);
    };
    store = s;
    return s;
  }, () => snap.blit);

  // 消息

  function onState(m: StateMessage): void {
    if (disposed) return;
    // 整份替换：逐字段合并会让"这一拍没推"与"推了空值"变成同一件事，而缺字段现在
    //   由 snapshotOf 当场抛出，不再有"停在上一拍"这种中间态。
    const next = snapshotOf(m);
    // 引擎把滚动位置归零了：当场应用，不停在快照里等下一次 finish。
    //   留着会被"下一次任意一拍"消费 —— 用户已经滚到第十页时来一份状态，视口被拽回
    //   顶部（多页文档上就是"点一下就乱跳"）。这里用掉即清，宿主侧不会再看到它。
    snap = next.scrollReset ? { ...next, scrollReset: false } : next;
    if (next.scrollReset) host.resetScroll();

    if (m.ts) {
      const p = pending.get(m.ts);
      if (p) {
        clearTimeout(p.timer);
        pending.delete(m.ts);
        p.resolve(m);
      }
    }
    // 画布集合跟着窗口走：新进窗口的页要先建槽再转移，缺这一步那几页永远是空白。
    host.syncPages();
    host.finish();
    // 普通写的回话点是这里，不是 ack：一次写只推一条 state，ts 挂在它上面。
    //   唤醒放在 finish 之后 —— flush 的语义是"连这一拍的状态都落地了"，早一点唤醒
    //   就会读到上一拍的几何（缩放后页宽还是旧值）。
    maybeIdle();
  }

  function onWorkerError(m: Args): void {
    const brief = String(m.message ?? '').split('\n')[0];
    const where = String(m.where ?? '');
    errors.push(where + ': ' + String(m.message ?? ''));
    // boot 失败与 Worker 自身出错 = 整条不可用；其余是那一条命令失败，引擎还活着。
    dead = where === 'worker.onerror' || /^boot/.test(where);
    rejectPending(`Worker 报错 ${where}：${brief}`);
    if (dead) opts.onFatal?.(`引擎已不可用（${where}）：${brief}`);
  }

  worker.onmessage = (ev: MessageEvent): void => {
    const m = (ev.data ?? {}) as Args;
    try {
      switch (m.t) {
        case 'state':
          onState(m as StateMessage);
          break;
        case 'ack': {
          const p = m.ts ? pending.get(m.ts as number) : null;
          if (p) {
            clearTimeout(p.timer);
            pending.delete(m.ts as number);
            p.resolve(null);
          }
          // 先 resolve 再唤醒 flush：等待者要在"这一条已经落地"之后才继续。
          maybeIdle();
          break;
        }
        case 'reply': {
          const p = pendingReply.get(m.id as number);
          if (p) {
            clearTimeout(p.timer);
            pendingReply.delete(m.id as number);
            if (m.error) p.reject(new Error(String(m.error)));
            else p.resolve(m.value);
          }
          maybeIdle();
          break;
        }
        case 'ready':
          ready = true;
          break;
        case 'error':
          onWorkerError(m);
          break;
        default:
          break;
      }
    } catch (e) {
      // 消息处理器里抛异常是无声的：调用方只会等到超时，而真相就在手边。
      onWorkerError({ where: 'host:' + String(m.t), message: String((e as Error)?.stack ?? e) });
    }
  };

  worker.onerror = (e: ErrorEvent): void => {
    onWorkerError({ where: 'worker.onerror', message: e.message || String(e) });
  };

  /**
   * 等 worker 报 ready（它先报 ready 再装载 —— 否则装载里一抛异常宿主就永远等不到）。
   */
  function waitReady(): Promise<void> {
    return new Promise((resolve, reject) => {
      const t0 = performance.now();
      const tick = (): void => {
        if (ready) return resolve();
        if (dead) return reject(new Error(errors.join(' | ') || 'Worker 启动失败'));
        if (performance.now() - t0 > CALL_TIMEOUT_MS) return reject(new Error('Worker 启动超时'));
        window.setTimeout(tick, 20);
      };
      tick();
    });
  }

  return {
    link,
    host,
    async start(): Promise<void> {
      const vs = viewSize();
      // 槽不在这里建：起来之前每页都没有内容，先摆一排空白页画布等于在失败页上画了
      //   一堆"看起来像是文档"的白块。第一次状态（只有 boot 成功排完版才会发）到达时
      //   由 onState 的 syncPages 建槽，那一拍之后画布才会被贴。
      post({
        t: 'boot',
        ts: 0,
        glue: assets.glue,
        // wasm 显式给了就按它取（开发服务器的根不是仓库根时靠这一条）。
        wasm: assets.wasm ?? '',
        bust: assets.bust ?? '',
        exportName: 'CreateHEditor',
        fonts: assets.fonts,
        fontMode: 'full',
        dpr: dpr(),
        viewW: vs.w,
        viewH: vs.h,
        density: opts.density,
        empty: !!opts.empty,
      });
      await waitReady();
      host.start();
      // 首帧：引擎装载时已经排完画完，这边只差"把像素搬上画布"。
      await waitOp('present', { t: 'do', name: 'present', args: {} });
      host.finish();
    },
    destroy(): void {
      disposed = true;
      dead = true;
      rejectPending('编辑器已销毁');
      store?.destroy();
      worker.terminate();
    },
  };
}
