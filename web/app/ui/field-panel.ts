// 域面板：只做输入与按钮，插入、求值、缓存与流提示全在库那一侧。
//
// 域只能插在页眉页脚里：面板先读出当前流（activeStorySlot），在正文时提示先双击页眉或
//   页脚进入编辑，插入按钮仍可点，被拒后把原因写到状态行。
// 面板分两段讲清楚：上半段是"插入哪个域"，下半段是"域显示什么值"（打印日期与文档属性由
//   宿主提供）；页码格式与已插入域列表各自成节，底下留一行状态。
import type { Editor, FieldKind, PageNumberFormat } from '../../src/index';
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
 * 域种类在面板上的中文名。
 * @param kind 域种类
 * @returns 中文名
 */
function kindLabel(kind: FieldKind): string {
  if (kind === 'pageNumber') return '页码';
  if (kind === 'pageCount') return '总页数';
  if (kind === 'printDate') return '打印日期';
  return '文档属性';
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

  /**
   * 分节标题。
   * @param text 标题文字
   * @returns 分节标题元素
   */
  const groupTitle = (text: string): HTMLDivElement => {
    const g = document.createElement('div');
    g.className = 'heditor-props__group';
    g.textContent = text;
    return g;
  };

  /**
   * 一行"标签 + 控件"。
   * @param text 标签文字
   * @param cls 附加类名（可空）
   * @returns 行元素与标签元素
   */
  const makeRow = (text: string, cls = ''): { row: HTMLLabelElement; label: HTMLSpanElement } => {
    const row = document.createElement('label');
    row.className = cls ? `heditor-props__row ${cls}` : 'heditor-props__row';
    const label = document.createElement('span');
    label.className = 'heditor-props__label';
    label.textContent = text;
    row.appendChild(label);
    return { row, label };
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

  /**
   * 一个文本输入框。
   * @param act 标识（写到 data-act）
   * @param placeholder 占位提示
   * @returns 输入框
   */
  const inputOf = (act: string, placeholder: string): HTMLInputElement => {
    const input = document.createElement('input');
    input.type = 'text';
    input.className = 'heditor-props__input';
    input.dataset.act = act;
    input.placeholder = placeholder;
    return input;
  };

  // 一、插入域：点按钮就把域插到当前光标处（只在页眉页脚里生效）。
  body.appendChild(groupTitle('插入到页眉 / 页脚'));
  const insertRow = document.createElement('div');
  insertRow.className = 'heditor-props__row';
  const pageNumberBtn = buttonOf('field-page-number', '页码');
  const pageCountBtn = buttonOf('field-page-count', '总页数');
  const printDateBtn = buttonOf('field-print-date', '打印日期');
  insertRow.append(pageNumberBtn, pageCountBtn, printDateBtn);
  body.appendChild(insertRow);

  const propRow = makeRow('文档属性域');
  const propName = inputOf('field-prop-name', '属性名（如 姓名）');
  const propBtn = buttonOf('field-doc-property', '插入');
  propRow.row.append(propName, propBtn);
  body.appendChild(propRow.row);

  // 二、域显示的内容：打印日期域与文档属性域的文字由这里统一提供。
  body.appendChild(groupTitle('域显示的内容（由你填写）'));
  const ctxHint = document.createElement('div');
  ctxHint.className = 'heditor-props__hint';
  ctxHint.textContent =
    '域在文档里只是占位：打印日期域显示下面的日期，文档属性域显示同名属性的值。改完点“应用并刷新域”，已有的域一起更新。';
  body.appendChild(ctxHint);

  const dateRow = makeRow('打印日期');
  const printDateInput = inputOf('field-print-date-input', '如 2026-12-19');
  dateRow.row.appendChild(printDateInput);
  body.appendChild(dateRow.row);

  const ctxPropRow = makeRow('文档属性');
  const ctxPropName = inputOf('field-ctx-prop-name', '属性名');
  const propValue = inputOf('field-prop-value', '属性值');
  ctxPropRow.row.append(ctxPropName, propValue);
  body.appendChild(ctxPropRow.row);

  const applyRow = document.createElement('div');
  applyRow.className = 'heditor-props__row heditor-props__row--end';
  const applyBtn = buttonOf('field-apply-context', '应用并刷新域');
  applyRow.appendChild(applyBtn);
  body.appendChild(applyRow);

  // 三、页码设置：格式与起始页码作用在整节上。
  body.appendChild(groupTitle('页码设置'));
  const numFormatRow = makeRow('格式');
  const numFormat = document.createElement('select');
  numFormat.className = 'heditor-props__input heditor-props__select';
  numFormat.dataset.act = 'field-numbering-format';
  const formats: Array<[PageNumberFormat, string]> = [
    ['arabic', '阿拉伯数字（1, 2, 3）'],
    ['romanUpper', '大写罗马（I, II, III）'],
    ['romanLower', '小写罗马（i, ii, iii）'],
    ['chinese', '中文数字（一, 二, 三）'],
  ];
  for (const [value, text] of formats) {
    const option = document.createElement('option');
    option.value = value;
    option.textContent = text;
    numFormat.appendChild(option);
  }
  numFormatRow.row.appendChild(numFormat);
  body.appendChild(numFormatRow.row);

  const numStartRow = makeRow('起始页码');
  const numStart = document.createElement('input');
  numStart.type = 'number';
  numStart.min = '1';
  numStart.max = '9999';
  numStart.value = '1';
  numStart.className = 'heditor-props__input';
  numStart.dataset.act = 'field-numbering-start';
  const numberingBtn = buttonOf('field-numbering-apply', '应用页码');
  numStartRow.row.append(numStart, numberingBtn);
  body.appendChild(numStartRow.row);

  // 四、已插入的域：列出来看现在插了哪些、显示什么。
  body.appendChild(groupTitle('已插入的域'));
  const list = document.createElement('div');
  list.className = 'heditor-link__list';
  list.dataset.act = 'field-list';
  body.appendChild(list);

  const status = document.createElement('div');
  status.className = 'heditor-field__status';
  status.dataset.act = 'field-status';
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

  // 面板里已知的文档属性（名称 → 值）：应用时整体提交，别把之前设过的属性冲掉。
  const props: Record<string, string> = {};
  let seeded = false;

  /**
   * 首次打开时从文档里已有的域回填当前上下文（打印日期、各文档属性）。
   */
  const seedContext = async (): Promise<void> => {
    if (seeded) return;
    seeded = true;
    const all = await editor.fields();
    for (const f of all) {
      if (f.kind === 'docProperty' && f.name && !(f.name in props)) props[f.name] = f.cache;
      if (f.kind === 'printDate' && printDateInput.value === '') printDateInput.value = f.cache;
    }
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
   * 重读域列表：每条显示种类、所在位置与当前显示值，空时显示空态。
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
      const shown = f.kind === 'docProperty' ? `${f.name}=${f.cache}` : f.cache || '（空）';
      row.textContent = `${kindLabel(f.kind)}（${f.kind}）· ${slot} · 显示「${shown}」`;
      list.appendChild(row);
    }
  };

  /**
   * 重读页码设置：回填格式下拉与起始页码。
   */
  const refreshNumbering = async (): Promise<void> => {
    const n = await editor.pageNumbering();
    numFormat.value = n.format;
    numStart.value = String(n.start);
  };

  /**
   * 插入一枚域并回写提示。
   * @param kind 域种类
   * @param name 属性名（只有文档属性域用）
   */
  const insert = (kind: FieldKind, name: string): void =>
    run(async () => {
      const ok = await editor.insertField(kind, name);
      await refreshStory();
      await refreshFields();
      if (!ok) {
        status.textContent = '插入被拒：域只能加在页眉或页脚里（先双击页眉 / 页脚再插入）';
        return;
      }
      status.textContent = `已插入${kindLabel(kind)}域`;
    });

  pageNumberBtn.addEventListener('click', () => insert('pageNumber', ''));
  pageCountBtn.addEventListener('click', () => insert('pageCount', ''));
  printDateBtn.addEventListener('click', () => insert('printDate', ''));
  propBtn.addEventListener('click', () => insert('docProperty', propName.value.trim()));

  numberingBtn.addEventListener('click', () => {
    // 取值在点下去那一刻捕获：面板打开时的首次回填还在队列里，等排到再读会把用户刚填的盖掉。
    const format = numFormat.value as PageNumberFormat;
    const start = Math.trunc(Number(numStart.value));
    run(async () => {
      // 面板上点应用就是"按这个格式、从这个数起编号"：显式带上 restart。
      const changed = await editor.setPageNumbering({ format, start, restart: true });
      await refreshNumbering();
      await refreshFields();
      status.textContent = changed ? '已更新页码格式' : '页码格式未变或被拒';
    });
  });

  applyBtn.addEventListener('click', () => {
    // 同样在点下去那一刻取值，避免和打开面板时的回填赛跑。
    const date = printDateInput.value;
    const name = ctxPropName.value.trim();
    const value = propValue.value;
    run(async () => {
      if (name) props[name] = value;
      const changed = await editor.setFieldContext({
        printDate: date,
        docProperties: { ...props },
      });
      await refreshStory();
      await refreshFields();
      status.textContent = changed ? '已更新域显示内容' : '内容未变';
    });
  });

  run(async () => {
    await seedContext();
    await refreshStory();
    await refreshNumbering();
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
