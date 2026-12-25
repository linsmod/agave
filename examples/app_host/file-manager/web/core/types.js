/*!
 * types.js · L0 常量与品牌符号（不 import 任何模块）
 * ------------------------------------------------------------------
 * 品牌符号用 Symbol.for，跨模块/跨 iframe 取到的是同一个，
 * 这样 isControl() 在"模块被重复求值"的意外场景下也不会瞎。
 */

/** 控件品牌：宿主 div 上打这个戳，跨模块判断一律用它，不用 instanceof */
export const BRAND = Symbol.for('wb.control');

/** 三类事件的类型名；不要用别的字符串，否则监听方要猜 */
export const EVENTS = Object.freeze({
  INPUT: 'input',
  CHANGE: 'change',
  ACTION: 'action',
});

/**
 * detail.source：谁改的值。
 * user   = 用户交互（拖动 / 输入 / 按键）
 * program= 程序化赋值（这种情况下控件不发事件，留作外部显式 emit 用）
 */
export const SOURCE = Object.freeze({
  USER: 'user',
  PROGRAM: 'program',
});

/** detail.origin：user 交互的具体来源，方便应用侧区分"拖"和"打字" */
export const ORIGIN = Object.freeze({
  DRAG: 'drag',
  WHEEL: 'wheel',
  KEY: 'key',
  TYPE: 'type',
  RESET: 'reset',
  CLICK: 'click',
});

/** 明度 / 皮肤 / 密度：外壳 data-* 的合法取值 */
export const LUM = Object.freeze(['dim', 'mid', 'bright']);
export const SKIN = Object.freeze(['default', 'pose']);
export const DENSITY = Object.freeze(['compact', 'cozy']);

export const KEYS = Object.freeze({
  ENTER: 'Enter',
  ESC: 'Escape',
  SPACE: ' ',
  TAB: 'Tab',
  UP: 'ArrowUp',
  DOWN: 'ArrowDown',
  LEFT: 'ArrowLeft',
  RIGHT: 'ArrowRight',
  HOME: 'Home',
  END: 'End',
  PAGE_UP: 'PageUp',
  PAGE_DOWN: 'PageDown',
});
