// 页码格式与起始页码：四类格式、起始值、按页绘制、撤销、存盘往返与面板设置。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('页码格式', () => {
  test('罗马页码：格式与起始页码生效、按页绘制不同、一步撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '第' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      await H.insertField('pageNumber');
      await H.flush();
      const pages = (await H.geometry()).pages;
      const roman = (n: number, upper: boolean): string => {
        const table: Array<[number, string]> = [
          [1000, 'm'], [900, 'cm'], [500, 'd'], [400, 'cd'], [100, 'c'], [90, 'xc'],
          [50, 'l'], [40, 'xl'], [10, 'x'], [9, 'ix'], [5, 'v'], [4, 'iv'], [1, 'i'],
        ];
        let left = n;
        let out = '';
        for (const [v, s] of table) {
          while (left >= v) {
            out += s;
            left -= v;
          }
        }
        return upper ? out.toUpperCase() : out;
      };
      const widest = (fmt: (n: number) => string, start: number, restart: boolean): string => {
        let best = '';
        let bestLen = -1;
        for (let i = 0; i < pages; ++i) {
          const s = fmt(restart ? start + i : i + 1);
          if (s.length >= bestLen) {
            best = s;
            bestLen = s.length;
          }
        }
        return best;
      };
      const before = await H.pageNumbering();
      const beforeFields = await H.fields();
      const beforeFoot = (await H.headerFooter()).footers[1].text;
      const expectRoman = widest((n) => roman(n, false), 3, true);
      const setOk = await H.setPageNumbering({ format: 'romanLower', start: 3, restart: true });
      await H.flush();
      const after = await H.pageNumbering();
      const afterFields = await H.fields();
      const afterFoot = (await H.headerFooter()).footers[1].text;
      // 相同值再设一次：不该产生新步骤。
      const sameOk = await H.setPageNumbering({ format: 'romanLower', start: 3, restart: true });
      // 页脚带像素：第 1 页与第 2 页罗马页码不同，页脚带应有差异。
      await D.stopBlink();
      const F = await PIX();
      const px = D.pagePx();
      const z = ZOOM();
      const band = (page: number): number[] => {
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
      const b0 = band(0);
      const b1 = band(1);
      let bandDiff = 0;
      for (let i = 0; i < b0.length; i += 3) {
        if (b0[i] !== b1[i] || b0[i + 1] !== b1[i + 1] || b0[i + 2] !== b1[i + 2]) ++bandDiff;
      }
      await H.undo();
      await H.flush();
      const undone = await H.pageNumbering();
      const undoneFields = await H.fields();
      const undoneFoot = (await H.headerFooter()).footers[1].text;
      return {
        pages, before, beforeFields, beforeFoot, expectRoman, setOk, after, afterFields,
        afterFoot, sameOk, bandDiff, undone, undoneFields, undoneFoot,
      };
    });
    check('前提：多页文档、默认阿拉伯从 1 起算',
      r.pages >= 3 && r.before.format === 'arabic' && r.before.start === 1 &&
        r.before.restart === false && r.beforeFields.length === 1 &&
        r.beforeFields[0].cache === String(r.pages) && r.beforeFoot === '第' + String(r.pages),
      JSON.stringify([r.pages, r.before, r.beforeFields, r.beforeFoot]));
    check('★ 小写罗马与起始页码 3 生效，域缓存与页脚文本取最宽页号',
      r.setOk === true && r.after.format === 'romanLower' && r.after.start === 3 &&
        r.after.restart === true && r.afterFields[0].cache === r.expectRoman &&
        r.afterFoot === '第' + r.expectRoman,
      JSON.stringify([r.setOk, r.after, r.afterFields, r.expectRoman, r.afterFoot]));
    check('相同页码设置再设一次不算改动', r.sameOk === false, String(r.sameOk));
    check('★ 页脚按页画出不同的罗马页码', r.bandDiff > 0, String(r.bandDiff));
    check('★ 一步撤销回到阿拉伯页码与原缓存',
      r.undone.format === 'arabic' && r.undone.start === 1 && r.undone.restart === false &&
        r.undoneFields[0].cache === String(r.pages) &&
        r.undoneFoot === '第' + String(r.pages),
      JSON.stringify([r.undone, r.undoneFields, r.undoneFoot]));
  });

  test('中文数字与 restart=false：起始值不生效、总页数仍是阿拉伯数字', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '页' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      await H.insertField('pageNumber');
      await H.flush();
      await H.insertField('pageCount');
      await H.flush();
      const pages = (await H.geometry()).pages;
      const digits = ['零', '一', '二', '三', '四', '五', '六', '七', '八', '九'];
      const cn = (n: number): string => {
        if (n < 10) return digits[n];
        if (n === 10) return '十';
        if (n < 20) return '十' + digits[n % 10];
        const t = Math.floor(n / 10);
        const o = n % 10;
        return digits[t] + '十' + (o === 0 ? '' : digits[o]);
      };
      const widest = (start: number, restart: boolean): string => {
        let best = '';
        let bestLen = -1;
        for (let i = 0; i < pages; ++i) {
          const s = cn(restart ? start + i : i + 1);
          if (s.length >= bestLen) {
            best = s;
            bestLen = s.length;
          }
        }
        return best;
      };
      // restart=false 时即使 start=7，也应按 1..pages 中文编号。
      const expectCn = widest(7, false);
      const before = await H.pageNumbering();
      const beforeText = (await H.headerFooter()).footers[1].text;
      const setOk = await H.setPageNumbering({ format: 'chinese', start: 7, restart: false });
      await H.flush();
      const after = await H.pageNumbering();
      const fields = await H.fields();
      const afterText = (await H.headerFooter()).footers[1].text;
      return { pages, expectCn, before, beforeText, setOk, after, fields, afterText };
    });
    check('前提：两枚域都插进页脚，总页数缓存是阿拉伯数字',
      r.pages >= 3 && r.fields.length === 2 && r.before.format === 'arabic' &&
        r.beforeText === '页' + String(r.pages) + String(r.pages),
      JSON.stringify([r.pages, r.before, r.beforeText]));
    check('★ 中文页码按 1..页数 编号（restart=false 忽略起始值 7），缓存取最宽中文页码',
      r.setOk === true && r.after.format === 'chinese' && r.after.start === 7 &&
        r.after.restart === false && r.fields[0].cache === r.expectCn &&
        !/^\d+$/.test(r.fields[0].cache),
      JSON.stringify([r.setOk, r.after, r.fields[0], r.expectCn]));
    check('★ 总页数缓存与页脚里的总页数仍用阿拉伯数字',
      r.fields[1].kind === 'pageCount' && r.fields[1].cache === String(r.pages) &&
        r.afterText === '页' + r.expectCn + String(r.pages),
      JSON.stringify([r.fields[1], r.afterText]));
  });

  test('存盘往返保留页码格式与起始页码，重新求值后缓存一致', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '第' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      await H.insertField('pageNumber');
      await H.flush();
      await H.setPageNumbering({ format: 'romanUpper', start: 4, restart: true });
      await H.flush();
      const before = await H.pageNumbering();
      const beforeFields = await H.fields();
      const beforeFoot = (await H.headerFooter()).footers[1].text;
      const saved = await H.save();
      // 先把文档换掉，再打开存盘的那一份。
      await H.setText('临时内容');
      await H.flush();
      await H.open(saved);
      await H.flush();
      const after = await H.pageNumbering();
      const afterFields = await H.fields();
      const afterFoot = (await H.headerFooter()).footers[1].text;
      return { before, beforeFields, beforeFoot, after, afterFields, afterFoot };
    });
    check('★ 存盘往返后页码格式、起始页码与重新编号开关不变',
      r.before.format === 'romanUpper' && r.before.start === 4 && r.before.restart === true &&
        r.after.format === 'romanUpper' && r.after.start === 4 && r.after.restart === true,
      JSON.stringify([r.before, r.after]));
    check('★ 重新打开后域缓存重新求值一致',
      r.beforeFields.length === 1 && r.beforeFields[0].cache === r.afterFields[0]?.cache &&
        r.beforeFoot === r.afterFoot && r.afterFoot.length > 1,
      JSON.stringify([r.beforeFields, r.afterFields, r.beforeFoot, r.afterFoot]));
  });

  test('域面板：页码格式与起始页码可设置、列表回显、非法值被拒', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '页' });
      await H.flush();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await H.setCaret(9999);
      await H.flush();
      await H.insertField('pageNumber');
      await H.flush();
      const pages = (await H.geometry()).pages;
      const roman = (n: number): string => {
        const table: Array<[number, string]> = [
          [1000, 'm'], [900, 'cm'], [500, 'd'], [400, 'cd'], [100, 'c'], [90, 'xc'],
          [50, 'l'], [40, 'xl'], [10, 'x'], [9, 'ix'], [5, 'v'], [4, 'iv'], [1, 'i'],
        ];
        let left = n;
        let out = '';
        for (const [v, s] of table) {
          while (left >= v) {
            out += s;
            left -= v;
          }
        }
        return out;
      };
      let expectWidest = '';
      let bestLen = -1;
      for (let i = 0; i < pages; ++i) {
        const s = roman(2 + i);
        if (s.length >= bestLen) {
          expectWidest = s;
          bestLen = s.length;
        }
      }
      Q('.heditor-ribbon__button[data-act="field-open"]').click();
      await until(() => !!document.querySelector('[data-act="field-numbering-format"]'), 2000);
      const fmt = Q('[data-act="field-numbering-format"]') as HTMLSelectElement;
      const startInput = Q('[data-act="field-numbering-start"]') as HTMLInputElement;
      const statusEl = (): string =>
        document.querySelector('[data-act="field-status"]')?.textContent || '';
      const initialFmt = fmt.value;
      fmt.value = 'romanLower';
      startInput.value = '2';
      Q('[data-act="field-numbering-apply"]').click();
      await until(async () => {
        const n = await H.pageNumbering();
        return n.format === 'romanLower' && n.start === 2 && n.restart === true;
      }, 2000);
      await until(() => statusEl().includes('已更新'), 2000);
      const after = await H.pageNumbering();
      const applied = after.format === 'romanLower' && after.start === 2 && after.restart === true;
      const fields = await H.fields();
      const foot = (await H.headerFooter()).footers[1].text;
      const listText = document.querySelector('[data-act="field-item"]')?.textContent || '';
      const statusApplied = statusEl();
      // 非法起始值：拒绝且现状不变。
      startInput.value = '0';
      Q('[data-act="field-numbering-apply"]').click();
      await until(() => statusEl().includes('被拒'), 2000);
      const rejected = statusEl().includes('被拒');
      const afterBad = await H.pageNumbering();
      const fieldsBad = await H.fields();
      const footBad = (await H.headerFooter()).footers[1].text;
      Q('[data-act="field-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      const closed = !document.querySelector('[data-act="field-numbering-format"]');
      return {
        initialFmt, applied, after, fields, foot, listText, statusApplied, rejected, afterBad,
        fieldsBad, footBad, closed, expectWidest,
      };
    });
    check('面板回填当前格式（默认阿拉伯）', r.initialFmt === 'arabic', r.initialFmt);
    check('★ 点应用后页码格式与起始页码生效，域列表与页脚回显最宽罗马页码',
      r.applied === true && r.after.format === 'romanLower' && r.after.start === 2 &&
        r.after.restart === true && r.fields[0].cache === r.expectWidest &&
        r.foot === '页' + r.expectWidest && r.listText.includes(r.expectWidest) &&
        r.statusApplied.includes('已更新'),
      JSON.stringify([r.applied, r.after, r.fields, r.foot, r.listText, r.statusApplied]));
    check('★ 非法起始页码（0）被拒且页码设置与缓存不变',
      r.rejected === true && r.afterBad.format === 'romanLower' && r.afterBad.start === 2 &&
        r.fieldsBad[0]?.cache === r.expectWidest && r.footBad === '页' + r.expectWidest,
      JSON.stringify([r.rejected, r.afterBad, r.fieldsBad, r.footBad]));
    check('关闭按钮收起域面板', r.closed === true, String(r.closed));
  });
});
