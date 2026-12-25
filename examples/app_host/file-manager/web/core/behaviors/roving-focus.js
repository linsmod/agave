/*!
 * roving-focus.js · L2 能力：单一 tabindex 的方向键导航
 * ------------------------------------------------------------------
 * 消费者（≥2）：Tabs、Segmented、ContextMenu。复合控件如果给每个子项都
 * tabindex="0"，Tab 键会被十几个子项截胡；roving 只让"当前项"进 Tab 序列，
 * 其余项用方向键到达。
 *
 * 行为只改 tabindex 与焦点，不读控件数据、不发事件：选中语义由控件在
 * onChange 里决定（Tabs 跟焦点激活，ContextMenu 只移焦点）。
 */

export const RovingFocus = { attach };

/**
 * @param {object} ctl 控件（用它的 _ac.signal 收口监听）
 * @param {object} opts
 * @param {Element} [opts.container] 监听 keydown 的容器，缺省 ctl.el
 * @param {() => Element[]} opts.getItems 当前项（顺序即视觉顺序）
 * @param {'horizontal'|'vertical'|'both'} [opts.orientation]
 * @param {boolean} [opts.wrap] 首尾是否循环，默认 true
 * @param {(index:number, el:Element, ev:KeyboardEvent)=>void} [opts.onChange]
 * @param {() => boolean} [opts.enabled]
 */
export function attach(ctl, opts = {}) {
  const container = opts.container || (ctl && ctl.el);
  if (!container) throw new TypeError('[WB] RovingFocus.attach 需要一个容器');

  const getItems = typeof opts.getItems === 'function' ? opts.getItems : () => [];
  const orientation = opts.orientation || 'horizontal';
  const wrap = opts.wrap !== false;
  const onChange = typeof opts.onChange === 'function' ? opts.onChange : null;
  const enabled = typeof opts.enabled === 'function' ? opts.enabled : () => true;
  const signal = ctl && ctl._ac ? ctl._ac.signal : undefined;

  let index = 0;

  const items = () => getItems().filter((el) => el && !el.disabled);

  /** 只把 tabindex 0 给当前项，其余 -1 */
  function paint() {
    const list = items();
    if (!list.length) return;
    if (index < 0) index = 0;
    if (index >= list.length) index = list.length - 1;
    list.forEach((el, i) => { el.tabIndex = i === index ? 0 : -1; });
  }

  function focusAt(i, ev) {
    const list = items();
    if (!list.length) return;
    const n = list.length;
    const next = wrap ? ((i % n) + n) % n : Math.max(0, Math.min(n - 1, i));
    index = next;
    paint();
    const el = list[next];
    if (el && typeof el.focus === 'function') el.focus();
    if (onChange) onChange(next, el, ev);
  }

  /** 焦点可能被别处挪走（点击），用真实焦点反推当前项 */
  function currentIndex() {
    const list = items();
    const root = container.getRootNode ? container.getRootNode() : null;
    const active = (root && root.activeElement) || document.activeElement;
    const at = list.indexOf(active);
    if (at >= 0) index = at;
    return index;
  }

  container.addEventListener('keydown', (ev) => {
    if (!enabled() || ev.isComposing) return;
    const list = items();
    if (!list.length) return;

    const horiz = orientation === 'horizontal' || orientation === 'both';
    const vert = orientation === 'vertical' || orientation === 'both';
    const key = ev.key;
    let delta = 0;
    let target = null;

    if ((horiz && key === 'ArrowRight') || (vert && key === 'ArrowDown')) delta = 1;
    else if ((horiz && key === 'ArrowLeft') || (vert && key === 'ArrowUp')) delta = -1;
    else if (key === 'Home') target = 0;
    else if (key === 'End') target = list.length - 1;
    else return;

    ev.preventDefault();
    if (target != null) focusAt(target, ev);
    else focusAt(currentIndex() + delta, ev);
  }, { signal });

  return {
    sync: paint,
    focus(i) { focusAt(i, null); },
    get index() { return currentIndex(); },
    set index(v) { index = v; paint(); },
  };
}
