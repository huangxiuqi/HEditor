import { simdProbeBytes, simdSupported } from './engine/simd';
import type { EngineLink, DomHost } from './host/dom';
import type { Args } from './input/keymap';
import type { Diag, Direct, PageMetricsReport } from './types';

/**
 * diag 是"debug 开关下的公开面"：成员不承诺稳定，所以参数与返回暂时是 unknown。
 * 这里只做转发，不加工 —— 加工会把"引擎报了什么"变成对它的猜测。
 *
 * 三类例外都不是加工，而是补上收尾：装载类要等重排重绘落地，返回值是那一拍的
 *   editStats（探针拿它当分母）；定位类要 present，否则画面停在旧位置；闪烁与相位
 *   只动状态、绝不 present —— 呈现会把上一次全量呈现的账冲成"只画了个光标"。
 *
 * @param link 引擎通道
 * @param dom DOM 宿主（装载类要它把这一拍收尾）
 * @param errors 页面级错误表（原地追加，诊断面只给切片）
 * @param syncConfig 把引擎的编辑模式与缩放读回配置影子
 * @returns 诊断面
 */
export function makeDiag(
  link: EngineLink,
  dom: DomHost,
  errors: string[],
  syncConfig: () => Promise<void>,
): Diag {
  /**
   * 现问引擎一个字符串。
   *
   * 不落进 snapshot：这些命令没有本地快照（审计、控件描述），只能走一次往返。
   *   等回来再转 String —— 直接 String(未 await 的 Promise) 得到 "[object Promise]"，
   *   而它会一路流进判据里，看起来只是"这个字段没有值"。
   * @param name 读命令名
   * @param args 参数
   * @returns 引擎那一刻的值（字符串化之后）
   */
  const str = async (name: string, args?: Args): Promise<string> =>
    String((await link.fresh(name, args)) ?? '');

  /**
   * 装载类收尾：写完等一次收尾，返回那一拍的账。
   */
  const settleAs = async (name: string, args: Args): Promise<unknown> => {
    await link.write(name, args);
    await link.settle(name);
    // 装载与设置类命令会直接改引擎的编辑模式与缩放（样例自带表单模式、场景带缩放），
    //   而库那份配置是影子 —— 不同步回来的话，下一次 configure 会按过期的差集算，
    //   于是"切成文档模式"变成空操作。
    await syncConfig();
    return link.snapshot('editStats');
  };

  return {
    stats: () => link.snapshot('stats'),
    // 选区两端在引擎里是全局流位置，对外是 {段号, 段内偏移}；诊断要的是前者。
    selectionRaw: () => link.snapshot('selectionReport'),
    dragState: () => (dom.drag ? dom.drag.state() : null),
    dragSettled: () => (dom.drag ? dom.drag.settled() : Promise.resolve()),
    editStats: () => link.snapshot('editStats'),
    auditFrame: () => link.fresh('auditFrame'),
    auditBase: () => link.fresh('auditBase'),
    auditPage: () => link.fresh('auditPage'),
    auditLayout: () => link.fresh('auditLayout'),
    auditTables: () => link.fresh('auditTables'),
    auditControls: () => link.fresh('auditControls'),
    auditCompile: () => link.fresh('auditCompile'),
    docTree: () => link.fresh('docTree'),
    auditGlyphPages: () => link.fresh('auditGlyphPages'),
    selfCheck: () => link.fresh('selfCheck'),
    markCheck: () => link.fresh('markCheck'),
    pageMetrics: () => link.fresh('pageMetrics') as Direct<PageMetricsReport>,
    present: () => void dom.repaint(),
    controls: () => link.snapshot('controls'),
    bracketSlots: () => link.fresh('bracketSlots'),
    hit: (x: number, y: number) => link.fresh('hit', { x, y }),
    controlAt: (x: number, y: number) => link.fresh('controlAt', { x, y }),
    describeControls: () => str('describeControls'),
    // 下面几条读的是随状态推过来的快照：同步值。
    blockedEdits: () => link.snapshot('blockedEdits'),
    pagesWrittenThisFrame: () => link.snapshot('pagesWrittenThisFrame'),
    pagePx: () => {
      const g = link.geom();
      return { w: g.pageW, h: g.pageH, gap: g.gap };
    },
    pageCanvases: () => dom.pagesEl.querySelectorAll('canvas').length,
    pageCanvasList: () => [...dom.pagesEl.querySelectorAll('canvas')],
    prewarmPage: (page: number) => {
      // 预热是"捎带的一件事"，不是命令：Worker 传输下它是一次异步往返，没人等它，
      //   拒掉的话会变成未处理的 Promise（页面级错误面会红）。这里只收掉拒绝。
      const p = link.fresh('prewarmPage', { page });
      void p.catch(() => undefined);
    },
    bench: () => link.fresh('bench'),
    caretReport: () => link.snapshot('caretReport'),
    caretLive: () => link.snapshot('caretFlowLive'),
    env: () => ({
      ua: navigator.userAgent,
      url: location.href,
      dpr: window.devicePixelRatio || 1,
      // heap 是随状态推过来的快照，同步读。
      heapMB: link.snapshot('heap') / 1048576,
    }),
    fonts: () => link.snapshot('stats'),
    blitStats: () => dom.blitStats(),
    lastBlit: () => null,
    focus: () => dom.focus(),
    clickAt: async (pt) => {
      const { x, y } = pt as { x: number; y: number };
      await dom.input.placeAt({ x, y });
    },
    selectCell: async (flow: number) => {
      await link.write('selectCellAtFlow', { flow });
      dom.finish();
    },
    removeControl: async (index: number, keepContent?: boolean) => {
      // 返回值必须是引擎的判定：表单模式里被 structureLock 拦下的删除是失败，
      //   硬写 true 会让"锁住了没删掉"看起来像"删掉了"。
      const ok = await link.write('removeControl', { i: index, keepContent: !!keepContent });
      if (ok) dom.finish();
      return !!ok;
    },

    // 光标与相位

    showCaret: (on) => link.write('phase', { on: !!on }),
    startBlink: () => dom.startBlink(),
    stopBlink: () => dom.stopBlink(),

    // 字体与窗口

    reloadFonts: async (mode) => {
      const m = mode === 'lazy' ? 'lazy' : 'full';
      await link.write('fonts', { mode: m });
      await link.settle('fonts');
      // 字体字节的账在 editStats 里（按需读发生在排版之后，快照会漏掉大头）。
      const st = link.snapshot('editStats') as {
        fontStorageBytes?: number;
        fontResidentBytes?: number;
      } | null;
      return {
        mode: m,
        bytes: Number((m === 'lazy' ? st?.fontStorageBytes : st?.fontResidentBytes) ?? 0),
      };
    },
    setFontCacheConfig: (blockSize, maxBlocks) =>
      link.write('setFontCacheConfig', { blockSize, blocks: maxBlocks }),
    setViewportAnchor: (first, count) => settleAs('viewport', { first, count }),

    // 能力探测的现场：supported 是库的判断，probe 是那段探针字节本身（判据可以
    //   自己跑一次 validate、再检查里面有没有 v128 指令，而不必只信这个结论）。
    simd: () => ({ supported: simdSupported(), probe: Array.from(simdProbeBytes()) }),

    errors: () => errors.slice(),
  };
}
