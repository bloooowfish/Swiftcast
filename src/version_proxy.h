// version_proxy.h - the version.dll proxy (included by swiftcast.cpp when SWIFTCAST_PROXY_VERSION is defined).
//
// Forwards all 17 exports of %SystemRoot%\System32\version.dll (ordinals 1..17, same names and order) through
// signature-agnostic thunks:
//     mov rax, [swiftcast_ver_fn + 8*i] ; test rax, rax ; jz slow ; jmp rax
// The registers and the stack are untouched on the fast path, so every argument (also the 5th..8th of VerInstallFile,
// and the undocumented GetFileVersionInfoByHandle) reaches the system function as the caller passed it; the system
// function returns straight to the caller.
// The slow path (first call only) saves rcx/rdx/r8/r9, resolves all 17 entries once (InitOnceExecuteOnce ->
// GetSystemDirectoryW -> LoadLibraryW(<system32>\version.dll) -> GetProcAddress), restores them and jumps.
// Nothing is loaded in DllMain. VerLanguageNameA/W are forwarders to KERNEL32 in the system DLL; GetProcAddress
// follows them. An entry that cannot be resolved jumps to a stub that sets ERROR_PROC_NOT_FOUND and returns 0.
#pragma once

static const char* const kVerNames[17] = {
    "GetFileVersionInfoA",      "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",    "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA",  "GetFileVersionInfoSizeExA",  "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",      "VerFindFileA",               "VerFindFileW",             "VerInstallFileA",
    "VerInstallFileW",          "VerLanguageNameA",           "VerLanguageNameW",         "VerQueryValueA",
    "VerQueryValueW"};

extern "C" {
void* volatile swiftcast_ver_fn[17];             // read by the thunks (asm below)
uintptr_t __cdecl swiftcast_ver_fail()           // jumped to with the caller's arguments; ignores them
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}
}

static INIT_ONCE g_verOnce = INIT_ONCE_STATIC_INIT;
static HMODULE g_verReal;

static BOOL CALLBACK ver_init(PINIT_ONCE, PVOID, PVOID*)
{
    wchar_t p[MAX_PATH];
    const UINT n = GetSystemDirectoryW(p, MAX_PATH);
    HMODULE h = nullptr;
    if (n && n < MAX_PATH - 16) {
        wcscat_s(p, L"\\version.dll");
        h = LoadLibraryW(p);
        if (h && h == g_self) { FreeLibrary(h); h = nullptr; }   // never forward to ourselves
    }
    g_verReal = h;
    for (int i = 0; i < 17; ++i) {
        FARPROC f = h ? GetProcAddress(h, kVerNames[i]) : nullptr;
        InterlockedExchangePointer((PVOID volatile*)&swiftcast_ver_fn[i], f ? (void*)f : (void*)&swiftcast_ver_fail);
    }
    return TRUE;
}

extern "C" void* __cdecl swiftcast_ver_resolve(int i)
{
    InitOnceExecuteOnce(&g_verOnce, ver_init, nullptr, nullptr);
    return (i >= 0 && i < 17) ? swiftcast_ver_fn[i] : (void*)&swiftcast_ver_fail;
}

// ---- thunks (module-level asm; the common slow path has its own unwind info) ----
#define VER_THUNK(i)                                                   \
    ".p2align 4\n"                                                     \
    ".globl swiftcast_ver_thunk_" #i "\n"                               \
    "swiftcast_ver_thunk_" #i ":\n"                                     \
    "  mov rax, qword ptr [rip + swiftcast_ver_fn + 8*" #i "]\n"        \
    "  test rax, rax\n"                                                \
    "  jz 1f\n"                                                        \
    "  jmp rax\n"                                                      \
    "1:\n"                                                             \
    "  mov eax, " #i "\n"                                              \
    "  jmp swiftcast_ver_slow\n"

__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".p2align 4\n"
    ".def swiftcast_ver_slow; .scl 3; .type 32; .endef\n"
    "swiftcast_ver_slow:\n"
    ".seh_proc swiftcast_ver_slow\n"
    "  push rcx\n"
    ".seh_pushreg rcx\n"
    "  push rdx\n"
    ".seh_pushreg rdx\n"
    "  push r8\n"
    ".seh_pushreg r8\n"
    "  push r9\n"
    ".seh_pushreg r9\n"
    "  sub rsp, 0x28\n"
    ".seh_stackalloc 0x28\n"
    ".seh_endprologue\n"
    "  mov ecx, eax\n"
    "  call swiftcast_ver_resolve\n"
    "  add rsp, 0x28\n"
    "  pop r9\n"
    "  pop r8\n"
    "  pop rdx\n"
    "  pop rcx\n"
    "  jmp rax\n"
    ".seh_endproc\n"
    VER_THUNK(0) VER_THUNK(1) VER_THUNK(2) VER_THUNK(3) VER_THUNK(4) VER_THUNK(5) VER_THUNK(6) VER_THUNK(7) VER_THUNK(8)
    VER_THUNK(9) VER_THUNK(10) VER_THUNK(11) VER_THUNK(12) VER_THUNK(13) VER_THUNK(14) VER_THUNK(15) VER_THUNK(16)
    ".att_syntax prefix\n");
#undef VER_THUNK
