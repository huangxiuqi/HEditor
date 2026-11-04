// 语义定位：判据里不再写 setCaret(7) 这种数字。
//
// 为什么单独一份：prelude 那一层管"读什么"，这一层管"指的是哪一处"。合成一份之后
//   读数与定位会互相借名字，而两者的失效方式不同 —— 读数变了是断言口径变了，定位变了
//   是判据压根没测到它以为测的那一处。
//
// 两条硬规矩：
//   一、位置只能来自引擎。块的流起点与跨度由 docTree 快照给出，测试侧不按段落长度累加 ——
//       有控件、图片、合并的地方一加就偏，而偏了之后断言是假绿（落在别处，恰好也满足
//       那几个数）。
//   二、辅助只返坐标，不产生动作。合并、输入、拖选都调公开方法（H.tableOp / H.type /
//       H.select），这样失败时责任分得清：定位错还是产品错。

import type { BlockRef, Prelude, Rect, TableCell, TableSnap } from './prelude';

/**
 * 格内一段的坐标。段号只在这一次快照里有效：插一段之后要重新取。
 */
export interface ParaRef {
  block: number;
  start: number;
  end: number;
}

/**
 * 一个格的坐标视图。合并格被它覆盖的每个网格位置同时命中，返回的是同一个格。
 */
export interface CellApi {
  row: number;
  col: number;
  rowSpan: number;
  colSpan: number;
  block: number;
  start: number;
  end: number;
  para(k: number): ParaRef;
}

/**
 * 一张表的坐标视图。编号是文档序（1 基），格是逻辑网格坐标（1 基）。
 */
export interface TableApi {
  index: number;
  rows: number;
  cols: number;
  cell(r: number, c: number): CellApi;
}

/**
 * 结构快照：块流 + 每张表的格。
 */
export interface DocTreeApi {
  blocks: BlockRef[];
  tables: TableSnap[];
  table(n: number): TableApi;
}

/**
 * 只给坐标的定位目标。
 */
export interface CaretTarget {
  start(): Promise<number>;
  end(): Promise<number>;
}

/**
 * 控件定位目标：起始流位置、结束流位置、控制类下标、首个矩形。
 */
export interface ControlTarget extends CaretTarget {
  index(): Promise<number>;
  rect(): Promise<Rect | undefined>;
}

/**
 * 语义定位器：at.p(0).end()、at.doc().end()、at.control('r1').end。
 */
export interface AtApi {
  doc(): CaretTarget;
  p(n: number): CaretTarget;
  control(key: string): ControlTarget;
}

/**
 * 光标落在哪一格的结果，1 基。
 */
export interface CaretCell {
  table: number;
  row: number;
  col: number;
  para: number;
}

/**
 * 装配语义定位器。
 *
 * 依赖读数层的三个名字，不自己取 window 全局 —— 这样两份文件的依赖方向是显式的。
 *
 * @param api 读数层，需要 H / D / CARET
 * @returns 定位器、结构快照、状态摘要、光标所在格
 */
export function installScenario(api: Pick<Prelude, 'H' | 'D' | 'CARET'>) {
  const { H, D, CARET } = api;

  // 文档末的流位置。给一个越界值让引擎自己夹取 —— 按段落长度累加在有行内对象时会偏。
  const docEndFlow = async (): Promise<number> => {
    await H.setCaret(1e9);
    await H.flush();
    return CARET().flow;
  };

  // 结构快照：块流 + 每张表的格。
  //   合并格被它覆盖的每个网格位置同时命中，返回的是同一个格 —— 没有"空洞"这一档。
  const docTree = async (): Promise<DocTreeApi> => {
    const raw = (await D.docTree()) || ({} as Partial<DocTreeApi>);
    const blocks = raw.blocks || [];
    const tables = raw.tables || [];
    const flowOf = (b: number): number => (blocks[b] ? blocks[b].flow : -1);
    const spanOf = (b: number): number => (blocks[b] ? blocks[b].span : 0);

    const wrapCell = (c: TableCell): CellApi => {
      const last = c.first + c.count - 1;
      return {
        row: c.row + 1,
        col: c.col + 1,
        rowSpan: c.rowSpan,
        colSpan: c.colSpan,
        block: c.first,
        start: flowOf(c.first),
        end: flowOf(last) + spanOf(last),
        // 格内第 k 段（1 基）的坐标。段号只在这一次快照里有效：插一段之后要重新取。
        para(k: number): ParaRef {
          if (k < 1 || k > c.count) {
            throw new Error('这一格只有 ' + c.count + ' 段，没有第 ' + k + ' 段');
          }
          const b = c.first + k - 1;
          return { block: b, start: flowOf(b), end: flowOf(b) + spanOf(b) };
        },
      };
    };

    const table = (n: number): TableApi => {
      const t = tables[n - 1];
      if (!t) throw new Error('没有第 ' + n + ' 张表（共 ' + tables.length + ' 张）');
      return {
        index: n,
        rows: t.rows,
        cols: t.cols,
        cell(r: number, c: number): CellApi {
          const hit = t.cells.find(
            (x) => r - 1 >= x.row && r - 1 < x.row + x.rowSpan &&
                   c - 1 >= x.col && c - 1 < x.col + x.colSpan);
          if (!hit) {
            throw new Error('第 ' + n + ' 张表没有第 ' + r + ' 行第 ' + c + ' 列（表是 ' +
              t.rows + 'x' + t.cols + '）');
          }
          return wrapCell(hit);
        },
      };
    };

    return { blocks, tables, table };
  };

  // 语义定位器：at.p(0).end()、at.doc().end()、at.control('r1').end。
  //   段号 0 基（与 H.paragraphs 同序），只给坐标。
  const at: AtApi = {
    doc() {
      return { start: async () => 0, end: docEndFlow };
    },
    p(n: number) {
      const pick = async (): Promise<BlockRef> => {
        const d = await docTree();
        const b = d.blocks[n];
        if (!b) throw new Error('没有第 ' + n + ' 段（共 ' + d.blocks.length + ' 段）');
        return b;
      };
      return {
        start: async () => (await pick()).flow,
        end: async () => {
          const b = await pick();
          return b.flow + b.span;
        },
      };
    },
    control(key: string) {
      const pick = async () => {
        const items = (await D.controls()).items || [];
        const hit = items.find((x) => x.key === key);
        if (!hit) throw new Error('没有 key 为 ' + key + ' 的控件（现有 ' +
          items.map((x) => x.key).join(', ') + '）');
        return hit;
      };
      return {
        start: async () => (await pick()).s,
        end: async () => (await pick()).e,
        index: async () => (await pick()).i,
        rect: async () => ((await pick()).rects || [])[0],
      };
    },
  };

  // 光标落在哪一格（1 基，与 table(r).cell(r, c) 同一口径）。
  //   为什么要有这一条：tableState 的 cellRow / cellCol 是 0 基，而快照的 cell(r, c) 是
  //   1 基。两套基数摆在同一张用例里，换算错一次就是一条假绿 —— 让用例只读一套。
  //   合并格按宿主格报：被它覆盖的位置也回同一个 (row, col)，与 cell(r, c) 一致。
  //   不在表格里时返回 null。
  const caretCell = async (): Promise<CaretCell | null> => {
    const flow = CARET().flow;
    const d = await docTree();
    let block = -1;
    d.blocks.forEach((b, i) => {
      if (flow >= b.flow) block = i;
    });
    if (block < 0) return null;
    for (let ti = 0; ti < d.tables.length; ++ti) {
      const t = d.tables[ti];
      for (const c of t.cells) {
        if (block < c.first || block >= c.first + c.count) continue;
        return { table: ti + 1, row: c.row + 1, col: c.col + 1, para: block - c.first + 1 };
      }
    }
    return null;
  };

  // 状态摘要：一份能读的"文档长什么样 + 光标在哪"。
  //   一条断言盖住段数、段落文字、表格形状与合并跨度；改坏了 diff 直接指出哪一行不对。
  //   格内段落不逐段列（那会把一张 3x5 的表摊成十几行空段），只在表格那一段里按行列画；
  //   合并格在左上角标跨度，被它覆盖的其余位置标 ^。
  const outline = async (): Promise<string> => {
    const ps = await H.paragraphs();
    const d = await docTree();
    // 哪些块在格子里：格自己带着块区间，遍历一遍就够，不另算。
    const inCell = new Set<number>();
    d.tables.forEach((t) => {
      t.cells.forEach((c) => {
        for (let k = 0; k < c.count; ++k) inCell.add(c.first + k);
      });
    });
    const lines: string[] = [];
    ps.forEach((t, i) => {
      if (!inCell.has(i)) lines.push('p' + i + ' "' + t + '"');
    });
    for (let ti = 1; ti <= d.tables.length; ++ti) {
      const t = d.table(ti);
      lines.push('table ' + ti + ' ' + t.rows + 'x' + t.cols);
      const seen = new Set<number>();
      for (let r = 1; r <= t.rows; ++r) {
        const cells: string[] = [];
        for (let c = 1; c <= t.cols; ++c) {
          const cell = t.cell(r, c);
          if (seen.has(cell.block)) {
            cells.push('^');
            continue;
          }
          seen.add(cell.block);
          cells.push(cell.rowSpan > 1 || cell.colSpan > 1
            ? cell.rowSpan + 'x' + cell.colSpan
            : '.');
        }
        lines.push('  r' + r + '  ' + cells.join(' '));
      }
    }
    const flow = CARET().flow;
    let block = 0;
    d.blocks.forEach((b, i) => {
      if (flow >= b.flow) block = i;
    });
    // 光标落在哪一格：格区间是半开 [first, first+count)，空格的 start 与 end 重合也算在里面。
    let where = '';
    d.tables.forEach((t, ti) => {
      t.cells.forEach((c) => {
        if (block < c.first || block >= c.first + c.count) return;
        where = ' table ' + (ti + 1) + ' r' + (c.row + 1) + 'c' + (c.col + 1) +
          ' p' + (block - c.first + 1);
      });
    });
    lines.push('caret' + (where || ' p' + block) + ' @' + flow);
    return lines.join('\n');
  };

  return { at, docTree, outline, caretCell };
}

/**
 * 定位器的完整形状，由装配函数的返回值推出。
 */
export type Scenario = ReturnType<typeof installScenario>;
