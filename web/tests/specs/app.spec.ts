// 示例宿主（web/app）的行为判据。
//
// smoke.spec 只回答"每个按钮点下去有反应"，挡得住崩溃、挡不住错的行为：右键菜单该给几项、
//   点在控件上与点在空白处给的东西一样不一样、Esc 关不关得掉、关掉之后编辑还能不能继续。
//   这一份补的就是那几条 —— 示例是使用者抄的模板，抄错的地方会被原样带到产品里。

import { check } from '../support/check';
import { test } from '../support/probe';
import { openEdit, finishEdit } from '../support/edit-helpers';

test.describe('示例宿主：右键菜单与属性面板', () => {
  test('右键菜单按目标给条目：空白处只有通用项，控件上多一段，Esc 关得掉', async ({ open }) => {
    const { probe, consoleErrors } = await openEdit(open);
    const state: Record<string, unknown> = {};

    const r = await probe.run(async () => {
      await LOAD.form(0);
      await H.flush();
      const stage = document.querySelector('.heditor-stage')!;
      const canvases = Array.from(document.querySelectorAll('.heditor-pages canvas'));
      // 关掉时浮层只是 hidden + 清空内容（元素留着复用），所以"开着"要同时看这两样。
      const menuEl = () => document.querySelector('.heditor-menu');
      const menuOpen = () => {
        const el = menuEl();
        return !!el && (el as HTMLElement).hidden !== true && el.children.length > 0;
      };
      const items = () =>
        Array.from(document.querySelectorAll('.heditor-menu .heditor-menu__item')).map(
          (n) => (n.textContent || '').trim());
      const heading = () => {
        const h = document.querySelector('.heditor-menu .heditor-menu__heading');
        return h ? (h.textContent || '').trim() : '';
      };
      const rightClick = (clientX: number, clientY: number) => {
        stage.dispatchEvent(new MouseEvent('contextmenu', {
          bubbles: true, cancelable: true, clientX, clientY, button: 2,
        }));
      };
      const closeByEsc = () =>
        document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
      const settle = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
      // 菜单由一次引擎往返算出条目再渲染：满载时两帧不够，等它出现（上限 2 秒）。
      //   等到点就是等渲染，不是改判据 —— 菜单始终不开时这个循环照样红。
      const until = async (fn: () => boolean) => {
        const t0 = performance.now();
        while (performance.now() - t0 < 2000) {
          if (fn()) return true;
          await new Promise((r) => requestAnimationFrame(r));
        }
        return fn();
      };

      // 一、空白处（第一页左上角，正文起点之上）：只有通用项，没有目标标题行。
      const c0 = canvases[0].getBoundingClientRect();
      rightClick(c0.left + 8, c0.top + 8);
      const blankOpen = await until(menuOpen);
      const blankItems = items();
      const blankHeading = heading();
      closeByEsc();
      await settle();
      const blankClosed = !menuOpen();

      // 二、控件上：把光标放进第一个字段的内容里，按光标自己的设备像素矩形定位
      //   （比"按磅换算"可靠：缩放与 DPR 都在 clip 里算好了）。
      await H.setCaret(7);
      await H.flush();
      const caret = await H.caret();
      const cpage = canvases[caret.page] || canvases[0];
      const cr = cpage.getBoundingClientRect();
      rightClick(cr.left + caret.rect.x + caret.rect.w * 0.5,
                 cr.top + caret.rect.y + caret.rect.h * 0.5);
      const onControlOpen = await until(menuOpen);
      const onControlItems = items();
      const onControlHeading = heading();
      closeByEsc();
      await settle();

      // 三、关掉之后编辑还能继续：菜单没把焦点或输入层留在自己身上。
      await H.setCaret(7);
      const typed = await H.type('后');
      await H.flush();

      return { blankOpen, blankItems, blankHeading, blankClosed,
               onControlOpen, onControlItems, onControlHeading, typed };
    });

    check(' 空白处右键弹出菜单', r.blankOpen === true, String(r.blankOpen));
    check(' 空白处没有目标标题行', r.blankHeading === '', r.blankHeading);
    // 条目文本带着快捷键提示（"撤销Ctrl+Z"），按前缀认。
    check(' 空白处有通用项（撤销在）', r.blankItems.some((t: string) => t.startsWith('撤销')),
          JSON.stringify(r.blankItems));
    check(' Esc 关得掉', r.blankClosed === true, String(r.blankClosed));
    check(' 控件上右键弹出菜单', r.onControlOpen === true, String(r.onControlOpen));
    check(' 控件上给出目标标题行', r.onControlHeading.startsWith('控件'),
          r.onControlHeading || '(空)');
    check('★ 控件上的条目比空白处多（通用项之外还有控件那一段）',
          r.onControlItems.length > r.blankItems.length,
          `${r.onControlItems.length} vs ${r.blankItems.length}`);
    check('★ 关掉菜单之后编辑照常', r.typed === true, String(r.typed));

    await finishEdit(probe, consoleErrors, state);
  });

  // 从菜单到面板：右键 → 属性… → 面板里回填的是不是当前那一份。
  //
  // 写回那一半由 props.spec 在公开面上钉（applyControlForm / setControlProp 的变化量
  //   与步骤语义）；这里只钉示例宿主自己那一段：菜单项在不在、面板开没开、回填对不对。
  //   两处合起来才是"面板 → 文档"整条路，分开是因为宿主那半只有 DOM 能验、契约那半
  //   只有公开面能验。
  test('属性面板：从菜单打开，回填的是当前那一份', async ({ open }) => {
    const { probe, consoleErrors } = await openEdit(open);
    const state: Record<string, unknown> = {};

    const r = await probe.run(async () => {
      await LOAD.form(0);
      await H.flush();
      const stage = document.querySelector('.heditor-stage')!;
      const canvases = Array.from(document.querySelectorAll('.heditor-pages canvas'));
      const settle = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));

      await H.setCaret(7);
      await H.flush();
      const caret = await H.caret();
      const cpage = canvases[caret.page] || canvases[0];
      const cr = cpage.getBoundingClientRect();
      stage.dispatchEvent(
        new MouseEvent('contextmenu', {
          bubbles: true, cancelable: true, button: 2,
          clientX: cr.left + caret.rect.x + caret.rect.w * 0.5,
          clientY: cr.top + caret.rect.y + caret.rect.h * 0.5,
        }),
      );
      await settle();
      const row = Array.from(document.querySelectorAll('.heditor-menu .heditor-menu__item')).find(
        (n) => (n.textContent || '').trim().startsWith('属性'),
      );
      const hasPropsItem = !!row;
      if (row) row.dispatchEvent(new MouseEvent('click', { bubbles: true }));
      await settle();

      const panel = document.querySelector('.heditor-props');
      const title = panel ? (panel.querySelector('.heditor-props__title')?.textContent || '').trim() : '';
      const input = panel ? panel.querySelector('input.heditor-props__input') : null;
      const before = input ? (input as HTMLInputElement).value : '';
      // 回填对不对：面板里那一项应当就是文档里这个字段现在的值。
      const keyField = Array.from(panel ? panel.querySelectorAll('.heditor-props__row') : []).find(
        (r) => (r.textContent || '').includes('编码'),
      );
      const keyInput = keyField ? keyField.querySelector('input') : null;
      const keyShown = keyInput ? (keyInput as HTMLInputElement).value : '';
      const c0 = (await H.form())[0];
      return { hasPropsItem, title, before, keyShown, key: c0 ? c0.key : '' };
    });

    check(' 控件菜单里有「属性…」', r.hasPropsItem === true, String(r.hasPropsItem));
    check(' 面板标题说清这是什么', r.title.startsWith('控件属性'), r.title);
    check(' 面板回填了当前值（不是空的）', r.before !== '', r.before);
    // 第一个输入框是字段的显示内容：改完它，文档里那一段文字要跟着变。
    check(' 面板回填的编码就是文档里那个字段', r.keyShown === r.key, `${r.keyShown} / ${r.key}`);


    await finishEdit(probe, consoleErrors, state);
  });
});
