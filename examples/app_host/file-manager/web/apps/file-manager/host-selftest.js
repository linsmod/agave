/*!
 * host-selftest.js · app_host 本地文件系统端到端自检
 * ------------------------------------------------------------------
 * 在 AGAVE_FM_SELFTEST=1 提供的临时夹具根目录上运行，验证：
 * - HostFileModel 与 preload/host fs 桥的读写链路；
 * - 懒加载、后台预扫、树展开按需加载；
 * - 页面 UI（列表行、标题、窗口按钮）与宿主窗口状态；
 * - 沙箱拒绝越界路径与危险操作。
 * 结果通过 hostFs.report 写回宿主指定的 JSON 文件。
 */

function assert(cond, message) {
  if (!cond) throw new Error(message || '断言失败');
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function waitUntil(fn, { timeout = 4000, interval = 40, label = '条件' } = {}) {
  const start = Date.now();
  while (Date.now() - start < timeout) {
    if (fn()) return true;
    await sleep(interval);
  }
  throw new Error(`等待超时：${label}`);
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

function childByName(model, parentId, name) {
  return model.children(parentId).find((n) => n.name === name) || null;
}

export async function runHostSelfTest(app, host) {
  const checks = [];
  const run = async (name, fn) => {
    let ok = true;
    let detail = '';
    try {
      await fn();
    } catch (err) {
      ok = false;
      detail = (err && err.stack) || (err && err.message) || String(err);
    }
    checks.push({ name, ok, detail });
    // 实时更新，页面被强制结束时可从 diag/外部看到进度。
    window.__WB_FM_HOST_CHECKS = checks.slice();
    return ok;
  };

  const model = app._model;
  let rootName = '';
  let overview = {};

  await run('host mode & root model', async () => {
    assert(app.hostMode === true, 'app.hostMode 应为 true');
    assert(app._homeId === 'root', `_homeId 应为 root，实际 ${app._homeId}`);
    assert(app._currentId === 'root', `初始 _currentId 应为 root，实际 ${app._currentId}`);
    assert(model && model.rootId === 'root', '模型 rootId 应为 root');
    const root = model.node('root');
    assert(root && root.kind === 'folder' && root._loaded, 'root 应已加载');
    rootName = root.name || '';
    overview.rootName = rootName;
    overview.rootCount = root.children.length;
  });

  await run('root UI & window controls', async () => {
    const names = rowNames(app);
    for (const want of ['docs', 'media', 'notes.txt', 'zeta.txt']) {
      assert(names.includes(want), `根目录 UI 缺少 ${want}，实际：${names.join(', ')}`);
    }
    assert(app._titleEl.textContent === rootName, `标题应为 ${rootName}，实际 ${app._titleEl.textContent}`);
    const controls = document.querySelector('[data-fm="window-controls"]');
    assert(controls, '缺少窗口控制按钮组');
    assert(controls.querySelectorAll('.fm-win-btn').length === 3, '窗口控制按钮应为 3 个');
    assert(app._hostWindow, 'hostWindow 未注入');
    const st = await app._hostWindow.state();
    assert(st && st.ok === true, 'hostWindow.state() 应返回 ok');
    assert(typeof st.maximized === 'boolean', 'hostWindow.state() 缺少 maximized');
    overview.window = st;
  });

  let docsId = '';
  let buildId = '';
  let deepId = '';
  let mediaId = '';

  await run('lazy load docs & nested build', async () => {
    docsId = model.children('root').find((n) => n.name === 'docs').id;
    mediaId = model.children('root').find((n) => n.name === 'media').id;
    app.navigate(docsId);
    await waitUntil(() => model.isLoaded(docsId), { label: 'docs 加载' });
    await app.whenIdle();
    const names = rowNames(app);
    assert(names.includes('build'), `docs UI 缺少 build：${names.join(', ')}`);
    assert(names.includes('readme.md'), `docs UI 缺少 readme.md：${names.join(', ')}`);
    assert(app._currentId === docsId, '导航到 docs 失败');
    const build = childByName(model, docsId, 'build');
    assert(build, 'docs 缓存中缺少 build');
    buildId = build.id;
    await model.loadFolder(buildId);
    assert(model.isLoaded(buildId), 'build 应加载完成');
    const deep = childByName(model, buildId, 'deep');
    assert(deep, 'build 缓存中缺少 deep');
    deepId = deep.id;
  });

  await run('tree expand lazily loads deeper folder', async () => {
    await model.loadFolder('root');
    const build = childByName(model, docsId, 'build');
    assert(build && model.isLoaded(build.id), 'build 应已加载');
    const deep = childByName(model, build.id, 'deep');
    assert(deep, 'build 下缺少 deep');
    assert(!model.isLoaded(deep.id), 'deep 初始应未加载（不在后台预扫范围）');
    app._onTree({ action: 'expand', id: deep.id });
    await waitUntil(() => model.isLoaded(deep.id), { label: 'deep 展开懒加载' });
    assert(childByName(model, deep.id, 'deep.txt'), 'deep 加载后缺少 deep.txt');
  });

  let createdId = '';
  let fileId = '';
  let copiedId = '';

  await run('mkdir & createFile reflect in UI and cache', async () => {
    const r1 = await model.createFolder('root', 'created-by-selftest');
    assert(r1 && r1.ok, `createFolder 失败：${r1 && r1.message}`);
    const created = childByName(model, 'root', 'created-by-selftest');
    assert(created && created.kind === 'folder', '缓存缺少新建文件夹');
    createdId = created.id;
    app.navigate('root');
    await app.whenIdle();
    assert(rowNames(app).includes('created-by-selftest'), '根目录 UI 未出现新建文件夹');

    const r2 = await model.createFile(createdId, 'hello.txt');
    assert(r2 && r2.ok, `createFile 失败：${r2 && r2.message}`);
    const file = childByName(model, createdId, 'hello.txt');
    assert(file && file.kind === 'file', '缓存缺少新建文件');
    fileId = file.id;
    const hostList = await host.list('created-by-selftest');
    assert(hostList.ok && hostList.entries.some((e) => e.name === 'hello.txt'), '宿主目录缺少 hello.txt');
  });

  await run('rename keeps node id and updates disk', async () => {
    const r = await model.rename(fileId, 'renamed.txt');
    assert(r && r.ok, `rename 失败：${r && r.message}`);
    assert(!childByName(model, createdId, 'hello.txt'), '旧名称仍在缓存');
    const cur = childByName(model, createdId, 'renamed.txt');
    assert(cur && cur.id === fileId, '重命名后节点 id 应保持不变');
    assert(cur._rel === 'created-by-selftest/renamed.txt', `_rel 未重定位：${cur._rel}`);
    const hostList = await host.list('created-by-selftest');
    assert(hostList.ok && hostList.entries.some((e) => e.name === 'renamed.txt'), '宿主目录未更新 renamed.txt');
    assert(!hostList.entries.some((e) => e.name === 'hello.txt'), '宿主目录仍有 hello.txt');
  });

  await run('copy to docs & move to media', async () => {
    const rCopy = await model.copy(fileId, docsId);
    assert(rCopy && rCopy.ok, `copy 失败：${rCopy && rCopy.message}`);
    const inDocs = childByName(model, docsId, 'renamed.txt');
    assert(inDocs && inDocs.kind === 'file', 'docs 缓存缺少复制结果');
    copiedId = inDocs.id;
    assert(inDocs._rel === 'docs/renamed.txt', `copy 后相对路径异常：${inDocs._rel}`);

    app.navigate(docsId);
    await app.whenIdle();
    assert(rowNames(app).includes('renamed.txt'), 'docs UI 缺少复制后的文件');

    const rMove = await model.move(copiedId, mediaId);
    assert(rMove && rMove.ok, `move 失败：${rMove && rMove.message}`);
    assert(!childByName(model, docsId, 'renamed.txt'), 'docs 缓存仍保留已移动文件');
    const inMedia = childByName(model, mediaId, 'renamed.txt');
    assert(inMedia && inMedia.kind === 'file', 'media 缓存缺少移动结果');
    assert(inMedia._rel === 'media/renamed.txt', `move 后相对路径异常：${inMedia._rel}`);

    app.navigate(mediaId);
    await app.whenIdle();
    const names = rowNames(app);
    assert(names.includes('renamed.txt'), 'media UI 缺少移动后的文件');
    assert(names.includes('logo.bin'), 'media UI 缺少 logo.bin');

    // 移动对话框在 host 模式下提供“根目录”，模型也需要允许移回根。
    const rBack = await model.move(copiedId, 'root');
    assert(rBack && rBack.ok, `move 回根目录失败：${rBack && rBack.message}`);
    assert(!childByName(model, mediaId, 'renamed.txt'), 'media 缓存仍保留已移回根的文件');
    const atRoot = childByName(model, 'root', 'renamed.txt');
    assert(atRoot && atRoot.id === copiedId, '根缓存缺少移回的文件或 id 变化');
    assert(atRoot._rel === 'renamed.txt', `移回根后相对路径异常：${atRoot._rel}`);
    const hostRoot = await host.list('');
    assert(hostRoot.ok && hostRoot.entries.some((e) => e.name === 'renamed.txt'), '宿主根目录缺少移回的文件');
    const rAgain = await model.move(copiedId, mediaId);
    assert(rAgain && rAgain.ok, `移回 media 失败：${rAgain && rAgain.message}`);
    assert(childByName(model, mediaId, 'renamed.txt'), 'media 缓存缺少再次移动的文件');

    app.navigate('root');
    await app.whenIdle();
  });

  await run('copy/rename/move folder keeps subtree rebased', async () => {
    const build = childByName(model, docsId, 'build');
    assert(build, 'docs 下缺少 build');
    const rCopy = await model.copy(build.id, mediaId);
    assert(rCopy && rCopy.ok, `复制文件夹失败：${rCopy && rCopy.message}`);
    const copied = childByName(model, mediaId, 'build');
    assert(copied && copied.kind === 'folder', 'media 缺少复制后的 build 文件夹');
    await model.loadFolder(copied.id);
    const deep = childByName(model, copied.id, 'deep');
    assert(deep, '复制后的 build 缺少 deep');
    await model.loadFolder(deep.id);
    const deepFile = childByName(model, deep.id, 'deep.txt');
    assert(deepFile && deepFile._rel === 'media/build/deep/deep.txt', `复制子路径异常：${deepFile && deepFile._rel}`);
    const hostDeep = await host.list('media/build/deep');
    assert(hostDeep.ok && hostDeep.entries.some((e) => e.name === 'deep.txt'), '宿主缺少复制后的嵌套文件');

    const rRename = await model.rename(copied.id, 'build-renamed');
    assert(rRename && rRename.ok, `重命名文件夹失败：${rRename && rRename.message}`);
    assert(copied.id && copied._rel === 'media/build-renamed', `文件夹 _rel 未重定位：${copied._rel}`);
    assert(model.node(deep.id) && model.node(deep.id)._rel === 'media/build-renamed/deep', '子目录 _rel 未随父文件夹重定位');
    assert(deepFile._rel === 'media/build-renamed/deep/deep.txt', '深层文件 _rel 未随父文件夹重定位');
    const oldPath = await host.list('media/build');
    assert(oldPath.ok === false && oldPath.code === 'NOT_FOUND', '重命名后旧目录仍存在');

    const rArchive = await model.createFolder('root', 'archive-selftest');
    assert(rArchive && rArchive.ok, `创建 archive 失败：${rArchive && rArchive.message}`);
    const archive = childByName(model, 'root', 'archive-selftest');
    assert(archive, '缓存缺少 archive-selftest');
    const rMove = await model.move(copied.id, archive.id);
    assert(rMove && rMove.ok, `移动文件夹失败：${rMove && rMove.message}`);
    assert(copied._rel === 'archive-selftest/build-renamed', `移动后文件夹 _rel 异常：${copied._rel}`);
    assert(model.node(deepFile.id) && model.node(deepFile.id)._rel === 'archive-selftest/build-renamed/deep/deep.txt', '移动后深层文件 _rel 异常');
    const movedDeep = await host.list('archive-selftest/build-renamed/deep');
    assert(movedDeep.ok && movedDeep.entries.some((e) => e.name === 'deep.txt'), '宿主缺少移动后的嵌套文件');
    const gone = await host.list('media/build-renamed');
    assert(gone.ok === false && gone.code === 'NOT_FOUND', '移动后原目录仍存在');

    const rRemove = await model.remove([archive.id]);
    assert(rRemove && rRemove.ok, `删除 archive 失败：${rRemove && rRemove.message}`);
    assert(!model.node(deepFile.id), '递归删除后深层文件仍在缓存');
    const hostGone = await host.list('archive-selftest');
    assert(hostGone.ok === false && hostGone.code === 'NOT_FOUND', '递归删除后宿主目录仍存在');
  });

  await run('conflict & forbidden operations', async () => {
    const dup = await model.createFile('root', 'notes.txt');
    assert(dup && !dup.ok && dup.code === 'CONFLICT', `同名创建应冲突，实际：${JSON.stringify(dup)}`);
    const rmRoot = await model.remove(['root']);
    assert(rmRoot && !rmRoot.ok && rmRoot.code === 'FORBIDDEN', '删除根目录应被拒绝');
    const badMove = await model.move(docsId, buildId);
    assert(badMove && !badMove.ok && badMove.code === 'FORBIDDEN', '把父目录移入子孙应被拒绝');
    const badCopy = await model.copy(docsId, deepId);
    assert(badCopy && !badCopy.ok && badCopy.code === 'FORBIDDEN', '把父目录复制进子孙应被拒绝');
  });

  await run('remove recursive folder & disk', async () => {
    const r = await model.remove([createdId]);
    assert(r && r.ok, `remove 失败：${r && r.message}`);
    assert(!childByName(model, 'root', 'created-by-selftest'), '缓存仍保留已删除文件夹');
    assert(!model.node(createdId), '已删除节点仍在 _byId');
    const hostList = await host.list('created-by-selftest');
    assert(!hostList.ok && hostList.code === 'NOT_FOUND', `磁盘目录应已删除：${JSON.stringify(hostList)}`);
    app.navigate('root');
    await app.whenIdle();
    assert(!rowNames(app).includes('created-by-selftest'), '根目录 UI 仍显示已删除文件夹');
  });

  await run('external disk change appears on refresh', async () => {
    const created = await host.createFile('', 'external-added.txt');
    assert(created && created.ok, `宿主直接创建失败：${created && created.message}`);
    await model.loadFolder('root', { force: true, silent: true });
    assert(childByName(model, 'root', 'external-added.txt'), '强制刷新后未出现外部新增文件');
    app.navigate('root');
    await app.whenIdle();
    assert(rowNames(app).includes('external-added.txt'), '根目录 UI 刷新后未出现外部新增文件');
    const removed = await host.remove(['external-added.txt']);
    assert(removed && removed.ok, `宿主直接删除失败：${removed && removed.message}`);
    await model.loadFolder('root', { force: true, silent: true });
    assert(!childByName(model, 'root', 'external-added.txt'), '强制刷新后仍保留已删除外部文件');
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