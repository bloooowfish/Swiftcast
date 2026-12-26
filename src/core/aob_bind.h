#pragma once

// ------------------------------------------------------------------------------------------------
// AOB resolution binding -> every feature's HookDef / RangeDef / SiteDef + status JSON
// ------------------------------------------------------------------------------------------------
#define SWIFTCAST_FEATURE_OP(E, fld, key, tgt, dep, iniOn, col, ord, ops) ops,
static const FeatureOps kFeatureOps[F_COUNT] = { SWIFTCAST_FEATURES(SWIFTCAST_FEATURE_OP) };
#undef SWIFTCAST_FEATURE_OP
static const FeatureOps* feature_ops(int f) { return (f >= 0 && f < F_COUNT) ? &kFeatureOps[f] : nullptr; }

static int resolve_image(uint8_t* base)
{
    aob::resolve(base, &g_res);
    for (int f = 0; f < F_COUNT; ++f) if (kFeatureOps[f].bind) kFeatureOps[f].bind(g_res);
    gpu_dlss_bind(g_res);
    gpu_perceptual_bind(g_res);
    return g_res.resolved();
}

static void log_resolution()
{
    const aob::Result& r = g_res;
    logf("aob: %s (TimeDateStamp 0x%08X SizeOfImage 0x%X), .text 0x%X+0x%X, one-pass scan %.1f ms, %d/%d targets resolved",
         exe_kind(r.im.timeDateStamp, r.im.sizeOfImage), r.im.timeDateStamp, r.im.sizeOfImage, r.im.textRva, r.im.textSize, r.scanMs,
         r.resolved(), (int)aob::T_COUNT);
    for (int t = 0; t < aob::T_COUNT; ++t)
        logf("aob: %-9s %-36s %s%s%08X  %s", aob::kTargetName[t], aob::kTargetDesc[t], r.ok[t] ? "OK  " : "--  ", r.ok[t] ? "+" : " ",
             r.ok[t] ? r.rva[t] : 0u, r.why[t]);
    for (int f = 0; f < F_COUNT; ++f) if (kFeatureOps[f].log_res) kFeatureOps[f].log_res(r);
}

// feature state as text (log, JSON, UI): OK / SKIPPED (pattern) / DISABLED (ini or setup)
static const char* feat_state(int f)
{
    const FeatState& s = g_feat[f];
    if (!feat_resolved(f)) return "SKIPPED";
    if (!s.requested) return "DISABLED";
    if (!s.installed) return "FAILED";
    if (!feat_intact(f)) return "OVERWRITTEN";
    return s.on.load() ? "ON" : "OFF";
}

// reason text for JSON: quotes and backslashes are replaced (the result writer doubles every backslash it sees)
static int json_esc(char* d, size_t n, const char* s)
{
    size_t j = 0;
    for (; *s && j + 1 < n; ++s) d[j++] = *s == '"' ? '\'' : *s == '\\' ? '/' : *s;
    d[j] = 0;
    return (int)j;
}

// Status as JSON text (exported; also written into the result json).
static int status_json(char* out, int cap)
{
    if (!out || cap <= 0) return 0;
    const aob::Result& r = g_res;
    int o = snprintf(out, cap, "{\"version\": \"%s\", \"build\": \"%s\", \"source_hash\": \"%s\", \"exe\": \"%s\", \"time_date_stamp\": \"0x%08X\", "
                     "\"size_of_image\": \"0x%X\", \"scan_ms\": %.2f, \"resolved\": %d, \"targets\": [",
                     SWIFTCAST_VERSION, BUILD_KIND, SOURCE_HASH, exe_kind(r.im.timeDateStamp, r.im.sizeOfImage), r.im.timeDateStamp, r.im.sizeOfImage,
                     r.scanMs, r.resolved());
    for (int t = 0; t < aob::T_COUNT && o < cap; ++t) {
        char w[200]; json_esc(w, sizeof(w), r.why[t]);
        o += snprintf(out + o, cap - o, "%s{\"name\": \"%s\", \"ok\": %d, \"rva\": \"0x%X\", \"why\": \"%s\"}", t ? ", " : "", aob::kTargetName[t],
                      r.ok[t] ? 1 : 0, r.ok[t] ? r.rva[t] : 0u, w);
    }
    if (o < cap) o += snprintf(out + o, cap - o, "], \"features\": [");
    for (int f = 0; f < F_COUNT && o < cap; ++f)
        o += snprintf(out + o, cap - o, "%s{\"key\": \"%s\", \"state\": \"%s\", \"requested\": %d, \"installed\": %d, \"on\": %d, \"runtime\": %d}",
                      f ? ", " : "", kFeat[f].key, feat_state(f), g_feat[f].requested, g_feat[f].installed ? 1 : 0, (int)g_feat[f].on.load(),
                      g_feat[f].runtime ? 1 : 0);
    if (o < cap) {
        uint16_t dv[4] = {};
        AcquireSRWLockShared(&dlss_bridge::g_dlss.statusLock);
        memcpy(dv, dlss_bridge::g_dlss.loadedVer, sizeof(dv));
        ReleaseSRWLockShared(&dlss_bridge::g_dlss.statusLock);
        o += snprintf(out + o, cap - o,
                      "], \"dxgi_flip\": %d, \"dxgi_max_latency\": %d, \"latency_before\": %d, \"latency_applied\": %d, "
                      "\"dlss\": {\"override\": %d, \"installed\": %d, \"conflict\": %d, \"src\": %d, \"loaded_kind\": %d, "
                      "\"ver\": \"%u.%u.%u.%u\", \"mode\": %d, \"scale\": %d, \"preset\": %d, \"drs_lock\": %d, "
                      "\"rcas\": %d, \"rcas_sharp\": %d, \"rcas_motion\": %d}, "
                      "\"perceptual\": {\"v28_state\": \"%s\", \"v28_on\": %d, \"v28_interval\": %d, \"v28_skips\": %lld, \"v28_renders\": %lld, "
                      "\"csm_state\": \"%s\", \"csm_on\": %d, \"csm_renders\": %lld, \"csm_skips\": %lld, \"csm_draws_skipped\": %lld, \"csm_bypasses\": %lld, "
                      "\"refract_state\": \"%s\", \"refract_on\": %d, \"refract_copies\": %lld, \"refract_coalesced\": %lld, \"refract_bypasses\": %lld, "
                      "\"crowd_state\": \"%s\", \"crowd_on\": %d, \"crowd_calls\": %lld, \"crowd_same_hits\": %lld, \"crowd_alt_hits\": %lld, \"crowd_misses\": %lld, \"crowd_bypasses\": %lld, "
                      "\"auto_bypass\": %d, \"bypass_mask\": %u, \"bypass_frames\": %lld}}",
                      g_cfg.flip, g_cfg.maxLatency, g_latBefore.load(), g_latApplied.load(),
                      dlss_bridge::g_dlss.overrideOn.load(), dlss_bridge::g_dlss.installed.load() ? 1 : 0,
                      dlss_bridge::g_dlss.conflictOptiScaler.load() ? 1 : 0, dlss_bridge::g_dlss.dllSource.load(),
                      dlss_bridge::g_dlss.loadedSourceKind.load(), dv[0], dv[1], dv[2], dv[3],
                      dlss_bridge::g_dlss.mode.load(), dlss_bridge::g_dlss.customScale.load(),
                      dlss_bridge::g_dlss.preset.load(), dlss_bridge::g_dlss.drsLock.load(),
                      dlss_bridge::g_dlss.rcasOn.load(), dlss_bridge::g_dlss.rcasSharpPct.load(),
                      dlss_bridge::g_dlss.rcasMotionPct.load(),
                      gpu_perceptual::v28_state_str(), gpu_perceptual::g_p.v28On.load(), gpu_perceptual::g_p.movingInterval.load(),
                      gpu_perceptual::g_p.v28Skips.load(), gpu_perceptual::g_p.v28Renders.load(),
                      gpu_perceptual::csm_state_str(), gpu_perceptual::g_p.csmOn.load(),
                      gpu_perceptual::g_p.csmRenders.load(), gpu_perceptual::g_p.csmSkips.load(),
                      gpu_perceptual::g_p.csmDrawsSkipped.load(), gpu_perceptual::g_p.csmBypasses.load(),
                      gpu_perceptual::refract_state_str(), gpu_perceptual::g_p.refractOn.load(),
                      gpu_perceptual::g_p.refractCopies.load(), gpu_perceptual::g_p.refractCoalesced.load(),
                      gpu_perceptual::g_p.refractBypasses.load(),
                      gpu_perceptual::crowd_state_str(), gpu_perceptual::g_p.crowdOn.load(),
                      gpu_perceptual::g_p.crowdCalls.load(), gpu_perceptual::g_p.crowdSameFrameHits.load(),
                      gpu_perceptual::g_p.crowdAltFrameHits.load(), gpu_perceptual::g_p.crowdMisses.load(),
                      gpu_perceptual::g_p.crowdBypasses.load(),
                      gpu_perceptual::g_p.autoBypass.load(),
                      gpu_perceptual::g_p.activeBypassMask.load(), gpu_perceptual::g_p.bypassFrames.load());
    }
    if (o >= cap) { out[cap - 1] = 0; return cap - 1; }
    return o;
}

#ifdef VERIFY_EQUIVALENCE
static long long fin_mismatches()
{
    long long mm = 0;
    for (int f = 0; f < F_COUNT; ++f) {
        if (kFeatureOps[f].fstats) {
            if (FStats* fs = kFeatureOps[f].fstats()) mm += fs->mismatches.load();
        }
    }
    return mm;
}
#endif
