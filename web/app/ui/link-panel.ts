// 链接与书签面板：只做输入与按钮，链接区间、书签位置与跳转全在库那一侧。
//
// 面板不持有链接状态：每次动作后都回读 linkAt / bookmarks 刷新提示，工具条与公开面说的是同一份。
import type { Editor, LinkInfo } from '../../src/index';
import type { Component } from './types';

/**
 * 面板参数。
 */
export interface LinkPanelOptions {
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
 * 造一个链接与书签面板。
 * @param o 参数
 * @returns 组件
 */
export function createLinkPanel(o: LinkPanelOptions): Component {
  const editor = o.editor;
  const el = document.createElement('div');
  el.className = 'heditor-props';

  const bar = document.createElement('div');
  bar.className = 'heditor-props__bar';
  const title = document.createElement('span');
  title.className = 'heditor-props__title';
  title.textContent = '链接与书签';
  const close = document.createElement('button');
  close.type = 'button';
  close.className = 'heditor-props__close';
  close.dataset.act = 'link-close';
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

  const targetRow = rowOf('链接目标');
  const targetInput = document.createElement('input');
  targetInput.type = 'text';
  targetInput.className = 'heditor-props__input';
  targetInput.dataset.act = 'link-target';
  targetInput.placeholder = 'https://… 或 #书签';
  targetRow.appendChild(targetInput);

  const textRow = rowOf('链接文字');
  const textInput = document.createElement('input');
  textInput.type = 'text';
  textInput.className = 'heditor-props__input';
  textInput.dataset.act = 'link-text';
  textInput.placeholder = '留空：给选区设链接或改当前链接';
  textRow.appendChild(textInput);

  const linkRow = document.createElement('div');
  linkRow.className = 'heditor-props__row';
  const setBtn = buttonOf('link-set', '设定链接');
  const removeBtn = buttonOf('link-remove', '取消链接');
  const followBtn = buttonOf('link-follow', '跟随');
  linkRow.append(setBtn, removeBtn, followBtn);
  body.appendChild(linkRow);

  const nameRow = rowOf('书签名');
  const nameInput = document.createElement('input');
  nameInput.type = 'text';
  nameInput.className = 'heditor-props__input';
  nameInput.dataset.act = 'bookmark-name';
  nameInput.placeholder = '唯一名字';
  nameRow.appendChild(nameInput);

  const markRow = document.createElement('div');
  markRow.className = 'heditor-props__row';
  const insertBtn = buttonOf('bookmark-insert', '插入书签');
  const removeMarkBtn = buttonOf('bookmark-remove', '删除书签');
  const gotoBtn = buttonOf('bookmark-goto', '定位书签');
  markRow.append(insertBtn, removeMarkBtn, gotoBtn);
  body.appendChild(markRow);

  const hint = document.createElement('div');
  hint.className = 'heditor-props__hint';
  hint.dataset.act = 'link-hint';
  hint.textContent = 'Ctrl/Cmd+单击链接文字可直接跟随';
  body.appendChild(hint);

  const listTitle = document.createElement('div');
  listTitle.className = 'heditor-link__title';
  listTitle.textContent = '书签列表';
  body.appendChild(listTitle);
  const markList = document.createElement('div');
  markList.className = 'heditor-link__list';
  markList.dataset.act = 'bookmark-list';
  body.appendChild(markList);

  const status = document.createElement('div');
  status.className = 'heditor-find__status';
  status.dataset.act = 'link-status';
  status.textContent = '—';
  body.appendChild(status);

  // 动作串行：连点按钮与输入框回车不会乱序回写提示。
  let chain: Promise<void> = Promise.resolve();
  /**
   * 排一项动作到队尾，失败只写到提示行。
   * @param task 要做的事
   */
  const run = (task: () => Promise<void>): void => {
    chain = chain.then(task, task).catch((e: unknown) => {
      status.textContent = String(e);
    });
  };

  /**
   * 刷新面板回显：当前链接目标与书签数量。
   * @returns 链接现状
   */
  const refresh = async (): Promise<LinkInfo | null> => {
    const info = await editor.linkAt();
    if (info) {
      targetInput.value = info.target;
      status.textContent = `链接：${info.target}`;
    } else if (status.textContent && status.textContent.startsWith('链接：')) {
      status.textContent = '—';
    }
    return info;
  };

  /**
   * 重读书签列表：每条给出定位按钮与删除按钮，无书签时显示空态。
   */
  const refreshBookmarks = async (): Promise<void> => {
    const all = await editor.bookmarks();
    markList.textContent = '';
    if (all.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'heditor-link__empty';
      empty.dataset.act = 'bookmark-empty';
      empty.textContent = '还没有书签';
      markList.appendChild(empty);
      return;
    }
    for (const b of all) {
      const row = document.createElement('div');
      row.className = 'heditor-link__row';
      const go = document.createElement('button');
      go.type = 'button';
      go.className = 'heditor-link__item';
      go.dataset.act = 'bookmark-item';
      go.dataset.name = b.name;
      go.dataset.page = String(b.page);
      go.textContent = `${b.name} · 第 ${b.page + 1} 页`;
      go.title = '定位到这个书签';
      go.addEventListener('click', () => {
        run(async () => {
          const ok = await editor.gotoBookmark(b.name);
          status.textContent = ok ? `已定位：${b.name}` : '书签不存在';
        });
      });
      const del = document.createElement('button');
      del.type = 'button';
      del.className = 'heditor-link__del';
      del.dataset.act = 'bookmark-del';
      del.dataset.name = b.name;
      del.textContent = '删除';
      del.title = '删除这个书签';
      del.addEventListener('click', (ev) => {
        ev.stopPropagation();
        run(async () => {
          const ok = await editor.removeBookmark(b.name);
          await refreshBookmarks();
          status.textContent = ok ? `已删除书签：${b.name}` : '书签不存在';
        });
      });
      row.append(go, del);
      markList.appendChild(row);
    }
  };

  setBtn.addEventListener('click', () => {
    run(async () => {
      const ok = await editor.setLink(targetInput.value.trim(), textInput.value);
      if (!ok) {
        status.textContent = '设定被拒';
        return;
      }
      await refresh();
      status.textContent = '已设链接';
    });
  });
  removeBtn.addEventListener('click', () => {
    run(async () => {
      const ok = await editor.removeLink();
      status.textContent = ok ? '已取消链接' : '光标处没有链接';
    });
  });
  followBtn.addEventListener('click', () => {
    run(async () => {
      const info = await editor.linkAt();
      if (!info) {
        status.textContent = '光标处没有链接';
        return;
      }
      if (!info.target.startsWith('#')) {
        // 外部链接由宿主打开：引擎只报目标，不替宿主开页面。
        window.open(info.target, '_blank', 'noopener');
        status.textContent = `已打开外部链接：${info.target}`;
        return;
      }
      status.textContent = (await editor.followLink()) ? '已跟到书签' : '书签不存在';
    });
  });
  insertBtn.addEventListener('click', () => {
    run(async () => {
      const ok = await editor.insertBookmark(nameInput.value.trim());
      const all = await editor.bookmarks();
      await refreshBookmarks();
      status.textContent = ok ? `已插书签（共 ${all.length} 个）` : '插入被拒';
    });
  });
  removeMarkBtn.addEventListener('click', () => {
    run(async () => {
      const ok = await editor.removeBookmark(nameInput.value.trim());
      await refreshBookmarks();
      status.textContent = ok ? '已删书签' : '书签不存在';
    });
  });
  gotoBtn.addEventListener('click', () => {
    run(async () => {
      status.textContent = (await editor.gotoBookmark(nameInput.value.trim()))
        ? '已定位书签'
        : '书签不存在';
      await refreshBookmarks();
    });
  });

  run(async () => {
    await refresh();
    await refreshBookmarks();
  });

  return {
    el,
    /**
     * 面板每次打开都是新的一份，这里只为与其它组件同形。
     */
    update(): void {},
  };
}
