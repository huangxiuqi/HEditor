// 竖排判据：列序、列宽、列内推进、光标几何。
//
// 为什么单独一份：竖排的三条性质（行内轴、块推进方向、字形朝向）会各自单独错，而错了
//   之后画面仍然"像一段文字"，只是排在错的那一侧、或者光标还是横排那条竖线。这些失败
//   形态只能从页像素与光标矩形读出来 —— 引擎自述的字形表说不了画面上到底是什么样。
//
// 夹具是两份 .json，走产品的"打开文件"：宿主面没有"切换书写模式"的命令，竖排只可能
//   从文档里来（别的软件做的蒙文/竖排文档就是这个形状）。
import { check } from '../support/check';
import { test } from '../support/probe';

const D = 'window.__demo';

// 页面内的墨迹包围盒：只算"明显不是背景"的像素。阈值 120 是为了排掉页框线 ——
//   正文是深灰（24,24,24），框线是浅灰（200 左右），只看深墨就只剩文字。
const BBOX = `
  const BBOX = async () => {
    const f = await PIX();
    let minx = 1e9, miny = 1e9, maxx = -1, maxy = -1;
    for (let y = 0; y < f.h; ++y) {
      for (let x = 0; x < f.w; ++x) {
        const o = (y * f.w + x) * 4;
        if (f.data[o] < 120 && f.data[o + 1] < 120 && f.data[o + 2] < 120) {
          if (x < minx) minx = x;
          if (x > maxx) maxx = x;
          if (y < miny) miny = y;
          if (y > maxy) maxy = y;
        }
      }
    }
    return { minx, miny, maxx, maxy, w: f.w, h: f.h,
             boxW: maxx - minx + 1, boxH: maxy - miny + 1 };
  };
`;

/**
 * 打开一份竖排夹具：走产品的"打开文件"这条唯一的路。
 *
 * @param name 夹具文件名
 * @returns 页面内的语句序列（不含 return，调用处自己接读数）
 */
const OPEN = (name: string) => `
  await (async () => {
    await DOC_MODE();
    const res = await fetch('/assets/samples/fixtures/${name}', { cache: 'no-store' });
    if (!res.ok) throw new Error('夹具读取失败：${name}');
    await H.open(await res.text());
  })();
`;

test.describe('竖排', () => {
  test('列序：中日竖排第一列在右，蒙文竖排第一列在左', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${BBOX}
      ${OPEN('vertical-cn.json')}
      const cn = await BBOX();
      ${OPEN('vertical-mn.json')}
      const mn = await BBOX();
      return { cn, mn };`);

    // vertical-rl：第一列贴着右边距。判"在半边"而不是"离右边多少像素"——
    //   像素数取决于页度量，而"在左还是右"是这个模式的定义。
    check('★ 中日竖排：正文落在右半边', r.cn.minx > r.cn.w / 2,
          'minx=' + r.cn.minx + ' 页宽=' + r.cn.w);
    check('★ 蒙文竖排：正文落在左半边', r.mn.minx < r.mn.w / 2,
          'minx=' + r.mn.minx + ' 页宽=' + r.mn.w);
    // 两者都从版心顶开始：列序不同不该改变纵向起点。
    check('中日与蒙文的列顶在同一高度', Math.abs(r.cn.miny - r.mn.miny) <= 2,
          r.cn.miny + ' 对 ' + r.mn.miny);
  });

  test('形状：竖排是一列（高 > 宽），不是一行', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${BBOX}
      ${OPEN('vertical-cn.json')}
      return await BBOX();`);

    // 八个字竖排：高 ≈ 8 个字，宽 ≈ 一个列宽（行距）。两倍是保守下界 ——
    //   这条要抓的是"整段按横排画了"，那种形状是 8:1 的横条，不是差一两个像素。
    check('★ 中文竖排是一列，不是一行', r.boxH > r.boxW * 2,
          '宽 ' + r.boxW + ' 高 ' + r.boxH);
  });

  test('光标：竖排是横线（宽 > 高），横排是竖线（高 > 宽）', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${OPEN('vertical-cn.json')}
      const cn = CARET();
      ${OPEN('vertical-mn.json')}
      const mn = CARET();
      await LOAD.short();
      const hw = CARET();
      return { cn, mn, hw };`);

    check('★ 中文竖排：光标是横线', r.cn.w > r.cn.h * 5, r.cn.w + 'x' + r.cn.h);
    check('★ 蒙文竖排：光标是横线', r.mn.w > r.mn.h * 5, r.mn.w + 'x' + r.mn.h);
    check('★ 横排：光标仍是竖线', r.hw.h > r.hw.w * 5, r.hw.w + 'x' + r.hw.h);
    // 竖排光标的长度就是那一列的宽度（列宽 = 该列字号 × 行距），所以它必然
    //   明显长于横排光标那条 1~2 像素的线宽。
    check('竖排光标长度即列宽（远大于线宽）', r.cn.w > 20 && r.mn.w > 20,
          r.cn.w + ' / ' + r.mn.w);
    // 两份夹具的字号相同、行距不同（1.2 对 1.8）：列宽必须跟着行距变。
    check('★ 列宽随行距变（同字号，1.8 的列比 1.2 宽）', r.mn.w > r.cn.w * 1.2,
          'mn=' + r.mn.w + ' cn=' + r.cn.w);
  });

  test('列内推进：竖排里打字，新字接在下方而不是右侧', async ({ open }) => {
    const p = await open('index.html', { query: { debug: '1' } });
    const r = await p.read<any>(`
      ${BBOX}
      ${OPEN('vertical-cn.json')}
      // 先收到文末：打字落在已有文字之后，新字与旧字同列。
      await H.moveCaret('docEnd');
      const before = CARET();
      const b0 = await BBOX();
      await H.type('子');
      const after = CARET();
      const b1 = await BBOX();
      return { before, after, b0, b1, text: await H.text() };`);

    check('打字落进文档', r.text.indexOf('子') >= 0, r.text);
    // 竖排的"下一个字"在下方：纵向推进、横向不动。横排写成竖线的话这两条正好相反。
    check('★ 打字后光标向下推进', r.after.y > r.before.y,
          r.before.y + ' → ' + r.after.y);
    check('★ 打字后光标横向不动', Math.abs(r.after.x - r.before.x) <= 2,
          r.before.x + ' → ' + r.after.x);
    // 墨迹也跟着长高：新字确实画进了这一列（而不是没上屏）。
    check('墨迹向下延伸', r.b1.maxy > r.b0.maxy, r.b0.maxy + ' → ' + r.b1.maxy);
    check('墨迹没有向右长（没跑到下一列去）', Math.abs(r.b1.maxx - r.b0.maxx) <= 2,
          r.b0.maxx + ' → ' + r.b1.maxx);
  });
});
