# Git 预检协议与 Bash 端保持一致，兼容 Windows PowerShell 5.1。
function Invoke-AffectedGit {
    param([string]$Root, [string[]]$Arguments, [int]$AllowedExitCode = 0)

    $git = Get-Command git -CommandType Application -ErrorAction Stop | Select-Object -First 1
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $git.Source
    $start.WorkingDirectory = $Root
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.EnvironmentVariables['GIT_NO_LAZY_FETCH'] = '1'
    $start.EnvironmentVariables['GIT_OPTIONAL_LOCKS'] = '0'
    $start.EnvironmentVariables['GIT_TERMINAL_PROMPT'] = '0'
    $argumentsToPass = @('-c', 'core.fsmonitor=false') + $Arguments
    if ($start.PSObject.Properties['ArgumentList']) {
        foreach ($argument in $argumentsToPass) { $start.ArgumentList.Add($argument) }
    } else {
        # .NET Framework 使用 Windows 命令行字符串。转义引号及与引号相邻的反斜杠。
        $start.Arguments = ($argumentsToPass | ForEach-Object {
            '"' + ($_ -creplace '(\\*)"', '$1$1\"' -creplace '(\\+)$', '$1$1') + '"'
        }) -join ' '
    }

    $process = [Diagnostics.Process]::Start($start)
    $stdout = [IO.MemoryStream]::new()
    try {
        $stderrTask = $process.StandardError.ReadToEndAsync()
        $process.StandardOutput.BaseStream.CopyTo($stdout)
        $process.WaitForExit()
        $stderr = $stderrTask.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0 -and $process.ExitCode -ne $AllowedExitCode) {
            throw "Affected Git: git $($Arguments[0]) failed ($($process.ExitCode)): $stderr"
        }
        [pscustomobject]@{
            ExitCode = $process.ExitCode
            Bytes = $stdout.ToArray()
        }
    } finally {
        $stdout.Dispose()
        $process.Dispose()
    }
}

function ConvertTo-AffectedHex {
    param([byte[]]$Bytes)
    [BitConverter]::ToString($Bytes).Replace('-', '').ToLowerInvariant()
}

function Get-AffectedGitText {
    param([byte[]]$Bytes)
    [Text.Encoding]::GetEncoding(28591).GetString($Bytes)
}

function Get-AffectedNulFields {
    param([byte[]]$Bytes)
    if ($Bytes.Length -eq 0) { return }
    if ($Bytes[-1] -ne 0) { throw 'Affected Git: unterminated NUL record' }
    $text = Get-AffectedGitText $Bytes
    foreach ($field in $text.Substring(0, $text.Length - 1).Split([char]0)) {
        if ($field.Length -eq 0) { throw 'Affected Git: empty NUL field' }
        $field
    }
}

function Confirm-AffectedIndex {
    param([byte[]]$Bytes)

    # 只检查每条 NUL 记录的标签，避免为整个索引解码或复制路径。
    for ($offset = 0; $offset -lt $Bytes.Length; $offset = $end + 1) {
        $end = [Array]::IndexOf($Bytes, [byte]0, $offset)
        if ($end -lt ($offset + 3) -or $Bytes[$offset + 1] -ne 32) {
            throw 'Affected Git: invalid index record'
        }
        $tag = [char]$Bytes[$offset]
        if ($tag -ceq 'M') { throw 'Affected Git: unresolved conflicts' }
        if ($tag -cmatch '^[Sa-z]$') {
            throw 'Affected Git: index hides worktree changes (assume-unchanged or skip-worktree)'
        }
        if ($tag -cne 'H') { throw 'Affected Git: invalid index tag' }
    }
}

function Get-AffectedNormalizedBlob {
    param([string]$Root, [string]$Path)
    $result = Invoke-AffectedGit $Root @('hash-object', "--path=$Path", '--', $Path)
    $blob = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
    if ($blob -cnotmatch '^(?:[a-f0-9]{40}|[a-f0-9]{64})$') {
        throw 'Affected Git: invalid blob ID'
    }
    $blob
}

function Get-AffectedRecreatedMode {
    param([string]$Root, [string]$Path)
    $result = Invoke-AffectedGit $Root @('config', '--type=bool', '--default', 'true', '--get', 'core.filemode')
    $fileMode = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
    if ($fileMode -cnotin @('true', 'false')) { throw 'Affected Git: invalid core.filemode' }
    if ($fileMode -eq 'true' -and [Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        if ([IO.File]::GetUnixFileMode([IO.Path]::Combine($Root, $Path)) -band [IO.UnixFileMode]::UserExecute) {
            return '100755'
        }
    }
    '100644'
}

function Get-AffectedSnapshot {
    param([string]$Root, [string]$Tier, [AllowEmptyString()][string]$Base)

    $ErrorActionPreference = 'Stop'
    $Root = (Resolve-Path -LiteralPath $Root -ErrorAction Stop).ProviderPath
    if ($Tier -cnotin @('fast', 'precommit')) { throw 'Affected Git: invalid tier' }
    $oid = '(?:[a-f0-9]{40}|[a-f0-9]{64})'
    $result = Invoke-AffectedGit $Root @('rev-parse', '--verify', '--end-of-options', 'HEAD^{commit}')
    $head = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
    if ($head -cnotmatch "^$oid$") { throw 'Affected Git: invalid HEAD ID' }
    $result = Invoke-AffectedGit $Root @('symbolic-ref', '--quiet', 'HEAD') -AllowedExitCode 1
    $branch = 'detached'
    if ($result.ExitCode -eq 0) {
        $branchName = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
        if (!$branchName.StartsWith('refs/', [StringComparison]::Ordinal)) {
            throw 'Affected Git: invalid symbolic HEAD'
        }
        $branch = ConvertTo-AffectedHex ([Text.Encoding]::GetEncoding(28591).GetBytes($branchName))
    }
    if ($PSBoundParameters.ContainsKey('Base')) {
        if (!$Base -or $Base.StartsWith('-') -or $Base.Contains('..')) {
            throw 'Affected Git: invalid base revision'
        }
        $result = Invoke-AffectedGit $Root @('rev-parse', '--verify', '--end-of-options', "${Base}^{commit}")
        $baseOid = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
        $strategy = 'explicit'
    } elseif ($Tier -eq 'precommit') {
        $result = Invoke-AffectedGit $Root @('merge-base', '--all', 'refs/heads/main', $head)
        $baseOid = (Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n")
        $strategy = 'merge-base'
    } else {
        $baseOid = $head
        $strategy = 'head'
    }
    if ($baseOid.Length -ne $head.Length -or $baseOid -cnotmatch "^$oid$") {
        throw 'Affected Git: expected one base commit'
    }
    if ($strategy -eq 'explicit') {
        # rev:path 中的 ^{commit} 可能是路径的一部分。
        $result = Invoke-AffectedGit $Root @('cat-file', '-t', $baseOid)
        if ((Get-AffectedGitText $result.Bytes).TrimEnd("`r", "`n") -cne 'commit') {
            throw 'Affected Git: base object is not a commit'
        }
    }

    $result = Invoke-AffectedGit $Root @('ls-files', '-v', '-z')
    Confirm-AffectedIndex $result.Bytes
    $result = Invoke-AffectedGit $Root @('diff', '--no-ext-diff', '--no-textconv', '--no-renames',
        '--ignore-submodules=none', '--raw', '--no-abbrev', '-z', $baseOid, '--')
    $fields = @(Get-AffectedNulFields $result.Bytes)
    $mode = '000000|100644|100755|120000|160000'
    $raw = "^:($mode) ($mode) ($oid) ($oid) ([AMDT])$"
    $records = [Collections.Generic.SortedDictionary[string,object]]::new([StringComparer]::Ordinal)
    $binary = [Text.Encoding]::GetEncoding(28591)
    $utf8 = [Text.UTF8Encoding]::new($false, $true)
    if ($fields.Count % 2) { throw 'Affected Git: missing raw diff path' }
    for ($index = 0; $index -lt $fields.Count; $index += 2) {
        if ($fields[$index] -cnotmatch $raw -or
            $Matches[3].Length -ne $head.Length -or $Matches[4].Length -ne $head.Length) {
            throw 'Affected Git: invalid raw diff record'
        }
        if (($Matches[5] -eq 'A' -and ($Matches[1] -ne '000000' -or $Matches[2] -eq '000000')) -or
            ($Matches[5] -eq 'D' -and ($Matches[1] -eq '000000' -or $Matches[2] -ne '000000')) -or
            ($Matches[5] -cin @('M', 'T') -and '000000' -in @($Matches[1], $Matches[2]))) {
            throw 'Affected Git: inconsistent raw diff modes'
        }
        $path = $fields[$index + 1]
        $hex = ConvertTo-AffectedHex ($binary.GetBytes($path))
        $records.Add($hex, [pscustomobject]@{
            Path = $path
            Status = $Matches[5]
            OldMode = $Matches[1]
            NewMode = $Matches[2]
            OldBlob = $Matches[3]
            NewBlob = $Matches[4]
            Untracked = ''
        })
    }

    $result = Invoke-AffectedGit $Root @('ls-files', '--others', '--exclude-standard', '-z')
    foreach ($path in @(Get-AffectedNulFields $result.Bytes)) {
        $status = 'U'
        if ($path.EndsWith('/')) {
            # Git 对未跟踪的嵌套仓库附加斜杠。
            $path = $path.Substring(0, $path.Length - 1)
            $status = 'S'
        } else {
            $nativePath = $utf8.GetString($binary.GetBytes($path))
            $item = Get-Item -LiteralPath ([IO.Path]::Combine($Root, $nativePath)) -Force -ErrorAction Stop
            if ($item -isnot [IO.FileInfo] -or $item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                $status = 'T'
            }
        }
        $hex = ConvertTo-AffectedHex ($binary.GetBytes($path))
        if ($records.ContainsKey($hex)) {
            if (!$records[$hex].OldMode -or $records[$hex].Untracked) {
                throw 'Affected Git: duplicate Git record'
            }
            $records[$hex].Untracked = $status
        } else {
            $records.Add($hex, [pscustomobject]@{
                Path = $path
                Status = $status
                OldMode = ''
                NewMode = ''
                OldBlob = ''
                NewBlob = ''
                Untracked = ''
            })
        }
    }

    $output = [Collections.Generic.List[string]]::new()
    $output.Add("v1`t$branch`t$head`t$strategy`t$baseOid")
    foreach ($entry in $records.GetEnumerator()) {
        $record = $entry.Value
        $status = $record.Status
        if ($record.OldMode -eq '160000' -or $record.NewMode -eq '160000' -or $record.Untracked -eq 'S') {
            $status = 'S'
        } elseif ($record.OldMode -eq '120000' -or $record.NewMode -eq '120000' -or $record.Untracked -eq 'T') {
            $status = 'T'
        } elseif ($record.Untracked) {
            if ($record.Status -ne 'D' -or $record.Untracked -ne 'U') {
                throw 'Affected Git: inconsistent entries for one path'
            }
            $nativePath = $utf8.GetString($binary.GetBytes($record.Path))
            $diskMode = Get-AffectedRecreatedMode $Root $nativePath
            $blob = Get-AffectedNormalizedBlob $Root $nativePath
            if ($diskMode -eq $record.OldMode -and $blob -eq $record.OldBlob) { continue }
            $status = 'M'
        } elseif ($status -eq 'M' -and $record.OldMode -eq $record.NewMode -and $record.NewBlob -cmatch '^0+$') {
            $nativePath = $utf8.GetString($binary.GetBytes($record.Path))
            if ((Get-AffectedNormalizedBlob $Root $nativePath) -eq $record.OldBlob) { continue }
        } elseif ($status -eq 'D') {
            $nativePath = $utf8.GetString($binary.GetBytes($record.Path))
            try {
                $item = Get-Item -LiteralPath ([IO.Path]::Combine($Root, $nativePath)) -Force -ErrorAction Stop
                if ($item -isnot [IO.FileInfo] -or $item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    $status = 'T'
                }
            } catch [System.Management.Automation.ItemNotFoundException] {
                # 路径已从工作树删除。
            }
        }
        $output.Add("$status`t$($entry.Key)")
    }

    $output.Add("end`t$($output.Count - 1)")
    $output
}

function Write-AffectedSnapshotSummary([string] $Tier, [string[]] $Snapshot) {
    $header = $Snapshot[0] -split "`t"
    $count = ($Snapshot[-1] -split "`t")[1]
    Write-Host "$Tier | $($header[3]) $($header[4]) | $count 个变更"
}

function Test-AffectedDocsOnly {
    param([string]$Root, [string[]]$Snapshot)

    $ErrorActionPreference = 'Stop'
    $manifest = [IO.Path]::Combine($PSScriptRoot, '../cmake/Testing/AffectedDocs.txt')
    $text = [Text.UTF8Encoding]::new($false, $true).GetString([IO.File]::ReadAllBytes($manifest)).Replace("`r`n", "`n")
    if (!$text -or $text -cmatch '[^A-Za-z0-9_./\n-]') {
        throw 'Affected Git: invalid documentation whitelist'
    }
    $prefixes = [Collections.Generic.Dictionary[string,bool]]::new([StringComparer]::Ordinal)
    $entries = $text -creplace '\n$', ''
    foreach ($entry in $entries.Split("`n")) {
        if (($entry -cne 'README.md' -and $entry -cnotmatch '^(docs|wiki)/') -or
            $entry -cnotmatch '(?:/|\.md)$' -or $entry -cmatch '//|(?:^|/)\.\.?(?:/|$)') {
            throw 'Affected Git: invalid documentation whitelist entry'
        }
        $hex = ConvertTo-AffectedHex ([Text.Encoding]::ASCII.GetBytes($entry))
        if ($prefixes.ContainsKey($hex)) { throw 'Affected Git: duplicate documentation whitelist entry' }
        $prefixes.Add($hex, $entry.EndsWith('/'))
    }

    $oid = '(?:[a-f0-9]{40}|[a-f0-9]{64})'
    if ($Snapshot.Count -lt 2 -or
        $Snapshot[0] -cnotmatch "^v1`t(?:detached|(?:[a-f0-9]{2})+)`t$oid`t(?:head|merge-base|explicit)`t$oid$" -or
        $Snapshot[-1] -cne "end`t$($Snapshot.Count - 2)") {
        throw 'Affected Git: invalid snapshot envelope'
    }
    $previous = ''
    $onlyDocs = $true
    for ($index = 1; $index -lt ($Snapshot.Count - 1); ++$index) {
        if ($Snapshot[$index] -cnotmatch '^([AMDTUS])\t((?:[a-f0-9]{2})+)$') {
            throw 'Affected Git: invalid snapshot record'
        }
        $status, $hex = $Matches[1], $Matches[2]
        if ([StringComparer]::Ordinal.Compare($previous, $hex) -ge 0) {
            throw 'Affected Git: unordered or duplicate snapshot path'
        }
        $previous = $hex
        $found = $false
        if ($status -cnotin @('T', 'S') -and $hex.EndsWith('2e6d64')) {
            foreach ($prefix in $prefixes.GetEnumerator()) {
                if ($hex -ceq $prefix.Key -or ($prefix.Value -and $hex.StartsWith($prefix.Key, [StringComparison]::Ordinal))) {
                    $found = $true
                    break
                }
            }
        }
        if (!$found) { $onlyDocs = $false }
    }
    $onlyDocs
}
