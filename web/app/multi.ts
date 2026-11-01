/// <reference types="vite/client" />
// 同页两个实例：一个同线程、一个 Worker。
//
// 这一页守的是"多实例"这件事本身：两份引擎（一份在页面线程、一份在另一条线程）同时
//   跑，文本、光标、撤销栈、页画布互不影响；销毁其中一个，另一个照常编辑。
//   判据见 scripts/multi_probe.mjs。
import { createEditor } from '../src/index';
import type { Editor } from '../src/index';
import { mountChrome } from './ui';

declare global {
  interface Window {
    __demoA?: Editor;
    __demoB?: Editor;
    __editors?: Record<string, Editor>;
    __demoReady?: boolean;
  }
}

const TEXT_A = ['实例 A：左边这一栏', '', '这一栏的编辑不该影响右边。'].join('\n');
const TEXT_B = ['实例 B：右边这一栏', '', '这一栏有自己的引擎与画布。'].join('\n');

const chrome = mountChrome(document.getElementById('bar')!, 'HEditor · 两个实例', []);

/**
 * 造一个实例并把示例文本放进去。
 *
 * @param id 容器元素 id
 * @param text 初始文本
 * @returns 编辑器实例
 */
async function make(id: string, text: string): Promise<Editor> {
  const container = document.getElementById(id)!;
  const editor = await createEditor({
    container,
    chrome: true,
    debug: new URLSearchParams(location.search).has('debug'),
    // Worker 壳是构建产物，位置从页面往上找（与示例页同一口径）。
    assets: { worker: new URL('../dist/heditor_worker.js', new URL('.', location.href)).href },
  });
  await editor.setText(text);
  return editor;
}

async function boot(): Promise<void> {
  const a = await make('ed-a', TEXT_A);
  const b = await make('ed-b', TEXT_B);

  window.__demoA = a;
  window.__demoB = b;
  window.__editors = { a, b };

  // 事件处理器要容得下"另一个实例已经被销毁"：这一页支持逐个拆，拆除之后它照样会
  //   收到另一个实例的 change（监听器挂在各自实例上，不共享）。
  const describe = async (e: Editor): Promise<string> => {
    try {
      const [g, paras] = await Promise.all([e.geometry(), e.paragraphs()]);
      return `${paras.length} 段 / ${g.pages} 页`;
    } catch {
      return '已销毁';
    }
  };
  const report = (): void => {
    void (async () => chrome.say(`A ${await describe(a)} · B ${await describe(b)}`))();
  };
  a.on('change', report);
  b.on('change', report);
  report();

  window.__demoReady = true;

  if (import.meta.hot) {
    import.meta.hot.dispose(() => {
      void a.destroy();
      void b.destroy();
    });
  }
}

void boot();
