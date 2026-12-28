'use strict';

/* M0 legacy fixture: uses the old Electron-compatible surface as-is
 * (package.json main + preload + contextBridge + ipcMain.handle). */

var electron = require('electron');
var app = electron.app;
var BrowserWindow = electron.BrowserWindow;
var ipcMain = electron.ipcMain;
var fs = require('fs');
var path = require('path');

var win = null;

ipcMain.handle('legacy:report', function (event, data) {
  var out = process.env.AGAVE_LEGACY_REPORT;
  if (out) fs.writeFileSync(out, JSON.stringify(data, null, 2));
  setTimeout(function () {
    try { if (win && !win.isDestroyed()) win.close(); } catch (err) {}
  }, 150);
  return { ok: true };
});

app.whenReady().then(function () {
  win = new BrowserWindow({
    width: 480,
    height: 320,
    title: 'legacy-min',
    webPreferences: {
      preload: path.join(__dirname, 'preload.js'),
    },
  });
  win.loadFile(path.join(__dirname, 'index.html'));
});