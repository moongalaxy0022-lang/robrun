#pragma once
#include <windows.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <string>
#include <cstdint>

// ============================================================================
//  mem.h - attaching to the game and reading it without crashing it.
//
//  Narrow access mask: we only ask for read + limited query, never write.
//  Module base comes from a PEB walk so no window handles are involved and
//  nothing is injected into the game.
// ============================================================================

namespace mem {

inline HANDLE    hProc = nullptr;
inline DWORD     pid   = 0;
inline uintptr_t base  = 0;

inline bool Alive() {
    if (!hProc) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(hProc, &code)) return false;
    return code == STILL_ACTIVE;
}

inline bool Plausible(uintptr_t p) {
    return p > 0x10000 && p < 0x7FFFFFFFFFFFULL;
}

// ---- process ---------------------------------------------------------------

inline DWORD FindPid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{ sizeof(pe) };
    DWORD found = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (!_wcsicmp(pe.szExeFile, L"RobRun.exe")) { found = pe.th32ProcessID; break; }
    }
    CloseHandle(snap);
    return found;
}

// ---- module ----------------------------------------------------------------

inline uintptr_t FindModuleBase(HANDLE h, const wchar_t* want) {
    using NtQIP_t = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto NtQIP = (NtQIP_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                         "NtQueryInformationProcess");
    if (!NtQIP) return 0;

    PROCESS_BASIC_INFORMATION pbi{};
    if (NtQIP(h, 0 /*ProcessBasicInformation*/, &pbi, sizeof(pbi), nullptr) < 0)
        return 0;

    uintptr_t peb = (uintptr_t)pbi.PebBaseAddress;
    if (!Plausible(peb)) return 0;

    uintptr_t ldr = 0;
    if (!ReadProcessMemory(h, (void*)(peb + 0x18), &ldr, sizeof(ldr), nullptr)) return 0;
    if (!Plausible(ldr)) return 0;

    LIST_ENTRY head{};
    if (!ReadProcessMemory(h, (void*)ldr, &head, sizeof(head), nullptr)) return 0;

    uintptr_t link = (uintptr_t)head.Flink;
    for (int i = 0; i < 512 && Plausible(link) && link != ldr; ++i) {
        uintptr_t entry = link - 0x10;          // InMemoryOrderLinks sits at +0x10
        uintptr_t dllBase = 0;
        USHORT    nameLen = 0;
        uintptr_t nameBuf = 0;

        if (!ReadProcessMemory(h, (void*)(entry + 0x30), &dllBase, sizeof(dllBase), nullptr))
            break;
        if (!ReadProcessMemory(h, (void*)(entry + 0x58), &nameLen, sizeof(nameLen), nullptr))
            break;
        if (!ReadProcessMemory(h, (void*)(entry + 0x60), &nameBuf, sizeof(nameBuf), nullptr))
            break;

        if (nameLen && nameLen < 0x200 && Plausible(nameBuf)) {
            wchar_t buf[256]{};
            size_t  chars = nameLen / sizeof(wchar_t);
            if (chars > 255) chars = 255;
            if (ReadProcessMemory(h, (void*)nameBuf, buf, chars * sizeof(wchar_t), nullptr)) {
                if (!_wcsicmp(buf, want)) return dllBase;
            }
        }
        if (!ReadProcessMemory(h, (void*)link, &link, sizeof(link), nullptr)) break;
    }
    return 0;
}

// ---- attach / detach -------------------------------------------------------

inline bool Attach() {
    if (hProc && Alive()) return true;
    Detach();

    pid = FindPid();
    if (!pid) return false;

    using NtOpen_t = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PCLIENT_ID);
    auto NtOpen = (NtOpen_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenProcess");
    if (!NtOpen) return false;

    OBJECT_ATTRIBUTES oa{ sizeof(oa) };
    CLIENT_ID cid{ (HANDLE)(uintptr_t)pid, nullptr };
    HANDLE h = nullptr;
    if (NtOpen(&h, PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, &oa, &cid) < 0)
        return false;

    hProc = h;
    base  = FindModuleBase(h, L"GameAssembly.dll");
    if (!base) { Detach(); return false; }
    return true;
}

inline void Detach() {
    if (hProc) { CloseHandle(hProc); hProc = nullptr; }
    pid  = 0;
    base = 0;
}

// ---- reads -----------------------------------------------------------------

inline bool ReadBuf(uintptr_t addr, void* out, size_t n) {
    if (!hProc || !Plausible(addr)) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(hProc, (void*)addr, out, n, &got) && got == n;
}

template <typename T>
inline bool Read(uintptr_t addr, T& out) { return ReadBuf(addr, &out, sizeof(T)); }

inline uintptr_t Ptr(uintptr_t addr) {
    uintptr_t p = 0;
    return Read(addr, p) ? p : 0;
}

struct Vec3 { float x, y, z; };

inline bool ReadVec3(uintptr_t addr, Vec3& v) { return Read(addr, v); }

// C# System.String -> narrow ascii, best effort
inline std::string ReadStr(uintptr_t addr, size_t max = 40) {
    std::string out;
    int len = 0;
    if (!Read(addr + 0x10, len)) return out;
    if (len <= 0 || len > 128) return out;
    uintptr_t chars = addr + 0x14;
    if (!Plausible(chars)) return out;
    if ((size_t)len > max) len = (int)max;

    wchar_t buf[129]{};
    if (!ReadBuf(chars, buf, (size_t)len * sizeof(wchar_t))) return out;
    for (int i = 0; i < len; ++i) {
        wchar_t c = buf[i];
        out += (c >= 32 && c < 127) ? (char)c : '?';
    }
    return out;
}

} // namespace mem
