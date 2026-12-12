# build.ps1 - builds out\perf\{dinput8,version}.dll, out\verify\{dinput8,version}.dll (VERIFY_EQUIVALENCE) and the offline tests.
# With -ReleaseOnly, builds only out\perf\version.dll (used by GitHub Actions release packaging).
# source_hash = SHA-256 (first 6 bytes) over all .h / .cpp files under src\ (sorted by path)
# Toolchain: clang-cl + VS 2022 libs / Windows SDK via vcvars64. No FMA contraction.
param(
    [switch]$ReleaseOnly,
    [string]$Version = ''
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$vsInst = $null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path -LiteralPath $vswhere) {
    $vsInst = (& $vswhere -version '[17.0,18.0)' -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
}
$vcvarsCandidates = @()
if ($vsInst) { $vcvarsCandidates += (Join-Path $vsInst 'VC\Auxiliary\Build\vcvars64.bat') }
$vcvarsCandidates += @(
    'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat',
    'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
    'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat',
    'C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
)
if (-not $vsInst -and (Test-Path -LiteralPath $vswhere)) {
    $vsInst = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
    if ($vsInst) { $vcvarsCandidates += (Join-Path $vsInst 'VC\Auxiliary\Build\vcvars64.bat') }
}
$vcvars = $vcvarsCandidates | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
if (-not $vcvars) { throw 'vcvars64.bat (Visual Studio C++ x64 build tools) not found.' }

$clangCandidates = @()
if ($vsInst) { $clangCandidates += (Join-Path $vsInst 'VC\Tools\Llvm\x64\bin\clang-cl.exe') }
$clangCandidates += @(
    'C:\Program Files\LLVM\bin\clang-cl.exe',
    (Get-Command clang-cl.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1)
)
$seenClang = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
$uniqueClangs = @()
foreach ($c in $clangCandidates) {
    if ($c -and (Test-Path -LiteralPath $c) -and $seenClang.Add($c)) {
        $uniqueClangs += $c
    }
}
$clang = $null
$clangVer = [version]'0.0'
$clangMajor = 0
$clangVerLine = ''
foreach ($c in $uniqueClangs) {
    $line = (& $c --version | Select-Object -First 1)
    if ($line -match 'clang version (\d+)\.(\d+)') {
        $v = [version]"$($Matches[1]).$($Matches[2])"
        if (-not $clang -or $v -gt $clangVer) {
            $clang = $c
            $clangVer = $v
            $clangMajor = [int]$Matches[1]
            $clangVerLine = $line.Trim()
        }
    } elseif (-not $clang) {
        $clang = $c
        $clangVerLine = if ($line) { $line.Trim() } else { 'unknown' }
    }
}
if (-not $clang) { throw 'clang-cl.exe not found.' }

cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "env:$($Matches[1])" -Value $Matches[2] }
}
$out = Join-Path $root 'out'
$dirs = if ($ReleaseOnly) { @($out, "$out\perf", "$out\obj_perf_version") }
        else { @($out, "$out\perf", "$out\verify", "$out\obj_perf", "$out\obj_verify", "$out\obj_test") }
foreach ($d in $dirs) {
    New-Item -ItemType Directory -Force -Path $d | Out-Null
}

$sha = [Security.Cryptography.SHA256]::Create()
$src = [byte[]]@()
$srcFiles = Get-ChildItem -LiteralPath "$root\src" -Recurse -File |
    Where-Object { $_.Extension -in '.h', '.cpp' } |
    Sort-Object { $_.FullName.Replace('\', '/') }
foreach ($f in $srcFiles) {
    $src += [IO.File]::ReadAllBytes($f.FullName)
}
$srcHash = -join ($sha.ComputeHash([byte[]]$src)[0..5] | ForEach-Object { $_.ToString('x2') })
$buildInfo = "#define SOURCE_HASH `"$srcHash`""
if ($Version) { $buildInfo += "`r`n#define FFXIVOPT_VERSION `"$Version`"" }
Set-Content -LiteralPath "$out\build_info.h" -Encoding ASCII -Value $buildInfo
Set-Content -LiteralPath "$out\source_hash.txt" -Encoding ASCII -Value $srcHash

$common = @('/nologo', '/O2', '/MT', '/W3', '/std:c++20', '/Zi', '-msse4.2', '/clang:-ffp-contract=off',
            '-Wno-unused-function', "/FI$out\build_info.h")
Write-Output "Toolchain: $vcvars | $clang ($clangVerLine)"
if ($env:VCToolsInstallDir) {
    $yvalsPath = Join-Path $env:VCToolsInstallDir 'include\yvals_core.h'
    if (Test-Path -LiteralPath $yvalsPath) {
        $yvalsText = Get-Content -Raw -LiteralPath $yvalsPath
        if ($yvalsText -match '#\s*if\s+__clang_major__\s*<\s*(\d+)') {
            $stlMinClang = [int]$Matches[1]
            if ($clangMajor -gt 0 -and $clangMajor -lt $stlMinClang) {
                $common += '/D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH'
                Write-Output "Note: Clang $clangMajor < MSVC STL min Clang $stlMinClang; defining _ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"
            }
        }
    }
}

function Invoke-Native([string]$exe, [string[]]$argv) {
    & $exe @argv
    if ($LASTEXITCODE -ne 0) { throw "$([IO.Path]::GetFileName($exe)) failed ($LASTEXITCODE)" }
}

$verNumComma = $null
if ($Version) {
    $vp = @($Version.Split('-')[0].Split('.') | ForEach-Object { $n = 0; [void][int]::TryParse($_, [ref]$n); $n })
    while ($vp.Count -lt 4) { $vp += 0 }
    $verNumComma = $vp[0..3] -join ','
}

$kinds = if ($ReleaseOnly) { @('perf') } else { @('perf', 'verify') }
$proxies = if ($ReleaseOnly) { @('version') } else { @('dinput8', 'version') }
foreach ($kind in $kinds) {
    foreach ($proxy in $proxies) {
        $obj = if ($proxy -eq 'dinput8') { "$out\obj_$kind" } else { "$out\obj_${kind}_version" }
        New-Item -ItemType Directory -Force -Path $obj | Out-Null
        $rcText = (Get-Content -Raw -LiteralPath "$root\src\version.rc") -replace '#ifndef BUILD_KIND_STR[\s\S]*?#endif', "#define BUILD_KIND_STR `"$kind`"" `
                  -replace '#ifndef PROXY_NAME_STR[\s\S]*?#endif', "#define PROXY_NAME_STR `"$proxy`""
        if ($Version) {
            $rcText = $rcText -replace 'FILEVERSION\s+\d+,\d+,\d+,\d+', "FILEVERSION $verNumComma" `
                              -replace 'PRODUCTVERSION\s+\d+,\d+,\d+,\d+', "PRODUCTVERSION $verNumComma" `
                              -replace 'VALUE "FileVersion",.*', "VALUE `"FileVersion`", `"$Version-`" BUILD_KIND_STR" `
                              -replace 'VALUE "ProductVersion",.*', "VALUE `"ProductVersion`", `"$Version`""
        }
        Set-Content -LiteralPath "$out\res_${kind}_$proxy.rc" -Encoding ASCII -Value $rcText
        Invoke-Native 'rc.exe' @('/nologo', "/I$root\src", "/fo$out\res_${kind}_$proxy.res", "$out\res_${kind}_$proxy.rc")
        $defs = @()
        if ($kind -eq 'verify') { $defs += '/DVERIFY_EQUIVALENCE' }
        if ($proxy -eq 'version') { $defs += '/DFFXIVOPT_PROXY_VERSION' }
        Invoke-Native $clang ($common + $defs + @('/LD', "$root\src\ffxivopt.cpp", "$out\res_${kind}_$proxy.res",
            "/Fo$obj\", "/Fe$out\$kind\$proxy.dll", "/Fd$obj\", '/link', "/DEF:$root\src\$proxy.def",
            "/PDB:$out\$kind\$proxy.pdb", '/INCREMENTAL:NO', '/OPT:REF'))
    }
    if (-not $ReleaseOnly) {
        Copy-Item -LiteralPath "$root\config\swiftcast_retail.ini" -Destination "$out\$kind\swiftcast_retail.ini" -Force
    }
}

if ($ReleaseOnly) {
    $dll = Get-Item -LiteralPath "$out\perf\version.dll"
    '{0,-28} {1,9:N0} bytes  sha256 {2}' -f $dll.FullName.Substring($root.Length + 1), $dll.Length, (Get-FileHash -LiteralPath $dll.FullName).Hash
    "source hash: $srcHash"
    return
}
Invoke-Native $clang ($common + @("$root\test\hook_selftest.cpp", "/Fo$out\obj_test\", "/Fe$out\hook_selftest.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\dxgi_selftest.cpp", "/Fo$out\obj_test\", "/Fe$out\dxgi_selftest.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\equiv_harness.cpp", "/Fo$out\obj_test\", "/Fe$out\equiv_harness.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\sst_xz_probe.cpp", "/Fo$out\obj_test\", "/Fe$out\sst_xz_probe.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\notifier_walk_model.cpp", "/Fo$out\obj_test\", "/Fe$out\notifier_walk_model.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\icm_probe.cpp", "/Fo$out\obj_test\", "/Fe$out\icm_probe.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
Invoke-Native $clang ($common + @("$root\test\icm_hook_selftest.cpp", "/Fo$out\obj_test\", "/Fe$out\icm_hook_selftest.exe", "/Fd$out\obj_test\",
    '/link', '/INCREMENTAL:NO'))
# retail port: AOB resolver (bench + retail), version.dll proxy, tray UI
foreach ($t in @('aob_selftest', 'version_proxy_selftest')) {
    Invoke-Native $clang ($common + @("$root\test\$t.cpp", "/Fo$out\obj_test\", "/Fe$out\$t.exe", "/Fd$out\obj_test\", '/link', '/INCREMENTAL:NO'))
}
Invoke-Native $clang ($common + @("$root\test\ui_selftest.cpp", "$out\res_perf_version.res", "/Fo$out\obj_test\", "/Fe$out\ui_selftest.exe", "/Fd$out\obj_test\", '/link', '/INCREMENTAL:NO'))
# the shipped detours (perf) and the VERIFY_EQUIVALENCE detours, each on a mapping of the stock exe
foreach ($kind in @('perf', 'verify')) {
    New-Item -ItemType Directory -Force -Path "$out\obj_final_$kind" | Out-Null
    $defs = @()
    if ($kind -eq 'verify') { $defs = @('/DVERIFY_EQUIVALENCE') }
    # F_Flip_Final hooks (final), Original4 features (o4), v0.4.0 features (v04), v0.5.0/0.6/0.7 (v05), and v0.8.0 (v08)
    foreach ($t in @('final_selftest', 'o4_selftest', 'v04_selftest', 'v05_selftest', 'v08_selftest')) {
        Invoke-Native $clang ($common + $defs + @("$root\test\$t.cpp", "/Fo$out\obj_final_$kind\", "/Fe$out\${t}_$kind.exe",
            "/Fd$out\obj_final_$kind\", '/link', '/INCREMENTAL:NO'))
    }
}

Get-ChildItem -LiteralPath "$out\perf\dinput8.dll", "$out\verify\dinput8.dll", "$out\perf\version.dll", "$out\verify\version.dll" | ForEach-Object {
    '{0,-28} {1,9:N0} bytes  sha256 {2}' -f $_.FullName.Substring($root.Length + 1), $_.Length, (Get-FileHash -LiteralPath $_.FullName).Hash
}
Get-ChildItem -LiteralPath "$out\equiv_harness.exe", "$out\hook_selftest.exe", "$out\icm_hook_selftest.exe", "$out\final_selftest_perf.exe",
    "$out\final_selftest_verify.exe", "$out\o4_selftest_perf.exe", "$out\o4_selftest_verify.exe", "$out\v04_selftest_perf.exe",
    "$out\v04_selftest_verify.exe", "$out\v05_selftest_perf.exe", "$out\v05_selftest_verify.exe", "$out\v08_selftest_perf.exe",
    "$out\v08_selftest_verify.exe", "$out\dxgi_selftest.exe", "$out\aob_selftest.exe", "$out\ui_selftest.exe",
    "$out\version_proxy_selftest.exe" | ForEach-Object {
    '{0,-40} {1,9:N0} bytes  sha256 {2}' -f $_.FullName.Substring($root.Length + 1), $_.Length, (Get-FileHash -LiteralPath $_.FullName).Hash.Substring(0, 16)
}
"source hash: $srcHash"
