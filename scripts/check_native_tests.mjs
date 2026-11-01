// native 判据的边界闸：只许算，不许看画、不许模拟交互、不许出图。
//
// 要证伪的事：native 判据说"通过"了，浏览器上一跑就不对。原因不是断言写错，是它验的
//   那一层根本不在用户走的那条路上 —— 从引擎的 Bitmap 到屏幕上那块画布还隔着 wasm 边界
//   拷贝、Worker 往返、putImageData 与视口换算、主画布合成四层；交互又远一层，native
//   直接收算好的磅坐标，绕过的正是最容易错的"clientX 到磅"那一步。
//
// 用法（不需要构建）：
//   node scripts/check_native_tests.mjs
// 退出码 0 = 没有越界，1 = 有。

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const DIR = path.join(ROOT, 'tests');

// 禁止的三类调用。命中即是越界：它们的结论都跨不出 native。
//
// 只禁"读回"与"模拟"：present / repaint 这类驱动调用不算 —— 它们只是让引擎画一次，
//   不构成假证据。真正的问题在读回那一刻（像素断言）与假装用户那一刻（事件模拟）。
const BANNED = [
  { re: /\.frame\(\)|frameBytes\(\)|\brawFrame\b|\bauditFrame\b|\bframeDigest\b|\bpagePixels\b|\bframeDiffBetween\b/,
    why: '读帧像素' },
  { re: /\bpaintPage\b|\bpageBitmap\b|\brasterPage\b/, why: '光栅入口' },
  { re: /\bdispatchKey\b|\bKeyEvent\b|\bPointerEvent\b|\.mouse\b|\btextarea\b|\.heditor-/,
    why: '交互模拟' },
];

// 递归列出 tests 下的判据源文件：单元判据按层分目录，不能只看根目录。
const files = [];
(function walk(dir) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) walk(p);
    else if (e.name.endsWith('.cpp')) files.push(p);
  }
})(DIR);
files.sort();

const problems = [];
for (const file of files) {
  const lines = fs.readFileSync(file, 'utf8').split('\n');
  lines.forEach((l, i) => {
    // 注释里提到这些名字是解释，不是调用。
    const code = l.replace(/\/\/.*$/, '').replace(/^\s*\*.*$/, '');
    for (const b of BANNED) {
      if (!b.re.test(code)) continue;
      problems.push(`${path.relative(ROOT, file)}:${i + 1} ${b.why}`);
      break;
    }
  });
}

if (problems.length === 0) {
  console.log('native 判据边界：只算不呈现、不模拟交互');
  process.exit(0);
}

console.error(`native 判据越界 ${problems.length} 处（读帧像素只能在 web 侧）：`);
for (const p of problems) console.error('  ' + p);
process.exit(1);
