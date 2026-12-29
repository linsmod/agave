# app_host SDK（本机 npm 包）计划

最后核对：2026-12-29（S1–S6 已落地，验收见 §4）

目标：把 app_host 运行时（`agave_app.exe` + DLL + `agave\` 资源）发布成本机 npm 包
`sdk/agave-app-host`，让仓库外应用用 npm 方式集成与调试，不再引用仓库 `examples\` 或
`build-zig-native\` 里的项目级产物。命令面统一收敛到 npm，repo 内与应用内各自只留少量语义化命令。

不是现状（现状见 §1）；落地后现状写入 `docs/arch-app-host-api.md` 与
`docs/dev-app-host-new-app.md`，本文只保留计划/验收记录。

## 1. 背景（实施前现状）

- app_host 运行时只存在于仓库构建目录（`build-zig-native\agave_app.exe` /
  `build-zig-release\dist`），应用开发要引用 `examples\` 或直接敲仓库产物路径。
- 发布靠各应用自己的 `publish.ps1`/`run_demo.ps1`（hikLanPreview/dyTest）或手工拷贝；
  file-manager 还没有发布目录。`tools\build_dist.ps1` + `deploy_dist.ps1` 只服务
  Argus（默认目标 `H:\迅雷下载\山寨版Argus-win32-x64 (1)`），且明确不拷贝 `resources\app`。
- 默认字体随 `build_dist` 打 `agave\fonts\`（NotoSansSC Regular/Bold 约 21 MB），
  是否改由 OS 默认字体另行变更（见 §6 遗留）。

## 2. 命令面（收敛后）

### repo 内（根 `package.json`，`private: true`）

| 命令 | 语义 | 实现 |
|---|---|---|
| `npm run build` | Release 编译并刷新 SDK 包目录 `sdk\agave-app-host\dist\win32-x64\` | `tools\build_sdk_package.ps1`（内部复用 `build_project.ps1 -BuildType Release` + `build_dist.ps1 -SkipBuild`） |
| `npm run link` | 把 SDK 包挂到全局（软链到包目录，仓库重刷后应用立即生效） | `npm link ./sdk/agave-app-host` |
| `npm run package` | 打冻结 tarball 到 `build-zig-release\npm\` | `npm pack ./sdk/agave-app-host --pack-destination build-zig-release/npm` |
| `npm test` | SDK 端到端：外部临时应用走 CLI dev 自检 + `pack` 安装目录可运行 | `tools\run_app_host_sdk_tests.ps1` |

### repo 外应用项目

| 命令 | 语义 |
|---|---|
| `npm link agave-app-host`（或 `npm install -D file:<仓库>\sdk\agave-app-host`） | 首次接入，项目内拿到软链 SDK；不依赖压缩包 |
| `npm run dev` → `agave-app .` | 开发运行（项目锁定版本） |
| `npm run package` → `agave-app pack --out <dir> --name <Name>` | 组装 E 盘等安装目录（宿主运行时 + `resources\app`，exe 改名） |
| `npx agave-app ...` | 临时加参数/查 `--help`/`--version` |

`agave-app` CLI：

- `agave-app [appDir] [args...]`：spawn 包内 `dist\<platform>-<arch>\agave_app.exe`，cwd 继承，
  透传参数与退出码；缺省 appDir 由宿主从 cwd 发现。
- `agave-app pack --out <dir> [--name <Name>] [--app <dir>]`：
  - 要求应用目录有 `app.manifest.json`（或 `package.json#appHost`）；
  - 目标目录不存在则创建；运行时文件（exe 改名 `<Name>.exe`、DLL、`agave\`）覆盖，
    `resources\app\` 整目录替换；安装目录里其它文件（如 `config.json`、`logs\`）保留；
  - 应用打包过滤：排除 `package.json`、`package-lock.json`、`preload.js`、`node_modules`、
    `.git`；manifest 无 `main` 时排除 `main.js`（旧 Electron 入口不进发布包）。
- 包入口 `require('agave-app-host')` 返回当前平台宿主 exe 绝对路径（仿 `require('electron')`）。

## 3. 包结构

```text
sdk/agave-app-host/
├─ package.json      # name: agave-app-host, bin: { agave-app: cli.js }, main: index.js, os/cpu 限制
├─ index.js          # 返回宿主 exe 绝对路径
├─ cli.js            # run / pack / --help / --version
├─ README.md
└─ dist/             # 构建产物（gitignore，由 npm run build 刷新）
   └─ win32-x64/
      ├─ agave_app.exe, libagave.dll, antjsb.dll
      └─ agave/      # prelude.js, polyfills.js, app_runtime/, fonts/
```

## 4. 实施步骤与验收

| 步骤 | 内容 | 验收 |
|---|---|---|
| S1 ✅ | 写 `docs/plan-app-host-sdk.md`；根 `package.json` 四条脚本 | 命令面与本文一致 |
| S2 ✅ | `sdk/agave-app-host/`：`package.json` / `index.js` / `cli.js` / `README.md` | `node sdk\agave-app-host\cli.js --version` → `0.1.0`；`require('./sdk/agave-app-host')` 返回存在的 exe 路径 |
| S3 ✅ | `tools/build_sdk_package.ps1` 刷新 SDK dist；`.gitignore` 忽略 `node_modules/` 与 `sdk/agave-app-host/dist/` | `npm run build` → `sdk ok`（42,622,365 bytes）；`npm run package` → `build-zig-release\npm\agave-app-host-0.1.0.tgz` |
| S4 ✅ | `tools/run_app_host_sdk_tests.ps1`：临时目录复制 file-manager 应用，经 CLI `--selftest` 跑通；`pack` 出安装目录并验证文件/过滤/保留文件/可运行自检 | `npm test` → `SDK=PASS (8/8)`（dev 15/15、packed exe 15/15） |
| S5 ✅ | 用全局 `npm run link` 后的 `agave-app pack` 把 file-manager 部署到 `E:\file-manager_INSTALLED` 并从该目录自检 | `E:\file-manager_INSTALLED\FileManager.exe` 自检 `15/15 ok=True root=picked` |
| S6 ✅ | 文档收尾：`dev-app-host-new-app.md` 改为 npm 包开发/发布流程；`docs/README.md` 加本文索引 | 文档与命令一致 |

## 5. 非目标

- 不改宿主 manifest/启动发现规则与 App Realm 架构；JS 只做启动器与打包器。
- 不做 Electron 式 postinstall 联网下载二进制；包内直接带 `win32-x64`。
- 应用身份仍由应用 manifest 决定，exe 名由 `pack --name` 显式给出。
- 仓库 `examples/` 继续作为测试夹具直接跑 `build-zig-native\agave_app.exe`，不经过 npm 包。

## 6. 遗留

- 内置字体（`agave\fonts\NotoSansSC-*.ttf`，约 21 MB）：目标是由 OS 默认字体承担、
  框架不自带；需要改 `Settings.cpp` 默认字体族、`FontCachePS.cpp` 的
  `preferredCjkFamily()` / `getLastResortFallbackFont()` 并清理 CMake/dist 的字体拷贝，
  本次 SDK 先跟随 `build_dist` 现状携带，字体变更单独排期。
- 多平台/多架构分发（当前仅 `win32-x64`）。
- `index.d.ts`（`window.host` 类型）与 `agave-app init` 模板可后续补。