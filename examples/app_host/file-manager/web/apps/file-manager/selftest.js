/*!
 * selftest.js · 文件管理器自检（模型 + 当前应用的 UI 连线）
 * ------------------------------------------------------------------
 * 结果写入 window.__WB_FM_CHECKS = [{ name, ok, detail }]；每次检查完一条就
 * 更新，方便外部轮询。模型部分全部使用隔离的 FileModel + 内存 storage；
 * UI 部分只操作当前 app 的公开接口和真实 DOM，最后把演示数据恢复到种子。
 *
 * 这里不是测试框架：没有 describe/it，只有 check(name, fn) 顺序执行。
 */

import { FileModel, validateName } from './model.js';
import { createSeed, DEFAULT_EXPANDED } from './seed.js';

const entries = [];

function setChecks() {
  window.__WB_FM_CHECKS = entries.slice();
  return window.__WB_FM_CHECKS;
}

function assert(cond, message) {
  if (!cond) throw new Error(message || '断言失败');
}

async function check(name, fn) {
  let ok = true;
  let detail = '';
  try {
    await fn();
  } catch (err) {
    ok = false;
    detail = (err && err.message) || String(err);
  }
  entries.push({ name, ok, detail });
  setChecks();
  return ok;
}

/* ── 测试用内存 storage（与 localStorage 同形） ─────────────── */

function memoryStorage() {
  const map = new Map();
  return {
    getItem(key) { return map.has(key) ? map.get(key) : null; },
    setItem(key, value) { map.set(key, String(value)); },
    removeItem(key) { map.delete(key); },
    clear() { map.clear(); },
    key(i) { return [...map.keys()][i] ?? null; },
    get length() { return map.size; },
    _map: map,
  };
}

function walk(node, out = []) {
  out.push(node);
  for (const child of node.children || []) walk(child, out);
  return out;
}

function byName(model, name) {
  return model.allNodes().find((n) => n.name === name) || null;
}

function countNodes(tree) {
  return walk(tree).length;
}

/* ── UI 小工具：只走宿主与开放的 shadowRoot ─────────────────── */

function shadowOf(host) {
  return host && host.shadowRoot ? host.shadowRoot : null;
}

function rowsOf(app) {
  const root = shadowOf(app.listView.el);
  return root ? [...root.querySelectorAll('.lv-row')] : [];
}

function cellsOf(app) {
  const root = shadowOf(app.gridView.el);
  return root ? [...root.querySelectorAll('.ag-cell')] : [];
}

function rowName(row) {
  const text = row.querySelector('.fm-name-text');
  return text ? text.textContent : '';
}

function rowById(app, id) {
  return rowsOf(app).find((row) => String(row.dataset.id) === String(id)) || null;
}

function cellById(app, id) {
  return cellsOf(app).find((c) => String(c.dataset.id) === String(id)) || null;
}

function cellLabel(cell) {
  const text = cell ? cell.querySelector('.fm-glabel') : null;
  return text ? text.textContent : '';
}

function clickRow(row, { ctrl = false, shift = false } = {}) {
  row.dispatchEvent(new MouseEvent('click', {
    bubbles: true, composed: true, ctrlKey: ctrl, shiftKey: shift,
  }));
}

function clickTree(app, id) {
  const root = shadowOf(app.tree.el);
  const row = root ? root.querySelector(`.tv-row[data-id="${id}"]`) : null;
  assert(row, `树里没有 ${id}`);
  row.click();
}

function lastCrumb(app) {
  const root = shadowOf(app.crumb.el);
  if (!root) return '';
  const btns = [...root.querySelectorAll('.bc-btn')];
  return btns.length ? btns[btns.length - 1].textContent : '';
}

function statusText(app) {
  const root = shadowOf(app.studio.status && app.studio.status.el);
  if (!root) return '';
  return root.textContent.replace(/\s+/g, ' ').trim();
}

function clickSegmented(app, value) {
  const root = shadowOf(app.seg.el);
  const btn = root ? root.querySelector(`.seg-item[data-value="${value}"]`) : null;
  assert(btn, `找不到视图按钮 ${value}`);
  btn.click();
}

function openModal() {
  const hosts = [...document.querySelectorAll('[data-wb="Modal"]')];
  for (let i = hosts.length - 1; i >= 0; i -= 1) {
    const root = shadowOf(hosts[i]);
    const dlg = root ? root.querySelector('.md') : null;
    if (dlg && !dlg.hidden) return hosts[i];
  }
  return null;
}

function clickModal(modal, action = 'confirm') {
  const root = shadowOf(modal);
  const btn = root ? root.querySelector(`.md-btn[data-action="${action}"]`) : null;
  assert(btn, `弹窗里没有按钮 ${action}`);
  btn.click();
}

function modalError(modal) {
  const root = shadowOf(modal);
  const err = root ? root.querySelector('.md-err') : null;
  return err ? { hidden: err.hidden, text: err.textContent } : { hidden: true, text: '' };
}

function dispatchSearch(app, text) {
  const root = shadowOf(app.search.el);
  const host = root ? root.querySelector('[data-wb="TextInput"]') : null;
  assert(host, '搜索框里没有 TextInput');
  host.dispatchEvent(new CustomEvent('change', {
    detail: { value: String(text), source: 'selftest' },
    bubbles: true,
    composed: true,
  }));
}

function key(app, k, { ctrl = false, shift = false, alt = false } = {}) {
  document.dispatchEvent(new KeyboardEvent('keydown', {
    key: k,
    bubbles: true,
    composed: true,
    ctrlKey: ctrl,
    shiftKey: shift,
    altKey: alt,
  }));
}

function keyOn(el, k) {
  el.dispatchEvent(new KeyboardEvent('keydown', {
    key: k, bubbles: true, composed: true, cancelable: true,
  }));
}

function parentWithClass(el, cls) {
  let cur = el && el.parentNode;
  while (cur) {
    if (cur.classList && cur.classList.contains(cls)) return cur;
    cur = cur.parentNode;
  }
  return null;
}

function inlineInput(app) {
  const view = app._view === 'grid' ? app.gridView : app.listView;
  const root = shadowOf(view && view.el);
  if (!root) return null;
  const input = root.querySelector('.fm-inline-input');
  if (!input) return null;
  const row = parentWithClass(input, app._view === 'grid' ? 'ag-cell' : 'lv-row');
  return { input, row, id: row ? row.dataset.id : '' };
}

function typeInline(input, text) {
  input.value = String(text);
  input.dispatchEvent(new Event('input', { bubbles: true, composed: true }));
}

async function settle(app) {
  await app.whenIdle();
  await Promise.resolve();
  await Promise.resolve();
  await Promise.resolve();
  await Promise.resolve();
}

function nextFrame() {
  return new Promise((resolve) => requestAnimationFrame(() => resolve()));
}

async function menuRect(app) {
  await nextFrame();
  await nextFrame();
  const el = app.ctxMenu && app.ctxMenu._list;
  assert(el && getComputedStyle(el).display !== 'none', '菜单列表应可见');
  return el.getBoundingClientRect();
}

function assertMenuInViewport(r, label) {
  assert(r.width > 0 && r.height > 0, `${label} 菜单尺寸为 0`);
  assert(r.left >= 0 && r.top >= 0, `${label} 菜单位置越界：left=${r.left} top=${r.top}`);
  assert(r.right <= innerWidth + 1 && r.bottom <= innerHeight + 1,
    `${label} 菜单超出视口：right=${r.right} bottom=${r.bottom} vp=${innerWidth}x${innerHeight}`);
}

/* ── 模型检查 ───────────────────────────────────────────────── */

async function modelChecks() {
  await check('模型 · 种子：≥4 个顶层文件夹 / ≥30 节点 / id 唯一', () => {
    const m = new FileModel({ latency: 0 });
    const all = m.allNodes();
    assert(m.children('root').length >= 4, `顶层文件夹 ${m.children('root').length}`);
    assert(all.length >= 30, `节点数 ${all.length}`);
    const ids = all.map((n) => n.id);
    assert(new Set(ids).size === ids.length, '存在重复 id');
    assert(m.node('f-workspace') && m.node('f-assets'), '顶层文件夹缺失');
    m.dispose();
  });

  await check('模型 · 名称校验：空 / 斜杠 / .. / 超长 / 重名', () => {
    const siblings = ['文档', 'DOC'];
    assert(!validateName('  ', siblings).ok, '空名应失败');
    assert(!validateName('a/b', siblings).ok, '含斜杠应失败');
    assert(!validateName('..', siblings).ok, '.. 应失败');
    assert(!validateName('.', siblings).ok, '. 应失败');
    assert(!validateName('x'.repeat(65), siblings).ok, '超长应失败');
    assert(!validateName('doc', siblings).ok, '大小写不敏感重名应失败');
    assert(!validateName('文档', siblings).ok, '同级重名应失败');
    const ok = validateName('  合法名字.ctx  ', siblings);
    assert(ok.ok && ok.name === '合法名字.ctx', '合法名应 trim 后通过');
  });

  await check('模型 · 新建：非法名不改树，合法名成功并通知', async () => {
    const m = new FileModel({ latency: 0 });
    let notices = 0;
    const off = m.subscribe(() => { notices += 1; });
    const before = m.children('f-workspace').length;

    const bad = await m.createFolder('f-workspace', 'bad/name');
    assert(!bad.ok && bad.code === 'INVALID_NAME', '非法名应返回 INVALID_NAME');
    assert(m.children('f-workspace').length === before, '失败不应改树');

    const good = await m.createFolder('f-workspace', '  自检文件夹  ');
    assert(good.ok, `合法名应成功：${good.message || ''}`);
    assert(m.children('f-workspace').length === before + 1, '成功后应多一项');
    assert(byName(m, '自检文件夹'), '应能按名字找到');
    assert(notices === 1, '只有成功变更才通知');
    off();
    m.dispose();
  });

  await check('模型 · 新建/删除 → 撤销/重做恢复节点数与路径', async () => {
    const m = new FileModel({ latency: 0 });
    const parentPath = m.pathText('f-workspace');
    const base = m.allNodes().length;

    const created = await m.createFolder('f-workspace', '撤销样张');
    assert(created.ok, '创建失败');
    const id = byName(m, '撤销样张')?.id;
    assert(id, '找不到新建节点');
    assert(m.allNodes().length === base + 1, '节点数 +1');
    assert(m.pathText(id).startsWith(parentPath), '路径应位于父文件夹下');

    await m.undo();
    assert(!m.node(id), '撤销后节点应消失');
    assert(m.allNodes().length === base, '撤销后节点数恢复');

    await m.redo();
    assert(m.node(id), '重做后节点应回来');
    assert(m.allNodes().length === base + 1, '重做后节点数恢复');

    const removed = await m.remove([id]);
    assert(removed.ok && Array.isArray(removed.removed) && removed.removed.length === 1, '删除应返回快照');
    assert(!m.node(id), '删除后节点应消失');
    await m.undo();
    assert(m.node(id), '删除撤销后节点应回来');
    m.dispose();
  });

  await check('模型 · 删除非空文件夹 → 撤销恢复整棵子树', async () => {
    const m = new FileModel({ latency: 0 });
    const folder = m.node('f-docs');
    assert(folder && folder.children.length, '种子里的 f-docs 应非空');
    const subtree = countNodes(folder);
    const base = m.allNodes().length;

    const r = await m.remove(['f-docs']);
    assert(r.ok, '删除非空文件夹应成功');
    assert(!m.node('f-docs'), '删除后父节点不在了');
    assert(m.allNodes().length === base - subtree, '整棵子树被移除');

    await m.undo();
    assert(m.node('f-docs'), '撤销后文件夹回来');
    assert(m.allNodes().length === base, '撤销后节点数恢复');
    assert(m.node('file-spec'), '子树里的文件也回来');
    m.dispose();
  });

  await check('模型 · 重命名 → 撤销恢复旧名', async () => {
    const m = new FileModel({ latency: 0 });
    const r = await m.rename('file-readme', '说明-改名.txt');
    assert(r.ok, '重命名失败');
    assert(m.node('file-readme').name === '说明-改名.txt', '名称没变');
    assert(m.historyLabel.includes('重命名'), '历史标签应描述重命名');
    await m.undo();
    assert(m.node('file-readme').name === '说明.txt', '撤销后旧名恢复');
    m.dispose();
  });

  await check('模型 · move：正常移动 + 子孙拒绝 + 同父 NOOP', async () => {
    const m = new FileModel({ latency: 0 });

    const moved = await m.move(['file-readme'], 'f-downloads');
    assert(moved.ok, '正常移动应成功');
    assert(m.parentOf('file-readme').id === 'f-downloads', '父级应为下载');

    const intoSelf = await m.move(['f-workspace'], 'f-docs');
    assert(!intoSelf.ok && intoSelf.code === 'FORBIDDEN', '移动到自身子孙应拒绝');

    const noop = await m.move(['file-plan'], 'f-workspace');
    assert(!noop.ok && noop.code === 'NOOP', '同父级移动应是 NOOP');

    const root = await m.move(['file-plan'], 'root');
    assert(!root.ok && root.code === 'FORBIDDEN', '移动到 root 应拒绝');
    m.dispose();
  });

  await check('模型 · copy：目标重名 CONFLICT，换文件夹成功且 id 不同', async () => {
    const m = new FileModel({ latency: 0 });
    const conflict = await m.copy(['file-readme'], 'f-workspace');
    assert(!conflict.ok && conflict.code === 'CONFLICT', '同目录复制应 CONFLICT');

    const ok = await m.copy(['file-readme'], 'f-assets');
    assert(ok.ok, '复制到另一文件夹应成功');
    const copies = m.children('f-assets').filter((n) => n.name === '说明.txt');
    assert(copies.length === 1, '目标里应有一份复制品');
    assert(copies[0].id !== 'file-readme', '复制品应重新分配 id');

    const intoOwnChild = await m.copy(['f-assets'], 'f-models');
    assert(!intoOwnChild.ok && intoOwnChild.code === 'FORBIDDEN', '复制进自身子孙应拒绝');
    m.dispose();
  });

  await check('模型 · search：命中名称 / 非递归只看当前层 / 无结果为空', () => {
    const m = new FileModel({ latency: 0 });
    const hit = m.search('root', '项目', { recursive: true });
    assert(hit.some((r) => r.name === '项目简报.md'), '递归搜索应命中');
    assert(hit.every((r) => typeof r.pathText === 'string'), '每条结果应带路径');

    const shallow = m.search('f-workspace', '开场白', { recursive: false });
    const deep = m.search('f-workspace', '开场白', { recursive: true });
    assert(shallow.length === 0, '非递归不应搜到子目录内容');
    assert(deep.length === 1, '递归应搜到子目录内容');

    assert(m.search('root', '不存在的关键词').length === 0, '无结果应为空数组');
    m.dispose();
  });

  await check('模型 · 排序：文件夹优先 / name 升序 / size 降序 / mtime 降序', () => {
    const m = new FileModel({ latency: 0 });

    const byName = m.list('f-workspace', { sortKey: 'name', sortDir: 'asc' });
    const firstFile = byName.findIndex((n) => n.kind === 'file');
    assert(firstFile > 0, '文件夹应排在文件前');
    assert(byName.slice(firstFile).every((n) => n.kind === 'file'), '文件组应连续');
    assert(byName.slice(0, firstFile).every((n) => n.kind === 'folder'), '文件夹组应连续');
    const names = byName.slice(firstFile).map((n) => n.name);
    const sorted = names.slice().sort((a, b) => a.localeCompare(b, 'zh-Hans-CN'));
    assert(names.join('\u0001') === sorted.join('\u0001'), 'name 应升序');

    const bySize = m.list('f-downloads', { sortKey: 'size', sortDir: 'desc' });
    assert(bySize[0].kind === 'folder', '文件夹仍应优先');
    const fileSizes = bySize.filter((n) => n.kind === 'file').map((n) => n.size);
    for (let i = 1; i < fileSizes.length; i += 1) {
      assert(fileSizes[i - 1] >= fileSizes[i], 'size 应降序');
    }

    const byTime = m.list('f-workspace', { sortKey: 'mtime', sortDir: 'desc' });
    const times = byTime.filter((n) => n.kind === 'file').map((n) => n.mtime);
    for (let i = 1; i < times.length; i += 1) {
      assert(times[i - 1] >= times[i], 'mtime 应降序');
    }
    m.dispose();
  });

  await check('模型 · 持久化往返：同一 storage 的第二个模型一致', async () => {
    const storage = memoryStorage();
    const m1 = new FileModel({ storage, latency: 0 });
    const base = m1.allNodes().length;
    const r = await m1.createFolder('f-workspace', '持久化样张');
    assert(r.ok, '创建失败');
    const id = byName(m1, '持久化样张')?.id;
    assert(id, '找不到新节点');
    const path = m1.pathText(id);
    m1.dispose();

    const m2 = new FileModel({ storage, latency: 0 });
    assert(m2.allNodes().length === base + 1, '节点数应保持一致');
    assert(m2.node(id), 'id 应持久化');
    assert(m2.pathText(id) === path, '路径应保持一致');
    m2.dispose();
  });

  await check('模型 · 损坏 JSON / 版本不符 → 回种子且不抛错', () => {
    const storage = memoryStorage();
    storage.setItem('wb-fm:fs', JSON.stringify({ v: 1, value: 'not-a-tree' }));
    const m = new FileModel({ storage, latency: 0 });
    assert(m.allNodes().length === countNodes(createSeed()), '损坏数据应回种子');
    m.dispose();

    const storage2 = memoryStorage();
    storage2.setItem('wb-fm:fs', '{ 这不是 JSON');
    const m2 = new FileModel({ storage: storage2, latency: 0 });
    assert(m2.children('root').length >= 4, '坏 JSON 也应回种子');
    m2.dispose();

    const storage3 = memoryStorage();
    storage3.setItem('wb-fm:fs', JSON.stringify({ v: 99, value: { children: [] } }));
    const m3 = new FileModel({ storage: storage3, latency: 0 });
    assert(m3.children('root').length >= 4, '版本不符应回种子');
    m3.dispose();
  });

  await check('模型 · sanitize：非法 kind / 缺 size / 重名 / 重复 id / 空名', () => {
    const storage = memoryStorage();
    storage.setItem('wb-fm:fs', JSON.stringify({
      v: 1,
      value: {
        id: 'root',
        name: '',
        kind: 'folder',
        children: [
          {
            id: 'f-a',
            name: '文件夹A',
            kind: 'folder',
            children: [{ id: 'c-a', name: '', kind: 'mystery', children: [] }],
          },
          { id: 'f-a', name: '重复 ID', kind: 'file', size: 1 },
          { id: 'f-b', name: '文件夹A', kind: 'file' },
          { id: 'f-c', name: '   已命名   ', kind: 'file', size: -3 },
        ],
      },
    }));
    const m = new FileModel({ storage, latency: 0 });
    const all = m.allNodes();
    const ids = all.map((n) => n.id);
    assert(new Set(ids).size === ids.length, 'sanitize 后 id 应唯一');
    assert(all.every((n) => n.kind === 'folder' || n.kind === 'file'), 'kind 应归一');
    const kids = m.children('root');
    assert(kids.every((n) => n.name.length > 0), '空名应替换');
    assert(new Set(kids.map((n) => n.name.toLowerCase())).size === kids.length, '同级名应去重');
    const fb = kids.find((n) => n.id === 'f-b');
    assert(fb && fb.kind === 'file' && fb.size === 0, '缺 size 的 file 应补 0');
    const fc = kids.find((n) => n.id === 'f-c');
    assert(fc && fc.name === '已命名' && fc.size === 0, '负 size 应钳到 0');
    m.dispose();
  });
}

/* ── UI 检查 ────────────────────────────────────────────────── */

async function uiChecks(app) {
  await check('UI · 六个区域都存在，Windows 风格骨架（无菜单栏/标题/统计行，单导航窗格）', () => {
    const areas = [...document.querySelectorAll('[data-wb-area]')].map((el) => el.dataset.wbArea);
    for (const name of ['top', 'left', 'center', 'right', 'bottom', 'status']) {
      assert(areas.includes(name), `缺少区域 ${name}`);
    }
    assert(app.studio.title === '文件管理器', `标题是 ${app.studio.title}`);
    assert(app.studio.status, '状态栏没有注册 StatusBar');
    const missing = [...document.querySelectorAll('[data-wb]')].filter((el) => !shadowOf(el));
    assert(missing.length === 0, `${missing.length} 个宿主缺 shadow`);

    // 顶部：标题栏 + 命令栏 + 地址栏三层，没有旧菜单栏、没有“仅当前目录”复选框、没有大标题/统计行
    const titlebar = document.querySelector('[data-fm="titlebar"]');
    const commandBar = document.querySelector('[data-fm="command-bar"]');
    const addressBar = document.querySelector('[data-fm="address-bar"]');
    assert(titlebar, '缺少标题栏');
    assert(titlebar.querySelector('.fm-app-title').textContent === '文件管理器', '标题栏应用标题应为 文件管理器');
    assert(titlebar.nextElementSibling === commandBar, '标题栏应紧邻并位于命令栏之前');
    assert(commandBar.nextElementSibling === addressBar, '命令栏应紧邻并位于地址栏之前');
    assert(!titlebar.querySelector('[data-fm="window-controls"]'), '虚拟模式不应显示窗口控制按钮');
    assert(commandBar, '缺少命令栏');
    assert(addressBar, '缺少地址栏');
    assert(document.querySelector('[data-fm="cmd-new"]'), '命令栏缺少“新建”');
    assert(['cmd-cut', 'cmd-copy', 'cmd-paste', 'cmd-rename', 'cmd-delete'].every((k) => document.querySelector(`[data-fm="${k}"]`)), '命令栏缺操作按钮');
    assert(document.querySelector('[data-fm="view-menu"]'), '缺少 排序/查看/⋯ 菜单组');
    const menuRoot = shadowOf(app.viewMenu.el);
    const menuBtns = menuRoot ? [...menuRoot.querySelectorAll('.mb-item')] : [];
    assert(menuBtns.length === 3, `菜单栏应有 3 个顶级项，实际 ${menuBtns.length}`);
    assert(menuBtns.every((b) => !b.textContent.includes('▾')), '顶级菜单文字不应含缺失字形的 ▾');
    assert(menuBtns[0].querySelector('.mb-chev svg') && menuBtns[1].querySelector('.mb-chev svg'),
      '排序/查看应使用 SVG 下拉箭头');
    assert(!document.querySelector('[data-fm="recursive"]'), '不应再有“仅当前目录”复选框');
    assert(!document.querySelector('[data-fm="center-title"]'), '不应再有中栏大标题');
    assert(!document.querySelector('[data-fm="center-stats"]'), '不应再有中栏统计行');

    // 列头顺序：名称 / 修改日期 / 类型 / 大小
    const colOrder = [...app._colsEl.querySelectorAll('.fm-col')].map((b) => b.dataset.fmCol).join(',');
    assert(colOrder === 'name,mtime,kind,size', `列头顺序：${colOrder}`);

    // 左栏：单一导航窗格（位置列表 + 可折叠文件夹树），没有 Panel 标题条
    const side = document.querySelector('[data-fm="left"]');
    assert(side && side.classList.contains('fm-side'), '左栏应是 fm-side 单窗格');
    assert(document.querySelector('[data-fm="location-list"]'), '左栏缺少位置列表');
    assert(document.querySelector('[data-fm="tree-toggle"]'), '左栏缺少“文件夹”折叠开关');
    assert(document.querySelector('[data-fm="tree"]'), '左栏缺少文件夹树');
    assert(!document.querySelector('.fm-loc-panel') && !document.querySelector('.fm-left-panel'), '不应再有旧面板容器');

    // 右栏详细信息与底部操作记录默认隐藏；按需切换
    app._setDetailOpen(false);
    app._setLogOpen(false);
    assert(app._detailEl && app._detailEl.hidden === true, '详细信息窗格默认应隐藏');
    assert(app._logDrawer && app._logDrawer.hidden === true, '操作记录抽屉默认应隐藏');
    assert(document.querySelector('[data-fm="log-toggle"]'), '状态栏缺少操作记录入口');
    assert(app.progress.el.parentNode === app._statusExtra, '进度条应位于状态栏右侧附加区');
    assert(!app.props.el.querySelector('input'), '只读属性区不应有输入框');

    // 文件夹树折叠开关
    app._setTreeSectionOpen(false);
    assert(app._treeWrap.hidden === true, '树折叠后应隐藏');
    app._setTreeSectionOpen(true);
    assert(app._treeWrap.hidden === false, '树展开后应显示');
  });

  await check('UI · 详细信息窗格 F9 切换 + 只读属性（无名称输入框）', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const rows = rowsOf(app);
    const first = rows[0];
    assert(first, '需要至少一行');
    clickRow(first);
    await settle(app);
    const id = app._selection.ids[0];
    const node = app._model.node(id);

    app._setDetailOpen(false);
    key(app, 'F9');
    assert(app._detailOpen === true && app._detailEl.hidden === false, 'F9 应打开详细信息窗格');
    assert(app.detailToggle.getAttribute('aria-pressed') === 'true', '详细信息开关未同步按下态');
    const nameDd = app.props.el.querySelector('[data-fm-prop="name"]');
    assert(nameDd && nameDd.textContent === node.name, `属性名称应只读显示 ${node.name}，实际 ${nameDd && nameDd.textContent}`);
    assert(!app.props.el.querySelector('input'), '属性区不应有可编辑输入框');
    // 点击窗格内关闭按钮
    const closeBtn = document.querySelector('[data-fm="detail-close"]');
    assert(closeBtn, '缺少关闭详细信息按钮');
    closeBtn.click();
    assert(app._detailOpen === false && app._detailEl.hidden === true, '关闭按钮应收起详细信息窗格');
    key(app, 'F9');
    key(app, 'F9');
    assert(app._detailOpen === false && app._detailEl.hidden === true, 'F9 再按应关闭');
    app._selection.clear();
    await settle(app);
  });

  await check('UI · 状态栏操作记录入口展开/收起抽屉', () => {
    assert(app._logOpen === false && app._logDrawer.hidden === true, '操作记录默认应隐藏');
    const btn = document.querySelector('[data-fm="log-toggle"]');
    btn.click();
    assert(app._logOpen === true && app._logDrawer.hidden === false, '点击入口应展开操作记录');
    assert(btn.getAttribute('aria-expanded') === 'true', '入口 aria-expanded 未同步');
    assert(document.querySelector('[data-fm="log-undo"]'), '抽屉缺少撤销按钮');
    btn.click();
    assert(app._logOpen === false && app._logDrawer.hidden === true, '再次点击应收起操作记录');
  });

  await check('UI · 点左树顶层文件夹 → 面包屑/列表/状态同步', async () => {
    app.navigate('f-workspace');
    await settle(app);
    clickTree(app, 'f-assets');
    await settle(app);

    assert(app._currentId === 'f-assets', `当前文件夹是 ${app._currentId}`);
    assert(lastCrumb(app) === '素材库', `面包屑末项是 ${lastCrumb(app)}`);
    const expected = app._model.children('f-assets').length;
    assert(rowsOf(app).length === expected, `列表 ${rowsOf(app).length} / 期望 ${expected}`);
    assert(statusText(app).includes(`${expected} 个项目`), '状态栏项数不同步');
  });

  await check('UI · Segmented 切网格：单元数 = 列表条数，ui 持久化为 grid', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const count = rowsOf(app).length;
    assert(count > 0, '当前文件夹不应为空');

    clickSegmented(app, 'grid');
    await settle(app);
    assert(app._view === 'grid', '视图未切到网格');
    assert(app.listView.el.hidden === true, '列表应隐藏');
    assert(app.gridView.el.hidden === false, '网格应显示');
    assert(cellsOf(app).length === count, `网格 ${cellsOf(app).length} / 期望 ${count}`);

    app.studio.store.flushAll();
    const saved = JSON.parse(localStorage.getItem('wb-fm:ui') || '{}');
    assert(saved.v === 1 && saved.value && saved.value.view === 'grid', 'ui.view 未持久化为 grid');

    clickSegmented(app, 'list');
    await settle(app);
    assert(app._view === 'list', '视图未切回列表');
    assert(rowsOf(app).length === count, '切回列表条数应一致');
  });

  await check('UI · Ctrl 多选 2 项 → 状态栏/右栏显示 2', async () => {
    const rows = rowsOf(app);
    assert(rows.length >= 2, '至少需要两行');
    clickRow(rows[0], { ctrl: true });
    clickRow(rows[1], { ctrl: true });
    await settle(app);

    const ids = app._selection.ids;
    assert(ids.length === 2, `选中 ${ids.length} 项`);
    assert(statusText(app).includes('已选择 2 个项目'), '状态栏未显示已选择 2 个项目');
    assert(app._multiEl.hidden === false, '右栏多选块应显示');
    assert(app._multiEl.textContent.includes('已选择 2'), `右栏文字：${app._multiEl.textContent}`);
    assert(app.props.el.hidden === true, '多选时应隐藏属性表');

    app._selection.clear();
    await settle(app);
  });

  await check('UI · 新建文件夹：列表内直接创建并进入行内编辑（非法名停留，合法名提交）', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const before = rowsOf(app).length;

    const pending = app.openNewFolder();
    assert(pending && typeof pending.then === 'function', '新建文件夹应走行内流程');
    await pending;
    await settle(app);
    assert(openModal() === null, '新建文件夹不应再弹模态框');
    assert(rowsOf(app).length === before + 1, '应出现新行');
    assert(app._listItems.some((it) => it.label === '新建文件夹'),
      `应以默认名“新建文件夹”创建；现有项=${app._listItems.map((it) => it.label).join('|')}`);
    const ed = inlineInput(app);
    assert(ed && ed.input, '新行应进入行内编辑');
    assert(ed.input.value === '新建文件夹', `行内输入框初值：${ed.input.value}`);

    typeInline(ed.input, 'bad/name');
    keyOn(ed.input, 'Enter');
    await settle(app);
    assert(app._inlineEdit && app._inlineEdit.id === ed.id, '非法名应留在行内编辑');
    assert(app._model.node(ed.id).name === '新建文件夹', '非法名不应改模型');

    const ed2 = inlineInput(app);
    assert(ed2 && ed2.input, '非法名后输入框应仍在');
    typeInline(ed2.input, '自检文件夹');
    keyOn(ed2.input, 'Enter');
    await settle(app);
    assert(!inlineInput(app), '提交后应退出行内编辑');
    const created = byName(app._model, '自检文件夹');
    assert(created, '模型缺少新建并改名的文件夹');
    assert(rowName(rowById(app, created.id)) === '自检文件夹', '行标签没更新为“自检文件夹”');
  });

  await check('UI · 新建文件夹 Esc 保留默认名', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const before = rowsOf(app).length;
    await app.openNewFolder();
    await settle(app);
    const ed = inlineInput(app);
    assert(ed && ed.input, '应有行内输入框');
    assert(ed.input.value === '新建文件夹', `默认名应为 新建文件夹，实际 ${ed.input.value}`);
    const nextName = app._uniqueName('新建文件夹', app._siblingsOf('f-workspace'));
    assert(nextName === '新建文件夹 (2)', `重名默认名应为 新建文件夹 (2)，实际 ${nextName}`);
    typeInline(ed.input, '不会提交');
    keyOn(ed.input, 'Escape');
    await settle(app);
    assert(!inlineInput(app), 'Esc 应退出行内编辑');
    assert(rowsOf(app).length === before + 1, 'Esc 应保留已创建的文件夹');
    assert(rowsOf(app).some((r) => rowName(r) === '新建文件夹'), 'Esc 后应保留默认名');
  });

  await check('UI · F2 行内重命名：预填原值，Enter 提交后行标签与模型更新', async () => {
    const node = byName(app._model, '自检文件夹');
    assert(node, '上一步的新文件夹不在模型里');
    const row = rowById(app, node.id);
    assert(row, '列表里没有新文件夹');
    clickRow(row);
    await settle(app);

    key(app, 'F2');
    await settle(app);
    assert(openModal() === null, 'F2 不应再弹重命名对话框');
    const ed = inlineInput(app);
    assert(ed && ed.input, 'F2 应在行内出现输入框');
    assert(ed.id === node.id, '输入框应在被重命名的行里');
    assert(ed.input.value === '自检文件夹', `预填值：${ed.input.value}`);

    typeInline(ed.input, '自检改名');
    keyOn(ed.input, 'Enter');
    await settle(app);
    assert(!inlineInput(app), '提交后应退出行内编辑');
    assert(rowById(app, node.id) && rowName(rowById(app, node.id)) === '自检改名', '行标签没更新');
    assert(app._model.node(node.id).name === '自检改名', '模型名称没更新');
  });

  await check('UI · F2 后 Esc 取消重命名，名称不变', async () => {
    const node = byName(app._model, '自检改名');
    assert(node, '缺少上一项');
    clickRow(rowById(app, node.id));
    await settle(app);
    key(app, 'F2');
    await settle(app);
    const ed = inlineInput(app);
    assert(ed && ed.input, '应有行内输入框');
    typeInline(ed.input, '被取消的名字');
    keyOn(ed.input, 'Escape');
    await settle(app);
    assert(!inlineInput(app), 'Esc 应退出行内编辑');
    assert(app._model.node(node.id).name === '自检改名', 'Esc 后模型名不应变');
    assert(rowName(rowById(app, node.id)) === '自检改名', 'Esc 后行标签不应变');
  });

  await check('UI · 网格视图：F2 行内重命名与新建文件夹行内编辑', async () => {
    clickSegmented(app, 'grid');
    await settle(app);
    assert(app._view === 'grid', '应切到网格视图');
    assert(cellsOf(app).length > 0, '网格里应有单元格');

    const node = byName(app._model, '自检改名');
    assert(node, '缺少重命名测试用文件夹');
    app._selection.select([node.id]);
    await settle(app);
    key(app, 'F2');
    await settle(app);
    assert(openModal() === null, '网格 F2 不应弹模态框');
    const ed = inlineInput(app);
    assert(ed && ed.input, '网格 F2 应在格内出现输入框');
    assert(ed.id === node.id, '网格输入框应在被重命名的格子里');
    assert(ed.input.value === '自检改名', `网格预填值：${ed.input.value}`);
    typeInline(ed.input, '网格改名');
    keyOn(ed.input, 'Enter');
    await settle(app);
    assert(!inlineInput(app), '网格提交后应退出行内编辑');
    assert(app._model.node(node.id).name === '网格改名', '网格重命名未更新模型');
    assert(cellLabel(cellById(app, node.id)) === '网格改名', '网格标签没更新');

    key(app, 'z', { ctrl: true });
    await settle(app);
    assert(app._model.node(node.id).name === '自检改名', '撤销后模型名应恢复');
    assert(cellLabel(cellById(app, node.id)) === '自检改名', '撤销后网格标签应恢复');

    const base = app._uniqueName('新建文件夹', app._siblingsOf('f-workspace'));
    const pending = app.openNewFolder();
    assert(pending && typeof pending.then === 'function', '网格新建文件夹应走行内流程');
    await pending;
    await settle(app);
    assert(openModal() === null, '网格新建文件夹不应弹模态框');
    const ed2 = inlineInput(app);
    assert(ed2 && ed2.input, '网格新建应进入行内编辑');
    assert(ed2.input.value === base, `网格新建默认名：${ed2.input.value} != ${base}`);
    typeInline(ed2.input, '网格新文件夹');
    keyOn(ed2.input, 'Enter');
    await settle(app);
    assert(!inlineInput(app), '网格新建提交后应退出行内编辑');
    const created = byName(app._model, '网格新文件夹');
    assert(created, '网格新建提交后模型缺少节点');
    assert(cellLabel(cellById(app, created.id)) === '网格新文件夹', '网格新文件夹标签没更新');

    clickSegmented(app, 'list');
    await settle(app);
    assert(app._view === 'list', '应切回列表视图');
  });

  await check('UI · Delete → 确认 → 行消失 → Ctrl+Z 恢复', async () => {
    const node = byName(app._model, '自检改名');
    assert(node, '重命名后的节点不在模型里');
    const row = rowById(app, node.id);
    assert(row, '列表里没有该节点');
    clickRow(row);
    await settle(app);

    key(app, 'Delete');
    const modal = openModal();
    assert(modal, 'Delete 没有打开确认弹窗');
    assert(modalError(modal).hidden, '确认弹窗不该有错误');

    clickModal(modal, 'confirm');
    await settle(app);
    assert(openModal() !== modal, '确认后弹窗应关闭');
    assert(!app._model.node(node.id), '模型里节点还在');
    assert(!rowById(app, node.id), '列表里行还在');

    key(app, 'z', { ctrl: true });
    await settle(app);
    assert(app._model.node(node.id), '撤销后节点没回来');
    assert(rowById(app, node.id), '撤销后行没回来');
  });

  await check('UI · SearchBox 输入收敛结果，清空恢复', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const full = rowsOf(app).length;

    dispatchSearch(app, '说明');
    await settle(app);
    const hits = rowsOf(app);
    assert(hits.length > 0 && hits.length < full, `搜索结果 ${hits.length} / 全量 ${full}`);
    assert(hits.every((r) => rowName(r).includes('说明')), '有结果不含关键词');
    assert(app.emptySearch.el.hidden === true, '有结果时空状态不该出现');
    assert(app._searchBar.hidden === false, '搜索时应显示搜索范围条');
    assert(app._searchText.textContent.includes('中搜索 “说明”') && app._searchText.textContent.includes('个结果'),
      `搜索范围条文字：${app._searchText.textContent}`);

    dispatchSearch(app, '');
    await settle(app);
    assert(rowsOf(app).length === full, '清空搜索后没恢复');
    assert(app._searchBar.hidden === true, '清空搜索后范围条应隐藏');
  });

  await check('UI · 搜索无结果 → 另一份 EmptyState', async () => {
    dispatchSearch(app, '肯定搜不到的关键词');
    await settle(app);
    assert(rowsOf(app).length === 0 && cellsOf(app).length === 0, '无结果时不该有行');
    assert(app.emptySearch.el.hidden === false, '无结果 EmptyState 应可见');
    assert(app.emptyFolder.el.hidden === true, '不该显示空文件夹状态');

    app.search.clear();
    await settle(app);
    assert(app.emptySearch.el.hidden === true, '清空后搜索空状态应隐藏');
  });

  await check('UI · 列头按大小排序并持久化，刷新后保持', async () => {
    app.navigate('f-downloads');
    await settle(app);
    app._colBtns.get('size').click();
    await settle(app);

    assert(app._sortKey === 'size' && app._sortDir === 'desc', '排序状态不对');
    const items = app._listItems;
    assert(items[0].kind === 'folder', '文件夹应排最前');
    const sizes = items.filter((n) => n.kind === 'file').map((n) => n.size);
    for (let i = 1; i < sizes.length; i += 1) {
      assert(sizes[i - 1] >= sizes[i], '文件大小没有降序');
    }

    app.studio.store.flushAll();
    const saved = JSON.parse(localStorage.getItem('wb-fm:ui') || '{}');
    assert(saved.value && saved.value.sortKey === 'size' && saved.value.sortDir === 'desc', 'ui 排序没写入');

    app._refreshNow();
    await settle(app);
    assert(app._sortKey === 'size' && app._sortDir === 'desc', '刷新后排序丢了');
  });

  await check('UI · 剪贴板复制到另一文件夹 → +1，撤销恢复', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const row = rowById(app, 'file-readme');
    assert(row, '源文件行不在列表里');
    clickRow(row);
    await settle(app);

    key(app, 'c', { ctrl: true });
    assert(app._clipboard.mode === 'copy' && app._clipboard.ids.includes('file-readme'), '复制没进剪贴板');

    app.navigate('f-assets');
    await settle(app);
    const before = app._model.children('f-assets').length;
    key(app, 'v', { ctrl: true });
    await settle(app);

    const after = app._model.children('f-assets').filter((n) => n.name === '说明.txt');
    assert(app._model.children('f-assets').length === before + 1, '目标条数没 +1');
    assert(after.length === 1, '目标里没有复制品');
    assert(app._logs.length > 0 && app._logs[0].label.includes('粘贴'), '没有产生粘贴日志');
    assert(!app._logs[0].desc.includes('进行中'), '日志没有收尾');

    key(app, 'z', { ctrl: true });
    await settle(app);
    assert(app._model.children('f-assets').length === before, '撤销后条数没恢复');
  });

  await check('UI · 空文件夹 → EmptyState 可见', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const r = await app._model.createFolder('f-workspace', '空检文件夹');
    assert(r.ok, '创建空文件夹失败');
    const node = byName(app._model, '空检文件夹');
    assert(node, '找不到空文件夹');
    app.navigate(node.id);
    await settle(app);

    assert(rowsOf(app).length === 0, '空文件夹不该有行');
    assert(app.emptyFolder.el.hidden === false, '空文件夹 EmptyState 应可见');
    assert(app.emptySearch.el.hidden === true, '不该显示搜索空状态');
    app.navigate('f-workspace');
    await settle(app);
  });

  await check('UI · 拖列表条目到左树文件夹 → 模型更新（真实 DragEvent）', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const row = rowById(app, 'file-plan');
    assert(row, '拖拽源不在列表里');
    const treeRoot = shadowOf(app.tree.el);
    const target = treeRoot ? treeRoot.querySelector('.tv-row[data-id="f-downloads"]') : null;
    assert(target, '树里没有目标文件夹');

    const dt = new DataTransfer();
    dt.setData('text/plain', JSON.stringify(['file-plan']));
    dt.setData('application/x-wb-list', JSON.stringify(['file-plan']));
    target.dispatchEvent(new DragEvent('dragover', {
      bubbles: true, composed: true, cancelable: true, dataTransfer: dt,
    }));
    target.dispatchEvent(new DragEvent('drop', {
      bubbles: true, composed: true, cancelable: true, dataTransfer: dt,
    }));
    await settle(app);

    const parent = app._model.parentOf('file-plan');
    assert(parent && parent.id === 'f-downloads', `移到 ${parent && parent.id}`);

    key(app, 'z', { ctrl: true });
    await settle(app);
    assert(app._model.parentOf('file-plan').id === 'f-workspace', '撤销拖放没恢复');
  });

  await check('UI · 拖放到列表里的文件夹行 → 移动成功（高亮目标行）', async () => {
    app.navigate('f-workspace');
    await settle(app);
    const folderItem = app._listItems.find((it) => it.kind === 'folder');
    assert(folderItem, '当前目录需要至少一个文件夹作为拖放目标');
    const target = rowById(app, folderItem.id);
    const src = rowById(app, 'file-plan');
    assert(target && src, '缺少源行或目标行');

    const dt = new DataTransfer();
    dt.setData('text/plain', JSON.stringify(['file-plan']));
    dt.setData('application/x-wb-list', JSON.stringify(['file-plan']));
    const overEv = new DragEvent('dragover', {
      bubbles: true, composed: true, cancelable: true, dataTransfer: dt,
    });
    target.dispatchEvent(overEv);
    assert(target.classList.contains('fm-drop-target'), '文件夹行在拖入时应高亮');
    target.dispatchEvent(new DragEvent('drop', {
      bubbles: true, composed: true, cancelable: true, dataTransfer: dt,
    }));
    await settle(app);
    assert(!target.classList.contains('fm-drop-target'), '放下后应清除高亮');

    const parent = app._model.parentOf('file-plan');
    assert(parent && parent.id === folderItem.id, `拖到文件夹行后父级应为 ${folderItem.id}，实际 ${parent && parent.id}`);

    key(app, 'z', { ctrl: true });
    await settle(app);
    assert(app._model.parentOf('file-plan').id === 'f-workspace', '撤销后应回工作区');
  });

  await check('UI · 键盘：Alt+↑ 上级、Ctrl+L 路径输入、首字母定位', async () => {
    app.navigate('f-docs');
    await settle(app);
    assert(app._currentId === 'f-docs', '前置应在文档');
    key(app, 'ArrowUp', { alt: true });
    await settle(app);
    assert(app._currentId === 'f-workspace', `Alt+↑ 应回工作区，实际 ${app._currentId}`);

    key(app, 'l', { ctrl: true });
    assert(app._pathEditing === true, 'Ctrl+L 应进入路径输入');
    assert(app.crumb.el.hidden === true && app.pathInput.el.hidden === false, '路径输入时应隐藏面包屑');
    assert(app.pathInput.value === '工作区', `路径输入初值：${app.pathInput.value}`);
    await app._commitPathEdit('工作区/文档');
    await settle(app);
    assert(app._pathEditing === false, '提交路径后应退出路径输入');
    assert(app._currentId === 'f-docs', `路径跳转应到 f-docs，实际 ${app._currentId}`);
    assert(lastCrumb(app) === '文档', '面包屑应恢复显示当前目录');

    app.navigate('f-workspace');
    await settle(app);
    app._selection.clear();
    const items = app._listItems;
    const first = items[0];
    const ch = first.label[0].toLowerCase();
    key(app, ch);
    assert(app._selection.ids.includes(first.id), `首字母“${ch}”应定位到 ${first.label}`);
    if (app._typeTimer) { clearTimeout(app._typeTimer); app._typeTimer = 0; app._typeBuf = ''; }
    app._selection.clear();
  });

  await check('UI · 树展开态持久化（tree 键）', async () => {
    app.studio.store.flushAll();
    const saved = JSON.parse(localStorage.getItem('wb-fm:tree') || '{}');
    assert(saved.v === 1 && Array.isArray(saved.value), 'tree 展开态没有持久化');
    for (const id of DEFAULT_EXPANDED) {
      assert(saved.value.includes(id), `展开态缺少 ${id}`);
    }
  });

  await check('UI · 右键菜单：列表项/网格项/空白区/左栏树与空白都能打开且位置可见', async () => {
    const fire = (el, x, y) => {
      const ev = new MouseEvent('contextmenu', {
        bubbles: true, composed: true, cancelable: true, clientX: x, clientY: y,
      });
      el.dispatchEvent(ev);
      return ev;
    };
    const close = () => { if (app.ctxMenu && app.ctxMenu.isOpen) app.ctxMenu._close('selftest'); };

    app.navigate('f-workspace');
    await settle(app);
    close();

    // 1) 列表行内的自定义节点（名字文本）右键
    const row = rowsOf(app)[0];
    assert(row, '需要至少一行');
    const nameEl = row.querySelector('.fm-name-text') || row;
    const evRow = fire(nameEl, 300, 200);
    assert(evRow.defaultPrevented, '列表项右键应被控件消费');
    assert(app.ctxMenu.isOpen, '列表项右键菜单未打开');
    assert(app._ctx.kind === 'list' && app._ctx.id != null, `列表项右键上下文不对：${JSON.stringify(app._ctx)}`);
    assert(app.ctxMenu._items.length >= 4, '列表项菜单项过少');
    const rowRect = await menuRect(app);
    assertMenuInViewport(rowRect, '列表项');
    assert(rowRect.left >= 200 && rowRect.top >= 100, `列表项菜单未跟随右键位置：left=${rowRect.left} top=${rowRect.top}`);
    close();

    // 2) 列表视图空白区右键
    const evBlank = fire(app._viewport, 400, 500);
    assert(evBlank.defaultPrevented && app.ctxMenu.isOpen, '列表空白区右键菜单未打开');
    assert(app._ctx.kind === 'list' && app._ctx.id == null, '列表空白区右键上下文不对');
    assert(app.ctxMenu._items.some((b) => b.textContent.includes('新建文件夹')), '空白区菜单缺少新建文件夹');
    assertMenuInViewport(await menuRect(app), '列表空白');
    close();

    // 3) 左栏树节点右键
    const treeRoot = shadowOf(app.tree.el);
    const treeRow = treeRoot ? treeRoot.querySelector('.tv-row[data-id="f-docs"]') : null;
    assert(treeRow, '左树缺少 f-docs 行');
    const evTree = fire(treeRow, 80, 160);
    assert(evTree.defaultPrevented && app.ctxMenu.isOpen, '树节点右键菜单未打开');
    assert(app._ctx.kind === 'tree' && app._ctx.id === 'f-docs', `树节点右键上下文不对：${JSON.stringify(app._ctx)}`);
    assertMenuInViewport(await menuRect(app), '树节点');
    close();

    // 4) 左栏空白处右键
    const evSide = fire(app._leftWrap, 60, 520);
    assert(evSide.defaultPrevented && app.ctxMenu.isOpen, '左栏空白右键菜单未打开');
    assert(app._ctx.kind === 'tree' && app._ctx.id == null, '左栏空白右键上下文不对');
    assert(app.ctxMenu._items.some((b) => b.textContent.includes('展开全部')), '左栏空白菜单项不对');
    assertMenuInViewport(await menuRect(app), '左栏空白');
    close();

    // 5) 网格单元格（自定义内容内节点）与网格空白区
    clickSegmented(app, 'grid');
    await settle(app);
    const cell = cellsOf(app)[0];
    assert(cell, '网格需要至少一个单元格');
    const gcell = cell.querySelector('.fm-gcell') || cell;
    const evGrid = fire(gcell, 300, 220);
    assert(evGrid.defaultPrevented && app.ctxMenu.isOpen, '网格项右键菜单未打开');
    assert(app._ctx.kind === 'grid' && app._ctx.id != null, `网格项右键上下文不对：${JSON.stringify(app._ctx)}`);
    assertMenuInViewport(await menuRect(app), '网格项');
    close();

    fire(app._viewport, 420, 520);
    assert(app.ctxMenu.isOpen && app._ctx.kind === 'grid' && app._ctx.id == null,
      '网格空白区右键菜单未打开或上下文不对');
    assertMenuInViewport(await menuRect(app), '网格空白');
    close();

    clickSegmented(app, 'list');
    await settle(app);
  });

  await check('UI · 收尾：重置回种子，选择/日志/视图归位', async () => {
    app._setDetailOpen(false);
    app._setLogOpen(false);
    await app.resetDemo();
    await settle(app);

    assert(app._model.children('root').length === 4, '顶层文件夹没有回到 4 个');
    assert(app._currentId === 'f-workspace', '当前文件夹没回到工作区');
    assert(app._view === 'list', '视图没回到列表');
    assert(app._selection.ids.length === 0, '选择没清空');
    assert(app._logs.length === 0, '日志没清空');
    assert(app._clipboard.mode == null, '剪贴板没清空');
    assert(app._inlineEdit === null, '行内编辑没清空');
    assert(app._detailEl.hidden === true && app._logDrawer.hidden === true, '辅助面板应保持隐藏');
    assert(rowsOf(app).length === app._model.children('f-workspace').length, '列表没回到种子');
  });
}

/* ── 入口 ───────────────────────────────────────────────────── */

export async function runSelfTest(app) {
  entries.length = 0;
  setChecks();

  await modelChecks();
  if (app) await uiChecks(app);

  const failed = entries.filter((e) => !e.ok).length;
  setChecks();
  return {
    total: entries.length,
    failed,
    entries: entries.slice(),
  };
}