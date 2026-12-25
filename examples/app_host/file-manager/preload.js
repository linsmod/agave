/* app_host 本地文件管理器示例：preload 桥。
 * view_bridge.js 在本文件之前注入；页面只看到 hostFs / hostWindow，不暴露 Electron 品牌 API。 */
'use strict';

var electron = require('electron');
var ipcRenderer = electron.ipcRenderer;
var contextBridge = electron.contextBridge;

var hostFs = {
  init: function () {
    return ipcRenderer.invoke('fm:init');
  },
  list: function (rel) {
    return ipcRenderer.invoke('fm:list', rel == null ? '' : String(rel));
  },
  mkdir: function (relDir, name) {
    return ipcRenderer.invoke('fm:mkdir', relDir == null ? '' : String(relDir), name);
  },
  createFile: function (relDir, name) {
    return ipcRenderer.invoke('fm:createFile', relDir == null ? '' : String(relDir), name);
  },
  rename: function (rel, newName) {
    return ipcRenderer.invoke('fm:rename', rel == null ? '' : String(rel), newName);
  },
  remove: function (rels) {
    return ipcRenderer.invoke('fm:remove', rels);
  },
  copy: function (rels, targetRel) {
    return ipcRenderer.invoke('fm:copy', rels, targetRel == null ? '' : String(targetRel));
  },
  move: function (rels, targetRel) {
    return ipcRenderer.invoke('fm:move', rels, targetRel == null ? '' : String(targetRel));
  },
  report: function (data) {
    return ipcRenderer.invoke('fm:report', data);
  },
  diag: function (text) {
    return ipcRenderer.invoke('fm:diag', text == null ? '' : String(text));
  },
};

var hostWindow = {
  minimize: function () {
    return ipcRenderer.invoke('fm:window', 'minimize');
  },
  toggleMaximize: function () {
    return ipcRenderer.invoke('fm:window', 'toggleMaximize');
  },
  close: function () {
    return ipcRenderer.invoke('fm:window', 'close');
  },
  state: function () {
    return ipcRenderer.invoke('fm:window', 'state');
  },
};

contextBridge.exposeInMainWorld('hostFs', hostFs);
contextBridge.exposeInMainWorld('hostWindow', hostWindow);