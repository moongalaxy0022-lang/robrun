#include <string.h>
#include <wchar.h>
#include <iterator>
#include <windows.h>
#include <windowsx.h>
#include <winternl.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <cmath>
#include <chrono>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <fstream>
#include <urlmon.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "shell32.lib")

// ============================================================================
//  offsets
// ============================================================================
struct Offsets {
    uint64_t battle_model_ti, battle_entities, ents_models, dict_entries, arr_data,
             entry_value, entry_size, char_id, char_data, data_common, common_role,
             replicated, repl_pos, head_pos, bc_armor, ko_phase,
             slots, slot_ents, slot_data, slot_nick, str_len, str_chars,
             world_entities, player,
             cmcore_ti, cmcore_inst, cmcore_brains, list_items, brain_cam, cam_fov,
             il2_statics;
};

static Offsets g_off = {
    136730128, 0x90, 0x50, 0x18, 0x20, 0x10, 24,
    0x38, 0x40, 0x20, 0x20,
    0x60, 0x10, 0xE8, 0x1B8, 0x18,
    0x248, 0x18, 0x10, 0x20, 0x10, 0x14,
    0x60, 0xD0,
    136249544, 0x8, 0x10, 0x10, 0x50, 0x170,
    0xB8
};

static const char* OFFSET_URL =
    "https://raw.githubusercontent.com/iGhaster/Offsets/main/offsets.json";

static bool GetJsonNum(const std::string& s, const char* key, uint64_t& out) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = s.find(k);
    if (p == std::string::npos) return false;
    size_t v = s.find("\"value\"", p);
    if (v == std::string::npos || v - p > 64) return false;
    size_t c = s.find(':', v);
    if (c == std::string::npos) return false;
    size_t i = c + 1;
    while (i < s.size() && (s[i] == ' ' || s[i] == '"' || s[i] == '\t')) ++i;
    bool hex = (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'));
    if (hex) i += 2;
    uint64_t val = 0;
    bool any = false;
    for (; i < s.size(); ++i) {
        char ch = s[i];
        if (!hex && ch >= '0' && ch <= '9') { val = val * 10 + uint64_t(ch - '0'); any = true; }
        else if (hex && isxdigit((unsigned char)ch)) {
            val = val * 16 + uint64_t(isdigit((unsigned char)ch) ? ch - '0' : (tolower(ch) - 'a' + 10));
            any = true;
        } else break;
    }
    if (!any) return false;
    out = val;
    return true;
}

static bool LoadOffsetsFromNet() {
    char tmp[MAX_PATH]{};
    if (!GetTempPathA(MAX_PATH, tmp)) return false;
    std::string path = std::string(tmp) + "robrun_offsets.json";
    DeleteFileA(path.c_str());
    if (URLDownloadToFileA(nullptr, OFFSET_URL, path.c_str(), 0, nullptr) != S_OK) return false;

    std::ifstream f(path, std::ios::binary);
    if (!f) { DeleteFileA(path.c_str()); return false; }
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    f.close();
    DeleteFileA(path.c_str());
    if (s.size() < 500) return false;

    Offsets o = g_off;
    struct { const char* k; uint64_t* d; } map[] = {
        {"battle_model_ti", &o.battle_model_ti}, {"battle_entities", &o.battle_entities},
        {"ents_models", &o.ents_models}, {"dict_entries", &o.dict_entries},
        {"arr_data", &o.arr_data}, {"entry_value", &o.entry_value},
        {"entry_size", &o.entry_size}, {"char_id", &o.char_id},
        {"char_data", &o.char_data}, {"data_common", &o.data_common},
        {"common_role", &o.common_role}, {"replicated", &o.replicated},
        {"repl_pos", &o.repl_pos}, {"head_pos", &o.head_pos},
        {"bc_armor", &o.bc_armor}, {"ko_phase", &o.ko_phase},
        {"slots", &o.slots}, {"slot_ents", &o.slot_ents},
        {"slot_data", &o.slot_data}, {"slot_nick", &o.slot_nick},
        {"str_len", &o.str_len}, {"str_chars", &o.str_chars},
        {"world_entities", &o.world_entities}, {"player", &o.player},
        {"cmcore_ti", &o.cmcore_ti}, {"cmcore_inst", &o.cmcore_inst},
        {"cmcore_brains", &o.cmcore_brains}, {"list_items", &o.list_items},
        {"brain_cam", &o.brain_cam}, {"cam_fov", &o.cam_fov},
        {"il2_statics", &o.il2_statics},
    };
    for (auto& e : map) GetJsonNum(s, e.k, *e.d);

    if (o.battle_model_ti < 0x1000000 || o.battle_model_ti > 0x20000000) return false;
    if (o.entry_size < 16 || o.entry_size > 64) return false;
    if (o.il2_statics < 0x40 || o.il2_statics > 0x200) return false;
    g_off = o;
    return true;
}

// ============================================================================
//  memory
// ============================================================================
namespace mem {

inline HANDLE    hProc = nullptr;
inline DWORD     pid   = 0;
inline uintptr_t base  = 0;
inline bool      wow   = false;
inline char      diag[260] = "scanning";
inline char      scanBuf[260] = "";

inline bool Alive() {
    if (!hProc) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(hProc, &code)) return false;
    return code == STILL_ACTIVE;
}

inline bool Plausible(uintptr_t p) { return p > 0x10000 && p < 0x7FFFFFFFFFFFULL; }

inline bool MatchModule(const wchar_t* name) {
    char low[256]{};
    for (int i = 0; i < 255 && name[i]; ++i) low[i] = (char)towlower(name[i]);
    return strstr(low, "gameassembly") != nullptr;
}

inline void Note(const wchar_t* name) {
    const wchar_t* slash = wcsrchr(name, L'\\');
    const wchar_t* use = slash ? slash + 1 : name;
    char narrow[48]{};
    for (int i = 0; i < 47 && use[i]; ++i) narrow[i] = use[i] < 128 ? (char)use[i] : '?';
    size_t len = strlen(scanBuf);
    if (len < sizeof(scanBuf) - 30) {
        strcat_s(scanBuf, narrow);
        strcat_s(scanBuf, "|");
    }
}

struct WinHit { DWORD pid = 0; HWND wnd = nullptr; };

inline BOOL CALLBACK EnumWinProc(HWND h, LPARAM param) {
    if (!IsWindowVisible(h)) return TRUE;

    wchar_t title[256]{};
    GetWindowTextW(h, title, 256);
    wchar_t cls[128]{};
    GetClassNameW(h, cls, 128);

    char low[256]{};
    for (int i = 0; i < 255 && title[i]; ++i) low[i] = (char)towlower(title[i]);

    bool hit = strstr(low, "rob run") || strstr(low, "robrun") ||
               !_wcsicmp(cls, L"UnityWndClass");
    if (!hit) return TRUE;

    DWORD p = 0;
    GetWindowThreadProcessId(h, &p);
    if (!p || p == GetCurrentProcessId()) return TRUE;

    auto* out = (WinHit*)param;
    out->pid = p;
    out->wnd = h;
    return FALSE;
}

inline uintptr_t FindModulePsapi(HANDLE h) {
    HMODULE mods[1024]{};
    DWORD needed = 0;
    if (!EnumProcessModulesEx(h, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) return 0;

    int n = (int)(needed / sizeof(HMODULE));
    if (n > 1024) n = 1024;

    for (int i = 0; i < n; ++i) {
        wchar_t name[MAX_PATH]{};
        if (!GetModuleBaseNameW(h, mods[i], name, MAX_PATH) &&
            !GetModuleFileNameExW(h, mods[i], name, MAX_PATH)) continue;
        if (MatchModule(name)) return (uintptr_t)mods[i];
    }
    return 0;
}

inline uintptr_t FindModuleToolhelp(DWORD p) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, p);
    if (s == INVALID_HANDLE_VALUE) return 0;

    MODULEENTRY32W me{ sizeof(me) };
    uintptr_t found = 0;
    for (BOOL ok = Module32FirstW(s, &me); ok; ok = Module32NextW(s, &me)) {
        if (MatchModule(me.szModule) || MatchModule(me.szExePath)) {
            found = (uintptr_t)me.modBaseAddr;
            break;
        }
    }
    CloseHandle(s);
    return found;
}

inline uintptr_t FindModuleWow64(HANDLE h) {
    using NtQIP_t = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto NtQIP = (NtQIP_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    if (!NtQIP) return 0;

    ULONG_PTR peb32 = 0;
    if (NtQIP(h, 26, &peb32, sizeof(peb32), nullptr) < 0) return 0;
    if (!peb32) return 0;

    uint32_t ldr = 0;
    if (!ReadProcessMemory(h, (void*)(peb32 + 0x0C), &ldr, sizeof(ldr), nullptr)) return 0;
    if (!ldr) return 0;

    uint32_t headAddr = ldr + 0x14;
    uint32_t link = 0;
    if (!ReadProcessMemory(h, (void*)headAddr, &link, sizeof(link), nullptr)) return 0;

    for (int i = 0; i < 512 && link && link != headAddr; ++i) {
        uint32_t next = 0;
        if (!ReadProcessMemory(h, (void*)link, &next, sizeof(next), nullptr)) break;

        uint32_t entry = link - 0x08;
        uint32_t dllBase = 0;
        USHORT   nameLen = 0;
        uint32_t nameBuf = 0;

        bool ok = ReadProcessMemory(h, (void*)(entry + 0x18), &dllBase, sizeof(dllBase), nullptr) &&
                  ReadProcessMemory(h, (void*)(entry + 0x2C), &nameLen, sizeof(nameLen), nullptr) &&
                  ReadProcessMemory(h, (void*)(entry + 0x30), &nameBuf, sizeof(nameBuf), nullptr);

        if (ok && nameLen && nameLen < 0x200 && nameBuf) {
            wchar_t buf[256]{};
            size_t  chars = nameLen / sizeof(wchar_t);
            if (chars > 255) chars = 255;
            if (ReadProcessMemory(h, (void*)nameBuf, buf, chars * sizeof(wchar_t), nullptr)) {
                if (MatchModule(buf)) return dllBase;
            }
        }
        link = next;
    }
    return 0;
}

inline uintptr_t FindModulePeb(HANDLE h) {
    using NtQIP_t = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto NtQIP = (NtQIP_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    if (!NtQIP) return 0;

    PROCESS_BASIC_INFORMATION pbi{};
    if (NtQIP(h, 0, &pbi, sizeof(pbi), nullptr) < 0) return 0;

    uintptr_t peb = (uintptr_t)pbi.PebBaseAddress;
    if (!Plausible(peb)) return 0;

    uintptr_t ldr = 0;
    if (!ReadProcessMemory(h, (void*)(peb + 0x18), &ldr, sizeof(ldr), nullptr)) return 0;
    if (!Plausible(ldr)) return 0;

    uintptr_t listHead = ldr + 0x20;
    LIST_ENTRY head{};
    if (!ReadProcessMemory(h, (void*)listHead, &head, sizeof(head), nullptr)) return 0;

    uintptr_t link = (uintptr_t)head.Flink;
    for (int i = 0; i < 512 && Plausible(link) && link != listHead; ++i) {
        uintptr_t next = 0;
        if (!ReadProcessMemory(h, (void*)link, &next, sizeof(next), nullptr)) break;

        uintptr_t entry = link - 0x10;
        uintptr_t dllBase = 0;
        USHORT    nameLen = 0;
        uintptr_t nameBuf = 0;

        bool ok = ReadProcessMemory(h, (void*)(entry + 0x30), &dllBase, sizeof(dllBase), nullptr) &&
                  ReadProcessMemory(h, (void*)(entry + 0x58), &nameLen, sizeof(nameLen), nullptr) &&
                  ReadProcessMemory(h, (void*)(entry + 0x60), &nameBuf, sizeof(nameBuf), nullptr);

        if (ok && nameLen && nameLen < 0x200 && Plausible(nameBuf)) {
            wchar_t buf[256]{};
            size_t  chars = nameLen / sizeof(wchar_t);
            if (chars > 255) chars = 255;
            if (ReadProcessMemory(h, (void*)nameBuf, buf, chars * sizeof(wchar_t), nullptr)) {
                if (MatchModule(buf)) return dllBase;
            }
        }
        link = next;
    }
    return 0;
}

inline void Detach() {
    if (hProc) { CloseHandle(hProc); hProc = nullptr; }
    pid = 0;
    base = 0;
    wow = false;
}

inline bool TryPid(DWORD target, const char* via) {
    using NtOpen_t = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, void*);
    using NtQIP_t  = NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

    HANDLE h = nullptr;
    DWORD openErr = 0;

    const DWORD masks[] = {
        PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION,
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
        PROCESS_VM_READ,
        PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_QUERY_INFORMATION
    };
    for (int i = 0; i < 4 && !h; ++i) {
        h = OpenProcess(masks[i], FALSE, target);
        if (!h) openErr = GetLastError();
    }

    NTSTATUS ntOpen = 0;
    if (!h) {
        auto NtOpen = (NtOpen_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenProcess");
        if (NtOpen) {
            struct { HANDLE p, t; } cid{ (HANDLE)(uintptr_t)target, nullptr };
            OBJECT_ATTRIBUTES oa{ sizeof(oa) };
            ntOpen = NtOpen(&h, PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, &oa, &cid);
            if (ntOpen < 0) h = nullptr;
        }
    }

    if (!h) {
        sprintf_s(diag, sizeof(diag), "%s pid %lu open %lu nt %08lX",
                  via, target, openErr, (unsigned long)ntOpen);
        return false;
    }

    // probe: can we read the PEB at all?
    auto NtQIP = (NtQIP_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    NTSTATUS st = -1;
    ULONG_PTR peb = 0;
    DWORD readErr = 0;
    uint64_t probe = 0;

    if (NtQIP) {
        PROCESS_BASIC_INFORMATION pbi{};
        st = NtQIP(h, 0, &pbi, sizeof(pbi), nullptr);
        if (st >= 0) peb = (ULONG_PTR)pbi.PebBaseAddress;
    }
    if (peb && Plausible(peb)) {
        if (!ReadProcessMemory(h, (void*)peb, &probe, sizeof(probe), nullptr))
            readErr = GetLastError();
    } else {
        readErr = 1;
    }

    BOOL isWow = FALSE;
    IsWow64Process(h, &isWow);
    wow = isWow != FALSE;

    uintptr_t b = FindModulePsapi(h);
    if (!b) b = FindModuleToolhelp(target);
    if (!b && wow) b = FindModuleWow64(h);
    if (!b) b = FindModulePeb(h);

    if (!b) {
        sprintf_s(diag, sizeof(diag), "%s pid %lu st%08lX peb%llX rd%lu w%d",
                  via, target, (unsigned long)st, (unsigned long long)peb, readErr, (int)wow);
        CloseHandle(h);
        return false;
    }

    hProc = h;
    pid   = target;
    base  = b;
    sprintf_s(diag, sizeof(diag), "ok w%d", (int)wow);
    return true;
}

inline bool Attach() {
    if (hProc && Alive()) return true;
    Detach();

    WinHit hit;
    EnumWindows(EnumWinProc, (LPARAM)&hit);
    if (hit.pid) {
        TryPid(hit.pid, "win");
        return hProc != nullptr;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) { strcpy_s(diag, "no snapshot"); return false; }

    PROCESSENTRY32W pe{ sizeof(pe) };
    int scanned = 0, opened = 0;
    scanBuf[0] = 0;

    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == 0 || pe.th32ProcessID == 4) continue;
        if (++scanned > 500) break;

        HANDLE h = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION,
                               FALSE, pe.th32ProcessID);
        if (!h) continue;
        ++opened;
        if (opened <= 10) Note(pe.szExeFile);

        uintptr_t b = FindModulePsapi(h);
        if (!b) b = FindModuleToolhelp(pe.th32ProcessID);
        if (!b) b = FindModulePeb(h);

        if (b) {
            hProc = h;
            pid   = pe.th32ProcessID;
            base  = b;
            CloseHandle(snap);
            strcpy_s(diag, "ok scan");
            return true;
        }
        CloseHandle(h);
    }
    CloseHandle(snap);

    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (!last || now - last > 4000) {
        last = now;
        char tmp[300]{};
        sprintf_s(tmp, sizeof(tmp), "no win %d/%d [%s]", opened, scanned, scanBuf);
        strcpy_s(diag, tmp);
    }
    return false;
}

inline bool ReadBuf(uintptr_t addr, void* out, size_t n) {
    if (!hProc || !Plausible(addr)) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(hProc, (void*)addr, out, n, &got) && got == n;
}

template <typename T>
inline bool Read(uintptr_t addr, T& out) { return ReadBuf(addr, &out, sizeof(T)); }

inline uintptr_t Ptr(uintptr_t addr) {
    if (wow) {
        uint32_t v = 0;
        return Read(addr, v) ? (uintptr_t)v : 0;
    }
    uintptr_t v = 0;
    return Read(addr, v) ? v : 0;
}

struct Vec3 { float x, y, z; };

inline bool ReadVec3(uintptr_t addr, Vec3& v) { return Read(addr, v); }

inline std::string ReadStr(uintptr_t addr, size_t max = 40) {
    std::string out;
    int len = 0;
    if (!Read(addr + (wow ? 0x08 : 0x10), len)) return out;
    if (len <= 0 || len > 128) return out;
    uintptr_t chars = addr + (wow ? 0x0C : 0x14);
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

using Vec3 = mem::Vec3;
using Mx   = std::recursive_mutex;

// ============================================================================
//  state
// ============================================================================
struct Config {
    bool  box = true, skel = true, name = true, hp = true, dist = true, armor = true;
    float range = 300.f, fade = 0.35f;
    bool  noRecoil = false;
    float recoil = 0.5f;
};

static Config   g_cfg;
static Mx       g_cfgMx;
static std::atomic<bool> g_run{ true };
static std::atomic<bool> g_menu{ true };
static std::atomic<bool> g_attached{ false };
static std::atomic<int>  g_fps{ 0 };

static HWND    g_wnd = nullptr;
static HDC     g_memDC = nullptr;
static HBITMAP g_bmp = nullptr;
static HFONT   g_font = nullptr, g_fontBig = nullptr;
static int     g_w = 0, g_h = 0;

static const COLORREF C_BG   = RGB(19, 19, 21);
static const COLORREF C_EDGE = RGB(40, 40, 46);
static const COLORREF C_TXT  = RGB(226, 226, 230);
static const COLORREF C_DIM  = RGB(128, 128, 138);
static const COLORREF C_ACC  = RGB(64, 140, 255);

static std::string CfgPath() {
    char p[MAX_PATH]{};
    GetEnvironmentVariableA("APPDATA", p, MAX_PATH);
    std::string d = std::string(p) + "\\RobRun";
    CreateDirectoryA(d.c_str(), nullptr);
    return d + "\\config.json";
}

static void SaveCfg() {
    std::lock_guard<Mx> l(g_cfgMx);
    std::ofstream f(CfgPath());
    f << "{\n\"box\":" << g_cfg.box << ",\n\"skel\":" << g_cfg.skel
      << ",\n\"name\":" << g_cfg.name << ",\n\"hp\":" << g_cfg.hp
      << ",\n\"dist\":" << g_cfg.dist << ",\n\"armor\":" << g_cfg.armor
      << ",\n\"range\":" << g_cfg.range << ",\n\"fade\":" << g_cfg.fade
      << ",\n\"norecoil\":" << g_cfg.noRecoil << ",\n\"recoil\":" << g_cfg.recoil
      << "\n}\n";
}

static void LoadCfg() {
    std::ifstream f(CfgPath());
    if (!f) return;
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto num = [&](const char* k) -> float {
        size_t p = s.find(std::string("\"") + k + "\"");
        if (p == std::string::npos) return -1.f;
        size_t c = s.find(':', p);
        return c == std::string::npos ? -1.f : (float)atof(s.c_str() + c + 1);
    };
    std::lock_guard<Mx> l(g_cfgMx);
    if (num("box") >= 0) g_cfg.box = num("box") > 0.5f;
    if (num("skel") >= 0) g_cfg.skel = num("skel") > 0.5f;
    if (num("name") >= 0) g_cfg.name = num("name") > 0.5f;
    if (num("hp") >= 0) g_cfg.hp = num("hp") > 0.5f;
    if (num("dist") >= 0) g_cfg.dist = num("dist") > 0.5f;
    if (num("armor") >= 0) g_cfg.armor = num("armor") > 0.5f;
    if (num("range") > 0) g_cfg.range = num("range");
    if (num("fade") >= 0) g_cfg.fade = num("fade");
    if (num("norecoil") >= 0) g_cfg.noRecoil = num("norecoil") > 0.5f;
    if (num("recoil") >= 0) g_cfg.recoil = num("recoil");
}

// ============================================================================
//  math
// ============================================================================
static Vec3 Sub(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static float Clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }

static Vec3  g_camPos{}, g_camFwd{}, g_camRight{}, g_camUp{};
static float g_fov = 70.f;
static Vec3  g_selfPos{};
static bool  g_haveCam = false;

static bool WorldToScreen(const Vec3& w, float& sx, float& sy) {
    if (!g_haveCam) return false;
    Vec3 r = Sub(w, g_camPos);
    float z = Dot(r, g_camFwd);
    if (z < 0.05f) return false;
    float scale = (g_h / 2.f) / tanf(g_fov * 0.5f * 3.14159265f / 180.f);
    sx = g_w / 2.f + (Dot(r, g_camRight) * scale) / z;
    sy = g_h / 2.f - (Dot(r, g_camUp) * scale) / z;
    return sx > -200 && sy > -200 && sx < g_w + 200 && sy < g_h + 200;
}

struct Ent {
    uintptr_t addr = 0;
    int   id = 0, role = 0, hp = 100, armor = 0;
    float dist = 0;
    Vec3  pos{}, head{};
    std::string name;
};

static std::vector<Ent> g_ents;
static std::mutex g_entsMx;
static uintptr_t g_self = 0;

// ============================================================================
//  worker
// ============================================================================
static void Worker() {
    while (g_run) {
        if (!mem::Attach()) {
            g_attached = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            continue;
        }
        g_attached = true;

        g_haveCam = false;
        if (uintptr_t cls = mem::Ptr(mem::base + g_off.cmcore_ti)) {
            if (uintptr_t st = mem::Ptr(cls + g_off.il2_statics)) {
                if (uintptr_t inst = mem::Ptr(st + g_off.cmcore_inst)) {
                    if (uintptr_t br = mem::Ptr(inst + g_off.cmcore_brains)) {
                        if (uintptr_t items = mem::Ptr(br + g_off.list_items)) {
                            if (uintptr_t brain = mem::Ptr(items)) {
                                if (uintptr_t cam = mem::Ptr(brain + g_off.brain_cam)) {
                                    mem::Read(cam + g_off.cam_fov, g_fov);
                                    bool ok = mem::ReadVec3(cam + 0x10, g_camPos) &&
                                              mem::ReadVec3(cam + 0x3C, g_camFwd) &&
                                              mem::ReadVec3(cam + 0x48, g_camRight) &&
                                              mem::ReadVec3(cam + 0x54, g_camUp);
                                    if (ok && g_fov > 20 && g_fov < 140) g_haveCam = true;
                                    else g_fov = 70.f;
                                }
                            }
                        }
                    }
                }
            }
        }

        std::vector<Ent> list;
        uintptr_t model = 0;
        if (uintptr_t cls = mem::Ptr(mem::base + g_off.battle_model_ti))
            if (uintptr_t st = mem::Ptr(cls + g_off.il2_statics))
                model = mem::Ptr(st + g_off.battle_entities);

        if (model) {
            g_self = mem::Ptr(model + g_off.player);
            if (g_self) {
                uintptr_t rep = mem::Ptr(g_self + g_off.replicated);
                if (rep) mem::ReadVec3(rep + g_off.repl_pos, g_selfPos);
            }

            uintptr_t dict = mem::Ptr(model + g_off.ents_models);
            uintptr_t entries = dict ? mem::Ptr(dict + g_off.dict_entries) : 0;
            if (entries) {
                int len = 0;
                mem::Read(entries + 0x18, len);
                uintptr_t data = mem::Ptr(entries + g_off.arr_data);
                if (data && len > 0) {
                    if (len > 512) len = 512;
                    for (int i = 0; i < len; ++i) {
                        uintptr_t e = mem::Ptr(data + (size_t)i * g_off.entry_size + g_off.entry_value);
                        if (!e || e == g_self) continue;

                        Ent out;
                        out.addr = e;
                        if (!mem::Read(e + g_off.char_id, out.id)) continue;

                        uintptr_t rep = mem::Ptr(e + g_off.replicated);
                        if (!rep || !mem::ReadVec3(rep + g_off.repl_pos, out.pos)) continue;
                        if (out.pos.x == 0.f && out.pos.y == 0.f && out.pos.z == 0.f) continue;

                        mem::Read(e + g_off.head_pos, out.head);
                        mem::Read(e + g_off.bc_armor, out.armor);

                        if (uintptr_t cd = mem::Ptr(e + g_off.char_data))
                            if (uintptr_t cm = mem::Ptr(cd + g_off.data_common))
                                mem::Read(cm + g_off.common_role, out.role);

                        Vec3 d = Sub(out.pos, g_selfPos);
                        out.dist = sqrtf(Dot(d, d));

                        uintptr_t slots = mem::Ptr(model + g_off.slots);
                        if (slots) {
                            uintptr_t se = mem::Ptr(slots + g_off.slot_ents);
                            if (se) {
                                uintptr_t sd = mem::Ptr(se + g_off.slot_data);
                                if (sd) {
                                    uintptr_t nick = mem::Ptr(sd + g_off.slot_nick);
                                    if (nick) out.name = mem::ReadStr(nick);
                                }
                            }
                        }
                        if (out.name.empty()) out.name = "#" + std::to_string(out.id);

                        list.push_back(out);
                    }
                }
            }
        }

        {
            std::lock_guard<std::mutex> l(g_entsMx);
            g_ents.swap(list);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
}

// ============================================================================
//  recoil
// ============================================================================
static void RecoilTick() {
    static float accum = 0.f;
    bool fire = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!g_attached || !fire || g_menu) { accum = 0.f; return; }
    accum += 0.35f;
    if (accum > 4.f) accum = 4.f;
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dy = (LONG)lroundf(g_cfg.recoil * accum);
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof(INPUT));
}

// ============================================================================
//  drawing
// ============================================================================
static void RoundedRect(HDC dc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF edge) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN   p = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, x, y, x + w, y + h, r, r);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void Text(HDC dc, int x, int y, const std::string& s, COLORREF c, HFONT f) {
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, c);
    TextOutA(dc, x, y, s.c_str(), (int)s.size());
    SelectObject(dc, of);
}

static COLORREF RoleColor(int role) {
    static const COLORREF pal[] = {
        RGB(80, 200, 255), RGB(255, 90, 90), RGB(255, 200, 60),
        RGB(120, 255, 120), RGB(220, 120, 255), RGB(255, 150, 60)
    };
    return pal[(unsigned)role % 6];
}

static void DrawESP(HDC dc) {
    std::lock_guard<std::mutex> l(g_entsMx);
    for (auto& e : g_ents) {
        if (e.dist > g_cfg.range) continue;
        float sx, sy, hx, hy;
        if (!WorldToScreen(e.pos, sx, sy)) continue;
        if (!WorldToScreen(e.head, hx, hy)) continue;

        COLORREF col = RoleColor(e.role);

        float height = sy - hy;
        if (height < 6.f) height = 6.f;
        float wdt = height * 0.45f;

        HPEN pen = CreatePen(PS_SOLID, 1, col);
        HGDIOBJ op = SelectObject(dc, pen);

        if (g_cfg.box) {
            MoveToEx(dc, (int)(sx - wdt), (int)sy, nullptr);
            LineTo(dc, (int)(sx - wdt), (int)(sy - height));
            LineTo(dc, (int)(sx + wdt), (int)(sy - height));
            LineTo(dc, (int)(sx + wdt), (int)sy);
            LineTo(dc, (int)(sx - wdt), (int)sy);
        }
        if (g_cfg.skel) {
            MoveToEx(dc, (int)sx, (int)(sy - height), nullptr);
            LineTo(dc, (int)sx, (int)sy);
            MoveToEx(dc, (int)(sx - wdt), (int)(sy - height * 0.62f), nullptr);
            LineTo(dc, (int)(sx + wdt), (int)(sy - height * 0.62f));
            MoveToEx(dc, (int)sx, (int)sy, nullptr);
            LineTo(dc, (int)(sx - wdt * 0.8f), (int)(sy + height * 0.25f));
            MoveToEx(dc, (int)sx, (int)sy, nullptr);
            LineTo(dc, (int)(sx + wdt * 0.8f), (int)(sy + height * 0.25f));
        }
        if (g_cfg.hp) {
            int bx = (int)(sx - wdt) - 6;
            int by = (int)(sy - height);
            int bh = (int)height;
            HBRUSH bg = CreateSolidBrush(RGB(30, 30, 34));
            RECT r{ bx, by, bx + 3, by + bh };
            FillRect(dc, &r, bg);
            DeleteObject(bg);
            int fh = (int)(bh * (e.hp / 100.f));
            HBRUSH fg = CreateSolidBrush(RGB(70, 220, 110));
            RECT r2{ bx, by + bh - fh, bx + 3, by + bh };
            FillRect(dc, &r2, fg);
            DeleteObject(fg);
        }
        SelectObject(dc, op);
        DeleteObject(pen);

        int ty = (int)(sy - height) - 15;
        if (g_cfg.name) Text(dc, (int)(sx - wdt), ty, e.name, col, g_font);
        ty += 14;
        if (g_cfg.dist) Text(dc, (int)(sx - wdt), ty, std::to_string((int)e.dist) + "m", C_DIM, g_font);
        if (g_cfg.armor && e.armor > 0)
            Text(dc, (int)(sx - wdt), ty + 14, "A" + std::to_string(e.armor), C_DIM, g_font);
    }
}

struct Rect { int x, y, w, h; bool In(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

static int g_tab = 0;
static int g_drag = -1;
static const int MX = 40, MY = 40, MW = 300;

static Rect RowRect(int i) { return { MX + 16, MY + 92 + i * 34, MW - 32, 28 }; }
static Rect SliderRect(int i) { return { MX + 16, MY + 92 + i * 34, MW - 32, 22 }; }

static void DrawToggle(HDC dc, const Rect& r, const char* label, bool on) {
    Text(dc, r.x, r.y + 5, label, C_TXT, g_font);
    Rect pill{ r.x + r.w - 42, r.y + 3, 40, 22 };
    RoundedRect(dc, pill.x, pill.y, pill.w, pill.h, 11,
                on ? C_ACC : RGB(48, 48, 54), on ? C_ACC : C_EDGE);
    RoundedRect(dc, pill.x + (on ? 21 : 3), pill.y + 3, 16, 16, 8,
                RGB(240, 240, 244), RGB(240, 240, 244));
}

static void DrawSlider(HDC dc, const Rect& r, const char* label, float v, const std::string& val) {
    Text(dc, r.x, r.y, label, C_TXT, g_font);
    Text(dc, r.x + r.w - 44, r.y, val, C_DIM, g_font);
    int ty = r.y + 18;
    HBRUSH bg = CreateSolidBrush(RGB(48, 48, 54));
    RECT tr{ r.x, ty, r.x + r.w, ty + 3 };
    FillRect(dc, &tr, bg);
    DeleteObject(bg);
    int kw = (int)(r.w * v);
    HBRUSH fg = CreateSolidBrush(C_ACC);
    RECT fr{ r.x, ty, r.x + kw, ty + 3 };
    FillRect(dc, &fr, fg);
    DeleteObject(fg);
    HBRUSH kb = CreateSolidBrush(RGB(235, 235, 240));
    RECT kr{ r.x + kw - 4, ty - 4, r.x + kw + 4, ty + 7 };
    FillRect(dc, &kr, kb);
    DeleteObject(kb);
}

static void DrawMenu(HDC dc) {
    RoundedRect(dc, MX, MY, MW, 470, 14, C_BG, C_EDGE);
    Text(dc, MX + 16, MY + 14, "ROBRUN", C_TXT, g_fontBig);
    Text(dc, MX + 78, MY + 18, g_attached ? "live" : mem::diag,
         g_attached ? RGB(80, 220, 120) : RGB(255, 150, 60), g_font);

    const char* tabs[] = { "ESP", "SETTINGS" };
    for (int i = 0; i < 2; ++i) {
        Rect r{ MX + 16 + i * 92, MY + 46, 88, 26 };
        RoundedRect(dc, r.x, r.y, r.w, r.h, 13, g_tab == i ? RGB(38, 38, 44) : C_BG, C_EDGE);
        Text(dc, r.x + 26, r.y + 6, tabs[i], g_tab == i ? C_TXT : C_DIM, g_font);
    }

    if (g_tab == 0) {
        DrawToggle(dc, RowRect(0), "Box",      g_cfg.box);
        DrawToggle(dc, RowRect(1), "Skeleton", g_cfg.skel);
        DrawToggle(dc, RowRect(2), "Name",     g_cfg.name);
        DrawToggle(dc, RowRect(3), "Health",   g_cfg.hp);
        DrawToggle(dc, RowRect(4), "Distance", g_cfg.dist);
        DrawToggle(dc, RowRect(5), "Armor",    g_cfg.armor);
        DrawSlider(dc, SliderRect(6), "Range", g_cfg.range / 600.f,
                   std::to_string((int)g_cfg.range) + "m");
        DrawSlider(dc, SliderRect(7), "Fade", g_cfg.fade,
                   std::to_string((int)(g_cfg.fade * 100)) + "%");
    } else {
        DrawToggle(dc, RowRect(0), "No recoil", g_cfg.noRecoil);
        DrawSlider(dc, SliderRect(1), "Strength", g_cfg.recoil,
                   std::to_string((int)(g_cfg.recoil * 100)) + "%");
        Text(dc, MX + 16, MY + 190, "INSERT  menu", C_DIM, g_font);
        Text(dc, MX + 16, MY + 208, "END     quit", C_DIM, g_font);
        Text(dc, MX + 16, MY + 226, "Borderless windowed", C_DIM, g_font);
    }

    char fps[32];
    sprintf_s(fps, "%d fps  %d ents", g_fps.load(), (int)g_ents.size());
    Text(dc, MX + 16, MY + 440, fps, C_DIM, g_font);
}

static void Click(int x, int y, bool down) {
    if (!down) { g_drag = -1; return; }
    for (int i = 0; i < 2; ++i) {
        Rect r{ MX + 16 + i * 92, MY + 46, 88, 26 };
        if (r.In(x, y)) { g_tab = i; return; }
    }
    std::lock_guard<Mx> l(g_cfgMx);
    if (g_tab == 0) {
        for (int i = 0; i < 6; ++i) {
            if (RowRect(i).In(x, y)) {
                bool* t[] = { &g_cfg.box, &g_cfg.skel, &g_cfg.name,
                              &g_cfg.hp, &g_cfg.dist, &g_cfg.armor };
                *t[i] = !*t[i];
                SaveCfg();
                return;
            }
        }
        if (SliderRect(6).In(x, y)) g_drag = 6;
        if (SliderRect(7).In(x, y)) g_drag = 7;
    } else {
        if (RowRect(0).In(x, y)) { g_cfg.noRecoil = !g_cfg.noRecoil; SaveCfg(); return; }
        if (SliderRect(1).In(x, y)) g_drag = 1;
    }
}

static void Drag(int x) {
    if (g_drag < 0) return;
    std::lock_guard<Mx> l(g_cfgMx);
    float v = Clamp01((float)(x - (MX + 16)) / (float)(MW - 32));
    if (g_drag == 6) g_cfg.range = 100.f + v * 500.f;
    else if (g_drag == 7) g_cfg.fade = v;
    else if (g_drag == 1) g_cfg.recoil = v;
}

static void Render() {
    if (!g_memDC) return;
    HBRUSH bg = CreateSolidBrush(RGB(0, 0, 0));
    RECT full{ 0, 0, g_w, g_h };
    FillRect(g_memDC, &full, bg);
    DeleteObject(bg);

    SetBkMode(g_memDC, TRANSPARENT);
    if (g_attached) DrawESP(g_memDC);
    if (g_menu) DrawMenu(g_memDC);

    HDC dc = GetDC(g_wnd);
    BitBlt(dc, 0, 0, g_w, g_h, g_memDC, 0, 0, SRCCOPY);
    ReleaseDC(g_wnd, dc);
}

static void SetClickThrough(bool on) {
    LONG_PTR ex = GetWindowLongPtrW(g_wnd, GWL_EXSTYLE);
    if (on) ex |= WS_EX_TRANSPARENT; else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(g_wnd, GWL_EXSTYLE, ex);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_HOTKEY:
        if (w == 1) {
            bool open = !g_menu.load();
            g_menu = open;
            SetClickThrough(!open);
            SetForegroundWindow(h);
        } else if (w == 2) {
            g_run = false;
        }
        return 0;
    case WM_MOUSEMOVE:   Drag(GET_X_LPARAM(l)); return 0;
    case WM_LBUTTONDOWN: Click(GET_X_LPARAM(l), GET_Y_LPARAM(l), true); return 0;
    case WM_LBUTTONUP:   Click(GET_X_LPARAM(l), GET_Y_LPARAM(l), false); return 0;
    case WM_DESTROY: g_run = false; PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDPIAware();
    LoadCfg();
    LoadOffsetsFromNet();

    g_w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g_h = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"rr";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    g_wnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW,
        L"rr", L"RobRun", WS_POPUP,
        GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
        g_w, g_h, nullptr, nullptr, inst, nullptr);

    SetLayeredWindowAttributes(g_wnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_wnd, SW_SHOW);

    HDC screen = GetDC(nullptr);
    g_memDC = CreateCompatibleDC(screen);
    g_bmp = CreateCompatibleBitmap(screen, g_w, g_h);
    SelectObject(g_memDC, g_bmp);
    ReleaseDC(nullptr, screen);

    g_font = CreateFontA(14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         FIXED_PITCH | FF_MODERN, "Consolas");
    g_fontBig = CreateFontA(18, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, "Consolas");

    RegisterHotKey(g_wnd, 1, 0, VK_INSERT);
    RegisterHotKey(g_wnd, 2, 0, VK_END);

    std::thread(Worker).detach();

    MSG msg{};
    int frames = 0;
    DWORD tick = GetTickCount();

    while (g_run) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!g_menu) RecoilTick();
        Render();

        if (++frames >= 10) {
            DWORD now = GetTickCount();
            g_fps = (int)(frames * 1000 / (now - tick + 1));
            frames = 0;
            tick = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }

    SaveCfg();
    mem::Detach();
    return 0;
}
