#pragma once
#include <stdint.h>

namespace aobsig {
// Standard IDA SigMaker-style signature (accepts both "?" and "??" wildcards).
// expectHits == 0 means match_at-only (never scanned across .text).
// Length and 4-byte fast-scan anchor are computed automatically by aob::compile().
struct Sig { const char* name; uint16_t expectHits; const char* pat; };
struct ConstCheck { uint16_t at; uint8_t disp, end; uint8_t n; const char* bytes; };
} // namespace aobsig
