// 交互压力判据：随机/密集地在正文各处点击 + 键盘动作，每一步都当场问两个问题。
//
//   引擎帧本身对不对？auditFrame：把当前帧与"整帧重画一遍"逐字节比。这是覆盖最广的
//     "该消失却没消失"判据（旧表单标记残留就是这一类）。不能只用 selfCheck：引擎帧自己
//     错了时画布会忠实反映它，两边一起错、判据照样绿。
//   画布贴得对不对？selfCheck。顺序要紧：auditFrame 会把这一帧修成真值，
//     必须先跑 selfCheck。
//
// 读数走公开面（window.__demo）与它的诊断面，摊平在 tests/page/prelude.ts。
import { check } from '../support/check';
import { test } from '../support/probe';



// 一次取证的读数：形状直接取页面函数的返回值，改字段时不会与实现分叉。
type Audit = Awaited<ReturnType<typeof auditSnapshot>>;

test.describe('交互压力', () => {
  test('点击与按键之后引擎帧与画布始终一致', async ({ open }) => {
    const p = await open('index.html', {
      query: { debug: '1' },
      viewport: { width: 1500, height: 1200 },
    });

    // 停表：闪烁相位会让"当前帧 vs 整帧重画"的比对自带竞态 —— 增量帧里画的是上一拍的
    //   光标，整帧重画画的是这一拍的，差出来的正是那 1x27 px 的光标矩形。
    //   闪烁本身由 diag.spec 第十一节判（2.4 s 内既亮过也灭过），这里要的是内容一致。
    await p.run(async () => {
      D.stopBlink(); await LOAD.form(0); return true;
    });

    // 采样的点击点（帧磅坐标）：行首 / 冒号 / 三个字段内 / 只读字段 / 行尾。
    const pts: [number, number, string][] = [
      [63, 62, '行首(患)'],
      [70, 62, '冒号'],
      [75, 62, 'field0 内 反'],
      [80, 62, 'field0 内 心'],
      [88, 62, 'field0 末 悸'],
      [96, 62, '只读 field1 三天'],
      [110, 62, '逗号'],
      [120, 62, 'field2 加'],
      [128, 62, 'field2 重'],
      [140, 62, 'field2 末 天'],
      [150, 62, '行尾句号'],
    ];

    let bad = 0;
    let steps = 0;
    const log: string[] = [];
    const failures: string[] = [];

    // 帧差恰好只落在光标矩形上时，补一次呈现再问一遍。
    //
    // 光标从不可见转为可见（按键会重置闪烁相位）会让增量帧与整帧重画差出一个光标矩形，
    //   而内容层一模一样。这是已知的呈现缺口，不是排版或上屏不一致；补一次呈现仍差，
    //   就照算不一致 —— 判据不因为"它能被 present 修好"就放松。
    const sameBox = (a: number[] | null, b: number[]) =>
      !!a && a.length === 4 && a.every((v, i) => Math.abs(v - b[i]) <= 1);

    const audit = async (label: string): Promise<Audit> => {
      let s = await p.run(() => auditSnapshot());
      if (s.frame > 0 && sameBox(s.frameBox, s.caretBox)) {
        await p.run(async () => {
          await D.present(); return true;
        });
        s = await p.run(() => auditSnapshot());
      }
      steps += 1;
      if (s.screen > 0 || s.frame > 0) {
        bad += 1;
        const line = label + ' → 引擎帧自审差 ' + s.frame + ' px 盒=' + JSON.stringify(s.frameBox) +
          '；画布vs引擎差 ' + s.screen + ' px 盒=' + JSON.stringify(s.screenBox) +
          '；上报脏矩形=' + JSON.stringify(s.repaint) + ' 光标控件=' + s.caretCtrl +
          ' flow=' + s.caretFlow;
        log.push(line);
        failures.push(line);
      }
      return s;
    };

    const runCase = async (label: string, waitMs: number) => {
      for (const [x, y, name] of pts) {
        await p.run((pt) => clickAtPt(pt.x, pt.y), { x, y });
        if (waitMs) await p.page.waitForTimeout(waitMs);
        const s = await audit('[' + label + '] 点「' + name + '」(' + x + ',' + y + ') wait=' + waitMs + 'ms');
        if (s.screen > 0 || s.frame > 0) await p.shot('stress-' + label + '-' + steps);
      }
    };

    // 三种点击间隔：连点、120ms、600ms（跨过闪烁 tick）。
    await test.step('三种点击间隔', async () => {
      await runCase('连点', 0);
      await runCase('间隔120ms', 120);
      await runCase('间隔600ms', 600);
    });

    // 键盘动作也纳入：方向键（会跨字段）、Tab（缩进）、敲字、删字、切模式。
    const actions: [string, string][] = [
      ['ArrowRight', 'ArrowRight'], ['ArrowRight', 'ArrowRight'], ['ArrowLeft', 'ArrowLeft'],
      ['Tab', 'Tab'], ['Tab', 'Tab'], ['a', 'a'], ['Backspace', 'Backspace'],
    ];
    const press = (k: string) => p.run(async (a0) => {
      IME().dispatchEvent(
        new KeyboardEvent('keydown', { key: a0, bubbles: true, cancelable: true }));
      return true;
    }, k);

    await test.step('四轮键盘与模式切换', async () => {
      for (let round = 0; round < 4; round++) {
        for (const [label, k] of actions) {
          await press(k);
          await p.page.waitForTimeout(30);
          await audit('[键盘第' + (round + 1) + '轮] 按 ' + label);
        }
        // 轮末切一次模式再切回来（模式参与占位/标记）。
        await p.run(async () => {
          await SET_MODE(0); return true;
        });
        await audit('[切到文档模式]');
        await p.run(async () => {
          await SET_MODE(1); return true;
        });
        await audit('[切回表单模式]');
      }
    });

    if (log.length) {
      await test.info().attach('不一致明细', { body: log.join('\n'), contentType: 'text/plain' });
    }
    check('步数就是计划的那一批（前置条件）', steps === 69, String(steps));
    check('每一步的引擎帧与画布都一致', bad === 0,
          bad + ' / ' + steps + ' 步不一致' + (failures.length ? '：' + failures[0] : ''));
  });
});
