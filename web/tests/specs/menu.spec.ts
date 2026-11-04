// 右键菜单判据：三份菜单怎么选、动作真的落到文档上、属性面板一进一出、键盘与关闭时机。
//
// 为什么单独一份：这一层的失败形态全是"菜单弹出来了但按下去没反应"—— 落点判错时弹的是
//   正文那份菜单，禁用态算错时"删最后一行"照样能点（引擎会拒，但界面上只是"点了没反应"），
//   面板取值没回填时改一次再打开还是旧值。这三种都不会抛异常，只能按"弹了什么、点了之后
//   文档变没变"来判。
import { check } from '../support/check';
import { expect, test } from '../support/probe';

test.describe('右键菜单', () => {
  test('表格：格内右键认出表格，只剩一行时删行置灰，插行动作真的落到文档', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙');
      await H.flush();
      await H.setCaret(3);
      await H.insertTable({ rows: 1, cols: 2 });
      await H.flush();
      // 段号稳定：0 是正文，1、2 是这一行的两格。
      await H.setCaret(7);
      await H.flush();
      await D.stopBlink();
      const c = await H.caret();
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height,
               x: c.rect.x, y: c.rect.y, h: c.rect.h };
    });
    // 落在格里（光标之后几个像素，避开格左边那条"选整格"的边距带）。
    const px = geo.left + (geo.x + 8) * geo.sx;
    const py = geo.top + (geo.y + geo.h / 2) * geo.sy;
    await p.page.mouse.click(px, py, { button: 'right' });

    const menu = p.page.locator('.heditor-menu');
    await expect(menu).toBeVisible();
    await expect(menu.locator('.heditor-menu__heading').first()).toHaveText('表格 1 × 2');

    const delRow = menu.locator('.heditor-menu__item', { hasText: '删除本行' });
    check('★ 只剩一行时「删除本行」是灰的',
          (await delRow.getAttribute('aria-disabled')) === 'true',
          String(await delRow.getAttribute('aria-disabled')));
    check('两列的表「删除本列」点得动',
          (await menu.locator('.heditor-menu__item', { hasText: '删除本列' })
            .getAttribute('aria-disabled')) !== 'true', 'disabled');
    check('没有整格选区时「合并单元格」是灰的',
          (await menu.locator('.heditor-menu__item', { hasText: '合并单元格' })
            .getAttribute('aria-disabled')) === 'true', 'not disabled');

    await menu.locator('.heditor-menu__item', { hasText: '在下方插入行' }).click();
    const rows = await p.run(async () => (await H.tableState()).rows);
    check('★ 菜单里的「插入行」真的插了一行', rows === 2, String(rows));
    check('点完动作菜单就收起来了', !(await menu.isVisible()), '菜单还开着');

    // 撤销要能一次回到插入之前（一个动作 = 一步撤销）。
    const back = await p.run(async () => {
      await H.undo(); await H.flush();
            return (await H.tableState()).rows;
    });
    check('★ 一步撤销回到一行', back === 1, String(back));
  });

  test('控件：右键控件出控件菜单，属性面板回填现状并改得动标签', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙');
      await H.flush();
      await H.setCaret(2);
      await H.insertControl({ type: 'checkBox', key: 'c1', label: '同意' });
      await H.flush();
      await D.stopBlink();
      const c = (await D.controls()).items[0];
      const rect = c.rects[0];
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      // 控件矩形是磅；sx 是"CSS 像素 / 设备像素"，所以还要乘 ZOOM() 才到客户端坐标。
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height,
               Z: ZOOM(), x: rect.x, y: rect.y, w: rect.w, h: rect.h };
    });
    const px = geo.left + (geo.x + geo.w / 2) * geo.Z * geo.sx;
    const py = geo.top + (geo.y + geo.h / 2) * geo.Z * geo.sy;
    await p.page.mouse.click(px, py, { button: 'right' });

    const menu = p.page.locator('.heditor-menu');
    await expect(menu).toBeVisible();
    await expect(menu.locator('.heditor-menu__heading').first()).toHaveText('控件 checkBox');
    // 单控件的勾选态是菜单里的一项（勾选 / 取消勾选），与属性面板分工不同。
    await expect(menu.locator('.heditor-menu__item', { hasText: '勾选' }).first()).toBeVisible();

    await menu.locator('.heditor-menu__item', { hasText: '属性…' }).click();
    const label = p.page.locator('[data-act="prop-label"]');
    await expect(label).toBeVisible();
    check('★ 属性面板回填了现有标签', (await label.inputValue()) === '同意',
          await label.inputValue());
    check('只读开关在面板里（默认关）',
          await p.page.locator('[data-act="prop-readonly"]').isChecked() === false, 'checked');

    await label.fill('同意条款');
    await p.page.locator('[data-act="prop-apply"]').click();
    // 提交是异步下发的：紧接着读会读到提交之前的那一份，等它落到文档上再断言。
    await expect
      .poll(async () => {
        const now = await p.run(async () => (await H.form()).map((c) => ({ label: c.label })));
        return now[0]?.label;
      })
      .toBe('同意条款');
    const form = await p.run(async () => (await H.form()).map((c) => ({ label: c.label })));
    check('★ 面板改了标签并落到文档', form[0]?.label === '同意条款', JSON.stringify(form));
    check('面板按完就收起来了', (await p.page.locator('.heditor-props').count()) === 0,
          'panel still there');
  });

  test('键盘与关闭时机：方向键走项、Esc 关、点外面关', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙');
      await H.setCaret(2);
      await H.flush();
      await D.stopBlink();
      const c = await H.caret();
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height,
               x: c.rect.x, y: c.rect.y, h: c.rect.h };
    });
    const px = geo.left + (geo.x + 2) * geo.sx;
    const py = geo.top + (geo.y + geo.h / 2) * geo.sy;
    const menu = p.page.locator('.heditor-menu');

    await p.page.mouse.click(px, py, { button: 'right' });
    await expect(menu).toBeVisible();
    const first = await p.page.locator('.heditor-menu__item--active').first().textContent();
    check('★ 打开时第一项就高亮（键盘可以直接走）', !!first, String(first));
    await p.page.keyboard.press('ArrowDown');
    const second = await p.page.locator('.heditor-menu__item--active').first().textContent();
    check('★ 方向键换了一项', second !== first, String(first) + ' → ' + String(second));

    await p.page.keyboard.press('Escape');
    await expect(menu).toBeHidden();
    check('Esc 关掉菜单', !(await menu.isVisible()), '还开着');

    await p.page.mouse.click(px, py, { button: 'right' });
    await expect(menu).toBeVisible();
    await p.page.mouse.click(4, 4);
    await expect(menu).toBeHidden();
    check('点菜单外面关掉', !(await menu.isVisible()), '还开着');
  });
});

test.describe('菜单的分组与多级位置', () => {
  test('空白处右键：第一项不是那条空分割线', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.page.mouse.click(600, 500, { button: 'right' });
    const menu = p.page.locator('.heditor-menu');
    await expect(menu).toBeVisible();
    const firstClass = await p.page.evaluate(() => {
      const list = document.querySelector('.heditor-menu > .heditor-menu__list');
      const first = list ? list.firstElementChild : null;
      return first ? first.className : '';
    });
    check('★ 顶上没有多余的分割线', !firstClass.includes('heditor-menu__sep'), firstClass);
  });

  test('二级贴着触发它的那一行（一级很长时也不跑到菜单顶部）', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 右键落在页面上部：一级有十七项，"插入"在最后一行，离菜单顶很远。
    await p.page.mouse.click(600, 220, { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();

    const sub = p.page.locator('.heditor-menu__item', { hasText: '插入' }).first();
    await sub.hover();
    await p.page.waitForTimeout(350);

    const box = await p.page.evaluate(() => {
      const row = Array.from(document.querySelectorAll('.heditor-menu__item'))
        .find((el) => (el.textContent || '').includes('插入'));
      const list = row && row.querySelector('.heditor-menu__list--sub');
      const root = document.querySelector('.heditor-menu');
      if (!row || !list || !root) return null;
      const rr = row.getBoundingClientRect();
      const lr = list.getBoundingClientRect();
      return { rowTop: rr.top, listTop: lr.top, listBottom: lr.bottom,
               menuTop: root.getBoundingClientRect().top,
               vh: window.innerHeight };
    });
    check('二级开出来了', !!box, String(box));
    check('★ 二级贴着触发它的那一行（差在十来个像素内）',
          !!box && Math.abs(box.listTop - box.rowTop) <= 12, JSON.stringify(box));
    check('★ 二级没有跑到一级顶部（两者相差一整段菜单）',
          !!box && box.listTop - box.menuTop > 100, JSON.stringify(box));

    // 移进二级：不该被收掉。
    const leaf = p.page.locator('.heditor-menu__list--sub:not([hidden]) .heditor-menu__item').first();
    await leaf.hover();
    await p.page.waitForTimeout(300);
    const opened = await p.page.locator('.heditor-menu__list--sub:not([hidden])').count();
    check('★ 鼠标移进二级，二级还在', opened === 1, String(opened));
  });

  test('二级比视口还高：整块夹进视口（或内部滚动），不留点不到的项', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' }, viewport: { width: 900, height: 420 } });
    await p.page.mouse.click(450, 330, { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();

    const sub = p.page.locator('.heditor-menu__item', { hasText: '插入' }).first();
    await sub.hover();
    await p.page.waitForTimeout(350);

    const box = await p.page.evaluate(() => {
      const row = Array.from(document.querySelectorAll('.heditor-menu__item'))
        .find((el) => (el.textContent || '').includes('插入'));
      const list = row && row.querySelector('.heditor-menu__list--sub');
      if (!row || !list) return null;
      const lr = list.getBoundingClientRect();
      return { top: lr.top, bottom: lr.bottom, vh: window.innerHeight,
               overflow: getComputedStyle(list).overflowY, h: lr.height };
    });
    check('二级开出来了', !!box, String(box));
    check('★ 二级的顶边没跑到视口外', !!box && box.top >= 0, JSON.stringify(box));
    check('★ 二级的下边没超出视口（最下面那项点得到）',
          !!box && box.bottom <= box.vh, JSON.stringify(box));
  });

  test('右键下拉控件：只出菜单，不叠一个值面板', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲乙丙');
      await H.setCaret(4);
      await H.flush();
      await H.insertControl({ type: 'dropdownList', key: 'dd',
                              options: [{ value: 'a', label: '选项甲' }] });
      await H.flush();
      await D.stopBlink();
      const q = (await D.controls()).items[0].rects[0];
      const cv = FRAME();
      const r = cv.getBoundingClientRect();
      return { left: r.left, top: r.top, Z: ZOOM(), cx: q.x + q.w / 2, cy: q.y + q.h / 2 };
    });
    await p.page.mouse.click(geo.left + geo.cx * geo.Z, geo.top + geo.cy * geo.Z,
                             { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();
    const panel = await p.page.locator('.heditor-popover--control').count();
    check('★ 右键不再弹值面板（不叠两块浮层）', panel === 0, String(panel));
  });
});

test.describe('菜单的高亮走向', () => {
  test('悬停在置灰项上：前一项的高亮收掉', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      await H.setCaret(6);
      await H.flush();
      await D.stopBlink();
      const q = CARET();
      const fr = FRAME().getBoundingClientRect();
      return { left: fr.left, top: fr.top, x: q.x, y: q.y, h: q.h };
    });
    await p.page.mouse.click(geo.left + geo.x + 4, geo.top + geo.y + geo.h / 2,
                             { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();
    const actives = () => p.page.evaluate(() =>
      Array.from(document.querySelectorAll('.heditor-menu__item--active')).map(
        (el) => (el.textContent || '').trim()));

    await p.page.locator('.heditor-menu__item', { hasText: '删除本行' }).first().hover();
    await expect.poll(actives).toEqual(['删除本行']);

    // 没有格选区时"合并单元格"是置灰的：停上去不能留着上一项亮着。
    const off = p.page.locator('.heditor-menu__item--off', { hasText: '合并单元格' }).first();
    await expect(off).toBeVisible();
    await off.hover();
    await p.page.waitForTimeout(200);
    const after = await actives();
    check('★ 停在置灰项上：前一项的高亮收掉了（不亮着一条点不动的）',
          after.length === 0, JSON.stringify(after));
  });

  test('点开带二级的那一项：高亮留在父项，不跳到二级第一项', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.page.mouse.click(700, 400, { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();
    await p.page.locator('.heditor-menu__item', { hasText: '插入' }).first().click();
    await p.page.waitForTimeout(250);
    const r = await p.page.evaluate(() => {
      const sub = document.querySelector('.heditor-menu__list--sub:not([hidden])');
      const active = Array.from(document.querySelectorAll('.heditor-menu__item--active'));
      return {
        open: !!sub,
        inSub: active.filter((el) => el.closest('.heditor-menu__list--sub')).length,
        labels: active.map((el) => (el.textContent || '').trim()),
      };
    });
    check('二级开出来了', r.open === true, String(r.open));
    check('★ 高亮没跳到二级第一项（鼠标还在父项上）', r.inSub === 0, JSON.stringify(r));
    check('★ 父项自己是亮的', r.labels.length === 1 && r.labels[0].includes('插入'),
          JSON.stringify(r.labels));
  });
});

test.describe('菜单的高亮走向', () => {
  test('二级打开之后，一级那一项一直亮着', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    await p.page.mouse.click(700, 400, { button: 'right' });
    await expect(p.page.locator('.heditor-menu')).toBeVisible();
    await p.page.locator('.heditor-menu__item', { hasText: '插入' }).first().click();
    await p.page.waitForTimeout(250);

    // 手移进二级、停在其中一项上：一级那一项必须仍然亮着（这是一条路下来的）。
    const leaf = p.page.locator('.heditor-menu__list--sub:not([hidden]) .heditor-menu__item').first();
    await leaf.hover();
    await p.page.waitForTimeout(250);
    const r = await p.page.evaluate(() => {
      const row = Array.from(document.querySelectorAll('.heditor-menu__item')).find(
        (el) => (el.textContent || '').trim().startsWith('插入'),
      );
      const active = Array.from(document.querySelectorAll('.heditor-menu__item--active'));
      return {
        parentLit: !!row && row.classList.contains('heditor-menu__item--active'),
        inSub: active.filter((el) => el.closest('.heditor-menu__list--sub')).length,
        total: active.length,
      };
    });
    check('★ 手移进二级之后，一级那一项仍然亮着', r.parentLit === true, JSON.stringify(r));
    check('二级里亮着的只有指针下那一项', r.inSub === 1 && r.total === 2, JSON.stringify(r));

    // 移回一级的另一项：二级收起来，那一条高亮跟着灭（不是留着一条尾巴）。
    await p.page.locator('.heditor-menu__item', { hasText: '撤销' }).first().hover();
    await p.page.waitForTimeout(300);
    const back = await p.page.evaluate(() => {
      const active = Array.from(document.querySelectorAll('.heditor-menu__item--active'));
      return {
        labels: active.map((el) => (el.textContent || '').trim()),
        subOpen: document.querySelectorAll('.heditor-menu__list--sub:not([hidden])').length,
      };
    });
    check('★ 回到一级另一项：只剩那一项亮着',
          back.labels.length === 1 && back.labels[0].startsWith('撤销'), JSON.stringify(back));
    check('二级跟着收起来了', back.subOpen === 0, JSON.stringify(back));
  });
});

// 右键落在选区里时不能把选区塌成插入点：塌掉之后整格选区退化成格内光标，
//   紧跟着的"合并 / 拆分"全是灰的 —— 菜单弹出来了，却什么也做不了。
test.describe('右键菜单：选区不被右键清掉', () => {
  test('整格选区上右键：选区留着，合并单元格点得动且真的合并', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    // 四格留空：合并的前提是"并进去的格子没有内容"（见 doc::mergeCells）。
    const geo = await p.run(async () => {
      await H.setText('甲');
      await H.flush();
      await H.insertTable({ rows: 2, cols: 2 });
      await H.flush();
      const at = async (flow: number) => {
        await H.setCaret(flow);
        await H.flush();
        const q = CARET();
        return { x: q.x, y: q.y, h: q.h };
      };
      // 空格子的内容区间：行 0 列 0 是 3..6、行 1 列 1 是 15..17（扫出来的一手数据）。
      const a = await at(4);
      const d = await at(16);
      await D.stopBlink();
      const fr = FRAME().getBoundingClientRect();
      return { a, d, left: fr.left, top: fr.top };
    });

    // 从左上格拖到右下格：整格选区的四格。
    await p.page.mouse.move(geo.left + geo.a.x + 3, geo.top + geo.a.y + geo.a.h / 2);
    await p.page.mouse.down();
    await p.page.mouse.move(geo.left + geo.d.x + 3, geo.top + geo.d.y + geo.d.h / 2,
                            { steps: 10 });
    await p.page.mouse.up();
    const sel = await p.run(async () => {
      await H.flush();
      const st = await H.tableState();
      return { cells: st.selCells, rows: st.rows, cols: st.cols, canMerge: st.canMerge };
    });
    check('前提：拖选盖住了四格', sel.cells === 4, JSON.stringify(sel));
    check('前提：空格的整格选区上合并在引擎侧就是可用的', sel.canMerge === true,
          JSON.stringify(sel));

    // 右键落在选区里的最后一格。
    await p.page.mouse.click(geo.left + geo.d.x + 3, geo.top + geo.d.y + geo.d.h / 2,
                             { button: 'right' });
    const menu = p.page.locator('.heditor-menu');
    await expect(menu).toBeVisible();
    const keep = await p.run(async () => {
      await H.flush();
      const st = await H.tableState();
      return { cells: st.selCells };
    });
    check('★ 右键之后整格选区还在（没塌成格内光标）', keep.cells === 4,
          JSON.stringify(keep));

    const merge = menu.locator('.heditor-menu__item', { hasText: '合并单元格' });
    check('★ 整格选区上「合并单元格」点得动',
          (await merge.getAttribute('aria-disabled')) !== 'true',
          String(await merge.getAttribute('aria-disabled')));
    await merge.click();
    const after = await p.run(async () => {
      await H.flush();
      const st = await H.tableState();
      // 四格并成一格：第二行的格全被吞掉，那一行随之消失（一行零个格不是合法的行），
      //   于是行数变成一、那一格横向跨两列。
      return { rows: st.rows, cols: st.cols, rowSpan: st.rowSpan, colSpan: st.colSpan };
    });
    check('★ 合并真的落到文档上（四格并成一格，吞掉的那一行跟着走）',
          after.rows === 1 && after.cols === 2 && after.rowSpan === 1 && after.colSpan === 2,
          JSON.stringify(after));

    // 拆分：同一格再拆回两格（跨的是列，补的是同一行里的格）。
    const split = await p.run(async () => {
      const ok = await H.tableOp('splitCell');
      await H.flush();
      const st = await H.tableState();
      return { ok, rowSpan: st.rowSpan, colSpan: st.colSpan, cols: st.cols };
    });
    check('★ 拆分把合并格拆回 1x1', split.ok === true && split.rowSpan === 1 &&
          split.colSpan === 1, JSON.stringify(split));
  });
});
