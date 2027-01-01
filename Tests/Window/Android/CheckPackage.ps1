[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Monolithic', 'Modular')]
    [string]$Mode,
    [string]$ApkPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$engine = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../../..')).Path
$build = Join-Path $engine "Projects/OriginGame/Build/Android/Gradle/$Mode"
$outputs = Join-Path $build 'app/outputs/apk/agdk/debug'
$latest = Get-Content -Raw -LiteralPath (Join-Path $build 'Verified/agdkDebug/LatestReceipt.json') | ConvertFrom-Json
& $latest.tool verify-stage --receipt $latest.receipt --batch $latest.batch --request $latest.request
if ($LASTEXITCODE) { throw 'Invalid Android Stage receipt' }
$receipt = Get-Content -Raw -LiteralPath $latest.receipt | ConvertFrom-Json
$manifest = Get-Content -Raw -LiteralPath $receipt.manifestPath | ConvertFrom-Json
$stage = Join-Path $manifest.payload 'CompiledAssets'
$inputRecipe = 'Input/00000000000000000000000000003000.input.recipe'
$required = @('Input/Index.json', $inputRecipe, 'Scenes/00000000000000000000000000001000.scene.recipe')
$assetPrefix = 'assets/CompiledAssets/'

function Test-PackageMembers([string]$ArchivePath) {
    $archive = [IO.Compression.ZipFile]::OpenRead($ArchivePath)
    try {
        foreach ($member in $required) {
            $path = "$assetPrefix$member"
            $entries = @($archive.Entries | Where-Object FullName -CEQ $path)
            if ($entries.Count -ne 1) {
                throw "Expected exactly one APK member $path, found $($entries.Count)"
            }
            $expected = [IO.File]::ReadAllBytes((Join-Path $stage $member))
            $stream = $entries[0].Open()
            $actual = [IO.MemoryStream]::new()
            try {
                $stream.CopyTo($actual)
                if (![Collections.StructuralComparisons]::StructuralEqualityComparer.Equals($expected, $actual.ToArray())) {
                    throw "APK member differs from staged output $path"
                }
            } finally {
                $actual.Dispose()
                $stream.Dispose()
            }
        }
        $sources = @($archive.Entries | Where-Object FullName -Match '\.input(\.json)?$')
        if ($sources.Count -ne 0) {
            throw "APK contains input mapping sources $($sources.FullName -join ', ')"
        }
        $archive.Entries | Where-Object FullName -CLike "$assetPrefix*" | ForEach-Object FullName | Sort-Object
    } finally {
        $archive.Dispose()
    }
}

if ($ApkPath) {
    try {
        Test-PackageMembers (Resolve-Path -LiteralPath $ApkPath).Path
        exit 0
    } catch {
        Write-Output $_.Exception.Message
        exit 1
    }
}

$metadata = Get-Content -Raw -LiteralPath (Join-Path $outputs 'output-metadata.json') | ConvertFrom-Json
$elements = @($metadata.elements)
if ($metadata.variantName -cne 'agdkDebug' -or $metadata.applicationId -cne 'org.panguengine.origingame' -or
    $elements.Count -ne 1 -or $elements[0].type -cne 'SINGLE' -or $elements[0].outputFile -cne "OriginGame-$Mode-Debug.apk") {
    throw 'APK output metadata must describe exactly one requested OriginGame agdkDebug APK'
}
$apk = (Resolve-Path -LiteralPath (Join-Path $outputs $elements[0].outputFile)).Path
Test-PackageMembers $apk
$digest = (Get-FileHash -Algorithm SHA256 -LiteralPath $apk).Hash
if ($digest -ne $latest.apkSha256) { throw 'APK differs from the verified Stage batch' }
Write-Output "SHA256 $digest $apk"

$testRoot = Join-Path $build "Tests/Window.CheckPackage/$([guid]::NewGuid())"
$damaged = Join-Path $testRoot 'MissingRecipe.apk'
$powershell = (Get-Process -Id $PID).Path
New-Item -Path $testRoot -ItemType Directory -Force | Out-Null
try {
    Copy-Item -LiteralPath $apk -Destination $damaged
    $archive = [IO.Compression.ZipFile]::Open($damaged, [IO.Compression.ZipArchiveMode]::Update)
    try {
        $archive.GetEntry("$assetPrefix$inputRecipe").Delete()
    } finally {
        $archive.Dispose()
    }
    $negative = & $powershell -NoProfile -File $PSCommandPath -Mode $Mode -ApkPath $damaged
    if ($LASTEXITCODE -eq 0 -or "$negative" -cnotlike "*Expected exactly one APK member $assetPrefix$inputRecipe, found 0*") {
        throw "Missing recipe was not rejected with its APK member path. $negative"
    }
    Write-Output "Negative check passed. $negative"
} finally {
    if (Test-Path -LiteralPath $damaged) {
        Remove-Item -LiteralPath $damaged
    }
    Remove-Item -LiteralPath $testRoot
}
exit 0
