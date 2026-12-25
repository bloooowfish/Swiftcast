# scripts/run_offline_tests.ps1 - runs every offline test of the DLLs built by scripts/build.ps1 and writes one summary.
# Nothing here starts the game or the benchmark, and nothing is written to a game folder: the tests map
# ffxiv_dx11.exe (bench and retail) with LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES) and read its version resource.
# Logs: out\reports\retail_port\tests\*.txt, summary: out\reports\retail_port\offline_tests_summary.txt
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root 'out'
$logDir = Join-Path $out 'reports\retail_port\tests'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$tests = @(
    @{ exe = 'equiv_harness';          args = @() },
    @{ exe = 'hook_selftest';          args = @('bench') },
    @{ exe = 'hook_selftest';          args = @('retail') },
    @{ exe = 'icm_hook_selftest';      args = @('bench') },
    @{ exe = 'icm_hook_selftest';      args = @('retail') },
    @{ exe = 'final_selftest_perf';    args = @('bench') },
    @{ exe = 'final_selftest_perf';    args = @('retail') },
    @{ exe = 'final_selftest_verify';  args = @('bench') },
    @{ exe = 'final_selftest_verify';  args = @('retail') },
    @{ exe = 'o4_selftest_perf';       args = @('bench') },
    @{ exe = 'o4_selftest_perf';       args = @('retail') },
    @{ exe = 'o4_selftest_verify';     args = @('bench') },
    @{ exe = 'o4_selftest_verify';     args = @('retail') },
    @{ exe = 'v04_selftest_perf';      args = @('bench') },
    @{ exe = 'v04_selftest_perf';      args = @('retail') },
    @{ exe = 'v04_selftest_verify';    args = @('bench') },
    @{ exe = 'v04_selftest_verify';    args = @('retail') },
    @{ exe = 'v05_selftest_perf';      args = @('bench') },
    @{ exe = 'v05_selftest_perf';      args = @('retail') },
    @{ exe = 'v05_selftest_verify';    args = @('bench') },
    @{ exe = 'v05_selftest_verify';    args = @('retail') },
    @{ exe = 'v08_selftest_perf';      args = @('bench') },
    @{ exe = 'v08_selftest_perf';      args = @('retail') },
    @{ exe = 'v08_selftest_verify';    args = @('bench') },
    @{ exe = 'v08_selftest_verify';    args = @('retail') },
    @{ exe = 'gpu_opt_selftest_perf';   args = @('bench') },
    @{ exe = 'gpu_opt_selftest_perf';   args = @('retail') },
    @{ exe = 'gpu_opt_selftest_verify'; args = @('bench') },
    @{ exe = 'gpu_opt_selftest_verify'; args = @('retail') },
    @{ exe = 'dxgi_selftest';          args = @('0') },
    @{ exe = 'dxgi_selftest';          args = @('2') },
    @{ exe = 'dxgi_selftest';          args = @('noflip', '2') },
    @{ exe = 'dxgi_selftest';          args = @('noflip', '0') },
    @{ exe = 'aob_selftest';           args = @() },
    @{ exe = 'dlss_selftest';          args = @('bench') },
    @{ exe = 'dlss_selftest';          args = @('retail') },
    @{ exe = 'perceptual_selftest';    args = @('bench') },
    @{ exe = 'perceptual_selftest';    args = @('retail') },
    @{ exe = 'version_proxy_selftest'; args = @("$out\perf\version.dll") },
    @{ exe = 'version_proxy_selftest'; args = @("$out\verify\version.dll") },
    @{ exe = 'version_proxy_selftest'; args = @('--dinput8', "$out\perf\dinput8.dll") },
    @{ exe = 'version_proxy_selftest'; args = @('--dinput8', "$out\verify\dinput8.dll") },
    @{ exe = 'ui_selftest';            args = @() }
)
$hash = (Get-Content -LiteralPath "$out\source_hash.txt" -ErrorAction SilentlyContinue)
$lines = @("offline tests, source_hash $hash, $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')", '')
$failed = 0
foreach ($t in $tests) {
    $tag = ($t.args | Where-Object { $_ -ne '--dinput8' } | ForEach-Object { if ($_ -match '\\(perf|verify)\\(version|dinput8)\.dll$') { "$($Matches[2])_$($Matches[1])" } else { $_ } }) -join '_'
    if ($tag -match '^(version|dinput8)_(perf|verify)$') { $tag = $Matches[2]; if ($Matches[1] -eq 'dinput8') { $tag = "dinput8_$tag" } }
    $name = if ($tag) { "$($t.exe)_$tag" } else { $t.exe }
    $log = Join-Path $logDir "$name.txt"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    Push-Location $out
    try { & ".\$($t.exe).exe" @($t.args) *> $log; $code = $LASTEXITCODE } finally { Pop-Location }
    $last = (Get-Content -LiteralPath $log -Encoding UTF8 | Where-Object { $_ -match '\S' } | Select-Object -Last 1)
    if ($code -ne 0) { $failed++ }
    $lines += ('{0,-4} {1,-36} {2,5:N1}s  {3}' -f $(if ($code -eq 0) { 'PASS' } else { "FAIL($code)" }), $name, $sw.Elapsed.TotalSeconds, $last)
}
$lines += ''
$lines += "$($tests.Count - $failed)/$($tests.Count) PASS"
$lines | Set-Content -LiteralPath (Join-Path $out 'reports\retail_port\offline_tests_summary.txt') -Encoding UTF8
$lines
if ($failed) { exit 1 }
