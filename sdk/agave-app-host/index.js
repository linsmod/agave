'use strict';

// Returns the absolute path of the app_host executable bundled in this package.
// Usage mirrors `require('electron')`: const exe = require('agave-app-host');
const path = require('path');

const platformDir = `${process.platform}-${process.arch}`;
const exeName = process.platform === 'win32' ? 'agave_app.exe' : 'agave_app';

module.exports = path.join(__dirname, 'dist', platformDir, exeName);