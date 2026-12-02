#Requires -Version 7.0
[CmdletBinding()]
param(
    [switch] $Execute,
    [switch] $IncludeAndroid
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not $IsWindows) {
    throw 'Run this script from Windows.'
}

function Get-ExistingItem([string] $Path) {
    try {
        Get-Item -LiteralPath $Path -Force
    } catch [System.Management.Automation.ItemNotFoundException] {}
}

$repo = Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')
for ($directory = $repo; $null -ne $directory; $directory = $directory.Parent) {
    if ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Repository path contains a link or junction: $($directory.FullName)"
    }
}

$buildPath = Join-Path $repo.FullName 'Build'
$build = Get-ExistingItem $buildPath
if ($null -ne $build -and
    ($build -isnot [IO.DirectoryInfo] -or ($build.Attributes -band [IO.FileAttributes]::ReparsePoint))) {
    throw "Expected a regular Build directory: $buildPath"
}

$platforms = @('Windows')
if ($IncludeAndroid) {
    $platforms += 'Android'
}

foreach ($platform in $platforms) {
    $path = Join-Path $buildPath $platform
    $directory = Get-ExistingItem $path
    if ($null -eq $directory) {
        if ($Execute) {
            Write-Output "Missing: $path"
        } else {
            Write-Output "Preview (missing): $path"
        }
        continue
    }
    if ($directory -isnot [IO.DirectoryInfo] -or
        ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        $directory.FullName -ne $path) {
        throw "Unexpected BuildRoot: $path"
    }
    if ($Execute) {
        Remove-Item -LiteralPath $directory.FullName -Recurse -Force
        Write-Output "Removed: $path"
    } else {
        Write-Output "Preview: $path"
    }
}
