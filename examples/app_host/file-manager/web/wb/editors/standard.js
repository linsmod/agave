/*!
 * standard.js · L5 标准编辑器聚合
 * ------------------------------------------------------------------
 * 全库**唯一**允许 import 叶子控件的地方（只为副作用：控件在自身模块求值期
 * define() 自己）。容器（PropertyGrid / TreeView / Studio）只 create(type)，
 * 永远不会 import 具体控件 —— 这是依赖图不成环的前提。
 *
 * 应用侧想"注册全部标准控件"，import 这一个文件即可：
 *   import { STANDARD_CONTROLS } from './wb/editors/standard.js';
 */

import '../controls/button.js';
import '../controls/icon-button.js';
import '../controls/toggle-button.js';
import '../controls/number-box.js';
import '../controls/slider.js';
import '../controls/checkbox.js';
import '../controls/switch.js';
import '../controls/select.js';
import '../controls/text-input.js';
import '../controls/color-picker.js';
import '../controls/tooltip.js';
import '../controls/panel.js';
import '../controls/accordion.js';
import '../controls/tabs.js';
import '../controls/widescreen.js';
import '../controls/segmented.js';
import '../controls/split-pane.js';
import '../controls/collapsible-split.js';
import '../controls/status-bar.js';
import '../controls/modal.js';
import '../controls/context-menu.js';
import '../controls/notice.js';
import '../controls/search-box.js';
import '../controls/menu-bar.js';
import '../controls/breadcrumb.js';
import '../controls/progress-bar.js';
import '../controls/resize-handle.js';
import '../controls/empty-state.js';

// M2 复合控件：自身不 import 具体控件，只走注册表；但它们的注册键要在这里
// 一起登记，应用侧 import 一个 standard.js 才能让 PropertyGrid 找到编辑器。
import '../composite/property-grid.js';
import '../composite/tree-view.js';
import '../composite/list-view.js';
import '../composite/vector3-field.js';
import '../composite/asset-grid.js';

import { list } from '../core/registry.js';

/** 已注册的标准控件键（M2 追加复合控件） */
export const STANDARD_CONTROLS = Object.freeze([
  'Button',
  'IconButton',
  'ToggleButton',
  'NumberBox',
  'Slider',
  'Checkbox',
  'Switch',
  'Select',
  'TextInput',
  'ColorPicker',
  'Tooltip',
  'Panel',
  'Accordion',
  'Tabs',
  'WideScreen',
  'Segmented',
  'SplitPane',
  'StatusBar',
  'Modal',
  'ContextMenu',
  'Notice',
  'SearchBox',
  'MenuBar',
  'Breadcrumb',
  'ProgressBar',
  'ResizeHandle',
  'EmptyState',
  'PropertyGrid',
  'TreeView',
  'ListView',
  'Vector3Field',
  'AssetGrid',
]);

/** M2 复合控件键（供 demo 只演示复合层时筛选） */
export const COMPOSITE_CONTROLS = Object.freeze([
  'PropertyGrid',
  'TreeView',
  'ListView',
  'Vector3Field',
  'AssetGrid',
]);

/** 运行期实际注册表里的名字，用于自检/演示 */
export const registeredControls = () => list().map((meta) => meta.name);
