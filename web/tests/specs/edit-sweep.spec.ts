// 编辑面（四）：控件边界总覆盖，真实鼠标横扫 + 真实按键。
//
// 相邻单共享、三连双共享、嵌套三层、换行、删空、括号外侧：每一种形状都
// 既正查（命中测试说落哪）又反查（点下去真落哪），两半互为反向。
//
// 位置一律是流位置：控件区间本身就是流位置，光标读数也是流位置，所以判据里不出现
//   "第几段第几个字"。两个相邻字段之间隔着两格（先闭括号、再开括号），这是它们的
//   "共享边界"在流里的样子 —— 旧口径把这两格压成同一个偏移，才需要侧别去分。
import { check } from '../support/check';
import { test } from '../support/probe';
import { openEdit, finishEdit, sleep, ZOOM } from '../support/edit-helpers';

test.describe('编辑面：控件边界总覆盖', () => {
  test('相邻、嵌套、换行、删除、添加、光标六种形状都不留死区', async ({ open }) => {
    const { probe, consoleErrors } = await openEdit(open);

    // 取证账：字段逐个沿用旧探针的名字，便于对着旧日志复核。
    const state: Record<string, any> = {};
    const log = {
      section(title: string) {
        console.log('\n' + title);
      },
      note(text: string) {
        console.log('     ' + text);
      },
    };

  log.section('[14] 控件边界总覆盖：真实鼠标点选 + 真实按键（相邻 / 嵌套 / 换行 / 删除 / 添加 / 光标）');
  {
    //  这一节是"控件边界"在浏览器里的主场。判据与 [12] 同源：凡是用户用手指和
    //  键盘做出来的动作，都必须走真实事件（CDP 的 mousePressed/mouseReleased、
    //  派到真实 textarea 上的 keydown），不能调引擎 API 代替 —— 坏点往往就在
    //  "坐标换算 → 命中 → 归属 → 落笔"这条链的接缝上，而引擎 API 把接缝绕过去了。
    //
    //  括号的排布只存在于排版结果里（区间数据看不出来：][][] 与 [[ ]] 的区间
    //  一模一样），所以用 diag.bracketSlots() 把槽清单读出来核对：每一枚括号的
    //  归属、开闭、所在行、行内 x 都在里面。判据只按"谁的括号 + 开还是闭 + 从左到右"
    //  来认它们，不按偏移认 —— 那正是这一轮删掉的那个坐标。
    // 换算因子读门面的 zoomLevel（密度：设备像素 / 磅）。不要读 #zoom 输入框 ——
    //   那一格是倍数（1 = 100% = 96 dpi），两者差 4 / 3，读错就是整片点不准。
    const zoomNow = async () => probe.run(() => window.__T.ZOOM());
    const geo = async () => probe.run(async () => {
      const cv = FRAME(), r = cv.getBoundingClientRect();
      return { left: r.left, top: r.top, sx: r.width / cv.width, sy: r.height / cv.height };
    });
    // 帧磅 → CSS 像素：与页面 onCanvasMouseDown 里那套换算同源（先乘 zoom 再乘缩放比）
    const clickPt = async (g: any, xPt: any, yPt: any, z: any) => {
      const p = { x: g.left + xPt * z * g.sx, y: g.top + yPt * z * g.sy,
                  button: 'left', clickCount: 1, buttons: 1 };
      await probe.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...p });
      await probe.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...p });
      // 8 ms 只够同步宿主。Worker 宿主的点击是一条链（命中测试一次往返 → 落光标 →
      //   推状态），读早了拿到的是上一个点的结果 —— 而横扫是 x 逐 1 磅前进的，
      //   "上一个点的结果"恰好差一个簇，看起来就像引擎在边界上算错了一格。
      //   排队排空之后再读，两边才可比。
      await sleep(8);
      await probe.run(async () => {
        await H.flush(); return true;
      });
    };
    const load = async (v: any) => {
      await probe.run(async (a0) => await LOAD.form(a0), v);
      await probe.run(async () => await D.stopBlink());
    };
    const caretOf = () => probe.run(async () => {
      const q = CARET();
      return { flow: q.flow, f: D.controls().caret };
    });
    // 控件区间：本身就是流位置（[s, e) 是内容那一对边界）。
    const items = () => probe.run(async () => D.controls().items.map(i => [i.s, i.e]));
    // 括号槽：只留控件自己的（owner >= 0），按行内 x 从左到右排。
    const allSlots = () => probe.run(async () => {
      return (await D.bracketSlots() || [])
        .filter(s => s.owner >= 0)
        .sort((a, b) => a.line - b.line || a.x - b.x);
    });
    // 第 i 与第 i+1 个字段之间那两枚：i 的闭括号、i+1 的开括号。
    const edgeSlots = async (i: any) => {
      const all = await allSlots();
      return all.filter((s: any) =>
        (s.owner === i && s.side === 2) || (s.owner === i + 1 && s.side === 1));
    };
    // 从第 a 个字段起、到第 b 个字段止的整段括号（最左那枚开括号不算，它是左边界）。
    const runSlots = async (a: any, b: any) => {
      const all = await allSlots();
      return all.filter((s: any) =>
        s.owner >= a && s.owner <= b && !(s.owner === a && s.side === 1));
    };
    // BracketSide：1 = 开，2 = 闭（枚举在 layout.h）
    const sidesOf = (arr: any) => arr.map((s: any) => (s.side === 1 ? '[' : ']')).join('');
    // 某个控件内容框左缘内侧 2 磅处（帧磅）。那里只被这个字段自己（以及它的外层）
    //   覆盖，所以归属必须是最内层 —— 也就是这个字段自己。
    //   不用"第一个字的中点"：相邻字段共享边界时，槽带把两个字的几何挤在一起，
    //   量出来的中点可能落到里层字段的框里。
    const fieldSpot = (ci: any) => probe.run(async (a0) => {
      const q = D.controls().items[a0].rects[0];
      return { x: q.x + 2, y: q.y + q.h / 2 };
    }, ci);

    // 某个流位置上的插入点（帧磅）。
    //   caret.x / caret.w 是帧像素（乘过 zoom），除以 zoom 换成帧磅；x 是光标矩形的左缘，
    //   插入点还要再往右半个光标宽 —— 少算这半个，点选位置就会落在括号格的正中偏左。
    const caretPtAt = async (flow: any) => {
      const r = await probe.run(async (f) => {
        await H.setCaret(f);
        const q = CARET();
        return { x: q.x, w: q.w, z: window.__T.ZOOM() };
      }, flow);
      return r.x / r.z + (r.w / r.z) * 0.5;
    };
    // 点"某字段开括号的内侧"那一格：落在括号与它后面那个字之间、靠右的一小段。
    //   括号占位簇的势力范围按左右半边分 —— 左半边是"括号之前"（控件之外）、右半边是
    //   "括号之后"（控件之内）。要"点进这个字段"，落点得在右半边，所以取内容起点那个
    //   插入点左侧半磅：那里既在右半边之内，又紧贴着字段的第一个字。
    const clickOpenInner = async (g: any, z: any, y: any, ci: any) => {
      const c = await items();
      const inner = await caretPtAt(c[ci][0]);
      await clickPt(g, inner - 0.5, y, z);
    };
    log.section('[14.1] 相邻单共享边界：点 ] 归前一个、点 [ 归后一个（variant 0）');
    {
      await load(0);
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const c = await items();
      const s9 = await edgeSlots(0);
      check('边界上是 ][，两枚括号各归各的字段',
                s9.length === 2 && sidesOf(s9) === '][' && s9[0].owner === 0 && s9[1].owner === 1,
                `${sidesOf(s9)} ｜ 归属 ${s9.map((s: any) => s.owner).join(' ')}`);
      check('只读字段的括号是灰的（颜色跟着字段走，不跟着位置走）',
                s9.length === 2 && !s9[0].ro && s9[1].ro,
                `ro ${s9.map((s: any) => (s.ro ? 1 : 0)).join(' ')}`);
      const pitch = s9.length === 2 ? Math.max(1, s9[1].x - s9[0].x) : 6;

      await clickPt(g, s9[0].x + pitch * 0.5, y, z);
      const a = await caretOf();
      check('★ 真实鼠标点 ] → 光标停在 #0 的内容末尾且归前一个字段',
                a.flow === c[0][1] && a.f === 0, `光标 ${a.flow} 归属 ${a.f}`);
      // 点只读字段的开括号内侧：光标可以停进去（只读约束的是编辑，不是光标 —— 屏障只对
      //   下拉/日期这类"内容是投影出来的值"的控件生效），但敲字必须被拒、区间一个都不许动。
      await clickOpenInner(g, z, y, 1);
      const b = await caretOf();
      const blk = await probe.run(async () => D.blockedEdits());
      await probe.key('痛');
      const blkT = await probe.run(async () => D.blockedEdits());
      const itb0 = await items();
      check('★ 真实鼠标点只读字段的 [ → 光标停在它的内容起点、归属它',
                b.flow === c[1][0] && b.f === 1, `光标 ${b.flow} 归属 ${b.f}`);
      check('★ 在只读字段上敲字被拒（区间一格都没动，账上记一笔）',
                blkT === blk + 1 && JSON.stringify(itb0) === JSON.stringify(c),
                `blocked ${blk}→${blkT} ｜ ${JSON.stringify(itb0)}`);

      // 于是这一下敲字进的是光标所在的那个字段 —— 只读区的拒绝在引擎判据里单独钉着。
      await load(0);
      const s0 = await edgeSlots(0);
      const pitch0 = Math.max(1, s0[1].x - s0[0].x);
      await clickPt(g, s0[0].x + pitch0 * 0.5, y, z);
      await probe.key('痛');
      const it1 = await items();
      check('★ 点 ] 之后真实按键 → 字进前一个字段，后一个整体右移',
                it1[0][1] === c[0][1] + 1 && it1[1][0] === c[1][0] + 1,
                JSON.stringify(it1));
      const au = await probe.run(async () => await D.auditLayout());
      check('★★ 点选 + 打字之后增量排版等于全量重排', !!au && au.diff === 0,
                au ? `diff ${au.diff}` : 'null');
    }

    log.section('[14.2] 相邻双共享边界（三连）：两条边界都是 ][，落笔跟着归属（variant 2）');
    {
      await load(2);
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const c = await items();
      const s7 = await edgeSlots(0);
      const s9 = await edgeSlots(1);
      check('★ 两条共享边界都是 ][', sidesOf(s7) === '][' && sidesOf(s9) === '][',
                `#0|#1:${sidesOf(s7)} #1|#2:${sidesOf(s9)}`);

      await clickOpenInner(g, z, y, 1);
      const a = await caretOf();
      check('★ 真实鼠标点中间那个字段的开括号 → 归属 1',
                a.flow === c[1][0] && a.f === 1, `光标 ${a.flow} 归属 ${a.f}`);
      await probe.key('痛');
      const it1 = await items();
      check('★ 接着打字 → 字进中间那个字段，左邻居一个字都没变',
                it1[0][0] === c[0][0] && it1[0][1] === c[0][1] && it1[1][1] === c[1][1] + 1,
                JSON.stringify(it1));

      await load(2);
      const s7b = await edgeSlots(0);
      const pitch = Math.max(1, s7b[1].x - s7b[0].x);
      await clickPt(g, s7b[0].x + pitch * 0.5, y, z);
      const b = await caretOf();
      check('★ 同一条边界上点 ] → 归属 0', b.flow === c[0][1] && b.f === 0,
                `光标 ${b.flow} 归属 ${b.f}`);
      await probe.key('痛');
      const it2 = await items();
      check('★ 接着打字 → 字进前一个字段，后两个整体右移',
                it2[0][1] === c[0][1] + 1 && it2[1][0] === c[1][0] + 1 &&
                  it2[1][1] === c[1][1] + 1 && it2[2][0] === c[2][0] + 1,
                JSON.stringify(it2));

      // 真实方向键：一次一格 —— 括号也占一格，所以共享边界 ][ 要按两下。
      //   #0 已经被前面那两笔墨迹撑长了一格：一路右走停在它的内容末尾，不出括号。
      const cw = await items();
      await probe.run(async (a0) => await H.setCaret(a0), cw[0][0]);
      const walk = [];
      for (let k = 0; k < 6; ++k) {
        await probe.key('ArrowRight');
        walk.push((await caretOf()).flow);
      }
      check('★ 真实方向键一次一格，停在 #0 的内容末尾（不跨过 ][）',
                JSON.stringify(walk) === JSON.stringify([cw[0][0] + 1, cw[0][0] + 2, cw[0][1],
                                                         cw[0][1], cw[0][1], cw[0][1]]),
                `落点 ${walk.join(' ')}`);
      await probe.run(async (a0) => await H.setCaret(a0), cw[2][0] + 1);
      const back = [];
      for (let k = 0; k < 4; ++k) {
        await probe.key('ArrowLeft');
        back.push((await caretOf()).flow);
      }
      check('★ 反向同样一次一格，停在最后一个字段的内容起点',
                JSON.stringify(back) ===
                  JSON.stringify([cw[2][0], cw[2][0], cw[2][0], cw[2][0]]),
                `落点 ${back.join(' ')}`);

      // 归属随位置换人（重新载入样例，让偏移回到干净的三连区间）
      await load(2);
      await probe.run(async (a0) => await H.setCaret(a0), c[0][1]);
      const f7 = (await caretOf()).f;
      await probe.key('ArrowRight');
      const mid = await caretOf();
      await probe.key('ArrowRight');
      const inB = await caretOf();
      check('★ 方向键停在共享边界上（不跨过去，归属也不换人）',
                f7 === 0 && mid.flow === c[0][1] && mid.f === 0 && inB.flow === c[0][1] &&
                  inB.f === 0,
                `${c[0][1]}→${f7} ｜ 右一步 ${mid.flow}→归 ${mid.f} ｜ 再一步→${inB.flow}/${inB.f}`);

      // Home / End 是行首行尾，不是字段首尾
      await probe.run(async (a0) => await H.setCaret(a0), c[1][1]);
      await probe.key('Home');
      const h = (await caretOf()).flow;
      await probe.key('End');
      const e2 = (await caretOf()).flow;
      check('★ 真实 Home/End 收到字段内容的首尾（行首行尾在字段外）',
                h === c[1][0] && e2 === c[1][1], `Home→${h} End→${e2}`);
    }

    log.section('[14.3] 删除文字：真实退格把后两个字段删空，括号必须交替成 ][][]（variant 2）');
    {
      await load(2);
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const c0 = await items();
      // 用真实 Backspace 键把 #2、#1 依次删空（每删一次都用删除前的端点重新定位光标）
      for (const ci of [2, 1]) {
        for (let guard = 0; guard < 8; ++guard) {
          const cur = await items();
          if (cur[ci][0] === cur[ci][1]) break;
          await probe.run(async (a0) => await H.setCaret(a0), cur[ci][1]);
          await probe.key('Backspace');
        }
      }
      const it = await items();
      check('两个字段被真实退格删成零宽，各自收在自己的位置（中间各隔一对括号）',
                it[1][0] === it[1][1] && it[2][0] === it[2][1] &&
                  it[1][0] === it[0][1] + 2 && it[2][0] === it[1][0] + 2,
                JSON.stringify(it));
      const s = await runSlots(0, 2);
      check('★ 该处五枚括号交替成 ][][]（不是互相嵌套成 [[ ]]）',
                s.length === 5 && sidesOf(s) === '][][]', `${sidesOf(s)}（${s.length} 枚）`);
      check('★ 五个槽各归各的字段（0 1 1 2 2）',
                s.map((q2: any) => q2.owner).join(' ') === '0 1 1 2 2',
                s.map((q2: any) => q2.owner).join(' '));

      // 颜色跟着字段走：把 #2 标成只读，它那一对括号必须变灰且排在右侧。
      //   只读是运行态属性，走公开的 updateControl —— 文档内容与区间都不动。
      await probe.run(async () => await H.updateControl(2, { readonly: true }));
      const sr = await runSlots(0, 2);
      check('★ 只读字段的一对括号变灰（左三枚可编辑、右两枚只读）',
                sr.length === 5 && sr.map((q2: any) => (q2.ro ? 1 : 0)).join('') === '00011',
                sr.map((q2: any) => (q2.ro ? 1 : 0)).join(''));

      // 删空之后那个零宽字段还得能进、能打：光标此刻应停在 #1 的零宽位置上
      await probe.key('痛');
      const cur = await items();
      check('★ 删空之后光标仍停在那个零宽字段上，字进它自己（左右邻居没被撑大）',
                cur[1][0] === it[1][0] && cur[1][1] === it[1][0] + 1 &&
                  cur[2][0] === it[2][0] + 1,
                JSON.stringify(cur));

      // 真实鼠标点 #2 的开括号 → 归属 2（两个零宽字段不许被认成同一个）
      await load(2);
      for (const ci of [2, 1]) {
        for (let guard = 0; guard < 8; ++guard) {
          const k = await items();
          if (k[ci][0] === k[ci][1]) break;
          await probe.run(async (a0) => await H.setCaret(a0), k[ci][1]);
          await probe.key('Backspace');
        }
      }
      const zero = await items();
      await clickOpenInner(g, z, y, 2);
      const at2 = await caretOf();
      check('★ 真实鼠标点最右那枚 [（#2 的开括号）→ 归属 2',
                at2.flow === zero[2][0] && at2.f === 2, `光标 ${at2.flow} 归属 ${at2.f}`);
      await probe.key('痛');
      const it3 = await items();
      check('★ 接着打字 → 字进 #2 自己（#1 还是零宽）',
                it3[2][0] === zero[2][0] && it3[2][1] === zero[2][0] + 1 &&
                  it3[1][0] === it3[1][1],
                JSON.stringify(it3));
      const au3 = await probe.run(async () => await D.auditLayout());
      check('★★ 删空与回填的每一步增量排版都等于全量重排', !!au3 && au3.diff === 0,
                au3 ? `diff ${au3.diff}` : 'null');
    }

    log.section('[14.4] 嵌套：三层各自点得进、内层优先、删空后仍是最内层（variant 3）');
    {
      await load(3);
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const c = await items();
      const six = await allSlots();
      check('★ 六处边界各一枚括号：开在前三、闭在后三（[外[中[内 … ]内]中]外）',
                six.length === 6 && sidesOf(six) === '[[[]]]' &&
                  six.map((s: any) => s.owner).join(' ') === '0 1 2 2 1 0',
                `${sidesOf(six)} ｜ 归属 ${six.map((s: any) => s.owner).join(' ')}`);

      // 真实鼠标点三层各自内容框的左缘内侧 → 归属必须是最内层
      const owners = [];
      for (const ci of [0, 1, 2]) {
        const m = await fieldSpot(ci);
        await clickPt(g, m.x, m.y, z);
        owners.push((await caretOf()).f);
      }
      check('★ 真实鼠标点三层各自的第一个字 → 归属 0 / 1 / 2（内层优先）',
                owners.join(' ') === '0 1 2', owners.join(' '));

      // 真实按键在内层打字：外中内三层一起变长
      await probe.run(async (a0) => await H.setCaret(a0), c[2][0]);
      await probe.key('痛');
      const it = await items();
      check('★ 真实按键在内层打字 → 外中内三层一起变长（区间不许互相穿过）',
                it[2][1] === c[2][1] + 1 && it[1][1] === c[1][1] + 1 &&
                  it[0][1] === c[0][1] + 1 && it[0][0] === c[0][0] && it[1][0] === c[1][0] &&
                  it[2][0] === c[2][0],
                JSON.stringify(it));

      // 真实退格把内层删空
      for (let guard = 0; guard < 6; ++guard) {
        const cur = await items();
        if (cur[2][0] === cur[2][1]) break;
        await probe.run(async (a0) => await H.setCaret(a0), cur[2][1]);
        await probe.key('Backspace');
      }
      const it2 = await items();
      const inner = await edgeSlots(1);
      check('★ 删空的内层画成一对相邻的 []，仍嵌在中层的边界之内',
                it2[2][0] === it2[2][1] && it2[1][0] < it2[2][0] && it2[2][0] < it2[1][1] &&
                  sidesOf(inner) === '[]',
                `${JSON.stringify(it2)} ｜ ${sidesOf(inner)}`);
      const zero2 = it2[2][0];
      await probe.run(async (a0) => await H.setCaret(a0), zero2);
      const f7 = (await caretOf()).f;
      await probe.key('痛');
      const it3 = await items();
      check('★ 真实按键在删空的内层上打字 → 字进它自己，外中两层一起外推',
                f7 === 2 && it3[2][0] === zero2 && it3[2][1] === zero2 + 1 &&
                  it3[1][1] === it2[1][1] + 1 && it3[0][1] === it2[0][1] + 1,
                `归属 ${f7} ｜ ${JSON.stringify(it3)}`);
      const au4 = await probe.run(async () => await D.auditLayout());
      check('★★ 嵌套的每一步增量排版都等于全量重排', !!au4 && au4.diff === 0,
                au4 ? `diff ${au4.diff}` : 'null');

      await load(3);
      await probe.run(async (a0) => await H.setCaret(a0), c[2][0]);
      await probe.run(async () => {
        await D.present(); return true;
      });
      await sleep(150);
      await probe.shot('boundary-nested');
    }

    log.section('[14.5] 换行：跨行字段的两个括号落在不同行，嵌套的只读内层点得进打不进（variant 1）');
    {
      await load(1);
      const cc = await probe.run(async () => D.controls());
      check('长字段跨行（矩形块 > 1），只读小字段嵌在它里面',
                cc.items[0].rects.length >= 2 && cc.items[1].depth === 1 && cc.items[1].ro,
                `#0 块数 ${cc.items[0].rects.length} ｜ #1 depth ${cc.items[1].depth} ro ${cc.items[1].ro}`);
      const c = await items();
      const open0 = await edgeSlots(-1);  // -1 与 0 之间：只有 #0 的开括号
      const close0 = (await allSlots()).filter((s: any) => s.owner === 0 && s.side === 2);
      check('★ 跨行字段的开括号与闭括号落在不同的行上',
                open0.length === 1 && close0.length === 1 && open0[0].line !== close0[0].line,
                `开括号行 ${open0.length ? open0[0].line : '-'} ｜ 闭括号行 ${close0.length ? close0[0].line : '-'}`);

      const g = await geo();
      const z = await zoomNow();
      const mB = await fieldSpot(1);
      await clickPt(g, mB.x, mB.y, z);
      const inB = await caretOf();
      const blk0 = await probe.run(async () => D.blockedEdits());
      await probe.key('痛');
      const blk1 = await probe.run(async () => D.blockedEdits());
      const itb = await items();
      // 只读控件里没有插入点：点它就跟点正文一样不落光标（选区另算，那是另一条线）。
      //   这一条同时压住"外层可编辑不能替内层作证" —— 归属取最内层才判得出不可插入。
      check('★ 点嵌套里的只读内层 → 光标不进（插入点只在能打字的地方），打字被拒',
                inB.f !== 1 && blk1 === blk0 + 1 && itb[1][0] === c[1][0] &&
                  itb[1][1] === c[1][1],
                `归属 ${inB.f} ｜ blocked ${blk0}→${blk1} ｜ #1 ${JSON.stringify(itb[1])}`);

      const mA = await fieldSpot(0);
      await clickPt(g, mA.x, mA.y, z);
      const inA = await caretOf();
      await probe.key('痛');
      const ita = await items();
      check('★ 点外层（不在内层框里）→ 归属 0，字进外层、内层整体右移',
                inA.f === 0 && ita[0][1] === c[0][1] + 1 && ita[1][0] === c[1][0] + 1 &&
                  ita[1][1] === c[1][1] + 1,
                JSON.stringify(ita));
      const au5 = await probe.run(async () => await D.auditLayout());
      check('★★ 跨行字段编辑之后增量排版等于全量重排', !!au5 && au5.diff === 0,
                au5 ? `diff ${au5.diff}` : 'null');
    }

    log.section('[14.6] 真实鼠标横扫：命中测试说什么，点击就落在什么上（含无死区）');
    {
      // 这一节量的是坐标链（CDP 取整、y 折算、簇边界），与落点策略无关：表单模式下控件外
      //   的采样点本来就该被拒（插入点只在能打字的地方），在这里跑会把两件事混成一条。
      await load(2);
      await probe.run(async () => await SET_MODE(0));
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const c = await items();
      const lo = await probe.run(async () => Math.min(...D.controls().items.map(i => i.rects[0].x)));
      const hi = await probe.run(async () => Math.max(...D.controls().items.map(i => i.rects[0].x + i.rects[0].w)));
      let probed = 0;
      let mismatch = 0;
      let nonmono = 0;
      let prev = -1;
      const covered = new Set();
      const bad = [];
      // 关键：CDP 把鼠标坐标按整型 CSS 像素投递，而且是截断不是四舍五入
      //   （实测 465.85 落到 465）—— 这一点必须与模型一致：用 round 建模时，
      //   计划点 505.85 → 506 → 140.00 磅，而实际投递 505 → 139.33 磅，
      //   差一个像素，簇边界上正好翻一格（症状：命中说 6、实际落 5，而且
      //   偏移是逐 1 磅前进的，看着像引擎在边界上算错）。
      //   所以命中要用"实际投递的那个磅值"去问，x 与 y 都要折算。
      const quantizedPt = (xPt: any) => {
        const cx = Math.trunc(g.left + xPt * z * g.sx);
        return (cx - g.left) / z;
      };
      // y 也要同样折算。上面那条注释只提了 x，但 CDP 把 clientY 一并取整 ——
      //   1 磅 = 1.5 像素 ⇒ y 也能差半个磅。只对 x 建模时，命中的是"计划点"，
      //   而点击实际落在"投递点"，簇边界上两者会差一格（症状：横扫里几个点
      //   命中说 6、实际落 5，而偏移是逐 1 磅前进的，看着像引擎在边界上算错）。
      const quantizedY = () => {
        const cy = Math.trunc(g.top + y * z * g.sy);
        return (cy - g.top) / z;
      };
      const yq = quantizedY();
      const lo_flow = c[0][0] - 1;
      const hi_flow = c[2][1] + 1;
      for (let x = lo - 4; x <= hi + 4; x += 1) {
        const pt = quantizedPt(x);
        const h = await probe.run(async (p) => {
          const q = await D.hit(p.x, p.y);
          if (!q || !q.position) return null;
          return { flow: q.position.flow, field: typeof q.field === 'number' ? q.field : -1 };
        }, { x: pt, y: yq });
        if (!h || h.flow < lo_flow || h.flow > hi_flow) continue;
        // 先断一次连击：横扫是 x 逐 1 磅前进的，相邻两下只差一个像素、又落在 520 ms
        //   之内 —— 那在后端看来就是双击（Word 同一条：连击要"同一处"才算），于是某几
        //   个点会被当成"选这个词"，落点跑到词尾，看起来像命中与落点对不上。
        //   真人的两次单击不会落在同一个像素上，所以这里显式地在正文左边距按一下，
        //   把连击计数打断，再按待测的那一点 —— 判的仍然是"这一下命中的是什么、
        //   落点是不是它"。
        await clickPt(g, lo - 25, y, z);
        await clickPt(g, x, y, z);
        const st = await caretOf();
        ++probed;
        // 归属只在命中确实给出了"某一枚括号的主"时才比：命中返回 -1 表示没点在括号上，
        //   那时面板上的归属是"这个位置该往哪写"（末尾算在区间内），口径不同不是矛盾。
        const ownerOk = h.field < 0 || st.f === h.field;
        if (st.flow !== h.flow || !ownerOk) {
          ++mismatch;
          if (bad.length < 3) {
            bad.push(`x=${x.toFixed(1)} 命中(${h.flow},${h.field}) 实际(${st.flow},${st.f})`);
          }
        }
        if (st.flow < prev) ++nonmono;
        prev = st.flow;
        covered.add(st.flow);
      }
      state.sweep = { probed, mismatch, nonmono, covered: [...covered] };
      check('★★ 真实鼠标横扫：命中位置与归属都等于点击后的实际落点',
                probed > 50 && mismatch === 0,
                `采样 ${probed} 点，不一致 ${mismatch} 个 ${bad.join(' ')}`);
      check('★ 横扫时落点单调不减（没有回跳的死区）', nonmono === 0, `非单调 ${nonmono} 处`);
      check('★ 三个字段里每一个光标位置都能点出来（中间那段全覆盖）',
                covered.size >= c[2][1] + 1 - c[0][0],
                `覆盖 ${[...covered].sort((a: any, b: any) => a - b).join(' ')}`);

      // 光标画在哪里：逐字点"这个字的中点"，画出来的光标必须就在点击点附近。
      //   这是整条坐标链（CSS 像素 → 帧像素 → 帧磅）的可证伪判据：dpr 或 zoom
      //   少乘一次，落点就会差一整格。
      //
      // 中点量出来的是帧像素（caret.x / caret.h 乘过 zoom），clickPt 收的是帧磅，
      //   所以要先除以 z 再交出去；少这一步只在 zoom 为 1 时看不出（恒等）。
      // "偏得远不远"的尺子要用实测字格宽，不能写死像素值：点的是字格中点，画出
      //   来的光标只能落在这一格的两端之一，上限就是半个字宽（跨到隔壁字才叫偏）。
      let drawnProbed = 0;
      let drawnBad = 0;
      const drawnWorst = [];
      for (let ci = 0; ci < 3; ++ci) {
        const a = c[ci][0];
        const b = c[ci][1];
        for (let k = a; k < b; ++k) {
          const m = await probe.run(async (f) => {
            await H.setCaret(f);
            const c1 = CARET();
            await H.setCaret(f + 1);
            const c2 = CARET();
            return { x: (c1.x + c2.x) / 2, y: c2.y + c2.h / 2, w: Math.abs(c2.x - c1.x) };
          }, k);
          await clickPt(g, m.x / z, m.y / z, z);
          const st = await probe.run(async () => CARET());
          ++drawnProbed;
          const off = Math.abs(st.x - m.x);
          if (off > m.w / 2 + 2 || st.flow < a || st.flow > b) {
            ++drawnBad;
            if (drawnWorst.length < 3) {
              drawnWorst.push(`字段${ci} 位置${k}: 偏 ${off.toFixed(1)}px` +
                              `（半个字宽 ${(m.w / 2).toFixed(1)}）落 ${st.flow}`);
            }
          }
        }
      }
      check('★ 逐字点选：落点在该字范围内、且光标画在点击处附近（整条坐标链）',
                drawnProbed === 6 && drawnBad === 0,
                `${drawnProbed} 个字，偏的 ${drawnBad} 个 ${drawnWorst.join(' ')}`);

      const sc = await probe.run(async () => await D.selfCheck());
      check('横扫之后屏幕 == 引擎帧', sc.screenVsEngineDiffPx === 0,
                `差 ${sc.screenVsEngineDiffPx} px`);
      await probe.run(async () => {
        await D.present(); return true;
      });
      await sleep(150);
      await probe.shot('boundary-three-adjacent');
    }

    log.section('[14.7] 括号外侧那一段也点得进去：开括号之前 / 闭括号之后（variant 3）');
    {
      // 括号占位簇的势力范围按左右半边分：点左半边落在括号【之外】，点右半边落在括号之后。
      //   判据落在可证伪的数字上：光标画在括号的左/右，且流位置不在字段内容里。
      await load(3);
      const c = await items();
      const y = await probe.run(async () => {
        const q = D.controls().items[0].rects[0];
        return q.y + q.h / 2;
      });
      const g = await geo();
      const z = await zoomNow();
      const openMid = (await allSlots()).filter((s: any) => s.owner === 1 && s.side === 1);
      const closeMid = (await allSlots()).filter((s: any) => s.owner === 1 && s.side === 2);

      await clickPt(g, openMid[0].x + 0.5, y, z);  // 中层开括号那一格的左半边
      const a = await caretOf();
      const ax = await probe.run(async () => CARET().x);
      check('★★ 点开括号的左半边 → 光标落在括号之前（不是被贴回括号之内）',
                a.flow < c[1][0] && ax / z < openMid[0].x + 1.0,
                `光标 ${a.flow} ｜ x=${(ax / z).toFixed(2)} ｜ 括号左缘 ${openMid[0].x.toFixed(2)}`);

      await clickPt(g, closeMid[0].x + 4.0, y, z);  // 闭括号那一格的右半边
      const b = await caretOf();
      const bx = await probe.run(async () => CARET().x);
      check('★★ 点闭括号的右半边 → 光标落在括号之后（不是被贴回括号之内）',
                b.flow > c[1][1] && bx / z > closeMid[0].x + 1.0,
                `光标 ${b.flow} ｜ x=${(bx / z).toFixed(2)} ｜ 括号左缘 ${closeMid[0].x.toFixed(2)}`);
      const sc7 = await probe.run(async () => await D.selfCheck());
      check('点括号外侧之后屏幕 == 引擎帧', sc7.screenVsEngineDiffPx === 0,
                `差 ${sc7.screenVsEngineDiffPx} px`);
    }

    log.section('[14.8] 方向键在括号边界上一格一格走（嵌套样例：反字前 / 天字前）');
    {
      // 报过的两条现象：光标在「反」前面按左键会一步跳到「冒号」前；在「天」前面按左键
      //   会一步跳到「悸」后面 —— 都是"整段跳过括号那一格"。
      // 判据是像素上的位移：一格 = 一枚括号的宽度（约 5.5pt），跳一整段 = 一个字 + 括号。
      await load(3);
      await probe.run(async () => await D.stopBlink());
      const z = await zoomNow();
      const c = await items();

      // 先看开括号那一侧：外层 [ 之后（＝反字前面）→ 按一下左键，只该停在原地
      await probe.run(async (a0) => await H.setCaret(a0), c[0][0]);
      const x1 = (await probe.run(async () => CARET().x)) / z;
      await probe.key('ArrowLeft');
      const a1 = await caretOf();
      const x0 = (await probe.run(async () => CARET().x)) / z;
      check('★★ 反字前按左键 → 停在字段内容起点（不退出括号、也不跳到冒号前）',
                a1.flow === c[0][0] && Math.abs(x1 - x0) < 0.5,
                `光标 ${a1.flow} ｜ x ${x1.toFixed(2)} → ${x0.toFixed(2)}` +
                  `（退 ${(x1 - x0).toFixed(2)} pt）`);

      // 闭括号那一侧同样：中层 ] 之后（＝天字前面）→ 按一下左键，只该退到 ] 之前
      await probe.run(async (a0) => await H.setCaret(a0), c[1][1] + 1);
      const y1 = (await probe.run(async () => CARET().x)) / z;
      await probe.key('ArrowLeft');
      const a2 = await caretOf();
      const y0 = (await probe.run(async () => CARET().x)) / z;
      check('★★ 天字前按左键 → 只退一格到闭括号之前（不是一步跳到悸字后面）',
                a2.flow === c[1][1] && (y1 - y0) > 2 && (y1 - y0) < 12,
                `光标 ${a2.flow} ｜ x ${y1.toFixed(2)} → ${y0.toFixed(2)}` +
                  `（退 ${(y1 - y0).toFixed(2)} pt）`);

      // 再按一下才跨过「三」那一格（一次一格，不跳）
      await probe.key('ArrowLeft');
      const a3 = await caretOf();
      check('★ 再按一下才退到「三」之前（一次一格，不跳格）', a3.flow === c[1][1] - 1,
                `光标 ${a3.flow}`);

      // 反向：从「三」前按右键，依次是 三 之前 → 三 之后（＝] 之前）→ ] 之后
      const seq = [];
      for (let i = 0; i < 3; ++i) {
        await probe.key('ArrowRight');
        seq.push((await caretOf()).flow);
      }
      check('★ 反向同样一格一格（三之前 → 三之后 → 闭括号之后）',
                JSON.stringify(seq) ===
                  JSON.stringify([c[1][1], c[1][1] + 1, c[1][1] + 2]),
                `${seq.join(' → ')}（#1 末尾 ${c[1][1]}）`);
    }
  }

    await finishEdit(probe, consoleErrors, state);
  });
});
