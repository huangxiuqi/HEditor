// 域判据：页眉页脚里的页码 / 总页数 / 打印日期 / 文档属性，求值写缓存、按页绘制与撤销。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('域', () => {
  test('页脚域：页码与总页数按页求值、按页画出不同内容、一次撤销只退插入', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '页脚' });
      await H.flush();
      // 双击页脚区域进入页脚编辑，光标推到段末再插两枚域。
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      const numOk = await H.insertField('pageNumber');
      await H.flush();
      const cntOk = await H.insertField('pageCount');
      await H.flush();
      await D.stopBlink();
      const pages = (await H.geometry()).pages;
      const fields = await H.fields();
      const hf = await H.headerFooter();
      const footText = hf.footers[1].text;
      // 页脚带像素：第 1 页与第 2 页显示各自页码，所以两页的页脚带不同。
      const F = await PIX();
      const px = D.pagePx();
      const z = ZOOM();
      const bandInk = (page: number): number[] => {
        const base = page * (px.h + px.gap);
        const y0 = base + Math.round((heightPt - 45) * z);
        const y1 = base + Math.round((heightPt - 8) * z);
        const x0 = Math.round(50 * z);
        const x1 = F.w - x0;
        const out: number[] = [];
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            out.push(F.data[o], F.data[o + 1], F.data[o + 2]);
          }
        }
        return out;
      };
      const band0 = bandInk(0);
      const band1 = bandInk(1);
      const dark0 = band0.filter((_, i) => i % 3 === 0 && band0[i] < 200).length;
      let bandDiff = 0;
      for (let i = 0; i < band0.length; i += 3) {
        if (band0[i] !== band1[i] || band0[i + 1] !== band1[i + 1] ||
            band0[i + 2] !== band1[i + 2]) ++bandDiff;
      }
      // 一次撤销只退掉最后一枚域（求值写缓存不进撤销栈）。
      await H.undo();
      await H.flush();
      const afterUndo = await H.fields();
      const footAfterUndo = (await H.headerFooter()).footers[1].text;
      return {
        numOk, cntOk, pages, fields, footText, dark0, bandDiff, afterUndo, footAfterUndo,
      };
    });
    check('前提：多页文档且两枚域都插进页脚', r.numOk === true && r.cntOk === true &&
      r.pages >= 3 && r.fields.length === 2 && r.fields[0].kind === 'pageNumber' &&
      r.fields[0].slot === 5 && r.fields[1].kind === 'pageCount' && r.fields[1].slot === 5,
      JSON.stringify([r.numOk, r.cntOk, r.pages, r.fields]));
    check('★ 页码与总页数缓存写回：页码取最宽页号、总页数取总页数',
      r.fields[0].cache === String(r.pages) && r.fields[1].cache === String(r.pages) &&
        r.footText === '页脚' + String(r.pages) + String(r.pages),
      JSON.stringify([r.fields, r.footText]));
    check('★ 页脚按页画出真实内容：第 1 页页脚有墨且与第 2 页不同',
      r.dark0 > 0 && r.bandDiff > 0, JSON.stringify([r.dark0, r.bandDiff]));
    check('★ 一次撤销只退最后一枚域，求值不进撤销栈',
      r.afterUndo.length === 1 && r.afterUndo[0].kind === 'pageNumber' &&
        r.footAfterUndo === '页脚' + String(r.pages),
      JSON.stringify([r.afterUndo, r.footAfterUndo]));
  });

  test('页数变化：总页数缓存自动更新，改正文撤销后回到原值', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '共' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      await H.insertField('pageCount');
      await H.flush();
      const pagesBig = (await H.geometry()).pages;
      const cacheBig = (await H.fields())[0]?.cache ?? '';
      // 双击正文回正文：全选后用短文本替换，页数缩到一页。
      await clickAtPt(100, 300);
      await clickAtPt(100, 300);
      await until(async () => (await H.activeStorySlot()) === 0, 2000);
      await H.selectAll();
      await H.flush();
      await H.type('短正文');
      await H.flush();
      const pagesSmall = (await H.geometry()).pages;
      const cacheSmall = (await H.fields())[0]?.cache ?? '';
      const footSmall = (await H.headerFooter()).footers[1].text;
      await H.undo();
      await H.flush();
      const pagesBack = (await H.geometry()).pages;
      const cacheBack = (await H.fields())[0]?.cache ?? '';
      return { pagesBig, cacheBig, pagesSmall, cacheSmall, footSmall, pagesBack, cacheBack };
    });
    check('前提：长文档多页且总页数缓存等于页数',
      r.pagesBig >= 3 && r.cacheBig === String(r.pagesBig),
      JSON.stringify([r.pagesBig, r.cacheBig]));
    check('★ 正文缩成一页后总页数缓存跟着变成 1',
      r.pagesSmall === 1 && r.cacheSmall === '1' && r.footSmall === '共1',
      JSON.stringify([r.pagesSmall, r.cacheSmall, r.footSmall]));
    check('★ 撤销正文改动后总页数缓存回到原值',
      r.pagesBack === r.pagesBig && r.cacheBack === String(r.pagesBig),
      JSON.stringify([r.pagesBack, r.cacheBack, r.pagesBig]));
  });

  test('打印日期与文档属性：上下文更新缓存，拒绝非法上下文与正文插入', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文内容');
      await H.flush();
      // 正文里插入域被拒。
      const bodyReject = await H.insertField('pageNumber');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '日期：' });
      await H.flush();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await until(async () => (await H.activeStorySlot()) === 2, 2000);
      await H.setCaret(9999);
      await H.flush();
      const dateOk = await H.insertField('printDate');
      await H.flush();
      const emptyNameReject = await H.insertField('docProperty', '');
      const propOk = await H.insertField('docProperty', '姓名');
      await H.flush();
      const before = await H.fields();
      const textBefore = (await H.headerFooter()).headers[1].text;
      const setOk = await H.setFieldContext({
        printDate: '2026-12-19',
        docProperties: { 姓名: '张三' },
      });
      await H.flush();
      const after = await H.fields();
      const textAfter = (await H.headerFooter()).headers[1].text;
      const badCtx = await H.setFieldContext({
        printDate: 'x',
        docProperties: { 姓名: 123 } as unknown as Record<string, string>,
      });
      await H.flush();
      const textAfterBad = (await H.headerFooter()).headers[1].text;
      // 上下文设成空串 / 空表后两枚域的缓存清空。
      const clearOk = await H.setFieldContext({});
      await H.flush();
      const cleared = await H.fields();
      const textCleared = (await H.headerFooter()).headers[1].text;
      return {
        bodyReject, dateOk, emptyNameReject, propOk, before, textBefore, setOk,
        after, textAfter, badCtx, textAfterBad, clearOk, cleared, textCleared,
      };
    });
    check('★ 正文里插入域被拒；属性域空名被拒；两枚域插进页眉',
      r.bodyReject === false && r.dateOk === true && r.emptyNameReject === false &&
        r.propOk === true && r.before.length === 2 && r.before[0].kind === 'printDate' &&
        r.before[1].kind === 'docProperty' && r.before[1].name === '姓名' &&
        r.before.every((f: { cache: string }) => f.cache === ''),
      JSON.stringify([r.bodyReject, r.dateOk, r.emptyNameReject, r.propOk, r.before]));
    check('★ setFieldContext 后缓存写回并出现在页眉文本里',
      r.setOk === true && r.after[0].cache === '2026-12-19' && r.after[1].cache === '张三' &&
        r.textBefore === '日期：' && r.textAfter === '日期：2026-12-19张三',
      JSON.stringify([r.setOk, r.after, r.textBefore, r.textAfter]));
    check('非法上下文（值不是字符串）被拒且缓存不动',
      r.badCtx === false && r.textAfterBad === r.textAfter,
      JSON.stringify([r.badCtx, r.textAfterBad]));
    check('清空上下文后两枚域缓存回到空串', r.clearOk === true &&
      r.cleared.every((f: { cache: string }) => f.cache === '') && r.textCleared === '日期：',
      JSON.stringify([r.clearOk, r.cleared, r.textCleared]));
  });

  test('域是原子：页脚里可被选区替换掉，面板按钮也能插入', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文');
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '脚注' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      // 打开域面板，点「页码」按钮插入。
      await H.flush();
      Q('.heditor-ribbon__button[data-act="field-open"]').click();
      await new Promise((rr) => setTimeout(rr, 30));
      const panelOpen = !!document.querySelector('[data-act="field-page-number"]');
      const storyHint = document.querySelector('[data-act="field-story"]')?.textContent || '';
      Q('[data-act="field-page-number"]').click();
      await until(async () => (await H.fields()).length === 1, 2000);
      const inserted = (await H.fields()).length === 1;
      const listShows = (): boolean =>
        (document.querySelector('[data-act="field-item"]')?.textContent || '').includes('pageNumber');
      await until(listShows, 2000);
      const listItem = listShows();
      const footWithField = (await H.headerFooter()).footers[1].text;
      // 全选页脚后打字替换：域作为原子随选区一起被换掉。
      await H.selectAll();
      await H.flush();
      await H.type('替');
      await H.flush();
      const replaced = await H.fields();
      const footReplaced = (await H.headerFooter()).footers[1].text;
      Q('[data-act="field-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      const closed = !document.querySelector('[data-act="field-page-number"]');
      return { panelOpen, storyHint, inserted, listItem, footWithField, replaced, footReplaced, closed };
    });
    check('面板打开并提示当前在页脚', r.panelOpen === true && r.storyHint.includes('页脚'),
      JSON.stringify([r.panelOpen, r.storyHint]));
    check('★ 点面板「页码」插入成功，域列表回显', r.inserted === true && r.listItem === true &&
      r.footWithField === '脚注1', JSON.stringify([r.inserted, r.listItem, r.footWithField]));
    check('★ 选区替换把域原子一起换掉', r.replaced.length === 0 && r.footReplaced === '替',
      JSON.stringify([r.replaced, r.footReplaced]));
    check('关闭按钮收起域面板', r.closed === true, String(r.closed));
  });
});
