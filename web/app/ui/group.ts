// 组组件：若干排动作 + 组名。
//
// 组只做两件事：把子组件按排摆好（每排一行、排与排竖着叠）、把 update 转发下去。它不解释
//   自己的内容 —— 所以"加一个组"只需要给一份描述，不需要在这里加分支。
import { createButton } from './button';
import { createChoice } from './choice';
import { createDropdown } from './dropdown';
import { createMenu } from './menu';
import { createStack } from './stack';
import {
  isChoice,
  isDropdown,
  isMenu,
  isStack,
  type Component,
  type Group,
  type Item,
} from './types';

/**
 * 造一项（按钮 / 下拉框 / 竖排按钮列 / 下拉菜单 / 面板按钮）。
 * @param item 描述
 * @returns 组件
 */
function makeItem(item: Item): Component {
  if (isStack(item)) return createStack(item);
  if (isChoice(item)) return createChoice(item);
  if (isDropdown(item)) return createDropdown(item);
  if (isMenu(item)) return createMenu(item);
  return createButton(item);
}

/**
 * 造一组动作。
 * @param group 组描述（单排 items 或分排 rows）
 * @returns 组件（update 转发给子组件）
 */
export function createGroup(group: Group): Component {
  const el = document.createElement('div');
  el.className = 'heditor-ribbon__group';

  const body = document.createElement('div');
  body.className = 'heditor-ribbon__rows';
  const kids: Component[] = [];
  const rows: Item[][] = group.rows ?? [group.items ?? []];
  for (const items of rows) {
    const row = document.createElement('div');
    row.className = 'heditor-ribbon__items';
    for (const item of items) {
      const kid = makeItem(item);
      kids.push(kid);
      row.appendChild(kid.el);
    }
    body.appendChild(row);
  }

  const cap = document.createElement('div');
  cap.className = 'heditor-ribbon__caption';
  cap.textContent = group.label;

  el.append(body, cap);

  return {
    el,
    /**
     * 重读这一组每一项的回显。
     */
    update(): void {
      for (const kid of kids) kid.update();
    },
  };
}
