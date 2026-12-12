function ConvertFrom-PresentationCapture([string[]]$messages, [string]$nonce) {
    $prefix = 'PanguPresentationProbe:\s+capture=' + [regex]::Escape($nonce)
    foreach ($line in $messages) {
        if ($line -match ($prefix + ' status=(\S+) pid=(\d+) generation=(\d+) width=(\d+) height=(\d+)$')) {
            return [pscustomobject]@{
                Status = $Matches[1]
                ProcessId = [int]$Matches[2]
                Generation = [int]$Matches[3]
                Width = [int]$Matches[4]
                Height = [int]$Matches[5]
            }
        }
    }
}

function Test-PresentationCapture($capture, [int]$expectedProcess, [int]$generation, [int]$width, [int]$height) {
    return $null -ne $capture -and $capture.Status -eq 'ok' -and
        $capture.ProcessId -eq $expectedProcess -and $capture.Generation -eq $generation -and
        $width -gt 0 -and $height -gt 0 -and $capture.Width -eq $width -and $capture.Height -eq $height
}

function Test-PresentationPixels([string[]]$colors, [string[]]$expected, [int[]]$tolerances) {
    if (!$colors.Count -or $colors.Count -ne $expected.Count -or $colors.Count -ne $tolerances.Count) {
        return $false
    }
    for ($index = 0; $index -lt $expected.Count; ++$index) {
        foreach ($offset in 0, 2, 4) {
            $actual = [Convert]::ToInt32($colors[$index].Substring($offset, 2), 16)
            $target = [Convert]::ToInt32($expected[$index].Substring($offset, 2), 16)
            if ([Math]::Abs($actual - $target) -gt $tolerances[$index]) { return $false }
        }
    }
    return $true
}
