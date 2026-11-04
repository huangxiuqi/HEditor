// 探针的场地：Playwright 负责浏览器生命周期，这一层只补探针自己的三件事。
//
// 三件事都不该由每个 spec 重复一遍：打开示例页并等到就绪（注入页面侧门面）、
// 求值一个页面函数、求值之后等宿主排空。第三条是 Worker 传输的必要条件：
//   门面是异步的，不排空就拿到上一拍的快照，断言会拿旧值判定，看起来只是某条莫名红了。
import { fileURLToPath } from 'node:url';

import { expect, test as base, type CDPSession, type Page } from '@playwright/test';

// 只为拿到 window.__demo / window.__T 的全局声明，不执行页面侧代码。
import type {} from '../page/facade';

// 页面侧门面的构建产物：由 npm run build:testapi 生成，内容是 tests/page/facade.ts。
const TESTAPI = fileURLToPath(new URL('../../dist/testapi.js', import.meta.url));

// 配置里可以覆盖的探针选项。
export type ProbeOptions = {
  // wasm 产物目录，相对仓库根。
  wasmDir: string;
  // 页面根路径：构建产物在 /web/dist-app/，Vite 源码直连在 /。
  pageBase: string;
};

// 页面文件名与其余参数。
export type OpenOptions = {
  // 页面文件名，例如 index.html 或 multi.html。
  file: string;
  // 额外的查询参数，例如造致命档用的 glue。
  query?: Record<string, string>;
  // 视口；不传就用配置里的 1500x1200。
  viewport?: { width: number; height: number };
};

// 按文件名打开探针页的函数，由 fixture 注入。
export type OpenPage = (file: string, more?: Omit<OpenOptions, 'file'>) => Promise<ProbePage>;

// 示例页与多实例页暴露的启动标志，测试里按它判就绪或失败。
type BootWindow = Window & {
  __demoReady?: boolean;
  __demoStartError?: string;
};

// 每个探针页都装的两个查询器：找不到就抛，判据不拿 null 做断言。
//
// 与门面分开装：没有诊断面的页面（multi 页、错误面）也要能用 —— 判据片段里
//   写 Q('.heditor-menu') 不该因为页面没带 debug=1 就报未定义。
const DOM_HELPERS = `(function () {
  window.Q = function (sel) {
    var el = document.querySelector(sel);
    if (!el) throw new Error('页面上没有这个元素：' + sel);
    return el;
  };
  window.QA = function (sel) {
    return Array.prototype.slice.call(document.querySelectorAll(sel));
  };
  // 下拉不是原生 select：值是触发器上的字，选项在浮层里，两项都要自己点。
  //   它是纯 DOM 工具，与诊断面无关，所以和 Q / QA 一起常驻。
  window.SELECT = {
    selected: function (act) {
      var t = document.querySelector('.heditor-select[data-act="' + act + '"] .heditor-select__text');
      return t ? t.textContent : '';
    },
    value: function (act) {
      var el = document.querySelector('.heditor-select[data-act="' + act + '"]');
      return el ? (el.dataset.value || '') : '';
    },
    pick: function (act, value) {
      var trig = document.querySelector('.heditor-select[data-act="' + act + '"]');
      if (!trig) throw new Error('没有这个下拉：' + act);
      trig.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, button: 0 }));
      var item = document.querySelector(
        '.heditor-select__item[data-value="' + String(value).replace(/"/g, '\\\\"') + '"]',
      );
      if (!item) throw new Error('下拉里没有这一项：' + act + ' = ' + value);
      item.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, button: 0 }));
      return true;
    },
  };
})();`;

// 求值后的排空表达式：把页面上所有编辑器实例的待发消息推完。
const DRAIN = `(async () => {
  const w = window;
  const handles = [w.__demo, w.__demoA, w.__demoB].filter(Boolean);
  // 已销毁的实例在读到它的一刻就会抛，排空不是判据，逐个别吞掉。
  for (const h of handles) {
    try {
      if (typeof h.flush === 'function') await h.flush();
    } catch (e) { /* 已销毁 */ }
  }
  return true;
})()`;


// 带探针选项与 open 工厂的 test，写法与普通 Playwright 测试相同。
export const test = base.extend<
  ProbeOptions & { open: OpenPage }
>({
  wasmDir: ['build/wasm/web', { option: true }],
  pageBase: ['/web/dist-app/', { option: true }],
  open: async ({ page, pageBase }, use) => {
    await use((file, more) => ProbePage.open(page, { file, pageBase, ...more }));
  },
});

export { expect };

/**
 * 一页探针对象：负责导航、求值、截图、按需下发原始 CDP 事件。
 *
 * 页面里执行的代码是字符串字面量，与旧探针逐条对应，便于迁移时逐条对拍。
 */
export class ProbePage {
  private session: CDPSession | null = null;

  private constructor(
    // 底层 Playwright 页面。
    readonly page: Page,
    // 实际打开的地址，报告里用它复核口径。
    readonly url: string,
  ) {}

  /**
   * 打开示例页并等到宿主报就绪。
   *
   * 装载最多等两轮：一轮正常路径，一轮给传输层抖动留退路。四 worker 同时起首屏时偶发
   *   页面只剩一条横幅 —— 既没有 __demoReady 也没有 __demoStartError，说明模块脚本压根
   *   没跑起来（脚本拉取失败不会触发页面里的任何错误路径）。装载本身只要半秒，
   *   30 秒还没就绪就当失败，重来一次比等满 90 秒再报一句"超时"有用。
   *
   * @param page Playwright 页面
   * @param opts 页面文件名与页面根路径
   * @returns 就绪的探针页对象
   */
  static async open(page: Page, opts: OpenOptions & { pageBase: string }): Promise<ProbePage> {
    if (opts.viewport) await page.setViewportSize(opts.viewport);
    // debug 不给默认值：页面对它是 has 判断，给了 '0' 也算开。诊断面的判据要求它缺席。
    const params = new URLSearchParams(opts.query ?? {});
    const url = opts.pageBase + opts.file + '?' + params.toString();

    // 装载期的 console 与未捕获异常全收着：起不来的原因通常只在这里出现。
    const bootLog: string[] = [];
    page.on('console', (m) => bootLog.push(m.type() + ': ' + m.text()));
    page.on('pageerror', (e) => bootLog.push('uncaught: ' + e.message));

    for (let attempt = 0; attempt < 2; attempt++) {
      await page.goto(url);
      try {
        await page.waitForFunction(() => {
          const w = window as BootWindow;
          return w.__demoReady === true || !!w.__demoStartError;
        }, undefined, { timeout: 30_000 });
        break;
      } catch (e) {
        if (attempt === 1) {
          throw new Error('页面没有就绪（两次）：' + String((e as Error).message) +
            '；装载期日志：' + (bootLog.slice(-8).join(' | ') || '（空）'));
        }
      }
    }

    const failed = await page.evaluate(() => (window as BootWindow).__demoStartError);
    if (failed) throw new Error('页面启动失败：' + failed);
    await page.addScriptTag({ content: DOM_HELPERS });
    // 门面只在有诊断面的页面上装：multi 页挂的是 __demoA / __demoB，错误面可能压根没起来，
    //   而没带 debug=1 的页面访问 diag 会抛（那是产品守卫，不是缺陷）——先探一次再决定装不装。
    const hasDiag = await page.evaluate(() => {
      const w = window as unknown as { __demo?: { diag?: unknown } };
      try {
        return !!(w.__demo && w.__demo.diag);
      } catch {
        return false;
      }
    });
    if (hasDiag) await page.addScriptTag({ path: TESTAPI });
    return new ProbePage(page, url);
  }

  /**
   * 在页面里求值一个函数，函数体内直接用 window.__T 与 window.__demo。
   *
   * 判据与页面之间只有这一条边界：函数体由 tsc 检查，参数走 evaluate 的第二实参
   *   （值不拼进源码），返回值类型从函数签名推出。页面侧代码用全局名而不是解构别名，
   *   因为函数体会被序列化后在页面里重建，外部作用域一概不可见。
   *
   * 没有 debug=1 的页面不注入门面，那里的函数体只能碰 window.__demo 与 Q / QA。
   *
   * @param fn 页面函数，可带一个可序列化参数
   * @param arg 传给页面函数的参数
   * @returns 该函数的返回值
   */
  async run<T, A = void>(fn: (arg: A) => T | Promise<T>, arg?: A): Promise<T> {
    // 两处 cast 只在这一层出现：Playwright 的 PageFunction 要求参数与返回可序列化，
    //   而判据的读数形状由 tests/page 的类型钉住，不在这里再描述一遍。
    const out = await this.page.evaluate(fn as never, arg as never) as T;
    await this.page.evaluate(DRAIN);
    return out;
  }

  /**
   * 往真实 textarea 派一条 keydown（走页面的 onKeyDown，不是引擎 API）。
   *
   * 修饰键用对象给，不拼源码：拼字符串时一个引号写错就是整条判据被 SyntaxError 打死。
   *
   * @param k key 字段
   * @param mods 修饰键，例如 { ctrlKey: true }
   */
  async key(k: string, mods: Record<string, boolean> = {}): Promise<void> {
    await this.run((s) => {
      window.__T.IME().dispatchEvent(new KeyboardEvent('keydown', {
        key: s.k, bubbles: true, cancelable: true, ...s.mods,
      }));
    }, { k, mods });
  }

  /**
   * 下发一条原始 CDP 命令。
   *
   * 输入事件的形状（虚拟键码、modifiers、clickCount）是判据的一部分，
   * 换成 page.keyboard 的封装就不再是同一批事件。
   *
   * @param method 命令名，例如 Input.dispatchKeyEvent
   * @param params 命令参数
   * @returns 命令返回值
   */
  async send(method: string, params: Record<string, unknown> = {}): Promise<unknown> {
    this.session ??= await this.page.context().newCDPSession(this.page);
    // 命令名在这里是字符串常量（协议表），CDPSession 的类型是逐命令枚举，
    //   直接放行会要求把每一种参数形状都写出来，而这一层只做转发。
    //   bind 不能省：把方法提出来单独调用会丢掉 this，报 _channel 未定义。
    const raw = this.session.send.bind(this.session) as unknown as
      (m: string, p?: Record<string, unknown>) => Promise<unknown>;
    return raw(method, params);
  }

  /**
   * 存一张截图，落在 Playwright 的产物目录里。
   *
   * @param name 文件名主干，扩展名由本方法补
   */
  async shot(name: string): Promise<void> {
    await this.page.screenshot({ path: test.info().outputPath(name + '.png'), fullPage: true });
  }
}
