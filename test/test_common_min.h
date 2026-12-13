// test_common_min.h - the two exe paths of the offline tests (read-only use only).
#pragma once
static const wchar_t* const kBenchExe = L"C:\\FFXIV EVERCOLD BENCH\\game\\ffxiv_dx11.exe";
static const wchar_t* const kRetailExe = L"D:\\SquareEnix\\FINAL FANTASY XIV - A Realm Reborn\\game\\ffxiv_dx11.exe";

static inline const wchar_t* swiftcast_bench_exe()
{
    static wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"SWIFTCAST_BENCH_EXE", buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH && buf[0]) ? buf : kBenchExe;
}
static inline const wchar_t* swiftcast_retail_exe()
{
    static wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"SWIFTCAST_RETAIL_EXE", buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH && buf[0]) ? buf : kRetailExe;
}
