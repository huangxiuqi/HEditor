// 查找替换：引擎给的命中位置、高亮覆盖层、定位与替换（含跨流一步撤销）。
//
// 位置不自己换算：命中的 from/to 是引擎给的流位置，可以直接交给 select 或与 selection
//   两端比对；页面像素读的是页画布（PIX），高亮是瞬态覆盖层，清掉之后必须逐像素还原。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('查找替换', () => {
  test('find：命中来自引擎，跨格式与大小写选项生效且不移动选区', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙甲乙');
      await e.flush();
      const beforeSel = await e.selection();
      const a = await e.find('甲');
      const afterSel = await e.selection();
      // 跨格式：给「乙丙」加粗后仍是一处连续命中（块流文本按码点拼，不看 run 边界）。
      await e.select(2, 4);
      await e.format({ bold: true });
      await e.flush();
      const b = await e.find('乙丙');
      // 空串清掉查找状态。
      const cleared = await e.find('');
      // 大小写：默认只折 ASCII；区分大小写时按原样比。
      await e.setText('xABy');
      await e.flush();
      const loose = await e.find('ab');
      const strict = await e.find('ab', { matchCase: true });
      const upper = await e.find('AB', { matchCase: true });
      return {
        beforeSel, afterSel, a, b, cleared, loose, strict, upper,
        text: await e.text(),
      };
    });
    check('find 返回两处「甲」，current 为 -1（还没有定位）',
      r.a.matches.length === 2 && r.a.current === -1, JSON.stringify(r.a));
    check('★ 命中槽位 / 流区间 / 页号来自引擎',
      r.a.matches[0].story === 0 && r.a.matches[0].from === 1 && r.a.matches[0].to === 2 &&
        r.a.matches[0].page === 0 && r.a.matches[1].from === 4 && r.a.matches[1].to === 5,
      JSON.stringify(r.a.matches));
    check('find 不移动选区', r.beforeSel.anchor === r.afterSel.anchor &&
      r.beforeSel.focus === r.afterSel.focus && r.afterSel.empty === true,
      JSON.stringify([r.beforeSel, r.afterSel]));
    check('★ 跨格式 run 的文本仍是一处命中（乙丙）',
      r.b.matches.length === 1 && r.b.matches[0].from === 2 && r.b.matches[0].to === 4,
      JSON.stringify(r.b.matches));
    check('空串清掉命中', r.cleared.matches.length === 0 && r.cleared.current === -1,
      JSON.stringify(r.cleared));
    check('★ 不区分大小写命中「AB」', r.loose.matches.length === 1 &&
      r.loose.matches[0].from === 2 && r.loose.matches[0].to === 4,
      JSON.stringify(r.loose.matches));
    check('★ 区分大小写时小写查询不命中', r.strict.matches.length === 0,
      JSON.stringify(r.strict.matches));
    check('区分大小写时原样查询命中', r.upper.matches.length === 1 &&
      r.upper.matches[0].from === 2 && r.upper.matches[0].to === 4,
      JSON.stringify(r.upper.matches));
  });

  test('边界：跨段 / 跨控件 / 跨原子 / 制表符不命中；控件内命中可替换且结构不变',
    async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙\n丙丁');
      await e.flush();
      const crossPara = (await e.find('乙丙')).matches.length;

      // 甲[乙]丙
      await e.setText('甲丙');
      await e.flush();
      await e.setCaret(2);
      await e.insertControl({ type: 'text', key: 'k', label: '乙' });
      await e.flush();
      const controlText = await e.text();
      const crossOpen = (await e.find('甲乙')).matches.length;
      const crossClose = (await e.find('乙丙')).matches.length;
      const inside = await e.find('乙');
      await e.findNext();
      const replaced = await e.replaceCurrent('丁');
      await e.flush();
      const afterText = await e.text();
      const afterForm = await e.form();

      // 行内原子（图片）：甲[图]乙，跨原子的候选不成立。
      await e.setText('甲乙');
      await e.flush();
      await e.setCaret(2);
      const data = new Uint8Array(8 * 8 * 4);
      for (let i = 0; i < data.length; i += 4) {
        data[i] = 200;
        data[i + 1] = 80;
        data[i + 2] = 80;
        data[i + 3] = 255;
      }
      await e.registerImage({ id: 'pic', width: 8, height: 8, data });
      await e.insertImage({ resourceId: 'pic', pxWidth: 8, pxHeight: 8 });
      await e.flush();
      const crossAtom = (await e.find('甲乙')).matches.length;
      const beforeAtom = (await e.find('甲')).matches.length;
      const afterAtom = (await e.find('乙')).matches.length;

      // 制表符：甲\t乙 不匹配，也不能被跨过。
      await e.setText('甲\t乙');
      await e.flush();
      const crossTab = (await e.find('甲乙')).matches.length;
      const tabOnly = (await e.find('\t')).matches.length;
      const y = (await e.find('乙')).matches.length;
      return {
        crossPara, controlText, crossOpen, crossClose, inside, replaced,
        afterText, afterForm, crossAtom, beforeAtom, afterAtom,
        crossTab, tabOnly, y,
      };
    });
    check('前提：控件内容进了段落文本', r.controlText === '甲乙丙', r.controlText);
    check('★ 跨段不命中', r.crossPara === 0, String(r.crossPara));
    check('★ 跨控件起始 / 结束边界的候选都不命中',
      r.crossOpen === 0 && r.crossClose === 0, String(r.crossOpen) + ' / ' + String(r.crossClose));
    check('控件内容自身命中一处', r.inside.matches.length === 1, JSON.stringify(r.inside));
    check('★ 控件内命中可替换：文字变成甲丁丙', r.replaced.replaced === true &&
      r.afterText === '甲丁丙', JSON.stringify([r.replaced.replaced, r.afterText]));
    check('★ 替换不破坏控件结构：仍是一个控件、内容为丁',
      r.afterForm.length === 1 && r.afterForm[0].text === '丁', JSON.stringify(r.afterForm));
    check('★ 跨行内原子的候选不命中；原子两侧文字各自可命中',
      r.crossAtom === 0 && r.beforeAtom === 1 && r.afterAtom === 1,
      JSON.stringify([r.crossAtom, r.beforeAtom, r.afterAtom]));
    check('★ 制表符不匹配也不被命中跨过',
      r.crossTab === 0 && r.tabOnly === 0 && r.y === 1,
      JSON.stringify([r.crossTab, r.tabOnly, r.y]));
  });

  test('findNext / findPrev：选中命中、绕回、切进页眉页脚', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲一甲');
      await e.flush();
      await e.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉甲' });
      await e.flush();
      await e.setHeaderFooter({ part: 'footer', variant: 'first', text: '页脚甲' });
      await e.flush();
      const res = await e.find('甲');
      const first = await e.findNext();
      const sel1 = await e.selection();
      const slot1 = await e.activeStorySlot();
      const second = await e.findNext();
      const sel2 = await e.selection();
      const slot2 = await e.activeStorySlot();
      const third = await e.findNext();
      const sel3 = await e.selection();
      const slot3 = await e.activeStorySlot();
      const fourth = await e.findNext();
      const sel4 = await e.selection();
      const slot4 = await e.activeStorySlot();
      const wrapped = await e.findNext();
      const wrapSel = await e.selection();
      const wrapSlot = await e.activeStorySlot();
      const back = await e.findPrev();
      const backSlot = await e.activeStorySlot();
      const cleared = await e.clearSearch();
      const empty = await e.findNext();
      return {
        res, first, sel1, slot1, second, sel2, slot2, third, sel3, slot3, fourth, sel4,
        slot4, wrapped, wrapSel, wrapSlot, back, backSlot, cleared, empty,
      };
    });
    check('★ 命中按正文 → 页眉 → 页脚排序，槽位 0 / 2 / 4',
      r.res.matches.length === 4 &&
        r.res.matches.map((m) => m.story).join(',') === '0,0,2,4',
      JSON.stringify(r.res.matches));
    check('页眉变更体的命中页给显示它的页（首页无页眉首页组时取页 0）',
      r.res.matches[2].page === 0 && r.res.matches[3].page === 0, JSON.stringify(r.res.matches));
    const selOk = (sel: { anchor: number; focus: number; empty: boolean }, m: { from: number; to: number }) =>
      sel.empty === false && sel.anchor === m.from && sel.focus === m.to;
    check('★ findNext 选中第一处（选区两端等于命中区间）',
      r.first.current === 0 && r.slot1 === 0 && selOk(r.sel1, r.res.matches[0]),
      JSON.stringify([r.first.current, r.slot1, r.sel1]));
    check('findNext 第二处仍在正文', r.second.current === 1 && r.slot2 === 0 &&
      selOk(r.sel2, r.res.matches[1]), JSON.stringify([r.second.current, r.slot2, r.sel2]));
    check('★ 第三处切到页眉流（槽位 2）并选中', r.third.current === 2 && r.slot3 === 2 &&
      selOk(r.sel3, r.res.matches[2]), JSON.stringify([r.third.current, r.slot3, r.sel3]));
    check('★ 第四处切到页脚流（槽位 4）并选中', r.fourth.current === 3 && r.slot4 === 4 &&
      selOk(r.sel4, r.res.matches[3]), JSON.stringify([r.fourth.current, r.slot4, r.sel4]));
    check('★ 越过末尾绕回第一处并回到正文', r.wrapped.current === 0 && r.wrapSlot === 0 &&
      selOk(r.wrapSel, r.res.matches[0]),
      JSON.stringify([r.wrapped.current, r.wrapSlot, r.wrapSel]));
    check('★ findPrev 从第一处绕到最后一处（页脚）', r.back.current === 3 && r.backSlot === 4,
      JSON.stringify([r.back.current, r.backSlot]));
    check('clearSearch 清掉状态与高亮，再 findNext 没有命中',
      r.cleared === true && r.empty.matches.length === 0 && r.empty.current === -1,
      JSON.stringify([r.cleared, r.empty]));
  });

  test('高亮：find 后在命中区出现黄色像素，clearSearch 后逐像素还原', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁戊己');
      await e.flush();
      await D.stopBlink();
      const before = await PIX();
      const found = await e.find('丙丁');
      await e.flush();
      const lit = await PIX();
      const cleared = await e.clearSearch();
      await e.flush();
      const after = await PIX();
      const yellow = (img: { w: number; data: Uint8ClampedArray }): number => {
        let n = 0;
        const d = img.data;
        for (let i = 0; i + 3 < d.length; i += 4) {
          if (d[i] > 235 && d[i + 1] > 195 && d[i + 2] < 220 && d[i] - d[i + 2] > 25 && d[i] >= d[i + 1]) ++n;
        }
        return n;
      };
      const diff = (a: { w: number; data: Uint8ClampedArray }, b: { w: number; data: Uint8ClampedArray }): number => {
        let n = 0;
        for (let i = 0; i + 3 < a.data.length; i += 4) {
          if (a.data[i] !== b.data[i] || a.data[i + 1] !== b.data[i + 1] || a.data[i + 2] !== b.data[i + 2]) ++n;
        }
        return n;
      };
      return {
        count: found.matches.length,
        beforeYellow: yellow(before),
        litYellow: yellow(lit),
        afterYellow: yellow(after),
        restored: diff(before, after),
        selected: (await e.selection()).empty,
        cleared,
      };
    });
    check('前提：一处命中，查找前没有黄色覆盖像素',
      r.count === 1 && r.beforeYellow === 0, JSON.stringify([r.count, r.beforeYellow]));
    check('★ 命中区域出现黄色高亮像素', r.litYellow > 30, String(r.litYellow));
    check('★ clearSearch 后画布逐像素回到查找前',
      r.cleared === true && r.afterYellow === 0 && r.restored === 0,
      JSON.stringify([r.cleared, r.afterYellow, r.restored]));
  });

  test('替换当前：换行折段、一步撤销与表单拒绝', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲X乙');
      await e.flush();
      await e.find('X');
      await e.findNext();
      const replaced = await e.replaceCurrent('A\nB');
      await e.flush();
      const paras = await e.paragraphs();
      await e.undo();
      await e.flush();
      const undone = await e.paragraphs();

      // 只读控件在表单模式里被拒：当前替换 false、全部替换 0、文字与结构不动。
      await e.setText('甲丙');
      await e.flush();
      await e.setCaret(2);
      await e.insertControl({ type: 'text', key: 'ro', label: '乙', readonly: true });
      await e.flush();
      await e.configure({ mode: 'form' });
      await e.flush();
      await e.find('乙');
      const nav = await e.findNext();
      const blocked = await e.replaceCurrent('丁');
      await e.flush();
      const blockedText = await e.text();
      const allBlocked = await e.replaceAll('丁');
      await e.flush();
      const afterAll = await e.text();
      return {
        replaced, paras, undone, nav, blocked, blockedText, allBlocked, afterAll,
      };
    });
    check('★ 替换当前返回 replaced=true，替换后同词不再命中',
      r.replaced.replaced === true && r.replaced.matches.length === 0 &&
        r.replaced.current === -1, JSON.stringify(r.replaced));
    check('★ 替换文本里的换行折成两段', r.paras.length === 2 && r.paras[0] === '甲A' &&
      r.paras[1] === 'B乙', JSON.stringify(r.paras));
    check('★ 一次撤销回到原文', r.undone.length === 1 && r.undone[0] === '甲X乙',
      JSON.stringify(r.undone));
    check('前提：表单模式里命中可定位', r.nav.matches.length === 1 && r.nav.current === 0,
      JSON.stringify(r.nav));
    check('★ 只读控件里的命中替换被拒、文档不动',
      r.blocked.replaced === false && r.blockedText === '甲乙丙',
      JSON.stringify([r.blocked.replaced, r.blockedText]));
    check('★ 全部替换跳过只读命中（0 处，文档不动）',
      r.allBlocked === 0 && r.afterAll === '甲乙丙',
      JSON.stringify([r.allBlocked, r.afterAll]));
  });

  test('页眉内替换当前：切流后替换命中、正文不动、一步撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('正文');
      await e.flush();
      await e.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉甲' });
      await e.flush();
      await e.find('甲');
      const nav = await e.findNext();
      const slot = await e.activeStorySlot();
      const replaced = await e.replaceCurrent('乙');
      await e.flush();
      const after = {
        slot: await e.activeStorySlot(),
        body: await e.text(),
        hf: (await e.headerFooter()).headers[1].text,
      };
      await e.undo();
      await e.flush();
      const undone = {
        slot: await e.activeStorySlot(),
        body: await e.text(),
        hf: (await e.headerFooter()).headers[1].text,
      };
      return { nav, slot, replaced, after, undone };
    });
    check('前提：findNext 切进页眉（槽位 2）', r.nav.current === 0 && r.slot === 2,
      JSON.stringify([r.nav.current, r.slot]));
    check('★ 页眉内替换命中：仍在页眉流，页眉内容换掉、正文不动',
      r.replaced.replaced === true && r.after.slot === 2 && r.after.body === '正文' &&
        r.after.hf === '页眉乙', JSON.stringify(r.after));
    check('★ 一步撤销把页眉内容退回来', r.undone.body === '正文' && r.undone.hf === '页眉甲',
      JSON.stringify(r.undone));
  });

  test('全部替换：正文 + 表格格一次替换（含换行）且一步撤销', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('正文甲');
      await e.flush();
      await e.setCaret(4);
      await e.insertTable({ rows: 1, cols: 2, header: false });
      await e.flush();
      await e.type('格甲');
      await e.flush();
      const before = { paras: await e.paragraphs(), tables: await D.auditTables() };
      const found = await e.find('甲');
      const n = await e.replaceAll('乙\n丙');
      await e.flush();
      const after = {
        paras: await e.paragraphs(), tables: await D.auditTables(), text: await e.text(),
      };
      await e.undo();
      await e.flush();
      const undone = {
        paras: await e.paragraphs(), tables: await D.auditTables(), text: await e.text(),
      };
      return { before, found, n, after, undone };
    });
    check('前提：两处命中（正文一段 + 格内一段）', r.found.matches.length === 2,
      JSON.stringify(r.found.matches));
    check('前提：一张 1x2 的表（两格）', r.before.tables.cells === 2,
      JSON.stringify(r.before.tables));
    check('★ 全部替换两处', r.n === 2, String(r.n));
    check('★ 换行折段：段数按两处各加一段', r.after.paras.length === r.before.paras.length + 2,
      r.before.paras.length + ' -> ' + r.after.paras.length + ' ' + JSON.stringify(r.after.paras));
    check('★ 表格结构不变（格数 / 自审仍干净）',
      r.after.tables.cells === 2 && r.after.tables.diff === 0 &&
        r.after.tables.overlap === 0 && r.after.tables.noMark === 0,
      JSON.stringify(r.after.tables));
    check('替换后没有残留「甲」', r.after.text.indexOf('甲') < 0, r.after.text);
    check('★ 一次撤销把两处（含换行段）都退回来',
      r.undone.text === r.before.paras.join('\n') &&
        r.undone.paras.length === r.before.paras.length && r.undone.tables.cells === 2,
      JSON.stringify(r.undone));
  });

  test('全部替换跨流：正文 + 页眉一次替换，一步撤销全部回来', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('正文甲');
      await e.flush();
      await e.setHeaderFooter({ part: 'header', variant: 'odd', text: '页眉甲' });
      await e.flush();
      const found = await e.find('甲');
      const n = await e.replaceAll('乙');
      await e.flush();
      const after = { body: await e.text(), hf: (await e.headerFooter()).headers[1].text };
      await e.undo();
      await e.flush();
      const undone = { body: await e.text(), hf: (await e.headerFooter()).headers[1].text };
      return { found, n, after, undone };
    });
    check('前提：正文与页眉各一处命中（槽位 0 与 2）',
      r.found.matches.length === 2 && r.found.matches[0].story === 0 &&
        r.found.matches[1].story === 2, JSON.stringify(r.found.matches));
    check('★ 跨流全部替换 2 处', r.n === 2 && r.after.body === '正文乙' &&
      r.after.hf === '页眉乙', JSON.stringify(r));
    check('★ 一次撤销把正文与页眉一起退回来',
      r.undone.body === '正文甲' && r.undone.hf === '页眉甲', JSON.stringify(r.undone));
  });
});
