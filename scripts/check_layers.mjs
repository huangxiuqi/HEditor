// 分层闸：core 内部的 include 只能沿一条方向走，且跨层只许碰导出目录。
//
// 要证伪两件事：
//   一、目录名看着是分层的，实际谁都能 include 谁。CMake 只有一个 heditor_core，
//       include 根是 src/，写成 core/xxx 之后任何层都看得见任何层 —— 层与层的关系全靠人记。
//   二、就算方向对了，上层仍能拿到下层的内部头。方向只能保证"不往上找"，保证不了
//       "只看见契约"：doc 的 record_json.h 和 document.h 在 include 语法上没有区别。
//   三、导出目录自己漏。api/ 里的头若引用内部头，include 一个契约头就把实现一起拿了进来。
//
// 所以每层的导出头单独放 <层>/api/：跨层引用必须以 core/<层>/api/ 开头，
//   层根目录下的头只对本层开放。默认安全 —— 新加的头不放进 api/ 就自动是内部的。
//
// 用法（不需要构建）：
//   node scripts/check_layers.mjs
// 退出码 0 = 全绿，1 = 有越层。每条都打文件、行号与那条边。

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const SRC = path.join(ROOT, 'src');

// 允许的边：键是"从哪一层"，值是"可以 include 哪些层"。同层内部永远允许。
// 方向只有一条：越靠后的层知道的越多，前面的一律不认识后面的。
const ALLOWED = {
  utils: [],
  text: ['utils'],
  doc: ['utils'],
  layout: ['doc', 'text', 'utils'],
  compile: ['doc', 'layout', 'utils'],
  render: ['text', 'utils'],
  engine: ['compile', 'doc', 'layout', 'render', 'text', 'utils'],
};

// 还没有导出目录的层：它的头暂时都按契约算。
//   现在是空的 —— engine 做完 pimpl 之后也把契约头放进了 api/。
//   新加一层时如果确实还没有 api/，在这里登记；登记项本身是债，评审时看得见。
const NO_API_YET = new Set([]);

// 不在 core 下的目录（宿主入口）：它们属于最外层，只能用产品面与基础值类型。
const HOST_DIRS = new Set(['app', 'wasm']);
const HOST_ALLOWED = ['engine', 'utils'];

const INCLUDE_RE = /#include\s+"core\/([a-z_]+)\/([^"]+)"/g;

const problems = [];

// R3：导出目录必须是 include 闭包。
//   api/ 里的头若引用了本层或别层的内部头，外部 include 一个契约头就会把内部声明一起
//   拿进来 —— 闸看着是绿的，导出目录却漏成了筛子。
for (const file of sources(SRC)) {
  if (!isApiHeader(file)) continue;
  const lines = fs.readFileSync(file, 'utf8').split('\n');
  for (let i = 0; i < lines.length; i += 1) {
    if (!lines[i].includes('#include')) continue;
    for (const m of lines[i].matchAll(INCLUDE_RE)) {
      if (m[2].startsWith('api/')) continue;
      problems.push({
        where: path.relative(ROOT, file) + ':' + (i + 1),
        msg: `[R3] api 头引用了 ${m[1]}/${m[2]}，导出目录只许引用 api/`,
      });
    }
  }
}

/**
 * 导出目录里的头（src/core/<层>/api/）。
 * @param {string} file 绝对路径
 * @returns {boolean} true = 是导出头
 */
function isApiHeader(file) {
  const rel = path.relative(SRC, file).split(path.sep);
  return rel[0] === 'core' && rel.length >= 4 && rel[2] === 'api';
}

/**
 * 列出一棵树下的所有 C/C++ 源文件。
 * @param {string} dir 起始目录
 * @returns {string[]} 绝对路径
 */
function sources(dir) {
  const out = [];
  const walk = (d) => {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      const p = path.join(d, e.name);
      if (e.isDirectory()) walk(p);
      else if (/\.(h|cpp)$/.test(e.name)) out.push(p);
    }
  };
  walk(dir);
  return out;
}

/**
 * 文件属于哪一层。
 *
 * src/core/xxx/... 返回 xxx；src/app、src/wasm 返回 null（宿主，不受层表约束）；
 * 其余（例如 src/core/*.h 这种直接躺在 core 下的）也返回 null —— 那一层没有名字，
 * 出现这种文件本身该被看见，所以按"不在表里"报出来。
 * @param {string} file 绝对路径
 * @returns {string|null} 层名
 */
function layerOf(file) {
  const rel = path.relative(SRC, file).split(path.sep);
  if (rel[0] !== 'core') return null;
  if (rel.length < 3) return '';
  return rel[1];
}

/**
 * 宿主目录（wasm / app）：不属于任何一层，只能用产品面。
 * @param {string} file 绝对路径
 * @returns {string|null} 宿主目录名
 */
function hostOf(file) {
  const rel = path.relative(SRC, file).split(path.sep);
  return HOST_DIRS.has(rel[0]) ? rel[0] : null;
}

for (const file of sources(SRC)) {
  const from = layerOf(file);
  if (from === null) {
    const host = hostOf(file);
    if (host === null) continue;
    const lines = fs.readFileSync(file, 'utf8').split('\n');
    for (let i = 0; i < lines.length; i += 1) {
      if (!lines[i].includes('#include')) continue;
      for (const m of lines[i].matchAll(INCLUDE_RE)) {
        const to = m[1];
        const rest = m[2];
        if (!HOST_ALLOWED.includes(to)) {
          problems.push({
            where: path.relative(ROOT, file) + ':' + (i + 1),
            msg: `${host} -> ${to}（宿主只能用 ${HOST_ALLOWED.join(' / ')}）`,
          });
          continue;
        }
        if (!NO_API_YET.has(to) && !rest.startsWith('api/')) {
          problems.push({
            where: path.relative(ROOT, file) + ':' + (i + 1),
            msg: `${host} -> ${to}/${rest}：宿主只能引用 ${to}/api/`,
          });
        }
      }
    }
    continue;
  }
  if (!Object.prototype.hasOwnProperty.call(ALLOWED, from)) {
    problems.push({ where: path.relative(ROOT, file), msg: `层 ${from || '(core 根)'} 没在允许边表里` });
    continue;
  }
  const text = fs.readFileSync(file, 'utf8');
  const lines = text.split('\n');
  for (let i = 0; i < lines.length; i += 1) {
    const line = lines[i];
    if (!line.includes('#include')) continue;
    for (const m of line.matchAll(INCLUDE_RE)) {
      const to = m[1];
      const rest = m[2];
      if (to === from) continue;
      if (!ALLOWED[from].includes(to)) {
        problems.push({
          where: path.relative(ROOT, file) + ':' + (i + 1),
          msg: `${from} -> ${to}（${from} 只允许 ${ALLOWED[from].join(' / ') || '同层'}）`,
        });
        continue;
      }
      // 跨层只许引用导出目录。engine 还没有 api/，暂时放过（见 NO_API_YET）。
      if (!NO_API_YET.has(to) && !rest.startsWith('api/')) {
        problems.push({
          where: path.relative(ROOT, file) + ':' + (i + 1),
          msg: `${from} -> ${to}/${rest}：跨层只能引用 ${to}/api/，这是 ${to} 的内部头`,
        });
      }
    }
  }
}

if (problems.length === 0) {
  const layers = Object.keys(ALLOWED).join(' / ');
  const pending = NO_API_YET.size ? `；${[...NO_API_YET].join(' / ')} 暂无 api/（待 pimpl）` : '';
  console.log(`分层闸：${layers}；宿主 ${[...HOST_DIRS].join(' / ')} 只能用 ${HOST_ALLOWED.join(' / ')}/api${pending}`);
  process.exit(0);
}
console.log(`分层闸：${problems.length} 处越层`);
for (const p of problems) console.log(`  [${p.where}] ${p.msg}`);
process.exit(1);
