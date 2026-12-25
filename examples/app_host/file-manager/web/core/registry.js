/*!
 * registry.js · L1 控件注册表（晚绑定）
 * ------------------------------------------------------------------
 * 这张表**不认识任何具体控件**：控件文件在自身模块求值期 define() 自己，
 * 容器只 create(type, opts)。依赖图因此永远指向"注册表"这一个点，
 * 而不是"基类认识子类"的那条边 —— 后者必然成环。
 *
 * 注意：注册键是类名字符串，不是标签名；本库不建 customElements。
 */

/** name -> { Ctor, meta } */
const table = new Map();
/** type -> name（别名只做转接，不复制注册项） */
const aliases = new Map();

export function define(name, Ctor, meta = {}) {
  if (!name || typeof Ctor !== 'function') throw new TypeError('[WB] define(name, Ctor)');
  if (table.has(name)) throw new Error(`[WB] 控件重名: ${name}`);
  table.set(name, { Ctor, meta: { name, ...meta } });
  return Ctor;
}

export function alias(type, name) {
  if (!type || !name) throw new TypeError('[WB] alias(type, name)');
  if (aliases.has(type) && aliases.get(type) !== name) {
    throw new Error(`[WB] 别名冲突: ${type}`);
  }
  aliases.set(type, name);
}

export function resolve(key) {
  const name = table.has(key) ? key : aliases.get(key);
  const hit = name && table.get(name);
  if (!hit) throw new Error(`[WB] 未注册控件: ${key}`);
  return hit;
}

export const create = (key, opts) => new (resolve(key).Ctor)(opts);
export const has = (key) => table.has(key) || aliases.has(key);
export const list = () => [...table.values()].map((e) => e.meta);

/** 仅调试/演示用：清空注册表。正常运行期不要调，会让已创建的控件失去登记 */
export function reset() {
  table.clear();
  aliases.clear();
}
