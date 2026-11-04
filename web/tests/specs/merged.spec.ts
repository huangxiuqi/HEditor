// 合并单元格：几何、命中与进出。
//
// 为什么要单独一份：合并之后「第几列」有两套坐标（行内格号与网格列），行带也不再有
//   "一行一条"对应关系，这两件事各自都会让选区、命中与光标落错地方。合起来的形态
//   （横向 + 纵向同时合并、合并区里再输入）在别的 spec 里一条都没有。
//
// 两条写法约定：
//   一、定位走结构快照：合并哪几格用 table(1).cell(r, c) 说，不手算流位置。
//   二、动作直接写在用例里，不抽成片段辅助。片段是拼进同一个函数体的，辅助里声明的
//      const 会和用例自己的变量撞名（撞了是整条 SyntaxError，不是断言红）。读取可以
//      做成 SC 上的方法（它们本来就只读），动作就四个公开调用，摆出来比藏起来清楚。
//
// tableState 的行列是 0 基（历史口径）；docTree 的 cell(r, c) 是 1 基（说"第几行第几列"
//   的那个口径）。两边都出现时按各自的基数读，别换算成一个。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('合并单元格：结构与几何', () => {
  test('先合并两格再并第三格：跨度累加到 3，不出空洞', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      // 第一次：合并第 2 行第 2、3 列。
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 2).start, d0.table(1).cell(2, 3).end);
      await H.flush();
      const first = await H.tableOp('mergeCells');
      await H.flush();
      // 结构变了，快照必须重取：旧的流位置指向的还是合并前那几段。
      const d1 = await SC.docTree();
      const span1 = d1.table(1).cell(2, 2).colSpan;
      await H.select(d1.table(1).cell(2, 2).start, d1.table(1).cell(2, 4).end);
      await H.flush();
      const second = await H.tableOp('mergeCells');
      await H.flush();
      const d2 = await SC.docTree();
      const t = d2.table(1);
      const c = t.cell(2, 2);
      return {
        first, second, span1,
        colSpan: c.colSpan, rowSpan: c.rowSpan,
        same3: t.cell(2, 3).block === c.block,
        same4: t.cell(2, 4).block === c.block,
        nextCell: t.cell(2, 5).block,
        cols: t.cols,
        outline: await SC.outline(),
      };
    });
    check('前提：第一次合并成 1×2', r.first === true && r.span1 === 2,
          JSON.stringify({ first: r.first, span: r.span1 }));
    check('★ 第二次合并成功，跨度累加到 3', r.second === true && r.colSpan === 3,
          JSON.stringify({ second: r.second, colSpan: r.colSpan }));
    check('★ 三列指向同一个格，第 5 列还是自己的格',
          r.same3 === true && r.same4 === true && r.nextCell !== undefined &&
          r.cols === 5, JSON.stringify({ same3: r.same3, same4: r.same4 }));
    check('★ outline 画出 1×3 的合并区', /r2\s+\. 1x3 \^ \^ \./.test(r.outline), r.outline);
  });

  test('2×2 合并之后是一块矩形，行列数与跨度都对', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      // 合并第 2..3 行 × 第 2..3 列：两端位置由快照给，选中后整格粒度自动成立。
      const d0 = await SC.docTree();
      const a0 = d0.table(1).cell(2, 2);
      const b0 = d0.table(1).cell(3, 3);
      await H.select(a0.start, b0.end);
      await H.flush();
      const sel = await H.tableState();
      const merged = await H.tableOp('mergeCells');
      await H.flush();
      const d = await SC.docTree();
      const t = d.table(1);
      const c = t.cell(2, 2);
      return {
        merged, selCells: sel.selCells, selRows: sel.selRows,
        rows: t.rows, cols: t.cols,
        rowSpan: c.rowSpan, colSpan: c.colSpan,
        sameCell: t.cell(3, 3).block === c.block,
        outline: await SC.outline(),
      };
    });
    check('前提：两端选中 2×2 格', r.selCells === 4 && r.selRows === 2, JSON.stringify(r));
    check('前提：合并命令成功', r.merged === true, String(r.merged));
    check('★ 合并成 2 行 × 2 列', r.rowSpan === 2 && r.colSpan === 2,
          JSON.stringify({ rowSpan: r.rowSpan, colSpan: r.colSpan }));
    check('★ 表的行列数不变（行还是 3 条）', r.rows === 3 && r.cols === 5,
          JSON.stringify({ rows: r.rows, cols: r.cols }));
    check('★ 被覆盖的右下角指向同一个格', r.sameCell === true, String(r.sameCell));
    check('★ outline 把合并区画成一个块', /r2\s+\. 2x2 \^ \. \./.test(r.outline), r.outline);
  });

  test('点合并区四角与正中：五次都进同一格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      const a0 = d0.table(1).cell(2, 2);
      const b0 = d0.table(1).cell(3, 3);
      await H.select(a0.start, b0.end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x / ZOOM() + 2, q.y / ZOOM() + 2);
      const fr = FRAME().getBoundingClientRect();
      const cv = FRAME();
      return { g, left: fr.left, top: fr.top, zoom: ZOOM(),
               sx: fr.width / cv.width, sy: fr.height / cv.height };
    });

    // 合并区在网格里是第 2、3 列（0 基下标 1、2）× 第 2、3 行（下标 1、2）。
    const x0 = geo.g.x + geo.g.cols[1];
    const x1 = geo.g.x + geo.g.cols[3];
    const y0 = geo.g.rows[1].y;
    const y1 = geo.g.rows[2].y + geo.g.rows[2].h;
    const pt = (fx: number, fy: number) => ({
      x: geo.left + (x0 + (x1 - x0) * fx) * geo.zoom * geo.sx,
      y: geo.top + (y0 + (y1 - y0) * fy) * geo.zoom * geo.sy,
    });
    const spots = [
      { name: '左上', ...pt(0.1, 0.15) },
      { name: '右上', ...pt(0.9, 0.15) },
      { name: '左下', ...pt(0.1, 0.85) },
      { name: '右下', ...pt(0.9, 0.85) },
      { name: '正中', ...pt(0.5, 0.5) },
    ];
    const hits: any[] = [];
    for (const s of spots) {
      await p.page.mouse.click(s.x, s.y);
      await p.page.waitForTimeout(40);
      const cc = await p.run(async () => await SC.caretCell());
      hits.push({ name: s.name, ...(cc || {}) });
    }
    check('★ 五个落点都在合并格里（第 2 行第 2 列）',
          hits.every((h) => h.table === 1 && h.row === 2 && h.col === 2), JSON.stringify(hits));
  });

  test('合并区里输入三行字：行带长高，光标不出格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      const a0 = d0.table(1).cell(2, 2);
      const b0 = d0.table(1).cell(3, 3);
      await H.select(a0.start, b0.end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const before = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const bandBefore = before.rows[1].h + before.rows[2].h;
      // 光标落在合并格第一段：位置由快照给，不手算流位。
      const d = await SC.docTree();
      const cell = d.table(1).cell(2, 2);
      await H.setCaret(cell.para(1).start);
      await H.flush();
      await H.type('一\n二\n三');
      await H.flush();
      await D.stopBlink();
      const after = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const bandAfter = after.rows[1].h + after.rows[2].h;
      const d2 = await SC.docTree();
      const c2 = d2.table(1).cell(2, 2);
      // 段数用定位器自己的越界报错来数：para(k) 不存在就抛，抛在第几段就是有几段。
      let paras = 1;
      for (let k = 2; k <= 4; k++) {
        try {
          c2.para(k);
          paras = k;
        } catch (e) {
          break;
        }
      }
      const k = CARET();
      const cc = await SC.caretCell();
      const last = after.rows[after.rows.length - 1];
      return {
        bandBefore, bandAfter, paras, cc,
        caretY: k.y / ZOOM(), tableBottom: last.y + last.h,
        text: await H.text(),
      };
    });
    check('前提：合并格能吃下三段', r.paras === 3, String(r.paras));
    check('★ 两行行带合计长高（合并区跟着内容长）', r.bandAfter > r.bandBefore + 8,
          JSON.stringify({ before: r.bandBefore, after: r.bandAfter }));
    check('★ 光标仍在这一格（第 2 行第 2 列）', !!r.cc && r.cc.row === 2 && r.cc.col === 2,
          JSON.stringify(r.cc));
    check('★ 光标没有跑出表格', r.caretY < r.tableBottom,
          JSON.stringify({ caretY: r.caretY, bottom: r.tableBottom }));
    check('★ 三段字都在合并格里', r.text.includes('一') && r.text.includes('三'), r.text);
  });
  test('纵向合并之后输入多行：内容流进下面那条行带，锚点行不被撑开', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 4, cols: 2 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 1).start, d0.table(1).cell(3, 1).end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const g0 = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const one = g0.rows[0].h;
      const d = await SC.docTree();
      await H.setCaret(d.table(1).cell(2, 1).para(1).start);
      await H.flush();
      // 五行：第一行落在锚点行里，其余四行必须接着往下面的行带里排。
      await H.type('一\n二\n三\n四\n五');
      await H.flush();
      await D.stopBlink();
      const g1 = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const d2 = await SC.docTree();
      // 第二段与第五段的行顶：一个证明内容越过了行带边界，一个证明它还在这块合并区里。
      await H.setCaret(d2.table(1).cell(2, 1).para(2).start);
      await H.flush();
      const secondY = CARET().y / ZOOM();
      await H.setCaret(d2.table(1).cell(2, 1).para(5).start);
      await H.flush();
      const lastY = CARET().y / ZOOM();
      const cc = await SC.caretCell();
      return {
        one,
        heights: g1.rows.map((x) => x.h),
        anchorTop: g1.rows[1].y,
        anchorH: g1.rows[1].h,
        spanBottom: g1.rows[2].y + g1.rows[2].h,
        secondY, lastY, cc,
        paras: 5,
        text: await H.text(),
      };
    });
    check('前提：合并格吃得下五段', r.text.includes('五'), r.text);
    // 内容记在跨度上、不记在锚点行：第一行仍是一行高，多出来的高度由最后一行兜住。
    //   记在锚点行时第一行会被撑到五行高，下面那一条行带永远是空的。
    check('★ 锚点行没有被合并内容撑开（仍是一行高）',
          r.anchorH < r.one * 1.6, JSON.stringify({ anchorH: r.anchorH, one: r.one }));
    check('★ 合并区的最后一行接住了多出来的高度',
          r.heights[2] > r.one * 2, JSON.stringify(r.heights));
    check('★ 第二段文字落在锚点行底边之下（内容流进了下一条行带）',
          r.secondY > r.anchorTop + r.anchorH - 1,
          JSON.stringify({ secondY: r.secondY, bottom: r.anchorTop + r.anchorH }));
    check('★ 第五段仍在这块合并区里（没有溢出到下一条行带之外）',
          r.lastY < r.spanBottom, JSON.stringify({ lastY: r.lastY, bottom: r.spanBottom }));
    check('★ 光标仍在合并格的第一列', !!r.cc && r.cc.row === 2 && r.cc.col === 1,
          JSON.stringify(r.cc));
  });
});

test.describe('合并单元格：格线命中', () => {
  test('合并区内部的横竖线不再是格线', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      const a0 = d0.table(1).cell(2, 2);
      const b0 = d0.table(1).cell(3, 3);
      await H.select(a0.start, b0.end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x / ZOOM() + 2, q.y / ZOOM() + 2);
      // 合并区覆盖网格 1..2 列、1..2 行：内部竖线在 cols[2]，内部横线在 rows[2].y。
      const midY = (g.rows[1].y + g.rows[2].y + g.rows[2].h) / 2;
      const innerCol = await D.hit(g.x + g.cols[2], midY);
      const midX = g.x + (g.cols[1] + g.cols[3]) / 2;
      const innerRow = await D.hit(midX, g.rows[2].y);
      return { innerCol, innerRow };
    });
    check('★ 合并区内部的竖线不报 gridCol', r.innerCol?.gridCol === undefined,
          JSON.stringify(r.innerCol));
    check('★ 合并区内部的横线不报 gridRow', r.innerRow?.gridRow === undefined,
          JSON.stringify(r.innerRow));
  });

  test('合并区外框仍是可拖的格线', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      const a0 = d0.table(1).cell(2, 2);
      const b0 = d0.table(1).cell(3, 3);
      await H.select(a0.start, b0.end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x / ZOOM() + 2, q.y / ZOOM() + 2);
      const midY = (g.rows[1].y + g.rows[2].y + g.rows[2].h) / 2;
      const right = await D.hit(g.x + g.cols[3], midY);
      const bot = await D.hit(g.x + (g.cols[1] + g.cols[3]) / 2,
                              g.rows[2].y + g.rows[2].h);
      return { right, bot };
    });
    check('★ 合并区右边界报 col-resize', typeof r.right?.gridCol === 'number',
          JSON.stringify(r.right));
    check('★ 合并区下边界报 row-resize', typeof r.bot?.gridRow === 'number',
          JSON.stringify(r.bot));
  });
});

test.describe('合并单元格：选区与键盘', () => {
  test('横向合并后选左边两格：只有这两格反白', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 2).start, d0.table(1).cell(2, 3).end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const q = CARET();
      const g = await H.tableGrid(q.x / ZOOM() + 2, q.y / ZOOM() + 2);
      const d1 = await SC.docTree();
      const a1 = d1.table(1).cell(2, 1);
      const b1 = d1.table(1).cell(2, 2);
      await H.select(a1.start, b1.end);
      await H.flush();
      const st = await H.tableState();
      const sel = SEL();
      return { g, st, rects: sel.rects };
    });
    check('前提：第 2 行合并成 1×2', geo.st.colSpan === 2, String(geo.st.colSpan));
    check('★ 选中两格就是两格（合并格没有被顺带选中）', geo.st.selCells === 2,
          JSON.stringify({ cells: geo.st.selCells, cols: geo.st.selCols }));
    // 两格两块反白：第 1 列一条，合并格一条（宽两列）。合成一条才是错的 —— 那说明
    //   中间被谁补了一块，或者合并格按一列宽算了。
    check('★ 第 1 列的反白只占一列宽',
          geo.rects.length === 2 &&
          Math.abs(geo.rects[0].x - (geo.g.x + geo.g.cols[0])) < 1.5 &&
          Math.abs(geo.rects[0].w - (geo.g.cols[1] - geo.g.cols[0])) < 1.5,
          JSON.stringify(geo.rects[0]));
    check('★ 合并格的反白宽两列，起点是合并区左沿',
          geo.rects.length === 2 &&
          Math.abs(geo.rects[1].x - (geo.g.x + geo.g.cols[1])) < 1.5 &&
          Math.abs(geo.rects[1].w - (geo.g.cols[3] - geo.g.cols[1])) < 1.5,
          JSON.stringify(geo.rects[1]));
  });

  test('纵向合并格上按 ↓：跳过它跨过的行', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 4, cols: 2 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 1).start, d0.table(1).cell(3, 1).end);
      await H.flush();
      await H.tableOp('mergeCells');
      await H.flush();
      const d = await SC.docTree();
      await H.setCaret(d.table(1).cell(2, 1).para(1).start);
      await H.flush();
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'ArrowDown', bubbles: true, cancelable: true }));
      await H.flush();
      const cc = await SC.caretCell();
      return { cc, rowSpan: d.table(1).cell(2, 1).rowSpan };
    });
    check('前提：合并跨两行', r.rowSpan === 2, String(r.rowSpan));
    check('★ ↓ 落到被跨过的行之后（第 4 行第 1 列）',
          !!r.cc && r.cc.row === 4 && r.cc.col === 1, JSON.stringify(r.cc));
  });

  test('纵向合并格的反白是整块：高度等于它跨过的两条行带', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 4, cols: 2 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 1).start, d0.table(1).cell(3, 1).end);
      await H.flush();
      const merged = await H.tableOp('mergeCells');
      await H.flush();
      const g = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      // 合并格与右邻格一起选中（空格单独选是空区间，吸不成整格）：两块反白里，
      //   合并格那一块的高度必须盖住第 2、3 两条行带。
      const d = await SC.docTree();
      const a = d.table(1).cell(2, 1);
      const b = d.table(1).cell(2, 2);
      await H.select(a.start, b.end);
      await H.flush();
      const sel = SEL();
      const band = g.rows[1].h + g.rows[2].h;
      return { merged, rowSpan: a.rowSpan, band,
               rects: sel.rects, one: g.rows[1].h };
    });
    check('前提：第 2、3 行合成一格', r.merged === true && r.rowSpan === 2, JSON.stringify(r));
    // 矩形选区从跨两行的合并格起手，会连第 3 行右邻那格一起选中：三块反白，
    //   合并格那一块高两条行带，另两块各一条。
    const tall = r.rects.map((x: any) => x.h).sort((a: number, b: number) => b - a)[0];
    check('★ 合并格的反白高度等于两条行带之和（不是只有一半）',
          r.rects.length >= 2 && Math.abs(tall - r.band) < 1.5,
          JSON.stringify({ rects: r.rects.map((x: any) => [x.y, x.h]), band: r.band }));
    check('★ 其余各格仍是单条行带高（没有跟着长高）',
          r.rects.filter((x: any) => Math.abs(x.h - r.one) < 1.5).length === r.rects.length - 1,
          JSON.stringify({ rects: r.rects.map((x: any) => [x.y, x.h]), one: r.one }));
  });
});

test.describe('合并单元格：格线绘制', () => {
  test('合并区内部不画线，外框贯穿整个合并高度', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertTable({ rows: 3, cols: 5 });
      await H.flush();
      const d0 = await SC.docTree();
      await H.select(d0.table(1).cell(2, 2).start, d0.table(1).cell(3, 3).end);
      await H.flush();
      const merged = await H.tableOp('mergeCells');
      await H.flush();
      await D.stopBlink();
      const g = await H.tableGrid(CARET().x / ZOOM() + 2, CARET().y / ZOOM() + 2);
      const Z = ZOOM();
      const FF = await PIX();
      // 竖着扫一条带（横坐标附近一格），返回有墨的像素行数。格几何是磅，画布是设备
      //   像素，乘一次密度再按下标取。
      const inkCol = (xPt: number, y0Pt: number, y1Pt: number) => {
        const xi = Math.round(xPt * Z);
        let n = 0;
        for (let y = Math.round(y0Pt * Z); y <= Math.round(y1Pt * Z); y++) {
          for (let dx = -1; dx <= 1; dx++) {
            const at4 = (y * FF.w + xi + dx) * 4;
            if (at4 + 3 < FF.data.length && FF.data[at4] < 160) { n++; break; }
          }
        }
        return n;
      };
      // 横着扫一条带（纵坐标附近一格），返回有墨的像素列数。
      const inkRow = (yPt: number, x0Pt: number, x1Pt: number) => {
        const yi = Math.round(yPt * Z);
        let n = 0;
        for (let x = Math.round(x0Pt * Z); x <= Math.round(x1Pt * Z); x++) {
          for (let dy = -1; dy <= 1; dy++) {
            const at4 = ((yi + dy) * FF.w + x) * 4;
            if (at4 + 3 < FF.data.length && FF.data[at4] < 160) { n++; break; }
          }
        }
        return n;
      };
      const band1 = g.rows[1];
      const band2 = g.rows[2];
      const left = g.x + g.cols[1];
      const right = g.x + g.cols[3];
      const mid = g.x + g.cols[2];
      const top = band1.y;
      const bot = band2.y + band2.h;
      return {
        merged,
        innerV1: inkCol(mid, top + 2, band1.y + band1.h - 2),
        innerV2: inkCol(mid, band2.y + 2, bot - 2),
        innerH: inkRow(band2.y, left + 3, right - 3),
        spanV: Math.round((bot - top) * Z),
        leftInk: inkCol(left, top + 1, bot - 1),
        rightInk: inkCol(right, top + 1, bot - 1),
        spanH: Math.round((right - left) * Z),
        botInk: inkRow(bot, left + 1, right - 1),
      };
    });
    check('前提：合并成功', r.merged === true, String(r.merged));
    check('★ 合并区上半内部没有竖线', r.innerV1 === 0, String(r.innerV1));
    check('★ 合并区下半内部也没有竖线', r.innerV2 === 0, String(r.innerV2));
    check('★ 合并区内部没有横线', r.innerH === 0, String(r.innerH));
    check('★ 左边框贯穿整个合并高度', r.leftInk >= r.spanV - 2,
          JSON.stringify({ ink: r.leftInk, span: r.spanV }));
    check('★ 右边框贯穿整个合并高度', r.rightInk >= r.spanV - 2,
          JSON.stringify({ ink: r.rightInk, span: r.spanV }));
    check('★ 底边满宽', r.botInk >= r.spanH - 2,
          JSON.stringify({ ink: r.botInk, span: r.spanH }));
  });
});
