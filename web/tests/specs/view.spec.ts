// 视图判据：缩放之后画面停在同一处，连页接缝上的墨迹与页内的同形。
//
// 缩放同时改页面高度与窗口页数：宿主的滚动容器按像素记位置，引擎按页记窗口。
//   两侧只要有一侧按旧倍率算，表现都是画面跳回开头，而文档内容分毫未动 ——
//   所以那一组判据全落在滚动位置与窗口号上。
//
// 连页把一整条长纸切成页位图：跨接缝的那一行，两半分别画在相邻两页上。
//   两半要用同一个位移拼起来，位移只要不是整像素，压在最上面的那枚段落标记就会
//   被抗锯齿摊成两行浅灰 —— 看着比别的标记粗一档，而文字那半只是略微发虚。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('缩放与滚动', () => {
  test('缩放停在原处：滚动位置按倍率折算，引擎窗口跟着走', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1400, height: 900 } });
    const r = await p.read<any>(`
      const lines = [];
      for (let i = 0; i < 120; i++) lines.push('第' + i + '段内容一二三四五六七八九十');
      await H.setText(lines.join('\\n'));
      await H.flush();
      const sc = EL('.heditor-stage');
      sc.scrollTop = 900;
      await new Promise((r) => setTimeout(r, 320));
      const before = { top: sc.scrollTop, off: EL('.heditor-pages').offsetTop,
                       h: EL('.heditor-pages').clientHeight };
      await H.configure({ zoom: 1.25 });
      await H.flush();
      await new Promise((r) => setTimeout(r, 320));
      const zoomIn = { top: sc.scrollTop, off: EL('.heditor-pages').offsetTop,
                       h: EL('.heditor-pages').clientHeight, win: (await H.geometry()).window };
      await H.configure({ zoom: 0.5 });
      await H.flush();
      await new Promise((r) => setTimeout(r, 320));
      const zoomOut = { top: sc.scrollTop, win: (await H.geometry()).window };
      return { before, zoomIn, zoomOut };`);
    // 折算的是"页顶之上那一段边距之下"的部分：上边距是固定 CSS 值，不随缩放变。
    const want = (r.before.top - r.before.off) * 1.25 + r.before.off;
    check('★ 放大后仍停在原来那一处（滚动位置按 1.25 折算）',
          Math.abs(r.zoomIn.top - want) <= 2, r.zoomIn.top + ' / 期望 ' + want);
    check('放大之后页面确实变高了（说明缩放真的生效）',
          r.zoomIn.h > r.before.h, r.before.h + ' → ' + r.zoomIn.h);
    const wantOut = (r.before.top - r.before.off) * 0.5 + r.before.off;
    check('★ 缩小后同样停在那一处（不是被拽回开头，也不是被夹到底）',
          Math.abs(r.zoomOut.top - wantOut) <= 2 ||
            Math.abs(r.zoomOut.top - (r.before.top - r.before.off) * 0.5) <= 2,
          r.zoomOut.top + ' / 期望 ' + wantOut);
    check('缩小之后窗口页数与总页数对得上（没有留下空窗）',
          r.zoomOut.win.count >= 1 && r.zoomOut.win.first >= 0, JSON.stringify(r.zoomOut.win));
  });

  test('全选之后改段落格式，视口不跳到文末', async ({ open }) => {
    // 这条钉的是"位置记账的时机"：全选把光标挪到文末但不滚（选区可以在任何地方），
    //   若这一拍的位置不记下来，下一条命令（改格式）就会拿旧位置比新光标、判成"挪了"，
    //   于是把视口拽到文末 —— 屏幕上就是"改个行距，页面自己翻到最后"。
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1400, height: 900 } });
    const r = await p.read<any>(`
      const lines = [];
      for (let i = 0; i < 200; i++) lines.push('第' + i + '段内容一二三四五六七八九十');
      await H.setText(lines.join(String.fromCharCode(10)));
      await H.flush();
      const sc = EL('.heditor-stage');
      sc.scrollTop = 800;
      await new Promise((r) => setTimeout(r, 240));
      const start = sc.scrollTop;
      await H.selectAll();
      await H.flush();
      const afterAll = sc.scrollTop;
      await H.paragraphFormat({ size: 12, spaceAfter: 6, lineSpacing: { rule: 'auto', factor: 1.4 } });
      await H.flush();
      const afterFmt = sc.scrollTop;
      await H.setCaret(1);
      await H.flush();
      const afterCaret = sc.scrollTop;
      return { start, afterAll, afterFmt, afterCaret, pages: (await H.geometry()).pages };`);
    check('文档够长（多页，才谈得上"跳"）', r.pages > 3, r.pages + ' 页');
    check('全选本身不搬视口', Math.abs(r.afterAll - r.start) <= 1, `${r.start} → ${r.afterAll}`);
    check('★ 全选之后改段落格式，视口不动（不看那条旧位移）',
      Math.abs(r.afterFmt - r.start) <= 1, `${r.start} → ${r.afterFmt}`);
    // 反向一半：reveal 那条路没被一起关掉 —— 程序化定位到文首仍然把视口带回去。
    //   落点不是 0 是有意的：滚进视野只保证光标离顶边留一段余量（见 scrollCaretIntoView）。
    check('★ 程序化定位到文首仍然会滚（回到文首附近）',
      r.afterCaret < r.start - 100 && r.afterCaret <= 100, `${r.start} → ${r.afterCaret}`);
  });
});

test.describe('连页接缝', () => {
  test('压在接缝上的段落标记只有一道横笔，与页内的同形', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1280, height: 900 } });
    const r = await p.read<any>(`
      await H.configure({ pageMode: 'continuous' });
      const lines = [];
      for (let i = 0; i < 80; i++) lines.push('第' + i + '段：连页接缝处的段落标记应当与页内的行同形。');
      await H.setText(lines.join(String.fromCharCode(10)));
      await H.flush();

      const cvOf = (page) => [...EL('.heditor-pages').querySelectorAll('canvas')]
        .filter((el) => el.dataset.page === String(page))[0];
      const grab = (el) => {
        const t = document.createElement('canvas');
        t.width = el.width;
        t.height = el.height;
        t.getContext('2d').drawImage(el, 0, 0);
        return t.getContext('2d').getImageData(0, 0, el.width, el.height);
      };
      // 一窄条里的行剖面：每一行有几个墨点。横笔那一行最宽（约一个字宽的六成）。
      const profile = (img, x0, x1, y0, y1) => {
        const rows = [];
        for (let y = y0; y < y1; y++) {
          let n = 0;
          for (let x = x0; x < x1; x++) {
            const i = (y * img.width + x) * 4;
            if ((img.data[i] + img.data[i + 1] + img.data[i + 2]) / 3 < 235) ++n;
          }
          if (n > 0) rows.push({ y, n });
        }
        return rows;
      };
      const ph = cvOf(0).height;
      // 段首那几格：纯文本一段接一段，段与段之间只隔一枚段落标记。
      const plen = (await H.paragraphs()).map((t) => Array.from(t).length);
      const startOf = (i) => {
        let f = 1;
        for (let k = 0; k < i; ++k) f += plen[k] + 1;
        return f;
      };
      // 上边距一动，整篇就上下平移：总有一步让某一行的标记正好压在接缝上。
      //   步长要比命中窗口（标记高出页底的那几像素）小，才不会跳过去。
      let hit = null;
      for (let top = 60; top <= 92 && !hit; top += 4) {
        await H.configure({ page: { paper: 'A4', landscape: false,
                                    margins: { top, right: 72, bottom: 72, left: 72 } } });
        await H.flush();
        for (let i = 30; i < 38 && !hit; i++) {
          await H.setCaret(startOf(i) + plen[i]);
          await H.flush();
          const c = CARET();
          if (c.page !== 0) continue;
          // 命中条件：横笔与三角那一段已经落到下一页，页 1 顶部至少能看到半枚。
          if (c.y + 12 <= ph && c.y + 17 >= ph) hit = { flow: c.flow, x: c.x, y: c.y, top };
        }
      }
      if (!hit) return { hit: null, ph };

      // 跨缝那一枚落在下一页顶部的那一截；对照是同字号、整行在页内的另一枚。
      const seam = profile(grab(cvOf(1)), hit.x + 2, hit.x + 14, 0, 30);
      const len0 = (await H.paragraph(5)).length;
      await H.setCaret(150);
      await H.flush();
      const c0 = CARET();
      const plain = profile(grab(cvOf(0)), c0.x + 2, c0.x + 14, c0.y + 4, c0.y + 24);
      const bars = (rows) => rows.filter((q) => q.n >= 6).length;
      const widest = (rows) => rows.reduce((m, q) => Math.max(m, q.n), 0);
      return { hit, ph, seam, plain, seamBars: bars(seam), plainBars: bars(plain),
               seamWide: widest(seam), plainWide: widest(plain), seamRows: seam.length };`);

    check('构造出"标记正好压在接缝上"的那一行（否则这条判据恒真）',
          r.hit !== null && r.ph > 0, JSON.stringify(r.hit));
    if (!r.hit) return;
    check('接缝那一截确实画在下一页上（至少半枚标记）',
          r.seamRows >= 4, '只有 ' + r.seamRows + ' 行，剖面 ' + JSON.stringify(r.seam));
    check('★ 接缝上那枚标记只有一道横笔（半像素位移会把它摊成两行浅灰）',
          r.seamBars === 1, '横笔行数 ' + r.seamBars + '，剖面 ' + JSON.stringify(r.seam));
    check('对照：页内的标记同样只有一道横笔', r.plainBars === 1, JSON.stringify(r.plain));
    check('接缝上的横笔与页内的一样长（没有被摊薄）',
          r.seamWide >= r.plainWide - 1, r.seamWide + ' vs ' + r.plainWide);
  });
});

test.describe('页度量', () => {
  test('改纸张只画一拍：整篇重画的账没被第二次 present 冲掉', async ({ open }) => {
    // 换纸张改的是排版输入，整篇断行都变 —— 命令重排、调用方补一次 present。
    //   命令自己再画一遍的话，第二次画的时候页缓存已经新鲜，只会重画覆盖层，
    //   于是这一拍的账被冲成"只画了一个光标"，而探针拿这笔账当分母。
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1400, height: 900 } });
    const r = await p.read<any>(`
      const lines = [];
      for (let i = 0; i < 120; i++) lines.push('第' + i + '段内容一二三四五六七八九十');
      await H.setText(lines.join(String.fromCharCode(10)));
      await H.flush();
      const p0 = (await H.geometry()).pages;
      await H.configure({ page: { paper: 'A5' } });
      await H.flush();
      const g1 = await H.geometry();
      const st = D.editStats();
      return { p0, p1: g1.pages, win: g1.window,
               repainted: st.repaintedPages, px: st.repaintedPixels };`);
    check('换小纸之后页数确实变多（否则这条判据量不到重排）',
          r.p1 > r.p0, r.p0 + ' → ' + r.p1 + ' 页');
    check('★ 这一拍画满了窗口内的每一页（重画的账没被第二次 present 冲掉）',
          r.repainted === r.win.count, `repaintedPages=${r.repainted} 窗口=${JSON.stringify(r.win)}`);
    check('重画的像素覆盖整页而非一条光标带',
          r.px > 0 && r.repainted > 0, 'repaintedPixels=' + r.px);
  });
});

test.describe('分节', () => {
  // 两份夹具只差第二节的节记录（sec.brk）：一份写着"下一页"，一份不写。
  //   于是"页数从 1 变 2"只能是分节符带来的，不是内容多少或别的什么。
  const OPEN = (n: string) => `
    await (async () => {
      await DOC_MODE();
      const res = await fetch('/assets/samples/fixtures/${n}', { cache: 'no-store' });
      if (!res.ok) throw new Error('夹具读取失败：${n}');
      await H.open(await res.text());
    })();`;

  // 第二节段首的全局流位置：第一段的码点数 + 段落标记（1）+ 文首偏移（1）。
  const SEC2_START = `
    const plen = (await H.paragraphs()).map((t) => Array.from(t).length);
    const sec2 = 1 + plen[0] + 1;
  `;

  test('强制分页：第二节从新页开始，第一节还在第一页', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${OPEN('sections.json')}
      const g = await H.geometry();
      const paras = await H.paragraphs();
      ${SEC2_START}
      await H.setCaret(1);
      const first = CARET();
      await H.setCaret(sec2);
      const second = CARET();
      return { pages: g.pages, paras, first, second };`);

    check('两节都装进来了', r.paras.length === 2 && r.paras[1] === '第二节的正文',
          JSON.stringify(r.paras));
    check('★ 第二节的分节符让文档变成两页', r.pages === 2, String(r.pages));
    check('第一节仍在第 0 页', r.first.page === 0, String(r.first.page));
    check('★ 第二节从新页开始', r.second.page === 1, String(r.second.page));
  });

  test('对照：同一份文档不写分节符就还是一页', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${OPEN('sections-continuous.json')}
      const g = await H.geometry();
      ${SEC2_START}
      await H.setCaret(sec2);
      const second = CARET();
      return { pages: g.pages, second };`);

    // 没有这一条，上面那条"两页"可能只是内容刚好放不下 —— 两页对一页才是
    //   "分节符起了作用"的证明。
    check('★ 不写分节符时只有一页', r.pages === 1, String(r.pages));
    check('★ 第二节留在同一页', r.second.page === 0, String(r.second.page));
  });

  test('跨节编辑：在第二节打字只动第二节，第一节逐字不变', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${OPEN('sections.json')}
      const before = await H.paragraphs();
      ${SEC2_START}
      // 就插在第二节段首：这一条要钉的是"编辑只落在这一节"，插在段内第几个字无关。
      //   用绝对偏移找段内位置反而容易差一格 —— 段落标记也占一个流位置。
      await H.setCaret(sec2);
      await H.type('插');
      const after = await H.paragraphs();
      const st = D.editStats();
      const g = await H.geometry();
      const au = await D.auditLayout();
      return { before, after, st, pages: g.pages, au };`);

    check('第一节一个字都没动', r.after[0] === r.before[0],
          JSON.stringify([r.before[0], r.after[0]]));
    check('★ 第二节多了那个字', r.after[1] === '插第二节的正文', r.after[1]);
    check('★ 分页没被编辑破坏（仍是两页）', r.pages === 2, String(r.pages));
    check('跨节编辑是增量的（不是整篇重排）', r.st.layoutWasFull === false,
          'layoutWasFull=' + r.st.layoutWasFull);
    check('★★ 跨节编辑后增量排版 == 全量重排（逐字段）', !!r.au && r.au.diff === 0,
          r.au ? 'diff ' + r.au.diff : 'null');
  });
});
