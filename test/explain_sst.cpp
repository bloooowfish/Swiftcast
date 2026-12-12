// explain_sst.cpp - replays the stages of the original IntersectSweptSphereTriangle for one input
// (args: cx cy cz r dx dy dz v0x v0y v0z v1x v1y v1z v2x v2y v2z) to see which stage reports a hit.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <math.h>
__declspec(thread) static char g_tlsPad[0x40000];
static unsigned char* B;
template <class T> static T at(unsigned long long va) { return (T)(B + (va - 0x140000000ull)); }
typedef char (*PFN_SST)(const float*, const float*, const float*, const float*, const float*, float*, float*);
typedef char (*PFN_RT)(const float*, const float*, const float*, const float*, const float*, float*);
typedef char (*PFN_EDGE)(const float*, const float*, const float*, const float*, float, float*);
typedef char (*PFN_VS)(const float*, const float*, const float*, float*);
typedef char (*PFN_VIN)(const float*, const float*, const float*, float);
int main(int argc, char** argv)
{
    if (argc < 17) return 2;
    B = (unsigned char*)LoadLibraryExW(L"C:\\FFXIV EVERCOLD BENCH\\game\\ffxiv_dx11.exe", 0, DONT_RESOLVE_DLL_REFERENCES);
    if (!B) { printf("map failed %lu\n", GetLastError()); return 3; }
    unsigned char* block = ((unsigned char**)__readgsqword(0x58))[0];
    if (block + 0x203C4 > (unsigned char*)g_tlsPad + sizeof(g_tlsPad) || block + 0x203C0 < (unsigned char*)g_tlsPad) { printf("tls pad\n"); return 4; }
    *(int*)(block + 0x203C0) = INT_MAX;
    float up[3] = {0, 1, 0}; memcpy(at<float*>(0x142BC2CC8), up, 12);
    float v[16]; for (int i = 0; i < 16; ++i) v[i] = (float)atof(argv[i + 1]);
    float s[4] = {v[0], v[1], v[2], v[3]}, d[4] = {v[4], v[5], v[6], 0}, a[4] = {v[7], v[8], v[9]}, b[4] = {v[10], v[11], v[12]}, c[4] = {v[13], v[14], v[15]};
    float n[4] = {}, t = -1;
    int r = at<PFN_SST>(0x141DCA8D0)(s, d, a, b, c, n, &t);
    printf("original: ret=%d t=%.9g normal=(%.6g %.6g %.6g)\n", r, t, n[0], n[1], n[2]);
    float rr = s[3];
    // face tests
    float o1[4] = {s[0] - n[0] * rr, s[1] - n[1] * rr, s[2] - n[2] * rr}, t1 = -1;
    int f1 = at<PFN_RT>(0x141DCA6A0)(o1, d, a, b, c, &t1);
    printf("face ray (c - n r, d): %d t=%.9g\n", f1, t1);
    // edge / vertex stage inputs
    float m2 = 0; const float* vs[3] = {a, b, c};
    for (int i = 0; i < 3; ++i) { float q = 0; for (int k = 0; k < 3; ++k) q += (vs[i][k] - s[k]) * (vs[i][k] - s[k]); if (q > m2) m2 = q; }
    float L = sqrtf(m2) + rr; float E[4] = {s[0] + d[0] * L, s[1] + d[1] * L, s[2] + d[2] * L};
    printf("v71 = %.9g  segment end E=(%.9g %.9g %.9g)\n", L, E[0], E[1], E[2]);
    const char* en[3] = {"v0-v1", "v1-v2", "v2-v0"}; const float* e0[3] = {a, b, c}; const float* e1[3] = {b, c, a};
    for (int i = 0; i < 3; ++i) { float te = -1; int h = at<PFN_EDGE>(0x14213F090)(s, E, e0[i], e1[i], rr * rr, &te); printf("edge %s: %d t=%.9g (x v71 = %.9g)\n", en[i], h, te, te * L); }
    for (int i = 0; i < 3; ++i) { float p[4] = {vs[i][0], vs[i][1], vs[i][2], rr * rr}, tv = -1; int h = at<PFN_VS>(0x14213E3E0)(s, d, p, &tv); printf("vertex %d sweep: %d t=%.9g\n", i, h, tv); }
    return 0;
}
