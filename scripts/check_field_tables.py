# -*- coding: utf-8 -*-
"""字段表闸：结构体的每个字段都必须在它那张表里，顺序也要一致。

要证伪的事：加了一个字段、忘了往字段表里补。C++ 没有反射，表与结构体之间没有编译器闸，
而这正是本仓踩过的那一类 —— 行盒的字段被抄在四处，绘制版本里有 advance_pt /
lead_top_pt / clip_text，自审比对里一个都没有，于是"改了行距、命令成功、画面不动"在自审
里是隐形的。表把四处收成一处之后，剩下的风险就只有"漏一行"。

判定：按声明顺序列出一个结构体的数据成员，与它的 `kXxxFields` 里的 `&Struct::name`
逐项比对。成员写成一行一个（带 `= 初值` 或不带）、没有函数、没有 `static` 成员 ——
这三个形状是这几张表覆盖的结构的现状；换了形状会让脚本读不出来，此时它报错退出，
不静默放过。

用法：
  python scripts/check_field_tables.py       # 报告，有问题退出码 1
  python scripts/check_field_tables.py -v    # 打印每张表的字段名
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# 文件、结构体、表名、表里的成员限定名。
TABLES = [
    ('src/core/layout/api/layout.h', 'LineGlyph', 'kLineGlyphFields', 'LineGlyph'),
    ('src/core/layout/api/layout.h', 'LineBracket', 'kLineBracketFields', 'LineBracket'),
    ('src/core/layout/api/layout.h', 'LineAtom', 'kLineAtomFields', 'LineAtom'),
    ('src/core/layout/api/layout.h', 'LineHint', 'kLineHintFields', 'LineHint'),
    ('src/core/layout/api/layout.h', 'LineCluster', 'kLineClusterFields', 'LineCluster'),
    ('src/core/layout/api/layout.h', 'Span', 'kSpanFields', 'LineBox::Span'),
    ('src/core/layout/api/layout.h', 'CellBox', 'kCellBoxFields', 'CellBox'),
    ('src/core/layout/api/layout.h', 'LineBox', 'kLineBoxFields', 'LineBox'),
    ('src/core/doc/api/char_format.h', 'CharFormat', 'kCharFormatFields', 'CharFormat'),
    ('src/core/doc/api/para_format.h', 'ParaFormatPatch', 'kParaFormatPatchFields',
     'ParaFormatPatch'),
]

# 一行一个数据成员：类型 + 名字 + 可选的初值。类型里可能出现 :: <> , * & 与空格。
FIELD_RE = re.compile(r'^\s*([A-Za-z_][\w:<>, \t\*&]*?)\s+([A-Za-z_]\w*)\s*(?:=[^;]*)?;$')


def strip_comments(text):
    """去掉注释与字符串字面量，免得注释里的花括号把深度算错。

    :param text: 源文件全文
    :returns: 去掉注释的全文（字符串原样保留）
    """
    out = []
    i = 0
    n = len(text)
    while i < n:
        if text.startswith('/*', i):
            j = text.find('*/', i + 2)
            if j < 0:
                raise SystemExit('注释没有闭合，脚本读不下去')
            i = j + 2
        elif text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
        elif text[i] == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == '\\' else 1
            out.append(text[i:j + 1])
            i = j + 1
        else:
            out.append(text[i])
            i += 1
    return ''.join(out)


def struct_body(text, name):
    """取出 `struct <name> { ... }` 的花括号内文（含嵌套结构体）。

    :param text: 去掉注释的全文
    :param name: 结构体名
    :returns: 花括号之间的原文
    """
    key = 'struct ' + name + ' {'
    i = text.find(key)
    if i < 0:
        raise SystemExit('找不到 struct {} —— 结构改名了，脚本要跟着改'.format(name))
    start = i + len(key)
    depth = 1
    j = start
    while j < len(text) and depth > 0:
        if text[j] == '{':
            depth += 1
        elif text[j] == '}':
            depth -= 1
        j += 1
    if depth != 0:
        raise SystemExit('struct {} 的花括号没有配平'.format(name))
    return text[start:j - 1]


def members(body):
    """按声明顺序列出结构体的数据成员名。

    只认"整行一条声明以分号结尾、且不含左括号"的形状：函数、`static` 常量、嵌套的
    类型声明都跳过。读不出来时返回空列表 —— 调用方会把它和表比对，于是报"少了"。

    :param body: 结构体花括号内文
    :returns: 成员名列表
    """
    out = []
    depth = 0
    for raw in body.split('\n'):
        line = raw.strip()
        if depth == 0 and line.endswith(';') and '(' not in line:
            if not line.startswith(('static', 'using', 'friend', 'typedef', 'enum', 'struct')):
                m = FIELD_RE.match(line)
                if m:
                    out.append(m.group(2))
        depth += line.count('{') - line.count('}')
    return out


def table_fields(text, table, qualifier):
    """取出 `kXxxFields = std::tuple{ ... }` 里的成员名，按书写顺序。

    :param text: 去掉注释的全文
    :param table: 表名
    :param qualifier: 表里的成员限定名（如 LineBox::Span）
    :returns: 成员名列表
    """
    key = table + ' = std::tuple{'
    i = text.find(key)
    if i < 0:
        raise SystemExit('找不到字段表 {} —— 表改名了，脚本要跟着改'.format(table))
    j = text.find('};', i)
    if j < 0:
        raise SystemExit('字段表 {} 没有结尾'.format(table))
    return re.findall(r'&' + re.escape(qualifier) + r'::(\w+)', text[i:j])


def main():
    """逐张表比对，有问题就列出来。"""
    problems = []
    verbose = '-v' in sys.argv
    for rel, name, table, qualifier in TABLES:
        path = os.path.join(ROOT, rel)
        with open(path, encoding='utf-8') as f:
            text = strip_comments(f.read())
        declared = members(struct_body(text, name))
        listed = table_fields(text, table, qualifier)
        if verbose:
            print('{} {}: {}'.format(table, qualifier, ' '.join(declared)))
        if not declared:
            # 空结构体（LineGlyph）没有字段要混，表本来就该是空的；两边都空就是一致。
            if not listed:
                continue
            problems.append('{}：一个字段都没读出来（结构体形状变了？脚本要跟着改）'.format(name))
            continue
        missing = [f for f in declared if f not in listed]
        extra = [f for f in listed if f not in declared]
        if missing:
            problems.append('{}：这些字段没进 {}：{}'.format(name, table, ', '.join(missing)))
        if extra:
            problems.append('{}：{} 里有不存在的字段：{}'.format(name, table, ', '.join(extra)))
        if not missing and not extra and declared != listed:
            problems.append('{}：{} 的顺序与声明顺序不同'.format(name, table))

    if problems:
        print('字段表闸：{} 条问题'.format(len(problems)))
        for p in problems:
            print('  ' + p)
        sys.exit(1)

    print('字段表闸：{} 张表的字段与声明逐项一致'.format(len(TABLES)))


if __name__ == '__main__':
    main()
