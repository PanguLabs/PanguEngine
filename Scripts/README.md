# 本机构建脚本

不依赖 Codex，在相应平台的终端运行即可。Windows/Android 使用 [build.ps1](build.ps1)，Linux/macOS/iOS 使用 [build.sh](build.sh)。脚本调用正式 CMake 配置与验证入口，CMake/Ninja 负责增量构建。

无参数、`help` 或列表选项只显示中文帮助，不启动构建：

```powershell
.\Scripts\build.ps1
.\Scripts\build.ps1 help
.\Scripts\build.ps1 -List
```

```sh
bash Scripts/build.sh
bash Scripts/build.sh help
bash Scripts/build.sh --list
```

脚本会定位其所在的仓库根目录，从其他工作目录传入脚本绝对路径也能执行。下文示例默认已进入相应宿主的源码根目录。

## 平台、工具链和产物

### 按项目构建桌面 Editor 和 Game

原先使用 `-foreign` preset 的桌面项目改用以下按项目命令。可用组合为 Editor Modular、Game Modular 和 Game Monolithic。

Windows 用 `build -Project`，Linux 和 macOS 用 `build --project`，均接收项目目录或 `Project.toml`。相对路径从调用者的工作目录解析。`-Kind`／`--kind` 默认取 Editor，也可显式选择 Game。省略 `-Target` 时构建对应的 `<项目名>ForEditor` 或 `<项目名>ForGame`。

```powershell
.\Scripts\build.ps1 build -Project .\Projects\OriginGame
.\Scripts\build.ps1 build -Project D:\Git\PanguProjects\RpgGame\Project.toml
.\Build\Windows\Editor\Modular\Release\Bin\PanguEditor.exe --project D:\Git\PanguProjects\RpgGame\Project.toml
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game
.\Scripts\build.ps1 build -Project D:\Git\PanguProjects\RpgGame -Kind Game -Target RpgGameDeployGame
.\Build\Windows\Game\Modular\Release\Bin\PanguGame.exe --project D:\Git\PanguProjects\RpgGame\Project.toml
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Monolithic -Target OriginGameDeployGame
```

```bash
bash Scripts/build.sh build --project Projects/OriginGame
bash Scripts/build.sh build --project ../PanguProjects/RpgGame --kind Game --target RpgGameDeployGame
bash Scripts/build.sh build --project ../PanguProjects/RpgGame --kind Game --link-mode Monolithic --target RpgGameDeployGame
```

每个项目在 `<用途>/<链接模式>/<配置>/` 拥有自己的 CMake/Ninja 图、业务模块和运行清单。兼容的 Modular 项目复用引擎宿主和 Runtime 动态库，Game Monolithic 项目复用引擎静态库并各自链接 Catalog 和可执行文件。外部项目以完整 `Engine.commit` 选择并校验 checkout。

OriginGame 默认使用项目根的 `AssetStage.json`。执行 `OriginGameDeployGame` 后，从配置根 `Generated/AssetStage/Deploy/LatestReceipt.json` 的 `deploymentRoot` 找到本轮包。Modular 启动包内的 `PanguGame`，Monolithic 启动 `OriginGame`，场景参数用 `--scene /Game/Scenes/origin.scene`。请一起保留 `Current.json` 和它指向的版本目录。无资产项目仍可直接部署到 `Deploy/`。项目只支持当前格式，不提供自动升级或运行时回退。

首次直接配置时，带正式顶层的项目用 `cmake -S <项目源码根>`。只提供清单的项目用 `cmake -S <Engine>/cmake/ProjectConsumer` 并设置 `PANGU_PROJECT_MANIFEST` 为绝对路径。两者都可通过 `PANGU_ENGINE_SOURCE_DIR` 选择 Engine，在 `-B` 指定的配置根保存选择，再用 `cmake --build <配置根> --target <项目名>ForEditor` 或 `ForGame` 构建。配置期准备生成工具与目标声明，首次构建刷新所需的引擎库。自定义 CMake 目标也可通过同一 `cmake --build` 入口单独执行。

如果所选桌面共享 Engine 根仍以原生 Ninja 为生成工具，先停止使用该根的进程，把旧目录完整备份到配置根之外，再向空的原路径执行按项目构建。脚本会在重配旧 Engine 之前给出迁移诊断，备份中的 cache 和产物可以保留。已有旧 Project 启动器时，在首次执行 `clean` 或 `help` 前先用原 `-S` 和 `-B` 显式重新配置项目。若先构建正式项目目标，旧入口会在升级配置后提示重试，重复同一构建命令即可。直接运行 `cmake --fresh` 会在加载项目代码前删除 cache 和 CMakeFiles，应先停用并备份相关构建树。

旧 `Native/` 和 `Intermediate/` 子目录可原地保留。使用新的配置根重新生成当前构建图。曾用 `cmake/SharedEditorProject` 或 `SharedGameProject` 的项目改用 `cmake/ProjectConsumer` 并选择空的构建目录。原来嵌入完整 Engine 的项目也迁至正式消费入口。启动器指出冲突目录后，整体备份旧目录并重跑原构建命令。

原来从父工程设置 `PANGU_ENGINE_BUILD_ROOT` 并嵌入完整 Engine 的项目，可用正式模板和 `Project.toml` 建立独立消费图。

如果旧外部 Monolithic 构建目录触发 `Pangu configuration root migration`，先将旧 `Game/Monolithic/<配置>/` 完整备份到配置根之外，再将原路径留空并重新配置。需要保留旧缓存时，务必在首次直接运行 `cmake -S … -B …` 之前备份。CMake 即使拒绝重配，也可能保存新的 `-D` 参数，`--fresh` 会先删除旧缓存。按项目脚本会在启动该项目的 CMake 配置前拒绝旧树，旧缓存和产品对象均可保留。

同一引擎配置根上的请求依序完成配置、链接和部署。不同配置根可并行。`cmake --build <项目配置根> --target clean` 清除该项目当前配置的产物，`--clean-first` 随后按正常增量规则刷新引擎依赖并重建项目。彻底重编引擎从引擎配置根显式执行。

| 目标平台 | 在哪里运行 | 参数 | 正式 Preset | BuildRoot | 默认模式 |
| --- | --- | --- | --- | --- | --- |
| Windows | Windows PowerShell 5.1+ / PowerShell 7，`D:/Git/PanguEngine` | `-Platform windows`（默认） | `windows` | `Build/Windows` | Modular |
| Android | Windows，同一源码根 | `-Platform android` | `android-arm64` | `Build/Android` | Monolithic |
| Linux | Ubuntu 真机（`ssh moozen-ubuntu`），`/home/moozen/WindowsGit/PanguEngine` | `--platform linux`（Linux 默认） | `linux` | `$HOME/PanguEngineBuild/Linux` | Modular |
| macOS | Mac 本机终端，`/Users/moozen/WindowsGit/PanguEngine` | `--platform macos`（macOS 默认） | `macos` | `$HOME/PanguEngineBuild/macOS` | Modular |
| iOS | Mac 本机终端，同一共享源码根 | `--platform ios` | `ios-arm64` | `$HOME/PanguEngineBuild/iOS` | Monolithic |

`BuildRoot` 下的 `<用途>/<链接模式>/<配置>/` 保存 Engine 的编译数据库和产物。配置根内的 `Bin/` 保存动态库和可执行文件，`Lib/` 保存静态库，`Generated/PanguMeta/<配置>/<CMakeTarget>/` 保存生成代码。Windows 和 Android 的 Project 平台根在项目内的 `Build/<平台>`，Linux、macOS、iOS 使用 `$HOME/PanguProjectBuild/<项目名>/<平台>`。产物名称与扩展名遵循平台惯例。

运行前需要：

- CMake 4.0+、Ninja、Git 和已初始化的仓库依赖应能从当前终端的 PATH 找到。项目构建需要支持 `ninja -t inputs -E -0` 的宿主 Ninja，当前验证版本为 1.13.2。
- Windows 桌面使用 LLVM Clang 23、MSVC STL 和 Windows SDK；需要时从 VS Developer PowerShell 启动。
- Linux 使用 LLVM Clang 23 及匹配的 libc++；macOS/iOS 使用 MacPorts LLVM Clang 23。设置 `LLVM_ROOT`，其 `bin` 内应有 `clang++` 和 `clang-scan-deps`。
- Android 目标编译器使用官方 NDK Clang，设置 `ANDROID_HOME`、`ANDROID_NDK_HOME`；宿主构建工具仍需要有效的 `LLVM_ROOT`。当前 Preset 为 ARM64、API29、`c++_shared`。
- iOS 需要有效的 iPhoneOS Device SDK；可通过 `PANGU_IOS_SDK_PATH` 指定。当前 Preset 为 arm64、deployment target iOS18.0。

工具链安装方式及具体校验以 [Toolchain](../wiki/foundation/toolchain.md)、[Apple 工具链](../wiki/foundation/apple-toolchain.md)、[Android 工具链](../wiki/foundation/android-toolchain.md)为准。脚本不下载或猜测工具链。首次配置可能需要编译宿主构建工具，耗时会明显长于增量构建。

Linux 构建产物写入 Ubuntu 真机的本地 ext4，macOS/iOS 写入 Mac 的本地 APFS。两台主机都直接从 WindowsGit 共享源码构建。

## 各种构建的区别

每次调用只选择一个目标平台。默认使用当前桌面宿主对应的平台，Android 和 iOS 需显式指定。

| 操作 | `build.ps1` 可选目标 | `build.sh` 可选目标 | 执行内容 | 适合什么时候用 |
| --- | --- | --- | --- | --- |
| `configure` | Windows 或 Android | Linux、macOS 或 iOS | 仅 `cmake --preset <平台>` 并设置所选配置 | 检查环境、重新生成构建图和编译数据库 |
| `build` | Windows 或 Android | Linux、macOS 或 iOS | 配置所选平台并构建其默认目标集合，也可指定单个实际 Target | 日常编译或只编译改动目标；不会自动运行测试 |
| `runtime` | Windows 或 Android | Linux、macOS 或 iOS | 关闭测试、所有基准开关，配置并构建正式目标 | 只需要引擎库，减少测试目标构建成本 |
| `fast` | Windows | Linux 或 macOS | 配置 `<平台>-tests` → `<平台>-fast` build preset → 同名 test preset | 高频快速检查 |
| `precommit` | Windows | Linux 或 macOS | 配置 `<平台>-tests` → `<平台>-precommit` build preset → 同名 test preset | 提交前检查，累计包含 fast |
| `full` | Windows | Linux 或 macOS | 配置 `<平台>-tests` → `<平台>-full` build preset → 同名 test preset | 当前平台/配置的完整回归，累计包含 precommit；耗时可能较长 |
| `benchmarks` | Windows | Linux 或 macOS | 在独立基准目录构建当前配置的全部适用程序 | 准备性能测量程序；不自动采样 |

`fast/precommit/full` 在各桌面平台的 `<BuildRoot>/Tests/Engine/` 配置、准备对应集合，再运行匹配的 CTest Preset，空集合会报错。脚本切换配置、Kind 或链接模式时会自动以 `--fresh` 重新配置固定测试根。同一测试根一次运行一个完整测试会话。

独立测试专项从共享源码根直接运行 `cmake -P`。移动端最终链接专项按设备平台和链接模式准备 Release 生产根后执行。[专项运行命令](../Tests/BuildSystem/README.md)

## 测试性能报告

桌面 `fast`、`precommit`、`full` 命令在 CTest 结束后自动输出摘要，按领域运行也适用。脚本使用测试图配置时找到的 Python 3 和标准库解析本次 CTest JUnit，不重复发现或执行用例。直接调用 CTest 或 CMake workflow 时仍使用原生输出。

| 摘要 | 统计口径 |
| --- | --- |
| Wall time | 配置、构建和 CTest 三个命令各自的墙钟耗时。总计为三者之和，不含等待脚本锁、读取 Git、独立影响分析命令和生成报告的时间 |
| Area | 按领域显示用例数、失败数、跳过数和累计用例秒数。并行用例的时间分别计入，不乘以处理器数 |
| Slowest tests | 按单项耗时降序列出最多 10 个已执行用例，包含失败项 |
| vs previous | 与同一层级上次报告的墙钟时间之差，正值表示本次更慢。仅两次 CTest 均成功且平台、配置、用途、链接模式、领域集合、用例名、归属和状态一致时显示 |

报告目录是 `<BuildRoot>/Tests/Engine/Testing/Performance/`。每个层级保留最近一次有效的 `<层级>.json` 和 `<层级>.xml`。例如 Windows 的 `fast.json` 位于 `Build/Windows/Tests/Engine/Testing/Performance/`。JSON 包含完成时间、选择范围、阶段耗时、较上次的差值、预算、领域统计和每项结果，XML 保留原生 JUnit。切换领域会更新该层级报告，冷热缓存和机器负载可能影响比较。

仅对 CTest 阶段检查时间预算。超过 fast 60 秒或 precommit 300 秒时给出提醒，full 没有默认上限。预算超限或报告生成失败均不改变测试退出码。配置或构建失败时立即退出，未生成有效 JUnit 时不更新上次摘要。

受影响测试执行后，JSON 的 `selection` 记录选中或回退状态、基线、最终范围和理由。整层回退的 `scope.areas` 为空，表示运行原完整层级。跳过和预览保留上次报告。

## 按领域构建和测试

先列出当前平台、用途和链接模式下注册的领域，再选择一个或多个。列表命令会配置测试图，不构建测试目标，也不执行测试。

```powershell
.\Scripts\build.ps1 -ListAreas
.\Scripts\build.ps1 fast -Area asset
.\Scripts\build.ps1 precommit -Area ecs,scene-graph
.\Scripts\build.ps1 full -Area scene-editor-frontend
```

```bash
bash Scripts/build.sh --list-areas
bash Scripts/build.sh fast --area asset
bash Scripts/build.sh precommit --area ecs,scene-graph
bash Scripts/build.sh full --area scene-editor-frontend
```

使用小写领域名，多个名称用英文逗号分隔，不加空格或 `area.` 前缀。脚本构建这些领域在指定层级下的测试目标及必要依赖，再用相同领域筛选 CTest。每个领域都必须在所选层级有注册，否则在构建前报错。预览模式只检查参数格式，实际可用性以配置结果为准。

省略领域时仍运行完整层级。指定领域的 `full` 只覆盖该领域，不能作为整个平台全量通过的依据。

## 按 Git 变更选择受影响测试

```powershell
.\Scripts\build.ps1 fast -Affected
.\Scripts\build.ps1 precommit -Affected -Base origin/main
.\Scripts\build.ps1 fast -Affected -Area log,scene-graph -DryRun
```

```bash
bash Scripts/build.sh fast --affected
bash Scripts/build.sh precommit --affected --base origin/main
bash Scripts/build.sh fast --affected --area log,scene-graph --dry-run
```

桌面 `fast` 默认从 HEAD 比较工作区，`precommit` 默认从本地 `main` 与 HEAD 的共同祖先比较。指定 `Base` 时直接比较解析出的本地提交，使用 `origin/main` 也只读本地跟踪引用。以磁盘净变更为准，并包含未忽略的未跟踪文件。非法或无法解析的基线会报错。

无有效变更且未手选领域时，脚本显示 `skip` 并直接返回。可确定影响时显示 `selected`，按自动领域与手选领域的并集运行。遇到全局配置、未知输入或归属证据不足时显示 `fallback` 并运行所请求的完整层级。fast 对确认归属的 Private 实现采用有限传播，Public 接口和 precommit 保留反向依赖覆盖。

`DryRun` 只读取 Git 与已有有效图，图或宿主工具不可用时显示保守回退。正式执行重新分析。规则由 `cmake/Testing/AffectedRules.json` 和文档白名单 `cmake/Testing/AffectedDocs.txt` 维护。规则与作用范围见[测试分类与运行契约](../wiki/foundation/testing.md#受影响测试)。

## 完整参数

| 含义 | PowerShell | Bash | 默认值或限制 |
| --- | --- | --- | --- |
| 操作 | 首位置参数或 `-Action` | 首位置参数或 `--action` | 无参数为帮助 |
| 平台 | `-Platform` | `--platform` | 当前桌面宿主；移动显式指定 |
| 编译配置 | `-Config Release/Debug` | `--config Release/Debug` | Release |
| 构建用途 | `-Kind Editor\|Game` | `--kind Editor\|Game` | 桌面 Modular 默认 Editor，Monolithic 和移动平台默认 Game |
| 单项目构建 | `-Project <目录或 Project.toml>` | `--project <目录或 Project.toml>` | 桌面 `build`，Editor Modular 或 Game 双模式 |
| 统一链接模式 | `-LinkMode Modular/Monolithic` | `--link-mode Modular/Monolithic` | 桌面 Modular，移动 Monolithic |
| 单目标构建 | `-Target <目标>` | `--target <目标>` | 仅 `build`；传真实 Target，例如 `PanguEngineHost`，不传 `Pangu::EngineHost` Alias |
| 测试领域 | `-Area <领域列表>` | `--area <领域列表>` | 仅桌面 `fast/precommit/full`，默认全部领域 |
| 受影响测试 | `-Affected` | `--affected` | 仅桌面 `fast/precommit` |
| 指定基线 | `-Base <提交>` | `--base <提交>` | 仅与受影响测试选项一起使用 |
| 列出领域 | `-ListAreas` | `--list-areas` | 桌面独立操作，可指定配置、用途和链接模式 |
| 并行数 | `-Jobs <正整数>` | `--jobs <正整数>` | 省略时沿用 Preset/环境；测试 build preset 当前为 1，不自动放大并行度 |
| 重新初始化配置 | `-Fresh` | `--fresh` | 默认关闭；对应 CMake 原生 `--fresh`，不删除整个构建目录 |
| 命令预览 | `-DryRun` | `--dry-run` | 默认关闭；不执行构建，不要求工具链已就绪 |
| 帮助/列表 | `-Help` / `-List` | `--help` / `--list` | 只显示说明 |

脚本会显示源码目录、BuildRoot 和每条实际命令。任一步失败立即停止并返回其退出码；非法参数或组合返回 2，缺少命令返回 127。Bash 的配置及模式参数按表中大小写填写。

所有构建默认 Release。省略 Kind 时，桌面 Modular 选择 Editor，桌面 Monolithic、Android 和 iOS 选择 Game。Editor 只支持 Modular。带 `-Project` 或 `--project` 的桌面调用使用相同的默认规则。

桌面引擎的产品构建通过 Kind 选择用途，在对应的 `<用途>/<链接模式>/<配置>/` 准备引擎目标和显式启用的引擎插件。CI 若要构建所有内置项目，应枚举清单并逐项调用标准项目入口，例如在 Windows 从仓库根执行下列命令。

```powershell
Get-ChildItem Projects -Directory | ForEach-Object {
    $manifest = Join-Path $_.FullName 'Project.toml'
    if (Test-Path -LiteralPath $manifest) {
        .\Scripts\build.ps1 build -Project $manifest
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
}
```

`-Jobs/--jobs` 调整本次显式构建的并行数。CTest 并行和测试内部处理器预算由各自配置管理。

## 清理引擎 BuildRoot

在对应的构建宿主上进入仓库根目录。脚本默认预览清理范围。确认相关构建和测试已停止后，再传入 `-Execute`（PowerShell）或 `--execute`（Bash），删除整个目标目录及其中的日志和部署产物。

| 脚本 | 运行宿主 | 清理范围 |
| --- | --- | --- |
| [clean-windows-buildroot.ps1](clean-windows-buildroot.ps1) | Windows，PowerShell 7 | `Build/Windows`，加 `-IncludeAndroid` 同时处理 `Build/Android` |
| [clean-ubuntu-buildroot.sh](clean-ubuntu-buildroot.sh) | Ubuntu `moozen-ubuntu` | `$HOME/PanguEngineBuild/Linux` |
| [clean-macos-buildroots.sh](clean-macos-buildroots.sh) | Mac `moozen-macos` | `$HOME/PanguEngineBuild/macOS` 和 `$HOME/PanguEngineBuild/iOS` |

```powershell
# Windows PowerShell 7
.\Scripts\clean-windows-buildroot.ps1
.\Scripts\clean-windows-buildroot.ps1 -Execute
```

```bash
# Ubuntu 宿主
bash Scripts/clean-ubuntu-buildroot.sh
bash Scripts/clean-ubuntu-buildroot.sh --execute

# Mac 宿主
bash Scripts/clean-macos-buildroots.sh
bash Scripts/clean-macos-buildroots.sh --execute
```

## Windows：常用命令

```powershell
Set-Location D:/Git/PanguEngine

# 查看实际命令，不启动构建
.\Scripts\build.ps1 full -LinkMode Monolithic -DryRun

# 日常编译与纯引擎库
.\Scripts\build.ps1 build
.\Scripts\build.ps1 runtime

# 构建共享 Game 宿主
.\Scripts\build.ps1 build -Kind Game -Target PanguGame

# 构建内置项目的独立 Game 程序
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Monolithic -Target OriginGameDeployGame

# Debug 单目标；真正目标名不带 Pangu:: Alias 前缀
.\Scripts\build.ps1 build -Config Debug -Target PanguEngineHost

# 三档测试，按需要选择一种
.\Scripts\build.ps1 fast
.\Scripts\build.ps1 precommit
.\Scripts\build.ps1 full

# 静态模式和基准
.\Scripts\build.ps1 full -LinkMode Monolithic
.\Scripts\build.ps1 benchmarks

# 重新初始化同一工具链的配置缓存
.\Scripts\build.ps1 configure -Fresh
```

若本机 PowerShell 执行策略阻止启动仓库脚本，可以只对本次进程使用：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\build.ps1 fast
```

## Android：Windows 上交叉编译

在上述 Windows 目录和已设置好 SDK/NDK 环境变量的终端执行：

```powershell
.\Scripts\build.ps1 build -Platform android
.\Scripts\build.ps1 runtime -Platform android -Config Debug
.\Scripts\build.ps1 build -Platform android -LinkMode Modular
```

将旧 `-DPANGU_EXTERNAL_PROJECT` 调用迁到 `cmake/ProjectConsumer`，在 `-B` 指定项目配置根，并以 `-DPANGU_PROJECT_MANIFEST` 和 `-DPANGU_ENGINE_SOURCE_DIR` 选择项目与引擎。Android 配置沿用 NDK toolchain、原生配置、ABI、API 和 STL 选项。

```powershell
$engine = 'D:/Git/PanguEngine'
$project = 'D:/Git/PanguProjects/RpgGame'
$graph = "$project/Build/Android/Game/Modular/Debug"
cmake -S "$engine/cmake/ProjectConsumer" -B $graph -G Ninja `
    "-DCMAKE_TOOLCHAIN_FILE=$env:ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" `
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared `
    -DCMAKE_BUILD_TYPE=Debug -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Modular `
    "-DPANGU_PROJECT_MANIFEST=$project/Project.toml" "-DPANGU_ENGINE_SOURCE_DIR=$engine"
cmake --build $graph --target RpgGameForGame
```

生成 APK 时从 Android 模板选择项目，例如：

```powershell
.\Templates\Android\gradlew.bat -p Templates/Android :app:assembleAgdkDebug '-PpanguProject=D:/Git/PanguProjects/RpgGame' '-PpanguLinkMode=Modular'
```

Android CLI 和 Gradle 在相同原生配置下使用同一个 Engine 配置根。Gradle 管理应用 staging 及 APK，Engine 侧按实际 Swappy 输入复用兼容的对象和归档。[移动端最终链接专项](../Tests/BuildSystem/README.md#移动端最终链接专项)

## Linux：在 Ubuntu 真机执行

使用 `ssh moozen-ubuntu` 登录，随后在远端终端执行以下命令。自动化连接可使用 `ssh -o BatchMode=yes moozen-ubuntu`。远端构建进程需要从登录 Shell 或显式传入的环境变量取得 `LLVM_ROOT`。

```sh
cd /home/moozen/WindowsGit/PanguEngine
bash Scripts/build.sh build
bash Scripts/build.sh runtime
bash Scripts/build.sh fast
bash Scripts/build.sh precommit
bash Scripts/build.sh full --link-mode Monolithic
bash Scripts/build.sh build --config Debug --target PanguEngineHost
bash Scripts/build.sh benchmarks
```

## macOS / iOS：Mac 本机执行

在 Mac 终端使用已有 SMB 源码挂载；不需要通过 Windows 脚本转发：

```sh
cd /Users/moozen/WindowsGit/PanguEngine
bash Scripts/build.sh build
bash Scripts/build.sh fast
bash Scripts/build.sh precommit
bash Scripts/build.sh full --link-mode Monolithic
bash Scripts/build.sh benchmarks

bash Scripts/build.sh build --platform ios
bash Scripts/build.sh runtime --platform ios --config Debug
bash Scripts/build.sh build --platform ios --link-mode Modular
```

iOS 外部项目也从项目消费入口选择清单。以下示例配置一个 Game Modular 项目并链接设备应用。

```bash
engine=/Users/moozen/WindowsGit/PanguEngine
project=/path/to/RpgGame
graph="$HOME/PanguProjectBuild/RpgGame/iOS/Game/Modular/Release"
cmake -S "$engine/cmake/ProjectConsumer" -B "$graph" -G Ninja \
  "-DCMAKE_TOOLCHAIN_FILE=$engine/cmake/Platform/iOS/Toolchain.cmake" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_BUILD_TYPE=Release -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Modular \
  "-DPANGU_PROJECT_MANIFEST=$project/Project.toml" "-DPANGU_ENGINE_SOURCE_DIR=$engine"
cmake --build "$graph" --target RpgGameForGame
```

## 运行基准

`benchmarks` 在独立的 `Benchmarks/<链接模式>/<配置>` 构建树中准备该配置的全部基准。默认配置构建 Module、Log 和 Meta，Monolithic Release 还构建 ECS 的 On 和 Off 两个程序。在当前桌面宿主执行 `cmake -P Benchmarks/RunAcceptance.cmake` 可验收两种 Release 配置。单目标重建、手动采样和输出说明见[性能基准](../Benchmarks/README.md)。

## 恢复日常配置与定向测试

每种操作都会显式设置 `BUILD_TESTING`、`PANGU_BUILD_ENGINE_TESTS`、`PANGU_BUILD_BENCHMARKS`、`PANGU_BUILD_META_BENCHMARKS`。普通 `build` 关闭测试与基准，配置和链接模式沿用各平台默认值。需要使用 Debug 或另一链接模式时，每次都显式传参。

例如：

```powershell
.\Scripts\build.ps1 build                         # 恢复 Windows 默认日常配置并编译
.\Scripts\build.ps1 build -Platform android       # 恢复 Android 默认配置并编译
```

```sh
bash Scripts/build.sh build                       # 恢复当前桌面默认配置并编译
bash Scripts/build.sh build --platform ios        # 恢复 iOS 默认配置并编译
```

仅想重新配置而不编译时，把 `build` 换成 `configure`。若只需定向测试，可直接使用原生 Preset：

```powershell
cmake --preset windows-tests
cmake --build --preset windows-precommit
ctest --preset windows-precommit -R '^LocalBuildScripts$'
```

Linux/macOS 改为相应 Preset 名。脚本未封装的专用配置、单独宿主工具构建和其他测试筛选继续使用原生 CMake/CTest；参见 [Tests 维护说明](../Tests/README.md)与[构建系统](../wiki/foundation/build-system.md)。
