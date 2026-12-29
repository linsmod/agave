/*!
 * util.js · L0 基础工具（不 import 任何模块）
 * ------------------------------------------------------------------
 * 只放"多个层都会用到、且与业务无关"的小函数。
 * 控件里的格式化 / 解析属于值策略，不放这里。
 */

let _seq = 0;

/** 进程内唯一 id：给 aria 关联、临时节点用，不参与持久化 */
export function uid(prefix = 'wb') {
  _seq += 1;
  return `${prefix}-${_seq.toString(36)}`;
}

/** 钳位；min/max 传 null 表示该侧无界 */
export function clamp(v, min, max) {
  let n = v;
  if (min != null && n < min) n = min;
  if (max != null && n > max) n = max;
  return n;
}

export function isNum(v) {
  return typeof v === 'number' && isFinite(v);
}

/** 数值 → 固定小数位文本；非数值给破折号，避免界面出现 NaN */
export function fmt(v, digits = 3) {
  if (!isNum(v)) return '—';
  return v.toFixed(Math.max(0, Math.round(digits)));
}

/** 转义：innerHTML 拼接前必须过这一层（静态 SVG 模板除外） */
export function esc(s) {
  return String(s == null ? '' : s).replace(/[&<>"']/g, (c) => (
    { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]
  ));
}

/** Number(v) 但拒绝 NaN；给不出数就用兜底值 */
export function num(v, fallback = 0) {
  const n = typeof v === 'number' ? v : Number(v);
  return isFinite(n) ? n : fallback;
}

/** 按小数位四舍五入（10^-d 先乘后除，避免 toFixed 的字符串往返） */
export function round(v, digits = 0) {
  if (!isNum(v)) return v;
  const p = Math.pow(10, Math.max(0, Math.round(digits)));
  return Math.round(v * p) / p;
}

/**
 * 全局快捷键判定：焦点是否在文本输入里。
 * 必须走 composedPath() —— Shadow DOM 会把 e.target 重定向到宿主，
 * 只看 e.target 的话，输入框里的按键会被当成全局快捷键。
 */
export function isTyping(e) {
  const path = (e && typeof e.composedPath === 'function' && e.composedPath()) || [e && e.target];
  for (const el of path) {
    if (!el || !el.tagName) continue;
    const tag = el.tagName.toLowerCase();
    if (tag === 'input' || tag === 'textarea' || tag === 'select') return true;
    if (el.isContentEditable) return true;
  }
  return false;
}

export function raf(fn) {
  return requestAnimationFrame(fn);
}

export function cancelRaf(id) {
  if (id) cancelAnimationFrame(id);
}

/** 合并默认值（只做一层，够用就好；不引入深拷贝语义） */
export function defaults(opts, base) {
  const out = { ...base };
  if (opts && typeof opts === 'object') {
    for (const k of Object.keys(opts)) {
      if (opts[k] !== undefined) out[k] = opts[k];
    }
  }
  return out;
}
