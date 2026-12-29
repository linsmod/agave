/*!
 * color-picker.js · 颜色选择
 * ------------------------------------------------------------------
 * 两个入口：
 *   · 色板按钮 —— 左右/上下拖动扫色相（复用 core/behaviors/gestures.js），
 *     拖动过程发 input，松手/按键发 change；
 *   · hex 输入框 —— 回车/失焦提交，Esc 还原。
 *
 * 颜色在内部统一成"井号 + 6 位小写十六进制"；输入允许 3 位或 6 位写法。
 * 控件不认识"颜色用在哪"，只做值转换与事件。
 */

import { Control } from '../core/control.js';
import { define } from '../core/registry.js';
import { Gestures } from '../core/behaviors/gestures.js';

const STYLES = `
:host { display: inline-block; vertical-align: middle; }
.cp { display: inline-flex; align-items: center; gap: 6px; }

.cp-sw {
  flex: 0 0 auto; width: var(--wb-ctl-h); height: var(--wb-ctl-h);
  margin: 0; padding: 0; cursor: ew-resize; touch-action: none;
  border: 1px solid var(--wb-line-2); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2);
  box-shadow: inset 0 0 0 1px color-mix(in srgb, var(--wb-bg-0) 55%, transparent);
}
.cp-sw:disabled { opacity: .45; cursor: not-allowed; }

.cp-hex {
  width: 78px; height: var(--wb-ctl-h); margin: 0; padding: 0 8px;
  border: 1px solid var(--wb-line); border-radius: var(--wb-r-m);
  background: var(--wb-bg-2); color: var(--wb-txt);
  font: inherit; font-size: var(--wb-fs-xs); font-family: var(--wb-mono);
  text-transform: lowercase;
  transition: border-color .12s;
}
.cp-hex:hover { border-color: var(--wb-line-2); }
.cp-hex:focus { border-color: var(--wb-accent-line); }
.cp-hex:disabled { opacity: .5; cursor: not-allowed; }
`;

const WHITE = 'rgb(255,255,255)';

function clamp01(n) { return Math.max(0, Math.min(1, n)); }

function parseHex(text) {
  const s = String(text == null ? '' : text).trim().replace(/^#/, '');
  if (!/^([0-9a-f]{3}|[0-9a-f]{6})$/i.test(s)) return null;
  const full = s.length === 3 ? s.split('').map((c) => c + c).join('') : s;
  return {
    r: parseInt(full.slice(0, 2), 16),
    g: parseInt(full.slice(2, 4), 16),
    b: parseInt(full.slice(4, 6), 16),
  };
}

function parseColor(v) {
  if (typeof v === 'string') {
    const hex = parseHex(v);
    if (hex) return hex;
    const m = v.match(/^rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)/i);
    if (m) {
      return {
        r: Math.min(255, Number(m[1])),
        g: Math.min(255, Number(m[2])),
        b: Math.min(255, Number(m[3])),
      };
    }
  }
  return parseHex(WHITE);
}

const hex2 = (n) => Math.max(0, Math.min(255, Math.round(n))).toString(16).padStart(2, '0');

function toHex({ r, g, b }) {
  return `#${hex2(r)}${hex2(g)}${hex2(b)}`;
}

function rgbToHsl({ r, g, b }) {
  const R = r / 255;
  const G = g / 255;
  const B = b / 255;
  const max = Math.max(R, G, B);
  const min = Math.min(R, G, B);
  const l = (max + min) / 2;
  if (max === min) return { h: 0, s: 0, l };
  const d = max - min;
  const s = l > 0.5 ? d / (2 - max - min) : d / (max + min);
  let h;
  if (max === R) h = ((G - B) / d + (G < B ? 6 : 0)) / 6;
  else if (max === G) h = ((B - R) / d + 2) / 6;
  else h = ((R - G) / d + 4) / 6;
  return { h: h * 360, s, l };
}

function hslToRgb({ h, s, l }) {
  const H = ((h % 360) + 360) % 360 / 360;
  if (s === 0) {
    const v = Math.round(l * 255);
    return { r: v, g: v, b: v };
  }
  const q = l < 0.5 ? l * (1 + s) : l + s - l * s;
  const p = 2 * l - q;
  const hue = (t) => {
    let T = t;
    if (T < 0) T += 1;
    if (T > 1) T -= 1;
    if (T < 1 / 6) return p + (q - p) * 6 * T;
    if (T < 1 / 2) return q;
    if (T < 2 / 3) return p + (q - p) * (2 / 3 - T) * 6;
    return p;
  };
  return {
    r: Math.round(hue(H + 1 / 3) * 255),
    g: Math.round(hue(H) * 255),
    b: Math.round(hue(H - 1 / 3) * 255),
  };
}

export class ColorPicker extends Control {
  static styles = [STYLES];

  build() {
    const wrap = document.createElement('div');
    wrap.className = 'cp';

    const sw = document.createElement('button');
    sw.type = 'button';
    sw.className = 'cp-sw';
    sw.setAttribute('aria-label', '色板：拖动或方向键调整色相');

    const hex = document.createElement('input');
    hex.type = 'text';
    hex.className = 'cp-hex';
    hex.maxLength = 7;
    hex.autocomplete = 'off';
    hex.spellcheck = false;
    hex.setAttribute('aria-label', '十六进制颜色');

    wrap.append(sw, hex);
    this.shadow.append(wrap);

    this._sw = sw;
    this._hex = hex;
    this._editing = false;
    this._rgb = parseColor(this.opts.value != null ? this.opts.value : WHITE);
    this._hsl = rgbToHsl(this._rgb);
    this._committed = toHex(this._rgb);
    this._current = this._committed;
    this.opts.value = this._committed;

    const sig = this._ac.signal;

    hex.addEventListener('focus', () => { this._editing = true; }, { signal: sig });
    hex.addEventListener('blur', () => {
      this._editing = false;
      this._commitText('blur');
    }, { signal: sig });

    hex.addEventListener('input', () => {
      const c = parseHex(hex.value);
      if (!c) return;
      this._emitInput(toHex(c), 'type');
    }, { signal: sig });

    hex.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        this._commitText('key');
        hex.select();
      } else if (ev.key === 'Escape') {
        ev.preventDefault();
        this._editing = false;
        this._current = this._committed;
        this.opts.value = this._committed;
        this._setFromHex(this._committed);
        this._paint();
        this.emit('action', { action: 'revert' });
      }
    }, { signal: sig });

    // 拖动只改色相：这是最常用、也最容易用一维手势表达的通道
    this.use(Gestures, {
      el: sw,
      get: () => this._hsl.h,
      step: () => 1,
      min: () => 0,
      max: () => 359,
      keys: 'both',
      resetValue: () => this._hsl.h,
      enabled: () => !this.opts.disabled,
      onInput: (h, meta) => this._applyHue(h, meta, false),
      onCommit: (h, meta) => this._applyHue(h, meta, true),
    });

    this.update();
  }

  _setFromHex(hexText) {
    const rgb = parseColor(hexText);
    if (!rgb) return null;
    this._rgb = rgb;
    this._hsl = rgbToHsl(rgb);
    return toHex(rgb);
  }

  _paint() {
    const hex = this._current;
    this._sw.style.background = hex;
    if (!this._editing && this._hex.value !== hex) this._hex.value = hex;
    this._sw.setAttribute('aria-valuetext', hex);
    this._sw.title = hex;
  }

  _emitInput(hex, origin) {
    const prev = this._committed;
    this._current = hex;
    this.opts.value = hex;
    this._paint();
    this.emit('input', {
      value: hex, previous: prev, source: 'user', origin,
    });
  }

  _applyHue(h, meta, commit) {
    const prev = this._committed;
    const rgb = hslToRgb({ h, s: this._hsl.s, l: this._hsl.l });
    const hex = toHex(rgb);
    this._rgb = rgb;
    this._hsl = rgbToHsl(rgb);
    this._current = hex;
    this.opts.value = hex;
    this._paint();

    const origin = meta && meta.origin ? meta.origin : 'drag';
    if (!commit) {
      this.emit('input', { value: hex, previous: prev, source: 'user', origin });
      return;
    }
    this._committed = hex;
    if (hex !== prev) {
      this.emit('change', { value: hex, previous: prev, source: 'user', origin });
    }
  }

  _commitText(origin) {
    const prev = this._committed;
    const hex = this._setFromHex(this._hex.value);
    if (!hex) {
      this._hex.value = prev;
      this._current = prev;
      this._paint();
      return;
    }
    this._current = hex;
    this._committed = hex;
    this.opts.value = hex;
    this._paint();
    if (hex !== prev) {
      this.emit('change', { value: hex, previous: prev, source: 'user', origin });
    }
  }

  update() {
    const o = this.opts;

    this._sw.disabled = !!o.disabled;
    this._hex.disabled = !!o.disabled;

    if (o.width != null) {
      this.el.style.width = typeof o.width === 'number' ? `${o.width}px` : String(o.width);
    }

    // 程序化赋值：归一成 hex，同步两个入口，不发事件
    if (!this._editing && o.value != null) {
      const hex = this._setFromHex(o.value);
      if (hex) {
        this._committed = hex;
        this._current = hex;
      }
    }
    this._paint();
  }
}

define('ColorPicker', ColorPicker);
