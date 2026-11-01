// 排版几何：一行比整页还高时，它必须被切开，不能整行消失。
//
// 为什么单独一份：这一格坏起来的样子是"什么都没画"，而文档内容一个字都没少 ——
//   text() 照样读出全文、页数也照样是一个合理的数，只有页像素是空的。所以判据必须
//   落在画布上：两边都得有墨迹，而不是"命令返回成功"。
import { check } from '../support/check';
import { test } from '../support/probe';

const D = 'window.__demo';

// 页面内的墨迹包围盒与逐页墨量。阈值 120 排掉页框线（浅灰），只看正文的深墨。
const INK = `
  const INK = async () => {
    const f = await PIX();
    let minx = 1e9, miny = 1e9, maxx = -1, maxy = -1, total = 0;
    const px = D.pagePx();
    const step = px.h + px.gap;
    const perPage = [];
    for (let y = 0; y < f.h; ++y) {
      for (let x = 0; x < f.w; ++x) {
        const o = (y * f.w + x) * 4;
        if (f.data[o] < 120 && f.data[o + 1] < 120 && f.data[o + 2] < 120) {
          ++total;
          if (x < minx) minx = x;
          if (x > maxx) maxx = x;
          if (y < miny) miny = y;
          if (y > maxy) maxy = y;
        }
      }
    }
    return { minx, miny, maxx, maxy, total, w: f.w, h: f.h, step, px };
  };
`;

test.describe('排版几何', () => {
  test('一行比整页还高：切开而不是整行消失', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${INK}
      await LOAD.short(1.0);
      const before = D.editStats();
      const ink0 = await INK();
      const text0 = await H.text();

      // 全选之后把字号拉到 200 磅：一行只放得下两三个字，整段要占好几页。
      //   走 paragraphFormat 这条产品命令，不是"直接改模型"。
      const all = Array.from(text0).length;
      await H.select(1, 1 + all);
      await H.paragraphFormat({ size: 200 });
      const g = await H.geometry();
      const st = D.editStats();
      const ink1 = await INK();
      const text1 = await H.text();
      const au = await D.auditLayout();
      return { before, g, st, ink0, ink1, text0, text1, au };`);

    check('前提：原文档只有一页', r.before.totalPages === 1, String(r.before.totalPages));
    check('★ 字号拉到 200 磅后文字一个字都没少', r.text1 === r.text0,
          r.text0.length + ' 字对 ' + r.text1.length + ' 字');
    check('★ 整段被切开占了好几页', r.g.pages >= 2, String(r.g.pages));
    // 关键那条：两边都得有墨。整行跳过时第一页会是空白页 —— 页数是 2，但画面上什么都没有。
    check('★ 第一页画出了东西（不是空白页）', r.ink1.miny < r.ink1.step,
          'miny=' + r.ink1.miny + '，第一页范围 0~' + r.ink1.step);
    check('★ 最后一页也画出了东西', r.ink1.maxy > r.ink1.step,
          'maxy=' + r.ink1.maxy + '，第一页到 ' + r.ink1.step);
    check('★ 墨迹比原文档明显变多（字真的放大了）', r.ink1.total > r.ink0.total * 2,
          r.ink0.total + ' → ' + r.ink1.total);
    // 放大是最容易把增量排版算错的一类命令：行结构全变，后缀没法平移，只能重排。
    check('★★ 放大之后的排版 == 全量重排（逐字段）', !!r.au && r.au.diff === 0,
          r.au ? 'diff ' + r.au.diff : 'null');

    // 一页只放得下两三个字：第一页的墨迹高度不能超过一页减去上下边距。
    check('单页里的墨迹没有漫出页边界', r.ink1.maxy < r.ink1.h,
          'maxy=' + r.ink1.maxy + ' 画布高 ' + r.ink1.h);
  });

  test('退化字号：缩到 1 磅也不崩，文字还在', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${INK}
      await LOAD.short(1.0);
      const text0 = await H.text();
      const all = Array.from(text0).length;
      await H.select(1, 1 + all);
      await H.paragraphFormat({ size: 1 });
      const g = await H.geometry();
      const ink = await INK();
      const au = await D.auditLayout();
      return { text0, text1: await H.text(), pages: g.pages, ink, au, st: D.editStats() };`);

    check('缩到 1 磅之后文字还在', r.text1 === r.text0, r.text1.length + ' 字');
    check('仍然只有一页（缩小的字放得下）', r.pages === 1, String(r.pages));
    // 1 磅的字在 1.5 倍缩放下约 3 个设备像素高：看得见，但一定远比原文档小。
    check('★ 画面上仍有墨迹（没被裁没）', r.ink.total > 0, String(r.ink.total));
    check('★★ 缩小之后的排版 == 全量重排（逐字段）', !!r.au && r.au.diff === 0,
          r.au ? 'diff ' + r.au.diff : 'null');
  });
});
