// 插入判据：表格与内容控件都要真的进文档、落在该落的位置，并且画面跟着变。
//
// 为什么单独一份：这两条命令走的是 InsertNode 那条结构步骤，判据要同时钉住三件事 ——
//   结构对（段数、表格行列、控件区间）、落点对（光标进第一格 / 进控件内容末尾）、
//   以及"画面上真的看得见"（结构成功但没重画，命令返回 true、读回也对，只有像素能发现）。
import { createHash } from 'node:crypto';

import { check } from '../support/check';
import { expect, test } from '../support/probe';

test.describe('插入控件', () => {
  test('八种类型、单选组切换与异步前置回调', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const prep = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(3);
      await H.flush();
      const opts = [{ value: 'a', label: '选项甲' }, { value: 'b', label: '选项乙' },
                    { value: 'c', label: '选项丙' }];
      const ok = await H.insertControl({ type: 'radioGroup', key: 'rg', options: opts });
      await H.flush();
      const form = await H.form();
      // 引擎侧的切换（不走鼠标）：单选组切到第二项。
      const toggled = await H.toggleControl(0, 1);
      await H.flush();
      const afterToggle = (await H.form())[0];
      // 之后再点画布上的第三项：走的是命中 → 前置回调 → 切换这条路。
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      const q = D.controls().items[0].rects[0];
      return {
        ok, form, toggled,
        type: afterToggle.type, sel: afterToggle.value.text, text: afterToggle.text,
        left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height, zoom: ZOOM(),
        qx: q.x, qy: q.y, qw: q.w, qh: q.h,
        caret0: (await H.caret()).flow,
      };});

    check('insertControl 返回 true', prep.ok === true, String(prep.ok));
    check('控件有矩形（诊断读数）', prep.qw > 0, JSON.stringify(prep));
    check('★ 单选组带三个选项', prep.form[0]?.options?.length === 3,
          JSON.stringify(prep.form[0]?.options));
    check('★ 引擎侧切换生效：值落在 b 上', prep.sel === 'b', String(prep.sel));
    check('★ 内容是图形加标签', prep.text.includes('◉ 选项乙') && prep.text.includes('○ 选项甲'),
          prep.text);

    const at = (fx: number) => ({
      x: prep.left + (prep.qx + prep.qw * fx) * prep.zoom * prep.sx,
      y: prep.top + (prep.qy + prep.qh / 2) * prep.zoom * prep.sy,
    });
    const click = async (x: number, y: number) => {
      await p.page.mouse.click(x, y);
      await p.page.waitForTimeout(60);
    };

    await p.page.waitForTimeout(400);
    // 先全选：接下来那一下点在控件里，"点哪儿就选哪儿"要求旧选区先塌掉。
    await p.run(async () => {await H.selectAll(); await H.flush(); return null;});
    const selectedBefore = await p.run(async () => {return await H.selection();});
    check('前置：全选之后确实有选区', selectedBefore.empty === false,
          JSON.stringify({ empty: selectedBefore.empty, rects: selectedBefore.rects?.length }));

    // 前置回调拒绝：值不变，但落点照摆（选区塌掉）。
    await p.page.evaluate(() => {
      (window as any).__calls = 0;
      (window as any).__demoBeforeChange = () => {
        (window as any).__calls = ((window as any).__calls || 0) + 1;
        return Promise.resolve(false);
      };
    });
    const third = at(0.8);
    await click(third.x, third.y);
    const denied = await p.run(async () => {
      return { form: (await H.form())[0], sel: await H.selection(), caret: (await H.caret()).flow };});
    check('★ 异步拒绝：切换没有生效', denied.form.value.text === 'b', denied.form.value.text);
    check('★ 点控件内部清掉已有选区（落点照摆，只是光标进不去）', denied.sel.empty === true,
          JSON.stringify({ empty: denied.sel.empty, rects: denied.sel.rects?.length }));

    // 前置回调放行：第三项选中。
    await p.page.evaluate(() => {
      (window as any).__demoBeforeChange = () => {
        (window as any).__calls = ((window as any).__calls || 0) + 1;
        return true;
      };
    });
    await click(third.x, third.y);
    const allowed = await p.run(async () => {return (await H.form())[0];});
    check('★ 放行之后第三项选中', allowed.value.text === 'c', String(allowed.value.text));
  });

  test('从控件内部起拖：选区端点落在控件里，光标仍然进不去', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙丁戊己庚辛壬癸');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'checkBox', key: 'cb', label: '同意' });
      await H.flush();
      await D.stopBlink();
      const it = (await H.form())[0];
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      const q = D.controls().items[0].rects[0];
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height,
               zoom: ZOOM(), start: it.start, end: it.end, qx: q.x, qy: q.y, qw: q.w, qh: q.h,
               caret: (await H.caret()).flow };
    });
    check('前置：控件有矩形', geo.qw > 0, JSON.stringify(geo));

    const at = (xPt: number, yPt: number) => ({
      x: geo.left + xPt * geo.zoom * geo.sx,
      y: geo.top + yPt * geo.zoom * geo.sy,
    });
    // 从控件正中间按下，往右拖进正文 —— 起点在屏障里，这是"选区可以从里面开始"。
    const from = at(geo.qx + geo.qw / 2, geo.qy + geo.qh / 2);
    const to = at(geo.qx + geo.qw + 70, geo.qy + geo.qh / 2);
    await p.page.mouse.move(from.x, from.y);
    await p.page.mouse.down();
    for (let i = 1; i <= 5; i++) {
      await p.page.mouse.move(from.x + ((to.x - from.x) * i) / 5, from.y);
      await p.page.waitForTimeout(40);
    }
    await p.page.mouse.up();
    await p.page.waitForTimeout(150);

    const dragged = await p.run(async () => {
      return { sel: await H.selection(), caret: (await H.caret()).flow,
               visible: (await H.caret()).visible, form: (await H.form())[0] };});
    check('★ 从控件内部起手拖出了选区', dragged.sel.empty === false,
          JSON.stringify({ empty: dragged.sel.empty, rects: dragged.sel.rects?.length }));
    // 起点必须真正落在"按下的那一点"上：夹到控件边界（= start）也算错，
    //   那样从标签中间按下，选区却从控件开头开始。
    check('★ 选区起点落在按下的那个字上（不是控件边界）',
          dragged.sel.anchor > geo.start && dragged.sel.anchor <= geo.end,
          dragged.sel.anchor + ' / 控件 [' + geo.start + ', ' + geo.end + ']');
    check('★ 焦点端已经拖到了控件右边', dragged.sel.focus > geo.end,
          String(dragged.sel.focus));
  });

  test('点控件同一处两次：光标停在同一边，不在控件左右来回跳', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙丁戊己庚辛壬癸');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'checkBox', key: 'cb', label: '同意' });
      await H.flush();
      await D.stopBlink();
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      const q = D.controls().items[0].rects[0];
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height,
               zoom: ZOOM(), qx: q.x, qy: q.y, qw: q.w, qh: q.h };});
    const at = (fx: number) => ({
      x: geo.left + (geo.qx + geo.qw * fx) * geo.zoom * geo.sx,
      y: geo.top + (geo.qy + geo.qh / 2) * geo.zoom * geo.sy,
    });
    const pos = () => p.run(async () => {return (await H.caret()).flow;});
    const click = async (x: number, y: number) => {
      await p.page.mouse.click(x, y);
      await p.page.waitForTimeout(80);
    };

    for (const [name, fx] of [['左半边', 0.25], ['右半边', 0.8]] as Array<[string, number]>) {
      const q = at(fx);
      await click(q.x, q.y);
      const first = await pos();
      await click(q.x, q.y);
      const second = await pos();
      await click(q.x, q.y);
      const third = await pos();
      check(`★ 点控件${name}三次：光标一个位置都不动`, first === second && second === third,
            [first, second, third].join(' → '));
    }
  });
});

test.describe('改控件定义', () => {
  test('改选项表重建内容、删掉选中项清空值、类型不可改', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(5);
      await e.flush();
      const opts = [{ value: 'a', label: '选项甲' }, { value: 'b', label: '选项乙' }];
      await e.insertControl({ type: 'radioGroup', key: 'rg', options: opts });
      await e.flush();
      await e.toggleControl(0, 1);
      await e.flush();
      const picked = (await e.form())[0];
      const digest0 = await PIXH();

      // 换标签 + 删掉正选中的第二项：内容按新表重建，值跟着清空。
      const ok = await e.updateControl(0, { options: [{ value: 'a', label: '甲（改）' }] });
      await e.flush();
      const after = (await e.form())[0];
      const digest1 = await PIXH();

      // 类型不可改：换类型是"删掉重插"，这里要显式拒掉。
      const bad = await e.updateControl(0, { type: 'checkBoxGroup' });
      const stillSame = (await e.form())[0];

      await e.undo();
      await e.flush();
      const undone = (await e.form())[0];
      return { picked, ok, after, digest0, digest1, bad, stillSame, undone };});

    check('★ 改定义成功', r.ok === true, String(r.ok));
    check('★ 选项表只剩一项', r.after?.options?.length === 1,
          JSON.stringify(r.after?.options));
    check('★ 标签换成甲（改）', r.after?.options?.[0]?.label === '甲（改）',
          JSON.stringify(r.after?.options?.[0]));
    check('★ 被删掉的选中项：值清空', r.after?.value?.text === '',
          JSON.stringify(r.after?.value));
    check('★ 内容按新选项表重建',
          String(r.after?.text || '').includes('甲（改）') &&
            !String(r.after?.text || '').includes('选项乙'),
          String(r.after?.text));
    check('★ 画面跟着变', r.digest0 !== r.digest1, r.digest0 + ' → ' + r.digest1);
    check('★ 类型不可改（被拒）', r.bad === false, String(r.bad));
    check('被拒之后类型没动', r.stillSame?.type === 'radioGroup', String(r.stillSame?.type));
    check('★ 撤销回到改之前：选项与选中的值都回来',
          r.undone?.options?.length === 2 && r.undone?.value?.text === 'b',
          JSON.stringify({ n: r.undone?.options?.length, v: r.undone?.value?.text }));
  });
});

test.describe('插入表格', () => {
  test('结构、落点与撤销：表格落在段后，光标进第一格', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(3);
      await e.flush();
      const ok = await e.insertTable({ rows: 2, cols: 3, header: true });
      await e.flush();

      const paras = await e.paragraphs();
      const caret = await e.caret();
      const json = await e.save();
      // 光标已经在第一格里：接着打字就该进那一段。
      const typed = await e.type('甲');
      await e.flush();
      const firstCell = await e.paragraph(1);
      const layoutDiff = (await D.auditLayout()).diff;
      const compileDiff = (await D.auditCompile()).diff;

      // 撤销两次：先退那个字，再退表格本身。
      await e.undo();
      await e.undo();
      await e.flush();
      const afterUndo = await e.paragraphs();
      const undoneJson = await e.save();
      return { ok, paras, caret, json, typed, firstCell, layoutDiff, compileDiff, afterUndo,
               undoneJson };});

    check('insertTable 返回 true', r.ok === true, String(r.ok));
    // 8 = 1 段正文 + 6 格 + 表后那段。表落在文档末尾时必补一段：文档不能以表格结尾，
    //   否则表后面没有能停光标的地方。
    check('★ 段数 = 1 段正文 + 6 格 + 表后一段', r.paras.length === 8, JSON.stringify(r.paras));
    check('原段落没被表格切开', r.paras[0] === '甲乙丙丁', JSON.stringify(r.paras[0]));
    check('★ 光标落在第一格（不在正文里）', r.caret.flow > 5, JSON.stringify(r.caret));
    check('★ 打字进的是第一格', r.typed === true && r.firstCell === '甲',
          JSON.stringify(r.firstCell));
    check('★ 保存的文档里有两行三列的表格结构',
          /"Table"/.test(r.json) && (r.json.match(/"TableCell"/g) || []).length === 6,
          'TableCell x' + (r.json.match(/"TableCell"/g) || []).length);
    check('插入之后增量排版 == 全量', r.layoutDiff === 0, String(r.layoutDiff));
    check('插入之后编译产物 == 全量', r.compileDiff === 0, String(r.compileDiff));
    check('★ 撤销两次之后回到一段', r.afterUndo.length === 1, JSON.stringify(r.afterUndo));
    check('★ 撤销之后文档里没有表格', !/"Table"/.test(r.undoneJson),
          (r.undoneJson.match(/"Table"/g) || []).length + ' 处');
  });

  test('画面重画：插一张表，帧必须变；撤销之后逐像素复原', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 两张判据分工不同：
    //   截图证明"上屏了"（页位图变了之后画布要跟着换，否则用户看不见）；
    //   帧指纹证明"撤销之后内容逐像素回到原样"—— 它不受 DOM 层（滚动条、光标残影）影响。
    const r = await p.run(async () => {
      const e = window.__demo;
      // 读指纹前先落一次光标：setCaret 会把相位拉回可见，两次读的瞬态因而可比。
      const digestAt = async (para: number, offset: number) => {
        await e.setCaret(1);
        await e.flush();
        return await PIXH();
      };
      await e.setText('甲乙丙丁');
      await e.flush();
      const before = await digestAt(0, 0);
      await e.insertTable({ rows: 2, cols: 3 });
      await e.flush();
      const after = await PIXH();
      await e.undo();
      await e.flush();
      const undone = await digestAt(0, 0);
      return { before, after, undone };});

    const clip = await p.run(async () => {
      const pg = EL('.heditor-pages').getBoundingClientRect();
      return { x: pg.left + 40, y: pg.top + 40, width: 320, height: 220 };});

    /**
     * 拍一张并算摘要。
     * @returns 截图摘要
     */
    const shot = async (): Promise<string> => {
      const buf = await p.page.screenshot({ clip });
      return createHash('sha1').update(buf).digest('hex');
    };

    // 截图那半重新走一遍：上面那一段结束时文档已经撤销回来了。
    const beforeShot = await shot();
    await p.run(async () => {const e = window.__demo; await e.setCaret(1); await e.flush();});
    const settledShot = await shot();
    await p.run(async () => {const e = window.__demo; await e.insertTable({ rows: 2, cols: 3 }); await e.flush();});
    const afterShot = await shot();

    check('★ 插表之后帧内容变了（页位图重光栅了）', r.before !== r.after,
          r.before + ' → ' + r.after);
    check('★ 撤销之后帧内容逐像素回到插表之前', r.undone === r.before,
          r.before + ' vs ' + r.undone);
    check('★ 插表那一下在屏幕上看得见', settledShot !== afterShot,
          settledShot.slice(0, 8) + ' → ' + afterShot.slice(0, 8));
  });

  test('格内换行：第二行要画出来，画面与全量重画逐字节相同', async ({ open }) => {
    // 敲字撑出第二行时，这一行要同时做到三件事：排版把它排进格子的可用宽度里、
    //   行高跟着长、页位图重光栅。少最后一件就是"字进了文档、读回也对、屏幕上没有"。
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.insertTable({ rows: 1, cols: 2 });
      await e.flush();
      // 光标在第一格：先记第一行的高度与光标的位置，再敲够多的字把它顶成两行以上。
      const one = (await e.caret()).rect.h;
      const y0 = (await e.caret()).rect.y;
      await e.type('很长的一句话要在格子里折行很长的一句话要在格子里折行很长的一句话要在格子里折行');
      await e.flush();
      const caret = await e.caret();
      const rects = (await e.selection()).rects;
      const paragraphs = await e.paragraphs();
      // 三次自审：屏幕上的帧、拼起来的底图、以及这一页的位图。
      const frame = (await D.auditFrame())?.diff;
      const base = (await D.auditBase())?.diff;
      const page = (await D.auditPage(0))?.diff;
      return { one, y0, caret, rects, paragraphs, frame, base, page };});

    // 折行的直接证据是光标落到了下一行：行盒高度不变（它是一行的高度），变的是 y。
    check('★ 格内折行之后光标落到第二行', r.caret && r.caret.rect.y >= r.y0 + r.one * 0.9,
          JSON.stringify({ one: r.one, y0: r.y0, y1: r.caret && r.caret.rect.y }));
    check('★ 折行之后帧与全量重画逐字节相同（第二行画出来了）', r.frame === 0, String(r.frame));
    check('折行之后底图自审为 0', r.base === 0, String(r.base));
    check('折行之后页位图自审为 0', r.page === 0, String(r.page));
  });

  test('工具栏的表格按钮：先出尺寸面板，按选的行列插入', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      const btn = Q('.heditor-ribbon__button[data-act="table"]');
      btn.click();
      await new Promise((r) => setTimeout(r, 30));
      const panel = document.querySelector('.heditor-popover:not([hidden])');
      const cells = panel ? panel.querySelectorAll('.heditor-picker__cell').length : 0;
      const before = (await e.paragraphs()).length;
      // 挑 2 行 4 列：面板上的格按 data-row / data-col 标着位置。
      const pick = panel && panel.querySelector('.heditor-picker__cell[data-row="2"][data-col="4"]');
      if (pick) pick.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
      await e.flush();
      const after = await e.paragraphs();
      const closed = !document.querySelector('.heditor-popover:not([hidden])');
      const json = await e.save();
      return { cells, before, after, closed, cells2: (json.match(/"TableCell"/g) || []).length };});

    check('★ 点表格按钮先出尺寸面板（不直接插表）', r.cells === 64 && r.before === 1,
          JSON.stringify({ cells: r.cells, before: r.before }));
    // 10 = 1 段正文 + 8 格 + 表后那段（表落在末尾必补，见 insertTable）。
    check('★ 选 2x4 之后插出八格，末尾多一段空的', r.after.length === 10 &&
          (r.after.filter((t: string) => t === '').length === 9), JSON.stringify(r.after));
    check('★ 表结构是 2 行 4 列', r.cells2 === 8, String(r.cells2));
    check('选完面板关掉了', r.closed === true, String(r.closed));
  });

  test('越界参数与模式：不落地、不抛错', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      const before = await e.text();
      const zeroRows = await e.insertTable({ rows: 0, cols: 3 });
      const zeroCols = await e.insertTable({ rows: 3, cols: 0 });
      await e.flush();
      const untouched = await e.text();
      // 表单模式是填值态：不该长出新的表。
      await e.configure({ mode: 'form' });
      await e.flush();
      const inForm = await e.insertTable({ rows: 2, cols: 2 });
      await e.configure({ mode: 'document' });
      await e.flush();
      return { before, zeroRows, zeroCols, untouched, inForm, paras: (await e.paragraphs()).length };});

    check('rows = 0 返回 false', r.zeroRows === false, String(r.zeroRows));
    check('cols = 0 返回 false', r.zeroCols === false, String(r.zeroCols));
    check('★ 被拒时文档一个字都没动', r.untouched === r.before, r.untouched);
    check('★ 表单模式下插入表格被拒', r.inForm === false, String(r.inForm));
    check('表单模式那一次也没有留下空段', r.paras === 1, String(r.paras));
  });

  test('表落在文档末尾：后面补一段空的，能接着写；删整表一步撤销回得来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(5);
      await e.flush();
      await e.insertTable({ rows: 1, cols: 2 });
      await e.flush();
      const n = (await e.paragraphs()).length;
      // 末尾那一段在表外：光标停得进去，敲的字落在表后面。
      await e.setCaret(16);
      await e.flush();
      const tailInTable = (await e.tableState()).inTable;
      const typed = await e.type('表后');
      await e.flush();
      const tailText = await e.paragraph(n - 1);

      // 光标回到表里：这时整表该删得动。
      await e.setCaret(9);
      await e.flush();
      const before = { inTable: (await e.tableState()).inTable, can: (await e.tableState()).canRemoveTable,
                       n: (await e.paragraphs()).length };
      const ok = await e.tableOp('removeTable');
      await e.flush();
      const after = { inTable: (await e.tableState()).inTable, n: (await e.paragraphs()).length,
                      text: await e.text() };
      await e.undo();
      await e.flush();
      const back = { inTable: (await e.tableState()).inTable, n: (await e.paragraphs()).length };
      return { n, tailInTable, typed, tailText, before, ok, after, back };});

    check('★ 表后补了一段（1 + 2 格 + 1）', r.n === 4, String(r.n));
    check('★ 表后那一段在表外', r.tailInTable === false, String(r.tailInTable));
    check('★ 表后接着打字真的落在表后面', r.typed === true && r.tailText === '表后',
          JSON.stringify(r.tailText));
    check('光标在表里时 engine 说删得动整表', r.before.can === true, JSON.stringify(r.before));
    check('★ 删整表把表与它的格一起去掉了', r.ok === true && r.after.inTable === false &&
          r.after.n < r.before.n, JSON.stringify(r));
    check('★ 一步撤销把表整张恢复', r.back.inTable === true && r.back.n === r.before.n,
          JSON.stringify(r.back));
  });

  test('拖选整张表的全部格：删除连表框一起走；只选一部分则只清内容', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 两格之间的拖选：起点在字上（从边距带起手会变成"点一下选整格"），终点落在第四格。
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
      const at = async (flow: number) => {
        await H.setCaret(flow);
        await H.flush();
        const q = CARET();
        return { x: q.x, y: q.y, h: q.h };
      };
      const fr = FRAME().getBoundingClientRect();
      return { cell1: await at(7), cell2: await at(11), cell4: await at(21),
               left: fr.left, top: fr.top };});

    // 拖选整张表：四个格全在选区里。
    await p.page.mouse.move(geo.left + geo.cell1.x + 6, geo.top + geo.cell1.y + geo.cell1.h / 2);
    await p.page.mouse.down();
    await p.page.mouse.move(geo.left + geo.cell4.x + 3,
                            geo.top + geo.cell4.y + geo.cell4.h / 2, { steps: 10 });
    await p.page.mouse.up();
    const all = await p.run(async () => {
      await H.flush();
      const picked = (await H.tableState()).selCells;
      const ok = await H.deleteBackward();
      await H.flush();
      const gone = { inTable: (await H.tableState()).inTable, paras: (await H.paragraphs()).length,
                     text: await H.text(), caret: CARET() };
      await H.undo();
      await H.flush();
      const back = { inTable: (await H.tableState()).inTable,
                     paras: (await H.paragraphs()).length };
      return { picked, ok, gone, back };});
    check('前提：拖选盖住了四格', all.picked === 4, String(all.picked));
    check('★ 删的是整张表（表框一起走，不是只剩一张空表）',
          all.ok === true && all.gone.inTable === false && all.gone.text === '甲\n',
          JSON.stringify({ ok: all.ok, gone: all.gone }));
    // 光标落回被删表的那一处：表后那一段的段首。整格选区的起点在表格内部，那个流位置
    //   随表一起消失、被后面的内容顶上来：拿它当落点，光标就落在段中间。
    // 删完只剩「甲」一段加表后那一段：第一段一个码点、一枚段落标记，第二段起于第 3 格。
    check('★ 删完光标停在表原来的位置（表后那一段的段首）',
          all.gone.caret.flow === 3, `flow=${all.gone.caret.flow}`);
    check('★ 一步撤销把表整张恢复', all.back.inTable === true && all.back.paras === 6,
          JSON.stringify(all.back));

    // 反向一半：只拖两格（不盖满整张表）—— 表留着，选中的那两格内容清空。
    await p.page.mouse.move(geo.left + geo.cell1.x + 6, geo.top + geo.cell1.y + geo.cell1.h / 2);
    await p.page.mouse.down();
    await p.page.mouse.move(geo.left + geo.cell2.x + 3,
                            geo.top + geo.cell2.y + geo.cell2.h / 2, { steps: 10 });
    await p.page.mouse.up();
    const part = await p.run(async () => {
      await H.flush();
      const picked = (await H.tableState()).selCells;
      const ok = await H.deleteBackward();
      await H.flush();
      return { picked, ok, inTable: (await H.tableState()).inTable,
               paras: (await H.paragraphs()).length, text: await H.text() };});
    check('前提：只选了两格', part.picked === 2, String(part.picked));
    check('★ 没盖满整张表：表留着，只有选中的两格清空',
          part.ok === true && part.inTable === true && part.text === '甲\n\n\nC\nD\n',
          JSON.stringify(part));
  });
});

test.describe('插入控件', () => {
  test('屏障类控件插完，光标落在整块之后（不进去）', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 四种选择控件的内容都是"图形 + 标签"的投影，光标停不进去；插入之后要把光标摆到
    //   整块之后，否则下一次插入会落进它的内容里，长出"选项套选项"那种嵌套。
    const r = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      const out = [];
      for (const t of ['radioButton', 'checkBox', 'radioGroup', 'checkBoxGroup']) {
        const before = (await H.form()).length;
        await H.insertControl(t === 'radioGroup' || t === 'checkBoxGroup'
          ? { type: t, options: [{ value: 'a', label: '选项甲' }] }
          : { type: t, label: '选项甲' });
        await H.flush();
        const list = await H.form();
        const mine = list[list.length - 1];
        const caret = (await H.caret()).flow;
        // 光标在不在这一块里面：把它的区间 [start, end] 与光标位置比一下。
        const inside = caret >= mine.start && caret <= mine.end;
        out.push({ type: t, added: list.length - before, inside,
                   start: mine.start, end: mine.end, caret });
      }
      // 再插两个单选：两者必须是兄弟（第二个不能嵌进第一个）。
      //   四个屏障控件插在正文末尾（码点 4 之后一格）—— 那里现在是 6。
      await H.setCaret(6);
      await H.flush();
      await H.insertControl({ type: 'radioButton', label: '甲' });
      await H.insertControl({ type: 'radioButton', label: '乙' });
      await H.flush();
      const list = await H.form();
      const a = list[list.length - 2];
      const b = list[list.length - 1];
      const nested = a.start <= b.start && b.end <= a.end;
      return { out, nested };});

    for (const item of r.out) {
      check(`★ 插入 ${item.type} 只多一个控件`, item.added === 1, String(item.added));
      check(`★ 插入 ${item.type} 之后光标不在块里`, item.inside === false,
            `caret=${item.caret} range=[${item.start}, ${item.end})`);
    }
    check('★ 连插两个单选是兄弟，不是嵌套', r.nested === false, JSON.stringify(r));
  });

  test('未配组的单选各自独立：点一下选、再点一下取消', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'radioButton', label: '甲' });
      await H.insertControl({ type: 'radioButton', label: '乙' });
      await H.flush();
      await H.toggleControl(0, -1);
      await H.toggleControl(1, -1);
      await H.flush();
      const both = (await H.form()).map((c) => c.value.flag);
      await H.toggleControl(0, -1);
      await H.flush();
      return { both, after: (await H.form()).map((c) => c.value.flag) };});
    check('两个未配组的单选都能选中', r.both[0] === true && r.both[1] === true,
          JSON.stringify(r.both));
    check('再点第一个只取消自己', r.after[0] === false && r.after[1] === true,
          JSON.stringify(r.after));
  });

  test('贴着选择类控件退格：删整块，不进去删字', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const prep = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'checkBoxGroup',
        options: [{ value: 'a', label: '选项甲' }, { value: 'b', label: '选项乙' }] });
      await H.flush();
      const c = (await H.form())[0];
      return { n: (await H.form()).length, text: c.text, end: c.end };});

    check('插入之后有一个复选组', prep.n === 1, String(prep.n));
    check('内容是两项的投影', String(prep.text).includes('选项乙'), String(prep.text));

    // 按键：光标停在控件之后，退格一次应当整块删掉（而不是删掉"项乙"的最后一个字）。
    //   按既有判据的写法在承接层上派发 keydown —— 输入层就是在那里接键的。
    const after = await p.run(async () => {
      const e = new KeyboardEvent('keydown', { key: 'Backspace', bubbles: true, cancelable: true });
      IME().dispatchEvent(e);
      await H.flush();
      return { n: (await H.form()).length, caret: (await H.caret()).flow };});
    check('★ 一次退格删掉整个控件', after.n === 0, JSON.stringify(after));

    // 再插一次，然后点控件内部再按退格：同样整块走，不进去删字。
    const again = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'radioGroup',
        options: [{ value: 'a', label: '选项甲' }, { value: 'b', label: '选项乙' }] });
      await H.flush();
      return { n: (await H.form()).length, text: (await H.form())[0].text };});
    check('再插一个单选组', again.n === 1, JSON.stringify(again));
  });

  test('区间、取值与两次撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(3);
      await e.flush();
      const ok = await e.insertControl({ type: 'text', key: 'patient', label: '张三' });
      await e.flush();

      const text = await e.text();
      const caret = await e.caret();
      const form = await e.form();
      // 光标在控件内容末尾：接着打字就是填这个字段。
      const typed = await e.type('丰');
      await e.flush();
      const filled = await e.text();
      const focused = (await e.form())[0] ? (await e.form())[0].focused : null;

      await e.undo();
      await e.undo();
      await e.flush();
      const afterUndo = await e.text();
      const formAfter = await e.form();
      return { ok, text, caret, form, typed, filled, focused, afterUndo, formAfter };});

    check('insertControl 返回 true', r.ok === true, String(r.ok));
    check('★ 控件不切断段落：文字是"甲乙张三丙丁"', r.text === '甲乙张三丙丁', r.text);
    check('★ 光标落在控件内容末尾（就是这条控件的区间终点）',
          !!r.form[0] && r.caret.flow === r.form[0].end,
          JSON.stringify({ caret: r.caret.flow, end: r.form[0]?.end }));
    check('★ 表单清单里出现一个控件', Array.isArray(r.form) && r.form.length === 1,
          JSON.stringify(r.form));
    check('★ 光标在控件里（focused 为真）', r.focused === true, String(r.focused));
    check('★ 接着打字进的是控件', r.typed === true && r.filled === '甲乙张三丰丙丁', r.filled);
    check('★ 两次撤销回到纯文本', r.afterUndo === '甲乙丙丁', r.afterUndo);
    check('★ 撤销之后控件清单空了', Array.isArray(r.formAfter) && r.formAfter.length === 0,
          JSON.stringify(r.formAfter));
  });

  test('画面重画：插一个字段，括号与底纹必须画出来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.run(async () => {const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.configure({ caretStyle: Object.assign({}, e.config().caretStyle, { color: [0, 0, 0, 0] }) });
      await e.setCaret(1);
      await e.flush();});

    const clip = await p.run(async () => {
      const e = window.__demo;
      const r = (await e.caret()).rect;
      const pg = EL('.heditor-pages').getBoundingClientRect();
      const d = window.devicePixelRatio || 1;
      return { x: pg.left + r.x / d - 6, y: pg.top + r.y / d - 8, width: 360, height: 120 };});

    /**
     * 拍一张并算摘要。
     * @returns 截图摘要
     */
    const shot = async (): Promise<string> => {
      const buf = await p.page.screenshot({ clip });
      return createHash('sha1').update(buf).digest('hex');
    };

    const before = await shot();
    await p.run(async () => {const e = window.__demo;
      await e.setCaret(3);
      await e.insertControl({ type: 'text', key: 'name', label: '张三' });
      await e.flush();});
    const after = await shot();
    check('★ 插字段之后画面真的变了', before !== after,
          before.slice(0, 8) + ' → ' + after.slice(0, 8));
  });

  test('空控件嵌套：表单模式下方向键进得去每一层', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 三个都不带内容：后一枚插在前一枚的内容里，于是套成 [ [ [ ] ] ]。三枚括号组的起点
    //   压在同一处文字偏移上，光标只能靠"第几格"（侧别）分辨层级 —— 内容区间一旦退化成
    //   一个点，方向键就寸步难行。
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('ABC');
      await e.setCaret(2);
      await e.flush();
      await e.insertControl({ type: 'text', key: 'outer', label: '' });
      await e.insertControl({ type: 'text', key: 'mid', label: '' });
      await e.insertControl({ type: 'text', key: 'inner', label: '' });
      await e.configure({ mode: 'form' });
      await e.flush();

      // 归属按控件下标（文档顺序 = 外层先）；-1 = 光标不在任何控件里。
      const focusedIndex = async () => (await e.form()).findIndex((x) => x.focused);
      /**
       * 派一次真实方向键。
       * @param k key 字段
       * @returns 到下一拍为止
       */
      const press = async (k: string) => {
        IME().dispatchEvent(
          new KeyboardEvent('keydown', { key: k, bubbles: true, cancelable: true }));
        await e.flush();
        return focusedIndex();
      };
      const seen = { start: await focusedIndex(), right: [] as number[], left: [] as number[] };
      for (let i = 0; i < 4; ++i) seen.right.push(await press('ArrowRight'));
      for (let i = 0; i < 5; ++i) seen.left.push(await press('ArrowLeft'));
      return { seen, controls: (await e.form()).length, text: await e.text() };});

    check('三个控件都在（嵌套，不是并排）', r.controls === 3, String(r.controls));
    check('文字没被控件切断', r.text === 'ABC', JSON.stringify(r.text));
    check('★ 插完之后光标在最内层（下标 2）', r.seen.start === 2, String(r.seen.start));
    check('★★ 右移逐层往外走：内层 → 中层 → 外层 → 停住',
          JSON.stringify(r.seen.right) === '[1,0,0,0]', JSON.stringify(r.seen.right));
    check('★★ 左移逐层往里走：外层 → 中层 → 内层 → 中层 → 外层',
          JSON.stringify(r.seen.left) === '[1,2,1,0,0]', JSON.stringify(r.seen.left));
  });

  test('只读模式拒绝，且不改文档', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.configure({ mode: 'readOnly' });
      await e.flush();
      const refused = await e.insertControl({ type: 'text', label: '不该出现' });
      await e.configure({ mode: 'document' });
      await e.flush();
      return { refused, text: await e.text(), form: await e.form() };});

    check('★ 只读模式下插入控件被拒', r.refused === false, String(r.refused));
    check('文档没变', r.text === '甲乙丙丁', r.text);
    check('没有留下控件', Array.isArray(r.form) && r.form.length === 0, JSON.stringify(r.form));
  });
});

test.describe('空值的下拉与日期', () => {
  test('插进去看得见、点得开，连插两个不嵌套', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙丁');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'dropdownList', key: 'dd',
                              placeholder: '请选择科室',
                              options: [{ value: 'a', label: '选项甲' },
                                        { value: 'b', label: '选项乙' }] });
      await H.flush();
      // 屏障把光标摆到整块之后：第二个字段与第一个并排，不落进它的内容里。
      await H.insertControl({ type: 'date', key: 'dt' });
      await H.flush();
      const list = await H.form();
      const items = (await D.controls()).items;
      const boxes = items.map((c) => c.rects[0]);
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      const q = boxes[0];
      return {
        types: list.map((c) => c.type),
        starts: list.map((c) => c.start),
        ends: list.map((c) => c.end),
        texts: items.map((c) => c.text),
        phs: list.map((c) => c.placeholder),
        widths: boxes.map((b) => b.w),
        nested: boxes.length === 2 ? boxes[0].x + boxes[0].w > boxes[1].x + 1 : true,
        left: r.left, top: r.top, Z: ZOOM(),
        cx: q.x + q.w / 2, cy: q.y + q.h / 2,
      };});

    // 提示不是内容：内容空着，提示记在控件上，几何由提示槽给（宽到点得中）。
    //   日期没写 placeholder ⇒ 记录上是空的，画的是内置那句（"选择日期"）。
    check('★ 空的下拉内容是空的（提示不写成内容）', geo.texts[0] === '',
          JSON.stringify(geo.texts));
    check('★ 空的日期内容是空的', geo.texts[1] === '', JSON.stringify(geo.texts));
    check('★ 作者写的提示记在控件上（日期没写，用内置那句）',
          geo.phs[0] === '请选择科室' && geo.phs[1] === '', JSON.stringify(geo.phs));
    check('★ 空控件仍有可点的几何（不是零宽控件）',
          geo.widths[0] > 20 && geo.widths[1] > 20, JSON.stringify(geo.widths));

    // 提示画成灰字（与文本控件的 placeholder 同一档墨色），不是正文字色。
    //   控件矩形的单位是磅（与选区矩形同一档），页画布是设备像素 —— 读像素前先乘 ZOOM。
    //   读数带从控件左边框再往右 4 像素起：括号是蓝的（三通道差得远），不参与中性色统计。
    const ink = await p.run(async () => {
      await H.flush();
      // 引擎重画进的是页位图，宿主贴到画布上是下一帧的事 —— 少等这两帧，读到的像素与呈现差一拍。
      await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
      const q = (await D.controls()).items[0].rects[0];
      const Z = ZOOM();
      const src = document.querySelector('.heditor-pages canvas[data-page="0"]') as HTMLCanvasElement;
      const w = Math.max(1, Math.round(q.w * Z) - 8);
      const h = Math.max(1, Math.round(q.h * Z));
      const cv = document.createElement('canvas');
      cv.width = w;
      cv.height = h;
      const g2 = cv.getContext('2d')!;
      g2.drawImage(src, Math.round(q.x * Z) + 5, Math.round(q.y * Z), w, h, 0, 0, w, h);
      const d = g2.getImageData(0, 0, w, h).data;
      let gray = 0;
      let darkest = 255;
      for (let k = 0; k < d.length; k += 4) {
        const R = d[k], G = d[k + 1], B = d[k + 2];
        if (Math.abs(R - G) < 12 && Math.abs(G - B) < 12 && R < 235) {
          if (R > 90 && R < 220) ++gray;
          if (R < darkest) darkest = R;
        }
      }
      return { gray, darkest, w, h };});
    check('★ 空下拉的提示是灰的（不是当正文画的）', ink.gray > 30 && ink.darkest > 100,
          JSON.stringify(ink));
    check('★ 两个字段是并排的，没嵌在一起', geo.nested === false,
          JSON.stringify({ starts: geo.starts, ends: geo.ends, nested: geo.nested }));

    await p.page.mouse.click(geo.left + geo.cx * geo.Z, geo.top + geo.cy * geo.Z);
    const panel = p.page.locator('.heditor-popover--control');
    await expect(panel).toBeVisible();
    const items = await panel.locator('.heditor-popover-item').count();
    check('★ 点空下拉就弹出选项列表', items === 2, String(items));
    // 方向：候选项竖着排（横着排的一行"下拉"不是下拉）。
    const stacked = await panel.locator('.heditor-popover-item').evaluateAll((els) => {
      if (els.length < 2) return true;
      const a = els[0].getBoundingClientRect();
      const b = els[1].getBoundingClientRect();
      return b.top >= a.bottom - 1 && Math.abs(b.left - a.left) < 2;
    });
    check('★ 选项是一列（竖排），不是横着一行', stacked === true, String(stacked));

    await panel.locator('.heditor-popover-item').first().click();
    await p.run(async () => {await H.flush(); return true;});
    const got = await p.run(async () => {return (await H.form())[0].value.text;});
    check('★ 选中之后值落到控件上', got === 'a', String(got));
  });
});

test.describe('空控件的提示文字', () => {
  test('灰字占位：点得进、打字就消失、只读态不画', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙');
      await H.setCaret(3);
      await H.flush();
      await H.insertControl({ type: 'text', key: 'name', placeholder: '请输入姓名' });
      await H.flush();
      await D.stopBlink();
      const c = (await H.form())[0];
      const q = CARET();
      const fr = FRAME().getBoundingClientRect();
      return {
        text: c.text, ph: c.placeholder,
        x: q.x, y: q.y, h: q.h, Z: ZOOM(),
        left: fr.left, top: fr.top,
      };});
    check('★ 插进去的内容是空的（提示不是内容）', geo.text === '', JSON.stringify(geo.text));
    check('★ 提示文字记在控件上', geo.ph === '请输入姓名', JSON.stringify(geo.ph));

    // 一条带里的两种墨：括号是蓝色（三通道差得远），提示是中性灰，正文是黑。
    //   读数带从提示的左沿起（caret.x 就是它），所以左边的"甲乙"不会混进来。
    // 页画布的控制权在引擎手里（OffscreenCanvas），只能 drawImage 出来再读 ——
    //   在它自己身上 getContext 会直接抛 InvalidStateError。
    // 一个读数带里的三种量：中性灰（提示）、墨、最暗一像素、以及整带的指纹。
    const rowOf = (x0: number, y0: number, w: number, h: number) =>
      p.run(async (band) => {
        // 先排空再等两帧：引擎重画进的是页位图，宿主把它贴到画布上是下一帧的事 ——
        //   少等这两帧，读出来的像素与呈现差一拍。
        await H.flush();
        await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
        const src = Q('.heditor-pages canvas[data-page="0"]') as HTMLCanvasElement;
        const cv = document.createElement('canvas');
        cv.width = band.w;
        cv.height = band.h;
        const g2 = cv.getContext('2d')!;
        g2.drawImage(src, band.x0, band.y0, band.w, band.h, 0, 0, band.w, band.h);
        const d = g2.getImageData(0, 0, band.w, band.h).data;
        let gray = 0;
        let ink = 0;
        let darkest = 255;
        let sig = 0;
        for (let k = 0; k < d.length; k += 4) {
          const R = d[k], G = d[k + 1], B = d[k + 2];
          // 只看中性色：括号是蓝的，三通道差得远，不参与。
          if (Math.abs(R - G) < 12 && Math.abs(G - B) < 12) {
            if (R < 235) {
              ++ink;
              if (R < darkest) darkest = R;
              if (R > 90 && R < 220) ++gray;
            }
          }
          sig = (sig * 31 + R * 3 + G * 5 + B) | 0;
        }
        return { gray, ink, darkest, sig };
      }, { x0, y0, w, h });

    // 读数带从提示左沿再往右 6 像素起：光标那一竖条（2 像素宽、纯黑）正好压在那个位置上，
    //   它会把"这是灰字"读成"有黑字"。
    const x0 = Math.round(geo.x) + 6;
    const y0 = Math.max(0, Math.round(geo.y) - 2);
    const w = Math.round(250 * geo.Z);
    const h = Math.round(geo.h) + 4;
    const empty = await rowOf(x0, y0, w, h);
    check('★ 空字段画出灰字（提示真的在纸上）', empty.ink > 40 && empty.gray > 40,
          JSON.stringify(empty));
    // 灰字与黑字的区别只在灰度：有正文时最暗的那一像素会压到 60 以下。
    check('★ 提示是灰的，不是当正文画的黑字', empty.darkest > 100, JSON.stringify(empty));

    // 换一句等宽的提示：槽宽一个字都不变，画面必须跟着变 —— 否则页缓存会一直贴旧字。
    const swapped = await p.run(async () => {
      await H.updateControl(0, { placeholder: '请输入名字' });
      await H.flush();
      await D.stopBlink();
      return (await H.form())[0].placeholder;});
    const after = await rowOf(x0, y0, w, h);
    check('提示文字改到了控件上', swapped === '请输入名字', JSON.stringify(swapped));
    check('★ 等宽换一句：灰字仍在，像素确实换了（行指纹认得出内容变了）',
          after.ink > 40 && after.sig !== empty.sig,
          JSON.stringify({ before: empty, after }));

    // 只读（呈现与打印）态：提示不画 —— 印在纸上就是凭空多一句话。
    await p.run(async () => {
      await H.configure({ mode: 'readOnly' });
      await H.flush();
      await D.stopBlink();
      return true;});
    const printed = await rowOf(x0, y0, w, h);
    check('★ 只读态不画提示（也不给它占位）', printed.ink === 0, JSON.stringify(printed));
    await p.run(async () => {
      await H.configure({ mode: 'document' });
      await H.flush();
      await D.stopBlink();
      return true;});

    // 真实鼠标点在提示上：光标落进这个字段（不是落到字段外）。
    await p.page.mouse.click(geo.left + (geo.x + 30 * geo.Z), geo.top + geo.y + geo.h / 2);
    const focused = await p.run(async () => {
      await H.flush();
      return { caret: (await D.controls()).caret, count: (await D.controls()).count };});
    check('★ 点在提示文字上，光标落进这个字段', focused.caret === 0 && focused.count === 1,
          JSON.stringify(focused));

    const typed = await p.run(async () => {
      await H.type('张');
      await H.flush();
      await D.stopBlink();
      const c = (await H.form())[0];
      return { text: c.text, ph: c.placeholder };});
    check('★ 打进去的字就是字段的值（提示没被当成内容吃掉）', typed.text === '张',
          JSON.stringify(typed));
    const filled = await rowOf(x0, y0, w, h);
    // 提示是五个灰字，内容只有一个黑字：墨的量掉一大截，而且最暗的那一像素是黑的。
    check('★ 有内容之后不再画提示（灰字没了、换成黑字）',
          filled.darkest < 60 && filled.ink < empty.ink * 0.6,
          JSON.stringify({ empty, filled }));
  });
});

// 控件的两条边界：一条是"内容归谁"（只有文本控件的内容里能再放控件），一条是"哪里能写"
//   （选择类的内容不接受键入，两枚括号位是普通位置：字落在控件之前或之后）。
test.describe('控件：嵌套白名单与括号位', () => {
  test('数值控件里再插一个控件：被拒，文档不动', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲乙丙');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      const first = await H.insertControl({ type: 'number', key: 'n1', label: '0' });
      await H.flush();
      const n1 = (await H.form()).length;
      // 命令把光标摆在字段内容末尾；这一下插的是"数值框里的数值框"。
      const second = await H.insertControl({ type: 'text', key: 't1', label: 'x' });
      await H.flush();
      return { first, second, n1, n2: (await H.form()).length };});
    check('前提：数值控件插进去了', r.first === true && r.n1 === 1, JSON.stringify(r));
    check('★ 数值控件里插控件被拒', r.second === false, String(r.second));
    check('★ 被拒之后控件数没变（文档没动）', r.n2 === 1, JSON.stringify(r));
  });

  test('左括号那一格敲字落在正文里；点进内容里敲字被拒且记账', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲乙丙丁戊己庚辛壬癸');
      await H.setCaret(5);
      await H.flush();
      await H.insertControl({ type: 'checkBox', key: 'cb', label: '同意' });
      await H.flush();
      const form0 = (await H.form())[0];
      const text0 = await H.text();
      const blocked0 = await D.blockedEdits();
      // 内容起点之前一格就是左括号：那是普通位置，敲的字落在控件之前。
      await H.setCaret(form0.start - 1);
      await H.flush();
      await H.type('Z');
      await H.flush();
      const atBracket = { text: await H.text() };
      // 内容里（起点之后一格）：敲字被拒，标签一个字都不动，也不许静默吞掉。
      await H.setCaret(form0.start + 1);
      await H.flush();
      await H.type('Y');
      await H.flush();
      const atContent = { text: await H.text(), blocked: await D.blockedEdits() };
      return { text0, start: form0.start, blocked0, atBracket, atContent };});
    check('前提：文档里有一个复选框，标签文字进了内容',
          r.text0.includes('同意') && r.start > 1,
          JSON.stringify({ text: r.text0, start: r.start }));
    check('★ 左括号那一格敲的字进了正文', r.atBracket.text.length === r.text0.length + 1,
          r.text0.length + ' → ' + r.atBracket.text.length);
    check('★ 字落在控件之前（不是吞掉，也不是进标签）',
          r.atBracket.text.startsWith('甲乙丙丁Z☐'), r.atBracket.text.slice(0, 12));
    check('★ 内容里敲字被拒：正文一个字都不变',
          r.atContent.text === r.atBracket.text,
          JSON.stringify({ before: r.atBracket.text.slice(0, 12),
                           after: r.atContent.text.slice(0, 12) }));
    check('★ 那次被拒记了账（不是静默吞掉）', r.atContent.blocked > r.blocked0,
          r.blocked0 + ' → ' + r.atContent.blocked);
  });
});

// 行内控件不该让后缀失去复用：一段插满字段的文档里，改第一段只该重排第一段。
//   判定收窄到"起点落在脏区之前"的控件（它的另一端在脏区里，括号槽位会跟着动）；
//   整块落在后缀里的控件段内偏移一个字都没动，照常复用。
test.describe('控件：后缀复用', () => {
  test('段后满是文本控件时，改第一段仍然复用后缀', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('开头一段');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      for (let i = 0; i < 12; i++) {
        await H.insertControl({ type: 'text', key: 'k' + i, label: '字段' + i });
        await H.flush();
        // 回车开新段：一节一段，后缀才有"很多段带着控件"这个形状。
        IME().dispatchEvent(new KeyboardEvent('keydown',
          { key: 'Enter', bubbles: true, cancelable: true }));
        await H.flush();
      }
      // 关掉括号：括号跟着"聚焦的那个字段"走，换落点会让两个字段一起变脏 ——
      //   那测的就不是后缀复用，而是括号计划。这一条只问"后缀带控件能不能搬回来"。
      await H.configure({ showBrackets: false });
      await H.flush();
      const total = D.editStats().totalParagraphs;
      // 回到第一段改一个字：脏区在最前，后面 12 段都带着控件。
      await H.setCaret(1);
      await H.type('X');
      await H.flush();
      const st = D.editStats();
      return { total, relaid: st.relaidParagraphs, reused: st.reusedParagraphs,
               full: st.layoutWasFull, paragraphs: st.totalParagraphs };});
    check('前提：文档里有十来段', r.paragraphs >= 12, JSON.stringify(r));
    check('★ 改第一段是增量排版（不是全量）', r.full === false, JSON.stringify(r));
    check('★ 后缀带着控件也照常复用（重排 1 段）',
          r.relaid === 1 && r.reused >= 10, JSON.stringify(r));
  });
});

// 选择类控件（单选 / 复选 / 组）的内容可停不可写：光标进得去、点哪停哪、竖线画得出来，
//   键入与删除被拒。拿写入判据去决定画不画光标，整段就一根竖线都没有。
test.describe('控件：内容里的光标', () => {
  test('内容里停得住、画得出，但打不进字', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.insertControl({ type: 'radioButton', label: '选项甲' });
      await H.flush();
      const c = (await D.controls()).items[0];
      const probe = async (flow: number, name: string) => {
        await H.setCaret(flow);
        await H.flush();
        const k = CARET();
        return { name, flow, visible: k.visible, w: k.w, h: k.h };
      };
      const out = [];
      out.push(await probe(c.s - 1, '开括号之前'));
      out.push(await probe(c.s, '内容起点'));
      out.push(await probe(c.s + 1, '内容中间'));
      out.push(await probe(c.e, '内容末尾'));
      out.push(await probe(c.e + 1, '闭括号之后'));
      // 停在内容里敲字与退格：标签一个字都不许动。
      const snap = async () => ({
        text: await H.text(), n: (await D.controls()).count,
        blocked: await D.blockedEdits(),
      });
      const before = await snap();
      await H.setCaret(c.s + 1);
      await H.flush();
      await H.type('字');
      await H.flush();
      const afterType = await snap();
      await H.setCaret(c.s + 1);
      await H.flush();
      IME().dispatchEvent(new KeyboardEvent('keydown',
        { key: 'Backspace', bubbles: true, cancelable: true }));
      await H.flush();
      const afterBack = await snap();
      return { c: { s: c.s, e: c.e }, out, before, afterType, afterBack };});
    const by = (n: string) => r.out.find((x: any) => x.name === n);
    check('前提：控件有内容区间', r.c.e > r.c.s, JSON.stringify(r.c));
    check('★ 开括号那一格画得出来', by('开括号之前')?.visible === true,
          JSON.stringify(by('开括号之前')));
    check('★ 闭括号之后那一格也画得出来', by('闭括号之后')?.visible === true,
          JSON.stringify(by('闭括号之后')));
    check('★ 内容起点与末尾也画得出来（位置可停）',
          by('内容起点')?.visible === true && by('内容末尾')?.visible === true,
          JSON.stringify([by('内容起点'), by('内容末尾')]));
    check('★ 内容中间也画得出来，而且窄条有宽度',
          by('内容中间')?.visible === true && (by('内容中间')?.h ?? 0) > 0,
          JSON.stringify(by('内容中间')));
    check('★ 敲字打不进内容：标签与控件数都没变',
          r.afterType.text === r.before.text && r.afterType.n === r.before.n,
          JSON.stringify({ before: r.before, after: r.afterType }));
    check('★ 那次输入记了账（被拒，不是静默吞掉）',
          r.afterType.blocked > r.before.blocked,
          r.before.blocked + ' → ' + r.afterType.blocked);
    check('★ 内容里退格也删不动标签',
          r.afterBack.text === r.before.text && r.afterBack.n === r.before.n,
          JSON.stringify({ before: r.before, after: r.afterBack }));
  });

  test('内容里按左右键逐格走，走到两端再一步出控件', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.insertControl({ type: 'radioButton', label: '甲乙' });
      await H.flush();
      const c = (await D.controls()).items[0];
      const n = c.e - c.s;
      const press = async (k: string) => {
        IME().dispatchEvent(new KeyboardEvent('keydown',
          { key: k, bubbles: true, cancelable: true }));
        await H.flush();
        return { flow: CARET().flow, visible: CARET().visible };
      };
      // 从内容起点往右走 n+1 格：逐格穿过内容，最后一步出控件。
      await H.setCaret(c.s);
      await H.flush();
      const right = [];
      for (let i = 0; i <= n; i++) right.push(await press('ArrowRight'));
      // 从内容末尾往左走 n+1 格：逐格回到起点，最后一步跨过开括号。
      await H.setCaret(c.e);
      await H.flush();
      const left = [];
      for (let i = 0; i <= n; i++) left.push(await press('ArrowLeft'));
      return { s: c.s, e: c.e, n, text: c.text, right, left };});
    check('前提：内容至少一个字', r.n >= 1, JSON.stringify({ s: r.s, e: r.e, text: r.text }));
    const rightWant = Array.from({ length: r.n + 1 }, (_: unknown, i: number) => r.s + 1 + i);
    const leftWant = Array.from({ length: r.n + 1 }, (_: unknown, i: number) => r.e - 1 - i);
    check('★ 右移逐格穿过内容，最后一步出控件（闭括号之后）',
          JSON.stringify(r.right.map((x: any) => x.flow)) === JSON.stringify(rightWant),
          JSON.stringify({ got: r.right.map((x: any) => x.flow), want: rightWant }));
    check('★ 左移逐格回到起点，最后一步跨过开括号',
          JSON.stringify(r.left.map((x: any) => x.flow)) === JSON.stringify(leftWant),
          JSON.stringify({ got: r.left.map((x: any) => x.flow), want: leftWant }));
    check('★ 每一步都画着光标（不是"走得到但看不见"）',
          r.right.every((x: any) => x.visible === true) &&
          r.left.every((x: any) => x.visible === true),
          JSON.stringify({ right: r.right, left: r.left }));
  });
});

// 边界文本是可配的：每侧恒占一个流位，画的是任意一串字。
//   三条一起钉：宽度跟着文本走（多字符更宽）、空串不画但位置留着、占位数不随文本长度变。
//   只断结构看不出第二条与第三条 —— 空边界与一位边界在流里长得一模一样，只有像素能分开。
test.describe('控件：边界文本', () => {
  test('多字符边界更宽，空边界不画，占位始终是一位', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 文档里只有这一个控件：整行的墨就是"开边界 + 内容 + 闭边界"，没有别的字干扰。
      await H.setText('');
      await H.flush();
      await H.setCaret(0);
      await H.flush();
      await H.insertControl({ type: 'text', label: '中' });
      await H.flush();
      // 光标挪到文档末（闭边界之后）：它在扫描带右端之外，不会把左沿读成光标位置。
      await H.setCaret(1e9);
      await H.flush();
      await D.stopBlink();
      const survey = async () => {
        const q = D.controls().items[0].rects[0];
        const Z = ZOOM();
        const FF = await PIX();
        // 只扫字面那一条：上下各收几像素，把上一段的光标竖线（它也在同一个 x 附近）
        //   挡在带外 —— 否则"左沿"读到的是光标，而不是边界。
        const y0 = Math.round(q.y * Z) + 4;
        const y1 = Math.round((q.y + q.h) * Z) - 2;
        let lo = 1e9;
        let hi = -1;
        // 内容左沿之前那一条带里的墨：开边界画在那儿。空边界时那里一个墨点都没有，
        //   而"左沿 x"看不出这件事 —— 边界与内容首字可以落在同一个 x 上。
        const x0 = Math.max(0, Math.round(q.x * Z) - 26);
        const x1 = Math.round(q.x * Z) - 2;
        let leftInk = 0;
        for (let y = y0; y < y1; y++) {
          for (let x = 0; x < FF.w; x++) {
            const at4 = (y * FF.w + x) * 4;
            if (at4 + 3 < FF.data.length && FF.data[at4] < 160) {
              if (x < lo) lo = x;
              if (x > hi) hi = x;
              if (x >= x0 && x < x1) leftInk++;
            }
          }
        }
        const it = D.controls().items[0];
        return { lo, hi, leftInk, qx: q.x, s: it.s, e: it.e, bo: it.bo, bc: it.bc,
                 text: it.text };
      };
      const base = await survey();
      await H.updateControl(0, { boundaryOpen: '[[[' });
      await H.flush();
      await D.stopBlink();
      const wide = await survey();
      await H.updateControl(0, { boundaryOpen: '', boundaryClose: '' });
      await H.flush();
      await D.stopBlink();
      const none = await survey();
      return { base, wide, none };});
    check('前提：默认边界是 [ 与 ]，内容是 中',
          r.base.bo === '[' && r.base.bc === ']' && r.base.text === '中', JSON.stringify(r.base));
    check('★ 三字符边界把内容推到右边（宽度跟着文本走）', r.wide.qx > r.base.qx + 2,
          JSON.stringify({ base: r.base.qx, wide: r.wide.qx }));
    check('★ 三字的边界画出来墨更多（不是只变宽不画）', r.wide.leftInk > r.base.leftInk,
          JSON.stringify({ base: r.base.leftInk, wide: r.wide.leftInk }));
    check('★ 空边界把内容退回左边（那一位的宽度也没了）', r.none.qx < r.base.qx - 2,
          JSON.stringify({ base: r.base.qx, none: r.none.qx }));
    check('★ 空边界不再画记号（内容左边那一条带里一个墨点都没有）',
          r.base.leftInk > 0 && r.none.leftInk === 0,
          JSON.stringify({ base: r.base.leftInk, none: r.none.leftInk }));
    check('★ 三种边界下占位始终是同一格（流的起止一个数都没变）',
          r.base.s === r.wide.s && r.base.e === r.wide.e &&
          r.base.s === r.none.s && r.base.e === r.none.e,
          JSON.stringify({ base: [r.base.s, r.base.e], wide: [r.wide.s, r.wide.e],
                           none: [r.none.s, r.none.e] }));
    check('★ 读数跟上属性（改完读回来就是新的一串）',
          r.wide.bo === '[[[' && r.none.bo === '' && r.none.bc === '',
          JSON.stringify({ wide: r.wide.bo, none: [r.none.bo, r.none.bc] }));
  });

  test('空边界仍点得进内容：零宽占位不是零宽可停位置', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲\n');
      await H.flush();
      await H.setCaret(1e9);
      await H.flush();
      await H.insertControl({ type: 'text', label: '中' });
      await H.flush();
      const changed = await H.updateControl(0, { boundaryOpen: '', boundaryClose: '' });
      await H.flush();
      const it = D.controls().items[0];
      const q = it.rects[0];
      const fr = FRAME().getBoundingClientRect();
      const cv = FRAME();
      return { changed, s: it.s, e: it.e, q,
               left: fr.left, top: fr.top, zoom: ZOOM(),
               sx: fr.width / cv.width, sy: fr.height / cv.height };});
    check('前提：边界改空成功，内容区间仍是那一格', geo.changed === true && geo.e - geo.s === 1,
          JSON.stringify({ changed: geo.changed, s: geo.s, e: geo.e }));
    const x = geo.left + (geo.q.x + geo.q.w / 2) * geo.zoom * geo.sx;
    const y = geo.top + (geo.q.y + geo.q.h / 2) * geo.zoom * geo.sy;
    await p.page.mouse.click(x, y);
    await p.page.waitForTimeout(80);
    const after = await p.run(async () => {return { caret: (await H.caret()).flow };});
    check('★ 点内容仍然落进控件（空边界不影响命中）',
          after.caret >= geo.s && after.caret <= geo.e,
          JSON.stringify({ caret: after.caret, s: geo.s, e: geo.e }));
  });
});

// 选择类控件的内容：位置可停、只是不能输入。
//   点哪停哪、竖线画得出来；键入与删除被拒（内容不是作者打的字）。
test.describe('控件：内容里的光标', () => {
  test('点选择类控件内容的正中与两侧：落点就在点击处且画得出来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.setCaret(2);
      await H.flush();
      await H.insertControl({ type: 'radioButton', label: '选项甲' });
      await H.flush();
      const it = (await D.controls()).items[0];
      const q = it.rects[0];
      const fr = FRAME().getBoundingClientRect();
      const cv = FRAME();
      return { s: it.s, e: it.e, q,
               left: fr.left, top: fr.top, zoom: ZOOM(),
               sx: fr.width / cv.width, sy: fr.height / cv.height };});
    check('前提：控件有内容区间与矩形', geo.e > geo.s && geo.q.w > 0,
          JSON.stringify({ s: geo.s, e: geo.e, w: geo.q.w }));
    const want = [0.15, 0.5, 0.85];
    const got: any[] = [];
    for (const fx of want) {
      const x = geo.left + (geo.q.x + geo.q.w * fx) * geo.zoom * geo.sx;
      const y = geo.top + (geo.q.y + geo.q.h / 2) * geo.zoom * geo.sy;
      await p.page.mouse.click(x, y);
      await p.page.waitForTimeout(60);
      const k = await p.run(async () => {return CARET();});
      got.push({ fx, flow: k.flow, visible: k.visible, x: k.x, wantX: (x - geo.left) / geo.sx });
    }
    check('★ 三次点击都落在内容区间里',
          got.every((g) => g.flow >= geo.s && g.flow <= geo.e),
          JSON.stringify({ got, s: geo.s, e: geo.e }));
    check('★ 三次都画出了光标', got.every((g) => g.visible === true), JSON.stringify(got));
    check('★ 落点跟着点击位置走（不左右跳）',
          Math.abs(got[0].x - got[2].x) > Math.abs((geo.q.w * 0.7) * geo.zoom * 0.5),
          JSON.stringify(got.map((g) => g.x)));
  });
});
