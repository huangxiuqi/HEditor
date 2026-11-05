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
      const before = { ...(await measure()), slot: await H.activeStorySlot() };
      await clickAtPt(100, 20);
      await clickAtPt(100, 20);
      await H.caret();
      const editing = { ...(await measure()), slot: await H.activeStorySlot() };
      const g = await H.geometry();
      const hPt = g.page.h / CSSPT();
      await clickAtPt(100, hPt * 0.5);
      await clickAtPt(100, hPt * 0.5);
      await H.caret();
      const after = { ...(await measure()), slot: await H.activeStorySlot() };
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
