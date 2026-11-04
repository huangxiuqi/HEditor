// 表格判据：跨页切片之后，续排片段必须仍然是"点得到、选得中、画得对"的一片；
// 列宽行高由格线拖动改，改完表宽与相邻列的和都不变。
//
// 为什么单独一份：切片是排版层唯一一处"同一条行盒换到另一页"的地方，行盒、字形与
//   格框三者的页号必须一起走。它错了的时候命令全部返回成功、增量与全量自审也全绿
//   （两边共用同一份错），只有"点一下、看一眼像素"能发现。
//
// 两把尺子要分清：caret().rect 是设备像素，selection().rects 是磅（现状如此，
//   见 types.ts 里这两个类型下面各写各的）。凡是要送进 diag.hit 的坐标都先折成磅。
import { check } from '../support/check';
import type { HitResult } from '../page/prelude';
import { test } from '../support/probe';


// 造一张会跨页的表：3x3，第一格塞一段很长的文字，其余格空着。
//
// 为什么用"一段长文字"而不是"多按几次回车"：要跨页，这一行必须比一整页还高。
//   多段要几十次往返，而一段长文字一次输入就够 —— 折行把它撑到一页以上，
//   于是它同时是"格内折行"与"行跨页切片"两个场景。
// 段号是稳定的：0 是正文，1..9 是九个格（行优先）。
const LONG = '一二三四五六七八九十'.repeat(220);
const BUILD = `
  await e.setText('首段');
  await e.setCaret(3);
  await e.flush();
  await e.insertTable({ rows: 3, cols: 3 });
  await e.flush();
  await e.type(LONG_TEXT);
  await e.flush();
`;

test.describe('表格：跨页切片', () => {
  test('第二页上点空格子，光标留在那一格', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async (LONG_TEXT) => {      await buildCrossPageTable(LONG_TEXT);
      // 固定版式：这张 3x3 里第一格塞了长文，格 2..9 的起点依次是下面这些数
      //   （格 2 就是 2210，与下面"整格选中空格子"那条用的是同一格）。
      const zp = await D.pagePx();
      const Z = ZOOM();
      const stepPt = (zp.h + zp.gap) / Z;
      const at = async (flow: number) => {
        await H.setCaret(flow);
        await H.flush();
        const c = await H.caret();
        // caret().rect 是设备像素，换成磅再送进 diag.hit。
        return { page: c.page, x: c.rect.x / Z, y: c.rect.y / Z };
      };
      const c1 = await at(2210);
      const c2 = await at(2213);
      const row1 = await at(2218);
      // 行 0 的续排片段横跨后面几页：点第 2 页那一片的中段。
      const page = 1;
      const localY = (zp.h / Z * 0.06 + row1.y) * 0.5;
      const yDoc = page * stepPt + localY;
      const hits = [];
      for (const c of [c1, c2]) {
        // 命中给的是流位置：落在哪一格，就看它落在哪两个格起点之间。
        const q = await D.hit(c.x + 40, yDoc);
        hits.push(q && q.position ? q.position.flow : -1);
      }
      // 端到端：真的点一下，光标要跟着走。
      await D.clickAt({ x: (c1.x + 40) * Z, y: yDoc * Z });
      await H.flush();
      const after = await H.caret();
      return { c1, c2, row1, page, localY, yDoc, hits,
               after: { flow: after.flow, page: after.page },
               pages: (await H.geometry()).pages };}, LONG);

    check('前提：表格确实跨页了', r.pages >= 2, `${r.pages} 页`);
    check('前提：第二页那一片在行 1 的上面（点的确实是续排片段）', r.localY < r.row1.y,
          `局部 y=${r.localY}，行 1 顶=${r.row1.y}`);
    check('命中：点续排片段第 2 列的空白区落在这一格',
          r.hits[0] >= 2210 && r.hits[0] < 2213, JSON.stringify(r.hits[0]));
    check('命中：点续排片段第 3 列的空白区落在这一格',
          r.hits[1] >= 2213 && r.hits[1] < 2218, JSON.stringify(r.hits[1]));
    check('端到端：点下去光标真的进了那一格（不是旁边有字的格）',
          r.after.flow >= 2210 && r.after.flow < 2213, JSON.stringify(r.after));
  });

  test('整格选中空格子：反白铺满这条行跨过的每一页', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async (LONG_TEXT) => {      await buildCrossPageTable(LONG_TEXT);
      await D.selectCell(2210);
      await H.flush();
      const sel = SEL();
      return { rects: sel.rects, pages: sel.rects.map((x) => x.page),
               empty: sel.empty, text: await H.paragraph(2) };}, LONG);
    // 空格子的选区在流里是一对相等的端点（selection().empty 因此是 true），
    //   但整格反白照样要画满 —— 这一条判的就是"别拿 empty 当'没有选区'"。
    check('前提：选的是那个空格子（它没有内容）', r.text === '', JSON.stringify(r.text));
    check('反白铺到 3 页以上（这条行确实跨了多页）', r.rects.length >= 3,
          `${r.rects.length} 条`);
    check('页号逐页递增、从第 1 页起',
          r.pages.every((v: number, i: number) => v === i), JSON.stringify(r.pages));
    check('每一条都不是零面积', r.rects.every((x: any) => x.w > 10 && x.h > 5),
          JSON.stringify(r.rects.map((x: any) => [x.w, x.h])));
    check('同一条行的各片宽度相同（列宽不随页变）',
          new Set(r.rects.map((x: any) => Math.round(x.w))).size === 1,
          JSON.stringify(r.rects.map((x: any) => x.w)));
  });

  // 插入点钉在焦点格的末尾，不是矩形右下角：整格拖选之后敲的字进哪一格由它决定。
  //   从右下拖到左上时焦点在左上格，取矩形右下角会让后续输入落到对角那一格。
  test('整格拖选：插入点钉在焦点那一格的末尾', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      // 「甲」后面这张 2x2：四个空格子的起点是 6、9、14、17；
      //   每打一个字后面的格起点就后移一格，所以落笔走 6、10、16、20。
      const put = async (flow: number, txt: string) => {
        await H.setCaret(flow);
        await H.flush();
        await H.type(txt);
        await H.flush();
      };
      await put(6, 'A'); await put(10, 'B'); await put(16, 'C'); await put(20, 'D');
      // 四格各一个字之后，格起点是 6、10、16、20，格内那个字后面的一格是 7、11、17、21。
      const at = async (flow: number) => {
        await H.setCaret(flow);
        await H.flush();
        const q = CARET();
        return { x: q.x, y: q.y, h: q.h };
      };
      const fr = FRAME().getBoundingClientRect();
      return { a: await at(7), d: await at(21), left: fr.left, top: fr.top };});

    // 反向拖：从右下格（D）起手，落在左上格（A）。焦点是后松手的那一端。
    await p.page.mouse.move(geo.left + geo.d.x + 3, geo.top + geo.d.y + geo.d.h / 2);
    await p.page.mouse.down();
    await p.page.mouse.move(geo.left + geo.a.x + 6, geo.top + geo.a.y + geo.a.h / 2,
                            { steps: 10 });
    await p.page.mouse.up();
    const r = await p.run(async () => {
      await H.flush();
      const st = await H.tableState();
      const sel = await H.selection();
      const c = CARET();
      return { cells: st.selCells, caret: c, range: sel.cells,
               selRow: st.cellRow, selCol: st.cellCol,
               selRows: st.selRows, selCols: st.selCols };});
    check('前提：拖选盖住了四格', r.cells === 4, String(r.cells));
    check('\u2605 插入点在焦点格（左上那一格）的末尾，不在矩形右下角',
          r.caret.flow === 7,
          JSON.stringify(r.caret));
    // 矩形是选区的原值，读它而不是从端点或几何反算：行号列号不是几何量。
    check('前提：公开面的选区给出了整格矩形', !!r.range, JSON.stringify(r.range));
    check('\u2605 整格矩形是 2x2，行列都含两端',
          !!r.range && r.range.rows[0] === 0 && r.range.rows[1] === 1 &&
          r.range.cols[0] === 0 && r.range.cols[1] === 1,
          JSON.stringify(r.range));
    check('行列跨度与 tableState 的整格范围一致',
          !!r.range && r.range.rows[1] - r.range.rows[0] + 1 === r.selRows &&
          r.range.cols[1] - r.range.cols[0] + 1 === r.selCols,
          JSON.stringify({ range: r.range, selRows: r.selRows, selCols: r.selCols }));
    // 焦点格是松手那一端（左上），与光标所在格是同一格 —— 两条读数各自算，互为交叉验证。
    check('\u2605 焦点格是松手的左上格，与光标所在格一致',
          !!r.range && r.range.focus[0] === r.selRow && r.range.focus[1] === r.selCol,
          JSON.stringify({ focus: r.range?.focus, row: r.selRow, col: r.selCol }));

    const text = await p.run(async () => {
      await H.select(1, 2);
      await H.flush();
      const sel = await H.selection();
      return { range: sel.cells, empty: sel.empty };});
    check('反向：文字选区没有整格矩形（有字被选中，但不是整格）',
          text.range === null && text.empty === false,
          JSON.stringify({ range: text.range, empty: text.empty }));
  });

  test('格内换行：折行之后的字必须画出来', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('首段');
      await e.setCaret(3);
      await e.flush();
      await e.insertTable({ rows: 2, cols: 2 });
      await e.flush();
      await e.type('一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十' +
                   '一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十' +
                   '一二三四五六七八九十一二三四五六七八九十一二三四五六七八九十');
      await e.flush();
      const text = await e.paragraph(1);
      const cp = Array.from(text).length;
      // 这一格起于 7，九十个字排完停在 97（格内那枚标记之前）。
      const at = async (flow: number) => {
        await H.setCaret(flow);
        await e.flush();
        const c = await e.caret();
        return { page: c.page, x: c.rect.x, y: c.rect.y };
      };
      const head = await at(7);
      const tail = await at(97);
      await D.stopBlink();
      await at(7);
      const FF = await PIX();
      const frame = FF.data;
      const w = FF.w;
      // 帧与 caret 都是设备像素：直接取第二行的带，数一块矩形里的墨。
      const ink = (yTop: number, h: number) => {
        let n = 0;
        for (let y = Math.round(yTop); y < Math.round(yTop) + h; y++) {
          for (let x = Math.round(head.x) + 2; x < Math.round(head.x) + 180; x++) {
            const at4 = (y * w + x) * 4;
            if (at4 + 3 < frame.length && frame[at4] < 160) n++;
          }
        }
        return n;
      };
      const inkFirst = ink(head.y, 20);
      const inkSecond = ink(tail.y, 20);
      const pages = (await e.geometry()).pages;
      const audits = [];
      for (let pg = 0; pg < pages; pg++) audits.push((await D.auditPage(pg))?.diff);
      return { head, tail, inkFirst, inkSecond, pages, audits, cp };});

    check('前提：这一段折成了两行（两个偏移的光标 y 不同）', r.tail.y > r.head.y,
          JSON.stringify([r.head.y, r.tail.y]));
    check('前提：第一行有墨（采样位置对）', r.inkFirst > 40, `${r.inkFirst} 个深色像素`);
    check('★ 第二行也有墨（折行之后的字画出来了）', r.inkSecond > 40,
          `${r.inkSecond} 个深色像素`);
    check('每一页的位图都与从零光栅相同', r.audits.every((d) => d === 0),
          JSON.stringify(r.audits));
    check('文本一字不差（折行不改内容）', r.cp === 90, `${r.cp} 个码点`);
  });

  test('连页模式：多行的表逐行下推，不塌回带顶', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.configure({ pageMode: 'continuous' });
      await e.setText('首段');
      await e.setCaret(3);
      await e.flush();
      await e.insertTable({ rows: 3, cols: 2 });
      await e.flush();
      for (let i = 0; i < 20; i++) {
        await e.type('连页表格第' + i + '行');
        await e.splitParagraph();
      }
      await e.flush();
      const n = (await e.paragraphs()).length;
      // 三行第一格的起点（这张 3x2 打满 20 行之后的固定版式）：7、188、196。
      const ys = [];
      for (const flow of [7, 188, 196]) {
        await e.setCaret(flow);
        await e.flush();
        const c = await e.caret();
        ys.push({ flow, page: c.page, y: c.rect.y });
      }
      const layoutDiff = (await D.auditLayout()).diff;
      const pages = (await e.geometry()).pages;
      await e.configure({ pageMode: 'paged' });
      return { ys, layoutDiff, pages, n };});
    check('三行的首行位置严格递增（表没有塌回带顶）',
          r.ys[0].y < r.ys[1].y && r.ys[1].y < r.ys[2].y, JSON.stringify(r.ys));
    check('行 1、行 2 落在第一条带里（页号 0）',
          r.ys[1].page === 0 && r.ys[2].page === 0, JSON.stringify(r.ys));
    check('连页：增量排版 == 全量', r.layoutDiff === 0, String(r.layoutDiff));
  });

  test('空格的段落标记：每一页上每一格都要画出来', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async (LONG_TEXT) => {      await buildCrossPageTable(LONG_TEXT);
      // 每个空格的插入点就是那一格空行的行首 —— 空行没有字，段落标记是这一格在版面上
      //   唯一画得出来的东西，所以"这个位置有没有墨"就是"标记画了没有"。
      //   这张 3x3 的格 2..6 起点依次是 2210、2213、2218、2221、2224。
      const spots = [];
      for (const flow of [2210, 2213, 2218, 2221, 2224]) {
        await H.setCaret(flow);
        await H.flush();
        const c = await H.caret();
        spots.push({ flow, page: c.page, x: c.rect.x, y: c.rect.y });
      }
      // 光标挪走再数墨：帧里那一条竖线会盖住采样区。
      await D.stopBlink();
      await H.setCaret(1);
      await H.flush();
      const FF = await PIX();
      const frame = FF.data;
      const w = FF.w;
      const zp = await D.pagePx();
      const step = zp.h + zp.gap;
      const ink = (s: { x: number; y: number; page: number }) => {
        const x0 = s.x + 1;
        const y0 = s.page * step + s.y + 2;
        let n = 0;
        for (let y = Math.round(y0); y < Math.round(y0 + 20); y++) {
          for (let x = Math.round(x0); x < Math.round(x0 + 14); x++) {
            const at4 = (y * w + x) * 4;
            if (at4 + 3 < frame.length && frame[at4] < 160) n++;
          }
        }
        return n;
      };
      return {
        spots: spots.map((s) => ({ ...s, ink: ink(s) })),
        pages: (await H.geometry()).pages,
        // 每一页的位图都要与从零光栅相同（标记漏画时这一步也会红）。
        audits: await (async () => {
          const out = [];
          const n = (await H.geometry()).pages;
          for (let pg = 0; pg < n; pg++) out.push((await D.auditPage(pg))?.diff);
          return out;
        })(),
      };}, LONG);
    // 第 2、3 段在第 1 页，第 4~6 段在续排之后的第 2 页 —— 两边都要有墨。
    check('前提：表格确实跨页了', r.pages >= 2, `${r.pages} 页`);
    check('前提：两类格子落在不同页上（前面两格在这页、后面三格在下一页）',
          r.spots[0].page === 0 && r.spots[1].page === 0 && r.spots[4].page >= 1,
          JSON.stringify(r.spots.map((s: any) => [s.para, s.page])));
    check('★ 第 1 页上那两个空格的标记画出来了',
          r.spots.slice(0, 2).every((s: any) => s.ink > 0),
          JSON.stringify(r.spots.map((s: any) => [s.para, s.ink])));
    check('★ 第 2 页上那三个空格的标记也画出来了',
          r.spots.slice(2).every((s: any) => s.ink > 0),
          JSON.stringify(r.spots.map((s: any) => [s.para, s.ink])));
    check('每一页的位图都与从零光栅相同', r.audits.every((d) => d === 0),
          JSON.stringify(r.audits));
  });

  test('切片之后每一页的位图都自洽，帧指纹稳定', async ({ open }) => {
    test.setTimeout(300_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async (LONG_TEXT) => {      await buildCrossPageTable(LONG_TEXT);
      const pages = (await H.geometry()).pages;
      const digests = [];
      for (let pg = 0; pg < pages; pg++) digests.push(await D.auditPage(pg));
      await D.stopBlink();
      await H.setCaret(1);
      await H.flush();
      const before = await PIXH();
      await H.configure({ pageMode: 'paged', zoom: 1 });
      await H.flush();
      const after = await PIXH();
      const text = await H.text();
      return { pages, digests, before, after, textLen: Array.from(text).length,
               layoutDiff: (await D.auditLayout()).diff,
               tableDiff: (await D.auditTables()).diff };}, LONG);
    check('跨页的表至少两页', r.pages >= 2, String(r.pages));
    check('每一页的位图都与从零光栅相同', r.digests.every((d: any) => d.diff === 0),
          JSON.stringify(r.digests));
    check('重配一次（同档）帧指纹不变', r.before === r.after, `${r.before} vs ${r.after}`);
    check('增量排版 == 全量', r.layoutDiff === 0, String(r.layoutDiff));
    // 排版一致不等于结构自洽：两边吃的是同一份格→块区间，区间本身错了，
    //   两边都排不出那一格的行盒，逐字段比对照样全绿（见 engine.h auditTablesJson）。
    check('格声明的块区间自洽（五条不变量）', r.tableDiff === 0, String(r.tableDiff));
    check('文本没被切片改掉', r.textLen > 2000, String(r.textLen));
  });

  // 控件是格子里的行内对象：连点两下选值、第三下落到控件上时，那一下表达的仍然是
  //   "再点一次这个选项"。连击计数不能穿透过去变成"我要这一格"。
  test('格内控件连点三次：只切换取值，不整格选中', async ({ open }) => {
    test.setTimeout(120_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      const e = window.__demo;
      await e.setText('首段');
      await e.setCaret(await SC.at.p(0).end());
      await e.flush();
      await e.insertTable({ rows: 1, cols: 2 });
      await e.flush();
      await e.setCaret(7);
      await e.flush();
      await H.insertControl({ type: 'radioButton', key: 'r1', label: '甲' });
      await e.flush();
      await D.stopBlink();
      const cv = FRAME();
      const rect = cv.getBoundingClientRect();
      const q = D.controls().items[0].rects[0];
      return { left: rect.left, top: rect.top, sx: rect.width / cv.width,
               sy: rect.height / cv.height, zoom: ZOOM(),
               qx: q.x, qy: q.y, qw: q.w, qh: q.h,
               flag: !!(await H.form())[0].value.flag,
               cells: (await H.tableState()).selCells };});
    check('前置：控件在格里且有矩形', geo.qw > 0 && geo.cells === 0, JSON.stringify(geo));

    const at = {
      x: geo.left + (geo.qx + geo.qw / 2) * geo.zoom * geo.sx,
      y: geo.top + (geo.qy + geo.qh / 2) * geo.zoom * geo.sy,
    };
    for (let i = 0; i < 3; i++) {
      await p.page.mouse.click(at.x, at.y);
      await p.page.waitForTimeout(60);
    }
    await p.page.waitForTimeout(200);

    const after = await p.run(async () => {
      const e = window.__demo;
      const ts = await H.tableState();
      return { flag: !!(await H.form())[0].value.flag, cells: ts.selCells,
               sel: (await H.selection()).empty, text: await e.text() };});
    check('★ 连点三次没有把整格选中（第三下落在控件上）', after.cells === 0,
          JSON.stringify(after));
    check('★ 三次切换一次不落（单选从关到开、关、再开）', after.flag === true,
          JSON.stringify(after));
  });

  // 格内插图之后敲字：字必须真的画在那一格里。三份自审可能同错（TRAPS 210），所以这一条
  //   直接数像素：图片下沿之下那块区域里必须数得出墨。
  test('格内插图后敲字：字画在格子里，同一行另一格也画得对', async ({ open }) => {
    test.setTimeout(120_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('首段');
      await e.setCaret(await SC.at.p(0).end());
      await e.flush();
      await e.insertTable({ rows: 1, cols: 2 });
      await e.flush();
      await e.setCaret(7);
      await e.flush();
      const data = new Uint8Array(32 * 16 * 4).fill(180);
      await H.registerImage({ id: 'pic', width: 32, height: 16, data });
      await H.insertImage({ resourceId: 'pic', pxWidth: 32, pxHeight: 16 });
      await e.flush();
      // 光标此刻在图片之后：接着敲的字落在同一段、图片右边。
      await e.type('戊己庚辛壬癸子丑寅卯');
      await e.flush();
      await e.setCaret(21);
      await e.type('右格的字');
      await e.flush();
      await D.stopBlink();

      const box = (await H.images())[0];
      const q = box.rects[0];
      const Z = ZOOM();
      // 页画布是逐页一张（帧只是它们的读视图），像素要从页画布上取。
      const pageCanvas = Q('.heditor-pages canvas[data-page="0"]') as HTMLCanvasElement;
      // 一块区域里"墨"的像素数：深色像素才算，白纸与浅底纹不算。
      const inkIn = (xPt: number, yPt: number, wPt: number, hPt: number) => {
        const c = document.createElement('canvas');
        c.width = Math.max(1, Math.round(wPt * Z));
        c.height = Math.max(1, Math.round(hPt * Z));
        const g2 = c.getContext('2d')!;
        g2.drawImage(pageCanvas, Math.round(xPt * Z), Math.round(yPt * Z), c.width, c.height,
                     0, 0, c.width, c.height);
        const d = g2.getImageData(0, 0, c.width, c.height).data;
        let n = 0;
        for (let k = 0; k < d.length; k += 4) if (d[k] < 160) ++n;
        return n;
      };
      const below = inkIn(q.x, q.y + q.h, q.w + 60, 40);
      const other = inkIn(q.x + q.w + 80, q.y, 60, 30);
      return { text: await e.paragraph(1), otherText: await e.paragraph(2), below, other,
               pages: (await e.geometry()).pages, layoutDiff: (await D.auditLayout()).diff };});
    check('前提：格内那一段有图也有字', r.text.includes('戊己庚辛') && r.layoutDiff === 0,
          JSON.stringify({ text: r.text, diff: r.layoutDiff }));
    check('★ 图片下沿之下数得出墨（字真的画出来了）', r.below > 20, String(r.below));
    check('★ 同一行另一格的字也在（没被这一格挤掉）', r.other > 10,
          JSON.stringify({ other: r.other, text: r.otherText }));
  });

  // 3x3 表格：第一格插图并缩小到比格宽窄，第二格连续输入 —— 折到第二行之后后面的字
  //   必须仍画得出来。与上一条的区别是"图在一格、字敲在另一格"：同一表格行里两格
  //   互相牵连，行高由较高的那格结算，于是两格的行盒会纵向重叠。
  test('3x3 表格：左格缩放过的图、右格连续输入折行', async ({ open }) => {
    test.setTimeout(180_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('首段');
      await e.setCaret(3);
      await e.flush();
      await H.insertTable({ rows: 3, cols: 3 });
      await e.flush();
      const ts0 = await H.tableState();
      // 第一格（表格第一行第一列的那一段）
      await e.setCaret(7);
      await e.flush();
      const data = new Uint8Array(32 * 16 * 4).fill(180);
      await H.registerImage({ id: 'pic', width: 32, height: 16, data });
      await H.insertImage({ resourceId: 'pic', pxWidth: 32, pxHeight: 16 });
      await e.flush();
      // 拖把手缩小：宿主松手发的就是这一次 resizeImage。
      await H.selectImage(0);
      await e.resizeImage(0, 60, 30);
      await e.flush();
      const box = (await H.images())[0];
      // 第二格（表格第一行第二列）：段号 = 第一格之后的那一段。
      await e.setCaret(11);
      await e.flush();
      const keys = 'asdfa asdf a a asdf asdf asdf asf asf as asdf asdf';
      const first = [];
      for (const ch of keys) {
        const ok = await H.type(ch);
        const st = D.editStats() || {};
        first.push({ ok: !!ok, full: !!st.layoutWasFull, relaid: st.relaidParagraphs,
                     glyphs: st.glyphCount, lines: st.totalLines });
      }
      await e.flush();
      await D.stopBlink();
      const pz = D.pagePx();
      const Z = ZOOM();
      const pageCanvas = Q('.heditor-pages canvas[data-page="0"]') as HTMLCanvasElement;
      const inkIn = (xPt: number, yPt: number, wPt: number, hPt: number) => {
        const c = document.createElement('canvas');
        c.width = Math.max(1, Math.round(wPt * Z));
        c.height = Math.max(1, Math.round(hPt * Z));
        const g2 = c.getContext('2d')!;
        g2.drawImage(pageCanvas, Math.round(xPt * Z), Math.round(yPt * Z), c.width, c.height,
                     0, 0, c.width, c.height);
        const d = g2.getImageData(0, 0, c.width, c.height).data;
        let n = 0;
        for (let k = 0; k < d.length; k += 4) if (d[k] < 160) ++n;
        return n;
      };
      const q = box.rects[0];
      const cw = ts0.widthPt > 0 ? ts0.widthPt / ts0.cols : 0;
      const cell2x = q.x + cw;
      const cell2 = inkIn(cell2x, q.y, Math.max(20, cw - 4), 90);
      const cell2row2 = inkIn(cell2x, q.y + 22, Math.max(20, cw - 4), 30);
      const ts = await H.tableState();
      const lay = await D.auditLayout();
      const page = await D.auditPage(0);
      // 第 0 页拿不到对照组说明诊断面自己坏了 —— 不是"一致"，不折算成 0。
      if (!page) throw new Error('auditPage(0) 返回 null：诊断面拿不到对照组');
      return { tableWidth: ts0.widthPt, cols: ts0.cols, row: ts.row, cell2, cell2row2,
               img: { x: q.x, y: q.y, w: q.w, h: q.h },
               text1: await e.paragraph(1), text2: await e.paragraph(2),
               layoutDiff: lay.diff, firstLine: lay.first, pageDiff: page.diff,
               pageBox: page.box, pagePx: [page.w, page.h], zoom: Z,
               dirty: D.pagesWrittenThisFrame(), steps: first.length,
               fulls: first.filter((s) => s.full).length,
               lastSteps: first.slice(-4) };});
    check('前置：3x3、图缩到比格宽窄、第二格有字',
          r.cols === 3 && r.img.w < 100 && r.text2.length > 20, JSON.stringify(r.lastSteps));
    check('★ 增量排版与全量一致', r.layoutDiff === 0,
          JSON.stringify({ diff: r.layoutDiff, first: r.firstLine, text2: r.text2 }));
    check('★ 页位图与重光栅一致', r.pageDiff === 0,
          JSON.stringify({ pageDiff: r.pageDiff, box: r.pageBox, dirty: r.dirty }));
    check('★ 第二格整个格子里数得出墨', r.cell2 > 40, String(r.cell2));
    check('★ 第二行位置上也有墨（字画在第二行）', r.cell2row2 > 8,
          JSON.stringify({ row2: r.cell2row2, cell: r.cell2, img: r.img, tw: r.tableWidth }));
    check('★ 每次击键都是增量重排', r.fulls === 0, String(r.fulls));
  });
});

test.describe('表格拖拽', () => {
  test('表格：栅格查得出来，拖列宽只换两列之间的地方', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const pre = await p.run(async () => {
      await H.setText('表前');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      // 光标进第一格：格几何从 tableGrid 拿。
      await H.setCaret(7);
      await H.flush();
      const box = await H.images();
      const q = CARET();
      const Z = ZOOM();
      const grid = await H.tableGrid(q.x / Z + 4, q.y / Z + 4);
      return { grid, w0: grid.cols[1] - grid.cols[0], table: grid.table, before: await H.text() };});
    check('前置：栅格查得出来（两列三条边界）',
          pre.grid.ok === true && pre.grid.cols.length === 3, JSON.stringify(pre.grid));

    const res = await p.run(async (g) => {      const w = g.w;
      const first = g.cols[1] - g.cols[0];
      await H.setTableColBoundary(g, 1, w * 0.25 - first);
      await H.flush();
      const again = await H.tableGrid(g.cols[0] + g.x + 2, g.rows[0].y + 2);
      const end = await H.tableGrid(g.x + g.w - 2, g.rows[0].y + 2);
      return { again, end, w };}, pre.grid);
    const c = res.again.cols;
    check('★ 拖完之后第一条内部边界挪到 1/4 处',
          Math.abs(c[1] - c[0] - Number(res.w) * 0.25) < 1.0,
          JSON.stringify(c));
    check('★ 表宽没变（相邻两列和不变）',
          Math.abs(c[2] - c[0] - Number(res.w)) < 1.0,
          `表宽 ${res.w} → ${c[2] - c[0]}`);

    // 反向：拖过头时第一列停在下限、右边那列吃掉剩下的宽度（不是缩成 0 或负数）。
    const floor = await p.run(async (g) => {      await H.setTableColBoundary(g, 1, -g.w);
      await H.flush();
      const again = await H.tableGrid(g.x + 4, g.rows[0].y + 4);
      return { cols: again.cols, w: again.w };}, pre.grid);
    check('★ 拖过头：第一列停在下限 12 磅',
          Math.abs(floor.cols[1] - floor.cols[0] - 12) < 0.5, JSON.stringify(floor.cols));
    check('★ 拖过头：右边那列吃掉剩下的宽度、表宽不变',
          Math.abs(floor.w - pre.grid.w) < 1.0, `表宽 ${pre.grid.w} → ${floor.w}`);

    // 行高：同一条边界命令，落成"不小于"。
    const row = await p.run(async (g) => {      await H.setTableRowBoundary(g, 0, 60);
      await H.flush();
      const again = await H.tableGrid(g.x + 4, g.rows[0].y + 4);
      return again.rows[0].h;}, pre.grid);
    check('★ 行高拖高 60 磅之后，这一页量出来也不小于 60',
          Number(row) >= 59.0, String(row));
  });

  test('拖表格的右边框与底边框：加宽最后一列、加高最后一行', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1200, height: 900 } });
    const geo = await p.run(async () => {
      await H.setText('表前');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(7);
      await H.flush();
      const q = CARET();
      const Z = ZOOM();
      const g = await H.tableGrid(q.x / Z + 4, q.y / Z + 4);
      const fr = FRAME().getBoundingClientRect();
      await D.stopBlink();
      return { g, left: fr.left, top: fr.top, z: Z };});
    const g = geo.g;
    check('前置：两列三条边界', g.cols.length === 3, JSON.stringify(g.cols));

    // 右边框：拖它加宽最后一列，表宽跟着走。
    const dxPt = 60 / geo.z;
    const rightX = geo.left + (g.x + g.w) * geo.z;
    const midY = geo.top + (g.rows[0].y + g.rows[0].h / 2) * geo.z;
    await p.page.mouse.move(rightX, midY);
    await p.page.mouse.down();
    await p.page.mouse.move(rightX + 60, midY, { steps: 6 });
    await p.page.mouse.up();
    await p.page.waitForTimeout(320);
    const wide = await p.run(async (g) => {      return H.tableGrid(g.x + 4, g.rows[0].y + 4);}, g);
    check('★ 拖右边框：表宽变宽了（Word 同一条）',
          Math.abs(wide.w - (g.w + dxPt)) < 2.0, `${g.w} → ${wide.w}，期望 ${g.w + dxPt}`);
    check('★ 拖右边框：只有最后一列变宽，第一列不动',
          Math.abs((wide.cols[1] - wide.cols[0]) - (g.cols[1] - g.cols[0])) < 1.0 &&
            Math.abs((wide.cols[2] - wide.cols[1]) - (g.cols[2] - g.cols[1] + dxPt)) < 2.0,
          JSON.stringify(wide.cols) + ' vs ' + JSON.stringify(g.cols));

    // 底边框：拖它加高最后一行。
    const dyPt = 40 / geo.z;
    const last = wide.rows[wide.rows.length - 1];
    const botY = geo.top + (last.y + last.h) * geo.z;
    const midX = geo.left + (wide.x + wide.w / 2) * geo.z;
    await p.page.mouse.move(midX, botY);
    await p.page.mouse.down();
    await p.page.mouse.move(midX, botY + 40, { steps: 6 });
    await p.page.mouse.up();
    await p.page.waitForTimeout(320);
    const tall = await p.run(async (g) => {      return H.tableGrid(g.x + 4, g.rows[0].y + 4);}, wide);
    check('★ 拖底边框：最后一行变高了',
          tall.rows[tall.rows.length - 1].h >= last.h + dyPt - 2.0,
          `${last.h} → ${tall.rows[tall.rows.length - 1].h}，期望 +${dyPt}`);
  });

  test('拖过列宽下限：指示线停在边界上，不跟着指针一路往左', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1200, height: 900 } });
    const geo = await p.run(async () => {
      await H.setText('表前');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(7);
      await H.flush();
      const q = CARET();
      const Z = ZOOM();
      const g = await H.tableGrid(q.x / Z + 4, q.y / Z + 4);
      const fr = FRAME().getBoundingClientRect();
      await D.stopBlink();
      return { g, left: fr.left, top: fr.top, z: Z };});
    const g = geo.g;
    check('前置：两列三条边界', g.cols.length === 3, JSON.stringify(g.cols));

    const lineX = geo.left + (g.x + g.cols[1]) * geo.z;
    const midY = geo.top + (g.rows[0].y + g.rows[0].h / 2) * geo.z;
    // 走够 300 磅：第一列在 12 磅处到底，指针还在继续往左。
    const toX = lineX - 400;
    await p.page.mouse.move(lineX, midY);
    await p.page.mouse.down();
    await p.page.mouse.move(toX, midY, { steps: 8 });
    await p.page.waitForTimeout(200);
    const during = await p.run(async () => {
      const el = QA('[data-role="grid-guide"]')[0];
      const r = el.getBoundingClientRect();
      return { left: r.left, shown: el.style.display !== 'none' };});
    // 指示线要报"实际会挪多少"：拖到下限之后指针还在走，线必须停在边界上。
    check('★ 拖动中指示线在，且没有跟着指针走过下限',
          during.shown === true && during.left - toX > 60,
          `线 ${Number(during.left).toFixed(1)} vs 指针 ${toX.toFixed(1)}`);

    await p.page.mouse.up();
    await p.page.waitForTimeout(320);
    const after = await p.run(async (g) => {      const again = await H.tableGrid(g.x + 4, g.rows[0].y + 4);
      return again.cols;}, g);
    check('★ 松手后第一列停在下限 12 磅',
          Math.abs(after[1] - after[0] - 12) < 0.5, JSON.stringify(after));
  });

  test('压在表格内部格线上换光标：列边界 col-resize、行边界 row-resize', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1200, height: 900 } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      await H.insertTable({ rows: 2, cols: 3 });
      await H.flush();
      // 前三个格各打一个 X：空格起点是 9、12、15，前格里多一个字，后面每格就后移一格。
      for (const flow of [9, 13, 17]) {
        await H.setCaret(flow);
        await H.flush();
        await H.type('X');
        await H.flush();
      }
      await H.setCaret(10);
      await H.flush();
      const c = CARET();
      const z = ZOOM();
      const docY = (c.page * Math.round((await H.geometry()).page.h) + c.y) / z;
      const grid = await H.tableGrid(c.x / z, docY);
      const fr = FRAME().getBoundingClientRect();
      return { grid, z, left: fr.left, top: fr.top };});
    const g = geo.grid;
    check('拿到表格栅格', !!g && g.ok === true, JSON.stringify(g));
    if (!g || !g.ok) return;
    const colX = geo.left + (g.x + g.cols[1]) * geo.z;
    const rowY = geo.top + (g.rows[0].y + g.rows[0].h) * geo.z;
    await p.page.mouse.move(colX - 1, geo.top + (g.rows[0].y + g.rows[0].h / 2) * geo.z);
    await p.page.waitForTimeout(160);
    const colCur = await p.run(async () => {return EL('.heditor-pages').style.cursor;});
    check('★ 压在列边界上：光标变成 col-resize', colCur === 'col-resize', colCur);
    await p.page.mouse.move(colX - 40, rowY - 1);
    await p.page.waitForTimeout(160);
    const rowCur = await p.run(async () => {return EL('.heditor-pages').style.cursor;});
    check('★ 压在行边界上：光标变成 row-resize', rowCur === 'row-resize', rowCur);
    await p.page.mouse.move(colX - 40, rowY - 12);
    await p.page.waitForTimeout(160);
    const textCur = await p.run(async () => {return EL('.heditor-pages').style.cursor;});
    check('格子里还是文本光标（不是全页都变成拖拽形）', textCur === 'text', textCur);
  });
});

// 表格的两条"边界"判据：一条是命中面的纵向边界（表外不算格线），一条是键盘的移动边界
//   （表内上下键按同列换格）。两者原先都按"行盒数组的下标"办事 —— 数组是格优先排的，
//   于是表外的整页高度都是拖拽带，表内的下一条永远是右邻格。
test.describe('表格：命中与键盘', () => {
  test('格线的拖拽带只在本页行带内：表格上方同一条 x 上没有列边界', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('表前');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(7);
      await H.flush();
      const q = CARET();
      const Z = ZOOM();
      const g = await H.tableGrid(q.x / Z + 4, q.y / Z + 4);
      const lineX = g.x + g.cols[1];
      const inside = await D.hit(lineX, g.rows[0].y + g.rows[0].h / 2);
      // 表的上方 24 磅：同一列边界，但已经出了这一页的行带。
      const above = await D.hit(lineX, g.rows[0].y - 24);
      const col = (h: HitResult | null) => (h && typeof h.gridCol === 'number' ? h.gridCol : 0);
      const row = (h: HitResult | null) => (h && typeof h.gridRow === 'number' ? h.gridRow : -1);
      return { g, inside: { col: col(inside), row: row(inside) },
               above: { col: col(above), row: row(above) } };});
    check('前提：行带内那条列边界认得出（col = 1）', r.inside.col === 1,
          JSON.stringify(r.inside));
    check('★ 表格上方同一条 x 上没有可拖的线（纵向只认本页行带）',
          r.above.col === 0 && r.above.row < 0, JSON.stringify(r.above));
  });

  test('表格里上下键按同列换格，不按行盒数组的次序', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 「甲」后面这张 2x2：四个空格子的起点是 6、9、14、17（行优先）。
    //   按数组下标走，从 6 往下是 9（右邻格）—— 那正是"从上到下、从左到右"。
    const before = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(6);
      await H.flush();
      const press = async (k: string) => {
        IME().dispatchEvent(new KeyboardEvent('keydown',
          { key: k, bubbles: true, cancelable: true }));
        await H.flush();
      };
      await press('ArrowDown');
      const down = await H.tableState();
      const atDown = CARET();
      await press('ArrowUp');
      const up = await H.tableState();
      const atUp = CARET();
      return { down: { row: down.cellRow, col: down.cellCol },
               up: { row: up.cellRow, col: up.cellCol },
               flowDown: atDown.flow, flowUp: atUp.flow };});
    check('★ 从行 0 列 0 按 ↓ 落进行 1 列 0（同列换格）',
          before.down.row === 1 && before.down.col === 0, JSON.stringify(before.down));
    check('★ 再按 ↑ 回到行 0 列 0', before.up.row === 0 && before.up.col === 0,
          JSON.stringify(before.up));
    check('光标落在下一格的起点（14），不是右邻格（9）', before.flowDown === 14,
          String(before.flowDown));
  });

  test('表边上下键：末行 ↓ 走出表格，首行 ↑ 走出表格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲\n乙');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      // 光标进第一格（表格起点之后）
      const t = await H.tableState();
      const press = async (k: string) => {
        IME().dispatchEvent(new KeyboardEvent('keydown',
          { key: k, bubbles: true, cancelable: true }));
        await H.flush();
      };
      // 找到表格起点：扫流位置，第一个落在表里的
      let tf = -1;
      for (let f = 0; f < 40 && tf < 0; ++f) {
        await H.setCaret(f);
        await H.flush();
        const s = await H.tableState();
        if (s.rows > 0) tf = f;
      }
      const trail = [];
      await press('ArrowDown');
      let st = await H.tableState();
      trail.push({ step: 'down0', row: st.cellRow, col: st.cellCol, inTable: st.rows > 0 });
      await press('ArrowDown');
      st = await H.tableState();
      trail.push({ step: 'down1', row: st.cellRow, col: st.cellCol, inTable: st.rows > 0 });
      await press('ArrowDown');
      st = await H.tableState();
      trail.push({ step: 'down2', row: st.cellRow, col: st.cellCol, inTable: st.rows > 0 });
      return { tf, trail, caret: CARET().flow };});
    // 2x2：down0 进第二行同列，down1 走出表格，down2 停在文档末段
    check('前提：光标在第一格', r.tf >= 0, String(r.tf));
    check('★ ↓ 到末行仍是同列（col 0）', r.trail[0].row === 1 && r.trail[0].col === 0,
          JSON.stringify(r.trail[0]));
    check('★ 末行再 ↓ 走出表格（不是跳到右邻格）', r.trail[1].inTable === false,
          JSON.stringify(r.trail[1]));
    check('★ 出了表格就不再回来', r.trail[2].inTable === false, JSON.stringify(r.trail[2]));
  });

  test('表外上下键：按横坐标进对应那一格，不是首格/末格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      // 表上表下都是长段：光标横坐标取自点击处，短段会被夹到行末，列位就跟着错了。
      await H.setText('甲甲甲甲甲甲甲甲\n乙乙乙乙乙乙乙乙');
      await H.flush();
      await H.setCaret(8);
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await D.stopBlink();
      const q = CARET();
      const g = await H.tableGrid(q.x / ZOOM() + 2, q.y / ZOOM() + 2);
      const fr = FRAME().getBoundingClientRect();
      const cv = FRAME();
      return { g, left: fr.left, top: fr.top, zoom: ZOOM(),
               sx: fr.width / cv.width, sy: fr.height / cv.height };});
    // 第二列的中线：光标落在表下那一段的这里，按 ↑ 该进第二列。
    const x = geo.left + (geo.g.x + (geo.g.cols[1] + geo.g.cols[2]) / 2) * geo.zoom * geo.sx;
    const below = geo.top + (geo.g.rows[1].y + geo.g.rows[1].h + 18) * geo.zoom * geo.sy;
    const above = geo.top + (geo.g.rows[0].y - 18) * geo.zoom * geo.sy;
    await p.page.mouse.click(x, below);
    await p.page.waitForTimeout(60);
    const startBelow = await p.run(async () => {return { cc: await SC.caretCell(), flow: CARET().flow };});
    await p.run(async () => {
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'ArrowUp', bubbles: true, cancelable: true }));
      await H.flush();
      return true;});
    const afterUp = await p.run(async () => {return await SC.caretCell();});
    await p.page.mouse.click(x, above);
    await p.page.waitForTimeout(60);
    const startAbove = await p.run(async () => {return await SC.caretCell();});
    await p.run(async () => {
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'ArrowDown', bubbles: true, cancelable: true }));
      await H.flush();
      return true;});
    const afterDown = await p.run(async () => {return await SC.caretCell();});
    check('前提：点击落在表下那一段（不在表格里）', startBelow.cc === null,
          JSON.stringify(startBelow));
    check('★ 表下按 ↑ 进表尾行的第 2 列', !!afterUp && afterUp.row === 2 && afterUp.col === 2,
          JSON.stringify(afterUp));
    check('前提：点击落在表上那一段（不在表格里）', startAbove === null,
          JSON.stringify(startAbove));
    check('★ 表上按 ↓ 进表首行的第 2 列', !!afterDown && afterDown.row === 1 && afterDown.col === 2,
          JSON.stringify(afterDown));
  });
});

// 选区跨过两张表：两端的格都要吸成整格，删除时两张表连中间那段正文一起走。
//   判据用"扫一遍流位置"找格，不硬编码段号 —— 表格结构一变那些数就全错，
//   而扫出来的第一段连续命中是第一张表、第二段是第二张表。
test.describe('表格：跨表选区', () => {
  test('选区从文档开头跨过表格与控件：表、正文、控件内容一起删', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(1e9);
      await H.flush();
      await H.insertControl({ type: 'text', key: 'k1', label: '乙' });
      await H.flush();
      const ctrl = await SC.at.control('k1');
      // 起点用 0（文档首之前那一格）：那里没有内容可删，但也不能因此把整条编辑拒掉。
      await H.select(0, await ctrl.end());
      await H.flush();
      const before = await SC.outline();
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'Delete', bubbles: true, cancelable: true }));
      await H.flush();
      const controls = ((await D.controls()).items || []).map((x) => [x.key, x.text]);
      return { before, after: await SC.outline(),
               tables: (await SC.docTree()).tables.length, controls,
               paragraphs: D.editStats().totalParagraphs, text: await H.text() };});
    check('前提：选区跨过表格与控件', /table 1 2x2/.test(r.before) && /k1|乙/.test(r.before),
          r.before);
    check('★ 表格整张删掉', r.tables === 0, String(r.tables));
    check('★ 表格前的正文也删掉', !String(r.text).includes('甲'), r.text);
    check('★ 控件内容一起删掉，控件本身留着（边界删一半拼不回来）',
          r.controls.length === 1 && r.controls[0][1] === '', JSON.stringify(r.controls));
    check('★ 只剩一段空段落', r.paragraphs === 1 && r.after.includes('p0 ""'),
          JSON.stringify({ paragraphs: r.paragraphs, after: r.after }));
  });

  // 反过来的次序：先插控件、再插表格，全选按删除。
  //
  //   段落标记的位置原先按"下一块起点减一"算 —— 两块相邻时碰巧成立，一旦夹进表格的结构位
  //   （进格、出格、表尾各占一位）就落到表格边界上。标记没被删掉，安全阀（覆盖必须刚好
  //   等于区间长）少一格，整条编辑被拒：按了删除，什么都没发生。
  test('控件在前、表格在后：全选删除把两者一起删掉', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertControl({ type: 'text', key: 'k1' });
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      const before = await SC.outline();
      const controlsBefore = ((await D.controls()).items || []).length;
      await H.selectAll();
      await H.flush();
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'Delete', bubbles: true, cancelable: true }));
      await H.flush();
      return { before, controlsBefore, after: await SC.outline(),
               tables: (await SC.docTree()).tables.length,
               controls: ((await D.controls()).items || []).length,
               paragraphs: D.editStats().totalParagraphs, text: await H.text(),
               audit: await D.auditCompile(), tableAudit: await D.auditTables() };});
    check('前提：控件后面跟着一张表', r.controlsBefore === 1 && /table 1 2x2/.test(r.before),
          JSON.stringify({ controls: r.controlsBefore, before: r.before }));
    check('★ 表格与控件都没了', r.tables === 0 && r.controls === 0,
          JSON.stringify({ tables: r.tables, controls: r.controls }));
    check('★ 正文也删干净', String(r.text).trim() === '', JSON.stringify(r.text));
    check('★ 只剩一段空段落', r.paragraphs === 1 && r.after.includes('p0 ""'), r.after);
    check('★ 删完之后结构自审无差异', r.audit.diff === 0 && r.tableAudit.diff === 0,
          JSON.stringify({ compile: r.audit, tables: r.tableAudit }));
  });

  // 格不能被删空：删一枚段落标记 = 把这一块并进下一块，所以下一块必须还在同一格里。
  //   格内最后一段的那枚标记因此不进可删集合 —— 区间把它包进来时整条编辑被拒，
  //   而不是先删掉半格再让表格结构塌掉（格一个块都不剩，排版与命中同时退化）。
  test('格内唯一一段连段落标记一起选：整条删除被拒，格不会被删空', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      const d = await SC.docTree();
      const cell = d.table(1).cell(1, 1);
      // 格首到这一段的标记之后：把这一格唯一那段连它的段落标记一起包进选区。
      await H.select(cell.start, cell.para(1).end + 1);
      await H.flush();
      const before = await SC.outline();
      const seen: number[] = [];
      const off = H.on('rejected', (e) => seen.push(e.reason));
      const ok = await H.deleteForward();
      await H.flush();
      off();
      const d2 = await SC.docTree();
      return { before, after: await SC.outline(), seen, ok, sel: SEL(),
               cells: d2.tables[0].cells.length,
               emptyCells: (await D.auditTables()).emptyCell,
               audit: await D.auditCompile() };});
    check('★ 删除被拒（不是删掉半格）', r.ok === false && r.seen.length > 0,
          JSON.stringify({ ok: r.ok, seen: r.seen }));
    check('★ 结构一动不动：四格都还在，没有空格',
          r.cells === 4 && r.emptyCells === 0 && r.after === r.before,
          JSON.stringify({ cells: r.cells, empty: r.emptyCells,
                           before: r.before, after: r.after }));
    check('★ 结构自审无差异', r.audit.diff === 0, JSON.stringify(r.audit));
  });

  test('整表全选删除之后撤销：整格选区跟着一起回来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 2, cols: 3 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(1, 1).start, d0.table(1).cell(2, 3).end);
      await H.flush();
      const before = { outline: await SC.outline(), sel: SEL(), st: await H.tableState() };
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'Delete', bubbles: true, cancelable: true }));
      await H.flush();
      const afterDelete = await SC.outline();
      await H.undo();
      await H.flush();
      const d1 = await SC.docTree();
      return { before, afterDelete, afterUndo: await SC.outline(), sel: SEL(),
               st: await H.tableState(),
               cellW: d1.tables.length ? (await H.tableGrid(0, 0)) : null };});
    check('前提：整表六格被选中', r.before.st.selCells === 6,
          JSON.stringify(r.before.st.selCells));
    check('前提：删除之后表不见了', !r.afterDelete.includes('table'), r.afterDelete);
    check('★ 撤销把表格与跨行还原', r.afterUndo === r.before.outline,
          JSON.stringify({ undo: r.afterUndo, before: r.before.outline }));
    // 撤销恢复的是删除前那一刻的选区：整格粒度，六块满格宽的反白。
    //   只恢复流区间而不重算粒度时，这里会退回文字粒度 —— 反白只剩标记那么宽的一条。
    const widths = (r.sel.rects || []).map((x: any) => x.w);
    const widest = widths.length ? Math.max(...widths) : 0;
    check('★ 撤销之后选区仍是整格粒度（六块满格宽的反白）',
          r.st.selCells === 6 && r.sel.rects.length === 6 && widest > 100,
          JSON.stringify({ cells: r.st.selCells, rects: r.sel.rects }));
    check('★ 撤销之后光标仍在原来的焦点格（第 2 行第 3 列）',
          !!r.st.inTable && r.st.cellRow === 1 && r.st.cellCol === 2,
          JSON.stringify({ row: r.st.cellRow, col: r.st.cellCol }));
  });

  test('从第一张表选到第二张表：整格粒度，删除连表一起删', async ({ open }) => {
    test.setTimeout(180_000);
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 1, cols: 2 });
      await H.flush();
      // 光标挪到文末（第一张表之后）再写中间那段，否则字与第二张表都会落进第一格。
      await H.moveCaret('docEnd');
      await H.type('中');
      await H.flush();
      await H.insertTable({ rows: 1, cols: 2 });
      await H.flush();
      // 流位置比码点数多（表格结构位也占位置），扫到一个够长的上界就停。
      const hits = [];
      for (let f = 0; f <= 40; f++) {
        await H.setCaret(f);
        await H.flush();
        const st = await H.tableState();
        hits.push(st.rows > 0 ? { f } : null);
      }
      const inTable = hits.filter((h) => h);
      // 两张表之间必须断开：首末命中之间出现过"不在表里"的位置。
      let gaps = 0;
      let seen = false;
      let inside = false;
      for (const h of hits) {
        if (h) {
          if (seen && !inside) ++gaps;
          seen = true;
          inside = true;
        } else if (seen) {
          inside = false;
        }
      }
      return { first: inTable[0] || null, last: inTable[inTable.length - 1] || null,
               gaps, count: inTable.length };});
    check('前提：扫描把两张表都扫到了（中间断开过）',
          !!r.first && !!r.last && r.gaps >= 1, JSON.stringify(r));

    const del = await p.run(async (span) => {
      await H.select(span.from, span.to);
      await H.flush();
      const sel = await H.selection();
      const st = await H.tableState();
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'Delete', bubbles: true, cancelable: true }));
      await H.flush();
      const after = await H.tableState();
      const text = await H.text();
      return { cells: st.selCells, range: sel.cells, rows: after.rows,
               paragraphs: D.editStats().totalParagraphs, text };
    }, { from: r.first?.f ?? 0, to: r.last?.f ?? 0 });
    check('★ 跨表选区是整格粒度（有整格矩形，不是纯文字选区）',
          !!del.range && del.cells >= 2, JSON.stringify({ cells: del.cells, range: del.range }));
    check('★ 删除之后一张表都不剩（连表一起删）', del.rows === 0, JSON.stringify(del.rows));
    check('★ 两张表之间的正文也一起删了', !String(del.text).includes('中'), del.text);
  });
});

// 合并单元格之后的三件事：选区矩形按网格列算、格线按行带 x 列边界画、上下键在表边走出表格。
//   三条的共同来源是同一个数 —— 格所在的网格列。旧版把"行里的第几个孩子"当列号，横向合并
//   之后两者就分家；格线又各自从 0 累加跨度，纵向合并的行因此整行左移一格。
test.describe('表格：合并之后', () => {
  test('横向合并之后选后面两格：只有那两格反白，不含合并格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      await H.setCaret(6);
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x + 2, q.y + 2);
      const fr = FRAME().getBoundingClientRect();
      return { g, left: fr.left, top: fr.top, zoom: ZOOM() };});

    const at = (r: number, c: number) => ({
      x: geo.left + (geo.g.x + (geo.g.cols[c] + geo.g.cols[c + 1]) / 2) * geo.zoom,
      y: geo.top + (geo.g.rows[r].y + geo.g.rows[r].h / 2) * geo.zoom,
    });
    const drag = async (r1: number, c1: number, r2: number, c2: number) => {
      const a = at(r1, c1);
      const b = at(r2, c2);
      await p.page.mouse.move(a.x, a.y);
      await p.page.mouse.down();
      await p.page.mouse.move(b.x, b.y, { steps: 8 });
      await p.page.mouse.up();
      await p.page.waitForTimeout(80);
    };

    // 第三行（下标 2）的第 2、3 列合并
    await drag(2, 1, 2, 2);
    const merged = await p.run(async () => {
      await H.flush();
      const ok = await H.tableOp('mergeCells');
      await H.flush();
      const st = await H.tableState();
      return { ok, colSpan: st.colSpan, col: st.cellCol, cols: st.cols };});
    check('前提：合并落在第 2 列上，跨两列', merged.ok === true && merged.colSpan === 2 &&
          merged.col === 1 && merged.cols === 5, JSON.stringify(merged));

    // 同一行的第 4、5 列：两格，不是三格
    await drag(2, 3, 2, 4);
    const sel = await p.run(async () => {
      await H.flush();
      const st = await H.tableState();
      const r = SEL();
      return { cells: st.selCells, cols: st.selCols, rects: r.rects };});
    check('★ 选中两格就是两格（合并格没有被顺带选中）', sel.cells === 2,
          JSON.stringify({ cells: sel.cells, cols: sel.cols }));
    check('★ 反白只铺两列宽（合并格那两列不在里面）', sel.rects.length === 2 &&
          Math.abs(sel.rects[0].w - (geo.g.cols[1] - geo.g.cols[0])) < 1.5,
          JSON.stringify(sel.rects));
    check('★ 反白起点在第 4 列的左沿', Math.abs(sel.rects[0].x - (geo.g.x + geo.g.cols[3])) < 1.5,
          JSON.stringify({ x: sel.rects[0].x, want: geo.g.x + geo.g.cols[3] }));
  });

  test('纵向合并之后：末行底边线满宽（尾部不缺一格）', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 5 });
      await H.flush();
      await H.setCaret(6);
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x + 2, q.y + 2);
      const fr = FRAME().getBoundingClientRect();
      return { g, left: fr.left, top: fr.top, zoom: ZOOM() };});
    const at = (r: number, c: number) => ({
      x: geo.left + (geo.g.x + (geo.g.cols[c] + geo.g.cols[c + 1]) / 2) * geo.zoom,
      y: geo.top + (geo.g.rows[r].y + geo.g.rows[r].h / 2) * geo.zoom,
    });
    const a = at(0, 4);
    const b = at(1, 4);
    await p.page.mouse.move(a.x, a.y);
    await p.page.mouse.down();
    await p.page.mouse.move(b.x, b.y, { steps: 8 });
    await p.page.mouse.up();

    const r = await p.run(async () => {
      await H.flush();
      const ok = await H.tableOp('mergeCells');
      await H.flush();
      await D.stopBlink();
      const st = await H.tableState();
      const g = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const FF = await PIX();
      // 格几何是磅，页画布是设备像素：乘一次密度再按下标取。
      const Z = ZOOM();
      // 每一列的中点，在"最后一行底边"那一行像素上下各扫一格：有墨就算这条线画到了。
      const last = g.rows[g.rows.length - 1];
      const yb = (last.y + last.h) * Z;
      const hit = (x: number) => {
        for (let dy = -1; dy <= 1; dy++) {
          const y = Math.round(yb + dy);
          const xi = Math.round(x);
          const at4 = (y * FF.w + xi) * 4;
          if (at4 + 3 < FF.data.length && FF.data[at4] < 160) return true;
        }
        return false;
      };
      const cols = [];
      for (let c = 0; c < g.cols.length - 1; c++) {
        cols.push(hit((g.x + (g.cols[c] + g.cols[c + 1]) / 2) * Z));
      }
      // 表格整体：底边两端也要有墨（左边框与右边框之间那条线不能缺两头）
      return { ok, rowSpan: st.rowSpan, rows: st.rows, cols,
               left: hit((g.x + 1) * Z), right: hit((g.x + g.w - 1) * Z) };});
    check('前提：纵向合并跨两行', r.ok === true && r.rowSpan === 2 && r.rows === 2,
          JSON.stringify({ ok: r.ok, rowSpan: r.rowSpan, rows: r.rows }));
    check('★ 末行底边线每一列都有（纵向合并没有把尾部那一格吃掉）',
          r.cols.length === 5 && r.cols.every(Boolean), JSON.stringify(r.cols));
    check('★ 底边两端都在', r.left === true && r.right === true,
          JSON.stringify({ left: r.left, right: r.right }));
  });
});

// 选区跨过表格时，表外那几段仍按文字铺。整格粒度只回答"格内行按哪种铺"，不能拿来筛
//   正文段 —— 拿它筛的话，跨表的选区里表外那几段一条反白都没有，而空段落的唯一视觉
//   就是那一个小方块，看起来就是"选中了空行却什么都没有"。
test.describe('表格：选区里的正文', () => {
  test('全选跨过表格：表格前后的两段都有反白，两个方向一样', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲\n乙');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 1, cols: 2 });
      await H.flush();
      // 同一个区间两个方向各设一次：反白必须逐条相同。方向只决定焦点在哪一头，
      //   不该改变覆盖范围 —— 按"锚点在前、焦点在后"求并集会截掉表外那一段正文。
      await H.select(0, 40);
      await H.flush();
      const fwd = SEL();
      await H.select(40, 0);
      await H.flush();
      const rev = SEL();
      return {
        fwd: fwd.rects, rev: rev.rects,
        fwdEnds: [fwd.anchor, fwd.focus], revEnds: [rev.anchor, rev.focus],
        cells: (await H.tableState()).rows,
      };});
    check('前提：选区铺出了四条矩形（2 格 + 2 段）', r.fwd.length === 4,
          JSON.stringify(r.fwd));
    // 表格两格的反白在 y 最高那一档；正文两段一上一下
    const ys = r.fwd.map((x: any) => x.y);
    const lo = Math.min(...ys);
    const hi = Math.max(...ys);
    check('★ 表格上方那一段有反白', ys.filter((y: number) => y === lo).length >= 1,
          JSON.stringify(ys));
    check('★ 表格下方那一段也有反白', ys.filter((y: number) => y === hi).length >= 1,
          JSON.stringify(ys));
    const box = (x: any) => [x.x, x.y, x.w, x.h].map((v) => Math.round(v * 2) / 2);
    const norm = (rs: any[]) => JSON.stringify(rs.map(box).sort((a, b) => a[1] - b[1] || a[0] - b[0]));
    check('★ 反向拖选与正向逐条相同（矩形数、位置、宽高）', norm(r.rev) === norm(r.fwd),
          JSON.stringify({ fwd: r.fwd.map(box), rev: r.rev.map(box) }));
    check('★ 反向时两端方向真的翻了（不是两次都正向）',
          r.revEnds[0] > r.revEnds[1] && r.fwdEnds[0] < r.fwdEnds[1],
          JSON.stringify({ fwd: r.fwdEnds, rev: r.revEnds }));
  });

  test('选区跨过一个空段落：空段的小方块两个方向都在', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 1, cols: 1 });
      await H.flush();
      // 两次回车造一个空段落，再写末段：块序是 甲 / 表 / 空段 / 乙。
      await H.setCaret(1e9);
      await H.flush();
      await H.type('\n\n乙');
      await H.flush();
      await H.select(0, 60);
      await H.flush();
      const fwd = SEL();
      await H.select(60, 0);
      await H.flush();
      const rev = SEL();
      return { fwd: fwd.rects, rev: rev.rects };});
    const box = (x: any) => [x.x, x.y, x.w, x.h].map((v) => Math.round(v * 2) / 2);
    const norm = (rs: any[]) => JSON.stringify(rs.map(box).sort((a, b) => a[1] - b[1] || a[0] - b[0]));
    // 空段落唯一的视觉就是那条 0.35 em 的小方块：窄于两个字号的就是它。
    const squares = (rs: any[]) => rs.filter((x: any) => x.w > 0 && x.w < 12).length;
    check('前提：两个方向都铺出了矩形', r.fwd.length >= 3 && r.rev.length >= 3,
          JSON.stringify({ fwd: r.fwd.length, rev: r.rev.length }));
    check('★ 空段落的小方块在（正向）', squares(r.fwd) >= 1, JSON.stringify(r.fwd.map(box)));
    check('★ 空段落的小方块在（反向）', squares(r.rev) >= 1, JSON.stringify(r.rev.map(box)));
    check('★ 两个方向的矩形逐条相同', norm(r.rev) === norm(r.fwd),
          JSON.stringify({ fwd: r.fwd.map(box), rev: r.rev.map(box) }));
  });
});

// 按结构快照定位：用例里不再出现 setCaret(7) 这种数字。
//   「第二个表格第二行二列的第二段」是一条路径，位置由引擎的块流给出 —— 测试侧按段落
//   长度累加在有控件、图片、合并的地方都会偏，偏了之后断言还是绿的（落在别处）。
//   辅助只返坐标：合并与输入都调公开方法，失败时责任分得清。
test.describe('表格：按结构快照定位', () => {
  test('第二个表格第二行二列的第二段：定位、写入、读回', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(await SC.at.p(0).end());
      await H.insertTable({ rows: 1, cols: 1 });
      await H.flush();
      // 第二张表插在文档末：表一之后自动补的那一段
      await H.setCaret(await SC.at.doc().end());
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();

      const d = await SC.docTree();
      const target = d.table(2).cell(2, 2).para(1);
      await H.setCaret(target.start);
      await H.flush();
      await H.type('第一段\n第二段');
      await H.flush();

      const d2 = await SC.docTree();
      const cell = d2.table(2).cell(2, 2);
      return {
        tables: d2.tables.length,
        rows: d2.table(2).rows,
        cols: d2.table(2).cols,
        twoParas: cell.para(2).start > cell.para(1).start,
        text: await H.text(),
        outline: await SC.outline(),
      };});
    check('前提：两张表，第二张 2x2', r.tables === 2 && r.rows === 2 && r.cols === 2,
          JSON.stringify({ tables: r.tables, rows: r.rows, cols: r.cols }));
    check('★ 第二行二列里有两段（段号按快照递增）', r.twoParas === true, String(r.twoParas));
    check('★ 两段文字都落在这一格', r.text.includes('第一段') && r.text.includes('第二段'),
          r.text);
    check('★ outline 读得出表格形状', r.outline.includes('table 2 2x2'), r.outline);
  });

  test('越界的路径当场抛：没有第二行第三列', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(await SC.at.p(0).end());
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      const d = await SC.docTree();
      const err = (f: () => unknown) => { try { f(); return ''; } catch (e) { return String((e as Error).message || e); } };
      return {
        badCell: err(() => d.table(1).cell(2, 3)),
        badTable: err(() => d.table(9)),
        badPara: err(() => d.table(1).cell(1, 1).para(2)),
      };});
    check('★ 越界的列指出是哪一张表、表多大', /第 1 张表没有第 2 行第 3 列/.test(r.badCell),
          r.badCell);
    check('★ 不存在的表指出总共有几张', /没有第 9 张表（共 1 张）/.test(r.badTable), r.badTable);
    check('★ 不存在的段指出这一格有几段', /只有 1 段/.test(r.badPara), r.badPara);
  });
});
