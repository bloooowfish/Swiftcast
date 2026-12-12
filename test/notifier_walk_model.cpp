// Offline model of DeviceDX11.PostTick notifier-list walk (0x1402280E8 / 0x140228502):
//   for (n = head; n; n = n->next) n->vtbl[k](n);   // nodes scattered, list cold between frames
// A = original pointer chase.  B = same walk, same calls, same order, plus prefetch hints taken from
// the node order recorded during the previous walk (hint-only: a stale mirror cannot change semantics).
#define NOMINMAX
#include <windows.h>
#include <immintrin.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include <random>

struct Node;
typedef void (*Fn)(Node*);
struct Node { Fn* vtbl; Node* prev; Node* next; uint32_t pad18; uint32_t flags1c; void* slot[3]; void* res40; };
static volatile uint32_t g_frame = 0;
static volatile uint64_t g_sink = 0;
// Model of the vertex-buffer notifier slot (0x14021F3B0): early-out unless per-frame slot set and flags & 0x11
static void cb_vb(Node* n) { void* s = n->slot[g_frame]; if (!s) return; if (!(n->flags1c & 0x11)) return; if (!n->res40) return; g_sink += (uint64_t)n->res40; }
static Fn vt_vb[3] = {nullptr, cb_vb, cb_vb};

static std::vector<Node*> mirror;
__declspec(noinline) static void walk_orig(Node* head) {
  for (Node* n = head; n; n = n->next) n->vtbl[2](n);
}
template <int D>
__declspec(noinline) static void walk_pf(Node* head) {
  size_t i = 0, m = mirror.size();
  Node** mp = mirror.data();
  for (size_t k = 0; k < D && k < m; k++) _mm_prefetch((const char*)mp[k], _MM_HINT_T0);
  for (Node* n = head; n; n = n->next, i++) {
    if (i + D < m) _mm_prefetch((const char*)mp[i + D], _MM_HINT_T0);
    if (i < m) mp[i] = n; else mirror.push_back(n), mp = mirror.data(), m = mirror.size();
    n->vtbl[2](n);
  }
  if (i < m) mirror.resize(i);
}

static double now_ns() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1e9 / (double)f.QuadPart; }

int main(int argc, char** argv) {
  size_t arena_mb = 512;
  char* arena = (char*)VirtualAlloc(nullptr, arena_mb << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  size_t pollute = 96u << 20;  // > LLC, models the rest of the frame evicting the list
  char* pbuf = (char*)VirtualAlloc(nullptr, pollute, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  memset(pbuf, 1, pollute);
  std::mt19937_64 rng(12345);
  int Ns[] = {1000, 3000, 10000, 30000};
  printf("%8s %12s %12s %12s %12s %8s\n", "nodes", "orig ns/node", "pf8 ns/node", "pf16 ns/node", "pf32 ns/node", "best x");
  for (int N : Ns) {
    // scatter nodes over the arena at 0x60-aligned random slots (no two in the same 128 B)
    size_t slots = (arena_mb << 20) / 128;
    std::vector<size_t> idx(slots);
    for (size_t i = 0; i < slots; i++) idx[i] = i;
    std::shuffle(idx.begin(), idx.end(), rng);
    std::vector<Node*> nodes(N);
    for (int i = 0; i < N; i++) {
      Node* n = (Node*)(arena + idx[i] * 128);
      memset(n, 0, sizeof(Node));
      n->vtbl = vt_vb; n->flags1c = (i % 7 == 0) ? 0x11 : 0;  // mostly early-out
      if (i % 5 == 0) n->slot[0] = n;
      nodes[i] = n;
    }
    for (int i = 0; i < N; i++) { nodes[i]->next = i + 1 < N ? nodes[i + 1] : nullptr; nodes[i]->prev = i ? nodes[i - 1] : nullptr; }
    Node* head = nodes[0];
    auto run = [&](int which) {
      double best = 1e30;
      mirror.clear();
      for (int rep = 0; rep < 12; rep++) {
        // evict: stream through the pollution buffer
        uint64_t s = 0; for (size_t o = 0; o < pollute; o += 64) s += pbuf[o]; g_sink += s;
        // churn: occasionally relink a few nodes at the head (as Notifier.Link does) to make the mirror slightly stale
        if (rep & 1) { Node* a = nodes[(rep * 7919) % N]; if (a != head && a->prev) { a->prev->next = a->next; if (a->next) a->next->prev = a->prev; a->next = head; a->prev = nullptr; head->prev = a; head = a; } }
        double t0 = now_ns();
        if (which == 0) walk_orig(head); else if (which == 8) walk_pf<8>(head); else if (which == 16) walk_pf<16>(head); else walk_pf<32>(head);
        double t1 = now_ns();
        if (rep >= 2) best = std::min(best, (t1 - t0) / N);
      }
      return best;
    };
    double a = run(0), b8 = run(8), b16 = run(16), b32 = run(32);
    double bb = std::min(b8, std::min(b16, b32));
    printf("%8d %12.1f %12.1f %12.1f %12.1f %8.2f\n", N, a, b8, b16, b32, a / bb);
  }
  printf("sink %llu\n", (unsigned long long)(g_sink & 1));
  return 0;
}
