// 域面板：只做输入与按钮，插入、求值、缓存与流提示全在库那一侧。
//
// 域只能插在页眉页脚里：面板先读出当前流（activeStorySlot），在正文时提示先双击页眉或
//   页脚进入编辑，插入按钮仍可点，被拒后把原因写到状态行。
import type { Editor, FieldInfo, FieldKind } from '../../src/index';
import type { Component } from './types';

/**
 * 面板参数。
 */
export interface FieldPanelOptions {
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
 * 造一个域面板。
 * @param o 参数
 * @returns 组件
 */
export function createFieldPanel(o: FieldPanelOptions): Component {
  const editor = o.editor;
  const el = document.createElement('div');
  el.className = 'heditor-props';

  const bar = document.createElement('div');
  bar.className = 'heditor-props__bar';
  const title = document.createElement('span');
  title.className = 'heditor-props__title';
  title.textContent = '域';
  const close = document.createElement('button');
  close.type = 'button';
  close.className = 'heditor-props__close';
  close.dataset.act = 'field-close';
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

  const story = document.createElement('div');
  story.className = 'heditor-props__hint';
  story.dataset.act = 'field-story';
  story.textContent = '当前：正文（双击页眉或页脚进入编辑）';
  body.appendChild(story);

  const insertRow = document.createElement('div');
  insertRow.className = 'heditor-props__row';
  body.appendChild(insertRow);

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

  const pageNumberBtn = buttonOf('field-page-number', '页码');
  const pageCountBtn = buttonOf('field-page-count', '总页数');
  const printDateBtn = buttonOf('field-print-date', '打印日期');
  insertRow.append(pageNumberBtn, pageCountBtn, printDateBtn);

  const propRow = document.createElement('label');
  propRow.className = 'heditor-props__row';
  const propLabel = document.createElement('span');
  propLabel.className = 'heditor-props__label';
  propLabel.textContent = '文档属性';
  const propName = document.createElement('input');
  propName.type = 'text';
  propName.className = 'heditor-props__input';
  propName.dataset.act = 'field-prop-name';
  propName.placeholder = '属性名（如 姓名）';
  const propBtn = buttonOf('field-doc-property', '插入');
  propRow.append(propLabel, propName, propBtn);
  body.appendChild(propRow);

  const ctxRow1 = document.createElement('label');
  ctxRow1.className = 'heditor-props__row';
  const ctxLabel = document.createElement('span');
  ctxLabel.className = 'heditor-props__label';
  ctxLabel.textContent = '打印日期';
  const printDateInput = document.createElement('input');
  printDateInput.type = 'text';
  printDateInput.className = 'heditor-props__input';
  printDateInput.dataset.act = 'field-print-date-input';
  printDateInput.placeholder = '如 2026-12-19';
  ctxRow1.append(ctxLabel, printDateInput);
  body.appendChild(ctxRow1);

  const ctxRow2 = document.createElement('label');
  ctxRow2.className = 'heditor-props__row';
  const valLabel = document.createElement('span');
  valLabel.className = 'heditor-props__label';
  valLabel.textContent = '属性值';
  const propValue = document.createElement('input');
  propValue.type = 'text';
  propValue.className = 'heditor-props__input';
  propValue.dataset.act = 'field-prop-value';
  propValue.placeholder = '给上面属性名的值';
  const applyBtn = buttonOf('field-apply-context', '应用上下文');
  ctxRow2.append(valLabel, propValue, applyBtn);
  body.appendChild(ctxRow2);

  const listTitle = document.createElement('div');
  listTitle.className = 'heditor-link__title';
  listTitle.textContent = '域列表';
  body.appendChild(listTitle);
  const list = document.createElement('div');
  list.className = 'heditor-link__list';
  list.dataset.act = 'field-list';
  body.appendChild(list);

  const status = document.createElement('div');
  status.className = 'heditor-find__status';
  status.dataset.act = 'field-status';
  status.textContent = '—';
  body.appendChild(status);

  // 动作串行：连点按钮与回车不会乱序回写提示。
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
   * 刷新当前流提示：0 正文，1..3 页眉，4..6 页脚。
   */
  const refreshStory = async (): Promise<void> => {
    const slot = await editor.activeStorySlot();
    if (slot === 0) {
      story.textContent = '当前：正文（双击页眉或页脚进入编辑）';
      return;
    }
    story.textContent = slot <= 3 ? '当前：页眉（可插入域）' : '当前：页脚（可插入域）';
  };

  /**
   * 重读域列表：每条显示种类、属性名与缓存值，空时显示空态。
   */
  const refreshFields = async (): Promise<void> => {
    const all = await editor.fields();
    list.textContent = '';
    if (all.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'heditor-link__empty';
      empty.dataset.act = 'field-empty';
      empty.textContent = '还没有域';
      list.appendChild(empty);
      return;
    }
    for (const f of all) {
      const row = document.createElement('div');
      row.className = 'heditor-link__item';
      row.dataset.act = 'field-item';
      const slot = f.slot === 0 ? '正文' : f.slot <= 3 ? '页眉' : '页脚';
      const label = f.kind === 'docProperty' ? `${f.name}=${f.cache}` : f.cache || '（空）';
      row.textContent = `${f.kind} · ${slot} · ${label}`;
      list.appendChild(row);
    }
  };

  const insert = (kind: FieldKind, name: string): void =>
    run(async () => {
      const ok = await editor.insertField(kind, name);
      await refreshStory();
      await refreshFields();
      if (!ok) {
        status.textContent = '插入被拒（域只能插在页眉页脚、文档模式下）';
        return;
      }
      status.textContent = `已插入域：${kind}`;
    });

  pageNumberBtn.addEventListener('click', () => insert('pageNumber', ''));
  pageCountBtn.addEventListener('click', () => insert('pageCount', ''));
  printDateBtn.addEventListener('click', () => insert('printDate', ''));
  propBtn.addEventListener('click', () => insert('docProperty', propName.value.trim()));

  applyBtn.addEventListener('click', () => {
    run(async () => {
      const name = propName.value.trim();
      const value = propValue.value;
      const docProperties: Record<string, string> = {};
      if (name) docProperties[name] = value;
      const changed = await editor.setFieldContext({
        printDate: printDateInput.value,
        docProperties,
      });
      await refreshStory();
      await refreshFields();
      status.textContent = changed ? '已更新域上下文' : '上下文未变';
    });
  });

  run(async () => {
    await refreshStory();
    await refreshFields();
  });

  return {
    el,
    /**
     * 面板每次打开都是新的一份，这里只为与其它组件同形。
     */
    update(): void {},
  };
}
