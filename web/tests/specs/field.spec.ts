// 域判据：页眉页脚里的页码 / 总页数 / 打印日期 / 文档属性，求值写缓存、按页绘制与撤销。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('域', () => {
  test('页脚域：页码与总页数按页求值、按页画出不同内容、一次撤销只退插入', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 双击页眉/页脚进入那条流并把光标推到段末。双击的第二击在 enterStoryAt 之后还要
      //   再选词：进流先落地，选词晚一拍回来；不等选词落定就 setCaret，晚到的选区会把
      //   光标盖回词上，接着插入域就落在选区起点（词首）。
      const enterStory = async (slot: number, x: number, y: number): Promise<void> => {
        await clickAtPt(x, y);
        await clickAtPt(x, y);
        await until(async () => (await H.activeStorySlot()) === slot, 2000);
        await until(() => !SEL().empty, 400);
        await H.setCaret(9999);
        await H.flush();
      };
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '页脚' });
      await H.flush();
      // 双击页脚区域进入页脚编辑，光标推到段末再插两枚域。
      await enterStory(5, 200, heightPt - 20);
      const numOk = await H.insertField('pageNumber');
      await H.flush();
      const cntOk = await H.insertField('pageCount');
      await H.flush();
      // 插入域后光标要跟在域后面、仍留在页脚带里：片段重排会改落页位移，视图没重摆的话
      //   光标会按片段坐标从 0 起算，跳到页面最上面。
      const caretAfterInsert = await H.caret();
      const pageBox = (await H.geometry()).page;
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
        caretAfterInsert, pageBox,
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
    check('★ 插入域后光标跟在域后面并留在页脚带里（不跳到页面最上面）',
      r.caretAfterInsert.flow === 4 &&
        r.caretAfterInsert.rect.y > r.pageBox.h * 0.8 &&
        r.caretAfterInsert.rect.y < r.pageBox.h,
      JSON.stringify([r.caretAfterInsert, r.pageBox]));
    check('★ 一次撤销只退最后一枚域，求值不进撤销栈',
      r.afterUndo.length === 1 && r.afterUndo[0].kind === 'pageNumber' &&
        r.footAfterUndo === '页脚' + String(r.pages),
      JSON.stringify([r.afterUndo, r.footAfterUndo]));
  });

  test('页数变化：总页数缓存自动更新，改正文撤销后回到原值', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 双击页眉/页脚进入那条流并把光标推到段末。双击的第二击在 enterStoryAt 之后还要
      //   再选词：进流先落地，选词晚一拍回来；不等选词落定就 setCaret，晚到的选区会把
      //   光标盖回词上，接着插入域就落在选区起点（词首）。
      const enterStory = async (slot: number, x: number, y: number): Promise<void> => {
        await clickAtPt(x, y);
        await clickAtPt(x, y);
        await until(async () => (await H.activeStorySlot()) === slot, 2000);
        await until(() => !SEL().empty, 400);
        await H.setCaret(9999);
        await H.flush();
      };
      const lines = Array.from({ length: 95 }, (_, i) => `第${i + 1}行内容`);
      await H.setText(lines.join('\n'));
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '共' });
      await H.flush();
      await enterStory(5, 200, heightPt - 20);
      await H.insertField('pageCount');
      await H.flush();
      const pagesBig = (await H.geometry()).pages;
      const cacheBig = (await H.fields())[0]?.cache ?? '';
      // 双击正文回正文：全选后用短文本替换，页数缩到一页。
      await clickAtPt(100, 300);
      await clickAtPt(100, 300);
      await until(async () => (await H.activeStorySlot()) === 0, 2000);
      // 第二击的选词晚一拍回来：等它落定再全选，否则晚到的选区会把全选盖掉、
      //   接着键入只替换那一个词，文档仍停在海页。
      await until(() => !SEL().empty, 400);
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
      // 双击页眉/页脚进入那条流并把光标推到段末。双击的第二击在 enterStoryAt 之后还要
      //   再选词：进流先落地，选词晚一拍回来；不等选词落定就 setCaret，晚到的选区会把
      //   光标盖回词上，接着插入域就落在选区起点（词首）。
      const enterStory = async (slot: number, x: number, y: number): Promise<void> => {
        await clickAtPt(x, y);
        await clickAtPt(x, y);
        await until(async () => (await H.activeStorySlot()) === slot, 2000);
        await until(() => !SEL().empty, 400);
        await H.setCaret(9999);
        await H.flush();
      };
      await H.setText('正文内容');
      await H.flush();
      // 正文里插入域被拒。
      const bodyReject = await H.insertField('pageNumber');
      await H.setHeaderFooter({ part: 'header', variant: 'odd', text: '日期：' });
      await H.flush();
      await enterStory(2, 100, 20);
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
      // 双击页眉/页脚进入那条流并把光标推到段末。双击的第二击在 enterStoryAt 之后还要
      //   再选词：进流先落地，选词晚一拍回来；不等选词落定就 setCaret，晚到的选区会把
      //   光标盖回词上，接着插入域就落在选区起点（词首）。
      const enterStory = async (slot: number, x: number, y: number): Promise<void> => {
        await clickAtPt(x, y);
        await clickAtPt(x, y);
        await until(async () => (await H.activeStorySlot()) === slot, 2000);
        await until(() => !SEL().empty, 400);
        await H.setCaret(9999);
        await H.flush();
      };
      await H.setText('正文');
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '脚注' });
      await H.flush();
      await enterStory(5, 200, heightPt - 20);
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

  test('域格式：纯域页脚可居中、设字号/粗细/颜色与装饰，一步撤销回退格式', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      // 双击页眉/页脚进入那条流并把光标推到段末。双击的第二击在 enterStoryAt 之后还要
      //   再选词：进流先落地，选词晚一拍回来；不等选词落定就 setCaret，晚到的选区会把
      //   光标盖回词上，接着插入域就落在选区起点（词首）。
      const enterStory = async (slot: number, x: number, y: number): Promise<void> => {
        await clickAtPt(x, y);
        await clickAtPt(x, y);
        await until(async () => (await H.activeStorySlot()) === slot, 2000);
        await until(() => !SEL().empty, 400);
        await H.setCaret(9999);
        await H.flush();
      };
      await H.setText('正文一二三');
      await H.flush();
      const heightPt = (await H.geometry()).page.h / CSSPT();
      // 没有页脚时双击页底新建空页脚段落，再插一枚页码域——整段只有域、没有文本 run。
      await enterStory(5, 200, heightPt - 20);
      await H.insertField('pageNumber');
      await H.flush();
      // 页脚带里的墨迹包围盒与红/黄像素数。只认正文灰与指定字色：页框的蓝灰裁剪标记
      //   （b 明显大于 r）不算进来，免得把对齐判据搅偏。
      const ink = async () => {
        await D.stopBlink();
        const F = await PIX();
        const px = D.pagePx();
        let minx = 9999;
        let maxx = -1;
        let miny = 9999;
        let maxy = -1;
        let red = 0;
        let yellow = 0;
        for (let y = px.h - 85; y < px.h - 8; ++y) {
          for (let x = 30; x < px.w - 30; ++x) {
            const o = (y * F.w + x) * 4;
            const cr = F.data[o];
            const cg = F.data[o + 1];
            const cb = F.data[o + 2];
            const neutral = Math.abs(cr - cg) <= 6 && Math.abs(cg - cb) <= 8;
            const dark = neutral && cr < 130;
            const isRed = cr > 150 && cg < 110 && cb < 110;
            if (dark || isRed) {
              if (x < minx) minx = x;
              if (x > maxx) maxx = x;
              if (y < miny) miny = y;
              if (y > maxy) maxy = y;
            }
            if (isRed) ++red;
            if (cr > 220 && cg > 210 && cb < 190) ++yellow;
          }
        }
        return { minx, maxx, miny, maxy, red, yellow, w: px.w };
      };
      // 先居中：纯域段原先硬编码左沿，写进段落标记也纹丝不动。
      await H.selectAll();
      await H.flush();
      const centerOk = await H.paragraphFormat({ align: 'center' });
      await H.flush();
      const centered = await ink();
      const pfCenter = await H.paragraphFormatAt();
      // 再改字号/粗细/颜色：域原先不接字符格式，工具栏按钮点了没反应。
      await H.selectAll();
      await H.flush();
      const fmtOk = await H.format({ size: 24, bold: true, color: [200, 10, 20] });
      await H.flush();
      await H.selectAll();
      await H.flush();
      const cfAfter = await H.formatAt();
      const effAfter = await H.formatAt({ effective: true });
      const afterFmt = await ink();
      const pfAfter = await H.paragraphFormatAt();
      // 再套装饰：下划线、高亮、斜体、字间距，全部要能取回并真的画出来。
      await H.selectAll();
      await H.flush();
      const decoOk = await H.format({
        underline: 'single',
        highlight: [255, 235, 0, 255],
        italic: true,
        letterSpacing: 2,
      });
      await H.flush();
      await H.selectAll();
      await H.flush();
      const effDeco = await H.formatAt({ effective: true });
      const decoInk = await ink();
      // 一次撤销只退最后一步（装饰），字号/颜色与居中保留；再撤一次才回默认格式。
      await H.undo();
      await H.flush();
      await H.selectAll();
      await H.flush();
      const effUndo1 = await H.formatAt({ effective: true });
      await H.undo();
      await H.flush();
      await H.selectAll();
      await H.flush();
      const effUndo2 = await H.formatAt({ effective: true });
      const pfUndo2 = await H.paragraphFormatAt();
      await D.stopBlink();
      return {
        centerOk,
        centered,
        pfCenter,
        fmtOk,
        cfAfter,
        effAfter,
        afterFmt,
        pfAfter,
        decoOk,
        effDeco,
        decoInk,
        effUndo1,
        effUndo2,
        pfUndo2,
      };
    });
    check('纯域页脚居中：段落格式写进去，画面真的挪到版心正中',
      r.centerOk === true && r.pfCenter.align === 'center' &&
        Math.abs(r.centered.w / 2 - ((r.centered.minx + r.centered.maxx) / 2)) <= 8,
      JSON.stringify([r.centerOk, r.pfCenter, r.centered]));
    check('★ 域可设字号/加粗/颜色：工具栏读数与实际画面同步变化',
      r.fmtOk === true && r.cfAfter.bold === true && r.cfAfter.size === 24 &&
        r.effAfter.bold === true && r.effAfter.size === 24 &&
        Array.isArray(r.effAfter.color) && r.effAfter.color[0] === 200 &&
        Array.isArray(r.cfAfter.color) && r.cfAfter.color[0] === 200 && r.cfAfter.color[1] === 10 &&
        r.cfAfter.color[2] === 20 &&
        r.afterFmt.red > 0 && r.afterFmt.maxy - r.afterFmt.miny >= 16 &&
        r.pfAfter.align === 'center' &&
        Math.abs(r.afterFmt.w / 2 - ((r.afterFmt.minx + r.afterFmt.maxx) / 2)) <= 10,
      JSON.stringify([r.cfAfter, r.effAfter, r.afterFmt, r.pfAfter]));
    check('★ 域可设下划线/高亮/斜体/字距：读数与像素都认',
      r.decoOk === true && r.effDeco.underline === 'single' && r.effDeco.italic === true &&
        r.effDeco.letterSpacing === 2 && Array.isArray(r.effDeco.highlight) &&
        r.effDeco.highlight[0] === 255 && r.decoInk.yellow > 20,
      JSON.stringify([r.effDeco, r.decoInk.yellow]));
    check('★ 撤销按步回退域格式：先退装饰保留字号颜色，退完格式居中仍在',
      r.effUndo1.size === 24 && r.effUndo1.bold === true &&
        r.effUndo1.underline === 'none' && r.effUndo1.italic === false &&
        r.effUndo2.size === 12 && r.effUndo2.bold === false && r.effUndo2.color?.[0] === 24 &&
        r.pfUndo2.align === 'center',
      JSON.stringify([r.effUndo1, r.effUndo2, r.pfUndo2]));
  });

  test('双击页脚进入编辑不滚视口：指针落点不做光标回滚', async ({ open }) => {
    // 文字少时页面只有一页；把视口滚到页脚那一行贴着底边的位置（页脚文字整行看得见，
    //   但光标槽底边略超出视口）。旧实现按光标回滚、且底边留 2*pad，点一下页脚页面就
    //   跳一截（419 → 456）；现在指针动作不回滚、光标完整可见时也不回滚。
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 1280, height: 800 } });
    const r = await p.run(async () => {
      await H.setText('短正文');
      await H.flush();
      await H.setHeaderFooter({ part: 'footer', variant: 'odd', text: '页脚' });
      await H.flush();
      const sc = EL('.heditor-stage') as HTMLElement;
      const maxScroll = sc.scrollHeight - sc.clientHeight;
      // 滚到页脚那一行紧贴视口底边：光标槽底边超出视口 1px，但页脚文字整行都看得见。
      sc.scrollTop = maxScroll - 80;
      await H.flush();
      await new Promise((rr) => setTimeout(rr, 40));
      const before = sc.scrollTop;
      const heightPt = (await H.geometry()).page.h / CSSPT();
      await clickAtPt(200, heightPt - 20);
      await clickAtPt(200, heightPt - 20);
      await until(async () => (await H.activeStorySlot()) === 5, 2000);
      await new Promise((rr) => setTimeout(rr, 150));
      const after = sc.scrollTop;
      const caret = await H.caret();
      const dpr = DPR();
      const docTopCss = caret.rect.y / dpr;
      const docBottomCss = (caret.rect.y + caret.rect.h) / dpr;
      const visible = sc.scrollTop + sc.clientHeight >= docTopCss;
      return { before, after, visible, caret, docBottomCss, slot: await H.activeStorySlot() };
    });
    check('前提：页脚顶缘在视口里（底缘贴边）',
      r.slot === 5 && r.visible === true, JSON.stringify([r.slot, r.visible, r.before, r.after]));
    check('★ 点进页脚后视口不动（指针落点不做光标回滚）',
      r.after === r.before, JSON.stringify([r.before, r.after, r.caret, r.docBottomCss]));
  });
});
