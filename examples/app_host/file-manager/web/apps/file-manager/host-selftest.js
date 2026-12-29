/*!
 * host-selftest.js · app_host 本地文件系统异步直读自检
 * ------------------------------------------------------------------
 * 验证：
 * - HostFileModel 每次导航/刷新/展开/写后都直接向宿主异步读取 OS；
 * - 不维护整树缓存、不后台预扫；折叠分支后数据丢弃，再展开重新读盘；
 * - 页面 UI（列表行、标题、窗口按钮）与宿主窗口状态；
 * - 写操作后当前视图与受影响树分支自动重读；
 * - 沙箱拒绝越界路径与危险操作。
 * 结果通过 hostFs.report 写回宿主指定的 JSON 文件。
 */

function assert(cond, message) {
  if (!cond) throw new Error(message || '断言失败');
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function settleFor(app) {
  await app.whenIdle();
  await Promise.resolve();
  await Promise.resolve();
  await Promise.resolve();
  await Promise.resolve();
}

function key(app, k, { ctrl = false, alt = false } = {}) {
  document.dispatchEvent(new KeyboardEvent('keydown', {
    key: k, bubbles: true, composed: true, ctrlKey: ctrl, altKey: alt,
  }));
}

function shadowOf(host) {
  return host && host.shadowRoot ? host.shadowRoot : null;
}

function rowsOf(app) {
  const root = shadowOf(app.listView.el);
  return root ? [...root.querySelectorAll('.lv-row')] : [];
}

function rowNames(app) {
  return rowsOf(app).map((row) => {
    const t = row.querySelector('.fm-name-text');
    return t ? t.textContent : '';
  });
}

function hasName(list, name) {
  return (list || []).some((n) => n && n.name === name);
}

export async function runHostSelfTest(app, host) {
  const checks = [];
  const run = async (name, fn) => {
    const started = Date.now();
    let ok = true;
    let detail = '';
    try {
      await fn();
    } catch (err) {
      ok = false;
      detail = (err && err.stack) || (err && err.message) || String(err);
    }
    const durationMs = Date.now() - started;
    checks.push({ name, ok, detail, durationMs });
    if (host && typeof host.diag === 'function') {
      try { Promise.resolve(host.diag(`[hostselftest] ${ok ? 'PASS' : 'FAIL'} ${name} ${durationMs}ms`)).then(() => {}, () => {}); } catch (err) {}
    }
    window.__WB_FM_HOST_CHECKS = checks.slice();
    return ok;
  };

  const model = app._model;
  let rootName = '';
  const overview = {};

  /* 自检依赖列表视图（行 DOM 来自 ListView）；不要让持久化的网格视图影响结果。 */
  if (app._view !== 'list') {
    app._view = 'list';
    if (app.seg) app.seg.value = 'list';
    app.refresh();
  }

  await run('host mode & root view (no tree cache)', async () => {
    assert(app.hostMode === true, 'app.hostMode 应为 true');
    assert(app._isHost(), '应走 host 直读路径');
    assert(app._homeId === 'root', `_homeId 应为 root，实际 ${app._homeId}`);
    assert(app._currentId === 'root', `初始 _currentId 应为 root，实际 ${app._currentId}`);
    assert(model && model.rootId === 'root', '模型 rootId 应为 root');
    assert(model.currentId === 'root', `模型 currentId 应为 root，实际 ${model.currentId}`);
    assert(typeof model._byId === 'undefined', '不应再有整树 _byId 映射缓存');
    assert(typeof model.startBackgroundScan === 'undefined', '不应再有后台预扫');
    const entries = model.currentEntries();
    for (const want of ['docs', 'media', 'notes.txt', 'zeta.txt']) {
      assert(hasName(entries, want), `根目录快照缺少 ${want}`);
    }
    rootName = model.rootName || '';
    overview.rootName = rootName;
    overview.rootCount = entries.length;
  });

  await run('boot UI is built before root listing; pending model exposes loading', async () => {
    const boot = window.__WB_FM_BOOT || {};
    assert(boot.uiBuiltAt > 0, '缺少 boot UI 计时');
    assert(boot.initStartAt >= boot.uiBuiltAt, `根目录读取应晚于 UI 构建：ui=${boot.uiBuiltAt} init=${boot.initStartAt}`);
    assert(boot.initDoneAt >= boot.initStartAt, '缺少根目录读取完成计时');
    const mod = await import('./host-model.js');
    const pending = new mod.HostFileModel(host, { loading: true });
    assert(pending.loading === true, 'pending HostFileModel 应处于 loading 态');
    assert(pending.currentEntries().length === 0, 'pending HostFileModel 不应预先有目录项');
    const res = await pending.init();
    assert(res && res.ok, `pending HostFileModel.init() 失败：${res && res.message}`);
    assert(pending.loading === false, 'init 完成后 loading 应为 false');
    assert(pending.currentEntries().length > 0, 'init 完成后应填好根目录快照');
    pending.dispose();
    overview.boot = boot;
  });

  await run('root UI & window controls', async () => {
    const names = rowNames(app);
    for (const want of ['docs', 'media', 'notes.txt', 'zeta.txt']) {
      assert(names.includes(want), `根目录 UI 缺少 ${want}，实际：${names.join(', ')}`
        + ` [items=${app._listItems.length} view=${app._view} loading=${app._hostLoading || model.loading}`
        + ` err=${app._hostError || model.error} cur=${app._currentId} mcur=${model.currentId}`
        + ` listHidden=${app.listView.el.hidden} gridHidden=${app.gridView.el.hidden}]`);
    }
    assert(app._folderTitle === (rootName || '根目录'), `文件夹标题应为 ${rootName}，实际 ${app._folderTitle}`);
    const controls = document.querySelector('[data-fm="window-controls"]');
    assert(controls, '缺少窗口控制按钮组');
    assert(controls.querySelectorAll('.fm-win-btn').length === 3, '窗口控制按钮应为 3 个');
    assert(app._hostWindow, 'hostWindow 未注入');
    const st = await app._hostWindow.state();
    assert(st && st.ok === true, 'hostWindow.state() 应返回 ok');
    assert(typeof st.maximized === 'boolean', 'hostWindow.state() 缺少 maximized');
    overview.window = st;
    const crumbs = app.crumb.items || [];
    assert(crumbs.length === 1 && crumbs[0].id === 'root', '根目录面包屑应显示 root');

    // Windows 风格骨架断言（host 模式）
    const titlebar = document.querySelector('[data-fm="titlebar"]');
    const cmdbar = document.querySelector('[data-fm="command-bar"]');
    const addrbar = document.querySelector('[data-fm="address-bar"]');
    assert(titlebar, '缺少标题栏');
    assert(cmdbar, '缺少命令栏');
    assert(addrbar, '缺少地址栏');
    assert(titlebar.contains(controls), '窗口控制按钮应位于标题栏内');
    assert(!cmdbar.contains(controls), '窗口控制按钮不应再放在命令栏内');
    assert(titlebar.nextElementSibling === cmdbar, '标题栏应在命令栏之前');
    assert(cmdbar.nextElementSibling === addrbar, '命令栏应在地址栏之前');
    const tbr = titlebar.getBoundingClientRect();
    const winBtns = [...controls.querySelectorAll('.fm-win-btn')];
    assert(winBtns.every((b) => {
      const r = b.getBoundingClientRect();
      return Math.abs(r.height - tbr.height) <= 1 && r.width >= 44;
    }), '窗口按钮应满标题栏高度且宽度不小于 44px');
    assert(document.querySelector('[data-fm="location-list"]'), '左栏缺少位置列表');
    assert(document.querySelector('[data-fm="tree-toggle"]'), '左栏缺少文件夹树折叠开关');
    assert(document.querySelector('[data-fm="open-folder"]'), '位置栏缺少“打开文件夹…”入口');
    assert(!document.querySelector('[data-fm="recursive"]'), '不应再有“仅当前目录”复选框');
    assert(!document.querySelector('[data-fm="center-title"]'), '不应再有中栏大标题');
    assert(!document.querySelector('[data-fm="center-stats"]'), '不应再有中栏统计行');
    const cols = [...app._colsEl.querySelectorAll('.fm-col')].map((b) => b.dataset.fmCol).join(',');
    assert(cols === 'name,mtime,kind,size', `列头顺序：${cols}`);
    assert(app._detailEl && app._detailEl.hidden === true, '详细信息窗格默认应隐藏');
    assert(app._logDrawer && app._logDrawer.hidden === true, '操作记录抽屉默认应隐藏');
    assert(app._statusExtra && app.progress.el.parentNode === app._statusExtra, '进度条应在状态栏右侧');
    assert(document.querySelector('[data-fm="log-toggle"]'), '状态栏缺少操作记录入口');
    assert(!app.props.el.querySelector('input'), '只读属性区不应有输入框');
  });

  await run('inline rename via F2 keeps disk and UI in sync', async () => {
    await app.navigate('root');
    const probe = model.idOf('notes.txt');
    assert(probe, '缺少 notes.txt');
    app._selection.select([probe]);
    key(app, 'F2');
    assert(app._inlineEdit && app._inlineEdit.id === probe, 'F2 应进入行内重命名');
    assert(!app._hasModal(), '行内重命名不应弹模态框');
    const lvRoot = shadowOf(app.listView.el);
    const input = lvRoot ? lvRoot.querySelector('.fm-inline-input') : null;
    assert(input && input.value === 'notes.txt', '行内输入框应预填原文件名');
    input.value = 'notes-renamed.txt';
    input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, composed: true, cancelable: true }));
    await settleFor(app);
    assert(app._inlineEdit === null, '提交后应退出行内编辑');
    assert(rowNames(app).includes('notes-renamed.txt') && !rowNames(app).includes('notes.txt'), 'UI 应更新为 notes-renamed.txt');
    const renamed = await host.list('');
    assert(renamed.ok && hasName(renamed.entries, 'notes-renamed.txt') && !hasName(renamed.entries, 'notes.txt'), '磁盘应更新为 notes-renamed.txt');
    const back = await model.rename(model.idOf('notes-renamed.txt'), 'notes.txt');
    assert(back && back.ok, `恢复原文件名失败：${back && back.message}`);
    await settleFor(app);
    assert(rowNames(app).includes('notes.txt'), '恢复后 UI 应显示 notes.txt');
  });

  await run('grid view inline rename & new folder', async () => {
    await app.navigate('root');
    app._setView('grid');
    await settleFor(app);
    assert(app._view === 'grid', '应切到网格视图');
    const probe = model.idOf('notes.txt');
    assert(probe, '缺少 notes.txt');
    app._selection.select([probe]);
    await settleFor(app);
    key(app, 'F2');
    await settleFor(app);
    assert(app._inlineEdit && app._inlineEdit.id === probe, '网格 F2 应进入行内重命名');
    assert(!app._hasModal(), '网格行内重命名不应弹模态框');
    const gRoot = shadowOf(app.gridView.el);
    const input = gRoot ? gRoot.querySelector('.fm-inline-input') : null;
    assert(input && input.value === 'notes.txt', '网格内应有行内输入框并预填原文件名');
    input.value = 'notes-grid.txt';
    input.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, composed: true, cancelable: true }));
    await settleFor(app);
    assert(app._inlineEdit === null, '网格提交后应退出行内编辑');
    const cellLabel = (id) => {
      const cell = [...(gRoot ? gRoot.querySelectorAll('.ag-cell') : [])]
        .find((c) => String(c.dataset.id) === String(id));
      const text = cell ? cell.querySelector('.fm-glabel') : null;
      return text ? text.textContent : '';
    };
    const renamedId = model.idOf('notes-grid.txt');
    assert(renamedId && cellLabel(renamedId) === 'notes-grid.txt', '网格标签应更新为 notes-grid.txt');
    const renamed = await host.list('');
    assert(renamed.ok && hasName(renamed.entries, 'notes-grid.txt') && !hasName(renamed.entries, 'notes.txt'),
      '磁盘应更新为 notes-grid.txt');
    const back = await model.rename(renamedId, 'notes.txt');
    assert(back && back.ok, `恢复原文件名失败：${back && back.message}`);
    await settleFor(app);

    await app.openNewFolder();
    await settleFor(app);
    assert(app._inlineEdit && app._inlineEdit.mode === 'new-folder', '网格新建文件夹应进入行内编辑');
    assert(!app._hasModal(), '网格新建文件夹不应弹模态框');
    const input2 = gRoot ? gRoot.querySelector('.fm-inline-input') : null;
    assert(input2 && input2.value === '新建文件夹', '网格默认名应为 新建文件夹');
    input2.value = 'grid-selftest-folder';
    input2.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, composed: true, cancelable: true }));
    await settleFor(app);
    const made = await host.list('');
    assert(made.ok && hasName(made.entries, 'grid-selftest-folder'), '磁盘应出现 grid-selftest-folder');
    await host.remove(['grid-selftest-folder']);
    await app._refreshNow();
    app._setView('list');
    await settleFor(app);
  });

  await run('detail pane (F9) & log drawer toggle', async () => {
    app._setDetailOpen(false);
    app._setLogOpen(false);
    key(app, 'F9');
    assert(app._detailOpen === true && app._detailEl.hidden === false, 'F9 应打开详细信息窗格');
    const first = await host.list('');
    assert(first.ok && first.entries.length, '根目录应有项目');
    const probe = model.idOf('notes.txt');
    assert(probe, '缺少 notes.txt');
    app._selection.select([probe]);
    const dd = app.props.el.querySelector('[data-fm-prop="name"]');
    assert(dd && dd.textContent === 'notes.txt', `属性名称应只读显示 notes.txt，实际 ${dd && dd.textContent}`);
    assert(!app.props.el.querySelector('input'), '属性区不应有可编辑输入框');
    app._setDetailOpen(false);
    assert(app._detailEl.hidden === true, '关闭后详细信息应隐藏');
    const logBtn = document.querySelector('[data-fm="log-toggle"]');
    assert(logBtn, '缺少操作记录入口');
    logBtn.click();
    assert(app._logOpen === true && app._logDrawer.hidden === false, '入口应展开操作记录抽屉');
    logBtn.click();
    assert(app._logOpen === false && app._logDrawer.hidden === true, '再次点击应收起');
    app._selection.clear();
  });

  await run('path entry (Ctrl+L) navigates inside root', async () => {
    await app.navigate('root');
    key(app, 'l', { ctrl: true });
    assert(app._pathEditing === true, 'Ctrl+L 应进入路径输入');
    await app._commitPathEdit('docs/build');
    await settleFor(app);
    assert(app._currentId === model.idOf('docs/build'), `应跳到 docs/build，实际 ${app._currentId}`);
    assert(rowNames(app).includes('deep'), 'docs/build UI 缺少 deep');
    await app._onTree({ action: 'collapse', id: model.idOf('docs/build') });
    await app.navigate('root');
  });

  await run('direct OS reads: re-list sees external change immediately', async () => {
    const added = await host.createFile('', 'direct-read-probe.txt');
    assert(added && added.ok, `宿主创建探针失败：${added && added.message}`);
    const r1 = await model.openDir('root');
    assert(r1 && r1.ok, 'openDir(root) 失败');
    assert(hasName(model.currentEntries(), 'direct-read-probe.txt'), '再次 openDir 应立即看到外部新增文件（无缓存）');
    const removed = await host.remove(['direct-read-probe.txt']);
    assert(removed && removed.ok, `宿主删除探针失败：${removed && removed.message}`);
    const r2 = await app.navigate('root');
    await r2;
    assert(!rowNames(app).includes('direct-read-probe.txt'), '导航回根目录后应立即看不到已删除文件');
    assert(!hasName(model.currentEntries(), 'direct-read-probe.txt'), '模型快照仍保留已删除文件');
  });

  let docsId = '';
  let mediaId = '';
  let buildId = '';
  let deepId = '';

  await run('navigate docs & nested build reads OS each time', async () => {
    docsId = model.idOf('docs');
    mediaId = model.idOf('media');
    buildId = model.idOf('docs/build');
    deepId = model.idOf('docs/build/deep');
    assert(docsId && mediaId && buildId && deepId, 'rel id 生成失败');

    const p = app.navigate(docsId);
    assert(model.loading || app._hostLoading, '导航开始时应先进入加载态');
    await p;
    assert(app._currentId === docsId, '导航到 docs 失败');
    assert(model.currentId === docsId, '模型 currentId 未切到 docs');
    const names = rowNames(app);
    assert(names.includes('build'), `docs UI 缺少 build：${names.join(', ')}`);
    assert(names.includes('readme.md'), `docs UI 缺少 readme.md：${names.join(', ')}`);
    assert(model.treeLoaded(docsId), 'docs 的树分支应已加载');
    assert(!model.treeLoaded(buildId), '未展开的 build 不应预先加载');
    assert(!model.treeLoaded(deepId), '未展开的 deep 不应预先加载');

    await app.navigate(buildId);
    assert(app._currentId === buildId, '导航到 docs/build 失败');
    const buildRows = rowNames(app);
    assert(buildRows.includes('deep'), `build UI 缺少 deep：${buildRows.join(', ')}`);
    assert(model.treeLoaded(buildId), 'build 的树分支应已加载');
    assert(!model.treeLoaded(deepId), 'deep 未展开时不应加载');
  });

  await run('tree expand reads directly; collapse drops branch', async () => {
    assert(!model.treeLoaded(deepId), 'deep 初始应未加载');
    await app._onTree({ action: 'expand', id: deepId });
    assert(model.treeLoaded(deepId), '展开 deep 后应直接从 OS 读到分支');
    assert(app._hostTreeExpanded.has(deepId), 'deep 应记录为已展开');
    assert(Array.isArray(model.treeFolders(deepId)) && model.treeFolders(deepId).length === 0, 'deep 没有子文件夹，树分支应为空');

    // 展开状态下再触发一次 expand：必须重新读 OS，而不是复用旧结果。
    const mk = await host.mkdir('docs/build/deep', 'external-sub');
    assert(mk && mk.ok, `宿主创建子目录失败：${mk && mk.message}`);
    await app._onTree({ action: 'expand', id: deepId });
    assert(hasName(model.treeFolders(deepId), 'external-sub'), '重复展开应重新读 OS 并看到外部新增子目录');
    const rm = await host.remove(['docs/build/deep/external-sub']);
    assert(rm && rm.ok, `宿主删除子目录失败：${rm && rm.message}`);

    await app._onTree({ action: 'collapse', id: deepId });
    assert(!model.treeLoaded(deepId), '折叠后应丢弃该分支视图数据');
    assert(!app._hostTreeExpanded.has(deepId), '折叠后应移出已展开集合');
    await app._onTree({ action: 'expand', id: deepId });
    assert(model.treeLoaded(deepId), '再次展开应重新读取');
    assert(!hasName(model.treeFolders(deepId), 'external-sub'), '重新展开应看到磁盘上已删除的子目录');

    await app.navigate(deepId);
    assert(rowNames(app).includes('deep.txt'), 'deep UI 缺少 deep.txt');
  });

  let createdId = '';
  let fileId = '';

  await run('mkdir & createFile reflect in UI after direct reload', async () => {
    await app.navigate('root');
    const r1 = await model.createFolder('root', 'created-by-selftest');
    assert(r1 && r1.ok, `createFolder 失败：${r1 && r1.message}`);
    createdId = model.idOf('created-by-selftest');
    assert(rowNames(app).includes('created-by-selftest'), '根目录 UI 未出现新建文件夹');
    assert(hasName(model.currentEntries(), 'created-by-selftest'), '当前快照缺少新建文件夹');

    await app.navigate(createdId);
    fileId = model.idOf('created-by-selftest/hello.txt');
    const r2 = await model.createFile(createdId, 'hello.txt');
    assert(r2 && r2.ok, `createFile 失败：${r2 && r2.message}`);
    assert(rowNames(app).includes('hello.txt'), 'created 目录 UI 未出现新建文件');
    const hostList = await host.list('created-by-selftest');
    assert(hostList.ok && hasName(hostList.entries, 'hello.txt'), '宿主目录缺少 hello.txt');
  });

  await run('rename updates UI and disk (id is rel path)', async () => {
    const oldId = fileId;
    const r = await model.rename(fileId, 'renamed.txt');
    assert(r && r.ok, `rename 失败：${r && r.message}`);
    fileId = model.idOf('created-by-selftest/renamed.txt');
    assert(!model.node(oldId), '旧路径 id 不应仍在当前视图');
    const cur = model.node(fileId);
    assert(cur && cur.name === 'renamed.txt', '新路径节点缺失或名称错误');
    const names = rowNames(app);
    assert(names.includes('renamed.txt') && !names.includes('hello.txt'), `UI 未更新重命名：${names.join(', ')}`);
    const hostList = await host.list('created-by-selftest');
    assert(hostList.ok && hasName(hostList.entries, 'renamed.txt') && !hasName(hostList.entries, 'hello.txt'), '宿主目录未更新 renamed.txt');
  });

  await run('copy to docs, move to media, move back to root', async () => {
    const rCopy = await model.copy(fileId, docsId);
    assert(rCopy && rCopy.ok, `copy 失败：${rCopy && rCopy.message}`);
    let hostDocs = await host.list('docs');
    assert(hostDocs.ok && hasName(hostDocs.entries, 'renamed.txt'), '宿主 docs 缺少复制结果');

    await app.navigate(docsId);
    assert(rowNames(app).includes('renamed.txt'), 'docs UI 缺少复制后的文件');
    const docsFileId = model.idOf('docs/renamed.txt');
    const rMove = await model.move(docsFileId, mediaId);
    assert(rMove && rMove.ok, `move 失败：${rMove && rMove.message}`);
    assert(!rowNames(app).includes('renamed.txt'), '移动后当前 docs 视图仍显示该文件');
    hostDocs = await host.list('docs');
    assert(!hasName(hostDocs.entries, 'renamed.txt'), '宿主 docs 仍有已移动文件');

    await app.navigate(mediaId);
    const mediaNames = rowNames(app);
    assert(mediaNames.includes('renamed.txt'), 'media UI 缺少移动后的文件');
    assert(mediaNames.includes('logo.bin'), 'media UI 缺少 logo.bin');

    const mediaFileId = model.idOf('media/renamed.txt');
    const rBack = await model.move(mediaFileId, 'root');
    assert(rBack && rBack.ok, `move 回根目录失败：${rBack && rBack.message}`);
    assert(!rowNames(app).includes('renamed.txt'), '移回根后当前 media 视图仍显示该文件');
    const hostRoot = await host.list('');
    assert(hostRoot.ok && hasName(hostRoot.entries, 'renamed.txt'), '宿主根目录缺少移回的文件');

    await app.navigate('root');
    assert(rowNames(app).includes('renamed.txt'), '根目录 UI 缺少移回的文件');
    const rootFileId = model.idOf('renamed.txt');
    const rAgain = await model.move(rootFileId, mediaId);
    assert(rAgain && rAgain.ok, `移回 media 失败：${rAgain && rAgain.message}`);
    assert(!rowNames(app).includes('renamed.txt'), '移走后根目录 UI 仍显示该文件');
    hostDocs = await host.list('media');
    assert(hostDocs.ok && hasName(hostDocs.entries, 'renamed.txt'), '宿主 media 缺少再次移动的文件');
  });

  let archiveId = '';
  let movedDeepId = '';

  await run('folder copy/rename/move keeps disk subtree and UI in sync', async () => {
    await app.navigate(mediaId);
    const rCopy = await model.copy(buildId, mediaId);
    assert(rCopy && rCopy.ok, `复制文件夹失败：${rCopy && rCopy.message}`);
    const copiedId = model.idOf('media/build');
    assert(rowNames(app).includes('build'), 'media UI 缺少复制后的 build 文件夹');

    await app.navigate(copiedId);
    assert(rowNames(app).includes('deep'), '复制后的 build UI 缺少 deep');
    await app.navigate(model.idOf('media/build/deep'));
    assert(rowNames(app).includes('deep.txt'), '复制后的深层 UI 缺少 deep.txt');
    const hostDeep = await host.list('media/build/deep');
    assert(hostDeep.ok && hasName(hostDeep.entries, 'deep.txt'), '宿主缺少复制后的嵌套文件');

    await app.navigate(mediaId);
    const rRename = await model.rename(copiedId, 'build-renamed');
    assert(rRename && rRename.ok, `重命名文件夹失败：${rRename && rRename.message}`);
    const renamedId = model.idOf('media/build-renamed');
    assert(rowNames(app).includes('build-renamed') && !rowNames(app).includes('build'), 'media UI 未刷新重命名后的文件夹');
    const oldPath = await host.list('media/build');
    assert(oldPath.ok === false && oldPath.code === 'NOT_FOUND', '重命名后旧目录仍存在');

    await app.navigate(renamedId);
    assert(rowNames(app).includes('deep'), '重命名后文件夹 UI 缺少 deep');
    await app.navigate(model.idOf('media/build-renamed/deep'));
    assert(rowNames(app).includes('deep.txt'), '重命名后深层 UI 缺少 deep.txt');

    await app.navigate('root');
    const rArchive = await model.createFolder('root', 'archive-selftest');
    assert(rArchive && rArchive.ok, `创建 archive 失败：${rArchive && rArchive.message}`);
    archiveId = model.idOf('archive-selftest');
    const rMove = await model.move(renamedId, archiveId);
    assert(rMove && rMove.ok, `移动文件夹失败：${rMove && rMove.message}`);
    const movedDeepPath = 'archive-selftest/build-renamed/deep';
    const movedDeep = await host.list(movedDeepPath);
    assert(movedDeep.ok && hasName(movedDeep.entries, 'deep.txt'), '宿主缺少移动后的嵌套文件');
    const gone = await host.list('media/build-renamed');
    assert(gone.ok === false && gone.code === 'NOT_FOUND', '移动后原目录仍存在');

    movedDeepId = model.idOf(movedDeepPath);
    await app.navigate(movedDeepId);
    assert(rowNames(app).includes('deep.txt'), '移动后的深层 UI 缺少 deep.txt');
  });

  await run('conflict & forbidden operations', async () => {
    await app.navigate('root');
    const dup = await model.createFile('root', 'notes.txt');
    assert(dup && !dup.ok && dup.code === 'CONFLICT', `同名创建应冲突，实际：${JSON.stringify(dup)}`);
    const rmRoot = await model.remove(['root']);
    assert(rmRoot && !rmRoot.ok && rmRoot.code === 'FORBIDDEN', '删除根目录应被拒绝');
    const badMove = await model.move(docsId, buildId);
    assert(badMove && !badMove.ok && badMove.code === 'FORBIDDEN', '把父目录移入子孙应被拒绝');
    const badCopy = await model.copy(docsId, deepId);
    assert(badCopy && !badCopy.ok && badCopy.code === 'FORBIDDEN', '把父目录复制进子孙应被拒绝');
    const noop = await model.move(model.idOf('notes.txt'), 'root');
    assert(noop && !noop.ok && noop.code === 'NOOP', '已在根目录的项目移动到根应返回 NOOP');

    if (typeof host.checkConflicts === 'function') {
      const cs = await model.createFile('root', 'conf-a.txt');
      const cd = await model.createFile(docsId, 'conf-a.txt');
      assert(cs && cs.ok && cd && cd.ok, '创建冲突夹具失败: ' + JSON.stringify({ cs, cd }));
      const csId = model.idOf('conf-a.txt');
      const cdId = model.idOf('docs/conf-a.txt');
      const checked = await model.conflicts([csId], docsId, 'copy');
      assert(checked && checked.ok && checked.conflicts.length === 1 &&
        checked.conflicts[0].name === 'conf-a.txt', '冲突预检未发现同名目标: ' + JSON.stringify(checked));
      const kept = await model.copy(csId, docsId, { conflict: 'rename' });
      const docsAfterKeep = await host.list('docs');
      assert(kept && kept.ok && docsAfterKeep.ok && hasName(docsAfterKeep.entries, 'conf-a (2).txt'),
        `保留两者复制失败：${kept && kept.message}`);
      const skipped = await model.copy(csId, docsId, { conflict: 'skip' });
      assert(skipped && skipped.ok && /跳过 1 项/.test(skipped.label || ''),
        `跳过冲突复制失败：${skipped && skipped.label}`);
      const overwrite = await model.copy(csId, docsId, { conflict: 'overwrite' });
      assert(overwrite && overwrite.ok, `覆盖复制失败：${overwrite && overwrite.message}`);
      const after = await host.list('docs');
      const confNames = after.ok ? after.entries.map((e) => e.name).filter((n) => n.indexOf('conf-') === 0) : [];
      assert(confNames.includes('conf-a.txt') && confNames.includes('conf-a (2).txt') &&
        confNames.filter((n) => n === 'conf-a.txt').length === 1,
      `冲突策略后目录状态不正确：${confNames.join(', ')}`);
      const cleaned = await model.remove([csId, model.idOf('docs/conf-a (2).txt'), cdId]);
      assert(cleaned && cleaned.ok, `清理冲突夹具失败：${cleaned && cleaned.message}`);

      const tr = await app._startTransfer(true, [model.idOf('docs/readme.md')], mediaId, { label: '复制探针' });
      assert(tr && tr.ok, `app._startTransfer 复制失败：${tr && tr.message}`);
      const probe = await host.list('media');
      assert(probe.ok && hasName(probe.entries, 'readme.md'), 'app._startTransfer 未复制目标文件');
      assert(app.progress.el.hidden && app.cancelOpBtn.el.hidden, '操作结束后应隐藏进度条与取消按钮');
      const trClean = await model.remove([model.idOf('media/readme.md')]);
      assert(trClean && trClean.ok, `清理传输探针失败：${trClean && trClean.message}`);
    }
  });

  await run('delete current ancestor falls back to root; disk cleanup', async () => {
    // 当前位于 archive-selftest/build-renamed/deep
    await app.navigate(movedDeepId);
    assert(app._currentId === movedDeepId, '前置状态应在 archive 深层目录');
    const r = await model.remove([archiveId]);
    assert(r && r.ok, `remove 失败：${r && r.message}`);
    assert(app._currentId === 'root', '删除当前所在祖先目录后应回退到根目录');
    assert(model.currentId === 'root', '模型 currentId 应回退到根目录');
    assert(rowNames(app).includes('docs') && !rowNames(app).includes('archive-selftest'), '回退后的根目录 UI 不正确');
    const hostGone = await host.list('archive-selftest');
    assert(hostGone.ok === false && hostGone.code === 'NOT_FOUND', '递归删除后宿主目录仍存在');

    const rCreated = await model.remove([createdId]);
    assert(rCreated && rCreated.ok, `删除 created 失败：${rCreated && rCreated.message}`);
    assert(!rowNames(app).includes('created-by-selftest'), '根目录 UI 仍显示已删除的 created 文件夹');
    const hostCreated = await host.list('created-by-selftest');
    assert(hostCreated.ok === false && hostCreated.code === 'NOT_FOUND', 'created 目录未从磁盘删除');
    assert(model.node(createdId) === null, '已删除目录仍能从视图取到');
  });

  await run('external disk change appears on refresh (direct reload)', async () => {
    await app.navigate('root');
    const created = await host.createFile('', 'external-added.txt');
    assert(created && created.ok, `宿主直接创建失败：${created && created.message}`);
    await app._refreshNow();
    assert(rowNames(app).includes('external-added.txt'), '刷新后未出现外部新增文件');
    await host.remove(['external-added.txt']);
    await app._refreshNow();
    assert(!rowNames(app).includes('external-added.txt'), '刷新后仍保留已删除外部文件');
  });

  await run('up/back/forward navigation goes through OS directly', async () => {
    await app.navigate(docsId);
    assert(app._currentId === docsId, '应位于 docs');
    await app.up();
    assert(app._currentId === 'root', '从顶层 docs 上一级应回到 root');
    await app.back();
    assert(app._currentId === docsId, '后退应回到 docs');
    await app.forward();
    assert(app._currentId === 'root', '前进应回到 root');
  });

  await run('multi-location sidebar switches roots and transfers across roots', async () => {
    const origRoot = model.rootPath;
    if (typeof model.locations !== 'function' || !origRoot) {
      overview.multiLocation = 'skipped (legacy host adapter without locations)';
      return;
    }
    assert(origRoot, '缺少模型 rootPath');
    const trimmed = origRoot.replace(/[\\/]+$/, '');
    const cut = Math.max(trimmed.lastIndexOf('\\'), trimmed.lastIndexOf('/'));
    const parentPath = cut > 0 ? trimmed.slice(0, cut) : '';
    assert(parentPath && app._locKey(parentPath) !== app._locKey(origRoot), '无法得到父目录位置');

    await app._loadLocations();
    app._renderLocations();
    assert(app._locList && app._locList.querySelectorAll('.fm-loc-item').length >= 1,
      '左侧“位置”栏没有已知位置或盘符');
    assert(app._locList.querySelector('[data-fm="open-folder"]'), '位置栏缺少“打开文件夹…”入口');

    const c1 = await model.createFile('root', 'cross-copy.txt');
    const c2 = await model.createFile('root', 'cross-move.txt');
    assert(c1 && c1.ok && c2 && c2.ok, `创建跨位置夹具失败：${JSON.stringify({ c1, c2 })}`);
    const copyId = model.idOf('cross-copy.txt');
    const moveId = model.idOf('cross-move.txt');
    try {
      await app.switchLocation(parentPath);
      assert(app._locKey(model.rootPath) === app._locKey(parentPath),
        `切换位置失败：rootPath=${model.rootPath}`);
      assert(app._history.some((e) => e && typeof e === 'object' &&
        app._locKey(e.root) === app._locKey(parentPath)), '导航历史未记录跨位置切换');

      const cp = await app._startTransfer(true, [copyId], 'root', {
        label: '跨位置复制', sourceRoot: origRoot,
      });
      assert(cp && cp.ok, `跨位置复制失败：${cp && cp.message}`);
      assert(app._listItems.some((it) => it.label === 'cross-copy.txt'),
        '跨位置复制后目标列表缺少 cross-copy.txt');

      const mv = await app._startTransfer(false, [moveId], 'root', {
        label: '跨位置移动', sourceRoot: origRoot,
      });
      assert(mv && mv.ok, `跨位置移动失败：${mv && mv.message}`);
      assert(app._listItems.some((it) => it.label === 'cross-move.txt'),
        '跨位置移动后目标列表缺少 cross-move.txt');
    } finally {
      if (app._locKey(model.rootPath) === app._locKey(parentPath)) {
        await host.remove(['cross-copy.txt', 'cross-move.txt']);
        await app.switchLocation(origRoot);
        await host.remove(['cross-copy.txt']);
        await app._refreshNow();
      } else if (app._locKey(model.rootPath) === app._locKey(origRoot)) {
        await host.remove(['cross-copy.txt']);
        await app._refreshNow();
      }
    }
    assert(app._locKey(model.rootPath) === app._locKey(origRoot), '跨位置测试后未回到原位置');
    assert(!rowNames(app).includes('cross-copy.txt') && !rowNames(app).includes('cross-move.txt'),
      '跨位置移动后源目录仍显示文件');
  });

  await run('context menu opens on rows/blank area and is positioned in viewport', async () => {
    const frame = () => new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    const fire = (el, x, y) => {
      const ev = new MouseEvent('contextmenu', {
        bubbles: true, composed: true, cancelable: true, clientX: x, clientY: y,
      });
      el.dispatchEvent(ev);
      return ev;
    };
    const close = () => { if (app.ctxMenu && app.ctxMenu.isOpen) app.ctxMenu._close('selftest'); };
    const checkMenu = async (label) => {
      await frame();
      const list = app.ctxMenu._list;
      assert(list && getComputedStyle(list).display !== 'none', `${label}菜单不可见`);
      const r = list.getBoundingClientRect();
      assert(r.width > 0 && r.height > 0, `${label}菜单尺寸为 0`);
      assert(r.left >= 0 && r.top >= 0 && r.right <= innerWidth + 1 && r.bottom <= innerHeight + 1,
        `${label}菜单超出视口：${JSON.stringify({ left: r.left, top: r.top, right: r.right, bottom: r.bottom })}`);
    };

    await app.navigate('root');
    await settleFor(app);
    close();

    const row = rowsOf(app).find((r) => r.dataset.id);
    assert(row, '根目录没有列表行');
    const nameEl = row.querySelector('.fm-name-text') || row;
    const evRow = fire(nameEl, 300, 200);
    assert(evRow.defaultPrevented && app.ctxMenu.isOpen, '行右键菜单未打开');
    assert(app._ctx.kind === 'list' && app._ctx.id != null, '行右键上下文不对');
    await checkMenu('行');
    close();

    const evBlank = fire(app._viewport, 400, 520);
    assert(evBlank.defaultPrevented && app.ctxMenu.isOpen, '空白区右键菜单未打开');
    assert(app._ctx.kind === 'list' && app._ctx.id == null, '空白区右键上下文不对');
    assert(app.ctxMenu._items.some((b) => b.textContent.includes('新建文件夹')), '空白区菜单缺少新建文件夹');
    await checkMenu('空白区');
    close();
  });

  await run('host sandbox rejects traversal/absolute paths', async () => {
    for (const rel of ['../', '..', 'a/../b', '/etc', 'C:/Windows', '..\\nothing']) {
      const r = await host.list(rel);
      assert(r && r.ok === false && r.code === 'BAD_PATH', `list(${rel}) 应拒绝：${JSON.stringify(r)}`);
    }
    const mk = await host.mkdir('', '../escape');
    assert(mk && mk.ok === false && mk.code === 'BAD_NAME', `mkdir 越界名称应拒绝：${JSON.stringify(mk)}`);
    const rn = await host.rename('notes.txt', '../escape');
    assert(rn && rn.ok === false && rn.code === 'BAD_NAME', `rename 越界名称应拒绝：${JSON.stringify(rn)}`);
    const rm = await host.remove(['']);
    assert(rm && rm.ok === false && rm.code === 'FORBIDDEN', `remove 根目录应拒绝：${JSON.stringify(rm)}`);
  });

  const failed = checks.filter((c) => !c.ok);
  const report = {
    ok: failed.length === 0,
    passed: checks.length - failed.length,
    total: checks.length,
    rootName,
    overview,
    checks,
  };
  window.__WB_FM_HOST_CHECKS = checks.slice();
  return report;
}