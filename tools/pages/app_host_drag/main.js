'use strict';

var electron = require('electron');
var app = electron.app;
var BrowserWindow = electron.BrowserWindow;

app.whenReady().then(function () {
  var win = new BrowserWindow({
    width: 500,
    height: 320,
    frame: false,
    show: true,
    title: 'agave-drag-fixture',
    webPreferences: { preload: __dirname + '/preload.js' }
  });

  win.loadFile(__dirname + '/index.html');
});