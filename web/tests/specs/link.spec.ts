// 超链接与书签：目标、区间与位置来自引擎，链接文字默认蓝字单下划线，书签零宽不占文字位。
//
// 位置不自己换算：linkAt 的 from/to、bookmarks 的 pos 都是流位置，可以直接与选区两端、
//   caret().flow 比对；像素读的是页画布（PIX），颜色判据按区域扫蓝 / 红像素计数。
import { check as checkRaw } from '../support/check';
import { test } from '../support/probe';

/**
 * 判定收窄：读数里的可空字段在布尔链上可能带出 null，统一按"严格为真"算。
 * @param name 断言名
 * @param ok 判定结果
 * @param detail 复现读数
 */
function check(name: string, ok: unknown, detail?: string): void {
  checkRaw(name, ok === true, detail);
}

test.describe('超链接与书签', () => {
  test('链接：选区设目标、改目标、取消、插入与替换文字、拒绝与落盘', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙');
      await e.flush();
      await e.select(2, 4);
      await e.flush();
      const infoBefore = await e.linkAt();
      const set = await e.setLink('https://a.example/x');
      const info = await e.linkAt();
      const selAfter = await e.selection();
      const textAfterSet = await e.text();
      // 改目标：光标落到链接内，不带文字 → 整段链接一起改。
      await e.setCaret(3);
      await e.flush();
      const retarget = await e.setLink('https://b.example/y');
      const infoB = await e.linkAt();
      const removed = await e.removeLink();
      const infoGone = await e.linkAt();

      // 在甲之后插入一段带链接的文字。
      await e.setText('甲乙');
      await e.flush();
      await e.setCaret(2);
      await e.flush();
      const insert = await e.setLink('https://c.example/z', '链接');
      const afterInsert = await e.text();
      const caretFlow = (await e.caret()).flow;
      const insertInfo = await e.linkAt();

      // 选区 + 新文字：替换选区并带链接，一步撤销回退原文。
      await e.setText('甲乙丙');
      await e.flush();
      await e.select(2, 4);
      await e.flush();
      const replace = await e.setLink('https://d.example/w', '新词');
      const afterReplace = await e.text();
      const replaceInfo = await e.linkAt();
      const undoOk = await e.undo();
      await e.flush();
      const afterUndo = await e.text();
      const undoLink = await e.linkAt();

      // 拒绝：空目标、带换行 / 制表符的链接文字、只读与表单模式。
      const badEmpty = await e.setLink('', '');
      const badNewline = await e.setLink('https://e.example', '两\n行');
      const badTab = await e.setLink('https://e.example', '制\t表');
      const afterBad = await e.text();
      await e.select(2, 4);
      await e.flush();
      await e.configure({ mode: 'readOnly' });
      await e.flush();
      const roSet = await e.setLink('https://ro.example');
      const roRemove = await e.removeLink();
      await e.configure({ mode: 'form' });
      await e.flush();
      const formSet = await e.setLink('https://form.example');
      const formRemove = await e.removeLink();
      await e.configure({ mode: 'document' });
      await e.flush();
      const finalText = await e.text();

      // 落盘往返：再设一次链接，保存 / 打开后仍在。
      await e.select(2, 4);
      await e.setLink('https://persist.example');
      await e.flush();
      const json = await e.save();
      await e.setText('被冲掉');
      await e.flush();
      await e.open(json);
      await e.flush();
      await e.setCaret(3);
      await e.flush();
      const reopenedInfo = await e.linkAt();
      const reopenedText = await e.text();
      return {
        infoBefore, set, info, selAfter, textAfterSet, retarget, infoB, removed, infoGone,
        insert, afterInsert, caretFlow, insertInfo, replace, afterReplace, replaceInfo,
        undoOk, afterUndo, undoLink, badEmpty, badNewline, badTab, afterBad,
        roSet, roRemove, formSet, formRemove, finalText, reopenedInfo, reopenedText,
      };
    });
    check('前提：没有链接时 linkAt 为 null', r.infoBefore === null, JSON.stringify(r.infoBefore));
    check('★ setLink 给选区设上目标，linkAt 返回引擎合成区间与文字',
      r.set === true && r.info && r.info.target === 'https://a.example/x' &&
        r.info.text === '乙丙' && r.info.from === 2 && r.info.to === 4 &&
        r.textAfterSet === '甲乙丙',
      JSON.stringify(r.info));
    check('设链接不动选区', r.selAfter && r.selAfter.anchor === 2 && r.selAfter.focus === 4 &&
      r.selAfter.empty === false, JSON.stringify(r.selAfter));
    check('★ 光标在链接里不给文字时改整段目标',
      r.retarget === true && r.infoB && r.infoB.target === 'https://b.example/y' &&
        r.infoB.text === '乙丙' && r.infoB.from === 2 && r.infoB.to === 4,
      JSON.stringify(r.infoB));
    check('★ removeLink 清掉链接标记，linkAt 回到 null',
      r.removed === true && r.infoGone === null, JSON.stringify(r.infoGone));
    check('★ 光标处带文字插入链接：文字接在光标点，光标落到链接之后',
      r.insert === true && r.afterInsert === '甲链接乙' && r.caretFlow === 4 &&
        r.insertInfo && r.insertInfo.target === 'https://c.example/z' &&
        r.insertInfo.text === '链接' && r.insertInfo.from === 2 && r.insertInfo.to === 4,
      JSON.stringify([r.afterInsert, r.caretFlow, r.insertInfo]));
    check('★ 选区 + 文字设链接：替换选区并带链接',
      r.replace === true && r.afterReplace === '甲新词' && r.replaceInfo &&
        r.replaceInfo.target === 'https://d.example/w' && r.replaceInfo.text === '新词' &&
        r.replaceInfo.from === 2 && r.replaceInfo.to === 4,
      JSON.stringify([r.afterReplace, r.replaceInfo]));
    check('★ 替换选区设链接一步撤销回退原文与链接',
      r.undoOk === true && r.afterUndo === '甲乙丙' && r.undoLink === null,
      JSON.stringify([r.afterUndo, r.undoLink]));
    check('拒绝空目标与含换行 / 制表符的链接文字，文档不动',
      r.badEmpty === false && r.badNewline === false && r.badTab === false &&
        r.afterBad === '甲乙丙',
      JSON.stringify([r.badEmpty, r.badNewline, r.badTab, r.afterBad]));
    check('★ 只读与表单模式拒绝设 / 取消链接',
      r.roSet === false && r.roRemove === false && r.formSet === false &&
        r.formRemove === false && r.finalText === '甲乙丙',
      JSON.stringify([r.roSet, r.roRemove, r.formSet, r.formRemove, r.finalText]));
    check('★ 保存再打开后链接与文字都在',
      r.reopenedInfo && r.reopenedInfo.target === 'https://persist.example' &&
        r.reopenedInfo.text === '乙丙' && r.reopenedInfo.from === 2 &&
        r.reopenedInfo.to === 4 && r.reopenedText === '甲乙丙',
      JSON.stringify([r.reopenedInfo, r.reopenedText]));
  });

  test('链接显示：默认蓝字单下划线，显式红色优先，取消后还原', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      const scan = async () => {
        await e.flush();
        await D.stopBlink();
        const F = await PIX();
        const f = F.data;
        let blue = 0;
        let red = 0;
        let ink = 0;
        for (let i = 0; i + 3 < f.length; i += 4) {
          const rr = f[i];
          const gg = f[i + 1];
          const bb = f[i + 2];
          if (rr < 200 || gg < 200 || bb < 200) ++ink;
          if (bb - rr >= 60 && bb >= 120) ++blue;
          if (rr - bb >= 60 && rr >= 120) ++red;
        }
        return { blue, red, ink };
      };
      const clearSel = async () => {
        await e.clearSelection();
        await e.flush();
      };
      const base = await scan();
      await e.select(2, 4);
      await e.setLink('https://a.example');
      await clearSel();
      const linked = await scan();
      await e.select(2, 4);
      await e.removeLink();
      await clearSel();
      const unlinked = await scan();
      await e.select(2, 4);
      await e.setLink('https://a.example');
      await e.format({ color: [220, 20, 20] });
      await clearSel();
      const red = await scan();
      return { base, linked, unlinked, red, text: await e.text() };
    });
    check('★ 链接文字画成蓝色（蓝像素明显增加）',
      r.linked.blue > r.base.blue + 30, JSON.stringify([r.base, r.linked]));
    check('★ 取消链接后蓝像素回到基线、墨迹还原',
      r.unlinked.blue <= r.base.blue + 2 && Math.abs(r.unlinked.ink - r.base.ink) < 20,
      JSON.stringify([r.base, r.unlinked]));
    check('★ 显式红色优先于链接默认蓝：红像素增加、蓝像素大幅减少',
      r.red.red > r.base.red + 30 && r.red.blue < r.linked.blue / 4 &&
        r.text === '甲乙丙丁',
      JSON.stringify([r.linked, r.red]));
  });

  test('书签：零宽插入、重名拒绝、分页列表、定位与锚点跟随、删除与落盘', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.setCaret(2);
      await e.flush();
      const inserted = await e.insertBookmark('bm1');
      const afterInsertText = await e.text();
      const caretAfterInsert = (await e.caret()).flow;
      const list1 = await e.bookmarks();
      const dup = await e.insertBookmark('bm1');
      const badName = await e.insertBookmark('a b');
      const badEmpty = await e.insertBookmark('');
      const typed = await e.type('X');
      await e.flush();
      const afterType = await e.text();
      const list2 = await e.bookmarks();
      const removed = await e.removeBookmark('bm1');
      const listGone = await e.bookmarks();
      const reinsert = await e.insertBookmark('bm1');
      const listBack = await e.bookmarks();

      // 跨页：长文档开头与末尾各插一个书签，末尾书签在后面的页。
      const lines = Array.from({ length: 90 }, (_, i) => '第' + (i + 1) + '行内容');
      const long = lines.join('\n');
      const cpLen = (t: string) => Array.from(t).length;
      // 首段第一字在流位置 1；每段占「字数 + 1 枚段落标记」。
      let lastParaStart = 1;
      for (let i = 0; i < lines.length - 1; i++) lastParaStart += cpLen(lines[i]) + 1;
      await e.setText(long);
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      const topIn = await e.insertBookmark('top');
      await e.setCaret(lastParaStart + 3);
      await e.flush();
      const endAt = (await e.caret()).flow;
      const endIn = await e.insertBookmark('end');
      const longList = await e.bookmarks();
      const topItem = longList.find((b) => b.name === 'top');
      const endItem = longList.find((b) => b.name === 'end');
      await e.setCaret(1);
      await e.flush();
      const gotoEnd = await e.gotoBookmark('end');
      const caretEnd = await e.caret();

      // 文档内锚点跟随：在开头插一段指向 #top 的链接文字，跟随回开头书签。
      await e.setCaret(2);
      await e.flush();
      const anchorSet = await e.setLink('#top', '去顶部');
      const anchorInfo = await e.linkAt();
      const follow = await e.followLink();
      const caretTop = await e.caret();
      const topNow = (await e.bookmarks()).find((b) => b.name === 'top');

      // 外部链接不跟随：改目标为 https 后 followLink 返回 false，光标不动。
      await e.setCaret(3);
      await e.flush();
      const externalSet = await e.setLink('https://example.com');
      const externalInfo = await e.linkAt();
      const followExternal = await e.followLink();
      const caretExternal = (await e.caret()).flow;

      // 落盘往返：两个书签与链接都保留。
      const json = await e.save();
      await e.setText('换了');
      await e.flush();
      await e.open(json);
      await e.flush();
      const reopened = await e.bookmarks();
      const reopenedTop = reopened.find((b) => b.name === 'top');
      const reopenedEnd = reopened.find((b) => b.name === 'end');
      return {
        inserted, afterInsertText, caretAfterInsert, list1, dup, badName, badEmpty, typed,
        afterType, list2, removed, listGone, reinsert, listBack, topIn, endIn, endAt,
        longList, topItem, endItem, gotoEnd, caretEnd, anchorSet, anchorInfo, follow,
        caretTop, topNow, externalSet, externalInfo, followExternal, caretExternal,
        reopened, reopenedTop, reopenedEnd, reopenedText: await e.text(),
      };
    });
    check('★ 插入书签不改文字，光标落到书签之后，列表给出位置与页号',
      r.inserted === true && r.afterInsertText === '甲乙丙丁' && r.caretAfterInsert === 3 &&
        r.list1.length === 1 && r.list1[0].name === 'bm1' && r.list1[0].pos === 2 &&
        r.list1[0].page === 0,
      JSON.stringify([r.afterInsertText, r.caretAfterInsert, r.list1]));
    check('重名与非法名字被拒', r.dup === false && r.badName === false && r.badEmpty === false,
      JSON.stringify([r.dup, r.badName, r.badEmpty]));
    check('★ 书签不占文字位：打字后文字正常变化、书签位置不动',
      r.typed === true && r.afterType === '甲X乙丙丁' && r.list2.length === 1 &&
        r.list2[0].pos === 2,
      JSON.stringify([r.afterType, r.list2]));
    check('删除书签后列表清空，同名可重新插入',
      r.removed === true && r.listGone.length === 0 && r.reinsert === true &&
        r.listBack.length === 1 && r.listBack[0].name === 'bm1',
      JSON.stringify([r.listGone, r.listBack]));
    check('★ 长文档开头与末尾书签各分到对应页（末尾页号大于 0）',
      r.topIn === true && r.endIn === true && r.topItem && r.endItem &&
        r.topItem.page === 0 && r.endItem.page > 0 && r.endItem.pos > r.topItem.pos,
      JSON.stringify([r.topItem, r.endItem]));
    check('★ gotoBookmark 把光标落到书签位置并切到所在页',
      r.gotoEnd === true && r.caretEnd.flow === r.endItem!.pos &&
        r.caretEnd.page === r.endItem!.page,
      JSON.stringify([r.caretEnd, r.endItem]));
    check('★ #书签 链接跟随到开头书签，光标落到书签位置',
      r.anchorSet === true && r.anchorInfo && r.anchorInfo.target === '#top' &&
        r.anchorInfo.text === '去顶部' && r.follow === true &&
        r.caretTop.flow === r.topNow!.pos && r.topNow!.page === 0,
      JSON.stringify([r.anchorInfo, r.follow, r.caretTop, r.topNow]));
    check('外部链接跟随不改状态（宿主按 linkAt 自行打开）',
      r.externalSet === true && r.externalInfo && r.externalInfo.target === 'https://example.com' &&
        r.followExternal === false && r.caretExternal === 3,
      JSON.stringify([r.externalInfo, r.followExternal, r.caretExternal]));
    check('★ 保存再打开后两个书签仍在（名字、位置与页号）',
      r.reopened.length === 2 && r.reopenedTop && r.reopenedTop.page === 0 &&
        r.reopenedEnd && r.reopenedEnd.page === r.endItem!.page &&
        r.reopenedEnd.pos === r.endItem!.pos + 3 && r.reopenedText.includes('去顶部'),
      JSON.stringify([r.reopened, r.reopenedText.length]));
  });

  test('链接点击：Ctrl+单击锚点跟随与外部回调，普通单击只落光标', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const settle = async () => {
        await H.flush();
        await new Promise((rr) => setTimeout(rr, 80));
        await H.flush();
      };
      await e.setText('开头书签\n这里去书签');
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      const bmIn = await e.insertBookmark('bm1');
      const bmPos = (await e.bookmarks())[0]?.pos ?? -1;
      const found = await e.find('去书签');
      const linkFrom = found.matches[0]?.from ?? -1;
      const linkTo = found.matches[0]?.to ?? -1;
      await e.select(linkFrom, linkTo);
      await e.flush();
      const setAnchor = await e.setLink('#bm1');
      const anchorInfo = await e.linkAt();
      await e.clearSearch();
      const textBeforeClick = await e.text();

      // 取链接文字中心：选区矩形是磅坐标，clickAtPt 接帧磅坐标。
      await e.select(linkFrom, linkTo);
      await e.flush();
      const sel = await e.selection();
      const rect = sel.rects[0];
      const cx = rect.x + rect.w / 2;
      const cy = rect.y + rect.h / 2;

      await clickAtPt(cx, cy, { ctrlKey: true });
      await settle();
      const afterFollow = await e.caret();
      const selAfterFollow = await e.selection();
      const slotAfterFollow = await e.activeStorySlot();
      const textAfterFollow = await e.text();

      // 普通单击（不带修饰键）落光标、不跟随。选区此时已收拢，不在选区里点才不会走拖选。
      await clickAtPt(cx, cy);
      await settle();
      const afterPlain = await e.caret();
      const selAfterPlain = await e.selection();

      // 外部链接：Ctrl+单击交给宿主回调（这里替换 window.open 记账）。
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.select(2, 4);
      await e.flush();
      const extUrl = 'https://example.com/ext';
      const extSet = await e.setLink(extUrl);
      await e.flush();
      const extSel = await e.selection();
      const er = extSel.rects[0];
      const opened: string[] = [];
      const origOpen = window.open;
      window.open = ((url?: string | URL) => {
        opened.push(String(url));
        return null;
      }) as typeof window.open;
      await clickAtPt(er.x + er.w / 2, er.y + er.h / 2, { ctrlKey: true });
      await settle();
      const extCaret = await e.caret();
      const extLink = await e.linkAt();

      // 普通文字上 Ctrl+单击：不触发外部打开，只落光标。
      await e.setText('纯文本');
      await e.flush();
      await e.select(1, 3);
      await e.flush();
      const plainSel = await e.selection();
      const pr = plainSel.rects[0];
      await clickAtPt(pr.x + pr.w / 2, pr.y + pr.h / 2, { ctrlKey: true });
      await settle();
      const plainCaret = await e.caret();
      window.open = origOpen;
      return {
        bmIn, bmPos, found, setAnchor, anchorInfo, textBeforeClick, afterFollow,
        selAfterFollow, slotAfterFollow, textAfterFollow, afterPlain, selAfterPlain,
        extSet, opened, extCaret, extLink, plainCaret,
      };
    });
    check('前提：书签与 #bm1 链接就位', r.bmIn === true && r.bmPos === 1 &&
      r.found.matches.length === 1 && r.setAnchor === true && !!r.anchorInfo &&
      r.anchorInfo.target === '#bm1', JSON.stringify([r.bmPos, r.found.matches, r.anchorInfo]));
    check('★ Ctrl+单击 #书签 链接：光标跳到书签位置、选区收拢、仍在正文流',
      r.afterFollow.flow === r.bmPos && r.afterFollow.page === 0 &&
        r.selAfterFollow.empty === true && r.slotAfterFollow === 0 &&
        r.textAfterFollow === r.textBeforeClick,
      JSON.stringify([r.afterFollow, r.selAfterFollow, r.slotAfterFollow, r.textAfterFollow]));
    check('★ 普通单击链接：不跳书签，光标落在链接文字范围内且选区塌陷',
      r.afterPlain.flow !== r.bmPos &&
        r.afterPlain.flow >= r.found.matches[0].from &&
        r.afterPlain.flow <= r.found.matches[0].to && r.selAfterPlain.empty === true,
      JSON.stringify([r.afterPlain, r.selAfterPlain, r.found.matches[0]]));
    check('★ Ctrl+单击外部链接：宿主 onExternalLink 收到目标（window.open 被调用）',
      r.extSet === true && r.opened.length === 1 && r.opened[0] === 'https://example.com/ext' &&
        r.extCaret.page === 0 && !!r.extLink && r.extLink.target === 'https://example.com/ext',
      JSON.stringify([r.opened, r.extCaret, r.extLink]));
    check('Ctrl+单击普通文字不触发外部打开，只落光标',
      r.opened.length === 1 && r.plainCaret.page === 0,
      JSON.stringify([r.opened, r.plainCaret]));
  });

  test('书签标记：插入后出现琥珀色覆盖层竖条，删除后逐像素还原', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const orange = (img: { w: number; data: Uint8ClampedArray }): number => {
        let n = 0;
        const d = img.data;
        for (let i = 0; i + 3 < d.length; i += 4) {
          if (d[i] > 200 && d[i + 1] > 120 && d[i + 1] < 220 && d[i + 2] < 140 &&
              d[i] - d[i + 2] > 80) ++n;
        }
        return n;
      };
      const diff = (a: { w: number; data: Uint8ClampedArray },
                    b: { w: number; data: Uint8ClampedArray }): number => {
        let n = 0;
        for (let i = 0; i + 3 < a.data.length; i += 4) {
          if (a.data[i] !== b.data[i] || a.data[i + 1] !== b.data[i + 1] ||
              a.data[i + 2] !== b.data[i + 2]) ++n;
        }
        return n;
      };
      await e.setText('甲乙丙丁');
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      await D.stopBlink();
      const baseline = await PIX();

      await e.setCaret(3);
      await e.flush();
      const markAdded = await e.insertBookmark('mark1');
      await e.flush();
      const listed = await e.bookmarks();
      const textWithMark = await e.text();
      // 书签位置不变，光标摆回原处便于逐像素对比。
      await e.setCaret(1);
      await e.flush();
      await D.stopBlink();
      const marked = await PIX();

      const removed = await e.removeBookmark('mark1');
      await e.flush();
      await e.setCaret(1);
      await e.flush();
      await D.stopBlink();
      const after = await PIX();
      return {
        markAdded, listed, textWithMark, removed,
        beforeOrange: orange(baseline),
        markedOrange: orange(marked),
        afterOrange: orange(after),
        restoredDiff: diff(baseline, after),
        textAfter: await e.text(),
      };
    });
    check('前提：无书签时画面没有琥珀色像素', r.beforeOrange === 0, String(r.beforeOrange));
    check('★ 插入书签后出现琥珀色标记像素，文字与书签位置不变',
      r.markAdded === true && r.markedOrange > 20 && r.textWithMark === '甲乙丙丁' &&
        r.listed.length === 1 && r.listed[0].name === 'mark1' && r.listed[0].pos === 3,
      JSON.stringify([r.markedOrange, r.textWithMark, r.listed]));
    check('★ 删除书签后琥珀色像素归零且画面逐像素还原',
      r.removed === true && r.afterOrange === 0 && r.restoredDiff === 0 &&
        r.textAfter === '甲乙丙丁',
      JSON.stringify([r.removed, r.afterOrange, r.restoredDiff, r.textAfter]));
  });

  test('目录锚点：outline 给出标题段的流位置与页号，setCaret 可落到该处', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      await e.setText('标题段\n正文段');
      await e.flush();
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 1 });
      await e.flush();
      const items = await e.outline();
      await e.moveCaret('docEnd');
      await e.flush();
      await e.setCaret(items[0].pos);
      await e.flush();
      const c = await e.caret();
      return { items, c };
    });
    check('outline 给出标题段位置与页号',
      r.items.length === 1 && r.items[0].text === '标题段' && r.items[0].level === 1 &&
        r.items[0].pos === 1 && r.items[0].page === 0,
      JSON.stringify(r.items));
    check('★ setCaret(outline.pos) 落到标题段起点所在页',
      r.c.flow === r.items[0].pos && r.c.page === r.items[0].page,
      JSON.stringify([r.c, r.items[0]]));
  });
});
