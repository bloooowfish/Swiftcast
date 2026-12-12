<#
.SYNOPSIS
    Installs / removes the FFXIVOpt dinput8.dll proxy in the EVERCOLD BENCH game folder.
.DESCRIPTION
    Install  : copies out\<Build>\dinput8.dll and writes ffxivopt.ini next to ffxiv_dx11.exe.
    Uninstall: removes exactly those two files (only if the DLL is ours) and checks nothing is left.
    Status   : shows what is installed.
    Nothing else in the game folder is touched; ffxiv_dx11.exe / .pdb / config files are never modified.
.EXAMPLE
    .\Install-FFXIVOpt.ps1 -Action Install -Build verify -Features sst2,q40,occl,posttick,icm
    Features: sst = SST v1 prefilter, sst2 = SST v2 (exact X/Z replica), q40, occl, posttick = PostTick notifier-walk prefetch,
              icm = IntersectCheckMaterial 4-wide X/Z batch prefilter, flip,
              F_Flip_Final: occlsnap = PrepareOcclusion 64B snapshot (needs occl), pcbwrap = MeshPCB wrapper SSE zeroing,
              pcbdec = PCB leaf decode SSE, q32 = B-spline q32 4-wide batch (AVX2), raysphere = IntersectRaySphere no-sqrt
              call site, pose = hkaPose::setPoseLocalSpace AVX2.
    .\Install-FFXIVOpt.ps1 -Action Install -Features sst2,q40,occl,posttick,icm,flip,occlsnap,pcbwrap,pcbdec,q32,raysphere,pose -MaxLatency 2
    -MaxLatency N (dxgi_max_latency): 0 = the device's frame latency is left alone; N > 0 = IDXGIDevice1::SetMaximumFrameLatency(N).
    The line above (all twelve features + flip, -MaxLatency 2) is the adopted configuration F_Flip_Final_L2 (2026-12-10).
    For v0.8.0 (all 20 features + flip, -MaxLatency 2): add cmdsort,raytri,alloclock,ptskip,chainwake,staging,frustum,cullopt,skinning.
    .\Install-FFXIVOpt.ps1 -Action Uninstall
#>
[CmdletBinding()]
param(
    [ValidateSet('Install', 'Uninstall', 'Status')][string]$Action = 'Status',
    [ValidateSet('perf', 'verify')][string]$Build = 'perf',
    [ValidateSet('sst', 'sst2', 'q40', 'occl', 'posttick', 'icm', 'flip', 'occlsnap', 'pcbwrap', 'pcbdec', 'q32', 'raysphere', 'pose',
                 'cmdsort', 'raytri', 'alloclock', 'ptskip', 'chainwake', 'staging', 'frustum', 'cullopt', 'skinning')]
    [string[]]$Features = @(),
    [string]$GameDir = 'C:\FFXIV EVERCOLD BENCH\game',
    [string]$LogDir = 'D:\FFXIV_Profiling\OptLogs',
    [int]$FlipBuffers = 2,
    [int]$FlipTearing = 1,
    [ValidateRange(0, 16)][int]$MaxLatency = 0
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$dllDst = Join-Path $GameDir 'dinput8.dll'
$iniDst = Join-Path $GameDir 'swiftcast.ini'
$ourProductPrefix = 'Swiftcast'

function Test-OurDll([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    $vi = (Get-Item -LiteralPath $Path).VersionInfo
    return [bool]($vi.ProductName -and $vi.ProductName.StartsWith($ourProductPrefix))
}

function Assert-GameNotRunning {
    $p = @(Get-Process -Name 'ffxiv_dx11' -ErrorAction SilentlyContinue | Where-Object {
        try { $_.Path -and $_.Path.StartsWith($GameDir, [StringComparison]::OrdinalIgnoreCase) } catch { $false }
    })
    if ($p.Count -gt 0) { throw "ffxiv_dx11.exe (PID $($p[0].Id)) is running from $GameDir; close the benchmark first." }
}

function Show-Status {
    if (Test-Path -LiteralPath $dllDst) {
        $vi = (Get-Item -LiteralPath $dllDst).VersionInfo
        Write-Host ("  dinput8.dll : {0} {1} ({2})" -f $vi.ProductName, $vi.FileVersion, $(if (Test-OurDll $dllDst) { 'Swiftcast' } else { 'FOREIGN - not ours' }))
    } else { Write-Host '  dinput8.dll : not present (stock)' }
    if (Test-Path -LiteralPath $iniDst) {
        Write-Host '  swiftcast.ini:'
        Get-Content -LiteralPath $iniDst | ForEach-Object { Write-Host "      $_" }
    } else { Write-Host '  swiftcast.ini: not present' }
}

switch ($Action) {
    'Status' { Show-Status }

    'Install' {
        Assert-GameNotRunning
        $src = Join-Path $PSScriptRoot "out\$Build\dinput8.dll"
        if (-not (Test-Path -LiteralPath $src)) { throw "Build output not found: $src (run build.ps1)" }
        if ((Test-Path -LiteralPath $dllDst) -and -not (Test-OurDll $dllDst)) {
            throw "A foreign dinput8.dll already exists in $GameDir; refusing to overwrite it."
        }
        New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
        if ($Features -contains 'sst' -and $Features -contains 'sst2') { throw 'Choose one of sst (v1) and sst2 (v2).' }
        if ($Features -contains 'occlsnap' -and $Features -notcontains 'occl') { throw 'occlsnap needs occl (the snapshot is read by the occl kernel).' }
        if ($Features -contains 'ptskip' -and $Features -notcontains 'posttick') { throw 'ptskip needs posttick (PostTick walk).' }
        $f = @{ sst = 0; sst2 = 0; q40 = 0; occl = 0; posttick = 0; icm = 0; flip = 0
                occlsnap = 0; pcbwrap = 0; pcbdec = 0; q32 = 0; raysphere = 0; pose = 0
                cmdsort = 0; raytri = 0; alloclock = 0; ptskip = 0; chainwake = 0
                staging = 0; frustum = 0; cullopt = 0; skinning = 0 }
        foreach ($x in $Features) { $f[$x] = 1 }
        $sstMode = if ($f.sst2) { 2 } else { $f.sst }
        $ini = @(
            '; written by Install-FFXIVOpt.ps1 - removed by -Action Uninstall',
            '[swiftcast]',
            "log_dir=$LogDir",
            "sst_prefilter=$sstMode",
            "q40=$($f.q40)",
            "occl=$($f.occl)",
            'occl_avx=1',
            "posttick_prefetch=$($f.posttick)",
            'posttick_pf_dist=16',
            'posttick_pf_lines=2',
            "icm_batch=$($f.icm)",
            "dxgi_flip=$($f.flip)",
            "dxgi_tearing=$FlipTearing",
            "dxgi_buffers=$FlipBuffers",
            'dxgi_rebind_rtv=1',
            "dxgi_max_latency=$MaxLatency",
            "occl_snapshot=$($f.occlsnap)",
            "pcb_wrapper=$($f.pcbwrap)",
            'pcb_skip_zero=0',
            "pcb_decode=$($f.pcbdec)",
            "q32_batch=$($f.q32)",
            "raysphere_nosqrt=$($f.raysphere)",
            "pose_avx2=$($f.pose)",
            "cmd_sort=$($f.cmdsort)",
            "raytri_batch=$($f.raytri)",
            "alloc_lock=$($f.alloclock)",
            "posttick_skip_idle=$($f.ptskip)",
            "worker_chain_wake=$($f.chainwake)",
            "staging_pool=$($f.staging)",
            "frustum_avx2=$($f.frustum)",
            "cull_opt=$($f.cullopt)",
            "skinning_avx2=$($f.skinning)",
            'ui_tray=0',
            'stats_sec=10',
            'verify_max_calls=0',
            'verify_log_max=20'
        )
        Copy-Item -LiteralPath $src -Destination $dllDst -Force
        Set-Content -LiteralPath $iniDst -Value $ini -Encoding ASCII
        $hash = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'out\source_hash.txt') -ErrorAction SilentlyContinue)
        Write-Host ("Installed Swiftcast ({0} build, source {1}) features: {2}, dxgi_max_latency={3}" -f $Build, $hash,
            $(if ($Features.Count) { $Features -join ',' } else { 'none (pass-through)' }), $MaxLatency) -ForegroundColor Green
        Show-Status
    }

    'Uninstall' {
        Assert-GameNotRunning
        if (Test-Path -LiteralPath $dllDst) {
            if (-not (Test-OurDll $dllDst)) { throw "dinput8.dll in $GameDir is not ours; leaving it in place." }
            Remove-Item -LiteralPath $dllDst -Force
        }
        if (Test-Path -LiteralPath $iniDst) { Remove-Item -LiteralPath $iniDst -Force }
        $left = @(Get-ChildItem -LiteralPath $GameDir -File | Where-Object { $_.Name -in @('dinput8.dll', 'swiftcast.ini', 'dinput8.pdb') })
        if ($left.Count) { throw "Residual files remain: $($left.Name -join ', ')" }
        Write-Host "Uninstalled: $GameDir is back to stock (no dinput8.dll / swiftcast.ini)." -ForegroundColor Green
    }
}
