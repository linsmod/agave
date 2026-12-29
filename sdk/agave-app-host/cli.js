#!/usr/bin/env node
'use strict';

const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');
const pkg = require('./package.json');
const exePath = require('./index.js');

function usage() {
  process.stdout.write(
`agave-app ${pkg.version} — agave app_host SDK

Usage:
  agave-app [appDir] [args...]        Run the app in development (default appDir: cwd)
  agave-app pack --out <dir> [--name <Name>] [--app <dir>]
                                      Build an install directory (host runtime + resources\\app)
  agave-app --version | --help

Options for pack:
  --out <dir>    Target install directory (required; created if missing)
  --name <Name>  Application executable name, e.g. FileManager -> FileManager.exe
                 (default: derived from manifest name)
  --app <dir>    Application directory (default: cwd; must contain app.manifest.json)
`);
}

function fail(message) {
  process.stderr.write(`agave-app: ${message}\n`);
  process.exit(1);
}

function ensureRuntime() {
  if (!fs.existsSync(exePath)) {
    fail(`host runtime not found: ${exePath}\nRun "npm run build" in the agave repository first.`);
  }
}

function runHost(args) {
  ensureRuntime();
  const res = spawnSync(exePath, args, { stdio: 'inherit' });
  if (res.error) fail(`failed to launch ${exePath}: ${res.error.message}`);
  if (typeof res.status === 'number') process.exit(res.status);
  process.exit(1);
}

function readManifest(appDir) {
  const manifestPath = path.join(appDir, 'app.manifest.json');
  if (fs.existsSync(manifestPath)) {
    try {
      return { manifest: JSON.parse(fs.readFileSync(manifestPath, 'utf8')), file: manifestPath };
    } catch (err) {
      fail(`invalid app.manifest.json (${manifestPath}): ${err.message}`);
    }
  }
  const pkgPath = path.join(appDir, 'package.json');
  if (fs.existsSync(pkgPath)) {
    try {
      const p = JSON.parse(fs.readFileSync(pkgPath, 'utf8'));
      if (p && typeof p.appHost === 'object' && p.appHost !== null) {
        return { manifest: Object.assign({}, p.appHost, { name: p.appHost.name || p.name }), file: pkgPath };
      }
    } catch (err) {
      fail(`invalid package.json (${pkgPath}): ${err.message}`);
    }
  }
  fail(`no app.manifest.json (or package.json#appHost) found in ${appDir}`);
}

function sanitizeName(name) {
  const cleaned = String(name || '').replace(/[\\/:*?"<>|]/g, '').trim();
  if (!cleaned) return '';
  return /\.exe$/i.test(cleaned) ? cleaned.slice(0, -4) : cleaned;
}

function copyRuntime(outDir, exeName) {
  const distDir = path.dirname(exePath);
  const agaveSrc = path.join(distDir, 'agave');
  if (!fs.existsSync(agaveSrc)) {
    fail(`host runtime is incomplete (missing ${agaveSrc}); run "npm run build" in the agave repository.`);
  }
  try {
    fs.mkdirSync(outDir, { recursive: true });
    fs.copyFileSync(exePath, path.join(outDir, exeName));
    for (const name of ['libagave.dll', 'antjsb.dll']) {
      const src = path.join(distDir, name);
      if (!fs.existsSync(src)) fail(`host runtime is incomplete (missing ${src})`);
      fs.copyFileSync(src, path.join(outDir, name));
    }
    const agaveDst = path.join(outDir, 'agave');
    fs.rmSync(agaveDst, { recursive: true, force: true });
    fs.cpSync(agaveSrc, agaveDst, { recursive: true });
  } catch (err) {
    if (err && (err.code === 'EBUSY' || err.code === 'EPERM' || err.code === 'EACCES')) {
      fail(`cannot overwrite runtime in ${outDir} (a running app may lock it): ${err.message}`);
    }
    throw err;
  }
}

function packApp(opts) {
  if (!opts.out) fail('pack requires --out <dir>');
  const outDir = path.resolve(opts.out);
  const appDir = path.resolve(opts.app || process.cwd());
  if (!fs.existsSync(appDir) || !fs.statSync(appDir).isDirectory()) {
    fail(`app directory not found: ${appDir}`);
  }
  ensureRuntime();
  const { manifest } = readManifest(appDir);
  const name = sanitizeName(opts.name || manifest.name);
  if (!name) fail('cannot determine executable name; pass --name <Name>');
  const hasMain = typeof manifest.main === 'string' && manifest.main.length > 0;

  const exeName = process.platform === 'win32' ? `${name}.exe` : name;
  copyRuntime(outDir, exeName);

  const resourcesApp = path.join(outDir, 'resources', 'app');
  const excludedTop = new Set([
    'node_modules', '.git', '.gitignore', '.gitattributes',
    'package.json', 'package-lock.json', 'yarn.lock', 'pnpm-lock.yaml',
    'preload.js',
  ]);
  if (!hasMain) excludedTop.add('main.js');

  try {
    fs.rmSync(resourcesApp, { recursive: true, force: true });
    fs.mkdirSync(path.dirname(resourcesApp), { recursive: true });
    fs.cpSync(appDir, resourcesApp, {
      recursive: true,
      filter(src) {
        const rel = path.relative(appDir, src);
        if (!rel) return true;
        const top = rel.split(path.sep)[0];
        return !excludedTop.has(top);
      },
    });
  } catch (err) {
    fail(`failed to copy app resources into ${resourcesApp}: ${err.message}`);
  }

  process.stdout.write(
`packed app: ${manifest.name || name} (${manifest.version || '0.0.0'})\n` +
`  exe       : ${path.join(outDir, exeName)}\n` +
`  resources : ${resourcesApp}\n`);
}

function pack(args) {
  const opts = { out: null, name: null, app: null };
  for (let i = 0; i < args.length; i++) {
    const a = args[i];
    if (a === '--help' || a === '-h') {
      usage();
      return;
    }
    if (a === '--out' || a === '--name' || a === '--app') {
      if (i + 1 >= args.length) fail(`${a} requires a value`);
      opts[a.slice(2)] = args[++i];
      continue;
    }
    fail(`unknown pack option: ${a} (try "agave-app pack --help")`);
  }
  packApp(opts);
}

const argv = process.argv.slice(2);
if (argv[0] === '--version' || argv[0] === '-v') {
  process.stdout.write(`${pkg.version}\n`);
} else if (argv[0] === '--help' || argv[0] === '-h') {
  usage();
} else if (argv[0] === 'pack') {
  pack(argv.slice(1));
} else {
  runHost(argv);
}