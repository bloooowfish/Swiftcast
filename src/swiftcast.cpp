// swiftcast.cpp - removable proxy DLL for ffxiv_dx11.exe: dinput8.dll (EVERCOLD BENCH) or version.dll (retail client,
// built with SWIFTCAST_PROXY_VERSION; the retail exe imports VERSION.dll statically and the slot is free there).
//
//  * Forwards every export of the proxied system DLL to %SystemRoot%\System32\<dll> (loaded lazily, never in DllMain).
//  * No build-specific address anywhere: every hook / patch / constant is found at startup by the masked AOB resolver
//    (aob.h, signatures in aob_sigs.h) and checked structurally. A target that does not resolve is left alone (its
//    feature is reported SKIPPED); TimeDateStamp / SizeOfImage are logged for diagnosis only.
//  * Runtime ON/OFF without unpatching: every patch jumps through a near relay whose 8-byte aligned destination is
//    swapped atomically between our code and the original path (an inline hook's trampoline; for the mid-function
//    patches a relocated copy of the displaced instruction, the original IntersectRaySphere, the original memcpy).
//    The game bytes are written once at startup and never again; a feature not installed at startup needs a restart.
//  * Patch integrity: the bytes we wrote are re-read for the status/UI; another mod overwriting one shows OVERWRITTEN.
//  * ui_tray=1: a separate low-priority thread with its own tray icon and native Win32 window (ui_tray.h); it never
//    touches the game's window, swap chain, Present or ResizeBuffers.
// The VA comments below are the EVERCOLD BENCH addresses of the analysis (IDA_Findings*.md), for reference only.
//  * Rank 1: inline hooks (verified prologues, near trampolines) on
//        1-A IntersectSweptSphereTriangle  0x141DCA8D0  sst_prefilter=1: v1 conservative 3D prefilter (regresses in game)
//                                                     sst_prefilter=2: v2 exact replica of the original X/Z early-out
//        1-C unpackQuaternion40           0x141FF5B80  bit-exact PSHUFB kernel
//        1-D SoftwareOcclusionInner       0x140258BF0  bit-exact AVX kernel (SSE fallback)
//  * Original4 (kernels_o4.h): cmd_sort = the command merge sort of Context.GatherCommands (0x140216DF0, entry hook
//    only); raytri_batch = the two ray-vs-leaf triangle loops 0x14213AC20 / 0x14213B300 (entry hooks, never ICM).
//  * PostTick notifier walks (posttick_prefetch=1): the three list loops of DeviceDX11.PostTick are replaced by the
//    same walk plus prefetch hints from the previous walk's node order (mid-function jmp at 0x1402280E8 /
//    0x14022816C / 0x140228502).
//  * Rank 2: DXGI flip model - IAT hooks on dxgi!CreateDXGIFactory and d3d11!D3D11CreateDevice, vtable hooks on
//        IDXGIFactory::CreateSwapChain / IDXGIFactory2::CreateSwapChainForHwnd and IDXGISwapChain::Present /
//        SetFullscreenState / ResizeBuffers. Windowed BLT swap chains become FLIP_DISCARD (fallback to the game's
//        own desc if creation fails).
//  * VERIFY_EQUIVALENCE build: every hooked call also runs the original through the trampoline, returns the
//    ORIGINAL result to the game and compares; mismatches are logged with their inputs and mark the run FAIL.
//
// Nothing in the game folder is modified. Configuration & logs: %LOCALAPPDATA%\Swiftcast (override via SWIFTCAST_INI).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <intrin.h>
#include <stdio.h>
#include <stdarg.h>
#include <atomic>
#include "kernels.h"
#include "icm_batch.h"
#include "kernels_ext.h"
#include "kernels_o4.h"
#include "alloc_opt.h"
#include "staging_pool.h"
#include "aob.h"
#pragma comment(lib, "user32.lib")   // tray UI (ui_tray.h); shell32 is loaded at run time by the UI thread
#pragma comment(lib, "gdi32.lib")

#include "core/config_log.h"
#include "core/proxy_forward.h"
#include "core/hook_engine.h"
#include "features/all_features.h"
#include "core/aob_bind.h"

static SRWLOCK g_jsonLock = SRWLOCK_INIT;
static HANDLE g_statsStop = nullptr;

static void appendf(char* dst, size_t cap, int& o, const char* fmt, ...)
{
    if (!dst || cap == 0 || o < 0 || (size_t)o >= cap) return;
    va_list ap; va_start(ap, fmt);
    const int r = vsnprintf(dst + o, cap - (size_t)o, fmt, ap);
    va_end(ap);
    if (r < 0) { dst[o] = 0; return; }
    const size_t avail = cap - 1 - (size_t)o;
    o += ((size_t)r < avail) ? r : (int)avail;
}

static void write_result_json(bool final)
{
    if (!g_cfg.logDir[0]) return;
    wchar_t path[MAX_PATH];
    if (_snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\swiftcast_last_result_%hs.json", g_cfg.logDir, BUILD_KIND) < 0) return;
    char buf[32768];
    char pt[512];
    snprintf(pt, sizeof(pt), "  \"posttick\": {\"calls\": %lld, \"nodes\": %lld, \"max_nodes\": %lld, \"hint_hits\": %lld, \"order_mismatches\": %lld, \"mismatches\": %lld, "
             "\"skip_walks\": %lld, \"skip_active_nodes\": %lld, \"skip_audits\": %lld, \"skip_audit_fails\": %lld},\n"
             "  \"culling_mgr_mod64\": %d,\n",
             g_nt.walks.load(), g_nt.nodes.load(), g_nt.maxLen.load(), g_nt.hits.load(), g_nt.orderMismatch.load(), g_nt.orderMismatch.load(),
             g_nt.skipWalks.load(), g_nt.skipActiveNodes.load(), g_nt.skipAudits.load(), g_nt.skipAuditFails.load(),
             g_cullMod.load());
    char ic[512];
    char ff[8192];
    char feat[8192];
    int fo = 0; feat[0] = 0;
    appendf(feat, sizeof(feat), fo, "  \"features\": {");
    for (int f = 0; f < F_COUNT && fo < (int)sizeof(feat) - 160; ++f)
        appendf(feat, sizeof(feat) - 160, fo, "%s\"%s\": %d", f ? ", " : "", kFeat[f].key, g_cfg.feat[f]);
    appendf(feat, sizeof(feat) - 4, fo,
            "%s\"occl_avx\": %d, \"pcb_skip_zero\": %d, \"dxgi_flip\": %d, \"dxgi_max_latency\": %d},\n",
            F_COUNT > 0 ? ", " : "", (int)g_occlUseAvx, g_cfg.pcbSkipZero, g_cfg.flip, g_cfg.maxLatency);
    if (fo < (int)sizeof(feat) - 32) {
        appendf(feat, sizeof(feat), fo, "  \"status\": ");
        const int rem = (int)sizeof(feat) - fo - 4;
        if (rem > 0) {
            const int sn = status_json(feat + fo, rem);
            if (sn > 0) fo += (sn < rem) ? sn : rem - 1;
        }
        appendf(feat, sizeof(feat), fo, ",\n");
    }
#ifdef VERIFY_EQUIVALENCE
    {
        int o = 0; ff[0] = 0;
        for (int f = 0; f < F_COUNT; ++f) {
            const FeatureOps* op = feature_ops(f);
            if (!op || !op->jsonKey || !op->fstats) continue;
            FStats* fs = op->fstats();
            if (!fs) continue;
            const bool inst = op->is_installed ? op->is_installed() : g_feat[f].installed;
            appendf(ff, sizeof(ff), o,
                    "  \"%s\": {\"installed\": %d, \"calls\": %lld, \"verified\": %lld, \"ok\": %lld, \"mismatches\": %lld, \"fallbacks\": %lld, \"unverified\": %lld},\n",
                    op->jsonKey, inst ? 1 : 0, fs->calls.load(), fs->verified.load(), fs->ok.load(), fs->mismatches.load(), fs->fallbacks.load(), fs->unverified.load());
        }
        appendf(ff, sizeof(ff), o,
                "  \"chainwake\": {\"main_calls\": %lld, \"main_events\": %lld, \"chain_wakes\": %lld},\n"
                "  \"staging\": {\"reused\": %lld, \"pool_hits\": %lld, \"pool_misses\": %lld, \"pool_pushes\": %lld, \"pool_overflows\": %lld},\n"
                "  \"occl_prepare_calls\": %lld,\n  \"dxgi_latency\": {\"before\": %d, \"applied\": %d},\n"
                "  \"dlss\": {\"override\": %d, \"eval_frames\": %lld, \"recreates\": %lld, \"rcas_dispatches\": %lld},\n"
                "  \"perceptual\": {\"v28_state\": \"%s\", \"v28_on\": %d, \"v28_interval\": %d, \"v28_renders\": %lld, \"v28_skips\": %lld, \"v28_bypasses\": %lld, "
                "\"csm_state\": \"%s\", \"csm_on\": %d, \"csm_renders\": %lld, \"csm_skips\": %lld, \"csm_draws_skipped\": %lld, \"csm_bypasses\": %lld, "
                "\"refract_state\": \"%s\", \"refract_on\": %d, \"refract_copies\": %lld, \"refract_coalesced\": %lld, \"refract_bypasses\": %lld, "
                "\"crowd_state\": \"%s\", \"crowd_on\": %d, \"crowd_calls\": %lld, \"crowd_same_hits\": %lld, \"crowd_alt_hits\": %lld, \"crowd_misses\": %lld, \"crowd_bypasses\": %lld, "
                "\"auto_bypass\": %d, \"bypass_mask\": %u, \"bypass_frames\": %lld},\n",
                g_chainMainCalls.load(), g_chainMainEvents.load(), g_chainWorkerEvents.load(),
                g_stagingPool.reused.load(), g_stagingPool.poolHits.load(), g_stagingPool.poolMisses.load(),
                g_stagingPool.poolPushes.load(), g_stagingPool.poolOverflows.load(),
                g_occlPrepCalls.load(), g_latBefore.load(), g_latApplied.load(),
                dlss_bridge::g_dlss.overrideOn.load(), dlss_bridge::g_dlss.evalFrames.load(),
                dlss_bridge::g_dlss.recreates.load(), dlss_bridge::g_dlss.rcasDispatches.load(),
                gpu_perceptual::v28_state_str(), gpu_perceptual::g_p.v28On.load(), gpu_perceptual::g_p.movingInterval.load(),
                gpu_perceptual::g_p.v28Renders.load(), gpu_perceptual::g_p.v28Skips.load(), gpu_perceptual::g_p.v28Bypasses.load(),
                gpu_perceptual::csm_state_str(), gpu_perceptual::g_p.csmOn.load(),
                gpu_perceptual::g_p.csmRenders.load(), gpu_perceptual::g_p.csmSkips.load(),
                gpu_perceptual::g_p.csmDrawsSkipped.load(), gpu_perceptual::g_p.csmBypasses.load(),
                gpu_perceptual::refract_state_str(), gpu_perceptual::g_p.refractOn.load(),
                gpu_perceptual::g_p.refractCopies.load(), gpu_perceptual::g_p.refractCoalesced.load(), gpu_perceptual::g_p.refractBypasses.load(),
                gpu_perceptual::crowd_state_str(), gpu_perceptual::g_p.crowdOn.load(),
                gpu_perceptual::g_p.crowdCalls.load(), gpu_perceptual::g_p.crowdSameFrameHits.load(),
                gpu_perceptual::g_p.crowdAltFrameHits.load(), gpu_perceptual::g_p.crowdMisses.load(), gpu_perceptual::g_p.crowdBypasses.load(),
                gpu_perceptual::g_p.autoBypass.load(), gpu_perceptual::g_p.activeBypassMask.load(), gpu_perceptual::g_p.bypassFrames.load());
    }
#else
    {
        int o = 0; ff[0] = 0;
        appendf(ff, sizeof(ff), o, "  \"final_hooks\": {");
        bool first = true;
        for (int f = 0; f < F_COUNT && o < (int)sizeof(ff) - 256; ++f) {
            const FeatureOps* op = feature_ops(f);
            if (!op || !op->jsonKey) continue;
            const bool inst = op->is_installed ? op->is_installed() : g_feat[f].installed;
            appendf(ff, sizeof(ff) - 256, o, "%s\"%s\": %d", first ? "" : ", ", op->jsonKey, inst ? 1 : 0);
            first = false;
            if (op->write_extra_final_json && o < (int)sizeof(ff) - 256) {
                const size_t capLeft = (sizeof(ff) - 256) - (size_t)o;
                const int extra = op->write_extra_final_json(ff + o, capLeft);
                if (extra > 0) o += ((size_t)extra < capLeft) ? extra : (int)(capLeft - 1);
            }
        }
        appendf(ff, sizeof(ff), o,
                "},\n"
                "  \"chainwake\": {\"main_calls\": %lld, \"main_events\": %lld, \"chain_wakes\": %lld},\n"
                "  \"staging\": {\"reused\": %lld, \"pool_hits\": %lld, \"pool_misses\": %lld, \"pool_pushes\": %lld, \"pool_overflows\": %lld},\n"
                "  \"dxgi_latency\": {\"before\": %d, \"applied\": %d},\n"
                "  \"dlss\": {\"override\": %d, \"eval_frames\": %lld, \"recreates\": %lld, \"rcas_dispatches\": %lld},\n"
                "  \"perceptual\": {\"v28_state\": \"%s\", \"v28_on\": %d, \"v28_interval\": %d, \"v28_renders\": %lld, \"v28_skips\": %lld, \"v28_bypasses\": %lld, "
                "\"csm_state\": \"%s\", \"csm_on\": %d, \"csm_renders\": %lld, \"csm_skips\": %lld, \"csm_draws_skipped\": %lld, \"csm_bypasses\": %lld, "
                "\"refract_state\": \"%s\", \"refract_on\": %d, \"refract_copies\": %lld, \"refract_coalesced\": %lld, \"refract_bypasses\": %lld, "
                "\"crowd_state\": \"%s\", \"crowd_on\": %d, \"crowd_calls\": %lld, \"crowd_same_hits\": %lld, \"crowd_alt_hits\": %lld, \"crowd_misses\": %lld, \"crowd_bypasses\": %lld, "
                "\"auto_bypass\": %d, \"bypass_mask\": %u, \"bypass_frames\": %lld},\n",
                g_chainMainCalls.load(), g_chainMainEvents.load(), g_chainWorkerEvents.load(),
                g_stagingPool.reused.load(), g_stagingPool.poolHits.load(), g_stagingPool.poolMisses.load(),
                g_stagingPool.poolPushes.load(), g_stagingPool.poolOverflows.load(),
                g_latBefore.load(), g_latApplied.load(),
                dlss_bridge::g_dlss.overrideOn.load(), dlss_bridge::g_dlss.evalFrames.load(),
                dlss_bridge::g_dlss.recreates.load(), dlss_bridge::g_dlss.rcasDispatches.load(),
                gpu_perceptual::v28_state_str(), gpu_perceptual::g_p.v28On.load(), gpu_perceptual::g_p.movingInterval.load(),
                gpu_perceptual::g_p.v28Renders.load(), gpu_perceptual::g_p.v28Skips.load(), gpu_perceptual::g_p.v28Bypasses.load(),
                gpu_perceptual::csm_state_str(), gpu_perceptual::g_p.csmOn.load(),
                gpu_perceptual::g_p.csmRenders.load(), gpu_perceptual::g_p.csmSkips.load(),
                gpu_perceptual::g_p.csmDrawsSkipped.load(), gpu_perceptual::g_p.csmBypasses.load(),
                gpu_perceptual::refract_state_str(), gpu_perceptual::g_p.refractOn.load(),
                gpu_perceptual::g_p.refractCopies.load(), gpu_perceptual::g_p.refractCoalesced.load(), gpu_perceptual::g_p.refractBypasses.load(),
                gpu_perceptual::crowd_state_str(), gpu_perceptual::g_p.crowdOn.load(),
                gpu_perceptual::g_p.crowdCalls.load(), gpu_perceptual::g_p.crowdSameFrameHits.load(),
                gpu_perceptual::g_p.crowdAltFrameHits.load(), gpu_perceptual::g_p.crowdMisses.load(), gpu_perceptual::g_p.crowdBypasses.load(),
                gpu_perceptual::g_p.autoBypass.load(), gpu_perceptual::g_p.activeBypassMask.load(), gpu_perceptual::g_p.bypassFrames.load());
    }
#endif
    char logUtf8[MAX_PATH * 4], logEsc[MAX_PATH * 8];
    utf8_from_wide(g_logPath, logUtf8, sizeof(logUtf8));
    json_escape_utf8(logUtf8, logEsc, sizeof(logEsc));
#ifdef VERIFY_EQUIVALENCE
    snprintf(ic, sizeof(ic), "  \"icm\":  {\"installed\": %d, \"calls\": %lld, \"fallbacks\": %lld, \"tris\": %lld, \"rej_xz\": %lld, \"hits\": %lld, "
             "\"verified\": %lld, \"lane_mismatches\": %lld, \"orig_mismatches\": %lld, \"hit_no_write\": %lld, \"input_changed\": %lld, \"mismatches\": %lld},\n",
             o_ICM ? 1 : 0, g_vICM.calls.load(), g_icmFallbacks.load(), g_vICM.tris.load(), g_vICM.rejXz.load(), g_vICM.hits.load(), g_vICM.compared.load(),
             g_vICM.laneMismatch.load(), g_vICM.origMismatch.load(), g_vICM.hitNoWrite.load(), g_vICM.inputChanged.load(), icm_mismatches());
    const long long mm = g_vSST.mismatches + g_vQ40.mismatches + g_vOCCL.mismatches + g_nt.orderMismatch + icm_mismatches() + fin_mismatches();
    const char* result = mm ? "FAIL" : "PASS";
    int n = snprintf(buf, sizeof(buf),
        "{\n  \"build\": \"%s\",\n  \"version\": \"%s\",\n  \"source_hash\": \"%s\",\n  \"pid\": %lu,\n  \"final\": %s,\n  \"result\": \"%s\",\n"
        "%s"
        "  \"sst\":  {\"mode\": %d, \"calls\": %lld, \"pass\": %lld, \"rej_xz\": %lld, \"rej_aabb\": %lld, \"rej_facing\": %lld, \"rej_behind\": %lld, \"verified\": %lld, \"mismatches\": %lld, \"side_effect_writes\": %lld},\n"
        "  \"q40\":  {\"calls\": %lld, \"verified\": %lld, \"bit_exact\": %lld, \"within_tol\": %lld, \"mismatches\": %lld},\n"
        "  \"occl\": {\"calls\": %lld, \"verified\": %lld, \"bit_exact\": %lld, \"within_tol\": %lld, \"mismatches\": %lld},\n"
        "%s%s%s  \"frames\": %lld,\n  \"log\": \"%s\"\n}\n",
        BUILD_KIND, SWIFTCAST_VERSION, SOURCE_HASH, GetCurrentProcessId(), final ? "true" : "false", result, feat, g_cfg.sst, g_vSST.calls.load(), g_vSST.rej[0].load(), g_vSST.rejXz.load(),
        g_cfg.sst == 2 ? 0LL : g_vSST.rej[1].load(), g_cfg.sst == 2 ? 0LL : g_vSST.rej[2].load(), g_cfg.sst == 2 ? 0LL : g_vSST.rej[3].load(), g_vSST.compared.load(), g_vSST.mismatches.load(),
        g_vSST.sideEffects.load(), g_vQ40.calls.load(), g_vQ40.compared.load(), g_vQ40.bitExact.load(), g_vQ40.withinTol.load(),
        g_vQ40.mismatches.load(), g_vOCCL.calls.load(), g_vOCCL.compared.load(), g_vOCCL.bitExact.load(), g_vOCCL.withinTol.load(),
        g_vOCCL.mismatches.load(), pt, ic, ff, g_swap.frames.load(), logEsc);
#else
    snprintf(ic, sizeof(ic), "  \"icm\":  {\"installed\": %d, \"fallbacks\": %lld},\n", o_ICM ? 1 : 0, g_icmFallbacks.load());
    int n = snprintf(buf, sizeof(buf),
        "{\n  \"build\": \"%s\",\n  \"version\": \"%s\",\n  \"source_hash\": \"%s\",\n  \"pid\": %lu,\n  \"final\": %s,\n"
        "%s%s%s%s  \"frames\": %lld,\n  \"tearing_frames\": %lld,\n  \"log\": \"%s\"\n}\n",
        BUILD_KIND, SWIFTCAST_VERSION, SOURCE_HASH, GetCurrentProcessId(), final ? "true" : "false", feat, pt, ic, ff, g_swap.frames.load(),
        g_swap.tearingFrames.load(), logEsc);
#endif
    if (n <= 0) return;
    const DWORD len = (DWORD)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
    if (g_detaching.load(std::memory_order_acquire)) {
        if (!TryAcquireSRWLockExclusive(&g_jsonLock)) return;
    } else {
        AcquireSRWLockExclusive(&g_jsonLock);
    }
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, buf, len, &w, nullptr); CloseHandle(h); }
    ReleaseSRWLockExclusive(&g_jsonLock);
}

static void log_stats()
{
#ifdef VERIFY_EQUIVALENCE
    log_kstats("SST", g_vSST, true);
    log_kstats("q40", g_vQ40, false);
    log_kstats("occl", g_vOCCL, false);
    if (o_ICM) {
        const long long tr = g_vICM.tris.load();
        logf("stats ICM   calls=%lld fallbacks=%lld tris=%lld rejXZ=%lld (%.2f%%) hits=%lld | verified=%lld laneMismatch=%lld origMismatch=%lld "
             "hitNoWrite=%lld inputChanged=%lld", g_vICM.calls.load(), g_icmFallbacks.load(), tr, g_vICM.rejXz.load(),
             tr ? 100.0 * g_vICM.rejXz.load() / tr : 0.0, g_vICM.hits.load(), g_vICM.compared.load(), g_vICM.laneMismatch.load(),
             g_vICM.origMismatch.load(), g_vICM.hitNoWrite.load(), g_vICM.inputChanged.load());
    }
    for (int f = 0; f < F_COUNT; ++f) {
        const FeatureOps* op = feature_ops(f);
        if (!op || !op->logName || !op->fstats) continue;
        const bool inst = op->is_installed ? op->is_installed() : g_feat[f].installed;
        if (inst) {
            if (FStats* fs = op->fstats()) log_fstats(op->logName, *fs);
        }
    }
#else
    if (o_ICM) logf("stats ICM   batched, fallbacks=%lld", g_icmFallbacks.load());
    if (o_Q32C || o_Pose) logf("stats final q32 fallbacks=%lld pose fallbacks=%lld", g_q32Fallbacks.load(), g_poseFallbacks.load());
#endif
    if (o_WakeAll) logf("stats chainwake mainCalls=%lld mainEvents=%lld chainWakes=%lld spinReclaims=%lld skipScans=%lld",
                        g_chainMainCalls.load(), g_chainMainEvents.load(), g_chainWorkerEvents.load(),
                        g_chainSpinReclaims.load(), g_chainSkipScans.load());
    if (o_UploadSrb) logf("stats staging reused=%lld hits=%lld misses=%lld pushes=%lld overflows=%lld regHits=%lld",
                          g_stagingPool.reused.load(), g_stagingPool.poolHits.load(), g_stagingPool.poolMisses.load(),
                          g_stagingPool.poolPushes.load(), g_stagingPool.poolOverflows.load(),
                          g_stagingPool.regHits.load());
    if (o_BoneSpinAcquire) logf("stats bonespin calls=%lld contended=%lld yields=%lld",
                                g_boneSpinCalls.load(), g_boneSpinContended.load(), g_boneSpinYields.load());
    if (g_occlSnapOn) logf("stats occl snapshot: PrepareOcclusion calls=%lld", g_occlPrepCalls.load());
    if (g_gpuExecHooksInstalled || o_QueryRingPoll || g_gpuBatchInstalled) {
        logf("stats gpu   copy=%lld (elided=%lld) shadowHits=%lld (zeroCopy=%lld swaps=%lld restores=%lld allocs=%lld tiny=%lld) queryReady=%lld (deferred=%lld flushes=%lld) batchRt=%lld srvUnbinds=%lld uavCalls=%lld (saved=%lld) vpSaved=%lld scSaved=%lld",
             g_gpuCopyCalls.load(), g_gpuCopyElided.load(),
             g_gpuShadowHits.load(), g_gpuShadowZeroCopy.load(), g_gpuShadowSrvSwaps.load(),
             g_gpuShadowRestores.load(), g_gpuShadowAllocs.load(), g_gpuShadowSkippedTiny.load(),
             g_gpuQueryReady.load(), g_gpuQueryDeferred.load(), g_gpuQueryFlushes.load(),
             g_gpuBatchRtCalls.load(), g_gpuBatchSrvUnbinds.load(), g_gpuBatchUavCalls.load(), g_gpuBatchUavSaved.load(),
             g_gpuBatchVpSaved.load(), g_gpuBatchScissorSaved.load());
    }
    if (gpu_perceptual::g_p.v28Installed || gpu_perceptual::g_p.csmInstalled ||
        gpu_perceptual::g_p.refractInstalled || gpu_perceptual::g_p.crowdInstalled) {
        logf("stats perceptual v28=%s(on=%d iv=%d renders=%lld skips=%lld bypass=%lld)"
             " csm=%s(on=%d renders=%lld skips=%lld draws=%lld bypass=%lld)"
             " refract=%s(on=%d copies=%lld coal=%lld bypass=%lld)"
             " crowd=%s(on=%d calls=%lld same=%lld alt=%lld miss=%lld bypass=%lld)"
             " bypassFrames=%lld mask=0x%X",
             gpu_perceptual::v28_state_str(), gpu_perceptual::g_p.v28On.load(), gpu_perceptual::g_p.movingInterval.load(),
             gpu_perceptual::g_p.v28Renders.load(), gpu_perceptual::g_p.v28Skips.load(), gpu_perceptual::g_p.v28Bypasses.load(),
             gpu_perceptual::csm_state_str(), gpu_perceptual::g_p.csmOn.load(),
             gpu_perceptual::g_p.csmRenders.load(), gpu_perceptual::g_p.csmSkips.load(),
             gpu_perceptual::g_p.csmDrawsSkipped.load(), gpu_perceptual::g_p.csmBypasses.load(),
             gpu_perceptual::refract_state_str(), gpu_perceptual::g_p.refractOn.load(),
             gpu_perceptual::g_p.refractCopies.load(), gpu_perceptual::g_p.refractCoalesced.load(), gpu_perceptual::g_p.refractBypasses.load(),
             gpu_perceptual::crowd_state_str(), gpu_perceptual::g_p.crowdOn.load(),
             gpu_perceptual::g_p.crowdCalls.load(), gpu_perceptual::g_p.crowdSameFrameHits.load(),
             gpu_perceptual::g_p.crowdAltFrameHits.load(), gpu_perceptual::g_p.crowdMisses.load(), gpu_perceptual::g_p.crowdBypasses.load(),
             gpu_perceptual::g_p.bypassFrames.load(), gpu_perceptual::g_p.activeBypassMask.load());
    }
    if (g_cfg.posttick) {
        const long long w = g_nt.walks.load(), nn = g_nt.nodes.load(), sw = g_nt.skipWalks.load(), sa = g_nt.skipActiveNodes.load();
        logf("stats posttick walks=%lld nodes/walk=%.1f maxNodes=%lld hintHit=%.1f%% orderMismatch=%lld | skipWalks=%lld active/walk=%.1f audits=%lld auditFails=%lld",
             w, w ? (double)nn / w : 0.0, g_nt.maxLen.load(), nn ? 100.0 * g_nt.hits.load() / nn : 0.0, g_nt.orderMismatch.load(),
             sw, sw ? (double)sa / sw : 0.0, g_nt.skipAudits.load(), g_nt.skipAuditFails.load());
    }
    if (g_swap.sc)
        logf("stats dxgi frames=%lld tearingFlagFrames=%lld failedPresents=%lld", g_swap.frames.load(), g_swap.tearingFrames.load(),
             g_swap.failed.load());
    if (dlss_bridge::g_dlss.installed.load() || dlss_bridge::g_dlss.conflictOptiScaler.load()) {
        uint16_t dv[4] = {};
        AcquireSRWLockShared(&dlss_bridge::g_dlss.statusLock);
        memcpy(dv, dlss_bridge::g_dlss.loadedVer, sizeof(dv));
        ReleaseSRWLockShared(&dlss_bridge::g_dlss.statusLock);
        logf("stats dlss override=%d conflict=%d ver=%u.%u.%u.%u eval=%lld recreates=%lld rcas=%lld in=%ux%u cfg=%ux%u->%ux%u preset=%s",
             dlss_bridge::g_dlss.overrideOn.load(), dlss_bridge::g_dlss.conflictOptiScaler.load() ? 1 : 0,
             dv[0], dv[1], dv[2], dv[3], dlss_bridge::g_dlss.evalFrames.load(), dlss_bridge::g_dlss.recreates.load(),
             dlss_bridge::g_dlss.rcasDispatches.load(),
             dlss_bridge::g_dlss.evalInW.load(), dlss_bridge::g_dlss.evalInH.load(),
             dlss_bridge::g_dlss.renderW.load(), dlss_bridge::g_dlss.renderH.load(),
             dlss_bridge::g_dlss.outW.load(), dlss_bridge::g_dlss.outH.load(),
             dlss_bridge::preset_label_a(dlss_bridge::g_dlss.activePreset.load()));
    }
}

static DWORD WINAPI stats_thread(void*)
{
#ifndef SWIFTCAST_SELFTEST
    HMODULE selfRef = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void*)&stats_thread, &selfRef);
#endif
    const DWORD periodMs = g_cfg.statsSec > 4294967 ? 4294967000u : (DWORD)g_cfg.statsSec * 1000u;
    for (;;) {
        if (g_detaching.load(std::memory_order_acquire)) break;
        if (g_statsStop) {
            if (WaitForSingleObject(g_statsStop, periodMs) != WAIT_TIMEOUT) break;
        } else {
            Sleep(periodMs);
        }
        if (g_detaching.load(std::memory_order_acquire)) break;
        log_stats();
        write_result_json(false);
    }
#ifndef SWIFTCAST_SELFTEST
    if (selfRef) FreeLibraryAndExitThread(selfRef, 0);
#endif
    return 0;
}

static bool g_active;
#include "ui/ui_tray.h"

static void startup()
{
    g_startTick = GetTickCount64();
    wchar_t exe[MAX_PATH] = {};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (exeLen == 0 || exeLen >= MAX_PATH) return;
    const wchar_t* exeName = wcsrchr(exe, L'\\'); exeName = exeName ? exeName + 1 : exe;
    if (_wcsicmp(exeName, L"ffxiv_dx11.exe") != 0) return;   // other processes: pure pass-through proxy

    load_config();
    open_log();
    uint8_t* base = (uint8_t*)GetModuleHandleW(nullptr);
    char exeUtf8[MAX_PATH * 4];
    utf8_from_wide(exe, exeUtf8, sizeof(exeUtf8));
    logf("swiftcast %s build=%s source=%s proxy=%s pid=%lu exe=%s base=%p", SWIFTCAST_VERSION, BUILD_KIND, SOURCE_HASH, PROXY_DLL_NAME,
         GetCurrentProcessId(), exeUtf8, base);
    {
        char iniUtf8[MAX_PATH * 4], logDirUtf8[MAX_PATH * 4];
        utf8_from_wide(g_cfg.iniPath, iniUtf8, sizeof(iniUtf8));
        utf8_from_wide(g_cfg.logDir, logDirUtf8, sizeof(logDirUtf8));
        char cfgLine[3072];
        int co = 0; cfgLine[0] = 0;
        appendf(cfgLine, sizeof(cfgLine), co, "config: ini=%s log_dir=%s%s", iniUtf8, logDirUtf8,
                g_cfg.migratedLegacyIni ? " (migrated)" : "");
        for (int f = 0; f < F_COUNT && co < (int)sizeof(cfgLine) - 48; ++f)
            appendf(cfgLine, sizeof(cfgLine), co, " %s=%d", kFeat[f].key, g_cfg.feat[f]);
        appendf(cfgLine, sizeof(cfgLine), co,
                " occl_avx=%d posttick_pf_dist=%d posttick_pf_lines=%d pcb_skip_zero=%d"
                " dxgi_flip=%d dxgi_tearing=%d dxgi_buffers=%d dxgi_rebind_rtv=%d dxgi_max_latency=%d"
                " gpu_v28=%d gpu_v28_iv=%d gpu_csm_far=%d gpu_refract=%d cpu_crowd_anim=%d gpu_auto_bypass=%d ui_tray=%d stats_sec=%d verify_max_calls=%lld",
                g_cfg.occlAvx, g_cfg.ptDist, g_cfg.ptLines, g_cfg.pcbSkipZero,
                g_cfg.flip, g_cfg.flipTearing, g_cfg.flipBuffers, g_cfg.flipRebind, g_cfg.maxLatency,
                g_cfg.gpuV28, g_cfg.gpuV28Interval, g_cfg.gpuCsmFar, g_cfg.gpuRefract, g_cfg.cpuCrowdAnim, g_cfg.gpuAutoBypass, g_cfg.ui, g_cfg.statsSec, g_cfg.verifyMaxCalls);
        logf("%s", cfgLine);
    }
    // No build gate: every target is found by its masked signature and checked structurally; a target that does not
    // resolve disables only its own feature. The TimeDateStamp is logged as a label.
    resolve_image(base);
    log_resolution();
    int r[4]; __cpuid(r, 1);
    const bool ssse3 = (r[2] & (1 << 9)) != 0, sse41 = (r[2] & (1 << 19)) != 0, avx = os_avx();
    int r7[4]; __cpuidex(r7, 7, 0);
    const bool avx2 = avx && (r7[1] & (1 << 5)) != 0;
    logf("cpu: ssse3=%d sse4.1=%d avx(os)=%d avx2=%d", (int)ssse3, (int)sse41, (int)avx, (int)avx2);
    g_occlUseAvx = avx && g_cfg.occlAvx;
    g_active = true;
    g_imageBase = base;
    const CpuCaps cpu = {ssse3, sse41, avx, avx2};
    for (int f = 0; f < F_COUNT; ++f) {
        const FeatureOps* op = feature_ops(f);
        const int req = (op && op->requested) ? op->requested() : g_cfg.feat[f];
        g_feat[f].requested = req;
        if (req && op && op->setup) op->setup(base, cpu);
    }
    dxgi_install(base);
    gpu_dlss_install(base);
    gpu_perceptual_install(base);
    for (int f = 0; f < F_COUNT; ++f) logf("feature %-18s %s%s", kFeat[f].key, feat_state(f), g_feat[f].installed && !g_feat[f].runtime ? " (fixed at startup)" : "");
    write_result_json(false);
    if (g_cfg.statsSec > 0) {
        g_statsStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE t = CreateThread(nullptr, 0, stats_thread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
        else if (g_statsStop) { CloseHandle(g_statsStop); g_statsStop = nullptr; }
    }
    if (g_cfg.ui) ui_start(false);   // the thread runs once the loader lock is released
}

// ------------------------------------------------------------------------------------------------
// C exports (both proxies): status as JSON text, runtime switch by ini key.
// ------------------------------------------------------------------------------------------------
extern "C" __declspec(noinline) int __cdecl swiftcast_get_status(char* buf, int cap) { return status_json(buf, cap); }
extern "C" __declspec(noinline) int __cdecl swiftcast_set_feature(const char* key, int on)
{
    if (key) {
        if (strcmp(key, "gpu_v28_shadow_throttle") == 0) return gpu_perceptual_set_v28(on != 0);
        if (strcmp(key, "gpu_csm_far_throttle") == 0) return gpu_perceptual_set_csm(on != 0);
        if (strcmp(key, "gpu_refract_coalesce") == 0) return gpu_perceptual_set_refract(on != 0);
        if (strcmp(key, "cpu_crowd_anim_throttle") == 0) return gpu_perceptual_set_crowd(on != 0);
    }
    return feature_set(feature_index(key), on != 0);
}

#ifndef SWIFTCAST_SELFTEST
BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hinst;
        DisableThreadLibraryCalls(hinst);
        startup();
    } else if (reason == DLL_PROCESS_DETACH) {
        const bool terminating = (reserved != nullptr);
        g_detaching.store(true, std::memory_order_release);
        if (!terminating) {
            if (g_statsStop) SetEvent(g_statsStop);
            if (g_active) {
                log_stats();
                write_result_json(true);
                logf("process detach after %.1f s", (GetTickCount64() - g_startTick) / 1000.0);
                gpu_exec_shutdown();
                crowd_anim_shutdown();
                gpu_dlss_shutdown();
                staging_pool_drain();
            }
            ui_detach(false);
            AcquireSRWLockExclusive(&g_logLock);
            if (g_log != INVALID_HANDLE_VALUE) { CloseHandle(g_log); g_log = INVALID_HANDLE_VALUE; }
            ReleaseSRWLockExclusive(&g_logLock);
            if (g_statsStop) { CloseHandle(g_statsStop); g_statsStop = nullptr; }
        } else {
            if (g_active) {
                write_result_json(true);
                if (TryAcquireSRWLockExclusive(&g_logLock)) {
                    ReleaseSRWLockExclusive(&g_logLock);
                    log_stats();
                    logf("process detach after %.1f s", (GetTickCount64() - g_startTick) / 1000.0);
                }
            }
            ui_detach(true);
            if (TryAcquireSRWLockExclusive(&g_logLock)) {
                if (g_log != INVALID_HANDLE_VALUE) { CloseHandle(g_log); g_log = INVALID_HANDLE_VALUE; }
                ReleaseSRWLockExclusive(&g_logLock);
            }
        }
    }
    return TRUE;
}
#endif  // SWIFTCAST_SELFTEST
