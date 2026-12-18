// 查找替换面板：只做输入与按钮，命中与高亮全在库那一侧。
//
// 面板不持有查找状态：每次动作都读库返回的现状刷新计数，于是工具条与公开面说的是同一份。
import type { Editor, FindResult, ReplaceResult } from '../../src/index';
import type { Component } from './types';

/**
 * 面板参数。
 */
export interface FindPanelOptions {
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
 * 造一个查找替换面板。
 * @param o 参数
 * @returns 组件
 */
export function createFindPanel(o: FindPanelOptions): Component {
  const editor = o.editor;
  const el = document.createElement('div');
  el.className = 'heditor-props';

  const bar = document.createElement('div');
  bar.className = 'heditor-props__bar';
  const title = document.createElement('span');
  title.className = 'heditor-props__title';
  title.textContent = '查找替换';
  const close = document.createElement('button');
  close.type = 'button';
  close.className = 'heditor-props__close';
  close.dataset.act = 'find-close';
  close.title = '关闭';
  close.setAttribute('aria-label', '关闭');
  close.textContent = '\u00d7';
  close.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    o.dismiss();
  });
  bar.append(title, close);
  el.appendChild(bar);

  const body = document.createElement('div');
  body.className = 'heditor-props__body';
  el.appendChild(body);

  /**
   * 一行标签加控件的行。
   * @param label 标签文字
   * @returns 行元素
   */
  const rowOf = (label: string): HTMLElement => {
    const row = document.createElement('label');
    row.className = 'heditor-props__row';
    const span = document.createElement('span');
    span.className = 'heditor-props__label';
    span.textContent = label;
    row.appendChild(span);
    body.appendChild(row);
    return row;
  };

  /**
   * 一个动作按钮。
   * @param act 标识（写到 data-act）
   * @param text 按钮文字
   * @returns 按钮
   */
  const buttonOf = (act: string, text: string): HTMLButtonElement => {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'heditor-props__cancel';
    b.dataset.act = act;
    b.textContent = text;
    return b;
  };

  const findRow = rowOf('查找');
  const findInput = document.createElement('input');
  findInput.type = 'text';
  findInput.className = 'heditor-props__input';
  findInput.dataset.act = 'find-input';
  findInput.placeholder = '要查找的文字';
  findRow.appendChild(findInput);

  const optionRow = rowOf('选项');
  const caseBox = document.createElement('input');
  caseBox.type = 'checkbox';
  caseBox.className = 'heditor-props__check';
  caseBox.dataset.act = 'find-case';
  const caseText = document.createElement('span');
  caseText.textContent = '区分大小写';
  optionRow.append(caseBox, caseText);

  const navRow = document.createElement('div');
  navRow.className = 'heditor-props__row';
  const prev = buttonOf('find-prev', '上一个');
  const next = buttonOf('find-next', '下一个');
  const status = document.createElement('span');
  status.className = 'heditor-find__status';
  status.dataset.act = 'find-status';
  status.textContent = '—';
  navRow.append(prev, next, status);
  body.appendChild(navRow);

  const replaceRow = rowOf('替换为');
  const replaceInput = document.createElement('input');
  replaceInput.type = 'text';
  replaceInput.className = 'heditor-props__input';
  replaceInput.dataset.act = 'replace-input';
  replaceInput.placeholder = '替换成什么（可留空）';
  replaceRow.appendChild(replaceInput);

  const actRow = document.createElement('div');
  actRow.className = 'heditor-props__row';
  const one = buttonOf('replace-one', '替换');
  const all = buttonOf('replace-all', '全部替换');
  actRow.append(one, all);
  body.appendChild(actRow);

  // 动作串行：连点"下一个"两下必须按顺序各翻一处，输入框边打边查也不能乱序回写计数。
  let chain: Promise<void> = Promise.resolve();
  /**
   * 排一项动作到队尾，失败只写到计数栏。
   * @param task 要做的事
   */
  const run = (task: () => Promise<void>): void => {
    chain = chain.then(task, task).catch((e: unknown) => {
      status.textContent = String(e);
    });
  };

  /**
   * 把一次结果写进计数栏。
   * @param res 命中的现状
   */
  const show = (res: FindResult): void => {
    if (findInput.value === '') {
      status.textContent = '—';
    } else if (res.matches.length === 0) {
      status.textContent = '无命中';
    } else if (res.current >= 0) {
      status.textContent = `${res.current + 1} / ${res.matches.length}`;
    } else {
      status.textContent = `共 ${res.matches.length} 处`;
    }
  };

  /**
   * 按输入框现值的查找词重查并刷新计数。
   * @returns 结果
   */
  const refind = async (): Promise<FindResult> => {
    const res = await editor.find(findInput.value, { matchCase: caseBox.checked });
    show(res);
    return res;
  };

  findInput.addEventListener('input', () => {
    run(async () => {
      await refind();
    });
  });
  caseBox.addEventListener('change', () => {
    run(async () => {
      await refind();
    });
  });
  findInput.addEventListener('keydown', (ev) => {
    if (ev.key !== 'Enter') return;
    ev.preventDefault();
    run(async () => {
      show(ev.shiftKey ? await editor.findPrev() : await editor.findNext());
    });
  });
  prev.addEventListener('click', () => {
    run(async () => {
      show(await editor.findPrev());
    });
  });
  next.addEventListener('click', () => {
    run(async () => {
      show(await editor.findNext());
    });
  });
  one.addEventListener('click', () => {
    run(async () => {
      const res: ReplaceResult = await editor.replaceCurrent(replaceInput.value);
      if (!res.replaced) {
        status.textContent = '没有可替换的命中';
        return;
      }
      show(res);
    });
  });
  all.addEventListener('click', () => {
    run(async () => {
      const n = await editor.replaceAll(replaceInput.value);
      status.textContent = `已替换 ${n} 处`;
    });
  });
  replaceInput.addEventListener('keydown', (ev) => {
    if (ev.key !== 'Enter') return;
    ev.preventDefault();
    one.click();
  });

  return {
    el,
    /**
     * 面板每次打开都是新的一份，这里只为与其它组件同形。
     */
    update(): void {},
  };
}
