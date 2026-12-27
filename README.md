# 电力重构 / Power Grid Overhaul

[`v0.1.1`](https://github.com/zll11080711-afk/PowerGridOverhaul/tree/v0.1.1) · [插件清单 / Descriptor](PowerGridOverhaul.uplugin) · [MIT](LICENSE)

从大型电网拆掉一小条支路时，优先处理分离出来的小网，减少拆线造成的停顿。

When disconnecting a small branch from a large power circuit, rebuild the small side first to reduce the pause during removal.

## 功能 / Features

当主网至少有 1,024 个组件、分离支路有 2 至 8 个组件时，才尝试采用优化路径。其他情况交回游戏原有逻辑。  
The optimization considers grids of at least 1,024 components and detached branches of 2–8 components. Other cases use the game’s normal rebuild logic.

原有发电、耗电和跳闸规则不变。无线供电和幸福戴森球已包含这项优化，使用它们时无需另装此包。  
Generation, consumption and fuse rules stay the same. Wireless Power and Satis Dyson Sphere both include this optimization, so neither needs the standalone package.

## 版本与测试 / Version and testing

| 项目 / Item | 范围 / Scope |
| --- | --- |
| 源码 / Source | `PowerGridOverhaul` · `v0.1.1` |
| 清单声明 / Manifest | GameVersion `>=588266` · SML `>=3.12.1` |
| 原生编译 / Native builds | Windows x64 · Steam + Epic · Shipping |
| 实机范围 / Playtests | Windows 单机预览版。优化只在单机世界启用。<br>Windows single-player preview. The optimization runs in standalone worlds only. |

上述游戏测试使用 Steam CL 588266 和 SML 3.12.1。本次源码核对只编译 Windows 客户端，未在 Epic 客户端或专用服务器上实测。  
Gameplay checks used Steam CL 588266 and SML 3.12.1. Source verification covered Windows client builds. Epic gameplay and dedicated servers were outside that check.

## 源码导览 / Code map

- [`PowerGridOverhaul.cpp`](Source/PowerGridOverhaul/Private/PowerGridOverhaul.cpp) — 加载入口 / Module loading
- [`PowerGridOverhaulRuntime.cpp`](Source/PowerGridOverhaulRuntime/Private/PowerGridOverhaulRuntime.cpp) — 电路拆分与回退条件 / Circuit splitting and fallback conditions

编译规则 / Build rules  
[`PowerGridOverhaul.Build.cs`](Source/PowerGridOverhaul/PowerGridOverhaul.Build.cs) · [`PowerGridOverhaulRuntime.Build.cs`](Source/PowerGridOverhaulRuntime/PowerGridOverhaulRuntime.Build.cs)

## 编译 / Build

按[开发环境指南](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/project_setup.html)准备匹配游戏版本的 CSS Unreal Engine 和 SML 工程。将仓库放在 SML 工程之外，确保工程中没有同名插件。将 `CSS_ENGINE` 指向引擎的 `Engine` 目录，`SML_PROJECT` 指向 `FactoryGame.uproject` 文件。在仓库根目录运行以下 PowerShell 命令。

Follow the [setup guide](https://docs.ficsit.app/satisfactory-modding/latest/Development/BeginnersGuide/project_setup.html) for the matching CSS Unreal Engine and SML starter project. Keep this checkout outside the project and remove duplicate references to the same plugin from the build. Set `CSS_ENGINE` to the engine’s `Engine` directory and `SML_PROJECT` to the full path of `FactoryGame.uproject`. Run PowerShell in the repository root.

```powershell
$Engine = $env:CSS_ENGINE
$Project = $env:SML_PROJECT
$Plugin = (Resolve-Path -LiteralPath './PowerGridOverhaul.uplugin').Path
$Spec = Get-Content -LiteralPath $Plugin -Encoding UTF8 -Raw | ConvertFrom-Json
$Modules = @($Spec.Modules | ForEach-Object { "-Module=$($_.Name)" })
foreach ($Target in 'FactoryGameSteam', 'FactoryGameEGS') {
    & "$Engine/Build/BatchFiles/Build.bat" $Target Win64 Shipping "-Project=$Project" "-Plugin=$Plugin" @Modules -BuildPluginAsLocal -NoUBTMakefiles -NoHotReloadFromIDE -WaitMutex -NoUBA -MaxParallelActions=4
    if ($LASTEXITCODE) { throw "$Target failed ($LASTEXITCODE)" }
}
```

原生模块输出到 `Binaries/Win64/`。上述命令只编译代码。游玩请使用对应版本的完整安装包。  
Compiled modules appear in `Binaries/Win64/`. These commands build native code only. Use a complete, matching distribution to play.

## 许可与资源 / License and assets

Ritian Zhao 的原创源码采用 [MIT 许可](LICENSE)。游戏、引擎、外部依赖和美术、音频资源各自遵循原有许可。  
Original code by Ritian Zhao is available under the [MIT License](LICENSE). The game, engine, external dependencies, artwork and recordings retain their respective licenses.
