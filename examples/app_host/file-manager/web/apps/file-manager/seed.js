/*!
 * seed.js · 文件管理器确定性种子数据
 * ------------------------------------------------------------------
 * 种子必须在 model 与自检之间共用，且每次生成的节点完全一致：
 * 固定基准时间 + 固定 id + 固定大小，自检才能反复断言同一组节点数与路径。
 * 时间基准取 UTC，避免本地时区改变 mtime 的排序结果。
 */

/** 固定基准时间：2026-12-01 01:30:00 UTC */
export const SEED_BASE_TIME = Date.UTC(2026, 11, 1, 1, 30, 0);

const MIN = 60 * 1000;

/** 顶层可见文件夹（隐藏根 root 之外） */
export const SEED_TOP_IDS = Object.freeze([
  'f-workspace',
  'f-assets',
  'f-archive',
  'f-downloads',
]);

function file(id, name, size, ageMinutes = 0) {
  return {
    id,
    name,
    kind: 'file',
    size,
    mtime: SEED_BASE_TIME - ageMinutes * MIN,
  };
}

function folder(id, name, children, ageMinutes = 0) {
  return {
    id,
    name,
    kind: 'folder',
    children,
    mtime: SEED_BASE_TIME - ageMinutes * MIN,
  };
}

/**
 * 每次都重建一棵全新树（不共享引用），调用方可以直接改。
 * 规模：15 个文件夹（含 root）+ 32 个文件 = 47 个节点，满足自检 ≥30 的下限。
 */
export function createSeed() {
  return folder('root', '', [
    folder('f-workspace', '工作区', [
      folder('f-docs', '文档', [
        file('file-brief', '项目简报.md', 12400, 900),
        file('file-spec', '需求说明.txt', 8600, 860),
        folder('f-drafts', '草稿', [
          file('file-draft-a', '开场白.md', 3200, 800),
          file('file-draft-b', '结尾.md', 4100, 760),
        ], 780),
      ], 920),
      folder('f-images', '图片', [
        file('file-logo', '标志.png', 184000, 700),
        file('file-hero', '主视觉.jpg', 642000, 640),
        file('file-icon', '图标.svg', 7600, 600),
        file('file-palette', '色板.json', 2400, 540),
      ], 720),
      file('file-readme', '说明.txt', 1500, 480),
      file('file-plan', '计划.md', 5400, 420),
      file('file-budget', '预算表.xlsx', 34000, 360),
    ], 1000),

    folder('f-assets', '素材库', [
      folder('f-models', '模型', [
        file('file-cube', 'cube.obj', 88000, 500),
        file('file-sphere', 'sphere.obj', 132000, 470),
        file('file-scene', 'scene.gltf', 264000, 430),
      ], 520),
      folder('f-textures', '贴图', [
        file('file-wood', 'wood.png', 480000, 400),
        file('file-metal', 'metal.png', 390000, 370),
        file('file-noise', 'noise.png', 256000, 340),
      ], 410),
      folder('f-audio', '音频', [
        file('file-loop', 'loop.wav', 1250000, 300),
        file('file-click', 'click.wav', 24000, 260),
      ], 320),
      file('file-index', '索引.json', 2300, 220),
      file('file-asset-notes', '素材说明.md', 6400, 180),
    ], 960),

    folder('f-archive', '归档', [
      folder('f-2025', '2025', [
        file('file-summary', '年度总结.md', 20400, 5200),
        file('file-budget-2025', '预算.xlsx', 34000, 5000),
        folder('f-old', '旧版本', [
          file('file-v1', '版本一.zip', 2200000, 4800),
          file('file-v2', '版本二.zip', 2400000, 4600),
        ], 4700),
      ], 5400),
      folder('f-2024', '2024', [
        file('file-review', '复盘.md', 18000, 8800),
      ], 9000),
      file('file-archive-log', '归档日志.txt', 4200, 4400),
    ], 9500),

    folder('f-downloads', '下载', [
      file('file-pkg', '工具包.zip', 5200000, 200),
      file('file-font', '字体包.zip', 3100000, 180),
      file('file-manual', '手册.pdf', 1800000, 160),
      file('file-shot', '截图.png', 760000, 140),
      folder('f-temp', '临时', [
        file('file-tmp', '临时数据.tmp', 120, 120),
      ], 130),
    ], 240),
  ]);
}

/** 初始展开的文件夹：工作区 + 素材库，演示树自带持久化 */
export const DEFAULT_EXPANDED = Object.freeze(['f-workspace', 'f-assets']);