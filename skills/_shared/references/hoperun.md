# Hoperun 独立工程构建

单板入口 `src/platforms/goldieos/targets/ws63`，模拟器入口 `src/platforms/goldieos/targets/windows`。两者都从当前工程构建，运行依赖由 CMake 校验并解压 `third_party/goldieos/runtime.tar.gz`。无需检出旧示例工程。运行包边界见[运行包说明](../../../third_party/goldieos/README.md)。

## 开发者入口

可以直接提出：“下载并准备润和工具链，暂不编译。” 对应：

```powershell
& "<repo>/skills/_shared/scripts/build.ps1" -Target hoperun-app -RepoRoot "<repo>" -PrepareOnly
```

去掉 `PrepareOnly` 即继续生成 `build/skills/hoperun-app/out/unified_ai_hoperun.fwpkg`。模拟器使用 `-Target hoperun-win`，生成 `build/skills/hoperun-win/unified_ai_simulator.exe`。四个构建入口共用准备引擎，开发者不需要手工逐项下载、解压和拼接命令。

## WS63 工具来源

默认不扫描仓内 `examples`。使用随工程提供的清单且未指定来源时，脚本按以下顺序选择工具。

1. 优先复用与清单版本匹配的规范化工具缓存。
2. 有完整的归档解压缓存、本地归档或清单配置的 HTTPS 地址时，使用归档流程。已有本地归档会先校验 SHA-256，已有完整解压缓存可直接复用。
3. 没有上述来源时，在线模式从公开仓的固定 commit 获取工具。`-Offline` 模式缺少本地工具时会报错。

已选来源下载或校验失败时会报告错误，不会自动切换来源。需要手动选择时，下面三组参数任选一组。

| 参数 | 提供内容 |
| --- | --- |
| `GoldieosToolsRoot` | 已整理的工具根，含 `compiler/bin/riscv32-linux-musl-gcc.exe`、`ws63_link_v4.exe`、`ws63_sign_tool.exe` |
| `Ws63ExamplesRoot` | 指定旧工程的 `examples/goldieos` 目录。同版本规范化缓存存在时优先复用，否则从指定目录的 `tools/build/tools` 导入工具 |
| `Ws63ToolsUrl` + `Ws63ToolsSha256` | 内部 HTTPS 完整工具归档及可信 SHA-256；其他归档参数见依赖参考 |

## 公开仓自动下载

默认清单将 [PartnerEcoDep/ai-hardware-agent-examples](https://github.com/PartnerEcoDep/ai-hardware-agent-examples) 固定到以下 commit。

```text
ac580b747ec616614a866a6d1dcd6eb1a70522e4
```

以下路径属于公开仓。脚本使用 Git 按需检出工具，核对 HEAD 和清单中编译器、链接器、签名器的 SHA-256。

```text
examples/goldieos/tools/build/tools/
├── compiler/riscv/cc_riscv32_musl_105/cc_riscv32_musl_fp_win/
├── ws63_link_v4.exe
└── ws63_sign_tool.exe
```

复制的是完整 `fp_win` 目录，包含库和 libexec，不只复制 gcc.exe 或 bin。完成后规范化为 `compiler/` 加两个 EXE 的缓存根，后续构建复用。公开仓方式需要 Git，可复用明确路径或现有安装，缺失时通过 winget 准备。Git 网络操作使用有限重试和低速超时；`Offline` 下不会联网获取。

## 显式复用本地工具

```powershell
& "<repo>/skills/_shared/scripts/build.ps1" -Target hoperun-app -RepoRoot "<repo>" -Ws63ExamplesRoot "<旧工程>/examples/goldieos" -PrepareOnly
& "<repo>/skills/_shared/scripts/build.ps1" -Target hoperun-app -RepoRoot "<repo>" -GoldieosToolsRoot "<工具包根>"
```

## 模拟器与交付边界

```powershell
& "<repo>/skills/_shared/scripts/build.ps1" -Target hoperun-win -RepoRoot "<repo>" -MinGWRoot "<mingw64>"
```

未指定 MinGW 时按清单下载校验固定版本，模拟器不需要 WS63 工具。使用电脑网络和默认录放音，不提供 Wi-Fi 配网；构建后检查 PE 导入并复制所需 MinGW 运行库，交付时保留这些 DLL，不自动启动。

共用参数包括 `BuildRoot`、`CacheRoot`、`CMakePath`、`NinjaPath`、`Offline`、`PrepareOnly` 以及下载重试/超时参数。SDK 26.8.0 与 LVGL 源码由工程配套归档提供。WS63 仍使用 Windows 厂商链接/签名工具，采用较短构建路径并保留 Ninja response file。

`PrepareOnly` 写入 `dependency-result.json` 和 `dependencies.log`，记录实际来源、工具路径与适用的校验依据，范围只是工具链。编译成功的 `build-result.json` 关联该回执；准备、编译、从干净 Windows 安装和功能验收分别记录。无凭据可构建；真实对话使用 `LocalConfig` 或 `config/ws63.local.h`，不把真实凭据放入依赖包或上库文件。完整规则见[依赖参考](dependencies.md)。
