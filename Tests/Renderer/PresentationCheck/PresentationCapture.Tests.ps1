$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'PresentationCapture.ps1')

$nonce = '0123456789abcdef0123456789abcdef'
$prefix = "12-12 10:11:12.123  1234  1234 I PanguPresentationProbe: capture=$nonce"
$valid = ConvertFrom-PresentationCapture @("$prefix status=ok pid=1234 generation=2 width=640 height=480") $nonce
if (!(Test-PresentationCapture $valid 1234 2 640 480)) { throw 'A correctly attributed image was rejected.' }

$other = ConvertFrom-PresentationCapture @("$prefix status=ok pid=4321 generation=2 width=640 height=480") $nonce
$retired = ConvertFrom-PresentationCapture @("$prefix status=ok pid=1234 generation=1 width=640 height=480") $nonce
$missing = ConvertFrom-PresentationCapture @("$prefix status=copy-3 pid=1234 generation=2 width=0 height=0") $nonce
$stale = ConvertFrom-PresentationCapture @("$prefix status=ok pid=1234 generation=2 width=640 height=480") ('0' * 32)
foreach ($capture in @($other, $retired, $missing, $stale)) {
    if (Test-PresentationCapture $capture 1234 2 640 480) { throw 'Invalid capture was accepted.' }
}
if (Test-PresentationCapture $valid 1234 2 720 480) { throw 'A different PNG extent was accepted.' }
$expected = @('E82D1C', '36D28F', 'FFB433', '000000')
$tolerances = @(16, 16, 16, 4)
if (!(Test-PresentationPixels $expected $expected $tolerances)) { throw 'The retained-scene pixel control was rejected.' }
if (Test-PresentationPixels @('FF0000', '000000', 'FF0000', '000000') $expected $tolerances) {
    throw 'Wrong pixels with a valid sample count were accepted.'
}
if (Test-PresentationPixels @() $expected $tolerances) { throw 'An empty pixel sample was accepted.' }
Write-Output 'Rejected unrelated PID, retired Surface, PixelCopy no-data, stale request, mismatched PNG extent, wrong content, and empty pixels.'
