// 目录面板：列表来自 outline()，缩进按级别、页号来自引擎，点条目走 setCaret 跳到对应流位置。
import { check } from '../support/check';
import { test } from '../support/probe';

test.describe('目录面板', () => {
  test('多级标题缩进与跨页定位', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const delay = (ms: number) => new Promise((rr) => setTimeout(rr, ms));
      const until = async (fn: () => boolean | Promise<boolean>, ms = 1500) => {
        const t0 = Date.now();
        while (Date.now() - t0 < ms) {
          if (await fn()) return true;
          await delay(20);
        }
        return false;
      };
      const lines = Array.from({ length: 95 }, (_, i) => `正文第${i + 1}行`);
      const text = ['总标题', ...lines, '末章'].join('\n');
      const cpLen = (t: string) => Array.from(t).length;
      // 首段从流位置 1 开始；每段占「字数 + 1 枚段落标记」。
      let lastStart = 1;
      for (const line of ['总标题', ...lines]) lastStart += cpLen(line) + 1;
      await e.setText(text);
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      await e.setCaret(lastStart);
      await e.flush();
      await e.paragraphFormat({ heading: 2 });
      await e.flush();
      const expected = await e.outline();

      Q('.heditor-ribbon__button[data-act="toc-outline"]').click();
      await delay(30);
      const panelOpen = !!document.querySelector('[data-act="outline-list"]');
      const appeared = await until(
        () => document.querySelectorAll('[data-act="outline-item"]').length === 2,
      );
      const items = Array.from(
        document.querySelectorAll('[data-act="outline-item"]'),
      ) as HTMLElement[];
      const texts = items.map((el) => (el.querySelector('.heditor-outline__text') as HTMLElement)?.textContent || '');
      const levels = items.map((el) => el.dataset.level);
      const pages = items.map((el) => Number(el.dataset.page));
      const indents = items.map((el) => Number.parseFloat(el.style.paddingLeft || '0'));
      const pageLabels = items.map((el) => (el.querySelector('.heditor-outline__page') as HTMLElement)?.textContent || '');
      const stage = Q('.heditor-stage') as HTMLElement;
      // 先滚回文首再点：设置标题时 setCaret 已把视口带到末章附近，不归零的话"点条目
      //   要滚过去"这条判据量到的只是光标本来就看得见时的 3px 留边。
      stage.scrollTop = 0;
      await delay(80);
      await H.flush();
      const scrollBefore = stage.scrollTop;
      items[1]?.click();
      await delay(80);
      await H.flush();
      await new Promise((rr) => setTimeout(rr, 60));
      await H.flush();
      const caret = await e.caret();
      const scrollAfter = stage.scrollTop;
      const stillOpen = !!document.querySelector('[data-act="outline-list"]');
      Q('[data-act="outline-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      await delay(20);
      const closed = !document.querySelector('[data-act="outline-list"]');
      return {
        expected, panelOpen, appeared, texts, levels, pages, indents, pageLabels,
        scrollBefore, scrollAfter, caret, stillOpen, closed, lastStart,
      };
    });
    check('前提：大纲给出两个标题（一级 / 二级），末章在后面的页',
      r.expected.length === 2 && r.expected[0].level === 1 && r.expected[0].text === '总标题' &&
        r.expected[0].pos === 1 && r.expected[0].page === 0 && r.expected[1].level === 2 &&
        r.expected[1].text === '末章' && r.expected[1].pos === r.lastStart && r.expected[1].page > 0,
      JSON.stringify(r.expected));
    check('★ 工具栏打开目录面板并列出两条标题（文本 / 级别 / 页号）',
      r.panelOpen && r.appeared && r.texts.length === 2 && r.texts[0] === '总标题' &&
        r.texts[1] === '末章' && r.levels.join(',') === '1,2' &&
        r.pages[0] === r.expected[0].page && r.pages[1] === r.expected[1].page &&
        r.pageLabels[0] === '第 1 页' && r.pageLabels[1] === `第 ${r.expected[1].page + 1} 页`,
      JSON.stringify([r.panelOpen, r.texts, r.levels, r.pages, r.pageLabels]));
    check('★ 二级标题相比一级标题有缩进',
      r.indents.length === 2 && r.indents[1] > r.indents[0],
      JSON.stringify(r.indents));
    check('★ 点击末章条目：光标落到标题流位置、切到所在页并滚动、面板保持打开',
      r.caret.flow === r.expected[1].pos && r.caret.page === r.expected[1].page &&
        r.scrollAfter > r.scrollBefore && r.stillOpen === true,
      JSON.stringify([r.caret, r.expected[1], r.scrollBefore, r.scrollAfter, r.stillOpen]));
    check('关闭按钮关掉目录面板', r.closed === true, String(r.closed));
  });

  test('没有标题显示空态，刷新后列出新增标题', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const delay = (ms: number) => new Promise((rr) => setTimeout(rr, ms));
      const until = async (fn: () => boolean | Promise<boolean>, ms = 1500) => {
        const t0 = Date.now();
        while (Date.now() - t0 < ms) {
          if (await fn()) return true;
          await delay(20);
        }
        return false;
      };
      await e.setText('无标题段落\n第二段');
      await e.flush();
      Q('.heditor-ribbon__button[data-act="toc-outline"]').click();
      await delay(30);
      const emptyShown = await until(() => !!document.querySelector('[data-act="outline-empty"]'));
      const emptyCount = document.querySelectorAll('[data-act="outline-item"]').length;
      const emptyText = document.querySelector('[data-act="outline-empty"]')?.textContent || '';
      await e.setCaret(1);
      await e.flush();
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      Q('[data-act="outline-refresh"]').click();
      const listed = await until(
        () => document.querySelectorAll('[data-act="outline-item"]').length === 1,
      );
      const item = document.querySelector('[data-act="outline-item"]') as HTMLElement | null;
      const itemText = item?.textContent || '';
      const emptyGone = !document.querySelector('[data-act="outline-empty"]');
      const status = document.querySelector('[data-act="outline-status"]')?.textContent || '';
      Q('[data-act="outline-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      await delay(20);
      const closed = !document.querySelector('[data-act="outline-list"]');
      Q('.heditor-ribbon__button[data-act="toc-outline"]').click();
      await delay(30);
      const reopened = await until(
        () => document.querySelectorAll('[data-act="outline-item"]').length === 1,
      );
      return {
        emptyShown, emptyCount, emptyText, listed, itemText, emptyGone, status, closed, reopened,
      };
    });
    check('★ 没有标题时显示空态提示且没有条目',
      r.emptyShown === true && r.emptyCount === 0 && r.emptyText.includes('没有标题'),
      JSON.stringify([r.emptyShown, r.emptyCount, r.emptyText]));
    check('★ 设置标题级别后点刷新：空态消失、出现一条标题并在状态行计数',
      r.listed === true && r.itemText.includes('无标题段落') && r.itemText.includes('第 1 页') &&
        r.emptyGone === true && r.status.includes('1'),
      JSON.stringify([r.listed, r.itemText, r.emptyGone, r.status]));
    check('关闭后可再次打开目录面板', r.closed === true && r.reopened === true,
      JSON.stringify([r.closed, r.reopened]));
  });
});
