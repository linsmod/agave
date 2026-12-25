/*!
 * schema.js · L1 属性描述契约（从 content/UIControls/UIControls.js 平移）
 * ------------------------------------------------------------------
 * 只做了两件事：改成 named export、去掉对 window.UIControls 的依赖。
 * 归一行为与原实现逐行一致 —— 显示整数 ≠ 存档整数的坑在 normalizeParam 这层堵住，
 * 改它等于同时改存档语义，所以这里不做"顺手优化"。
 *
 * 归属层：本模块不 import 任何东西，属于 L0/L1 交界，控件和复合控件都能直接用。
 */

/** type → 默认控件注册键（§4.4 的映射表） */
export const WIDGET_BY_TYPE = Object.freeze({
  range: 'Slider',
  number: 'NumberBox',
  int: 'NumberBox',
  select: 'Select',
  radio: 'Segmented',
  text: 'TextInput',
  color: 'ColorPicker',
  vec3: 'Vector3Field',
});

/* normalizeParam(s) → 统一 spec
 * { key, label, type, widget, min, max, step, fractionDigits, options, control, def }
 */
export function normalizeParam(s) {
  if (!s || typeof s !== 'object') s = {};
  let type = s.type || 'range';
  const c = (s.control && typeof s.control === 'object') ? s.control : {};
  if (type === 'int') type = 'number';                 // 老写法兼容：整数用 fractionDigits:0 表达
  if (type !== 'number' && type !== 'select' && type !== 'radio') type = 'range';

  const first = (a, b) => (a !== undefined ? a : b);
  const min = first(c.min, s.min != null ? s.min : null);
  const max = first(c.max, s.max != null ? s.max : null);
  const step = first(c.step, s.step != null ? s.step : null);
  let fractionDigits = first(c.fractionDigits, 2);
  if (typeof fractionDigits !== 'number' || !isFinite(fractionDigits)) fractionDigits = 2;
  fractionDigits = Math.max(0, Math.round(fractionDigits));

  const widget = first(c.type, type === 'range' ? 'range'
    : type === 'select' ? 'select' : type === 'radio' ? 'RadioList' : 'NumberBox');

  let def = first(s.def, first(s.default, 0));
  if (typeof def === 'number') {                        // 静态边界是 fn 时跳过钳位（运行期算子自己兜底）
    if (typeof min === 'number') def = Math.max(min, def);
    if (typeof max === 'number') def = Math.min(max, def);
    if (fractionDigits === 0) def = Math.round(def);
  }

  return {
    key: s.key || s.name,
    label: s.label || s.key || s.name || '?',
    type, widget, min, max, step, fractionDigits,
    // options 顶层或 control 块都收；**函数形式放行**（选项跟着数据走，由控件在构造/刷新时求值）
    options: (typeof s.options === 'function' || Array.isArray(s.options)) ? s.options
      : (typeof c.options === 'function' || Array.isArray(c.options) ? c.options : null),
    control: c,                                         // 原样带上：滚轮倍率等覆盖项，控件自己读
    def,
  };
}

/**
 * 静态选项：只有数组能迭代/查表。
 * options 允许函数形式，所以凡是"读 options"的地方都得过这个口 ——
 * 直接 options.some / map / for-of 会在函数形式上当场抛 TypeError。
 */
export function staticOptions(spec) {
  return (spec && Array.isArray(spec.options)) ? spec.options : [];
}

/* 归一 spec → JSON Schema 片段（反向收口，口径与 normalizeParam 同源）
 * · fn 形式的 min/max/options 一律跳过：边界跟着数据走，静态写死会拒掉合法存档
 * · fractionDigits === 0 → integer，否则 number
 * · options 非数组 → 不写 enum
 */
export function paramJsonSchema(spec) {
  if (!spec || typeof spec !== 'object') return {};
  const out = {};
  const opts = staticOptions(spec);
  if (spec.type === 'select' || spec.type === 'radio') {
    out.type = 'string';
    if (opts.length) out.enum = opts.map((o) => ((o && o.v !== undefined) ? o.v : o));
  } else {
    out.type = (spec.fractionDigits === 0) ? 'integer' : 'number';
    if (typeof spec.min === 'number') out.minimum = spec.min;
    if (typeof spec.max === 'number') out.maximum = spec.max;
    if (typeof spec.step === 'number' && isFinite(spec.step) && spec.step > 0) out.multipleOf = spec.step;
  }
  if (spec.label) out.title = String(spec.label);
  if (spec.def !== undefined && typeof spec.def !== 'function') out.default = spec.def;
  return out;
}

/** 整张参数表 → p 的 JSON Schema；additionalProperties 保持开放（编译器放行未声明的接线载荷） */
export function pSchema(params) {
  const props = {};
  for (const spec of (Array.isArray(params) ? params : [])) {
    const k = spec && (spec.key || spec.name);
    if (!k) continue;
    props[k] = paramJsonSchema(spec);
  }
  return { type: 'object', properties: props, additionalProperties: true, default: {} };
}

/**
 * spec → 控件注册键。
 * normalizeParam 只认 range/number/select/radio 四种（历史契约，不能改），
 * 而 text/color/vec3 是后加的编辑器类型，所以这里先看原始 type 再回落。
 * 容器只拿这个字符串去 create()，不 import 任何具体控件。
 */
export function resolveWidget(spec) {
  const s = normalizeParam(spec);
  const c = s.control || {};
  if (typeof c.type === 'string' && c.type) return c.type;

  const raw = (spec && typeof spec.type === 'string') ? spec.type : '';
  if (raw === 'text' || raw === 'color' || raw === 'vec3') return WIDGET_BY_TYPE[raw];

  return WIDGET_BY_TYPE[s.type] || 'Slider';
}
