/*!
 * sheet.js · L1 按类共享的构造式样式表
 * ------------------------------------------------------------------
 * 每个控件实例都往 shadow 里塞一份 <style> 的代价是解析 + 内存双份开销。
 * adoptedStyleSheets 允许同一个 CSSStyleSheet 被多实例共享，
 * 所以这里以 **css 文本为键** 缓存，而不是以类为键：
 * 继承链合并后文本相同的两个类（例如子类没写任何样式）自然共用一张表。
 *
 * 不支持 adoptedStyleSheets 的环境返回 null，由 Control 退化为每实例 <style>。
 */

const SHEETS = new Map();

export function sheetFor(css) {
  if (typeof Document === 'undefined' || !('adoptedStyleSheets' in Document.prototype)) return null;
  let s = SHEETS.get(css);
  if (!s) {
    s = new CSSStyleSheet();
    s.replaceSync(css);
    SHEETS.set(css, s);
  }
  return s;
}

/** 压掉换行与多余空白：让"同一段样式"在缓存键上真的相等 */
export const shorten = (css) => String(css).replace(/\s+/g, ' ').trim();

/** 仅测试/热重载用：丢弃已缓存的样式表 */
export function clearSheets() {
  SHEETS.clear();
}
