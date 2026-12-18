// 格式判据：字符格式（粗/斜/下划线/字号）、段落格式（行距倍数与段前距）与文档水印都要
// 落到文档上，能在工具栏那套公开面上读写回来，并且画面真的跟着变。
//
// 段落格式的纵向口径只有两种量法：行高取反白矩形的行距（磅值，不经过设备像素），
//   段间距取两段首行行顶之差（行顶就是光标矩形的顶边）。两者都不必自己投影。
//
// 字符与段落那一半读文档与几何；水印与"改完格式画面重画"必须比像素：改了但画面不重画时，
//   命令返回 true、读回的值也对、增量产物还等于全量 —— 只有像素能看见"没重画"。
import { createHash } from 'node:crypto';

import { check } from '../support/check';
import type { LineSpacing, ParaFormatPatch } from '../../src/types';
import { test } from '../support/probe';

// 页面里的公共入口。

/**
 * 帧里"有墨"的像素数：任一通道低于阈值就算画了东西。
 *
 * 水印是半透明灰，压在纸面上是浅灰 —— 阈值取 200 时它仍然算墨（纸面是 255）。
 */

test.describe('格式', () => {
  test('字符格式：加粗落到标记上，一次撤销退掉', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const before = await e.formatAt();
      const ok = await e.format({ bold: true });
      await e.flush();
      await e.setCaret(2);
      const after = await e.formatAt();
      const text = await e.text();
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const undone = await e.formatAt();
      return { before, ok, after, text, undone };});
    check('加粗之前没有显式标记', r.before.bold === undefined, JSON.stringify(r.before));
    check('命令返回 true', r.ok === true, String(r.ok));
    check('★ 加粗之后该处的标记是粗的', r.after.bold === true, JSON.stringify(r.after));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
    check('★ 一次撤销就把加粗退掉', r.undone.bold !== true, JSON.stringify(r.undone));
  });

  test('幂等：同一个值再设一遍不产生新记录', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const first = await e.format({ italic: true });
      const second = await e.format({ italic: true });
      await e.flush();
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const undone = await e.formatAt();
      return { first, second, undone };});
    check('第一次设成功', r.first === true, String(r.first));
    check('★ 第二次返回 false（没有改动，不占撤销栈）', r.second === false, String(r.second));
    check('★ 一次撤销就到了设之前（说明没多记一条）', r.undone.italic !== true,
          JSON.stringify(r.undone));
  });

  test('斜体与下划线各自独立', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      await e.format({ underline: true });
      await e.flush();
      await e.setCaret(2);
      const a = await e.formatAt();
      await e.select(1, 3);
      await e.format({ underline: false });
      await e.flush();
      await e.setCaret(2);
      const b = await e.formatAt();
      return { a, b };});
    check('下划线写进去了', r.a.underline === 'single', JSON.stringify(r.a));
    check('没有顺手把粗体或斜体也设上', r.a.bold === undefined && r.a.italic === undefined,
          JSON.stringify(r.a));
    check('★ 显式取消下划线（none 不是继承）', r.b.underline === 'none', JSON.stringify(r.b));
  });

  test('下划线样式与颜色：线型、自动色、幂等与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const before = await e.formatAt();
      const dbl = await e.format({ underline: 'double' });
      const dblAgain = await e.format({ underline: 'double' });
      await e.flush();
      await e.setCaret(2);
      const atDbl = await e.formatAt();
      const effDbl = await e.formatAt({ effective: true });
      await e.select(1, 3);
      const col = await e.format({ underlineColor: [255, 0, 0] });
      const colAgain = await e.format({ underlineColor: [255, 0, 0] });
      await e.flush();
      await e.setCaret(2);
      const atCol = await e.formatAt();
      const effCol = await e.formatAt({ effective: true });
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const undoneCol = await e.formatAt();
      await e.select(1, 3);
      await e.format({ underlineColor: [255, 0, 0] });
      await e.flush();
      await e.select(1, 3);
      const auto = await e.format({ underlineColor: null });
      await e.flush();
      await e.setCaret(2);
      const atAuto = await e.formatAt();
      const effAuto = await e.formatAt({ effective: true });
      await e.select(1, 3);
      const none = await e.format({ underline: 'none' });
      await e.flush();
      await e.setCaret(2);
      const atNone = await e.formatAt();
      await e.select(1, 3);
      const single = await e.format({ underline: true });
      await e.flush();
      await e.setCaret(2);
      const atTrue = await e.formatAt();
      const text = await e.text();
      return { before, dbl, dblAgain, atDbl, effDbl, col, colAgain, atCol, effCol, undoneCol,
               auto, atAuto, effAuto, none, atNone, single, atTrue, text };}); 
    check('初始没有显式下划线与颜色',
          r.before.underline === undefined && r.before.underlineColor === undefined,
          JSON.stringify(r.before));
    check('写入双线返回 true', r.dbl === true, String(r.dbl));
    check('★ 同值再设一遍返回 false（幂等）', r.dblAgain === false, String(r.dblAgain));
    check('★ 回显 underline=double', r.atDbl.underline === 'double', JSON.stringify(r.atDbl));
    check('★ 实际生效线型也是 double', r.effDbl.underline === 'double', JSON.stringify(r.effDbl));
    check('写入颜色返回 true', r.col === true, String(r.col));
    check('同色再设一遍返回 false（幂等）', r.colAgain === false, String(r.colAgain));
    check('★ 回显 underlineColor=[255,0,0]',
          JSON.stringify(r.atCol.underlineColor) === JSON.stringify([255, 0, 0]),
          JSON.stringify(r.atCol));
    check('★ 实际生效颜色也是 [255,0,0]',
          JSON.stringify(r.effCol.underlineColor) === JSON.stringify([255, 0, 0]),
          JSON.stringify(r.effCol));
    check('★ 一次撤销只退掉颜色：双线还在、颜色回到缺席',
          r.undoneCol.underline === 'double' && r.undoneCol.underlineColor === undefined,
          JSON.stringify(r.undoneCol));
    check('★ null 显式回到自动色：回显是 null 不是缺席',
          r.auto === true && r.atAuto.underlineColor === null, JSON.stringify(r.atAuto));
    check('★ 实际生效颜色报 null（跟随文字颜色）', r.effAuto.underlineColor === null,
          JSON.stringify(r.effAuto));
    check('★ none 是显式取消（不是缺席）', r.none === true && r.atNone.underline === 'none',
          JSON.stringify([r.none, r.atNone]));
    check('布尔 true 落成单线', r.single === true && r.atTrue.underline === 'single',
          JSON.stringify([r.single, r.atTrue]));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
  });

  test('下划线样式：线段形状各不相同、颜色真的画上去、行高不变', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      const e = window.__demo;
      await e.configure({ showMarks: 'none' });
      await e.configure({
        caretStyle: Object.assign({}, e.config().caretStyle, { color: [0, 0, 0, 0] }),
      });
      await e.configure({ selectionStyle: { color: [0, 0, 0, 0] } });
      await e.setText('甲');
      await e.select(1, 2);
      await e.format({ size: 48 });
      await e.flush();
      await e.select(1, 2);
      return true;
    });

    // 先量字形自己的墨迹下沿：下划线在它下方约 0.14 em，量下划线时从它下面开始扫，
    //   把字形的墨迹与下划线的墨迹彻底分开。
    const glyph = await p.run(async () => {
      await H.select(1, 2);
      await H.format({ underline: 'none' });
      await H.flush();
      await H.select(1, 2);
      const z = ZOOM();
      const r = SEL().rects[0];
      const step = D.pagePx().h + D.pagePx().gap;
      const first = D.editStats().windowFirstPage;
      const F = await PIX();
      const w = F.w;
      const x0 = Math.max(0, Math.floor(r.x * z));
      const x1 = Math.min(w, Math.ceil((r.x + r.w) * z));
      const top0 = Math.floor((r.page - first) * step + r.y * z);
      const span = Math.round(70 * z);
      let bottom = -1;
      for (let dy = 0; dy < span; ++dy) {
        const y = top0 + dy;
        if (y < 0 || y >= F.h) continue;
        let n = 0;
        for (let x = x0; x < x1; ++x) {
          const i = (y * w + x) * 4;
          if (F.data[i] < 128 && F.data[i + 1] < 128 && F.data[i + 2] < 128) ++n;
        }
        if (n >= 2) bottom = y;
      }
      return { bottom, z };}); 

    /**
     * 打上某种下划线，量字形下方那一条带里的墨迹形状（设备像素）。
     */
    const probe = async (
      style: 'none' | 'single' | 'double' | 'dotted' | 'dashed' | 'wavy',
      color: [number, number, number] | null | undefined,
    ) =>
      p.run(async (a) => {
        await H.select(1, 2);
        const patch: Record<string, unknown> = { underline: a.style };
        if (a.color !== undefined) patch.underlineColor = a.color;
        await H.format(patch);
        await H.flush();
        await H.select(1, 2);
        const r = SEL().rects[0];
        const z = ZOOM();
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const x0 = Math.max(0, Math.floor(r.x * z));
        const x1 = Math.min(w, Math.ceil((r.x + r.w) * z));
        const yStart = a.bandTop;
        const yEnd = Math.min(F.h, a.bandTop + Math.max(8, Math.round(24 * z)));
        const colHas = new Uint8Array(Math.max(0, x1 - x0));
        let total = 0;
        let red = 0;
        let dark = 0;
        let rowRuns = 0;
        let lastRow = -2;
        let minY = 1e9;
        let maxY = -1;
        for (let y = yStart; y < yEnd; ++y) {
          if (y < 0 || y >= F.h) continue;
          let n = 0;
          for (let x = x0; x < x1; ++x) {
            const i = (y * w + x) * 4;
            const R = f[i];
            const G = f[i + 1];
            const B = f[i + 2];
            if (!(R < 230 || G < 230 || B < 230)) continue;
            ++total;
            ++n;
            colHas[x - x0] = 1;
            if (R > 180 && G < 100 && B < 100) ++red;
            if (R < 100 && G < 100 && B < 100) ++dark;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
          }
          if (n > 0) {
            if (y !== lastRow + 1) ++rowRuns;
            lastRow = y;
          }
        }
        let colRuns = 0;
        let inRun = false;
        for (let i = 0; i < colHas.length; ++i) {
          if (colHas[i] && !inRun) {
            ++colRuns;
            inRun = true;
          } else if (!colHas[i]) {
            inRun = false;
          }
        }
        return {
          total, red, dark, rowRuns, colRuns,
          spanY: maxY >= minY ? maxY - minY + 1 : 0,
          lineH: r.h,
        };}, { style, color, bandTop: glyph.bottom + 2 });

    const bandEmpty = await probe('none', undefined);
    const single = await probe('single', undefined);
    const red = await probe('single', [255, 0, 0]);
    const auto = await probe('single', null);
    const dbl = await probe('double', null);
    const dotted = await probe('dotted', null);
    const dashed = await probe('dashed', null);
    const wavy = await probe('wavy', null);
    const par = await p.run(async () => ({
      paras: (await H.paragraphs()).length,
      pages: (await H.geometry()).pages,
    }));

    check('前提：量到了字形（下沿在选区带内）', glyph.bottom > 0, JSON.stringify(glyph));
    check('前提：不下划线时那条带里没有墨', bandEmpty.total === 0, JSON.stringify(bandEmpty));
    check('★ 单线：一条连续横线（一行墨迹、横向一段）',
          single.total > 0 && single.rowRuns === 1 && single.colRuns === 1,
          JSON.stringify(single));
    check('★ 单线默认为深色墨（跟随文字颜色）', single.dark > 0 && single.red === 0,
          JSON.stringify(single));
    check('★ 自定义红色：红墨画出来了、没有深色墨', red.red > 0 && red.dark === 0,
          JSON.stringify(red));
    check('★ 显式自动色：红墨消失、仍是深色墨（跟随文字颜色）', auto.red === 0 && auto.dark > 0,
          JSON.stringify(auto));
    check('★ 双线：两条分离的横向墨迹带', dbl.rowRuns === 2, JSON.stringify(dbl));
    check('★ 虚线：横向分段（不止一段）', dashed.colRuns >= 2 && dashed.rowRuns === 1,
          JSON.stringify(dashed));
    check('★ 点线：分段比虚线更密', dotted.colRuns > dashed.colRuns && dotted.rowRuns === 1,
          JSON.stringify([dotted, dashed]));
    check('★ 波浪线：纵向跨度明显大于单线', wavy.spanY > single.spanY + 1,
          JSON.stringify([single, wavy]));
    check('五档线型的行高相同（下划线不参与排版度量）',
          [dbl, dotted, dashed, wavy].every((s) => Math.abs(s.lineH - single.lineH) < 0.01),
          JSON.stringify([single.lineH, dbl.lineH, dotted.lineH, dashed.lineH, wavy.lineH]));
    check('段数与页数没变', par.paras === 1 && par.pages === 1, JSON.stringify(par));
  });

  test('字间距：写入、显式零、负值与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const before = await e.formatAt();
      const effBefore = await e.formatAt({ effective: true });
      const ok = await e.format({ letterSpacing: 2 });
      const again = await e.format({ letterSpacing: 2 });
      await e.flush();
      await e.setCaret(2);
      const at = await e.formatAt();
      const eff = await e.formatAt({ effective: true });
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const undone = await e.formatAt();
      await e.select(1, 3);
      const zero = await e.format({ letterSpacing: 0 });
      await e.flush();
      await e.setCaret(2);
      const atZero = await e.formatAt();
      await e.select(1, 3);
      const neg = await e.format({ letterSpacing: -0.5 });
      await e.flush();
      await e.setCaret(2);
      const atNeg = await e.formatAt();
      const text = await e.text();
      return { before, effBefore, ok, again, at, eff, undone, zero, atZero, neg, atNeg, text };});
    check('初始没有显式字间距', r.before.letterSpacing === undefined, JSON.stringify(r.before));
    check('实际生效字间距默认是 0（永远有值）', r.effBefore.letterSpacing === 0,
          JSON.stringify(r.effBefore));
    check('写入字间距返回 true', r.ok === true, String(r.ok));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显 letterSpacing=2', r.at.letterSpacing === 2, JSON.stringify(r.at));
    check('★ 实际生效字间距也是 2', r.eff.letterSpacing === 2, JSON.stringify(r.eff));
    check('★ 一次撤销退回字间距之前', r.undone.letterSpacing === undefined,
          JSON.stringify(r.undone));
    check('★ 0 是显式取消（不是缺席）', r.zero === true && r.atZero.letterSpacing === 0,
          JSON.stringify([r.zero, r.atZero]));
    check('★ 负值可写：-0.5', r.neg === true && r.atNeg.letterSpacing === -0.5,
          JSON.stringify([r.neg, r.atNeg]));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
  });

  test('字间距：改变行宽与换行，行高不变，画面跟着重画', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      const e = window.__demo;
      await e.configure({ showMarks: 'none' });
      await e.configure({
        caretStyle: Object.assign({}, e.config().caretStyle, { color: [0, 0, 0, 0] }),
      });
      await e.configure({ selectionStyle: { color: [0, 0, 0, 0] } });
      await e.setText('甲乙丙丁戊己庚辛壬癸甲乙丙丁戊己庚辛壬癸');
      await e.select(0, 20);
      await e.format({ size: 16 });
      await e.flush();
      await e.select(0, 20);
      return true;});

    /**
     * 等两帧再读页画布：呈现挂在 rAF 上，不等会读到上一拍。
     */
    const settle = async (): Promise<void> => {
      await p.page.evaluate(
        () =>
          new Promise<void>((done) => {
            requestAnimationFrame(() => requestAnimationFrame(() => done()));
          }),
      );
    };

    /**
     * 设一个字间距，读出全选选区矩形数与首行行盒高度。
     */
    const measure = async (spacing: number) => {
      await p.run(async (sp) => {
        await H.select(0, 20);
        await H.format({ letterSpacing: sp });
        await H.flush();
        await H.select(0, 20);
      }, spacing);
      return p.run(async () => {
        const sel = SEL();
        const r = sel.rects[0];
        return { rects: sel.rects.length, lineH: r.h };});
    };

    const base = await measure(0);
    const spaced = await measure(12);

    check('前提：无字间距时 20 个字占一行', base.rects === 1, JSON.stringify(base));
    check('★ 加 12 磅字间距后折成两行（选区矩形从一块变两块）', spaced.rects >= 2,
          JSON.stringify(spaced));
    check('★ 加字间距后行盒高度不变',
          Math.abs(spaced.lineH - base.lineH) < 0.01, JSON.stringify([base.lineH, spaced.lineH]));
    // 第二行只剩两三个字，比较首行墨迹宽度没有意义；改用单行短文本那一份的像素与几何。
    await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲甲甲');
      await e.select(0, 3);
      await e.format({ size: 48 });
      await e.flush();
      await e.select(0, 3);
      return true;});

    const inkOf = async (spacing: number) => {
      await p.run(async (sp) => {
        await H.select(0, 3);
        await H.format({ letterSpacing: sp });
        await H.flush();
        await H.select(0, 3);
      }, spacing);
      await settle();
      return p.run(async () => {
        await H.flush();
        const z = ZOOM();
        const r = SEL().rects[0];
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const x0 = Math.max(0, Math.floor(r.x * z) - 4);
        const x1 = Math.min(w, Math.ceil((r.x + r.w) * z) + 2);
        const top0 = Math.floor((r.page - first) * step + r.y * z);
        const span = Math.round(90 * z);
        let minX = 1e9;
        let maxX = -1;
        let minY = 1e9;
        let maxY = -1;
        for (let y = Math.max(0, top0 - span); y < Math.min(F.h, top0 + span); ++y) {
          for (let x = x0; x < x1; ++x) {
            const i = (y * w + x) * 4;
            if (f[i] < 128 && f[i + 1] < 128 && f[i + 2] < 128) {
              if (x < minX) minX = x;
              if (x > maxX) maxX = x;
              if (y < minY) minY = y;
              if (y > maxY) maxY = y;
            }
          }
        }
        return { w: r.w, lineH: r.h, minX, maxX, minY, maxY, z };});
    };
    const plain3 = await inkOf(0);
    const wide3 = await inkOf(6);
    check('前提：三个 48 磅字量到了墨迹', plain3.maxX > 0 && wide3.maxX > 0,
          JSON.stringify([plain3, wide3]));
    const shiftPt = (wide3.maxX - plain3.maxX) / wide3.z;
    check('★ 三个字的间距让最后一个字右移约 12 磅（两处间隔 × 6 磅）',
          shiftPt > 8 && shiftPt < 16, JSON.stringify([plain3.maxX, wide3.maxX, shiftPt]));
    check('★ 选区宽度跟着变大', wide3.w > plain3.w + 10, JSON.stringify([plain3.w, wide3.w]));
    check('★ 墨迹高度不变（字形没被拉伸）',
          Math.abs((wide3.maxY - wide3.minY) - (plain3.maxY - plain3.minY)) <= 2,
          JSON.stringify([plain3.maxY - plain3.minY, wide3.maxY - wide3.minY]));
    check('行盒高度不变', Math.abs(wide3.lineH - plain3.lineH) < 0.01,
          JSON.stringify([plain3.lineH, wide3.lineH]));
  });

  test('段落两端对齐：回显、幂等与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(1);
      await e.flush();
      const before = await e.paragraphFormatAt();
      const ok = await e.paragraphFormat({ align: 'justify' });
      const again = await e.paragraphFormat({ align: 'justify' });
      await e.flush();
      await e.setCaret(1);
      const at = await e.paragraphFormatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.paragraphFormatAt();
      const text = await e.text();
      return { before, ok, again, at, undone, text };}); 
    check('初始没有显式对齐', r.before.align === undefined, JSON.stringify(r.before));
    check('两端对齐写入返回 true', r.ok === true, String(r.ok));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显 align=justify', r.at.align === 'justify', JSON.stringify(r.at));
    check('★ 一次撤销退回未设置', r.undone.align === undefined, JSON.stringify(r.undone));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
  });

  test('段落两端对齐：非末行撑满版心，末行与断行不变', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      const e = window.__demo;
      await e.setText('病历'.repeat(15));
      await e.select(0, 30);
      await e.format({ size: 22 });
      await e.flush();
      await e.select(0, 30);
      return true;});

    /**
     * 全选整段，读出逐行的选区矩形（引擎给出的行几何，磅）。
     */
    const rectsOf = async () =>
      p.run(async () => {
        await H.select(0, 30);
        await H.flush();
        return SEL().rects.map((r) => ({ x: r.x, y: r.y, w: r.w, h: r.h, page: r.page }));});

    const left = await rectsOf();
    await p.run(async () => {
      await H.select(0, 30);
      await H.paragraphFormat({ align: 'justify' });
      await H.flush();
      return true;});
    const just = await rectsOf();

    check('前提：22 磅 30 个字占多行', left.length >= 2, JSON.stringify(left));
    check('★ 两端对齐后行数不变', just.length === left.length,
          JSON.stringify([left.length, just.length]));
    if (just.length === left.length && just.length >= 2) {
      const last = just.length - 1;
      let heightSame = true;
      for (let i = 0; i < just.length; ++i) {
        if (Math.abs(just[i].h - left[i].h) > 0.01) heightSame = false;
      }
      check('★ 每行行高不变', heightSame, JSON.stringify([left, just]));
      let stretched = true;
      let rightAligned = true;
      const right0 = just[0].x + just[0].w;
      for (let i = 0; i < last; ++i) {
        if (!(just[i].w > left[i].w + 4)) stretched = false;
        if (Math.abs(just[i].x + just[i].w - right0) > 0.5) rightAligned = false;
      }
      check('★ 非末行撑满：选区宽度明显大于左对齐', stretched, JSON.stringify([left, just]));
      check('★ 非末行的右沿对齐到同一位置', rightAligned, JSON.stringify(just));
      check('★ 末行不拉伸：宽度与起点与左对齐相同',
            Math.abs(just[last].w - left[last].w) <= 0.5 &&
              Math.abs(just[last].x - left[last].x) <= 0.5,
            JSON.stringify([left[last], just[last]]));
    }
  });

  test('标题级别：回显、幂等与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(1);
      await e.flush();
      const before = await e.paragraphFormatAt();
      const ok = await e.paragraphFormat({ heading: 1 });
      const again = await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const at = await e.paragraphFormatAt();
      const eff = await e.formatAt({ effective: true });
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.paragraphFormatAt();
      const text = await e.text();
      return { before, ok, again, at, eff, undone, text };}); 
    check('初始没有显式标题级别', r.before.heading === undefined, JSON.stringify(r.before));
    check('设置标题 1 返回 true', r.ok === true, String(r.ok));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显 heading=1', r.at.heading === 1, JSON.stringify(r.at));
    check('★ 一级标题的生效格式是 26 磅粗体',
          r.eff.size === 26 && r.eff.bold === true, JSON.stringify(r.eff));
    check('★ 一次撤销退回未设置', r.undone.heading === undefined, JSON.stringify(r.undone));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
  });

  test('标题级别：字号加粗生效、取消还原与显式字号覆盖', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(1);
      await e.flush();
      const base = await e.formatAt({ effective: true });
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const h1 = await e.formatAt({ effective: true });
      // 标题之后设段落字号 30：压过标题样式字号，标题级别与加粗保留。
      await e.paragraphFormat({ size: 30 });
      await e.flush();
      await e.setCaret(1);
      const custom = await e.formatAt({ effective: true });
      const customPara = await e.paragraphFormatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const backToH1 = await e.formatAt({ effective: true });
      // 取消标题：回到正文的默认字号与常规字重。
      await e.paragraphFormat({ heading: 0 });
      await e.flush();
      await e.setCaret(1);
      const back = await e.formatAt({ effective: true });
      // 先设段落字号 30 再设标题 1：标题样式接管字号；一次撤销回到 30 磅正文。
      await e.paragraphFormat({ size: 30 });
      await e.flush();
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const headingWins = await e.formatAt({ effective: true });
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.formatAt({ effective: true });
      const undonePara = await e.paragraphFormatAt();
      return { base, h1, custom, customPara, backToH1, back, headingWins, undone, undonePara };}); 
    check('前提：正文默认 12 磅、不加粗',
          r.base.size === 12 && r.base.bold !== true, JSON.stringify(r.base));
    check('★ 一级标题生效字号 26 磅且加粗',
          r.h1.size === 26 && r.h1.bold === true, JSON.stringify(r.h1));
    check('★ 标题之后设段落字号 30 能覆盖字号（级别与粗体保留）',
          r.custom.size === 30 && r.custom.bold === true && r.customPara.heading === 1,
          JSON.stringify([r.custom, r.customPara]));
    check('★ 撤销字号覆盖回到标题字号 26',
          r.backToH1.size === 26 && r.backToH1.bold === true, JSON.stringify(r.backToH1));
    check('★ 改回正文还原字号与字重',
          r.back.size === 12 && r.back.bold !== true, JSON.stringify(r.back));
    check('★ 先设段落字号 30 再设标题 1：标题样式接管字号（26 磅粗体）',
          r.headingWins.size === 26 && r.headingWins.bold === true, JSON.stringify(r.headingWins));
    check('★ 一次撤销撤销标题设置，回到 30 磅正文',
          r.undone.size === 30 && r.undonePara.heading === 0,
          JSON.stringify([r.undone, r.undonePara]));
  });

  test('标题级别：行高与墨迹随 26 磅放大，改回正文还原', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.flush();
      return true;});
    const measure = async () =>
      p.run(async () => {
        await H.select(1, 5);
        await H.flush();
        const r = SEL().rects[0];
        await H.clearSelection();
        await H.flush();
        await D.stopBlink();
        const ib = await inkBox();
        return { h: r.h, w: r.w, boxH: ib.boxH, ink: ib.total };});
    const body = await measure();
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ heading: 1 });
      await H.flush();
      return true;});
    const title = await measure();
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ heading: 0 });
      await H.flush();
      return true;});
    const back = await measure();
    check('★ 一级标题的行高明显大于正文',
          title.h > body.h * 1.6, JSON.stringify([body.h, title.h]));
    check('★ 标题的墨迹盒更高（大字真的画上去了）', title.boxH > body.boxH + 4,
          JSON.stringify([body.boxH, title.boxH]));
    check('★ 改回正文后行高与墨迹还原',
          Math.abs(back.h - body.h) < 0.01 && Math.abs(back.boxH - body.boxH) <= 1,
          JSON.stringify([body, back]));
  });

  test('标题级别：段尾回车另起正文，段中分段都保留标题', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      // 段尾回车：前一段仍是标题，新起的空段回到正文。
      await e.setText('标题文字');
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.moveCaret('lineEnd');
      await e.flush();
      const endFlow = (await e.caret()).flow;
      const splitEnd = await e.splitParagraph();
      await e.flush();
      const afterEnd = await e.paragraphs();
      const newFlow = (await e.caret()).flow;
      await e.setCaret(newFlow);
      await e.flush();
      const secondAt = await e.paragraphFormatAt();
      await e.setCaret(1);
      await e.flush();
      const firstAt = await e.paragraphFormatAt();

      // 段中分段：两段都保留标题级别；随后向前合并保留前一段的标题。
      await e.setText('标题文字');
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 2 });
      await e.flush();
      await e.setCaret(3);
      await e.flush();
      const splitMid = await e.splitParagraph();
      await e.flush();
      const afterMid = await e.paragraphs();
      await e.setCaret(1);
      await e.flush();
      const midFirst = await e.paragraphFormatAt();
      await e.setCaret(4);
      await e.flush();
      const midSecond = await e.paragraphFormatAt();
      const merged = await e.mergeParagraph('prev');
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      const mergedAt = await e.paragraphFormatAt();
      const afterMerge = await e.paragraphs();
      return { endFlow, splitEnd, afterEnd, secondAt, firstAt, splitMid, afterMid,
               midFirst, midSecond, merged, mergedAt, afterMerge };}); 
    check('前提：段尾位置在文字之后', r.endFlow === 5, String(r.endFlow));
    check('段尾回车拆成两段', r.splitEnd === true && r.afterEnd.length === 2,
          JSON.stringify(r.afterEnd));
    check('★ 标题段尾回车：新段是正文（heading 0）', r.secondAt.heading === 0,
          JSON.stringify(r.secondAt));
    check('★ 前一段仍是标题 1', r.firstAt.heading === 1, JSON.stringify(r.firstAt));
    check('段中回车拆成两段', r.splitMid === true && r.afterMid.join('|') === '标题|文字',
          JSON.stringify(r.afterMid));
    check('★ 段中分段：前半段保留标题 2', r.midFirst.heading === 2, JSON.stringify(r.midFirst));
    check('★ 段中分段：后半段保留标题 2', r.midSecond.heading === 2, JSON.stringify(r.midSecond));
    check('★ 合并段落保留前一段的标题级别',
          r.merged === true && r.mergedAt.heading === 2 && r.afterMerge.length === 1,
          JSON.stringify([r.merged, r.mergedAt, r.afterMerge]));
  });

  test('标题级别：应用样式清掉直接字号与字重，其余字符格式保留', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁戊己');
      // 整段手动调过字号与字重，并带颜色与斜体 —— 相当于原先那种手动模拟出来的标题。
      await e.select(1, 7);
      await e.format({ bold: true, size: 18, color: [200, 10, 10], italic: true });
      await e.flush();
      await e.setCaret(1);
      const manual = await e.formatAt({ effective: true });
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const h1 = await e.formatAt({ effective: true });
      const para = await e.paragraphFormatAt();

      // 只给前三个字设字符字号 30：重新应用标题 1 也清掉，一次撤销回到 30。
      await e.select(1, 4);
      await e.format({ size: 30 });
      await e.flush();
      await e.setCaret(1);
      const partial = await e.formatAt({ effective: true });
      const reapplied = await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const after = await e.formatAt({ effective: true });
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.formatAt({ effective: true });

      // 段落级字号覆盖在重新应用时也清掉：先压到 30，再重新应用标题 1。
      await e.paragraphFormat({ size: 30 });
      await e.flush();
      await e.setCaret(1);
      const paraWide = await e.formatAt({ effective: true });
      const reapplyPara = await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(1);
      const paraReset = await e.formatAt({ effective: true });

      // 应用标题之后再局部取消加粗：之后不再应用标题时照旧生效。
      await e.select(1, 4);
      await e.format({ bold: false });
      await e.flush();
      await e.setCaret(1);
      const noBold = await e.formatAt({ effective: true });

      // 多段时应用标题只清被应用的那一段，邻段的字符格式不受牵连。
      await e.setText('甲乙丙丁\n戊己庚辛');
      await e.select(1, 5);
      await e.format({ size: 18, bold: true });
      await e.flush();
      await e.select(6, 10);
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(6);
      const second = await e.formatAt({ effective: true });
      await e.setCaret(1);
      const firstKept = await e.formatAt({ effective: true });
      await e.paragraphFormat({ heading: 2 });
      await e.flush();
      await e.setCaret(1);
      const firstH2 = await e.formatAt({ effective: true });
      return { manual, h1, para, partial, reapplied, after, undone, paraWide, reapplyPara,
               paraReset, noBold, second, firstKept, firstH2 };}); 
    check('前提：手动字号 18、加粗、红、斜体',
          r.manual.size === 18 && r.manual.bold === true && r.manual.italic === true &&
            (r.manual.color ?? []).join(',') === '200,10,10',
          JSON.stringify(r.manual));
    check('★ 应用标题 1 后字号 26、粗体，颜色与斜体保留',
          r.h1.size === 26 && r.h1.bold === true && r.h1.italic === true &&
            (r.h1.color ?? []).join(',') === '200,10,10',
          JSON.stringify(r.h1));
    check('整段级别为标题 1', r.para.heading === 1, JSON.stringify(r.para));
    check('前提：局部字符字号 30 压过标题字号', r.partial.size === 30,
          JSON.stringify(r.partial));
    check('★ 重新应用标题 1 把 run 的字号清回标题样式（26 磅粗体）',
          r.reapplied === true && r.after.size === 26 && r.after.bold === true,
          JSON.stringify([r.reapplied, r.after]));
    check('★ 一次撤销重新应用回到局部字号 30', r.undone.size === 30, JSON.stringify(r.undone));
    check('前提：段落级字号 30 压过标题字号', r.paraWide.size === 30,
          JSON.stringify(r.paraWide));
    check('★ 重新应用标题 1 同样清掉段落级字号覆盖',
          r.reapplyPara === true && r.paraReset.size === 26,
          JSON.stringify([r.reapplyPara, r.paraReset]));
    check('应用标题之后再局部取消加粗仍然生效', r.noBold.bold !== true,
          JSON.stringify(r.noBold));
    check('★ 多段应用标题只清本段：邻段仍是手动字号 18 与加粗',
          r.second.size === 26 && r.firstKept.size === 18 && r.firstKept.bold === true,
          JSON.stringify([r.second, r.firstKept]));
    check('邻段之后自己应用标题 2 字号变 24', r.firstH2.size === 24 && r.firstH2.bold === true,
          JSON.stringify(r.firstH2));
  });

  test('列表：回显、缩进几何、标记墨迹与起始编号', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      const before = await e.paragraphFormatAt();
      const ok = await e.paragraphFormat({ list: 'decimal', listLevel: 0, listStart: 3 });
      const again = await e.paragraphFormat({ list: 'decimal' });
      await e.flush();
      await e.setCaret(1);
      const at = await e.paragraphFormatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.paragraphFormatAt();
      return { before, ok, again, at, undone };
    });
    check('初始没有列表属性', r.before.list === undefined, JSON.stringify(r.before));
    check('★ 设置有序列表返回 true，同值再设返回 false（幂等）',
          r.ok === true && r.again === false, JSON.stringify([r.ok, r.again]));
    check('★ 回显 list / listLevel / listStart',
          r.at.list === 'decimal' && r.at.listLevel === 0 && r.at.listStart === 3,
          JSON.stringify(r.at));
    check('★ 一次撤销回退列表设置', r.undone.list === undefined, JSON.stringify(r.undone));

    // 选区矩形左沿、行高与行首左侧 24 磅区域里的墨迹（标记像素签名）。
    const scan = async (a: number, b: number) =>
      p.run(async (range: [number, number]) => {
        await H.flush();
        await H.select(range[0], range[1]);
        await H.flush();
        const rect = SEL().rects[0];
        await H.clearSelection();
        await H.flush();
        await D.stopBlink();
        const z = ZOOM();
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const top = Math.floor((rect.page - first) * step + rect.y * z);
        const x0 = Math.max(0, Math.floor(rect.x * z) - Math.ceil(24 * z) - 1);
        const x1 = Math.max(0, Math.floor(rect.x * z) - 1);
        const y0 = Math.max(0, top - 2);
        const y1 = Math.min(F.h, top + Math.ceil(rect.h * z) + 2);
        let ink = 0;
        const rows: number[] = [];
        for (let y = y0; y < y1; ++y) {
          let n = 0;
          for (let x = x0; x < x1; ++x) {
            const i = (y * w + x) * 4;
            if (f[i] < 128 && f[i + 1] < 128 && f[i + 2] < 128) {
              ++n;
              ++ink;
            }
          }
          if (n > 0) rows.push(n);
        }
        return { x: rect.x, h: rect.h, ink, sig: rows.join(',') };
      }, [a, b]);

    await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.flush();
      await H.setCaret(1);
      await H.flush();
      return true;
    });
    const plain = await scan(1, 3);
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ list: 'decimal', listStart: 3 });
      await H.flush();
      return true;
    });
    const listed = await scan(1, 3);
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ listLevel: 2 });
      await H.flush();
      return true;
    });
    const level2 = await scan(1, 3);
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ listStart: 8 });
      await H.flush();
      return true;
    });
    const start8 = await scan(1, 3);
    await p.run(async () => {
      await H.setCaret(1);
      await H.paragraphFormat({ list: 'none' });
      await H.flush();
      return true;
    });
    const off = await scan(1, 3);

    check('前提：非列表段左侧没有标记墨迹', plain.ink === 0, JSON.stringify(plain));
    check('★ 一级列表文字起点右移 24 磅、行高不变',
          Math.abs(listed.x - plain.x - 24) <= 0.2 && Math.abs(listed.h - plain.h) <= 0.01,
          JSON.stringify([plain, listed]));
    check('★ 列表标记墨迹出现在文字左侧 24 磅内', listed.ink > 0, JSON.stringify(listed));
    check('★ 二层列表文字起点右移 72 磅',
          Math.abs(level2.x - plain.x - 72) <= 0.2, JSON.stringify([plain, level2]));
    check('★ 起始编号改 8 标记像素形状不同',
          start8.sig !== listed.sig && start8.ink > 0,
          JSON.stringify([listed.sig, start8.sig]));
    check('★ 取消列表回到原位置且无标记墨迹',
          Math.abs(off.x - plain.x) <= 0.01 && off.ink === 0, JSON.stringify(off));
  });

  test('列表：多级编号按同级续号，回车继承与空项退出', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      const e = window.__demo;
      await e.setText('一项\n二项\n子项\n三项');
      await e.flush();
      await e.setCaret(1);
      await e.paragraphFormat({ list: 'decimal', listStart: 1 });
      await e.setCaret(4);
      await e.paragraphFormat({ list: 'decimal' });
      await e.setCaret(7);
      await e.paragraphFormat({ list: 'decimal', listLevel: 1 });
      await e.setCaret(10);
      await e.paragraphFormat({ list: 'decimal' });
      await e.flush();
      return true;
    });
    const scan = async (a: number, b: number) =>
      p.run(async (range: [number, number]) => {
        await H.flush();
        await H.select(range[0], range[1]);
        await H.flush();
        const rect = SEL().rects[0];
        await H.clearSelection();
        await H.flush();
        await D.stopBlink();
        const z = ZOOM();
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const top = Math.floor((rect.page - first) * step + rect.y * z);
        const x0 = Math.max(0, Math.floor(rect.x * z) - Math.ceil(24 * z) - 1);
        const x1 = Math.max(0, Math.floor(rect.x * z) - 1);
        const y0 = Math.max(0, top - 2);
        const y1 = Math.min(F.h, top + Math.ceil(rect.h * z) + 2);
        const rows: number[] = [];
        for (let y = y0; y < y1; ++y) {
          let n = 0;
          for (let x = x0; x < x1; ++x) {
            const i = (y * w + x) * 4;
            if (f[i] < 128 && f[i + 1] < 128 && f[i + 2] < 128) ++n;
          }
          if (n > 0) rows.push(n);
        }
        return { x: rect.x, sig: rows.join(',') };
      }, [a, b]);

    const p1 = await scan(1, 2);
    const p2 = await scan(4, 5);
    const p3 = await scan(7, 8);
    const p4 = await scan(10, 11);
    check('★ 一级三段同起点（24 磅缩进），二级子项再多缩进 24 磅',
          Math.abs(p1.x - p2.x) <= 0.01 && Math.abs(p2.x - p4.x) <= 0.01 &&
            Math.abs(p3.x - p1.x - 24) <= 0.2,
          JSON.stringify([p1, p2, p3, p4]));
    check('★ 二级子项与第一项同为编号 1（标记像素相同）',
          p3.sig === p1.sig && p3.sig.length > 0, JSON.stringify([p1.sig, p3.sig]));
    check('第二项（2）与第一项（1）、第四项（3）与第二项（2）标记像素不同',
          p2.sig !== p1.sig && p4.sig !== p2.sig, JSON.stringify([p1.sig, p2.sig, p4.sig]));

    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('一项');
      await e.setCaret(1);
      await e.paragraphFormat({ list: 'decimal' });
      await e.flush();
      await e.moveCaret('lineEnd');
      await e.flush();
      const split = await e.splitParagraph();
      await e.flush();
      const paras1 = await e.paragraphs();
      const newFlow = (await e.caret()).flow;
      await e.setCaret(newFlow);
      await e.flush();
      const secondList = (await e.paragraphFormatAt()).list;
      const exit = await e.splitParagraph();
      await e.flush();
      const paras2 = await e.paragraphs();
      await e.setCaret(newFlow);
      await e.flush();
      const afterExit = await e.paragraphFormatAt();
      return { split, exit, paras1, paras2, secondList, afterExit };
    });
    check('列表段尾回车拆成两段', r.split === true && r.paras1.length === 2,
          JSON.stringify(r.paras1));
    check('★ 新段继承列表', r.secondList === 'decimal', String(r.secondList));
    check('★ 空列表项回车退出列表且不新增段',
          r.exit === true && r.paras2.length === 2, JSON.stringify(r.paras2));
    check('★ 退出后该段列表为 none', r.afterExit.list === 'none', JSON.stringify(r.afterExit));
  });

  test('大纲：outline 列出正文标题，位置可定位并随改级别更新', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('第一章\n正文一段\n第一节');
      await e.flush();
      const empty = await e.outline();
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(10);
      await e.paragraphFormat({ heading: 2 });
      await e.flush();
      const list = await e.outline();
      let located = false;
      let caretFlow = -1;
      if (list.length === 2) {
        await e.setCaret(list[0].pos);
        await e.flush();
        caretFlow = (await e.caret()).flow;
        located = (await e.paragraphFormatAt()).heading === 1;
      }
      // 第一段改回正文：标题表少一条；第二段设成标题 3 后进表。
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 0 });
      await e.flush();
      const afterOff = await e.outline();
      await e.setCaret(5);
      await e.paragraphFormat({ heading: 3 });
      await e.flush();
      const afterAdd = await e.outline();
      // 编辑标题文本：大纲里的文本跟着变。
      await e.setCaret(5);
      await e.type('改');
      await e.flush();
      const afterEdit = await e.outline();
      return { empty, list, located, caretFlow, afterOff, afterAdd, afterEdit };}); 
    check('前提：没有标题时大纲为空', Array.isArray(r.empty) && r.empty.length === 0,
          JSON.stringify(r.empty));
    check('★ outline 按文档顺序列出两条标题', r.list.length === 2,
          JSON.stringify(r.list));
    if (r.list.length === 2) {
      check('★ 级别与文本正确：一级「第一章」、二级「第一节」',
            r.list[0].level === 1 && r.list[0].text === '第一章' &&
              r.list[1].level === 2 && r.list[1].text === '第一节',
            JSON.stringify(r.list));
      check('★ 大纲位置是段落起始流位置，页码非负',
            r.list[0].pos === 1 && r.list[1].pos === 10 &&
              r.list[0].page === 0 && r.list[1].page === 0,
            JSON.stringify(r.list));
      check('★ setCaret(outline.pos) 落回该标题段', r.located === true && r.caretFlow === 1,
            JSON.stringify([r.located, r.caretFlow]));
    }
    check('★ 标题改回正文后大纲少一条', r.afterOff.length === 1 &&
          r.afterOff[0].text === '第一节', JSON.stringify(r.afterOff));
    check('★ 正文段设成标题 3 后进大纲（按文档顺序排在前面）',
          r.afterAdd.length === 2 && r.afterAdd[0].level === 3 &&
            r.afterAdd[0].text === '正文一段' && r.afterAdd[1].text === '第一节',
          JSON.stringify(r.afterAdd));
    check('★ 改了标题文本后大纲文本同步', r.afterEdit.length === 2 &&
          r.afterEdit[0].text === '改正文一段', JSON.stringify(r.afterEdit));
  });

  test('制表位：回显、幂等、一次撤销与显式清除', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.setCaret(1);
      const before = await e.paragraphFormatAt();
      const stops = [
        { pos: 72 },
        { pos: 144, align: 'center' as const },
        { pos: 216, align: 'right' as const },
      ];
      const ok = await e.paragraphFormat({ tabStops: stops });
      const again = await e.paragraphFormat({ tabStops: stops });
      await e.flush();
      await e.setCaret(1);
      const at = await e.paragraphFormatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = await e.paragraphFormatAt();
      await e.paragraphFormat({ tabStops: [{ pos: 36 }] });
      await e.flush();
      await e.setCaret(1);
      const cleared = await e.paragraphFormat({ tabStops: [] });
      await e.flush();
      await e.setCaret(1);
      const atCleared = await e.paragraphFormatAt();
      return { before, ok, again, at, undone, cleared, atCleared };
    });
    check('初始没有显式制表位', r.before.tabStops === undefined, JSON.stringify(r.before));
    check('★ 写入制表位返回 true，同值再设返回 false（幂等）',
          r.ok === true && r.again === false, JSON.stringify([r.ok, r.again]));
    check('★ 回显制表位（位置与对齐）',
          JSON.stringify(r.at.tabStops) ===
            JSON.stringify([
              { pos: 72, align: 'left' },
              { pos: 144, align: 'center' },
              { pos: 216, align: 'right' },
            ]),
          JSON.stringify(r.at));
    check('★ 一次撤销回退制表位设置', r.undone.tabStops === undefined, JSON.stringify(r.undone));
    check('★ 空数组是显式清除（回显空数组而不是缺席）',
          r.cleared === true && Array.isArray(r.atCleared.tabStops) &&
            r.atCleared.tabStops.length === 0,
          JSON.stringify(r.atCleared));
  });

  test('制表位：默认间隔与显式停靠 / 居中 / 右对齐的几何', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const leftAt = async (a: number, b: number) =>
      p.run(async (range: [number, number]) => {
        await H.flush();
        await H.select(range[0], range[1]);
        await H.flush();
        const rect = SEL().rects[0];
        await H.clearSelection();
        await H.flush();
        return { x: rect.x, y: rect.y, w: rect.w, h: rect.h };
      }, [a, b] as [number, number]);
    const withStops = async (patch: ParaFormatPatch) =>
      p.run(async (pch) => {
        await H.setCaret(1);
        await H.paragraphFormat(pch);
        await H.flush();
        return true;
      }, patch);

    await p.run(async () => {
      await H.setText('甲\t乙');
      await H.flush();
      return true;
    });
    const plain = await leftAt(1, 2);
    const def = await leftAt(3, 4);
    check('前提：默认制表位下乙从甲左沿起 36 磅（0.5 英寸网格）',
          Math.abs(def.x - plain.x - 36) <= 0.2, JSON.stringify([plain, def]));

    await withStops({ tabStops: [{ pos: 72 }] });
    const stop72 = await leftAt(3, 4);
    check('★ 显式左制表位 72：乙从 72 磅处起',
          Math.abs(stop72.x - plain.x - 72) <= 0.2, JSON.stringify([plain, stop72]));

    await withStops({ tabStops: [{ pos: 100, align: 'center' }] });
    const centered = await leftAt(3, 4);
    check('★ 居中制表位 100：乙的起点在 94 磅（100 − 半个字宽 6）',
          Math.abs(centered.x - plain.x - 94) <= 0.3, JSON.stringify([plain, centered]));

    await withStops({ tabStops: [{ pos: 100, align: 'right' }] });
    const right = await leftAt(3, 4);
    check('★ 右对齐制表位 100：乙的起点在 88 磅（100 − 字宽 12）',
          Math.abs(right.x - plain.x - 88) <= 0.3, JSON.stringify([plain, right]));

    await withStops({ tabStops: [] });
    const cleared = await leftAt(3, 4);
    check('★ 清除显式制表位后回到默认 36 磅',
          Math.abs(cleared.x - plain.x - 36) <= 0.2, JSON.stringify([plain, cleared]));
  });

  test('制表符：insertTab 插入原子、setIndent 增减与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙');
      await e.flush();
      await e.setCaret(2);
      const beforeFlow = (await e.caret()).flow;
      const ok = await e.insertTab();
      await e.flush();
      const text = await e.text();
      const afterFlow = (await e.caret()).flow;
      await e.setIndent(1);
      await e.flush();
      const text2 = await e.text();
      const down = await e.setIndent(-1);
      await e.flush();
      const text3 = await e.text();
      const down2 = await e.setIndent(-1);
      await e.flush();
      const text4 = await e.text();
      await e.undo();
      await e.flush();
      const text5 = await e.text();
      return { beforeFlow, ok, text, afterFlow, text2, down, text3, down2, text4, text5 };
    });
    check('前提：光标在甲与乙之间', r.beforeFlow === 2, String(r.beforeFlow));
    check('★ insertTab 返回 true，文本变成「甲\\t乙」，光标前移一格',
          r.ok === true && r.text === '甲\t乙' && r.afterFlow === 3,
          JSON.stringify([r.ok, r.text, r.afterFlow]));
    check('★ setIndent(1) 再插一枚制表符', r.text2 === '甲\t\t乙', JSON.stringify(r.text2));
    check('★ setIndent(-1) 删掉一枚制表符', r.down === true && r.text3 === '甲\t乙',
          JSON.stringify([r.down, r.text3]));
    check('★ 再一次 setIndent(-1) 删掉第二枚', r.down2 === true && r.text4 === '甲乙',
          JSON.stringify([r.down2, r.text4]));
    check('★ 一次撤销把第二次删除退回来', r.text5 === '甲\t乙', JSON.stringify(r.text5));
  });

  test('删除线：写入、取消、幂等与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const ok = await e.format({ strikeout: true });
      // 选区仍停在原处时再设同一个值：幂等，不占撤销记录。
      const again = await e.format({ strikeout: true });
      await e.flush();
      await e.setCaret(2);
      const mark = await e.formatAt();
      const text = await e.text();
      await e.select(1, 3);
      const off = await e.format({ strikeout: false });
      await e.flush();
      await e.setCaret(2);
      const cleared = await e.formatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const restored = await e.formatAt();
      return { ok, again, mark, text, off, cleared, restored };});
    check('写入返回 true', r.ok === true, String(r.ok));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显带删除线', r.mark.strikeout === true, JSON.stringify(r.mark));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
    check('★ 显式取消删除线（false 不是缺席）', r.off === true && r.cleared.strikeout === false,
          JSON.stringify(r.cleared));
    check('★ 一次撤销回到取消之前（删除线还在）', r.restored.strikeout === true,
          JSON.stringify(r.restored));
  });

  test('高亮：写入、显式取消、幂等与撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const ok = await e.format({ highlight: [255, 255, 0] });
      const again = await e.format({ highlight: [255, 255, 0] });
      await e.flush();
      await e.setCaret(2);
      const mark = await e.formatAt();
      const text = await e.text();
      await e.select(1, 3);
      const off = await e.format({ highlight: null });
      await e.flush();
      await e.setCaret(2);
      const cleared = await e.formatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const restored = await e.formatAt();
      return { ok, again, mark, text, off, cleared, restored };});
    check('写入返回 true', r.ok === true, String(r.ok));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显带回高亮色', JSON.stringify(r.mark.highlight) === JSON.stringify([255, 255, 0]),
          JSON.stringify(r.mark));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
    check('★ 显式取消：回显 null 而不是缺席', r.off === true && r.cleared.highlight === null,
          JSON.stringify(r.cleared));
    check('★ 一次撤销回到取消之前（高亮还在）',
          JSON.stringify(r.restored.highlight) === JSON.stringify([255, 255, 0]),
          JSON.stringify(r.restored));
  });

  test('段落对齐：左中右改变行的几何，回显与撤销一致', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲\n乙');
      await e.setCaret(1);
      await e.flush();
      const left = (await e.caret()).rect.x;
      const a0 = await e.paragraphFormatAt();
      const c0 = await e.paragraphFormat({ align: 'center' });
      const c1 = await e.paragraphFormat({ align: 'center' });
      await e.flush();
      await e.setCaret(1);
      const center = (await e.caret()).rect.x;
      const atCenter = await e.paragraphFormatAt();
      await e.paragraphFormat({ align: 'right' });
      await e.flush();
      await e.setCaret(1);
      const right = (await e.caret()).rect.x;
      const atRight = await e.paragraphFormatAt();
      await e.setCaret(3);
      await e.flush();
      const other = (await e.caret()).rect.x;
      const otherMark = await e.paragraphFormatAt();
      await e.undo();
      await e.flush();
      await e.setCaret(1);
      const undone = (await e.caret()).rect.x;
      return { left, center, right, other, atCenter, atRight, otherMark, undone, a0, c0, c1 };});
    check('初始没有显式对齐', r.a0.align === undefined, JSON.stringify(r.a0));
    check('居中写入返回 true', r.c0 === true, String(r.c0));
    check('★ 回显 align=center', r.atCenter.align === 'center', JSON.stringify(r.atCenter));
    check('★ 同值再设幂等 false', r.c1 === false, String(r.c1));
    check('★ 右对齐回显 align=right', r.atRight.align === 'right', JSON.stringify(r.atRight));
    check('★ 几何：左 < 中 < 右', r.center > r.left + 8 && r.right > r.center + 8,
          JSON.stringify([r.left, r.center, r.right]));
    check('第二段不受影响（没有显式对齐，x 与左对齐相同）',
          r.otherMark.align === undefined && Math.abs(r.other - r.left) <= 1.5,
          JSON.stringify([r.other, r.left, r.otherMark]));
    check('★ 撤销一次回到居中（x 回到居中位置）', Math.abs(r.undone - r.center) <= 1.5,
          JSON.stringify([r.undone, r.center]));
  });

  test('字号：字符字号变大之后页数增加', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const lines = [];
      for (let i = 0; i < 120; i++) lines.push('第' + (i + 1) + '段的文字内容，用来撑出多页。');
      await e.setText(lines.join('\n'));
      await e.flush();
      const before = (await e.geometry()).pages;
      await e.selectAll();
      const ok = await e.format({ size: 24 });
      await e.flush();
      const after = (await e.geometry()).pages;
      await e.setCaret(2);
      const mark = await e.formatAt();
      return { before, after, ok, mark };});
    check('命令返回 true', r.ok === true, String(r.ok));
    check('字号写进了标记', r.mark.size === 24, JSON.stringify(r.mark));
    check('★ 字号变大之后页数增加', r.after > r.before, r.before + ' → ' + r.after);
  });

  test('行距：段落格式改变行高', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const lines = [];
      for (let i = 0; i < 120; i++) lines.push('第' + (i + 1) + '段的文字内容，用来撑出多页。');
      await e.setText(lines.join('\n'));
      await e.flush();
      const before = (await e.geometry()).pages;
      await e.selectAll();
      const ok = await e.paragraphFormat({ lineSpacing: { rule: 'auto', factor: 2 } });
      await e.flush();
      const after = (await e.geometry()).pages;
      await e.setCaret(2);
      const para = await e.paragraphFormatAt();
      return { before, after, ok, para };});
    check('命令返回 true', r.ok === true, String(r.ok));
    check('行距写进了段落格式', r.para.lineSpacing?.factor === 2, JSON.stringify(r.para));
    check('★ 行距放大之后页数增加', r.after > r.before, r.before + ' → ' + r.after);
  });

  test('★ 固定值行距比字矮时，墨迹在行槽底停住', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    // 裁字只在"固定值比字矮"时发生，而且改完行距画面必须跟着重画 —— 后半句不是多余的：
    //   页位图的新鲜度只比指纹，而"字形坐标一个都没动、只有裁切变了"是常态
    //   （单行段落换行距规则时基线不动）。行指纹里漏了裁切，命令返回 true、读回也对，
    //   屏幕上仍是旧帧。
    const r = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(1);
      await D.stopBlink();
      await H.flush();
      const pm = await D.pageMetrics();
      const depth = async () => {
        // 呈现挂在 rAF 上：不等两帧读到的是上一拍的画布。
        await new Promise((res) => requestAnimationFrame(() => requestAnimationFrame(res)));
        const c = CARET();
        const el = QA('.heditor-pages canvas')
          .filter((x) => x.dataset.page === String(c.page))[0] as HTMLCanvasElement;
        const t = document.createElement('canvas');
        t.width = el.width;
        t.height = el.height;
        const g = t.getContext('2d')!;
        g.drawImage(el, 0, 0);
        const d = g.getImageData(0, 0, el.width, el.height).data;
        const dens = el.width / pm.widthPt;          // 设备像素 / 磅
        // 行槽顶 = 光标矩形的上边；"往下多深还有墨"就是裁边到哪。
        const y0 = Math.floor(c.y);
        const x0 = Math.max(0, Math.floor(c.x));
        const x1 = Math.min(el.width, Math.floor(c.x + 200));
        let last = y0;
        for (let y = Math.max(0, y0); y < Math.min(el.height, y0 + 80); y++) {
          let n = 0;
          for (let x = x0; x < x1; x++) if (d[(y * el.width + x) * 4] < 128) n++;
          if (n >= 3) last = y;
        }
        return { depth: (last - y0) / dens, slot: c.h / dens };
      };
      const auto = await depth();
      await H.paragraphFormat({ lineSpacing: { rule: 'exact', exact: 8 } });
      await H.flush();
      const exact8 = await depth();
      await H.paragraphFormat({ lineSpacing: { rule: 'auto', factor: 1 } });
      await H.flush();
      const back = await depth();
      return { auto, exact8, back };
    });

    check('★ 单倍行距下墨迹落到基线以下（不是贴着行顶）',
      r.auto.depth > 9.5, `深 ${r.auto.depth.toFixed(1)} 磅 / 行槽 ${r.auto.slot.toFixed(1)}`);
    check('★ 固定值 8 磅：行槽压到 8 磅那一档（比单倍矮两磅以上）',
      r.exact8.slot < r.auto.slot - 1.5, `${r.auto.slot.toFixed(2)} → ${r.exact8.slot.toFixed(2)} 磅`);
    check('★ 固定值 8 磅：墨迹在行槽底停住（裁字生效，不是照旧画到基线下面）',
      r.exact8.depth <= r.exact8.slot + 0.5 && r.exact8.depth < r.auto.depth - 1,
      `auto ${r.auto.depth.toFixed(1)} / exact ${r.exact8.depth.toFixed(1)} / 行槽 ${r.exact8.slot.toFixed(2)}`);
    check('★ 改回单倍：墨迹又落到基线以下（页位图跟着重画了，不是留着旧帧）',
      Math.abs(r.back.depth - r.auto.depth) < 1.0, `深 ${r.back.depth.toFixed(1)} 磅`);
  });

  // 行高以单倍行高（字体的 ascent + descent）为基准乘倍数，倍数小于 1 时行槽跟着变矮。
  //   单倍行高与字号之比是字体度量，不是字号本身：自带的三款字体是 1.448 em，行间隙为 0。
  test('行距：0.8 倍把行高压到单倍的八成，页数跟着少', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines = [];
      for (let i = 0; i < 200; i++) lines.push('第' + (i + 1) + '段的文字内容，用来撑出多页。');
      await H.setText(lines.join('\n'));
      await H.flush();
      const pages1 = (await H.geometry()).pages;
      await H.selectAll();
      await H.paragraphFormat({ lineSpacing: { rule: 'auto', factor: 0.8 } });
      await H.flush();
      const pages08 = (await H.geometry()).pages;
      // 行高改用反白矩形的行距来量：那是磅值，没有设备像素的取整误差。
      await H.setText('甲乙丙丁戊己庚辛壬癸子丑寅卯辰巳午未申酉戌亥'.repeat(6));
      await H.flush();
      const pitch = async () => {
        await H.selectAll();
        await H.flush();
        const rs = SEL().rects;
        return { v: rs[1].y - rs[0].y, h: rs[0].h, n: rs.length,
                 size: (await H.paragraphFormatAt()).size ?? 0 };
      };
      const one = await pitch();
      await H.selectAll();
      await H.paragraphFormat({ lineSpacing: { rule: 'auto', factor: 0.8 } });
      const tight = await pitch();
      await H.selectAll();
      await H.paragraphFormat({ lineSpacing: { rule: 'auto', factor: 1.5 } });
      const loose = await pitch();
      return { one, tight, loose, pages1, pages08 };
    });
    check('前提：这一段折成两行以上，单倍行高量得出来',
              r.one.n >= 2 && r.one.v > 10, `行距 ${r.one.v} 磅，字号 ${r.one.size}`);
    check('★ 单倍行高是字体行高，不是字号（自带字体 1.448 em）',
              Math.abs(r.one.v / r.one.size - 1.448) < 0.01,
              `行高 ${r.one.v} / 字号 ${r.one.size} = ${r.one.v / r.one.size}`);
    check('★ 0.8 倍的行高就是单倍的八成',
              Math.abs(r.tight.v - r.one.v * 0.8) < 0.05,
              `单倍 ${r.one.v}，0.8 倍 ${r.tight.v}`);
    check('★ 0.8 倍的反白高度等于压过之后的行高（不是被单倍顶住）',
              Math.abs(r.tight.h - r.tight.v) < 0.05,
              `行距 ${r.tight.v}，反白高 ${r.tight.h}`);
    check('反向：1.5 倍的行高是单倍的一倍半',
              Math.abs(r.loose.v - r.one.v * 1.5) < 0.05,
              `单倍 ${r.one.v}，1.5 倍 ${r.loose.v}`);
    check('★ 0.8 倍下同样的段落排得更少页',
              r.pages08 < r.pages1, `${r.pages1} → ${r.pages08}`);
  });

  // 三态的后两档按磅值排：fixed 就是那个数（比字矮时按行裁字），至少取固定值与内容高的
  //   较大者。裁字只在绘制那一步：行高与字面盒各归各的，压行不改基线以上。
  test('行距：固定值与最小值按磅值排，固定值比字矮时裁掉字的底部', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.configure({ zoom: 2 });
      await H.setText('甲乙丙丁戊己庚辛壬癸子丑寅卯辰巳午未申酉戌亥');
      await H.flush();
      const band = async (spacing: LineSpacing) => {
        await H.selectAll();
        await H.paragraphFormat({ lineSpacing: spacing });
        await H.flush();
        await H.selectAll();
        await H.flush();
        const rs = SEL().rects;
        await H.setCaret(1);
        await H.flush();
        const back = (await H.paragraphFormatAt()).lineSpacing;
        return { h: rs[0] ? rs[0].h : 0, back };
      };
      const one = await band({ rule: 'auto', factor: 1 });
      const onePointThree = await band({ rule: 'auto', factor: 1.3 });
      const fixed20 = await band({ rule: 'exact', exact: 20 });
      const least30 = await band({ rule: 'atLeast', exact: 30 });
      const least5 = await band({ rule: 'atLeast', exact: 5 });
      return { one, onePointThree, fixed20, least30, least5 };
    });
    check('前提：单倍行距量得出来', r.one.h > 10, `反白高 ${r.one.h}`);
    // 倍数按 1/240 行存，1.3 就是 312：读回必须还是 1.3，不能变成 1.2999999523162842。
    check('★ 1.3 倍读回还是 1.3（整数刻度，不经过浮点）',
              r.onePointThree.back?.factor === 1.3, JSON.stringify(r.onePointThree.back));
    check(' 1.3 倍的行高就是单倍的 1.3 倍',
              Math.abs(r.onePointThree.h - r.one.h * 1.3) < 0.05,
              `单倍 ${r.one.h}，1.3 倍 ${r.onePointThree.h}`);
    check('★ 固定值 20：反白高就是 20 磅',
              Math.abs(r.fixed20.h - 20) < 0.05, `反白高 ${r.fixed20.h}`);
    check(' 读回是固定值 20 磅',
              r.fixed20.back?.rule === 'exact' && r.fixed20.back?.exact === 20,
              JSON.stringify(r.fixed20.back));
    check('★ 最小值 30：内容更矮，按 30 磅排',
              Math.abs(r.least30.h - 30) < 0.05, `反白高 ${r.least30.h}`);
    check('★ 最小值 5：内容更高，退回单倍（不是 5）',
              Math.abs(r.least5.h - r.one.h) < 0.05,
              `单倍 ${r.one.h}，最小值 5 排出来 ${r.least5.h}`);
    check(' 读回仍是最小值 5（读回的是写进去的那一份）',
              r.least5.back?.rule === 'atLeast' && r.least5.back?.exact === 5,
              JSON.stringify(r.least5.back));

    // 裁字：同一行字，量"从行槽顶往下多深还有墨"。固定值 8 磅比字矮，墨迹必须在 8 磅处
    //   停住；改回多倍之后必须又落回基线下面 —— 这一条同时盯着"改完段落格式画面必须重画"：
    //   单行段落换行距规则时字形坐标一点不动，只有裁切变了，行指纹必须带着裁切与行高，
    //   否则页位图被判成还新鲜，命令返回 true、读回也对，画布上还是旧墨。
    //   文档必须短到只有一行：多行时量到的是下一行的墨。
    const depth = async (spacing: any) => {
      await p.run(async (a0) => {
        await H.configure({ showMarks: 'none' });
        await H.selectAll();
        await H.paragraphFormat({ lineSpacing: a0 });
        await H.flush();
        return true;
      }, spacing);
      // 换行距要重排重画；读帧前等两帧，否则拿到的是上一拍的位图。
      await p.page.evaluate(
        () =>
          new Promise<void>((done) => {
            requestAnimationFrame(() => requestAnimationFrame(() => done()));
          }),
      );
      return p.run(async () => {
        await H.selectAll();
        await H.flush();
        const z = ZOOM();
        const r = SEL().rects[0];
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const x0 = Math.max(0, Math.floor(r.x * z));
        const x1 = Math.min(w, Math.ceil((r.x + r.w) * z));
        const top = Math.floor((r.page - first) * step + r.y * z);
        let last = top;
        for (let dy = 0; dy < Math.round(40 * z); ++dy) {
          let n = 0;
          for (let x = x0; x < x1; ++x) {
            const i = ((top + dy) * w + x) * 4;
            if (f[i] < 128 && f[i + 1] < 128 && f[i + 2] < 128) ++n;
          }
          if (n >= 3) last = top + dy;
        }
        return { band: r.h, depth: (last - top) / z };
      });
    };
    // 编辑标记要关掉：段落标记是另一条绘制路径，不跟着字形一起裁，留着会污染"墨到多深"。
    const marks0 = await p.run(async () => H.config().showMarks);
    await p.run(async () => {
      await H.setText('甲乙丙丁戊己庚辛'); await H.flush(); return true;
    });
    const full = await depth({ rule: 'auto', factor: 1 });
    const cut = await depth({ rule: 'exact', exact: 8 });
    const back = await depth({ rule: 'auto', factor: 1 });
    check('前提：单倍行距下字的墨迹落到基线下面', full.depth > 12, JSON.stringify(full));
    check('★ 固定值 8 磅：墨迹在行槽底停住（字的底部被裁掉）', cut.depth <= 8.6, JSON.stringify(cut));
    check('★ 改回多倍之后墨迹又落下去（改完段落格式画面跟着重画）', back.depth > 12,
          JSON.stringify(back));
    await p.run((v) => H.configure({ showMarks: v }), marks0);
  });

  // 段前距与上一段的段后距相加，不折叠（CSS 相邻 margin 会折叠成 6，Word 是 12）。
  //   页顶那一段不加：分页之后段首那一截属于页边距；文档第一段照加。
  test('段前距：与上一段的段后距相加，页顶那一段不加', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.configure({ zoom: 2 });
      await H.setText('甲\n乙\n丙');
      await H.flush();
      // 三段的段首各占一格：1、3、5（每段一个字加一枚段落标记）。
      const top = async (flow: number) => {
        await H.setCaret(flow);
        await H.flush();
        const c = CARET();
        return { y: c.y, h: c.h, page: c.page };
      };
      const gap = async () => {
        const a = await top(1);
        const b = await top(3);
        return { v: (b.y - a.y - a.h) / ZOOM(), a };
      };
      // 段落格式挂在段末那枚标记上：选区要盖到下一段开头，那枚标记才在范围内。
      const setPara1 = async (patch: ParaFormatPatch) => {
        await H.select(3, 5);
        return H.paragraphFormat(patch);
      };
      const before = await gap();
      const ok1 = await setPara1({ spaceBefore: 10 });
      const after = await gap();
      const kept = (await H.paragraphFormatAt()).spaceBefore;
      await H.undo();
      const undone = await gap();
      const cleared = (await H.paragraphFormatAt()).spaceBefore;
      await H.select(1, 3);
      const ok2 = await H.paragraphFormat({ spaceBefore: 12 });
      const first = await top(1);
      const ok3 = await setPara1({ pageBreakBefore: true, spaceBefore: 10 });
      const paged = await top(3);
      const ok4 = await setPara1({ spaceBefore: 0 });
      const pagedNo = await top(3);
      return { before, after, kept, undone, cleared, first, paged, pagedNo, z: ZOOM(),
               ok: [ok1, ok2, ok3, ok4] };
    });
    check('四条命令都返回 true', r.ok.every((v: boolean) => v === true), JSON.stringify(r.ok));
    check('前提：段间只有上一段的段后距（6 磅）',
              Math.abs(r.before.v - 6) < 0.8, `量得 ${r.before.v}`);
    check('★ 段前距与上一段的段后距相加（6 + 10 = 16，不是折叠成 10）',
              Math.abs(r.after.v - 16) < 0.8, `量得 ${r.after.v}`);
    check(' 段前距写进了段落格式', r.kept === 10, String(r.kept));
    check(' 一步撤销把段前距退掉，段间回到 6 磅',
              (r.cleared === 0 || r.cleared === undefined) &&
              Math.abs(r.undone.v - 6) < 0.8,
              `读回 ${r.cleared}，量得 ${r.undone.v}`);
    check('★ 文档第一段照样让出段前距（12 磅）',
              Math.abs((r.first.y - r.before.a.y) / r.z - 12) < 1,
              `行顶 ${r.before.a.y} → ${r.first.y} px，密度 ${r.z}`);
    check('前提：第二段段前分页之后落在第二页',
              r.paged.page === 1, `第 ${r.paged.page} 页`);
    check('★ 页顶那一段不加段前距（把 10 磅改成 0，页内行顶一模一样）',
              r.paged.y === r.pagedNo.y, `带段前距 ${r.paged.y} px，改成 0 之后 ${r.pagedNo.y} px`);
  });

  test('选区中间加粗：只有选中的那几个字变，别处不动', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁戊己庚辛');
      await e.select(3, 6);
      const ok = await e.format({ bold: true });
      await e.flush();
      const at = async (o: number) => {
        await e.setCaret(o + 1);
        return (await e.formatAt()).bold === true;
      };
      return { ok, text: await e.text(), head: await at(0), in: await at(3), tail: await at(7) };});
    check('命令返回 true', r.ok === true, String(r.ok));
    check('文本一个字没变', r.text === '甲乙丙丁戊己庚辛', r.text);
    check('★ 选区之后的那一段之前是普通字', r.head === false, String(r.head));
    check('★ 选中的字变粗了', r.in === true, String(r.in));
    check('★ 选区之后的那一段之后还是普通字', r.tail === false, String(r.tail));
  });

  test('回显：有选区时报"共同的标记"，混合选区不点亮', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁戊己庚辛');
      await e.select(3, 6);
      await e.format({ bold: true });
      await e.flush();
      // 完全落在粗体里
      await e.select(3, 5);
      const inside = await e.formatAt();
      // 一半粗一半不粗
      await e.select(1, 8);
      const mixed = await e.formatAt();
      // 完全落在普通字里
      await e.select(1, 3);
      const outside = await e.formatAt();
      return { inside, mixed, outside };});
    check('★ 整段都在粗体里：报粗', r.inside.bold === true, JSON.stringify(r.inside));
    check('★ 混合选区：不报粗（没有统一值）', r.mixed.bold !== true, JSON.stringify(r.mixed));
    check('★ 全在普通字里：报不粗', r.outside.bold !== true, JSON.stringify(r.outside));
  });

  test('工具条：连点两下增大字号走两档', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const btn = Q('.heditor-ribbon__button[data-act="grow"]');
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      await e.format({ size: 14 });
      await e.flush();
      // 两下之间不等：这正是"读到旧值就只走一档"的那条路。
      btn.click();
      btn.click();
      await new Promise((r) => setTimeout(r, 800));
      await e.setCaret(2);
      const mark = await e.formatAt();
      return { mark };});
    check('★ 两下就是两档（14 → 16 → 18）', r.mark.size === 18, JSON.stringify(r.mark));
  });

  test('撤销：一次撤销把切开的正文合回去', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁戊己庚辛');
      await e.select(3, 6);
      await e.format({ bold: true });
      await e.flush();
      await e.undo();
      await e.flush();
      await e.setCaret(4);
      const mark = await e.formatAt();
      return { text: await e.text(), mark };});
    check('文本还是那八个字', r.text === '甲乙丙丁戊己庚辛', r.text);
    check('★ 一次撤销就把加粗退掉', r.mark.bold !== true, JSON.stringify(r.mark));
  });

  test('整段改字重/斜体：增量排版必须跟全量一致', async ({ open }) => {
    // 这一条挡的是"改完画面上没变、动一下字号才跟着变"：文本没动、run 边界也没动时，
    //   整形缓存若把字重漏在指纹之外，就会拿旧字形的排版结果接着用。自审是唯一能当场
    //   看见这件事的判据（它拿运行时排版跟一次全量重排逐字形比）。
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const t = '整段对照文字 ABCD';
      await e.setText([t, t, t].join('\n'));
      await e.flush();
      const audit = async () => ({
        compile: (await D.auditCompile()).diff,
        layout: (await D.auditLayout()).diff,
      });
      const start = await audit();
      // 整段选中：文本与 run 边界都不变，只有标记变。
      await e.select(1, 12);
      await e.format({ bold: true });
      await e.flush();
      const bold = await audit();
      await e.select(13, 24);
      await e.format({ italic: true });
      await e.flush();
      const italic = await audit();
      await e.select(25, 36);
      await e.format({ underline: true, size: 20 });
      await e.flush();
      const both = await audit();
      return { start, bold, italic, both };});
    check('起点就干净', r.start.compile === 0 && r.start.layout === 0, JSON.stringify(r.start));
    check('★ 整段加粗之后：编译与排版都跟上', r.bold.compile === 0 && r.bold.layout === 0,
          JSON.stringify(r.bold));
    check('★ 整段斜体之后：编译与排版都跟上', r.italic.layout === 0, JSON.stringify(r.italic));
    check('★ 下划线 + 字号一起改之后：仍然一致', r.both.layout === 0, JSON.stringify(r.both));
  });

  test('画面重画：粗体、斜体、下划线各改一次，像素必须跟着变', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 一行一个字：这三类改动都不会让任何字形的 x/y 移动（合成倾斜不改推进，下划线是另
    //   画一条线，单字也不动位置），所以"画出来不一样"只能靠标记本身进页指纹。指纹漏了
    //   它们，就是"命令成功、读回也对、画面停在旧帧"。
    await p.run(async () => {const e = window.__demo;
      await e.setText('甲\n乙\n丙\n丁\n戊');
      // 光标是瞬态、会闪：设成全透明，截图里只剩内容像素。
      await e.configure({ caretStyle: Object.assign({}, e.config().caretStyle, { color: [0, 0, 0, 0] }) });
      await e.setCaret(1);
      await e.flush();});

    const clip = await p.run(async () => {
      const e = window.__demo;
      const r = (await e.caret()).rect;
      const pg = EL('.heditor-pages').getBoundingClientRect();
      const d = window.devicePixelRatio || 1;
      return { x: pg.left + r.x / d - 8, y: pg.top + r.y / d - 10, width: 160, height: 220 };});

    /**
     * 拍一张并算摘要：判据只关心"这一拍和上一拍是不是同一张"，不比绝对像素。
     * @returns 截图的摘要
     */
    const shot = async (): Promise<string> => {
      const buf = await p.page.screenshot({ clip });
      return createHash('sha1').update(buf).digest('hex');
    };

    /**
     * 在某一页上打开一种标记，回来之后拍一张。
     * @param flow 段首那一格（三段的段首是 1、3、5）
     * @param key 哪个字段
     * @returns 这一拍与上一拍的两张摘要
     */
    const apply = async (
      flow: number,
      key: string,
      value: unknown = true,
    ): Promise<{ before: string; after: string }> => {
      await p.run(async (f) => { await H.setCaret(f); await H.flush(); }, flow);
      await p.page.waitForTimeout(300);
      const before = await shot();
      await p.run(async (a) => {
        await H.select(a.flow, a.flow + 1);
        await H.format({ [a.key]: a.value });
        await H.setCaret(a.flow);
        await H.flush();
      }, { flow, key, value });
      await p.page.waitForTimeout(500);
      return { before, after: await shot() };
    };

    const bold = await apply(1, 'bold');
    check('★ 加粗之后画面变了', bold.before !== bold.after, '两拍一模一样');
    const italic = await apply(3, 'italic');
    check('★ 斜体之后画面变了', italic.before !== italic.after, '两拍一模一样');
    const underline = await apply(5, 'underline');
    check('★ 下划线之后画面变了', underline.before !== underline.after, '两拍一模一样');
    const strikeout = await apply(7, 'strikeout');
    check('★ 删除线之后画面变了', strikeout.before !== strikeout.after, '两拍一模一样');
    const highlight = await apply(9, 'highlight', [255, 255, 0]);
    check('★ 高亮之后画面变了', highlight.before !== highlight.after, '两拍一模一样');
  });

  test('敲字继承：段落末尾接字沿用前一个字的格式，已有的字不动', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      // 一段「甲乙丙丁」：块起点 1，第 o 个字前面那一格是 o + 1。
      const bold = async (n: number) => {
        await e.select(1, n + 1);
        await e.format({ bold: true });
        await e.flush();
      };
      const read = async (o: number) => {
        await e.setCaret(o + 1);
        return (await e.formatAt()).bold === true;
      };
      // 末尾接两个字：这两个字必须跟着前一个字变粗。
      //   先收起选区 —— 用户是"点一下末尾再敲"，点完选区就没了；带着选区敲字是替换，
      //   那是另一条路（Word 也一样）。
      await e.setText('甲乙丙丁');
      await bold(4);
      await e.setCaret(5);
      await e.insertText(5, '戊己');
      await e.flush();
      const tail = { text: await e.text(), 0: await read(0), 3: await read(3),
                     4: await read(4), 5: await read(5) };

      // 段落开头敲字：左边没有字，沿用右边那一段（Word 同一条规则）。
      await e.setText('甲乙');
      await bold(2);
      await e.setCaret(1);
      await e.insertText(1, '丙');
      await e.flush();
      const head = { text: await e.text(), 0: await read(0), 2: await read(2) };
      return { tail, head };});
    check('正文没丢没乱', r.tail.text === '甲乙丙丁戊己', r.tail.text);
    check('原来的字还是粗的', r.tail[0] === true && r.tail[3] === true,
          JSON.stringify(r.tail));
    check('★ 末尾接的字跟着变粗（第一个）', r.tail[4] === true, JSON.stringify(r.tail));
    check('★ 末尾接的字跟着变粗（第二个）', r.tail[5] === true, JSON.stringify(r.tail));
    check('开头敲的字沿用右边那段', r.head[0] === true, JSON.stringify(r.head));
    check('后面的字还是粗的', r.head[2] === true, JSON.stringify(r.head));
  });

  test('落点继承：格式段左边取左边、右边取它自己', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      // 一段里只有一个字改了格式：左右两边界各敲一次，答案必须落在各自左边那一段上。
      await e.setText('甲乙丙丁');
      await e.select(2, 3);
      await e.format({ bold: true });
      await e.clearSelection();
      // 左边界敲：沿用左边「甲」的普通格式，不是右边「乙」的加粗。
      await e.setCaret(2);
      await e.insertText(2, 'X');
      // 右边界敲：接在「乙」后面往下写，沿用加粗，不是右边「丙」的普通格式。
      await e.setCaret(4);
      await e.insertText(4, 'Y');
      await e.flush();
      // 逐字读（单字选区报的就是那个字自己的标记）。
      const mark = async (o: number) => {
        await e.select(o + 1, o + 2);
        return (await e.formatAt()).bold === true;
      };
      const chars = [];
      for (let i = 0; i < 6; ++i) chars.push(await mark(i));
      // 工具栏回显：空选区落在哪一侧就报哪一侧 —— 与敲字同一个口径。
      const show = async (o: number) => {
        await e.setCaret(o + 1);
        return (await e.formatAt()).bold === true;
      };
      const caret = { afterLeft: await show(2), afterBold: await show(3) };
      return { text: await e.text(), chars, caret };});
    check('文本接在两侧', r.text === '甲X乙Y丙丁', r.text);
    check('原来的字没被带跑', r.chars[0] === false && r.chars[2] === true && r.chars[4] === false,
          JSON.stringify(r.chars));
    check('★ 左边界敲的字不加粗（沿用左边那一段）', r.chars[1] === false, JSON.stringify(r.chars));
    check('★ 右边界敲的字加粗（接着加粗那一段往下写）', r.chars[3] === true, JSON.stringify(r.chars));
    check('★ 回显同口径：左边界处报普通', r.caret.afterLeft === false, JSON.stringify(r.caret));
    check('★ 回显同口径：加粗段右边报加粗', r.caret.afterBold === true, JSON.stringify(r.caret));
  });

  test('上标下标：三态回显、互斥、normal 取消与一次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const sup = await e.format({ vertAlign: 'superscript' });
      const again = await e.format({ vertAlign: 'superscript' });
      await e.flush();
      await e.setCaret(2);
      const atSup = await e.formatAt();
      const effSup = await e.formatAt({ effective: true });
      await e.select(1, 3);
      const sub = await e.format({ vertAlign: 'subscript' });
      await e.flush();
      await e.setCaret(2);
      const atSub = await e.formatAt();
      await e.select(1, 3);
      const normal = await e.format({ vertAlign: 'normal' });
      await e.flush();
      await e.setCaret(2);
      const atNormal = await e.formatAt();
      const text = await e.text();
      await e.undo();
      await e.flush();
      await e.setCaret(2);
      const undone = await e.formatAt();
      return { sup, again, atSup, effSup, sub, atSub, normal, atNormal, text, undone };});
    check('写入上标返回 true', r.sup === true, String(r.sup));
    check('★ 同值再设一遍返回 false（幂等）', r.again === false, String(r.again));
    check('★ 回显 vertAlign=superscript', r.atSup.vertAlign === 'superscript', JSON.stringify(r.atSup));
    check('★ 实际生效档位也是 superscript', r.effSup.vertAlign === 'superscript',
          JSON.stringify(r.effSup));
    check('★ 改下标：互斥替换成功', r.sub === true && r.atSub.vertAlign === 'subscript',
          JSON.stringify([r.sub, r.atSub]));
    check('★ normal 是显式回显（不是缺席）', r.normal === true && r.atNormal.vertAlign === 'normal',
          JSON.stringify([r.normal, r.atNormal]));
    check('文本一个字没变', r.text === '甲乙丙丁', r.text);
    check('★ 一次撤销回到 normal 之前的下标', r.undone.vertAlign === 'subscript',
          JSON.stringify(r.undone));
  });

  test('上标下标：墨迹上移 / 下移并缩小到约 0.65 倍，行高不变', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      const e = window.__demo;
      await e.configure({ showMarks: 'none' });
      await e.configure({
        caretStyle: Object.assign({}, e.config().caretStyle, { color: [0, 0, 0, 0] }),
      });
      await e.setText('甲');
      await e.select(1, 2);
      await e.format({ size: 48 });
      await e.flush();
      await e.select(1, 2);
      return true;
    });

    /**
     * 等两帧再读页画布：呈现挂在 rAF 上，不等会读到上一拍。
     */
    const settle = async (): Promise<void> => {
      await p.page.evaluate(
        () =>
          new Promise<void>((done) => {
            requestAnimationFrame(() => requestAnimationFrame(() => done()));
          }),
      );
    };

    /**
     * 量选区矩形内墨迹的上下沿（相对选区行顶，磅）。
     */
    const bounds = async (): Promise<{ top: number; bottom: number; lineH: number }> => {
      await settle();
      return p.run(async () => {
        await H.flush();
        const z = ZOOM();
        const r = SEL().rects[0];
        const step = D.pagePx().h + D.pagePx().gap;
        const first = D.editStats().windowFirstPage;
        const F = await PIX();
        const f = F.data;
        const w = F.w;
        const x0 = Math.max(0, Math.floor(r.x * z));
        const x1 = Math.min(w, Math.ceil((r.x + r.w) * z));
        const top0 = Math.floor((r.page - first) * step + r.y * z);
        let top = Infinity;
        let bottom = -Infinity;
        const span = Math.round(80 * z);
        for (let dy = -span; dy < span; ++dy) {
          const y = top0 + dy;
          if (y < 0 || y >= F.h) continue;
          let n = 0;
          for (let x = x0; x < x1; ++x) {
            const i = (y * w + x) * 4;
            if (f[i] < 128 && f[i + 1] < 128 && f[i + 2] < 128) ++n;
          }
          if (n >= 2) {
            if (dy < top) top = dy;
            if (dy > bottom) bottom = dy;
          }
        }
        return { top: top / z, bottom: bottom / z, lineH: r.h };
      });
    };

    const apply = async (va: 'superscript' | 'subscript' | 'normal'): Promise<void> => {
      await p.run(async (v) => {
        await H.select(1, 2);
        await H.format({ vertAlign: v });
        await H.flush();
        await H.select(1, 2);
      }, va);
    };

    const normal = await bounds();
    await apply('superscript');
    const sup = await bounds();
    const supSize = await p.run(async () => {
      await H.select(1, 2);
      return (await H.formatAt({ effective: true })).size;
    });
    await apply('subscript');
    const sub = await bounds();
    await apply('normal');
    const back = await bounds();
    const par = await p.run(async () => ({ paras: await H.paragraphs(), pageCount: (await H.geometry()).pages }));

    check('前提：量到了墨迹（上下沿都在选区附近）',
          Number.isFinite(normal.top) && Number.isFinite(normal.bottom), JSON.stringify(normal));
    const normalH = normal.bottom - normal.top;
    const supH = sup.bottom - sup.top;
    const subH = sub.bottom - sub.top;
    check('★ 上标：墨迹比正常上移', sup.top < normal.top - 1.5,
          JSON.stringify([normal.top, sup.top]));
    check('★ 上标：字形明显缩小（约为原字高的 0.65 倍）',
          supH < normalH * 0.8 && supH > normalH * 0.5,
          JSON.stringify([normalH, supH, supH / normalH]));
    check('★ 下标：墨迹比正常下移', sub.bottom > normal.bottom + 2,
          JSON.stringify([normal.bottom, sub.bottom]));
    check('★ 下标：字形明显缩小（约为原字高的 0.65 倍）',
          subH < normalH * 0.8 && subH > normalH * 0.5,
          JSON.stringify([normalH, subH, subH / normalH]));
    check('行盒高度不变（上下标不改变行高）',
          Math.abs(normal.lineH - sup.lineH) < 0.01 && Math.abs(normal.lineH - sub.lineH) < 0.01,
          JSON.stringify([normal.lineH, sup.lineH, sub.lineH]));
    check('★ 回到 normal 画面还原', Math.abs(back.top - normal.top) <= 0.5 &&
          Math.abs(back.bottom - normal.bottom) <= 0.5, JSON.stringify([normal, back]));
    check('★ 生效字号仍是模型字号 48（只缩字形，不缩字号回显）', supSize === 48,
          String(supSize));
    check('段数与页数没变', par.paras.length === 1 && par.pageCount === 1, JSON.stringify(par));
  });

  test('空选区：字符格式不动任何文字', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(3);
      await e.clearSelection();
      const ok = await e.format({ bold: true });
      await e.flush();
      await e.setCaret(2);
      const mark = await e.formatAt();
      return { ok, mark };});
    check('空选区返回 false（没有可改的字符）', r.ok === false, String(r.ok));
    check('附近的文字没被改粗', r.mark.bold !== true, JSON.stringify(r.mark));
  });
});

test.describe('文档水印', () => {
  test('水印：设上去画得出来，关掉就回去，一步撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {
      await H.setText('正文一二三四五六七八九十');
      await H.flush();
      await D.stopBlink();
    });
    const before = await p.run(async () => ({ st: await H.watermark(), ink: (await inkStats()).ink }));
    check('前置：还没有水印', before.st.enabled === false, JSON.stringify(before.st));

    await p.run(async () => {
      await H.setWatermark({ enabled: true, text: '内部资料', sizePt: 48 });
      await H.flush();
      await D.stopBlink();
      return true;
    });
    const after = await p.run(async () => ({ st: await H.watermark(), ink: (await inkStats()).ink }));
    check('★ 水印设上去了，读回文字与开关',
          after.st.enabled === true && after.st.text === '内部资料',
          JSON.stringify(after.st));
    check('★ 水印真的画进了帧（墨迹像素变多）', Number(after.ink) > Number(before.ink) + 500,
          `无 ${before.ink} → 有 ${after.ink}`);

    // 关掉：墨迹回落到原位（±60 容许抗锯齿与光标相位的差别）。
    await p.run(async () => {
      await H.setWatermark({ enabled: false });
      await H.flush();
      await D.stopBlink();
      return true;
    });
    const off = await p.run(async () => ({ st: await H.watermark(), ink: (await inkStats()).ink }));
    check('关掉之后水印不画了', off.st.enabled === false, JSON.stringify(off.st));
    check('★ 关掉之后墨迹回到原样（差 ' + String(Number(off.ink) - Number(before.ink)) + '）',
          Math.abs(Number(off.ink) - Number(before.ink)) < 60,
          `${before.ink} → ${off.ink}`);

    // 一步撤销：回到"开着"。
    const undone = await p.run(async () => {
      await H.undo();
      await H.flush();
      return await H.watermark();
    });
    check('★ 一步撤销把水印开回来', undone.enabled === true && undone.text === '内部资料',
          JSON.stringify(undone));
  });
});
