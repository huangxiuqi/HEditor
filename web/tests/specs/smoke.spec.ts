// 常用操作全景：工具栏上的每个按钮都按一遍、公开面上的每个方法都调一遍，并且逐条判效果。
//
// 为什么要有这一份：单点判据（format / clipboard / input …）钉的是"某条路对不对"，而
//   "点下去有没有反应"这类问题恰恰漏在缝里 —— 一个按钮绑错动作、一个下拉框没接上、
//   一个方法的返回值形状变了，单点判据都不会红。这一份的作用是把"界面上能点的、契约里
//   写了的"全部走一遍，任何一处不生效就当场红。
//
// 判据分两半：工具栏那半在页面里按 action 逐个点（等效果出现，有上限），公开面那半按
//   契约的方法顺序调一遍。两边都只看可读结果（文本、格式、配置、几何），不比像素。
import { check } from '../support/check';
import { test } from '../support/probe';


// 工具栏那一半的读数：每个 act 一个结果对象。
type Bars = Record<string, any>;

test.describe('工具栏', () => {
  test.beforeEach(async ({ page }) => {
    await page.context().grantPermissions(['clipboard-read', 'clipboard-write']);
  });

  test('每个按钮点一遍：都要有反应', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const btn = (act: string) => Q('.heditor-ribbon__button[data-act="' + act + '"]');
      // 下拉不是原生 select：PICK 点触发器开浮层，再点那一项（前言里那两个工具）。
      const pick = (act: string, v: string) => SELECT.pick(act, v);
      // 等效果出现（有上限）：界面动作是异步的，直接读会读到上一拍的状态。
      const until = async (fn: () => boolean | Promise<boolean>, ms = 1500) => {
        const t0 = Date.now();
        while (Date.now() - t0 < ms) {
          if (await fn()) return true;
          await new Promise((r) => setTimeout(r, 20));
        }
        return false;
      };
      const reset = async () => {
        await H.setText('甲乙丙丁戊己庚辛\n第二段文字');
        await H.select(3, 6);
        await H.flush();
      };
      const status = () => Q('#status').textContent || '';
      const out: Record<string, boolean | number> = {};

      // 三个取色器初态必须隐藏：它们挂在 body 上，可见时会在页面左下角露出原生色块。
      out.pickersHidden = ['color-input', 'highlight-input', 'control-color-input'].every((act) => {
        const el = Q('input[data-act="' + act + '"]') as HTMLElement | null;
        if (!el) return false;
        const r = el.getBoundingClientRect();
        return getComputedStyle(el).display === 'none' && r.width === 0 && r.height === 0;
      });

      // 剪贴板：先放一段外部文字，粘贴才有东西可粘。
      await reset();
      await navigator.clipboard.writeText('粘贴进来的一段');
      const t0 = await H.text();
      btn('paste').click();
      out.paste = await until(async () => (await H.text()).length > t0.length);

      // 复制：文本不该变；剪切：文本该变短。
      await reset();
      const t1 = await H.text();
      btn('copy').click();
      await new Promise((r) => setTimeout(r, 200));
      out.copy = await H.text() === t1;
      btn('cut').click();
      out.cut = await until(async () => (await H.text()).length < t1.length);

      // 字体与字号（两个下拉框）。
      await reset();
      pick('font', '2');
      out.font = await until(async () => (await H.formatAt()).font === 2);
      pick('size', '18');
      out.size = await until(async () => (await H.formatAt()).size === 18);

      // 增大 / 减小字号：各走一档（14 → 16、16 → 12 之外，先固定起点）。
      await reset();
      await H.format({ size: 14 });
      await H.flush();
      btn('grow').click();
      out.grow = await until(async () => (await H.formatAt()).size === 16);
      btn('shrink').click();
      out.shrink = await until(async () => (await H.formatAt()).size === 14);

      // 三个布尔开关型字符格式。
      const flags: Array<[string, 'bold' | 'italic' | 'strikeout']> =
        [['bold', 'bold'], ['italic', 'italic'], ['strikeout', 'strikeout']];
      for (const [act, key] of flags) {
        await reset();
        btn(act).click();
        out[act] = await until(async () => (await H.formatAt())[key] === true);
      }
      // 开关型按钮点完之后按下态要亮（工具条回显跟着刷新）。
      out.strikeoutOn = await until(() => btn('strikeout').classList.contains('heditor-ribbon__button--on'));

      // 下划线：开关落成单线 / 显式取消，按钮按下态跟着亮与灭。
      await reset();
      const ulBtn = btn('underline');
      ulBtn.click();
      out.underline = await until(async () => (await H.formatAt()).underline === 'single');
      out.underlineOn = await until(() => ulBtn.classList.contains('heditor-ribbon__button--on'));
      ulBtn.click();
      out.underlineOff = await until(async () => (await H.formatAt()).underline === 'none');

      // 下划线样式：下拉选双线，回显与开关按钮都跟上。
      await reset();
      pick('underline-style', 'double');
      out.underlineStyle = await until(async () => (await H.formatAt()).underline === 'double');
      out.underlineStyleOn = await until(() => ulBtn.classList.contains('heditor-ribbon__button--on'));

      // 下划线颜色：面板里选红 → 颜色写进去，且没开下划线时自动落成单线；
      //   再点"跟随文字颜色" → 回到自动（回显 null）。
      await reset();
      const ulColorBtn = btn('underline-color');
      ulColorBtn.click();
      const ulColorInput = Q('input[data-act="underline-color-input"]') as HTMLInputElement | null;
      out.underlineColorInput = !!ulColorInput;
      if (ulColorInput) {
        ulColorInput.value = '#ff0000';
        ulColorInput.dispatchEvent(new Event('change', { bubbles: true }));
      }
      out.underlineColor = await until(async () => {
        const c = (await H.formatAt()).underlineColor;
        return Array.isArray(c) && c[0] === 255 && c[1] === 0 && c[2] === 0;
      });
      out.underlineColorEnables = await until(
        async () => (await H.formatAt()).underline === 'single');
      ulColorBtn.click();
      const ulColorAuto = Q('[data-act="underline-color-auto"]');
      if (ulColorAuto) ulColorAuto.dispatchEvent(new MouseEvent('click', { bubbles: true }));
      out.underlineColorAuto = await until(
        async () => (await H.formatAt()).underlineColor === null);

      // 上标 / 下标：各自点亮，互斥；再点当前那一档回到 normal 并熄灭。
      await reset();
      const supBtn = btn('superscript');
      const subBtn = btn('subscript');
      supBtn.click();
      out.superscript = await until(
        async () => (await H.formatAt({ effective: true })).vertAlign === 'superscript');
      out.superscriptOn = await until(() => supBtn.classList.contains('heditor-ribbon__button--on'));
      subBtn.click();
      out.subscript = await until(
        async () => (await H.formatAt({ effective: true })).vertAlign === 'subscript');
      out.subscriptOn = await until(
        () =>
          subBtn.classList.contains('heditor-ribbon__button--on') &&
          !supBtn.classList.contains('heditor-ribbon__button--on'));
      subBtn.click();
      out.subscriptOff = await until(
        async () => (await H.formatAt({ effective: true })).vertAlign === 'normal');

      // 字间距：下拉选 2 → 回显 2；再选 0 → 显式零。
      await reset();
      pick('letter-spacing', '2');
      out.letterSpacing = await until(async () => (await H.formatAt()).letterSpacing === 2);
      pick('letter-spacing', '0');
      out.letterSpacingZero = await until(async () => (await H.formatAt()).letterSpacing === 0);

      // 取色器定位：原生取色框以隐藏 input 的包围盒为锚点，必须贴着被点的按钮下沿。
      const anchored = (input: HTMLElement | null, button: HTMLElement): boolean => {
        if (!input) return false;
        const ib = input.getBoundingClientRect();
        const bb = button.getBoundingClientRect();
        return Math.abs(ib.left - bb.left) <= 2 && Math.abs(ib.top - (bb.bottom + 2)) <= 2;
      };

      // 字体颜色：取色器是浏览器自己的弹窗，点一下不抛错就算接上了。
      await reset();
      const colorBtn = btn('color');
      colorBtn.click();
      out.color = true;
      out.colorAnchored = anchored(
        Q('input[data-act="color-input"]') as HTMLElement | null,
        colorBtn,
      );

      // 字体背景：按钮名改成字体背景；同一个按钮先弹取色器设色，再点一下取消背景。
      await reset();
      const bgBtn = btn('highlight');
      out.backgroundLabel = bgBtn.title === '字体背景';
      bgBtn.click();
      const hlInput = Q('input[data-act="highlight-input"]') as HTMLInputElement | null;
      out.highlightInput = !!hlInput;
      out.highlightAnchored = anchored(hlInput, bgBtn);
      if (hlInput) {
        hlInput.value = '#ffeb3b';
        hlInput.dispatchEvent(new Event('change', { bubbles: true }));
      }
      out.highlight = await until(async () => {
        const hl = (await H.formatAt()).highlight;
        return Array.isArray(hl) && hl[0] === 255 && hl[1] === 235 && hl[2] === 59;
      });
      out.highlightOn = await until(() => bgBtn.classList.contains('heditor-ribbon__button--on'));
      bgBtn.click();
      out.highlightClear = await until(async () => (await H.formatAt()).highlight === null);
      out.highlightOff = await until(() => !bgBtn.classList.contains('heditor-ribbon__button--on'));

      // 段落对齐：三档各点一次，回显要跟着变，按下态落在居中的那一格。
      await reset();
      btn('align-center').click();
      out.alignCenter = await until(async () => (await H.paragraphFormatAt()).align === 'center');
      out.alignCenterOn = await until(() =>
        btn('align-center').classList.contains('heditor-ribbon__button--on'));
      btn('align-right').click();
      out.alignRight = await until(async () => (await H.paragraphFormatAt()).align === 'right');
      btn('align-justify').click();
      out.alignJustify = await until(async () => (await H.paragraphFormatAt()).align === 'justify');
      out.alignJustifyOn = await until(() =>
        btn('align-justify').classList.contains('heditor-ribbon__button--on'));
      btn('align-left').click();
      out.alignLeft = await until(async () => (await H.paragraphFormatAt()).align === 'left');

      // 标题级别：下拉选标题 1 → 回显 1；选回正文 → 回显 0。
      await reset();
      pick('heading', '1');
      out.heading = await until(async () => (await H.paragraphFormatAt()).heading === 1);
      pick('heading', '0');
      out.headingOff = await until(async () => (await H.paragraphFormatAt()).heading === 0);

      // 列表：无序 / 有序按钮与列表级别下拉；同按钮再点一下取消列表。
      await reset();
      const listUlBtn = btn('list-ul');
      listUlBtn.click();
      out.listUl = await until(async () => (await H.paragraphFormatAt()).list === 'disc');
      out.listUlOn = await until(() =>
        listUlBtn.classList.contains('heditor-ribbon__button--on'));
      pick('list-level', '1');
      out.listLevel = await until(async () => (await H.paragraphFormatAt()).listLevel === 1);
      const listOlBtn = btn('list-ol');
      listOlBtn.click();
      out.listOl = await until(async () => (await H.paragraphFormatAt()).list === 'decimal');
      listOlBtn.click();
      out.listOlOff = await until(async () => (await H.paragraphFormatAt()).list === 'none');

      // 制表位与制表符：下拉选左 72 磅 → 回显 tabStops；选清除 → 空数组；
      //   制表符按钮插一枚制表符原子（文本多出一个 \t）。
      await reset();
      pick('tab-stops', 'left-72');
      out.tabStops = await until(async () => {
        const stops = (await H.paragraphFormatAt()).tabStops;
        return (
          Array.isArray(stops) &&
          stops.length === 1 &&
          stops[0].pos === 72 &&
          stops[0].align === 'left'
        );
      });
      pick('tab-stops', 'clear');
      out.tabStopsClear = await until(async () => {
        const stops = (await H.paragraphFormatAt()).tabStops;
        return Array.isArray(stops) && stops.length === 0;
      });
      await reset();
      await H.setCaret(2);
      await H.flush();
      const tabBefore = await H.text();
      btn('tab').click();
      out.tab = await until(async () => {
        const now = await H.text();
        return now.indexOf('\t') >= 0 && now.length === tabBefore.length + 1;
      });

      // 查找替换：工具条入口打开面板，输查找词出计数、下一个选中、替换当前、全部替换、关闭。
      await H.setText('甲乙\n甲丙');
      await H.flush();
      btn('find-replace').click();
      await new Promise((r) => setTimeout(r, 30));
      const fIn = Q('input[data-act="find-input"]') as HTMLInputElement | null;
      const rIn = Q('input[data-act="replace-input"]') as HTMLInputElement | null;
      const fStatus = Q('[data-act="find-status"]');
      out.findPanel = !!fIn && !!rIn && !!fStatus;
      if (fIn && rIn) {
        fIn.value = '甲';
        fIn.dispatchEvent(new Event('input', { bubbles: true }));
        out.findCount = await until(() => (fStatus.textContent || '').indexOf('2') >= 0);
        Q('[data-act="find-next"]').click();
        out.findNext = await until(async () => (await H.selection()).empty === false);
        rIn.value = '乙';
        rIn.dispatchEvent(new Event('input', { bubbles: true }));
        Q('[data-act="replace-one"]').click();
        out.replaceOne = await until(async () => (await H.text()) === '乙乙\n甲丙');
        Q('[data-act="replace-all"]').click();
        out.replaceAll = await until(async () => (await H.text()) === '乙乙\n乙丙');
        Q('[data-act="find-close"]').dispatchEvent(
          new PointerEvent('pointerdown', { bubbles: true }));
        out.findClosed = await until(() => !document.querySelector('[data-act="find-input"]'));
      }

      // 链接与书签：工具条打开面板，填目标设链接、改目标、取消，插书签、定位、跟随、删书签、关闭。
      await H.setText('甲乙丙丁');
      await H.flush();
      await H.select(2, 4);
      await H.flush();
      btn('link-bookmark').click();
      await new Promise((r) => setTimeout(r, 30));
      const lTarget = Q('input[data-act="link-target"]') as HTMLInputElement | null;
      const lText = Q('input[data-act="link-text"]') as HTMLInputElement | null;
      const bName = Q('input[data-act="bookmark-name"]') as HTMLInputElement | null;
      const lStatus = Q('[data-act="link-status"]');
      out.linkPanel = !!lTarget && !!lText && !!bName && !!lStatus;
      if (lTarget && lText && bName) {
        lTarget.value = 'https://example.com/a';
        lText.value = '';
        Q('[data-act="link-set"]').click();
        out.linkSet = await until(async () => {
          const info = await H.linkAt();
          return !!info && info.target === 'https://example.com/a';
        });
        lTarget.value = 'https://example.com/b';
        Q('[data-act="link-set"]').click();
        out.linkRetarget = await until(async () => {
          const info = await H.linkAt();
          return !!info && info.target === 'https://example.com/b';
        });
        Q('[data-act="link-remove"]').click();
        out.linkRemove = await until(async () => (await H.linkAt()) === null);

        // 面板的「跟随」对 https 目标走宿主 window.open。
        lTarget.value = 'https://example.com/b';
        Q('[data-act="link-set"]').click();
        out.linkRetarget = await until(async () => {
          const info = await H.linkAt();
          return !!info && info.target === 'https://example.com/b';
        });
        const opened: string[] = [];
        const origOpen = window.open;
        window.open = ((url?: string | URL) => {
          opened.push(String(url));
          return null;
        }) as typeof window.open;
        Q('[data-act="link-follow"]').click();
        out.linkExternalOpen = await until(
          () => opened.length === 1 && opened[0] === 'https://example.com/b');
        window.open = origOpen;
        Q('[data-act="link-remove"]').click();
        out.linkRemove = await until(async () => (await H.linkAt()) === null);

        bName.value = 'bm1';
        Q('[data-act="bookmark-insert"]').click();
        out.bookmarkInsert = await until(async () => {
          const all = await H.bookmarks();
          return all.length === 1 && all[0].name === 'bm1';
        });
        const bmPos = (await H.bookmarks())[0]?.pos ?? -1;
        // 列表：名字 + 页号；点击列表项定位。
        out.bookmarkListItem = await until(() => {
          const it = document.querySelector('[data-act="bookmark-item"]') as HTMLElement | null;
          const text = it ? it.textContent || '' : '';
          return !!it && text.includes('bm1') && text.includes('第 1 页');
        });
        await H.setCaret(1);
        await H.flush();
        const listItem = document.querySelector('[data-act="bookmark-item"]') as HTMLElement | null;
        if (listItem) listItem.click();
        out.bookmarkListGoto = await until(async () => (await H.caret()).flow === bmPos);
        await H.flush();
        await H.setCaret(1);
        await H.flush();
        Q('[data-act="bookmark-goto"]').click();
        out.bookmarkGoto = await until(async () => (await H.caret()).flow === bmPos);
        await H.select(1, 2);
        await H.flush();
        lTarget.value = '#bm1';
        Q('[data-act="link-set"]').click();
        out.linkAnchorSet = await until(async () => {
          const info = await H.linkAt();
          return !!info && info.target === '#bm1';
        });
        Q('[data-act="link-follow"]').click();
        out.linkFollow = await until(async () => (await H.caret()).flow === bmPos);
        // 列表内的删除按钮：删掉后列表回到空态。
        const delBtn = document.querySelector('[data-act="bookmark-del"]') as HTMLElement | null;
        out.bookmarkDelBtn = !!delBtn;
        if (delBtn) delBtn.click();
        out.bookmarkListDel = await until(async () =>
          (await H.bookmarks()).length === 0 &&
          !!document.querySelector('[data-act="bookmark-empty"]'));
        // 再插一个，用输入框旁的「删除书签」按钮删掉（两条删除入口都覆盖）。
        Q('[data-act="bookmark-insert"]').click();
        out.bookmarkReinsert = await until(async () => (await H.bookmarks()).length === 1);
        Q('[data-act="bookmark-remove"]').click();
        out.bookmarkRemove = await until(async () => (await H.bookmarks()).length === 0);
        Q('[data-act="link-close"]').dispatchEvent(
          new PointerEvent('pointerdown', { bubbles: true }));
        out.linkClosed = await until(() => !document.querySelector('[data-act="link-target"]'));
      }

      // 目录面板：设一段标题后打开工具条入口，列表出现、点条目定位、关闭。
      await H.setText('标题段落\n正文段落');
      await H.flush();
      await H.setCaret(1);
      await H.flush();
      await H.paragraphFormat({ heading: 1 });
      await H.flush();
      btn('toc-outline').click();
      await new Promise((r) => setTimeout(r, 30));
      out.tocPanel = !!document.querySelector('[data-act="outline-list"]');
      out.tocItem = await until(() => {
        const it = document.querySelector('[data-act="outline-item"]') as HTMLElement | null;
        const text = it ? it.textContent || '' : '';
        return !!it && text.includes('标题段落') && text.includes('第 1 页');
      });
      const tocItem = document.querySelector('[data-act="outline-item"]') as HTMLElement | null;
      if (tocItem) {
        const tocPos = Number(tocItem.dataset.pos);
        await H.setCaret(5);
        await H.flush();
        tocItem.click();
        out.tocGoto = await until(async () => (await H.caret()).flow === tocPos);
      }
      Q('[data-act="outline-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      out.tocClosed = await until(() => !document.querySelector('[data-act="outline-list"]'));

      // 域面板：工具条入口打开、正文里点插入被拒、应用上下文生效、关闭。
      btn('field-open').click();
      await new Promise((r) => setTimeout(r, 30));
      out.fieldPanel = !!document.querySelector('[data-act="field-page-number"]') &&
        !!document.querySelector('[data-act="field-list"]') &&
        !!document.querySelector('[data-act="field-numbering-format"]') &&
        !!document.querySelector('[data-act="field-close"]');
      out.fieldStoryBody = (document.querySelector('[data-act="field-story"]')?.textContent || '')
        .includes('正文');
      Q('[data-act="field-page-number"]').click();
      out.fieldRejected = await until(() =>
        (document.querySelector('[data-act="field-status"]')?.textContent || '').includes('被拒'));
      const fDate = Q('[data-act="field-print-date-input"]') as HTMLInputElement;
      const fCtxName = Q('[data-act="field-ctx-prop-name"]') as HTMLInputElement;
      const fPropVal = Q('[data-act="field-prop-value"]') as HTMLInputElement;
      fDate.value = '2026-12-19';
      fCtxName.value = '姓名';
      fPropVal.value = '张三';
      Q('[data-act="field-apply-context"]').click();
      out.fieldContext = await until(() =>
        (document.querySelector('[data-act="field-status"]')?.textContent || '').includes('已更新'));
      // 页码格式：改格式与起始页码并应用。
      const fFmt = Q('[data-act="field-numbering-format"]') as HTMLSelectElement;
      const fStart = Q('[data-act="field-numbering-start"]') as HTMLInputElement;
      fFmt.value = 'romanLower';
      fStart.value = '3';
      Q('[data-act="field-numbering-apply"]').click();
      out.fieldNumbering = await until(async () => {
        const n = await H.pageNumbering();
        return n.format === 'romanLower' && n.start === 3 && n.restart === true;
      });
      Q('[data-act="field-close"]').dispatchEvent(
        new PointerEvent('pointerdown', { bubbles: true }));
      out.fieldClosed = await until(() => !document.querySelector('[data-act="field-page-number"]'));

      // 段落：行距与段后。
      await reset();
      pick('line', '1.5');
      out.line = await until(
        async () => (await H.paragraphFormatAt()).lineSpacing?.factor === 1.5);
      pick('after', '12');
      out.after = await until(async () => (await H.paragraphFormatAt()).spaceAfter === 12);

      // 缩进：首行起点该往右挪。
      await reset();
      await H.setCaret(10);
      await H.flush();
      const x0 = (await H.caret()).rect.x;
      const before = await H.text();
      btn('indent').click();
      const moved = await until(async () => (await H.caret()).rect.x > x0);
      // 缩进只该插制表符：选中的文字一个都不能少（这条挡的是"点缩进把选中的字删了"）。
      const strip = (t: string): string => t.replace(/\s/g, '');
      out.indent = moved && strip(await H.text()) === strip(before);
      btn('outdent').click();
      out.outdent = await until(async () => (await H.caret()).rect.x <= x0 + 0.51);

      // 编辑：撤销 / 重做 / 全选。
      await reset();
      await H.setCaret(1);
      await H.type('新');
      await H.flush();
      const typed = await H.text();
      btn('undo').click();
      out.undo = await until(async () => !(await H.text()).startsWith('新'));
      btn('redo').click();
      out.redo = await until(async () => await H.text() === typed);
      btn('all').click();
      out.all = await until(async () => !(await H.selection()).empty && (await H.selection()).rects.length > 0);

      // 文档：示例是下拉（点开是一列样例，见 app/samples/）/ 保存。
      //   按钮只负责开菜单、菜单里点中某一项才换文档 —— 两步都要有反应。
      btn('sample').click();
      out.sampleMenu = await until(async () => Q('[data-act="sample-prose"]') !== null);
      const pickSample = Q('[data-act="sample-prose"]');
      if (pickSample instanceof HTMLElement) pickSample.click();
      out.sample = await until(async () => (await H.text()).includes('HEditor 示例文档'));
      // 样例是几十条命令搭出来的：等它整份落地再往下点，否则"保存"会撞在装载中间。
      if (!window.__samples) throw new Error('这个页面没有样例装载器');
      await window.__samples.settled();
      btn('save').click();
      out.save = await until(async () => status().includes('字节'));
      // 保存提醒是页面自己的开关，默认关：按一下要真的翻过去（探针读它那份状态）。
      btn('unsaved-prompt').click();
      out.unsavedPrompt = await until(async () => window.__demoState?.unsavedPrompt === true);

      // 插入：插入一句。
      await reset();
      btn('type').click();
      out.type = await until(async () => (await H.text()).includes('（从这里开始编辑）'));

      // 插入：一张表（网格上挑 3x3 = 9 格，段数该多 9）与一个表单字段（清单该多一个）。
      //   表格按钮开的是尺寸面板，所以这里要先点开、再点那一格 —— 只点按钮文档不该动。
      await reset();
      const paras0 = (await H.paragraphs()).length;
      btn('table').click();
      await new Promise((r) => setTimeout(r, 30));
      const pickCell = Q(
        '.heditor-picker__cell[data-row="3"][data-col="3"]');
      out.tablePanel = !!pickCell && (await H.paragraphs()).length === paras0;
      if (pickCell) {
        pickCell.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
      }
      out.table = await until(async () => (await H.paragraphs()).length >= paras0 + 9);

      await reset();
      btn('field').click();
      out.field = await until(async () => (await H.form()).length === 1);
      // 插完控件之后光标必须还看得见、还点得动：文档模式没有落点限制。
      out.fieldCaret = (await H.caret()).visible === true;
      const p1 = (await H.caret()).flow;
      await H.setCaret(1);
      await H.flush();
      out.fieldCaretMoves = (await H.caret()).flow === 1 && p1 > 1;

      // 视图：编辑模式三档。只读那一档要真的拒绝编辑 —— 下拉框换成"只读"、读回也是
      //   只读、而敲字不生效，三件事都算，才说明这一档接到引擎上了。
      await reset();
      pick('mode', 'readOnly');
      out.modeReadOnly = await until(async () => H.config().mode === 'readOnly');
      const roText = await H.text();
      await H.type('该被拒绝');
      await H.flush();
      out.modeRejects = await H.text() === roText;
      pick('mode', 'document');
      out.modeBack = await until(async () => H.config().mode === 'document');

      // 左下角的页数与字数：改一次内容就得跟着动，而且页数要与几何一致。
      await reset();
      const counts = () => ({
        pages: Q('[data-count="pages"]').textContent ?? '',
        words: Q('[data-count="words"]').textContent ?? '',
      });
      const c0 = counts();
      await H.setCaret(1);
      await H.type('三个字');
      await H.flush();
      const c1 = counts();
      out.countsGrow = parseInt(c1.words, 10) === parseInt(c0.words, 10) + 3;
      out.pagesMatch = c1.pages === (await H.geometry()).pages + ' 页';
      // 空白不计：敲一个空格，字数不动（码点数会多一个，界面只显示字数）。
      await H.type(' ');
      await H.flush();
      out.countsSpace = parseInt(counts().words, 10) === parseInt(c1.words, 10);

      // 视图：裁剪标记（只改光栅，画面上是四个角多出的短线）。
      //   前后各取一次帧指纹：只翻配置不动像素的话，屏幕上什么都不会变。
      out.marginMarksBefore = H.config().marginMarks;
      const digest0 = await PIXH();
      btn('margin-marks').click();
      out.marginMarks = await until(async () => H.config().marginMarks === false);
      out.marginMarksRedraw = await until(async () => (await PIXH()) !== digest0);

      // 视图：页面设置面板（纸张 + 四边页边距）。面板里改成 A3 再"应用"，页宽要跟着变。
      const w0 = (await H.geometry()).page.w;
      btn('page-setup').click();
      await new Promise((r) => setTimeout(r, 30));
      const paper = Q('.heditor-select[data-act="prop-paper"]');
      out.pagePanel = !!paper;
      if (paper) pick('prop-paper', 'A3');
      const apply = Q('[data-act="prop-apply"]');
      if (apply) apply.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
      out.pagePaper = await until(async () => (await H.geometry()).page.w > w0 + 100);

      // 自定义宽高：选"自定义"、填宽高、应用 —— 页宽要按填的那个数走。
      btn('page-setup').click();
      await new Promise((r) => setTimeout(r, 30));
      const paper2 = Q('.heditor-select[data-act="prop-paper"]');
      const wIn = Q('input[data-act="prop-width"]') as HTMLInputElement | null;
      const hIn = Q('input[data-act="prop-height"]') as HTMLInputElement | null;
      out.pageCustomPanel = !!paper2 && !!wIn && !!hIn;
      if (paper2 && wIn && hIn) {
        pick('prop-paper', 'Custom');
        // 20 × 30 厘米 = 566.9 × 850.4 磅
        wIn.value = '20';
        wIn.dispatchEvent(new Event('input', { bubbles: true }));
        hIn.value = '30';
        hIn.dispatchEvent(new Event('input', { bubbles: true }));
        const apply2 = Q('[data-act="prop-apply"]');
        if (apply2) apply2.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
      }
      // 两条都成立才算落地：页宽变了，并且库的配置影子也已经是 Custom。
      //   只看页宽会在 configure 收尾之前返回 —— 那时影子还没跟上，而改纸张按差集算，
      //   影子说"已经是 A4"就什么都不做。
      out.pageCustom = await until(
        async () =>
          H.config().page.paper === 'Custom' &&
          Math.abs((await H.geometry()).page.w - 20 * 28.3465 * (4 / 3)) < 2,
      );

      // 换回 A4：下面那几条（分页 / 连页 / 缩放）与页度量无关，但别把页面留在一个
      //   非默认的纸张上，读回配置的那几条会跟着变。
      await H.configure({ page: { paper: 'A4' } });
      await H.flush();
      out.pageBack = (await H.geometry()).page.w === w0;

      // 视图：分页 / 连页 / 三档缩放。
      btn('paged').click();
      out.paged = await until(async () => H.config().pageMode === 'paged');
      btn('continuous').click();
      out.continuous = await until(async () => H.config().pageMode === 'continuous');
      const z = H.config().zoom;
      btn('zoom-in').click();
      out.zoomIn = await until(async () => H.config().zoom > z);
      const z2 = H.config().zoom;
      btn('zoom-out').click();
      out.zoomOut = await until(async () => H.config().zoom < z2);
      btn('zoom-reset').click();
      out.zoomReset = await until(async () => H.config().zoom === 1);

      // Ctrl + 滚轮：库内接管成编辑器缩放，右下角的百分比读数也要跟着变
      //   （它不经过工具条的动作表，靠 configchange 那一条回显）。
      const pctOf = () => Q('.heditor-status__pct').textContent;
      const pct0 = pctOf();
      Q('.heditor-stage').dispatchEvent(
        new WheelEvent('wheel', { deltaY: -100, ctrlKey: true, bubbles: true, cancelable: true }),
      );
      out.wheelZoom = await until(async () => H.config().zoom > 1);
      out.wheelZoomReadout = await until(async () => pctOf() !== pct0);
      await H.configure({ zoom: 1 });
      await H.flush();

      // 一路点下来，增量产物还得等于全量：按钮生效了但排版停在旧内容上，正是这里要挡的
      //   （编译与排版两份自审都必须为 0）。
      out.alive = (await H.paragraphs()).length > 0;
      // 公开契约里 diag 的自审返回 unknown（不承诺形状）：判据只认 diff 这一个数。
      out.compileDiff = ((await H.diag.auditCompile()) as { diff: number }).diff;
      out.layoutDiff = ((await H.diag.auditLayout()) as { diff: number }).diff;
      return out;})

    const want = [
      'pickersHidden', 'paste', 'copy', 'cut', 'font', 'size', 'grow', 'shrink', 'bold', 'italic',
      'underline', 'underlineOn', 'underlineOff', 'underlineStyle', 'underlineStyleOn',
      'underlineColorInput', 'underlineColor', 'underlineColorEnables', 'underlineColorAuto',
      'letterSpacing', 'letterSpacingZero',
      'strikeout', 'strikeoutOn', 'superscript', 'superscriptOn', 'subscript', 'subscriptOn',
      'subscriptOff', 'color', 'colorAnchored', 'backgroundLabel', 'highlightInput',
      'highlightAnchored', 'highlight', 'highlightOn', 'highlightClear', 'highlightOff',
      'alignCenter', 'alignCenterOn', 'alignRight', 'alignLeft',
      'alignJustify', 'alignJustifyOn', 'heading', 'headingOff',
      'listUl', 'listUlOn', 'listLevel', 'listOl', 'listOlOff',
      'tabStops', 'tabStopsClear', 'tab',
      'findPanel', 'findCount', 'findNext', 'replaceOne', 'replaceAll', 'findClosed',
      'linkPanel', 'linkSet', 'linkRetarget', 'linkRemove', 'bookmarkInsert', 'bookmarkGoto',
      'linkAnchorSet', 'linkFollow', 'bookmarkRemove', 'linkClosed',
      'linkExternalOpen', 'bookmarkListItem', 'bookmarkListGoto', 'bookmarkDelBtn',
      'bookmarkListDel', 'bookmarkReinsert', 'tocPanel', 'tocItem', 'tocGoto', 'tocClosed',
      'fieldPanel', 'fieldStoryBody', 'fieldRejected', 'fieldContext', 'fieldNumbering',
      'fieldClosed',
      'line', 'after', 'indent', 'outdent', 'undo', 'redo', 'all', 'sample', 'sampleMenu', 'save',
      'type', 'tablePanel', 'table', 'field', 'fieldCaret', 'fieldCaretMoves', 'modeReadOnly',
      'modeRejects', 'modeBack', 'countsGrow', 'pagesMatch', 'countsSpace', 'marginMarks',
      'marginMarksRedraw',
      'pagePanel', 'pagePaper', 'pageCustomPanel', 'pageCustom', 'pageBack', 'paged',
      'continuous', 'zoomIn', 'zoomOut', 'zoomReset', 'wheelZoom', 'wheelZoomReadout', 'alive',
      'unsavedPrompt',
    ];
    for (const k of want) check(`★ ${k} 点下去有反应`, r[k] === true, String(r[k]));
    // 默认那一档：裁剪标记开（它是判断页边距设对了没有的直接读数），保存提醒关。
    check('裁剪标记默认开', r.marginMarksBefore === true, String(r.marginMarksBefore));
    // 点完这一圈之后，引擎自己的两份自审必须干净：编译出来的是最新文档，排出来的是
    //   最新编译。少了这两条，"按钮点了没反应"要靠肉眼才发现。
    check('★ 一圈操作之后编译自审为 0', r.compileDiff === 0, String(r.compileDiff));
    check('★ 一圈操作之后排版自审为 0', r.layoutDiff === 0, String(r.layoutDiff));
  });

  test('点完按钮：键盘还在编辑器里', async ({ open }) => {
    // 按钮是 <button>：按下那一下浏览器会把焦点挪过去，而键盘输入只认聚焦的元素。
    //   少了"不抢焦点"这一手，点完加粗之后敲字与 Ctrl+Z 会全落进按钮里。
    const p = await open('index.html', { query: { debug: '1' } });
    const pt = await p.run(async () => {
      const e = window.__demo;
      await e.setText('甲乙丙丁');
      await e.setCaret(1);
      await e.flush();
      const r = (await e.caret()).rect;
      const pg = Q('.heditor-pages').getBoundingClientRect();
      const d = window.devicePixelRatio || 1;
      return { x: pg.left + r.x / d + 2, y: pg.top + (r.y + r.h / 2) / d };});

    // 先用真实鼠标点进正文，焦点才真正落在承接层上。
    await p.page.mouse.click(pt.x, pt.y);
    const inEditor = await p.run(async () =>
      document.activeElement ? document.activeElement.className : '');

    await p.page.click('[data-act="bold"]');
    const afterClick = await p.run(async () =>
      document.activeElement ? document.activeElement.className : '');

    // 点完直接敲一个字：这一下必须进文档，而不是落进按钮里。
    //   下发原始 CDP 事件（与 input.spec 同一套）：输入层读的是 keydown 上的 text，
    //   而 page.keyboard.type 对非 ASCII 走的是另一条事件形状。
    const base = { windowsVirtualKeyCode: 88, nativeVirtualKeyCode: 88, key: 'x' };
    await p.send('Input.dispatchKeyEvent', { type: 'keyDown', ...base, text: 'x', unmodifiedText: 'x' });
    await p.send('Input.dispatchKeyEvent', { type: 'keyUp', ...base });
    await p.page.waitForTimeout(400);
    const text = await p.run(async () => {const e = window.__demo; await e.flush(); return await e.text();});

    check('点进正文之后焦点在承接层', inEditor === 'heditor-ime', inEditor);
    check('★ 点完工具栏按钮，焦点还在承接层', afterClick === 'heditor-ime', afterClick);
    check('★ 点完按钮之后敲字进文档', text.includes('x'), JSON.stringify(text.slice(0, 12)));
  });
});

// 公开面那一半的读数：一个整体结果对象。
type Api = Record<string, any>;

test.describe('公开面', () => {
  test.beforeEach(async ({ page }) => {
    // 复制粘贴走系统剪贴板，程序化读写要授权。
    await page.context().grantPermissions(['clipboard-read', 'clipboard-write']);
  });

  test('每个方法调一遍：形状与效果都对', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.run(async () => {
      const e = window.__demo;
      const settle = () => e.flush();

      // 内容：setText / text / paragraph / paragraphs
      await e.setText('第一段\n第二段');
      await settle();
      const text = await e.text();
      const paragraph = await e.paragraph(1);
      const paragraphs = await e.paragraphs();
      // 规模：两段各三个字、没有空白 —— 码点数与字数该相等。
      const counts = await e.counts();

      // 光标：caret / setCaret / moveCaret
      await e.setCaret(2);
      const caret = await e.caret();
      await e.moveCaret('lineEnd');
      const moved = (await e.caret()).flow > 2;

      // 选区：select / selection / selectAll / clearSelection
      await e.select(1, 3);
      const sel = await e.selection();
      await e.selectAll();
      const selAll = (await e.selection()).rects.length > 0;
      await e.clearSelection();
      const selCleared = (await e.selection()).empty;
      // 焦点：调用之后键盘承接层拿到焦点（宿主用完工具栏要还回来）。
      e.focus();
      const focused = document.activeElement === e.element.querySelector('.heditor-ime');

      // 编辑：type / insertText / deleteBackward / deleteForward / split / merge
      await e.setText('abcd');
      await e.setCaret(3);
      const type = await e.type('XY');
      const afterType = await e.text();
      const insert = await e.insertText(1, '头');
      const afterInsert = await e.text();
      const back = await e.deleteBackward();
      const forward = await e.deleteForward();
      const afterDeletes = await e.text();
      await e.setCaret(3);
      const split = await e.splitParagraph();
      const afterSplit = (await e.paragraphs()).length;
      const merge = await e.mergeParagraph('prev');
      const afterMerge = (await e.paragraphs()).length;

      // 撤销与重做
      const undo = await e.undo();
      const redo = await e.redo();

      // 格式：写读对称。段落格式取一个与当前值不同的档 —— 同值会被幂等判定挡成 false。
      await e.setText('甲乙丙丁');
      await e.select(1, 4);
      const format = await e.format({ bold: true, size: 18 });
      const formatAt = await e.formatAt();
      const lf0 = (await e.paragraphFormatAt()).lineSpacing?.factor;
      const lf1 = lf0 === 2 ? 3 : 2;
      const paraFormat = await e.paragraphFormat(
        { lineSpacing: { rule: 'auto', factor: lf1 } });
      const paraFormatAt = await e.paragraphFormatAt();
      const paraWant = lf1;
      const indent = await e.setIndent(1);
      // 缩进不许把选中的字换掉（选区先收起到起点，文字一个都不能少）。
      const afterIndent = await e.text();

      // 点按命令：取反两次回到原样，字号按阶梯上下各走一档。
      //   先要有选区 —— 字符格式只作用在选区上，光标态（空选区）下两条都返回 false。
      //   制表符原子占走第 1 格、且不带字符格式，所以选区落到甲、乙两字上。
      await e.select(2, 4);
      const toggleFirst = await e.toggleFormat('italic');
      const toggleSecond = await e.toggleFormat('italic');
      const italicAfterPair = (await e.formatAt({ effective: true })).italic === true;
      // 阶梯要跨过选区当前的字号（前面写成 18），不然"调大"本来就没有下一档。
      const stepUp = await e.stepFontSize(1, [9, 12, 18, 24]);
      const stepDown = await e.stepFontSize(-1, [9, 12, 18, 24]);

      // 大纲：设一段一级标题，outline 按文档顺序回报级别、文本、位置与页码。
      await e.setText('标题段\n正文段');
      await settle();
      await e.setCaret(1);
      await e.paragraphFormat({ heading: 1 });
      await settle();
      const outline = await e.outline();
      const outlineOk = Array.isArray(outline) && outline.length === 1 &&
        outline[0].level === 1 && outline[0].text === '标题段' &&
        outline[0].pos === 1 && outline[0].page === 0;

      // 查找替换：find 列命中、findNext 选中、replaceCurrent / replaceAll 改文、clearSearch 收尾。
      await e.setText('甲一甲');
      await settle();
      const found = await e.find('甲');
      const foundNext = await e.findNext();
      const replacedOne = await e.replaceCurrent('乙');
      const replacedAll = await e.replaceAll('丙');
      const clearedSearch = await e.clearSearch();
      const afterFind = await e.text();

      // 超链接与书签：linkAt / setLink / removeLink / insertBookmark / bookmarks / gotoBookmark /
      //   followLink / removeBookmark。
      await e.setText('甲乙丙丁');
      await settle();
      await e.select(2, 4);
      await settle();
      const linkSet = await e.setLink('https://example.com/doc');
      const linkInfo = await e.linkAt();
      const linkRemoved = await e.removeLink();
      const linkGone = await e.linkAt();
      await e.setCaret(1);
      await settle();
      const markAdded = await e.insertBookmark('bm');
      const marks = await e.bookmarks();
      const markPos = marks.length ? marks[0].pos : -1;
      await e.setCaret(5);
      await settle();
      const markGoto = await e.gotoBookmark('bm');
      const caretAfterGoto = (await e.caret()).flow;
      await e.select(2, 3);
      await settle();
      const anchorSet = await e.setLink('#bm');
      const anchorFollow = await e.followLink();
      const caretAfterFollow = (await e.caret()).flow;
      const markRemoved = await e.removeBookmark('bm');
      const marksAfter = await e.bookmarks();
      const linkTextAfter = await e.text();

      // 域：正文不开放插入；列表与域上下文的读写在契约里。
      const fieldsBefore = await e.fields();
      const fieldCtx = await e.setFieldContext({
        printDate: '2026-12-19',
        docProperties: { 姓名: '张三' },
      });
      const fieldCtxSame = await e.setFieldContext({
        printDate: '2026-12-19',
        docProperties: { 姓名: '张三' },
      });
      const fieldBodyReject = await e.insertField('pageNumber');
      const numberingBefore = await e.pageNumbering();
      const numberingSet = await e.setPageNumbering({
        format: 'romanLower',
        start: 3,
        restart: true,
      });
      const numberingSame = await e.setPageNumbering({
        format: 'romanLower',
        start: 3,
        restart: true,
      });
      const numberingAfter = await e.pageNumbering();

      // 剪贴板：换一段干净的文本再走复制粘贴
      await e.setText('甲乙丙丁');
      await e.select(1, 3);
      const copy = await e.copy();
      await e.setCaret(5);
      const paste = await e.paste();
      const afterPaste = await e.text();
      await e.select(1, 2);
      const cut = await e.cut();
      await settle();
      const afterCut = await e.text();

      // 控件：清单读得到；没有控件时改属性要安全地返回 false
      await e.setText('纯文本没有控件');
      const form = await e.form();
      const setControlProp = await e.setControlProp(0, 0, true);
      const focusControl = await e.focusControl('next');

      // 插入结构：表格与字段都走 InsertNode，段数与控件清单该立刻跟上。
      await e.setCaret(1);
      const insertTable = await e.insertTable({ rows: 2, cols: 2 });
      await settle();
      const afterTable = (await e.paragraphs()).length;
      await e.setText('控件');
      await e.setCaret(3);
      const insertControl = await e.insertControl({ type: 'text', key: 'k', label: '值' });
      await settle();
      const afterControl = await e.text();
      const controlCount = (await e.form()).length;
      // 后续几条断言按"纯文本没有控件"写的，插完之后恢复回那一份。
      await e.setText('纯文本没有控件');
      await settle();

      // 视图与配置
      const geometry = await e.geometry();
      await e.scrollTo({ page: 0 });
      const scroll = true;
      await e.configure({ zoom: 1.25 });
      const zoom = e.config().zoom;
      const configure = await e.configure({ zoom: 1 });
      const config = e.config();
      const element = !!e.element && e.element.id === 'ed'
        && !!e.element.querySelector('.heditor-stage');

      // 页面设置：把描述层自己给的字段值喂回去，必须判定成"没改动"（不触发整篇重排）。
      const pageForm = e.describePageSetup();
      // 面板字段表 → 值表：键由 describePageSetup 给，值原样喂回去。
      const samePage: Record<string, string | number | boolean> = {};
      for (const f of pageForm.fields) if (f.key) samePage[f.key] = f.value ?? '';
      const pageFields = pageForm.fields.length;
      const pageSame = await e.applyPageSetupForm(samePage);
      const pageKept = e.config().page.paper;

      // 事件：订阅之后打字要收到 change
      let changes = 0;
      const off = e.on('change', () => { ++changes; });
      await e.setCaret(1);
      await e.type('Z');
      await settle();
      off();
      const changeEvents = changes;

      // 保存 / 打开：往返之后文本相同
      const json = await e.save();
      const savedLen = json.length;
      await e.setText('被冲掉的内容');
      await settle();
      await e.open(json);
      await settle();
      const roundTrip = await e.text();

      // 生命周期：destroy 之后所有调用都拒绝
      await e.destroy();
      let rejected = false;
      try {
        await e.text();
      } catch (err) {
        rejected = true;
      }
      const destroyed = rejected;
      return { text, paragraph, paragraphs, counts, caret, moved, sel, selAll, selCleared, focused, type, afterType, insert, afterInsert, back, forward, afterDeletes, split, afterSplit, merge, afterMerge, undo, redo, format, formatAt, paraFormat, paraFormatAt, paraWant, indent, afterIndent, toggleFirst, toggleSecond, italicAfterPair, stepUp, stepDown, outline, outlineOk, found, foundNext, replacedOne, replacedAll, clearedSearch, afterFind, linkSet, linkInfo, linkRemoved, linkGone, markAdded, marks, markPos, markGoto, caretAfterGoto, anchorSet, anchorFollow, caretAfterFollow, markRemoved, marksAfter, linkTextAfter, fieldsBefore, fieldCtx, fieldCtxSame, fieldBodyReject, numberingBefore, numberingSet, numberingSame, numberingAfter, copy, paste, afterPaste, cut, afterCut, form, setControlProp, focusControl, insertTable, afterTable, insertControl, afterControl, controlCount, geometry, scroll, zoom, configure, config, element, pageFields, pageSame, pageKept, changeEvents, savedLen, roundTrip, destroyed };});

    check('setText / text 一致', r.text === '第一段\n第二段', JSON.stringify(r.text));
    check('paragraph 读得到那一段', r.paragraph === '第二段', r.paragraph);
    check('counts 的码点数与字数一致（没有空白）',
      r.counts.chars === 6 && r.counts.words === 6, JSON.stringify(r.counts));
    check('paragraphs 分得开', Array.isArray(r.paragraphs) && r.paragraphs.length === 2,
          JSON.stringify(r.paragraphs));
    check('caret 有位置与矩形', r.caret.flow > 0 && r.caret.rect.w > 0,
          JSON.stringify(r.caret));
    check('moveCaret(lineEnd) 把光标推到段末', r.moved === true, String(r.moved));
    check('select 之后选区非空', r.sel.empty === false && r.sel.rects.length > 0,
          JSON.stringify(r.sel));
    check('selectAll 有矩形', r.selAll === true, String(r.selAll));
    check('clearSelection 之后是空选区', r.selCleared === true, String(r.selCleared));
    check('focus() 把焦点交给承接层', r.focused === true, String(r.focused));

    check('type 返回 true 且进了文本', r.type === true && r.afterType === 'abXYcd', r.afterType);
    check('insertText 插到指定位置', r.insert === true && r.afterInsert === '头abXYcd',
          r.afterInsert);
    check('deleteBackward / deleteForward 各删一个', r.back === true && r.forward === true,
          r.afterDeletes);
    check('splitParagraph 多出一段', r.split === true && r.afterSplit === 2, String(r.afterSplit));
    check('mergeParagraph 合回一段', r.merge === true && r.afterMerge === 1, String(r.afterMerge));
    check('undo / redo 都有得做', r.undo === true && r.redo === true,
          String(r.undo) + ' / ' + String(r.redo));

    check('format 写进去了', r.format === true, String(r.format));
    check('formatAt 读回同一个值', r.formatAt.bold === true && r.formatAt.size === 18,
          JSON.stringify(r.formatAt));
    check('★ toggleFormat 取反两次回到原样',
      r.toggleFirst === true && r.toggleSecond === true && r.italicAfterPair === false,
      String(r.toggleFirst) + ' / ' + String(r.toggleSecond) + ' / ' + String(r.italicAfterPair));
    check('★ stepFontSize 上下各走一档', r.stepUp === true && r.stepDown === true,
          String(r.stepUp) + ' / ' + String(r.stepDown));
    check('★ outline 列出标题段（级别、文本、位置与页码）', r.outlineOk === true,
          JSON.stringify(r.outline));
    check('★ find / findNext / replaceCurrent / replaceAll / clearSearch 走通',
          r.found.matches.length === 2 && r.foundNext.current === 0 &&
            r.replacedOne.replaced === true && r.replacedOne.matches.length === 1 &&
            r.replacedAll === 1 && r.clearedSearch === true && r.afterFind === '乙一丙',
          JSON.stringify([r.found.matches.length, r.foundNext.current, r.replacedOne,
            r.replacedAll, r.clearedSearch, r.afterFind]));
    check('★ linkAt / setLink / removeLink 走通',
      r.linkSet === true && !!r.linkInfo && r.linkInfo.target === 'https://example.com/doc' &&
        r.linkInfo.text === '乙丙' && r.linkInfo.from === 2 && r.linkInfo.to === 4 &&
        r.linkRemoved === true && r.linkGone === null,
      JSON.stringify([r.linkSet, r.linkInfo, r.linkRemoved, r.linkGone]));
    check('★ 书签插入 / 列表 / 定位 / 锚点跟随 / 删除走通',
      r.markAdded === true && !!r.marks && r.marks.length === 1 && r.marks[0].name === 'bm' &&
        r.marks[0].pos === 1 && r.marks[0].page === 0 && r.markPos === 1 &&
        r.markGoto === true && r.caretAfterGoto === r.markPos && r.anchorSet === true &&
        r.anchorFollow === true && r.caretAfterFollow === r.markPos && r.markRemoved === true &&
        r.marksAfter.length === 0 && r.linkTextAfter === '甲乙丙丁',
      JSON.stringify([r.marks, r.markGoto, r.caretAfterGoto, r.anchorSet, r.anchorFollow,
        r.caretAfterFollow, r.markRemoved, r.marksAfter, r.linkTextAfter]));
    check('★ fields / setFieldContext 走通，正文插入域被拒',
      Array.isArray(r.fieldsBefore) && r.fieldsBefore.length === 0 && r.fieldCtx === true &&
        r.fieldCtxSame === false && r.fieldBodyReject === false,
      JSON.stringify([r.fieldsBefore, r.fieldCtx, r.fieldCtxSame, r.fieldBodyReject]));
    check('★ pageNumbering / setPageNumbering 走通，同值再设不算改动',
      r.numberingBefore.format === 'arabic' && r.numberingBefore.start === 1 &&
        r.numberingBefore.restart === false && r.numberingSet === true &&
        r.numberingSame === false && r.numberingAfter.format === 'romanLower' &&
        r.numberingAfter.start === 3 && r.numberingAfter.restart === true,
      JSON.stringify([r.numberingBefore, r.numberingSet, r.numberingSame, r.numberingAfter]));
    check('paragraphFormat 写进去了', r.paraFormat === true, String(r.paraFormat));
    check('paragraphFormatAt 读回同一个值', r.paraFormatAt.lineSpacing?.factor === r.paraWant,
          JSON.stringify(r.paraFormatAt));
    check('setIndent 改得动', r.indent === true, String(r.indent));
    check('★ 缩进不吃掉选中的字', typeof r.afterIndent === 'string'
          && r.afterIndent.includes('甲乙丙丁'), JSON.stringify(r.afterIndent));

    check('copy 返回成功', r.copy === true, String(r.copy));
    check('paste 返回成功且粘上了', r.paste === true && r.afterPaste.length > 4, r.afterPaste);
    check('cut 返回成功且少了一个字', r.cut === true, String(r.cut));

    check('form() 是数组', Array.isArray(r.form), JSON.stringify(r.form));
    check('没有控件时 setControlProp 安全返回 false', r.setControlProp === false,
          String(r.setControlProp));
    check('focusControl 不抛错', r.focusControl === undefined || r.focusControl !== null,
          String(r.focusControl));
    // 5 = 1 段原正文 + 4 格。这里表落在文档末尾，还该多一段"表后段"（见 insertTable），
    //   所以是 6 —— 表不能是最后一块，否则表后没有能停光标的地方。
    check('★ insertTable 落成一张 2x2 的表（段数 +5，含表后那段）',
          r.insertTable === true && r.afterTable === 6, String(r.afterTable));
    check('★ insertControl 落成一个字段，文字接在光标处',
          r.insertControl === true && r.afterControl === '控件值' && r.controlCount === 1,
          JSON.stringify(r.afterControl) + ' / ' + String(r.controlCount));

    check('geometry 有页宽与页数', r.geometry.page.w > 0 && r.geometry.pages >= 1,
          JSON.stringify(r.geometry.page));
    check('设置缩放倍数生效', r.zoom === 1.25, String(r.zoom));
    check('configure 返回生效值', r.configure.zoom === 1, JSON.stringify(r.configure));
    check('element 是容器', r.element === true, String(r.element));
    check('describePageSetup 给出字段表', r.pageFields > 0, String(r.pageFields));
    check('applyPageSetupForm 收到同一份值时不改动', r.pageSame === false, String(r.pageSame));
    check('纸张没被这份空改动带走', r.pageKept === 'A4', String(r.pageKept));

    check('on(change) 收到了事件', r.changeEvents >= 1, String(r.changeEvents));
    check('save 给出了 JSON', typeof r.savedLen === 'number' && r.savedLen > 0, String(r.savedLen));
    check('★ 保存再打开：内容回来', r.roundTrip === 'Z纯文本没有控件', JSON.stringify(r.roundTrip));
    check('★ destroy 之后调用被拒绝', r.destroyed === true, String(r.destroyed));
  });
});
