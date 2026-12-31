# Read-only identity check for a phone already in Fastboot. PowerShell 7.
$ErrorActionPreference = 'Stop'
$serial = $env:NATRIUM_SERIAL
if ($serial -notmatch '^[a-zA-Z0-9._-]+\z') { throw 'Set NATRIUM_SERIAL to the target USB serial' }
$query = [System.Diagnostics.Process]::new()
try {
    $query.StartInfo.FileName = (Get-Command fastboot -CommandType Application | Select-Object -First 1).Source
    foreach ($arg in @('-s', $serial, 'getvar', 'product')) {
        $query.StartInfo.ArgumentList.Add($arg)
    }
    $query.StartInfo.UseShellExecute = $false
    $query.StartInfo.RedirectStandardOutput = $true
    $query.StartInfo.RedirectStandardError = $true
    if (!$query.Start()) { throw 'Unable to query Fastboot identity' }
    $stdout = $query.StandardOutput.ReadToEndAsync()
    $stderr = $query.StandardError.ReadToEndAsync()
    if (!$query.WaitForExit(12000)) {
        if (!$query.HasExited) { $query.Kill() }
        throw 'Fastboot product query timed out. Check the USB mode before retrying.'
    }
    $product = $stdout.Result + "`n" + $stderr.Result
    if ($query.ExitCode -ne 0 -or $product -cnotmatch '(?m)^(?:\(bootloader\)\s*)?product:\s*MSM8996_B7\s*$') {
        throw 'Unexpected Fastboot product or failed query'
    }
    'Verified Fastboot product MSM8996_B7'
} finally {
    $query.Dispose()
}
