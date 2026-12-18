---
name: build-hoperun-ws63
description: 在 Windows 下载或复用润和 WS63 工具链，准备构建环境并生成固件包；也用于只准备依赖或排查 GoldieOS WS63 编译失败。
---

# Hoperun WS63 单板构建

## 定位目标

目标固定为 `hoperun-app`，使用 GoldieOS WS63 后端、RISC-V 工具链和厂商签名工具。从用户指定路径或当前目录定位 unified-app，确认根 `CMakeLists.txt`、`skills/_shared/scripts/build.ps1` 与 `src/platforms/goldieos/targets/ws63`。不要把 skill 安装目录当成源码目录。共用资源随工程提供，不要求安装另一个 skill。

读取项目 README、[Hoperun 参考](../_shared/references/hoperun.md) 和[依赖参考](../_shared/references/dependencies.md)，只加载本目标内容。始终构建当前平台入口，不使用旧 GoldieOS demo presets。

## 执行

开发者可直接提出：“下载并准备润和工具链，暂不编译。” 对应 `PrepareOnly`；去掉该参数即继续编译。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File "<RepoRoot>/skills/_shared/scripts/build.ps1" -Target hoperun-app -RepoRoot "<RepoRoot>" -PrepareOnly
```

Windows x64、PowerShell 5.1+。默认优先复用已校验的工具缓存或清单归档。没有可用的本地来源和已配置的归档 URL 时，在线模式从 PartnerEcoDep 公开仓的固定 commit 按需下载编译器、链接器和签名器，核对版本和三个关键文件的 SHA-256 后缓存。

不自动查找仓内 `examples`。要复用旧工程工具，请传入 `-Ws63ExamplesRoot "<旧工程>/examples/goldieos"`。已有整理好的工具目录时可用 `-GoldieosToolsRoot`。应用始终使用当前工程源码。

内部 HTTPS 归档使用成对的 `Ws63ToolsUrl`、`Ws63ToolsSha256`；`Ws63ToolsRelativeRoot` 默认 `.`，无后缀下载地址可加 `Ws63ToolsArchiveName`。这些参数仅限本目标，与 `GoldieosToolsRoot`、`Ws63ExamplesRoot` 互斥。运行依赖由项目固定归档提供，不恢复旧 `BspRoot` 参数。

共用参数：`BuildRoot`、`CacheRoot`、`DependencyManifest`、`PrepareOnly`、`Offline`、`DownloadAttempts`、`DownloadTimeoutSeconds`。归档下载默认最多 3 次、每次超时 120 秒；Git 网络操作有限重试并配置低速超时，两者不是相同的总耗时保证。详细来源顺序、缓存与校验见参考文档。不自动升级工具版本或修改系统全局 PATH。

## 交付

默认产物 `build/skills/hoperun-app/out/unified_ai_hoperun.fwpkg`，需匹配单板厂商工具。准备成功写入 `dependency-result.json` 和 `dependencies.log`，记录实际来源、路径、哈希及固定 revision；仅准备时状态为 `prepared`、范围为 `toolchain`。编译成功才生成 `build-result.json`，关联准备回执并记录非空产物、大小和 SHA-256。

报告产物或准备回执绝对路径，区分工具准备、编译和功能验收，功能状态仍为 `not_run`。默认不烧写、不启动。无凭据仍可编译；真实对话使用 `LocalConfig` 或 `config/ws63.local.h`，不覆盖或提交真实凭据，不公开完整日志或签名下载地址，不为构建成功删功能或关闭 TLS 校验。
