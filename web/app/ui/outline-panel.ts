// 目录面板：只把 outline() 的大纲数据画成可点的列表，定位走 setCaret。
//
// 面板不缓存标题：每次打开与点「刷新」都重新读 editor.outline()，标题级别、文本与页号
//   全部来自引擎，宿主不扫段落也不自己算页。
import type { Editor, OutlineItem } from '../../src/index';
import type { Component } from './types';

/**
 * 面板参数。
 */
export interface OutlinePanelOptions {
  /**
   * 编辑器。
   */
  editor: Editor;

  /**
   * 收工：面板该关掉了。
   */
  dismiss(): void;
}

/**
 * 造一个目录面板。
 * @param o 参数
 * @returns 组件
 */
export function createOutlinePanel(o: OutlinePanelOptions): Component {
  const editor = o.editor;
  const el = document.createElement('div');
  el.className = 'heditor-props';

  const bar = document.createElement('div');
  bar.className = 'heditor-props__bar';
  const title = document.createElement('span');
  title.className = 'heditor-props__title';
  title.textContent = '目录';
  const refresh = document.createElement('button');
  refresh.type = 'button';
  refresh.className = 'heditor-props__close';
  refresh.dataset.act = 'outline-refresh';
  refresh.title = '刷新目录';
  refresh.setAttribute('aria-label', '刷新目录');
  refresh.textContent = '\u21bb';
  const close = document.createElement('button');
  close.type = 'button';
  close.className = 'heditor-props__close';
  close.dataset.act = 'outline-close';
  close.title = '关闭';
  close.setAttribute('aria-label', '关闭');
  close.textContent = '\u00d7';
  close.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    o.dismiss();
  });
  bar.append(title, refresh, close);
  el.appendChild(bar);

  const body = document.createElement('div');
  body.className = 'heditor-props__body';
  el.appendChild(body);

  const list = document.createElement('div');
  list.className = 'heditor-outline__list';
  list.dataset.act = 'outline-list';
  body.appendChild(list);

  const status = document.createElement('div');
  status.className = 'heditor-find__status';
  status.dataset.act = 'outline-status';
  status.textContent = '—';
  body.appendChild(status);

  // 动作串行：连点刷新与条目不会乱序回写列表。
  let chain: Promise<void> = Promise.resolve();
  /**
   * 排一项动作到队尾，失败只写到状态行。
   * @param task 要做的事
   */
  const run = (task: () => Promise<void>): void => {
    chain = chain.then(task, task).catch((e: unknown) => {
      status.textContent = String(e);
    });
  };

  /**
   * 渲染一条标题。
   * @param item 大纲条目
   * @returns 可点的按钮
   */
  const itemOf = (item: OutlineItem): HTMLButtonElement => {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'heditor-outline__item';
    b.dataset.act = 'outline-item';
    b.dataset.level = String(item.level);
    b.dataset.pos = String(item.pos);
    b.dataset.page = String(item.page);
    b.style.paddingLeft = `${8 + Math.max(0, item.level - 1) * 14}px`;
    const text = document.createElement('span');
    text.className = 'heditor-outline__text';
    text.textContent = item.text || '（空标题）';
    const page = document.createElement('span');
    page.className = 'heditor-outline__page';
    page.textContent = `第 ${item.page + 1} 页`;
    b.append(text, page);
    b.addEventListener('click', () => {
      run(async () => {
        await editor.setCaret(item.pos);
        status.textContent = `已定位：${item.text || '（空标题）'}`;
      });
    });
    return b;
  };

  /**
   * 重读大纲并重建列表。
   */
  const reload = async (): Promise<void> => {
    const items = await editor.outline();
    list.textContent = '';
    if (items.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'heditor-outline__empty';
      empty.dataset.act = 'outline-empty';
      empty.textContent = '没有标题：给段落设置标题级别后会出现在这里';
      list.appendChild(empty);
      status.textContent = '0 条';
      return;
    }
    for (const item of items) list.appendChild(itemOf(item));
    status.textContent = `${items.length} 条`;
  };

  refresh.addEventListener('click', () => {
    run(reload);
  });

  run(reload);

  return {
    el,
    /**
     * 面板每次打开都是新的一份，这里只为与其它组件同形。
     */
    update(): void {},
  };
}
