// 页眉页脚判据：内容落到文档、画在纸上那一条带、正文一行不动，撤销与存盘往返都要成立。
//
// 位置不自己换算：页顶那一条带取"页眉距离往下一点"到"正文上边距之前"，正文从页边距
//   起排，两者之间那条空白由页边距给出。判据只看带里有没有墨，不猜字画在哪一像素。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('页眉页脚', () => {
  test('页眉：画在页顶那一条带，正文一个像素不动，一步撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const before = await p.run(async () => {
      // 页 0 上纵向 [y0, y1) 磅范围内的墨迹数，左右各让开一段避开页框线。
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      await H.setText('正文一二三四五六七八九十');
      await H.flush();
      await D.stopBlink();
      return {
        hf: await H.headerFooter(),
        top: await inkOnPage(0, 10, 50),
        body: await inkOnPage(0, 60, 700),
        pages: (await H.geometry()).pages,
        text: await H.text(),
      };
    });
    check('前置：还没有页眉', before.hf.headers[1].text === '', JSON.stringify(before.hf.headers[1]));
    check('前置：页顶那一条带是白的', before.top === 0, String(before.top));
    check('前置：正文有墨（否则下面那条恒真）', before.body > 0, String(before.body));

    const changed = await p.run(async () => {
      const ok = await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '内部资料' });
      await H.flush();
      await D.stopBlink();
      return ok;
    });
    check('命令返回 true', changed === true, String(changed));

    const after = await p.run(async () => {
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      return {
        hf: await H.headerFooter(),
        top: await inkOnPage(0, 10, 50),
        body: await inkOnPage(0, 60, 700),
        pages: (await H.geometry()).pages,
        text: await H.text(),
      };
    });
    check('★ 页眉读回来就是写进去的那一句', after.hf.headers[1].text === '内部资料',
          JSON.stringify(after.hf.headers[1]));
    check('★ 页顶那一条带画出了墨', after.top > 0, String(after.top));
    check('★ 正文那一片的墨迹一个像素没变', after.body === before.body,
          before.body + ' 变 ' + after.body);
    check('正文一字未改', after.text === before.text, after.text);
    check('页数不变', after.pages === before.pages, before.pages + ' 变 ' + after.pages);

    const undone = await p.run(async () => {
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      await H.undo();
      await H.flush();
      await D.stopBlink();
      return { hf: await H.headerFooter(), top: await inkOnPage(0, 10, 50) };
    });
    check('★ 一步撤销把页眉退干净', undone.hf.headers[1].text === '',
          JSON.stringify(undone.hf.headers[1]));
    check('★ 撤销之后页顶又变回白的', undone.top === 0, String(undone.top));
  });

  test('页脚：落在页底那一条带，页顶不留东西', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      await H.setText('正文一二三四五六七八九十');
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '第 1 页', distancePt: 12 });
      await H.flush();
      await D.stopBlink();
      // 几何报的是 CSS 像素，判据按磅取带：CSSPT 是"一磅等于几个 CSS 像素"。
      const g = await H.geometry();
      const heightPt = g.page.h / CSSPT();
      return {
        hf: await H.headerFooter(),
        foot: await inkOnPage(0, heightPt - 50, heightPt - 6),
        top: await inkOnPage(0, 10, 50),
      };
    });
    check('页脚读回来就是写进去的那一句', r.hf.footers[1].text === '第 1 页',
          JSON.stringify(r.hf.footers[1]));
    check('★ 页底那一条带画出了墨', r.foot > 0, String(r.foot));
    check('页脚不会跑到页顶去', r.top === 0, String(r.top));
  });

  test('页眉在的时候打字：光标与流位置不被片段顶偏', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉' });
      await H.flush();
      // 片段挂在节下、不在正文流里：光标按正文流位置摆，最后一位仍然在正文末尾。
      await H.setCaret(3);
      await H.type('尾');
      await H.flush();
      return { text: await H.text(), hf: await H.headerFooter(), caret: await H.caret() };
    });
    check('★ 打进去的字落在正文末尾', r.text === '正文尾', r.text);
    check('页眉没被正文编辑改掉', r.hf.headers[1].text === '页眉', JSON.stringify(r.hf.headers[1]));
    check('光标停在刚打的那个字后面', r.caret.flow === 4, JSON.stringify(r.caret));
  });

  test('页眉撑高：正文整体下移，只动它管的那一页', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      // 一页上从 yFrom 往下第一行有墨的行顶（磅）；没有墨返回 -1。
      const firstInkRow = async (page: number, yFromPt: number, yToPt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.round(yFromPt * z);
        const y1 = Math.min(base + px.h, base + Math.round(yToPt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) {
              return (y - base) / z;
            }
          }
        }
        return -1;
      };
      const lines: string[] = [];
      for (let i = 0; i < 60; ++i) lines.push('第' + (i + 1) + '行正文');
      await H.setText(lines.join('\n'));
      await H.setCaret(0);
      await H.flush();
      await D.stopBlink();
      const z = ZOOM();
      const before = {
        bodyTop: (await H.caret()).rect.y / z,
        page1: await firstInkRow(1, 0, 300),
        pages: (await H.geometry()).pages,
      };
      // 六行页眉：内容底在 130 磅上下，远超 2cm 的上边距，非挤不可。用首页那一组 ——
      //   它只管第 0 页，第二页的正文要留在原处当反向臂。
      await H.setHeaderFooter({
        part: 'header',
        variant: 'first',
        text: '甲\n乙\n丙\n丁\n戊\n己',
      });
      await H.flush();
      await D.stopBlink();
      const after = {
        bodyTop: (await H.caret()).rect.y / z,
        page1: await firstInkRow(1, 0, 300),
        pages: (await H.geometry()).pages,
      };
      // 反向臂：把页眉清掉，正文回到上边距。
      await H.setHeaderFooter({ part: 'header', variant: 'first', text: '' });
      await H.flush();
      await D.stopBlink();
      const back = { bodyTop: (await H.caret()).rect.y / z };
      return { before, after, back };
    });

    // A4 + 2cm 上边距 = 56.7 磅。第一页的正文首行必须让到页眉底下，第二页（首页那一组
    //   只管第 0 页，奇数页与偶数页两组都是空的）的正文仍在边距上 —— 两条互为反向，
    //   只看一条都可能是"整篇平移"。
    check('前置：正文首行起于上边距', Math.abs(r.before.bodyTop - 56.7) < 1.0,
          String(r.before.bodyTop));
    // 读的是"第一行有墨的行顶"，比行顶低几个磅（字面盒顶到墨迹顶的间距）。
    check('前置：第二页从上边距起排', r.before.page1 > 55 && r.before.page1 < 66,
          String(r.before.page1));
    check('★ 页眉撑高之后第一页的正文整体下移', r.after.bodyTop - r.before.bodyTop > 60,
          JSON.stringify(r.after) + ' vs ' + JSON.stringify(r.before));
    check('★ 正文停在页眉内容底下（六行页眉约 170 磅，不是被推到半页之下）',
          r.after.bodyTop > 100 && r.after.bodyTop < 200, String(r.after.bodyTop));
    check('★ 第二页没有页眉，正文一动不动',
          Math.abs(r.after.page1 - r.before.page1) < 0.5,
          JSON.stringify(r.after) + ' vs ' + JSON.stringify(r.before));
    check('页数跟着变多（少了同样的行数一页装不下）', r.after.pages > r.before.pages,
          String(r.before.pages) + ' -> ' + String(r.after.pages));
    check('★ 清掉页眉之后回到上边距', Math.abs(r.back.bodyTop - r.before.bodyTop) < 0.5,
          String(r.back.bodyTop));
  });

  test('首页那一组只管第一页，存盘往返把六组都带回来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      const lines: string[] = [];
      for (let i = 0; i < 80; ++i) lines.push('第' + (i + 1) + '行正文');
      await H.setText(lines.join('\n'));
      await H.setHeaderFooter({ part: 'header', variant: 'first', text: '首页页眉' });
      await H.flush();
      await D.stopBlink();
      const g = await H.geometry();
      const first = await inkOnPage(0, 10, 50);
      const second = await inkOnPage(1, 10, 50);
      const saved = await window.__demo.save();
      await H.setHeaderFooter({ part: 'header', variant: 'first', text: '' });
      await H.flush();
      await H.open(saved);
      await H.flush();
      await D.stopBlink();
      const reopened = await H.headerFooter();
      return { pages: g.pages, first, second, saved, reopened };
    });
    check('前置：文档有两页以上', r.pages >= 2, String(r.pages));
    check('★ 第一页的页顶有墨', r.first > 0, String(r.first));
    check('★ 第二页不画首页那一组', r.second === 0, String(r.second));
    check('★ 存盘往返把首页页眉带回来', r.reopened.headers[0].text === '首页页眉',
          JSON.stringify(r.reopened.headers[0]));
    check('往返之后别的组仍然是空的', r.reopened.headers[1].text === '' &&
          r.reopened.footers[0].text === '', JSON.stringify(r.reopened));
  });

  test('只设一组页眉：后面每一页都画（偶数页那一组为空就沿用奇数页）', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const inkOnPage = async (page: number, y0pt: number, y1pt: number): Promise<number> => {
        const F = await PIX();
        const px = D.pagePx();
        const z = ZOOM();
        const base = page * (px.h + px.gap);
        const y0 = base + Math.max(0, Math.round(y0pt * z));
        const y1 = Math.min(base + px.h, base + Math.round(y1pt * z));
        const x0 = Math.round(58 * z);
        const x1 = F.w - x0;
        let n = 0;
        for (let y = y0; y < y1; ++y) {
          for (let x = x0; x < x1; ++x) {
            const o = (y * F.w + x) * 4;
            if (F.data[o] < 200 || F.data[o + 1] < 200 || F.data[o + 2] < 200) ++n;
          }
        }
        return n;
      };
      const lines: string[] = [];
      for (let i = 0; i < 120; ++i) lines.push('第' + (i + 1) + '行正文');
      await H.setText(lines.join('\n'));
      await H.flush();
      await D.stopBlink();
      const g = await H.geometry();
      const before: number[] = [];
      for (let pg = 0; pg < 3; ++pg) before.push(await inkOnPage(pg, 10, 50));
      // 只写奇数页那一组（默认组），偶数页那一组留空。
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '内部资料' });
      await H.flush();
      await D.stopBlink();
      const after: number[] = [];
      for (let pg = 0; pg < 3; ++pg) after.push(await inkOnPage(pg, 10, 50));
      return { pages: g.pages, before, after };
    });
    check('前置：文档至少三页', r.pages >= 3, String(r.pages));
    check('前置：三页的页顶都是白的', r.before.every((n) => n === 0), JSON.stringify(r.before));
    check('★ 第 1 页页顶画出了页眉', r.after[0] > 0, JSON.stringify(r.after));
    check('★ 第 2 页（偶数页）也画同一组页眉', r.after[1] > 0, JSON.stringify(r.after));
    check('★ 第 3 页也画', r.after[2] > 0, JSON.stringify(r.after));
  });
});

// 双击换流：页顶边距进页眉、页底进页脚、正文区退回正文。光标与打字都跟着当前流走，
//   正文那一条是反向臂 —— 页眉打字时正文一个字都不许变。
test.describe('双击换流', () => {
  test('双击页顶进页眉，打字落在页眉；双击正文回正文', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉' });
      await H.flush();
      await D.stopBlink();
      const body0 = await H.text();

      // 页顶那一条带（页边距之内）：连点两下就是双击。打字排在那条链后面 ——
      //   双击自己会先换流、再把落点摆好，断言只看"这个字落进了哪条流"。
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      // 光标挪到页顶那一条带里，才算真的换了流（这一下是异步的）。
      await until(async () => (await H.caret()).rect.y < 60);
      await TYPE('甲');
      await H.flush();
      const inHeader = await H.headerFooter();
      const body1 = await H.text();

      // 正文区双击：退回正文，再打字。
      await clickAtPt(100, 300);
      await clickAtPt(100, 300);
      await until(async () => (await H.caret()).rect.y > 60);
      await TYPE('乙');
      await H.flush();
      return {
        body0,
        inHeader,
        body1,
        body2: await H.text(),
        after: await H.headerFooter(),
      };
    });

    check('前置：正文就位', r.body0 === '正文一二三四', r.body0);
    check('★ 进页眉之后打的那个字落在页眉里', r.inHeader.headers[1].text.includes('甲'),
          JSON.stringify(r.inHeader.headers[1]));
    check('★ 在页眉里打字，正文一个字都不动', r.body1 === r.body0, r.body1);
    check('★ 双击正文之后打的那个字落在正文里', r.body2.includes('乙'), r.body2);
    check('★ 回正文之后再打字，页眉不再变', r.after.headers[1].text ===
          r.inHeader.headers[1].text, JSON.stringify(r.after.headers[1]));
  });

  test('没有页眉的文档：双击页顶先建一个空段落，字打得进去', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文');
      await H.flush();
      await D.stopBlink();
      const before = await H.headerFooter();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await until(async () => (await H.caret()).rect.y < 60);
      await TYPE('空');
      await H.flush();
      return { before, after: await H.headerFooter(), body: await H.text() };
    });

    check('前置：这份文档没有页眉', r.before.headers[1].text === '',
          JSON.stringify(r.before.headers[1]));
    check('★ 双击页顶之后字打得进页眉', r.after.headers[1].text.includes('空'),
          JSON.stringify(r.after.headers[1]));
    check('★ 建页眉这一下不动正文', r.body === '正文', r.body);
  });
});

// 区域指示器：非编辑时只在分界上有一条极淡的虚线，页面不压灰；编辑页眉时正文淡化
//   （纸仍是白的），页眉自己保持黑。判据读"最暗像素"：淡化改的是文字，不是背景。
test.describe('区域指示器', () => {
  test('非编辑时页面不压灰，只有分界上的一条淡虚线', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉' });
      await H.flush();
      await D.stopBlink();
      const s = CSSPT();
      const f = await PIX();
      const minTone = (x0: number, y0: number, x1: number, y1: number) => {
        let m = 255;
        for (let y = Math.round(y0 * s); y <= Math.round(y1 * s); ++y) {
          for (let x = Math.round(x0 * s); x <= Math.round(x1 * s); ++x) {
            const i = (y * f.w + x) * 4;
            const t = (f.data[i] + f.data[i + 1] + f.data[i + 2]) / 3;
            if (t < m) m = t;
          }
        }
        return m;
      };
      return {
        headerText: minTone(60, 36, 450, 54),
        bodyText: minTone(60, 60, 520, 86),
        // 分界线上应该有一条淡虚线：介于纸白与文字之间。
        divider: minTone(60, 54, 520, 60),
        blank: minTone(500, 8, 560, 20),
      };
    });

    check('页眉文字仍是黑的', r.headerText < 120, String(r.headerText));
    check('正文文字仍是黑的', r.bodyText < 120, String(r.bodyText));
    check('★ 分界上有一条淡虚线', r.divider > 140 && r.divider < 246, String(r.divider));
    check('★ 页面空白处是纸白，没有灰膜', r.blank > 250, String(r.blank));
  });

  test('编辑页眉：正文淡化、页眉仍黑；退出后正文恢复', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉' });
      await H.flush();
      await D.stopBlink();
      const s = CSSPT();
      const measure = async () => {
        const f = await PIX();
        const minTone = (x0: number, y0: number, x1: number, y1: number) => {
          let m = 255;
          for (let y = Math.round(y0 * s); y <= Math.round(y1 * s); ++y) {
            for (let x = Math.round(x0 * s); x <= Math.round(x1 * s); ++x) {
              const i = (y * f.w + x) * 4;
              const t = (f.data[i] + f.data[i + 1] + f.data[i + 2]) / 3;
              if (t < m) m = t;
            }
          }
          return m;
        };
        return {
          headerText: minTone(60, 36, 450, 54),
          bodyText: minTone(60, 60, 520, 86),
        };
      };
      // 画面要过 Worker 往返才上屏，两帧之内不一定拿得到新像素：等到"真的淡了 / 真的回黑"。
      const measureWhen = async (dim: boolean) => {
        let got = { headerText: 255, bodyText: 255 };
        await until(async () => {
          got = await measure();
          return dim ? got.bodyText > 130 : got.bodyText < 120;
        }, 2000);
        return got;
      };
      const before = { ...(await measureWhen(false)), slot: await H.activeStorySlot() };
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      const editing = { ...(await measureWhen(true)), slot: await H.activeStorySlot() };
      const g = await H.geometry();
      const hPt = g.page.h / CSSPT();
      await clickAtPt(100, hPt * 0.5);
      await clickAtPt(100, hPt * 0.5);
      await H.caret();
      const after = { ...(await measureWhen(false)), slot: await H.activeStorySlot() };
      return { before, editing, after };
    });

    check('前置：正文是黑的', r.before.bodyText < 120, String(r.before.bodyText));
    check('★ 进页眉之后正文淡下去', r.editing.bodyText > 130, String(r.editing.bodyText));
    check('★ 页眉自己仍是黑的', r.editing.headerText < 120, String(r.editing.headerText));
    check('★ 当前流是奇数页页眉（槽位 2）', r.editing.slot === 2, String(r.editing.slot));
    check('★ 双击正文退出、回到正文流', r.after.slot === 0, String(r.after.slot));
    check('★ 退出之后正文恢复黑色', r.after.bodyText < 120, String(r.after.bodyText));
  });
});

// 页眉里的表格：与正文同一套排版、命中与绘制 —— 换一份产物而已。
//   判据分三层：文档里真有那张表、格线上报得到、格子里打得进字且正文不动。
test.describe('页眉里的表格', () => {
  test('插一张 2×2 表：格线画在页眉区，点得进格、打得进字', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉：' });
      await H.flush();
      await D.stopBlink();
      // 进页眉，把表插在"页眉："那一段下面。
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      const slot = await H.activeStorySlot();
      await H.insertTable({ rows: 2, cols: 2, header: true });
      await H.flush();
      // 表的网格：页眉区里任一点都该报得出一张 2×2。
      let grid: any = null;
      for (let y = 40; y < 200 && grid === null; y += 4) {
        const g = await H.tableGrid(120, y);
        if (g && g.ok) grid = g;
      }
      // 第一行第二格：落点、打字。
      const x1 = grid ? grid.x + grid.w * 0.75 : 400;
      const y1 = grid ? grid.rows[0].y + grid.rows[0].h * 0.5 : 65;
      await clickAtPt(x1, y1);
      await H.caret();
      const typed = await H.type('甲');
      await H.flush();
      return {
        slot,
        grid: grid === null ? null : { cols: grid.cols.length - 1, rows: grid.rows.length },
        typed,
        body: await H.text(),
        hf: (await H.headerFooter()).headers[1].text,
        saved: await H.save(),
        hfAfter: await H.headerFooter(),
      };
    });

    check('前置：双击进的是奇数页页眉（槽位 2）', r.slot === 2, String(r.slot));
    check('★ 页眉里那张表是一张 2×2（格线上报得到）',
          r.grid !== null && r.grid.cols === 2 && r.grid.rows === 2, JSON.stringify(r.grid));
    check('★ 格子里打得进字', r.typed === true && r.hf.includes('甲'), r.hf);
    check('★ 在页眉的表格里打字，正文一个字都不动', r.body === '正文一二三四', r.body);
    check('★ 存盘时表挂在片段根下',
          /"k":"HeaderFooter"[^]*?"k":"Table"/.test(r.saved), r.saved.slice(0, 120));
  });

  test('存盘往返：页眉里的表格原样带回来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉：' });
      await H.flush();
      await D.stopBlink();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      await H.insertTable({ rows: 2, cols: 2, header: true });
      await H.flush();
      const saved = await H.save();
      await H.open(saved);
      await H.flush();
      await D.stopBlink();
      // 重开之后光标在正文：表格几何只在"正在编辑的那条流"里问得到（与正文同一套口径），
      //   所以先双击页顶进页眉，再读格线。先点一下正文，让连击从这一下起算。
      await clickAtPt(100, 300);
      await H.caret();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      let grid: any = null;
      for (let y = 40; y < 200 && grid === null; y += 4) {
        const g = await H.tableGrid(120, y);
        if (g && g.ok) grid = g;
      }
      return { grid: grid === null ? null : { cols: grid.cols.length - 1, rows: grid.rows.length },
               slot: await H.activeStorySlot(),
               body: await H.text(), hf: (await H.headerFooter()).headers[1].text };
    });

    check('★ 重新打开之后页眉里的表还在（2×2）',
          r.grid !== null && r.grid.cols === 2 && r.grid.rows === 2, JSON.stringify(r.grid));
    check('重新打开之后正文没被搬进片段', r.body === '正文', r.body);
    check('重开之后仍能进页眉（槽位 2）', r.slot === 2, String(r.slot));
  });
});

// 表单模式借页眉填值：页眉页脚是版面，填表的人不该改它，但那里已有的字段要能填。
//   判据分两层：进不进得去（只认控件之内），进去之后填得进不进（打进去的字落在页眉）。
test.describe('表单模式下的页眉控件', () => {
  test('只有落在页眉的控件里才进得去，进去打得进字，正文一个字不动', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉：' });
      await H.flush();
      await D.stopBlink();
      // 文档模式进页眉，在"页眉："后面挂一个文本控件。控件范围从快照读（页坐标、磅）。
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      await H.setCaret(9999);
      await H.flush();
      await H.insertControl({ type: 'text', label: '甲乙' });
      await H.flush();
      const items = D.controls().items;
      const box = items.length > 0 && items[0].rects.length > 0 ? items[0].rects[0] : null;
      // 退回正文，再切成表单模式。
      await clickAtPt(100, 300);
      await clickAtPt(100, 300);
      await H.caret();
      await H.configure({ mode: 'form' });
      await H.flush();
      const slotForm = await H.activeStorySlot();
      const cy = box ? box.y + box.h / 2 : 44;
      // 页眉里的普通文字（"页眉："那一截）：双击不进。
      await clickAtPt(70, cy);
      await H.caret();
      const slotPlain = await H.activeStorySlot();
      // 控件内容正中：双击进去，光标可停，打得进字。
      const cx = box ? box.x + box.w / 2 : 110;
      await clickAtPt(cx, cy);
      await clickAtPt(cx, cy);
      await H.caret();
      const slotIn = await H.activeStorySlot();
      const caret = await H.caret();
      const typed = await H.type('丙');
      await H.flush();
      const hf = await H.headerFooter();
      const body = await H.text();
      // 双击正文退出：表单模式也退得回来。
      await clickAtPt(100, 300);
      await clickAtPt(100, 300);
      await H.caret();
      const slotOut = await H.activeStorySlot();
      return {
        box,
        slotForm,
        slotPlain,
        slotIn,
        caretVisible: caret.visible,
        typed,
        hf: hf.headers[1].text,
        body,
        slotOut,
      };
    });

    check('前置：页眉里那个控件读得到矩形', r.box !== null, JSON.stringify(r.box));
    check('前置：切到表单模式时在正文（槽位 0）', r.slotForm === 0, String(r.slotForm));
    check('★ 表单模式点在页眉的普通文字上不进那条流', r.slotPlain === 0, String(r.slotPlain));
    check('★ 点在页眉的控件里才进得去（槽位 2）', r.slotIn === 2, String(r.slotIn));
    check('★ 光标停在控件内容里画得出来', r.caretVisible === true, String(r.caretVisible));
    check('★ 表单模式在页眉的控件里打得进字', r.typed === true && r.hf.includes('丙'), r.hf);
    check('★ 页眉里填字，正文一个字都不动', r.body === '正文一二三四', r.body);
    check('★ 双击正文退出页眉（表单模式也退得出来）', r.slotOut === 0, String(r.slotOut));
  });

  test('表单模式不替用户新建页眉：页顶双击不换流，也不留下空段落', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });

    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.flush();
      await D.stopBlink();
      await H.configure({ mode: 'form' });
      await H.flush();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      const slot = await H.activeStorySlot();
      const hf = await H.headerFooter();
      return { slot, text: hf.headers[1].text, distance: hf.headers[1].distancePt, body: await H.text() };
    });

    check('★ 没有页眉时页顶双击不换流', r.slot === 0, String(r.slot));
    check('★ 也没有顺手建出一个空页眉（文本与距顶端都还是空的）',
          r.text === '' && r.distance === 0, JSON.stringify(r));
    check('正文没被搬进片段', r.body === '正文一二三四', r.body);
  });
});

// 页眉里的表格：结构命令、改列宽与跨页命中。三处都走当前流那条产物，不能拿正文的。
test.describe('页眉里的表格：结构命令、改列宽与跨页命中', () => {
  test('页眉表格里插一行：命令成功，表从 2 行变 3 行', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉：' });
      await H.flush();
      await D.stopBlink();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      await H.insertTable({ rows: 2, cols: 2, header: true });
      await H.flush();
      let grid: any = null;
      for (let y = 40; y < 200 && grid === null; y += 4) {
        const g = await H.tableGrid(120, y);
        if (g && g.ok) grid = g;
      }
      if (grid === null) return { slot: await H.activeStorySlot(), ok: false, rows: -1, body: '' };
      // 点第一格，让光标落进页眉那张表。
      await clickAtPt(grid.x + 20, grid.rows[0].y + grid.rows[0].h / 2);
      await H.caret();
      const st = await H.tableState();
      const ok = await H.tableOp('insertRowBelow');
      await H.flush();
      const after = await H.tableGrid(grid.x + 20, grid.rows[0].y + grid.rows[0].h / 2);
      return {
        slot: await H.activeStorySlot(),
        canInsertRow: st.canInsertRow,
        ok,
        rows: after.ok ? after.rows.length : -1,
        body: await H.text(),
      };
    });
    check('前置：光标在页眉流里（槽位 2）', r.slot === 2, String(r.slot));
    check('★ 页眉表格里菜单项不置灰（canInsertRow 为真）', r.canInsertRow === true,
          String(r.canInsertRow));
    check('★ 页眉表格里插行成功', r.ok === true, String(r.ok));
    check('★ 表从 2 行变成 3 行', r.rows === 3, String(r.rows));
    check('正文一个字没动', r.body === '正文一二三四', r.body);
  });

  test('页眉表格改列宽：格线跟着重排，列边界真的移了', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉：' });
      await H.flush();
      await D.stopBlink();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      await H.insertTable({ rows: 2, cols: 2, header: true });
      await H.flush();
      let grid: any = null;
      for (let y = 40; y < 200 && grid === null; y += 4) {
        const g = await H.tableGrid(120, y);
        if (g && g.ok) grid = g;
      }
      if (grid === null) return { slot: await H.activeStorySlot(), ok: false, before: -1, after: -1, w0: 0, w1: 0 };
      const w0 = grid.w;
      const col0 = grid.cols[1] - grid.cols[0];
      const ok = await H.setTableColBoundary(grid, 1, 40);
      await H.flush();
      const again = await H.tableGrid(grid.x + 20, grid.rows[0].y + grid.rows[0].h / 2);
      return {
        slot: await H.activeStorySlot(),
        ok,
        before: col0,
        after: again.ok ? again.cols[1] - again.cols[0] : -1,
        w0,
        w1: again.ok ? again.w : -1,
      };
    });
    check('前置：光标在页眉流里（槽位 2）', r.slot === 2, String(r.slot));
    check('★ 改列宽命令成功', r.ok === true, String(r.ok));
    check('★ 第一列宽了 40 磅（格线跟着重排）', Math.abs((r.after - r.before) - 40) < 2,
          r.before + ' -> ' + r.after);
    check('两列之间只换宽度，表宽不变', Math.abs(r.w1 - r.w0) < 1, r.w0 + ' -> ' + r.w1);
  });

  test('第 2 页页眉里的表格：点空格落在它自己那一格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines: string[] = [];
      for (let i = 0; i < 80; ++i) lines.push('第' + (i + 1) + '行正文');
      await H.setText(lines.join('\n'));
      await H.flush();
      await H.setHeaderFooter({ part: 'header', variant: 'even', text: '偶页页眉：' });
      await H.flush();
      await H.scrollTo({ page: 1 });
      await H.flush();
      await D.stopBlink();
      const px = D.pagePx();
      const z = ZOOM();
      const stepPt = (px.h + px.gap) / z;
      // 第 2 页（下标 1）页顶在帧里的位置：按窗口首页折算，不假设它一定等于 0。
      const frameY = (local: number) => (1 - D.editStats().windowFirstPage!) * stepPt + local;
      await clickAtPt(100, frameY(20));
      await clickAtPt(100, frameY(20));
      await until(async () => (await H.activeStorySlot()) === 3, 1500);
      const slot = await H.activeStorySlot();
      const storyPage = await H.activeStoryPage();
      await H.insertTable({ rows: 2, cols: 2, header: true });
      await H.flush();
      // 表格网格的入参是文档磅：第 2 页页顶 = 一页步距。
      let grid: any = null;
      for (let y = 40; y < 220 && grid === null; y += 4) {
        const g = await H.tableGrid(120, stepPt + y);
        if (g && g.ok) grid = g;
      }
      if (grid === null) return { slot, storyPage, grid: null, typed: false, paras: [] };
      // 点第 0 行第 1 列（右侧那一格）：格框是页内磅，帧坐标另加页顶。
      const cx = grid.x + grid.w * 0.75;
      const cy = grid.rows[0].y + grid.rows[0].h * 0.5;
      await clickAtPt(cx, frameY(cy));
      await H.caret();
      const typed = await H.type('乙');
      await H.flush();
      return {
        slot,
        storyPage,
        grid: { cols: grid.cols.length - 1, rows: grid.rows.length },
        typed,
        paras: (await H.headerFooter()).headers[2].text.split('\n'),
        body: await H.text(),
      };
    });
    check('前置：双击第 2 页页顶进偶数页页眉（槽位 3）', r.slot === 3, String(r.slot));
    check('前置：当前流钉在第 2 页', r.storyPage === 1, String(r.storyPage));
    check('前置：第 2 页页眉里的表读得到 2x2',
          r.grid !== null && r.grid.cols === 2 && r.grid.rows === 2, JSON.stringify(r.grid));
    check('★ 点空格打进去的字落在第二格（不是隔壁第一格）',
          r.paras.length >= 3 && r.paras[2] === '乙', JSON.stringify(r.paras));
    check('第一格仍然是空的', r.paras.length >= 2 && r.paras[1] === '', JSON.stringify(r.paras));
  });
});

// 片段与正文的边界：页脚控件矩形、切模式之后的重投、页眉页脚合起来超高时的夹取。
test.describe('页眉页脚的边界', () => {
  test('页脚里的控件：矩形报在页底那一条带，不是片段局部的几磅', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文一二三四');
      await H.flush();
      await D.stopBlink();
      const g = await H.geometry();
      const hPt = g.page.h / CSSPT();
      // 双击页底进页脚：没有页脚时先建空段落。
      await clickAtPt(100, hPt - 20);
      await clickAtPt(100, hPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 1500);
      const slot = await H.activeStorySlot();
      await H.setCaret(9999);
      await H.flush();
      await H.insertControl({ type: 'text', label: '甲乙' });
      await H.flush();
      await H.type('甲');
      await H.flush();
      const items = D.controls().items;
      const box = items.length > 0 && items[0].rects.length > 0 ? items[0].rects[0] : null;
      return { slot, box, hPt };
    });
    check('前置：双击页底进的是页脚（槽位 5）', r.slot === 5, String(r.slot));
    check('前置：页脚控件读得到矩形', r.box !== null, JSON.stringify(r.box));
    check('★ 矩形 y 落在页底那一条带（不是片段局部的几磅）',
          r.box !== null && r.box.y > r.hPt - 120 && r.box.y < r.hPt,
          JSON.stringify(r.box) + ' hPt=' + r.hPt);
    check('页号是第 1 页', r.box !== null && r.box.page === 0, JSON.stringify(r.box));
  });

  test('切模式之后页眉里的隐藏控件从流里摘除，切回来又回来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('正文');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '甲丙' });
      await H.flush();
      await D.stopBlink();
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      // 光标摆在甲与丙之间（流位置 2），在中间插一个文本控件并填字。
      await H.setCaret(2);
      await H.flush();
      await H.insertControl({ type: 'text', label: '乙' });
      await H.flush();
      await H.type('乙');
      await H.flush();
      await H.setControlProp(0, 0, true);
      await H.flush();
      const snap = async () => ({
        text: (await H.headerFooter()).headers[1].text,
        count: D.controls().count,
      });
      const design = await snap();
      await H.configure({ mode: 'form' });
      await H.flush();
      const form = await snap();
      await H.configure({ mode: 'document' });
      await H.flush();
      const back = await snap();
      return { design, form, back };
    });
    check('前置：设计态页眉里挂着一个控件，文字含甲与丙',
          r.design.count === 1 && r.design.text.includes('甲') && r.design.text.includes('丙'),
          JSON.stringify(r.design));
    check('★ 表单模式下隐藏控件从页眉流里摘除（文本里少了控件那一段）',
          r.form.count === 0 && r.form.text.length < r.design.text.length, JSON.stringify(r.form));
    check('★ 表单模式下控件列表里也没有它', r.form.count === 0, String(r.form.count));
    check('★ 切回文档模式，控件与文字都回来',
          r.back.count === 1 && r.back.text === r.design.text, JSON.stringify(r.back));
  });

  test('页眉页脚合起来超过页高：正文那一条带仍然双击进得去', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const body: string[] = [];
      for (let i = 0; i < 20; ++i) body.push('正文第' + (i + 1) + '行');
      await H.setText(body.join('\n'));
      await H.flush();
      const head: string[] = [];
      const foot: string[] = [];
      for (let i = 0; i < 25; ++i) {
        head.push('眉' + (i + 1));
        foot.push('脚' + (i + 1));
      }
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: head.join('\n') });
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: foot.join('\n'), distancePt: 12 });
      await H.flush();
      await D.stopBlink();
      await H.setCaret(0);
      await H.flush();
      const z = ZOOM();
      const bodyTop = (await H.caret()).rect.y / z;
      const slot0 = await H.activeStorySlot();
      // 双击正文带内（首行稍下）：分页按夹过的范围排，命中与指示器也要按同一份。
      await clickAtPt(100, bodyTop + 5);
      await clickAtPt(100, bodyTop + 5);
      await H.caret();
      return { bodyTop, slot0, slotAfter: await H.activeStorySlot() };
    });
    check('前置：光标在正文里', r.slot0 === 0, String(r.slot0));
    check('前置：正文首行被压到页眉底下（两段加起来超过页高）',
          r.bodyTop > 200 && r.bodyTop < 800, String(r.bodyTop));
    check('★ 双击正文带仍进正文（命中与分页同一份夹取范围）', r.slotAfter === 0, String(r.slotAfter));
  });

  test('同一条流换页：第 3 页页眉双击把落点换到第 3 页', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const lines: string[] = [];
      for (let i = 0; i < 130; ++i) lines.push('第' + (i + 1) + '行正文');
      await H.setText(lines.join('\n'));
      await H.flush();
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '奇数页页眉' });
      await H.flush();
      await D.stopBlink();
      // 第 1 页页眉（页 0）：双击页顶。
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await until(async () => (await H.activeStorySlot()) === 2, 1500);
      const page0 = await H.activeStoryPage();
      // 滚到第 3 页（页 2）：奇数页页眉是同一条流，落点要换到这一页。
      await H.scrollTo({ page: 2 });
      await H.flush();
      await D.stopBlink();
      // 连击计数按时间与位置判：同一坐标的两组双击之间隔开一个连击窗口。
      await new Promise((resolve) => setTimeout(resolve, 600));
      const px = D.pagePx();
      const z = ZOOM();
      const stepPt = (px.h + px.gap) / z;
      const frameY = (local: number) => (2 - D.editStats().windowFirstPage!) * stepPt + local;
      await clickAtPt(100, frameY(20));
      await clickAtPt(100, frameY(20));
      await H.flush();
      await H.caret();
      return { page0, slot: await H.activeStorySlot(), page: await H.activeStoryPage() };
    });
    check('前置：进的是奇数页页眉（槽位 2）', r.slot === 2, String(r.slot));
    check('前置：第一次落在第 1 页', r.page0 === 0, String(r.page0));
    check('★ 在第 3 页双击同一条页眉流，落点换到第 3 页', r.page === 2, String(r.page));
  });

  test('上边距小于默认页眉距：双击页顶新建空页眉也把正文推下去', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 上边距 20 磅，默认页眉距 35.4 磅：空页眉的第一行就压过上边距。
      await H.configure({
        page: { paper: 'A4', landscape: false, margins: { top: 20, right: 56.7, bottom: 56.7, left: 56.7 } },
      });
      await H.setText('正文一二三四');
      await H.flush();
      await D.stopBlink();
      await H.setCaret(0);
      await H.flush();
      const z = ZOOM();
      const before = (await H.caret()).rect.y / z;
      await clickAtPt(100, 10);
      await clickAtPt(100, 10);
      await until(async () => (await H.activeStorySlot()) === 2, 1500);
      // 退出页眉回正文，再读正文首行。
      await clickAtPt(100, 400);
      await clickAtPt(100, 400);
      await until(async () => (await H.activeStorySlot()) === 0, 1500);
      await H.setCaret(0);
      await H.flush();
      const after = (await H.caret()).rect.y / z;
      const hf = await H.headerFooter();
      return { before, after, dist: hf.headers[1].distancePt };
    });
    check('前置：正文起于上边距 20 磅', Math.abs(r.before - 20) < 1.5, String(r.before));
    check('前置：双击之后页眉建出来了（默认距 35.4）', r.dist > 30, String(r.dist));
    check('★ 空页眉那一行压过上边距，正文首行被推到页眉底下',
          r.after > 45 && r.after < 70, String(r.after));
  });

  test('页脚里的换行符标记：落点取整到设备像素，横笔不摊成两行浅灰', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 页脚距取 24.3 磅：片段的纵向偏移落在半像素上，标记的 1 像素横笔会被摊开。
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: 'asdf', distancePt: 24.3 });
      await H.flush();
      await D.stopBlink();
      const F = await PIX();
      const px = D.pagePx();
      const counts: number[] = [];
      for (let y = px.h - 160; y < px.h - 8; ++y) {
        let n = 0;
        for (let x = 48; x < 280 && x < F.w; ++x) {
          const o = (y * F.w + x) * 4;
          const cr = F.data[o];
          const cg = F.data[o + 1];
          const cb = F.data[o + 2];
          // 编辑标记色 (140,150,162)；偏蓝的灰与正文中性灰、裁剪标记色都能分开。
          if (Math.abs(cr - 140) <= 8 && Math.abs(cg - 150) <= 8 && Math.abs(cb - 162) <= 8) ++n;
        }
        counts.push(n);
      }
      let runs = 0;
      let max = 0;
      for (let i = 0; i < counts.length; ++i) {
        max = Math.max(max, counts[i]);
        if (counts[i] >= 6 && (i === 0 || counts[i - 1] < 6)) ++runs;
      }
      return { max, runs, tail: counts.slice(-50) };
    });
    check('前置：页脚里画出返回标记的整色横笔', r.max >= 7, JSON.stringify(r.tail));
    check('★ 横笔只落在一行像素上（半像素偏移会摊成两行浅灰）', r.runs === 1, JSON.stringify(r.tail));
  });
});
