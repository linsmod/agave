/*!
 * value-policy.js · L2 能力：值策略（钳位 / 量化 / 格式化 / 解析）
 * ------------------------------------------------------------------
 * 一个值在三个地方长得不一样：
 *   界面显示（按 fractionDigits 取整）、存储（真实值）、输入中的文本。
 * 这个模块只做前两者与文本之间的换算，不认识任何控件。
 *
 * 三种 mode：
 *   hard —— 提交时钳位到静态范围（默认；NumberBox / Slider 用这个）
 *   soft —— 不钳位，只把 outOfDomain 标出来（动态边界用）
 *   none —— 原样放行（只做量化）
 */

import { clamp, isNum } from '../util.js';

/**
 * @param {*} v 原始值（可以是字符串）
 * @param {{min?:number,max?:number,step?:number,fractionDigits?:number,mode?:'hard'|'soft'|'none'}} policy
 * @returns {{value:*,clamped:boolean,rounded:boolean,outOfDomain:boolean,invalid:boolean}}
 */
export function coerce(v, policy = {}) {
  const min = isNum(policy.min) ? policy.min : null;
  const max = isNum(policy.max) ? policy.max : null;
  const step = isNum(policy.step) && policy.step > 0 ? policy.step : null;
  const fd = isNum(policy.fractionDigits) ? Math.max(0, Math.round(policy.fractionDigits)) : null;
  const mode = policy.mode || 'hard';

  const out = { value: v, clamped: false, rounded: false, outOfDomain: false, invalid: false };

  let n = typeof v === 'number' ? v : Number(v);
  if (!isFinite(n)) {
    out.invalid = true;
    return out;
  }

  // outOfDomain 记的是"用户给的值越界"，与是否钳位无关：UI 要能提示越界
  out.outOfDomain = (min != null && n < min) || (max != null && n > max);

  if (step) {
    const base = min != null ? min : 0;
    const q = base + Math.round((n - base) / step) * step;
    if (q !== n) {
      n = q;
      out.rounded = true;
    }
  }

  if (fd != null) {
    const p = Math.pow(10, fd);
    const r = Math.round(n * p) / p;
    if (r !== n) {
      n = r;
      out.rounded = true;
    }
  }

  if (mode === 'hard') {
    const c = clamp(n, min, max);
    if (c !== n) {
      n = c;
      out.clamped = true;
    }
  }

  if (Object.is(n, -0)) n = 0;
  out.value = n;
  return out;
}

/** 步进值需要几位小数：0.01 → 2，1 → 0，1e-3 → 3 */
export function digitsOf(step) {
  if (!isNum(step) || step <= 0) return 2;
  const s = String(step);
  if (s.includes('e-')) return Math.min(6, Number(s.split('e-')[1]) || 0);
  const i = s.indexOf('.');
  return i < 0 ? 0 : Math.min(6, s.length - i - 1);
}

/** 值 → 显示文本；非数值给破折号，界面里不出现 NaN */
export function formatValue(v, policy = {}) {
  const fd = isNum(policy.fractionDigits) ? Math.max(0, Math.round(policy.fractionDigits)) : 2;
  const empty = policy.empty != null ? policy.empty : '—';
  if (!isNum(v)) return empty;
  return v.toFixed(fd);
}

/**
 * 文本 → 数值。
 * 只接受纯数字（允许前后空白、千分位逗号、正负号、指数），
 * 表达式求值（=a*2）明确不做：安全面与复杂度不划算。
 */
export function parseValue(text) {
  const s = String(text == null ? '' : text).trim().replace(/,/g, '');
  if (!s) return NaN;
  const n = Number(s);
  return isFinite(n) ? n : NaN;
}
