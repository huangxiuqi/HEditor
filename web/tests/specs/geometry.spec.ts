// 覆盖物几何判据：页步距、页号到文档坐标、光标盒、光标在不在窗口里。
//
// 为什么单独一份：这四条式子散在六处（IME 承接层、组合串、拖动落点竖条、页画布摆放、
//   滚动总高、自愈窗口）各写一遍。抄错的后果不是"差一点"，而是整块覆盖物偏一页，
//   而它只在多页 + 非 1 的 dpr 下才露出来 —— 单页 DPR=1 的手测看不见。
//
// 纯函数，不起页面：取值只由度量和光标读数决定，与 DOM 无关。
import { test } from '@playwright/test';
import { check } from '../support/check';
import { caretBoxInPage, caretInWindow, pageStep, pageTopPx } from '../../src/host/geometry';

// 三档 dpr x 两档缩放 x 分页/连页：缩放体现在页度量已经折成设备像素，所以它不进
//   这几个函数的参数，只在期望值里体现。
const DPRS = [1, 2, 3];
const ZOOMS = [1, 1.5];
const CONTINUOUS = [false, true];

test.describe('宿主几何', () => {
  test('页步距 = 页高 + 页间隙，连页时间隙为 0', () => {
    for (const dpr of DPRS) {
      for (const zoom of ZOOMS) {
        // 一页 A4 在 96 dpi 下是 1123 px 高，按缩放放大之后再取整。
        const ph = Math.round(1123 * zoom);
        for (const continuous of CONTINUOUS) {
          const gap = continuous ? 0 : Math.round(24 * zoom);
          const g = { pageW: Math.round(794 * zoom), pageH: ph, gap, dpr };
          check(
            `pageStep dpr${dpr} zoom${zoom} ${continuous ? '连页' : '分页'}`,
            pageStep(g) === ph + gap,
            `得到 ${pageStep(g)}，应为 ${ph + gap}`,
          );
          // 页号只做乘法：第 0 页顶边就是 0，第 n 页是 n 个步距。
          check(
            `pageTopPx 第 0 页 dpr${dpr} zoom${zoom}`,
            pageTopPx(0, g) === 0,
            `得到 ${pageTopPx(0, g)}`,
          );
          check(
            `pageTopPx 第 5 页 dpr${dpr} zoom${zoom} ${continuous ? '连页' : '分页'}`,
            pageTopPx(5, g) === 5 * (ph + gap),
            `得到 ${pageTopPx(5, g)}，应为 ${5 * (ph + gap)}`,
          );
        }
      }
    }
  });

  test('光标盒：页内坐标按 dpr 折成 CSS 像素，页号乘步距', () => {
    for (const dpr of DPRS) {
      for (const zoom of ZOOMS) {
        for (const continuous of CONTINUOUS) {
          const g = {
            pageW: Math.round(794 * zoom),
            pageH: Math.round(1123 * zoom),
            gap: continuous ? 0 : Math.round(24 * zoom),
            dpr,
          };
          const step = pageStep(g);
          const s = { caretPage: 2, caretX: 5 * dpr, caretY: 7 * dpr, caretH: 14 * dpr };
          const box = caretBoxInPage(s, g, dpr);
          check(
            `caretBox 横向 dpr${dpr} zoom${zoom}`,
            box.left === 5,
            `得到 ${box.left}，应为 5`,
          );
          // 页内 y + 页号 x 步距 = 文档 y，再除 dpr。漏掉页号这一项的表现是
          //   "第 0 页的 IME 框对、后面的页全偏"。
          check(
            `caretBox 纵向 dpr${dpr} zoom${zoom} ${continuous ? '连页' : '分页'}`,
            box.top === (2 * step + 7 * dpr) / dpr,
            `得到 ${box.top}，应为 ${(2 * step + 7 * dpr) / dpr}`,
          );
          check(
            `caretBox 行高 dpr${dpr} zoom${zoom}`,
            box.lineH === 14,
            `得到 ${box.lineH}，应为 14`,
          );
          check(
            `caretBox 字号 dpr${dpr} zoom${zoom}`,
            box.fontSize === Math.max(10, Math.round(14 * 0.62)),
            `得到 ${box.fontSize}`,
          );
          // 反向臂：不除 dpr 的话 2x 屏上这两个数会正好大一倍。
          if (dpr !== 1) {
            check(
              `caretBox 确实除了 dpr dpr${dpr} zoom${zoom}`,
              box.left === 5 && box.left !== 5 * dpr,
              `得到 ${box.left}`,
            );
          }
        }
      }
    }
  });

  test('光标盒的两个下限：行高 12、字号 10', () => {
    const g = { pageW: 794, pageH: 1123, gap: 24, dpr: 1 };
    // 6 磅的小字：框太小就打不进字，也看不见组合串。
    const tiny = caretBoxInPage({ caretPage: 0, caretX: 0, caretY: 0, caretH: 6 }, g, 1);
    check('行高下限 12', tiny.lineH === 12, `得到 ${tiny.lineH}`);
    check('字号下限 10', tiny.fontSize === 10, `得到 ${tiny.fontSize}`);
    // 反向臂：没有下限时行高会是 6，字号会是 4。
    check('下限不是白写的', tiny.lineH !== 6 && tiny.fontSize !== 4, `${tiny.lineH}/${tiny.fontSize}`);
  });

  test('光标在窗口里：首页与末页都算在内，越界一格就不算', () => {
    const w = { windowFirstPage: 3, windowPages: 4 };
    check('等于首页', caretInWindow({ caretPage: 3, ...w }), '3 在 [3, 7) 内');
    check('末页', caretInWindow({ caretPage: 6, ...w }), '6 在 [3, 7) 内');
    check('首页前一页不算', !caretInWindow({ caretPage: 2, ...w }), '2 不在 [3, 7) 内');
    check('末页后一页不算', !caretInWindow({ caretPage: 7, ...w }), '7 不在 [3, 7) 内');
    // 空窗口：任何页都不在。窗口为 0 时若按闭区间写会判成"首页在"，覆盖物就摆到
    //   一张还没有画布的页上。
    check(
      '空窗口',
      !caretInWindow({ caretPage: 3, windowFirstPage: 3, windowPages: 0 }),
      'windowPages 为 0 时不在窗口里',
    );
  });
});
