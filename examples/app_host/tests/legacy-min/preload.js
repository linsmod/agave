'use strict';

var electron = require('electron');
var contextBridge = electron.contextBridge;
var ipcRenderer = electron.ipcRenderer;

contextBridge.exposeInMainWorld('legacyFixture', {
  report: function (data) { return ipcRenderer.invoke('legacy:report', data); },
});