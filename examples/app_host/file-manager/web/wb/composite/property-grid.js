/*!
 * property-grid.js · 属性表
 * ------------------------------------------------------------------
 * 由 core/schema.js 的属性描述驱动，**不 import 任何 controls/***：
 * 每一行都按 resolveWidget(spec) 拿注册键，再 create(type, ...)。拿不到
 * 控件时退化成一行可读文本（不抛错、不 console.error），整张表继续渲染。
 *
 * 两条性能约束：
 * 1. 行用 KeyedList 管理，结构签名（控件类型 / 选项 / 边界 / 标签）不变时
 *    只改文本与值，DOM 不重建 —— MutationObserver 观察不到 childList 变更。
 * 2. update() 只同步值：正在输入的行由控件自己挡住外部回写（NumberBox/
 *    TextInput 的 _editing），不会打断光标。
 *
 * 事件：子控件的 input/change 在本层截住（stopPropagation），对外只发一份，
 * detail 里补上 { key, spec, widget }，应用侧不用去猜是哪一行。
 */

import { Control } from '../core/control.js';
import { define, create, has } from '../core/registry.js';
import { normalizeParam, resolveWidget } from '../core/schema.js';
import { resolveDomain } from '../core/behaviors/domain.js';
import { KeyedList } from '../core/behaviors/keyed-list.js';

const STYLES = `
:host { display: block; min-width: 0; }
.pg {
  display: flex; flex-direction: column; gap: 2px;
  min-width: 0;
  padding: var(--wb-gap) var(--wb-pad-x);
}
.pg-row {
  display: grid; grid-template-columns: minmax(72px, 38%) minmax(0, 1fr);
  align-items: center; gap: 8px; min-width: 0;
  padding: 3px 0;
}
.pg-label {
  min-width: 0; color: var(--wb-txt-3); font-size: var(--wb-fs-xs);
  overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
.pg-cell { min-width: 0; }
.pg-fallback {
  min-width: 0; padding: 0 8px; height: var(--wb-ctl-h); line-height: var(--wb-ctl-h);
  border: 1px dashed var(--wb-line-2); border-radius: var(--wb-r-m);
  color: var(--wb-txt-4); font-size: var(--wb-fs-2xs); font-family: var(--wb-mono);
  overflow: hidden; text-overflow: ellipsis; white-space: nowrap;
}
`;

/** 需要占满单元格的控件（其余保持自身固有宽度） */
const FULL_WIDTH = new Set(['NumberBox', 'Slider', 'Select', 'TextInput', 'Vector3Field', 'SearchBox']);

function optionValue(item) {
  if (item == null) return item;
  if (typeof item === 'object') return item.v !== undefined ? item.v : item.value;
  return item;
}

function optionText(item) {
  if (item == null) return '';
  if (typeof item === 'object') {
    if (item.t != null) return String(item.t);
    if (item.label != null) return String(item.label);
    const v = optionValue(item);
    return v == null ? '' : String(v);
  }
  return String(item);
}

export class PropertyGrid extends Control {
  static styles = [STYLES];

  build() {
    const o = this.opts;
    const box = document.createElement('div');
    box.className = 'pg';
    box.setAttribute('role', 'group');
    if (o.label) box.setAttribute('aria-label', String(o.label));
    this.shadow.append(box);

    this._box = box;
    this._values = { ...(o.values && typeof o.values === 'object' ? o.values : {}) };
    this._editors = new Map();   // key -> editor control
    this._rows = new Map();      // key -> { spec, widget, editor }

    this._list = new KeyedList({
      container: box,
      key: (spec) => spec.key,
      signature: (spec) => this._sigOf(spec),
      renderRow: (spec) => this._renderRow(spec),
      patchRow: (row, spec) => this._patchRow(row, spec),
    });

    this.update();
  }

  /* ── 规格归一 ─────────────────────────────────────────────── */

  _specs() {
    const params = Array.isArray(this.opts.params) ? this.opts.params : [];
    const out = [];
    params.forEach((raw, i) => {
      const spec = normalizeParam(raw);
      if (!spec.key) spec.key = raw && (raw.key || raw.name) ? (raw.key || raw.name) : `param${i}`;
      // resolveWidget 要看原始 type 才能认出 text/color/vec3；归一后的 spec.type
      // 按历史契约只剩 range/number/select/radio，直接拿它查表会把这三种都变成 Slider。
      spec.raw = raw;
      out.push(spec);
    });
    return out;
  }

  _options(spec) {
    if (Array.isArray(spec.options)) return spec.options;
    if (typeof spec.options === 'function') {
      const d = resolveDomain({ options: spec.options }, this.opts.ctx);
      return d.ok && Array.isArray(d.options) ? d.options : [];
    }
    return [];
  }

  _sigOf(spec) {
    const widget = this._widgetOf(spec);
    const opts = this._options(spec);
    const optSig = Array.isArray(spec.options) || typeof spec.options === 'function'
      ? opts.map((it) => `${optionValue(it)}\u0001${optionText(it)}`).join('\u0003')
      : 'fn';
    const c = spec.control || {};
    return [
      widget, spec.type, spec.label,
      spec.min, spec.max, spec.step, spec.fractionDigits, spec.def,
      Array.isArray(spec.options) ? 'arr' : typeof spec.options,
      optSig,
      c.disabled ? 1 : 0,
    ].join('\u0001');
  }

  _widgetOf(spec) {
    return resolveWidget(spec.raw || spec);
  }

  /* ── 行 ───────────────────────────────────────────────────── */

  _renderRow(spec) {
    const row = document.createElement('div');
    row.className = 'pg-row';
    row.dataset.key = String(spec.key);
    row.setAttribute('role', 'group');
    row.setAttribute('aria-label', String(spec.label));

    const label = document.createElement('div');
    label.className = 'pg-label';
    label.textContent = String(spec.label);
    label.title = String(spec.label);

    const cell = document.createElement('div');
    cell.className = 'pg-cell';

    // 结构签名变了才会走到这里：同一 key 的旧控件必须先释放监听
    const old = this._editors.get(spec.key);
    if (old) {
      old.dispose();
      this._editors.delete(spec.key);
    }

    const widget = this._widgetOf(spec);
    row.dataset.widget = widget;
    const editor = this._makeEditor(spec, widget);
    if (editor) {
      cell.append(editor.el);
      this._editors.set(spec.key, editor);
      this._rows.set(spec.key, { spec, widget, editor });
    } else {
      const fallback = document.createElement('div');
      fallback.className = 'pg-fallback';
      fallback.textContent = `无法渲染「${spec.label}」：控件 ${widget} 不可用`;
      fallback.title = `create('${widget}') 失败或未注册`;
      cell.append(fallback);
      this._rows.delete(spec.key);
    }

    row.append(label, cell);
    return row;
  }

  _patchRow(row, spec) {
    const label = row.querySelector('.pg-label');
    if (label) {
      const text = String(spec.label);
      if (label.textContent !== text) {
        label.textContent = text;
        label.title = text;
      }
    }
    row.setAttribute('aria-label', String(spec.label));
    const rec = this._rows.get(spec.key);
    if (rec) this._writeValue(rec);
  }

  _makeEditor(spec, widget) {
    if (!widget || !has(widget)) return null;
    const value = this._valueOf(spec);
    const opts = {
      spec,
      value,
      label: spec.label,
      ctx: this.opts.ctx,
      disabled: !!(spec.control && spec.control.disabled),
    };

    if (widget === 'Segmented') {
      opts.items = this._options(spec).map((it) => ({
        v: optionValue(it),
        t: optionText(it),
        disabled: !!(it && it.disabled),
      }));
    } else if (widget === 'Select') {
      opts.options = spec.options != null ? spec.options : [];
      opts.placeholder = spec.control && spec.control.placeholder;
    } else if (widget === 'Slider') {
      opts.showValue = spec.control && spec.control.showValue !== undefined
        ? !!spec.control.showValue : true;
      if (spec.fractionDigits !== undefined) opts.fractionDigits = spec.fractionDigits;
    } else if (widget === 'Vector3Field') {
      if (spec.min !== undefined) opts.min = spec.min;
      if (spec.max !== undefined) opts.max = spec.max;
      if (spec.step !== undefined) opts.step = spec.step;
    }

    let editor;
    try {
      editor = create(widget, opts);
    } catch (err) {
      return null;
    }
    if (!editor) return null;

    if (FULL_WIDTH.has(widget)) {
      editor.el.style.width = '100%';
      editor.el.style.display = 'block';
    }

    const relay = (kind) => (ev) => {
      // 子控件的事件在本层截住：对外只发一份带 key 的，避免同名事件重复
      ev.stopPropagation();
      this._onEditor(kind, spec, widget, ev.detail);
    };
    editor.on('input', relay('input'));
    editor.on('change', relay('change'));
    return editor;
  }

  _valueOf(spec) {
    if (Object.prototype.hasOwnProperty.call(this._values, spec.key)) {
      return this._values[spec.key];
    }
    return spec.def;
  }

  _writeValue(rec) {
    const value = this._valueOf(rec.spec);
    if (rec.editor && typeof rec.editor === 'object') {
      rec.editor.value = value;
    }
  }

  _onEditor(kind, spec, widget, detail) {
    const previous = this._values[spec.key];
    const value = detail ? detail.value : undefined;
    this._values[spec.key] = value;
    this.opts.value = this._values;

    const payload = {
      value,
      previous,
      key: spec.key,
      spec,
      widget,
      source: (detail && detail.source) || 'user',
      origin: (detail && detail.origin) || '',
    };
    if (detail && detail.axis) payload.axis = detail.axis;
    this.emit(kind, payload);
  }

  /* ── 更新 ─────────────────────────────────────────────────── */

  update() {
    const specs = this._specs();
    this._list.update(specs);

    // 已被删除的行：控件要主动释放（KeyedList 只负责移除 DOM）
    const alive = new Set(specs.map((s) => s.key));
    for (const [key, editor] of [...this._editors]) {
      if (alive.has(key)) continue;
      editor.dispose();
      this._editors.delete(key);
      this._rows.delete(key);
    }

    // 数值同步：结构没变时只写值，不重建
    for (const spec of specs) {
      const rec = this._rows.get(spec.key);
      if (rec) this._writeValue(rec);
    }

    const o = this.opts;
    this.opts.value = { ...this._values };
    if (o.label) this._box.setAttribute('aria-label', String(o.label));
    else this._box.setAttribute('aria-label', '属性');
  }

  get values() { return { ...this._values }; }

  /** 程序化写入一批值：不发事件 */
  setValues(patch = {}) {
    if (patch && typeof patch === 'object') Object.assign(this._values, patch);
    this.opts.value = this._values;
    this.update();
    return this;
  }

  getEditor(key) {
    return this._editors.get(key) || null;
  }

  dispose() {
    for (const editor of this._editors.values()) editor.dispose();
    this._editors.clear();
    this._rows.clear();
    this._list.dispose();
    super.dispose();
  }
}

define('PropertyGrid', PropertyGrid);
