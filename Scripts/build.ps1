# Windows PowerShell 5.1+；UTF-8 BOM 保证中文帮助可正确显示。
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Stop-Usage([string] $Message) {
    [Console]::Error.WriteLine("错误：$Message；使用 .\Scripts\build.ps1 help 查看用法。")
    exit 2
}

function Show-Usage {
    @'
PanguEngine 本机构建（Windows / Android）
用法：.\Scripts\build.ps1 <操作> [选项]
      .\Scripts\build.ps1 -Action <操作> [选项]
无参数仅显示帮助，不执行构建。详细说明见 Scripts/README.md。

操作          可选目标平台       用途
help          —                 显示构建清单与参数（也可用 -Help / -List）
configure     Windows/Android   仅配置 CMake
build         Windows/Android   配置并构建所选平台的默认目标，或 -Target 指定目标
runtime       Windows/Android   关闭测试、基准，仅构建正式引擎目标
fast          Windows           配置、准备并运行快速测试集合
precommit     Windows           配置、准备并运行提交前测试集合
full          Windows           配置、准备并运行完整测试集合
benchmarks    Windows           构建当前配置的全部基准，不自动采样

选项
  -Platform windows|android           默认 windows；Android 为 ARM64/API29
  -Config Release|Debug               默认 Release
  -LinkMode Modular|Monolithic        Windows 默认 Modular，Android 默认 Monolithic
  -Target <目标名>                    仅用于 build，传入实际 CMake Target 名
  -Project <Project.toml 或目录>      构建一个 Windows 项目（Editor Modular、Game Modular/Monolithic）
  -Kind Editor|Game                   桌面默认 Editor，Monolithic 与 Android 默认 Game
  -Jobs <正整数>                      可选构建并行数，省略时沿用现有 Preset/环境
  -Area <领域[,领域...]>             按领域构建并运行 fast/precommit/full
  -ListAreas                         配置并列出当前桌面测试领域
  -Fresh                              显式请求 cmake --fresh 重新配置
  -DryRun                             只显示命令，不检查工具链或执行构建

前置条件：CMake 4.0+、Ninja；Windows 设置 LLVM_ROOT（Clang 23），并提供 MSVC STL/SDK。
Android 设置 ANDROID_HOME 与 ANDROID_NDK_HOME，使用官方 NDK Clang。
产品目录：Build/{Windows,Android}/<用途>/<链接模式>/<配置>，各配置根内保存 Bin、Lib 和生成物。
桌面测试使用 Tests/Engine。基准使用 Benchmarks/<链接模式>/<配置>，关闭测试。
同一构建目录一次运行一个任务。每个操作显式复位基准开关。
独立测试专项的 cmake -P 命令见 Tests/BuildSystem/README.md。

示例：
  .\Scripts\build.ps1 fast
  .\Scripts\build.ps1 build -Config Debug -Target PanguEngineHost
  .\Scripts\build.ps1 build -Kind Game -Target PanguGame
  .\Scripts\build.ps1 full -LinkMode Monolithic -DryRun
  .\Scripts\build.ps1 build -Platform android
'@ | Write-Host
}

$action = 'help'
$actionSet = $false
$platform = 'windows'
$config = 'Release'
$linkMode = ''
$target = ''
$projectManifest = ''
$targetKind = ''
$jobs = ''
$areas = @()
$listAreas = $false
$fresh = $false
$dryRun = $false

for ($index = 0; $index -lt $args.Count; ++$index) {
    $argument = [string] $args[$index]
    switch ($argument.ToLowerInvariant()) {
        { $_ -in '-help', '--help', '-h', '-?', '-list' } { $action = 'help'; $actionSet = $true }
        '-listareas' { $listAreas = $true }
        '-area' {
            ++$index
            if ($index -ge $args.Count) { Stop-Usage '-Area 需要参数值' }
            foreach ($area in (($args[$index] -join ',') -split ',')) {
                if ($area -cnotmatch '^[a-z0-9][a-z0-9-]*$') { Stop-Usage "无效的 Area '$area'" }
                if ($area -notin $areas) { $areas += $area }
            }
        }
        '-fresh' { $fresh = $true }
        '-dryrun' { $dryRun = $true }
        { $_ -in '-action', '-platform', '-config', '-linkmode', '-target', '-jobs', '-project', '-kind' } {
            $option = $_
            ++$index
            if ($index -ge $args.Count -or [string]::IsNullOrWhiteSpace([string] $args[$index]) -or
                ([string] $args[$index]).StartsWith('-')) {
                Stop-Usage "$argument 需要参数值"
            }
            $value = [string] $args[$index]
            switch ($option) {
                '-action' {
                    if ($actionSet) { Stop-Usage '请只指定一个操作' }
                    $action = $value.ToLowerInvariant()
                    $actionSet = $true
                }
                '-platform' { $platform = $value.ToLowerInvariant() }
                '-config' { $config = $value }
                '-linkmode' { $linkMode = $value }
                '-target' { $target = $value }
                '-project' { $projectManifest = $value }
                '-kind' { $targetKind = $value }
                '-jobs' { $jobs = $value }
            }
        }
        default {
            if ($argument.StartsWith('-')) { Stop-Usage "未知选项 $argument" }
            if ($actionSet) { Stop-Usage '请只指定一个操作' }
            $action = $argument.ToLowerInvariant()
            $actionSet = $true
        }
    }
}

if ($action -notin 'help', 'configure', 'build', 'runtime', 'fast', 'precommit', 'full',
    'benchmarks') { Stop-Usage "未知操作 $action" }
if ($platform -notin 'windows', 'android') { Stop-Usage '此入口仅支持 Windows 宿主的 windows/android' }
if ($config -notin 'Release', 'Debug') { Stop-Usage 'Config 必须为 Release 或 Debug' }
$config = if ($config -eq 'Debug') { 'Debug' } else { 'Release' }
if ($linkMode -and $linkMode -notin 'Modular', 'Monolithic') {
    Stop-Usage 'LinkMode 必须为 Modular 或 Monolithic'
}
if ($jobs -and $jobs -notmatch '^[1-9][0-9]*$') { Stop-Usage 'Jobs 必须为正整数' }
if ($target -and $action -ne 'build') { Stop-Usage 'Target 仅用于 build' }
if ($targetKind -and $targetKind -notin 'Editor', 'Game') {
    Stop-Usage 'Kind 必须为 Editor 或 Game'
}
if ($listAreas) {
    if ($actionSet -or $areas.Count) { Stop-Usage '-ListAreas 不能与操作或 -Area 同用' }
    $action = 'list-areas'
}
if ($areas.Count -and $action -notin 'fast','precommit','full') { Stop-Usage '-Area 仅用于 fast/precommit/full' }
if ($action -eq 'help') { Show-Usage; exit 0 }
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    Stop-Usage '此入口需要 Windows 宿主，Linux/macOS 请使用 build.sh'
}

$mobile = $platform -eq 'android'
$testAction = $action -in 'fast', 'precommit', 'full'
if ($mobile -and ($listAreas -or $testAction -or $action -eq 'benchmarks')) {
    Stop-Usage "$action 仅用于桌面平台"
}
if (-not $linkMode) { $linkMode = if ($mobile) { 'Monolithic' } else { 'Modular' } }
$linkMode = if ($linkMode -eq 'Monolithic') { 'Monolithic' } else { 'Modular' }
if ($projectManifest -and ($action -ne 'build' -or $mobile)) {
    Stop-Usage '-Project 仅用于 Windows build'
}
if (-not $targetKind) {
    $targetKind = if ($mobile -or $linkMode -eq 'Monolithic') { 'Game' } else { 'Editor' }
}
$targetKind = if ($targetKind -eq 'Game') { 'Game' } else { 'Editor' }
if ($targetKind -eq 'Editor') {
    if ($mobile) { Stop-Usage 'Android 仅支持 Kind Game' }
    if ($linkMode -eq 'Monolithic') { Stop-Usage 'Kind Editor 仅支持 Modular 链接模式' }
}
$preset = if ($mobile) { 'android-arm64' } else { 'windows' }
$sourceRoot = Split-Path -Parent $PSScriptRoot
$buildRoot = Join-Path $sourceRoot $(if ($mobile) { 'Build/Android' } else { 'Build/Windows' })
$testGraph = $testAction -or $listAreas
$graph = Join-Path $buildRoot $(if ($testGraph) { 'Tests/Engine' } elseif ($action -eq 'benchmarks') { "Benchmarks/$linkMode/$config" } else { "$targetKind/$linkMode/$config" })
$explicitProductGraph = $mobile -or $config -ne 'Release' -or $targetKind -eq 'Game'
$phaseTimes = @{}

function Write-TestPerformance([int] $TestExitCode) {
    try {
        $python = Get-Content -LiteralPath (Join-Path $graph 'PanguTestPython.txt') -Encoding UTF8 -TotalCount 1
        & $python -B (Join-Path $PSScriptRoot 'test-performance.py') $junit $platform $action $config $targetKind $linkMode `
            $TestExitCode $phaseTimes.configure $phaseTimes.build $phaseTimes.test "--areas=$($areas -join ',')"
        if ($LASTEXITCODE -ne 0) { Write-Warning '测试性能报告生成失败' }
    }
    catch { Write-Warning "无法生成测试性能报告：$($_.Exception.Message)" }
}

function Invoke-BuildCommand([string] $Tool, [string[]] $CommandArguments) {
    $display = foreach ($part in $CommandArguments) {
        if ($part -match '^[a-zA-Z0-9_./:=+\\-]+$') { $part }
        else { "'" + $part.Replace("'", "''") + "'" }
    }
    Write-Host ("> $Tool " + ($display -join ' '))
    if (-not $dryRun) {
        $timer = [Diagnostics.Stopwatch]::StartNew()
        & $Tool @CommandArguments
        $code = $LASTEXITCODE
        if ($testAction) {
            $phase = if ($Tool -eq 'ctest') { 'test' } elseif ($CommandArguments[0] -eq '--build') { 'build' } else { 'configure' }
            $phaseTimes[$phase] = $timer.Elapsed.TotalSeconds.ToString('F3', [Globalization.CultureInfo]::InvariantCulture)
            if ($phase -eq 'test') { Write-TestPerformance $code }
        }
        if ($code -ne 0) { exit $code }
    }
}

$graphMutex = $null
$ownsGraphMutex = $false
try {
    if (!$mobile -and !$dryRun -and $action -ne 'benchmarks') {
        $graphRoot = [IO.Path]::GetFullPath($graph).ToUpperInvariant()
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $key = [BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($graphRoot))) }
        finally { $sha.Dispose() }
        $graphMutex = [Threading.Mutex]::new($false, "Global\PanguEngine.Build.$key")
        try { $ownsGraphMutex = $graphMutex.WaitOne() }
        catch [Threading.AbandonedMutexException] { $ownsGraphMutex = $true }
    }
    if ($projectManifest) {
        $manifestPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($projectManifest)
        Invoke-BuildCommand cmake @("-Dmanifest=$manifestPath", "-Dconfig=$config", "-Dtarget=$target", "-Dkind=$targetKind",
            "-DlinkMode=$linkMode", "-Djobs=$jobs", "-Dfresh=$fresh", '-P', (Join-Path $sourceRoot 'cmake/BuildDesktopProject.cmake'))
        exit 0
    }
    if (-not $dryRun) {
        $requiredTools = @('cmake')
        if ($testAction) { $requiredTools += 'ctest' }
        foreach ($tool in $requiredTools) {
            if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
                [Console]::Error.WriteLine("缺少命令 $tool，请检查 PATH。")
                exit 127
            }
        }
    }

    $testing = if ($testGraph) { 'ON' } else { 'OFF' }
    $benchmarks = if ($action -eq 'benchmarks') { 'ON' } else { 'OFF' }
    $configurePreset = if ($testGraph) { "$preset-tests" } else { $preset }
    $configureArguments = @('--preset', $configurePreset, "-DCMAKE_BUILD_TYPE=$config", "-DPANGU_LINK_MODE=$linkMode",
        "-DBUILD_TESTING=$testing", "-DPANGU_BUILD_ENGINE_TESTS=$testing",
        "-DPANGU_BUILD_BENCHMARKS=$benchmarks", "-DPANGU_BUILD_META_BENCHMARKS=$benchmarks")
    if ($fresh) { $configureArguments += '--fresh' }
    $launcherArguments = @("-DplatformRoot=$buildRoot", "-Dkind=$targetKind", "-Dmode=$linkMode", "-Dconfig=$config")
    if ($testGraph) { $launcherArguments += '-DtestGraph=ON' }
    elseif ($action -eq 'benchmarks') { $launcherArguments += @('-DbenchmarkGraph=ON', "-Djobs=$jobs") }
    $configureArguments = $launcherArguments + @('-P', (Join-Path $sourceRoot 'cmake/ConfigureEngineRoot.cmake'), '--') +
        $configureArguments + @("-DPANGU_TARGET_KIND=$targetKind", '-B', $graph)

    Write-Host "源码：$sourceRoot"
    Write-Host "构建：$graph；$config / $targetKind / $linkMode；操作 $action"
    Push-Location -LiteralPath $sourceRoot
    try {
        Invoke-BuildCommand cmake $configureArguments
        if ($listAreas -or $areas.Count) {
            $catalog = Join-Path $graph 'PanguTestAreas.txt'
            if (!$dryRun) { $entries = Get-Content -LiteralPath $catalog -Encoding UTF8 }
            if ($listAreas) {
                if ($dryRun) { Write-Host "Get-Content '$catalog'" }
                else { $entries | ForEach-Object { ($_ -split ' ')[0] } | Sort-Object -Unique }
                exit 0
            }
            $areaTargets = foreach ($area in $areas) {
                if ($dryRun) {
                    $title = [Globalization.CultureInfo]::InvariantCulture.TextInfo
                    'PanguTests' + $title.ToTitleCase($action) + 'Area' + $title.ToTitleCase($area).Replace('-', '')
                } else {
                    $entry = $entries | Where-Object { $_.StartsWith("$area $action ") }
                    if (!$entry) { Stop-Usage "Area '$area' 在 $action 无可用测试，请用 -ListAreas 查看当前领域" }
                    ($entry -split ' ')[2]
                }
            }
        }
        if ($action -notin 'configure', 'benchmarks') {
            $buildPreset = if ($testAction) { "$preset-$action" } else { $preset }
            $buildArguments = @('--build', '--preset', $buildPreset)
            if (!$testAction -and ($testGraph -or $explicitProductGraph)) {
                $buildArguments = @('--build', $graph)
            }
            if ($jobs) { $buildArguments += @('--parallel', $jobs) }
            if ($target) { $buildArguments += @('--target', $target) }
            if ($areas.Count) { $buildArguments += @('--target') + @($areaTargets) }
            Invoke-BuildCommand cmake $buildArguments
        }
        if ($testAction) {
            $testArguments = @('--preset', "$preset-$action")
            $junit = Join-Path $graph "PanguTest-$([Guid]::NewGuid()).xml"
            if ($areas.Count) {
                $testArguments += @('-L', ('^area[.](' + ($areas -join '|') + ')$'))
                $previousSelection = $env:PANGU_CTEST_SELECTION
                try {
                    $env:PANGU_CTEST_SELECTION = "$action," + ($areas -join ',')
                    Invoke-BuildCommand ctest ($testArguments + @('--output-junit', $junit))
                }
                finally { $env:PANGU_CTEST_SELECTION = $previousSelection }
            } else { Invoke-BuildCommand ctest ($testArguments + @('--output-junit', $junit)) }
        }
    }
    finally { Pop-Location }
}
catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
finally {
    if ($ownsGraphMutex) { $graphMutex.ReleaseMutex() }
    if ($graphMutex) { $graphMutex.Dispose() }
}
