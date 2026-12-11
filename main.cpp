// ============================================================
//  ROB RUN - external overlay  (single file)
// ============================================================
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <wininet.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <string>
#include <string.h>
#include <wchar.h>
#include <vector>
#include <chrono>
#include <mutex>
#include <thread>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <algorithm>

#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

// ------------------------------------------------------------
typedef LONG NTSTATUS;
#define NTAPI_ __stdcall

struct ClientId { HANDLE proc; HANDLE thread; };

typedef NTSTATUS(NTAPI_* pNtOpenProcess)(PHANDLE, ACCESS_MASK, void*, void*);
typedef NTSTATUS(NTAPI_* pNtQueryInformationProcess)(HANDLE, UINT, void*, ULONG, PULONG);
typedef NTSTATUS(NTAPI_* pNtQuerySystemInformation)(ULONG, void*, ULONG, PULONG);

static pNtOpenProcess            g_NtOpenProcess = nullptr;
static pNtQueryInformationProcess g_NtQIP = nullptr;
static pNtQuerySystemInformation  g_NtQSI = nullptr;

// ------------------------------------------------------------
struct Vec2 { float x, y; };
struct Vec3 { float x, y, z; };

static inline Vec3 V3(float x, float y, float z) { return Vec3{ x, y, z }; }
static inline Vec3 Sub(const Vec3& a, const Vec3& b) { return V3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float Len(const Vec3& a) { return sqrtf(Dot(a, a)); }
static inline Vec3 Norm(const Vec3& a) { float l = Len(a); return l > 1e-6f ? V3(a.x / l, a.y / l, a.z / l) : V3(0, 0, 0); }
static inline bool Finite(const Vec3& a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// ------------------------------------------------------------
struct Off {
    uint64_t battle_model_ti = 0x8268B10;
    uint64_t il2_statics     = 0xB8;
    uint64_t battle_entities = 0x90;
    uint64_t ents_models     = 0x50;
    uint64_t dict_entries    = 0x18;
    uint64_t arr_data        = 0x20;
    uint64_t entry_size      = 24;
    uint64_t entry_value     = 16;
    uint64_t char_id         = 0x38;
    uint64_t char_data       = 0x40;
    uint64_t data_common     = 0x20;
    uint64_t common_role     = 0x20;
    uint64_t replicated      = 0x60;
    uint64_t repl_pos        = 0x10;
    uint64_t head_pos        = 0xE8;
    uint64_t bc_armor        = 0x1B8;
    uint64_t slots           = 0x248;
    uint64_t slot_ents       = 0x18;
    uint64_t slot_data       = 0x10;
    uint64_t slot_nick       = 0x20;
    uint64_t str_len         = 0x10;
    uint64_t str_chars       = 0x14;
    uint64_t cmcore_ti       = 0x81EA448;
    uint64_t cmcore_inst     = 0x8;
    uint64_t cmcore_brains   = 0x10;
    uint64_t list_items      = 0x10;
    uint64_t brain_cam       = 0x50;
    uint64_t cam_fov         = 0x170;
    uint64_t cam_pos         = 0x10;
    uint64_t cam_fwd         = 0x3C;
    uint64_t cam_right       = 0x48;
    uint64_t cam_up          = 0x54;
    uint64_t player          = 0xD0;
};

struct Cfg {
    bool esp = true;
    bool box = true;
    bool skel = true;
    bool name = true;
    bool health = true;
    bool dist = true;
    bool armor = true;
    bool recoil = false;
    float range = 525.f;
    float fade = 40.f;
    float strength = 1.f;
    int tab = 0;
};

static Cfg g_cfg;
static std::recursive_mutex g_cfgMx;

// ------------------------------------------------------------
static HANDLE g_hProc = nullptr;
static DWORD  g_pid = 0;
static uint64_t g_mod = 0;
static std::atomic<bool> g_run{ true };
static std::atomic<bool> g_menu{ false };
static std::atomic<bool> g_alive{ false };
static Off g_o;
static char g_diag[320] = "starting";
static char g_diagPub[320] = "starting";
static std::mutex g_diagMx;
static HWND g_hwnd = nullptr;
static int g_sw = 0, g_sh = 0;

static void Diag(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char b[320]{};
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(g_diagMx);
    strncpy_s(g_diag, b, _TRUNCATE);
}

// ------------------------------------------------------------
struct Mem {
    template <class T> bool R(uint64_t a, T& out) {
        if (!g_hProc || !a) return false;
        SIZE_T n = 0;
        if (!ReadProcessMemory(g_hProc, (LPCVOID)a, &out, sizeof(T), &n)) return false;
        return n == sizeof(T);
    }
    bool Buf(uint64_t a, void* d, size_t sz) {
        if (!g_hProc || !a) return false;
        SIZE_T n = 0;
        return ReadProcessMemory(g_hProc, (LPCVOID)a, d, sz, &n) && n == sz;
    }
    template <class T> bool P(uint64_t a, T& out) {
        uint64_t p = 0;
        if (!R(a, p) || !p) return false;
        out = (T)p;
        return true;
    }
    template <class T> bool Chain(uint64_t a, T& out, std::initializer_list<uint64_t> offs) {
        uint64_t p = a;
        for (uint64_t o : offs) { uint64_t n = 0; if (!R(p + o, n) || !n) return false; p = n; }
        out = (T)p;
        return true;
    }
};
static Mem M;

// ------------------------------------------------------------
static bool IsAdmin() {
    BOOL b = FALSE; PSID sid = nullptr;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &sid)) {
        CheckTokenMembership(nullptr, sid, &b);
        FreeSid(sid);
    }
    return b != FALSE;
}

static void RelaunchElevated() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.lpVerb = L"runas";
    sei.lpFile = path;
    sei.nShow  = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

// ------------------------------------------------------------
static DWORD FindGamePid() {
    struct F { DWORD pid; };
    F f{ 0 };
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        if (!IsWindowVisible(h)) return TRUE;
        wchar_t t[256]{}; GetWindowTextW(h, t, 256);
        wchar_t c[128]{}; GetClassNameW(h, c, 128);
        char a[256]{};
        WideCharToMultiByte(CP_ACP, 0, t, -1, a, sizeof a, nullptr, nullptr);
        CharLowerA(a);
        bool hit = strstr(a, "rob run") || strstr(a, "robrun") || !_wcsicmp(c, L"UnityWndClass");
        if (hit) {
            DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
            if (pid) { ((F*)p)->pid = pid; return FALSE; }
        }
        return TRUE;
    }, (LPARAM)&f);
    return f.pid;
}

// ------------------------------------------------------------
static bool Verify(HANDLE h) {
    if (!g_NtQIP || !h) return false;
    struct { void* r1; uint64_t peb; void* r2; void* r3; void* r4; void* r5; } pbi{};
    ULONG rl = 0;
    if (g_NtQIP(h, 0, &pbi, sizeof(pbi), &rl) < 0 || !pbi.peb) return false;
    BYTE b[8]{};
    SIZE_T n = 0;
    return ReadProcessMemory(h, (LPCVOID)pbi.peb, b, 8, &n) && n == 8;
}

static int QueryProt(HANDLE h) {
    if (!g_NtQIP || !h) return -1;
    ULONG prot = 0, rl = 0;
    if (g_NtQIP(h, 61, &prot, 4, &rl) < 0) return -1;
    return (int)((prot >> 8) & 0xFF);
}

static bool OpenProc(DWORD pid, char* errs, size_t en) {
    const DWORD masks[] = {
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
        PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION,
        PROCESS_VM_READ,
        PROCESS_QUERY_LIMITED_INFORMATION
    };
    char tmp[260]{};
    HANDLE fallback = nullptr;

    for (DWORD m : masks) {
        HANDLE h = OpenProcess(m, FALSE, pid);
        char s[48]{};
        if (h) {
            sprintf_s(s, "K%lX:ok ", m);
            strncat_s(tmp, s, _TRUNCATE);
            if (Verify(h)) { if (fallback) CloseHandle(fallback); g_hProc = h; strncat_s(errs, en, tmp, _TRUNCATE); return true; }
            if (!fallback) fallback = h; else CloseHandle(h);
        } else {
            sprintf_s(s, "K%lX:%ld ", m, GetLastError());
            strncat_s(tmp, s, _TRUNCATE);
        }

        OBJECT_ATTRIBUTES oa{ sizeof(oa) };
        ClientId cid{ (HANDLE)(uintptr_t)pid, nullptr };
        HANDLE hn = nullptr;
        NTSTATUS st = g_NtOpenProcess(&hn, m, &oa, &cid);
        sprintf_s(s, "N%lX:%08lX ", m, (unsigned long)st);
        strncat_s(tmp, s, _TRUNCATE);
        if (st >= 0 && hn) {
            if (Verify(hn)) { if (fallback) CloseHandle(fallback); g_hProc = hn; strncat_s(errs, en, tmp, _TRUNCATE); return true; }
            if (!fallback) fallback = hn; else CloseHandle(hn);
        }
    }
    if (fallback) g_hProc = fallback;
    strncat_s(errs, en, tmp, _TRUNCATE);
    return g_hProc != nullptr;
}

// ------------------------------------------------------------
struct SHTE { USHORT pid; USHORT bt; UCHAR type; UCHAR attr; USHORT handle; void* obj; ULONG access; };
struct SHI  { ULONG count; SHTE h[1]; };

static HANDLE OpenOwner(USHORT opid) {
    const DWORD ms[] = { PROCESS_DUP_HANDLE, PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION };
    for (DWORD m : ms) { HANDLE o = OpenProcess(m, FALSE, opid); if (o) return o; }
    return nullptr;
}

static bool StealHandle(DWORD pid, char* why, size_t wn) {
    if (!g_NtQSI) { strncpy_s(why, wn, "no qsi", _TRUNCATE); return false; }
    ULONG sz = 1 << 20;
    std::vector<BYTE> buf;
    NTSTATUS st = 0;
    for (int i = 0; i < 10; ++i) {
        buf.resize(sz);
        ULONG need = 0;
        st = g_NtQSI(16, buf.data(), sz, &need);
        if (st == 0) break;
        sz = need + 0x20000;
    }
    if (st != 0) { strncpy_s(why, wn, "qsi fail", _TRUNCATE); return false; }

    SHI* si = (SHI*)buf.data();
    UCHAR procType = 0xFF;
    for (ULONG i = 0; i < si->count; ++i)
        if (si->h[i].pid == (USHORT)GetCurrentProcessId()) { procType = si->h[i].type; break; }
    if (procType == 0xFF) { strncpy_s(why, wn, "no type", _TRUNCATE); return false; }

    int found = 0, owners = 0, dups = 0;
    for (ULONG i = 0; i < si->count && found < 400; ++i) {
        SHTE& e = si->h[i];
        if (e.pid != (USHORT)pid || e.type != procType) continue;
        ++found;
        HANDLE owner = OpenOwner(e.pid);
        if (!owner) continue;
        ++owners;
        HANDLE dup = nullptr;
        if (DuplicateHandle(owner, (HANDLE)(uintptr_t)e.handle, GetCurrentProcess(), &dup,
                            0, FALSE, DUPLICATE_SAME_ACCESS) && dup) {
            ++dups;
            if (Verify(dup)) {
                if (g_hProc) CloseHandle(g_hProc);
                g_hProc = dup;
                CloseHandle(owner);
                return true;
            }
            CloseHandle(dup);
        }
        CloseHandle(owner);
    }
    char b[64]{};
    sprintf_s(b, "f%d o%d d%d", found, owners, dups);
    strncpy_s(why, wn, b, _TRUNCATE);
    return false;
}

// ------------------------------------------------------------
static uint64_t ModPeb() {
    if (!g_NtQIP || !g_hProc) return 0;
    struct { void* r1; uint64_t peb; void* r2; void* r3; void* r4; void* r5; } pbi{};
    ULONG rl = 0;
    if (g_NtQIP(g_hProc, 0, &pbi, sizeof(pbi), &rl) < 0 || !pbi.peb) return 0;

    uint64_t ldr = 0;
    if (!M.R(pbi.peb + 0x18, ldr) || !ldr) return 0;
    uint64_t head = 0;
    if (!M.R(ldr + 0x20, head) || !head) return 0;

    uint64_t cur = head;
    for (int i = 0; i < 512; ++i) {
        uint64_t flink = 0;
        if (!M.R(cur, flink) || !flink || flink == head) break;
        cur = flink;
        uint64_t e = cur - 0x10;
        uint64_t base = 0;
        if (!M.R(e + 0x30, base) || !base) continue;
        USHORT len = 0; uint64_t nb = 0;
        if (!M.R(e + 0x58, len) || !len || len > 512) continue;
        if (!M.R(e + 0x60, nb) || !nb) continue;
        wchar_t nm[256]{};
        if (!M.Buf(nb, nm, len)) continue;
        nm[len / 2] = 0;
        if (!_wcsicmp(nm, L"GameAssembly.dll")) return base;
    }
    return 0;
}

static uint64_t ModPsapi() {
    HMODULE mods[1024]; DWORD need = 0;
    if (!EnumProcessModulesEx(g_hProc, mods, sizeof mods, &need, LIST_MODULES_ALL)) return 0;
    DWORD n = need / sizeof(HMODULE);
    for (DWORD i = 0; i < n && i < 1024; ++i) {
        wchar_t nm[MAX_PATH]{};
        if (!GetModuleBaseNameW(g_hProc, mods[i], nm, MAX_PATH)) continue;
        if (!_wcsicmp(nm, L"GameAssembly.dll")) return (uint64_t)mods[i];
    }
    return 0;
}

static uint64_t ModTlhelp(DWORD pid) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (s == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32W me{ sizeof(me) };
    uint64_t r = 0;
    if (Module32FirstW(s, &me)) {
        do { if (!_wcsicmp(me.szModule, L"GameAssembly.dll")) { r = (uint64_t)me.modBaseAddr; break; } }
        while (Module32NextW(s, &me));
    }
    CloseHandle(s);
    return r;
}

// ------------------------------------------------------------
static bool Attach() {
    DWORD pid = FindGamePid();
    if (!pid) { Diag("no window"); return false; }
    g_pid = pid;

    char errs[260]{};
    if (!OpenProc(pid, errs, sizeof errs)) {
        char why[64]{};
        StealHandle(pid, why, sizeof why);
        int p = QueryProt(g_hProc);
        Diag("pid %lu adm%d ppl%d [%s][%s]", pid, IsAdmin() ? 1 : 0, p, errs, why);
        if (!g_hProc) return false;
    }
    if (!g_hProc) { Diag("pid %lu no handle", pid); return false; }

    uint64_t b = ModPeb();
    if (!b) b = ModPsapi();
    if (!b) b = ModTlhelp(pid);
    if (!b) { Diag("pid %lu no mod adm%d", pid, IsAdmin() ? 1 : 0); return false; }
    g_mod = b;
    Diag("ok pid %lu mod %llX", pid, (unsigned long long)b);
    return true;
}

// ------------------------------------------------------------
static std::string HttpGet(const wchar_t* url) {
    std::string out;
    HINTERNET h = InternetOpenW(L"rr", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!h) return out;
    HINTERNET f = InternetOpenUrlW(h, url, nullptr, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    if (f) {
        char b[4096]; DWORD n = 0;
        while (InternetReadFile(f, b, sizeof b, &n) && n) out.append(b, n);
        InternetCloseHandle(f);
    }
    InternetCloseHandle(h);
    return out;
}

static uint64_t Grab(const std::string& js, const char* key, uint64_t fb) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = js.find(k);
    if (p == std::string::npos) return fb;
    p = js.find(':', p + k.size());
    if (p == std::string::npos) return fb;
    ++p;
    while (p < js.size() && (js[p] == ' ' || js[p] == '"')) ++p;
    char* end = nullptr;
    uint64_t v = strtoull(js.c_str() + p, &end, 0);
    if (end == js.c_str() + p) return fb;
    return v ? v : fb;
}

static void FetchOffsets() {
    std::string js = HttpGet(L"https://raw.githubusercontent.com/iGhaster/Offsets/main/offsets.json");
    if (js.size() < 2000) return;
    Off o;
    o.battle_model_ti = Grab(js, "battle_model_ti", o.battle_model_ti);
    o.il2_statics     = Grab(js, "il2_statics", o.il2_statics);
    o.battle_entities = Grab(js, "battle_entities", o.battle_entities);
    o.ents_models     = Grab(js, "ents_models", o.ents_models);
    o.dict_entries    = Grab(js, "dict_entries", o.dict_entries);
    o.arr_data        = Grab(js, "arr_data", o.arr_data);
    o.entry_size      = Grab(js, "entry_size", o.entry_size);
    o.entry_value     = Grab(js, "entry_value", o.entry_value);
    o.char_id         = Grab(js, "char_id", o.char_id);
    o.char_data       = Grab(js, "char_data", o.char_data);
    o.data_common     = Grab(js, "data_common", o.data_common);
    o.common_role     = Grab(js, "common_role", o.common_role);
    o.replicated      = Grab(js, "replicated", o.replicated);
    o.repl_pos        = Grab(js, "repl_pos", o.repl_pos);
    o.head_pos        = Grab(js, "head_pos", o.head_pos);
    o.bc_armor        = Grab(js, "bc_armor", o.bc_armor);
    o.slots           = Grab(js, "slots", o.slots);
    o.slot_ents       = Grab(js, "slot_ents", o.slot_ents);
    o.slot_data       = Grab(js, "slot_data", o.slot_data);
    o.slot_nick       = Grab(js, "slot_nick", o.slot_nick);
    o.cmcore_ti       = Grab(js, "cmcore_ti", o.cmcore_ti);
    o.cmcore_inst     = Grab(js, "cmcore_inst", o.cmcore_inst);
    o.cmcore_brains   = Grab(js, "cmcore_brains", o.cmcore_brains);
    o.list_items      = Grab(js, "list_items", o.list_items);
    o.brain_cam       = Grab(js, "brain_cam", o.brain_cam);
    o.cam_fov         = Grab(js, "cam_fov", o.cam_fov);
    o.cam_pos         = Grab(js, "cam_pos", o.cam_pos);
    o.cam_fwd         = Grab(js, "cam_fwd", o.cam_fwd);
    o.cam_right       = Grab(js, "cam_right", o.cam_right);
    o.cam_up          = Grab(js, "cam_up", o.cam_up);
    o.player          = Grab(js, "player", o.player);
    if (o.battle_model_ti > 0x1000 && o.battle_model_ti < 0x20000000) g_o = o;
}

// ------------------------------------------------------------
struct Cam { Vec3 pos, fwd, right, up; float fov = 60.f; bool ok = false; };

static bool BuildCam(Cam& c) {
    if (!g_mod) return false;
    uint64_t core = 0, inst = 0, brains = 0, items = 0, brain = 0, cam = 0;
    if (!M.Chain<uint64_t>(g_mod + g_o.cmcore_ti, core, { 0 })) return false;
    if (!M.Chain<uint64_t>(core, inst, { g_o.il2_statics })) return false;
    if (!M.Chain<uint64_t>(inst, brains, { g_o.cmcore_inst })) return false;
    if (!M.Chain<uint64_t>(brains, items, { g_o.cmcore_brains })) return false;
    if (!M.Chain<uint64_t>(items, brain, { g_o.list_items })) return false;
    if (!M.Chain<uint64_t>(brain, cam, { g_o.brain_cam })) return false;

    Vec3 p, f, r, u; float fov = 0;
    if (!M.R(cam + g_o.cam_pos, p)) return false;
    if (!M.R(cam + g_o.cam_fwd, f)) return false;
    if (!M.R(cam + g_o.cam_right, r)) return false;
    if (!M.R(cam + g_o.cam_up, u)) return false;
    if (!M.R(cam + g_o.cam_fov, fov)) fov = 60.f;
    if (!Finite(p) || !Finite(f) || !Finite(r) || !Finite(u)) return false;
    if (Len(p) < 1.f || Len(f) < 0.01f) return false;
    if (fov < 1.f || fov > 179.f) fov = 60.f;

    c.pos = p; c.fwd = Norm(f); c.right = Norm(r); c.up = Norm(u); c.fov = fov; c.ok = true;
    return true;
}

static bool W2S(const Cam& c, const Vec3& w, float& sx, float& sy) {
    Vec3 rel = Sub(w, c.pos);
    float z = Dot(rel, c.fwd);
    if (z < 0.15f) return false;
    float x = Dot(rel, c.right);
    float y = Dot(rel, c.up);
    float th = tanf(c.fov * 0.5f * 3.14159265f / 180.f);
    if (th < 1e-4f) return false;
    float aspect = (float)g_sw / (float)g_sh;
    sx = g_sw * 0.5f + (x / (z * th * aspect)) * (g_sw * 0.5f);
    sy = g_sh * 0.5f - (y / (z * th)) * (g_sh * 0.5f);
    return std::isfinite(sx) && std::isfinite(sy);
}

// ------------------------------------------------------------
static HFONT g_font = nullptr;
static HBRUSH g_bg = nullptr, g_panel = nullptr, g_on = nullptr, g_off = nullptr;
static HPEN g_penBox = nullptr, g_penBone = nullptr;

static void InitGdi() {
    g_font = CreateFontW(13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Consolas");
    g_bg     = CreateSolidBrush(RGB(0, 0, 0));
    g_panel  = CreateSolidBrush(RGB(26, 26, 28));
    g_on     = CreateSolidBrush(RGB(88, 140, 255));
    g_off    = CreateSolidBrush(RGB(58, 58, 62));
    g_penBox = CreatePen(PS_SOLID, 1, RGB(88, 140, 255));
    g_penBone = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
}

static void Text(HDC dc, int x, int y, COLORREF col, const wchar_t* s) {
    SetTextColor(dc, col);
    TextOutW(dc, x, y, s, (int)wcslen(s));
}

static void TextA(HDC dc, int x, int y, COLORREF col, const char* s) {
    wchar_t w[320]{};
    MultiByteToWideChar(CP_ACP, 0, s, -1, w, 320);
    Text(dc, x, y, col, w);
}

static void Panel(HDC dc, int x, int y, int w, int h) {
    RECT r{ x, y, x + w, y + h };
    FillRect(dc, &r, g_panel);
    FrameRect(dc, &r, (HBRUSH)GetStockObject(GRAY_BRUSH));
}

static void Pill(HDC dc, int x, int y, bool on) {
    RECT r{ x, y, x + 30, y + 14 };
    FillRect(dc, &r, on ? g_on : g_off);
    int kx = on ? x + 17 : x + 1;
    RECT k{ kx, y + 1, kx + 12, y + 13 };
    FillRect(dc, &k, (HBRUSH)GetStockObject(WHITE_BRUSH));
}

static void Slide(HDC dc, int x, int y, int w, float frac, const wchar_t* label) {
    RECT t{ x, y + 13, x + w, y + 16 };
    FillRect(dc, &t, g_off);
    int kx = x + (int)(frac * (w - 6));
    RECT f{ x, y + 13, kx + 3, y + 16 };
    FillRect(dc, &f, g_on);
    RECT k{ kx, y + 9, kx + 7, y + 20 };
    FillRect(dc, &k, (HBRUSH)GetStockObject(WHITE_BRUSH));
    Text(dc, x, y - 1, RGB(220, 220, 220), label);
}

// ------------------------------------------------------------
static int g_px = 40, g_py = 30, g_pw = 250;
static const int ROW = 26;

static void DrawEsp(HDC dc, const Cam& cam) {
    HDC mdc = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, g_sw, g_sh);
    HGDIOBJ old = SelectObject(mdc, bmp);
    RECT full{ 0, 0, g_sw, g_sh };
    FillRect(mdc, &full, g_bg);
    HGDIOBJ of = SelectObject(mdc, g_font);
    SetBkMode(mdc, TRANSPARENT);

    if (g_mod && cam.ok) {
        uint64_t cls = 0, statics = 0, model = 0, dict = 0, arr = 0;
        int count = 0;
        if (M.R(g_mod + g_o.battle_model_ti, cls) && cls &&
            M.R(cls + g_o.il2_statics, statics) && statics &&
            M.R(statics + g_o.battle_entities, model) && model &&
            M.R(model + g_o.ents_models, dict) && dict &&
            M.R(dict + g_o.dict_entries, arr) && arr &&
            M.R(dict + g_o.arr_data, count) && count > 0) {

            if (count > 2048) count = 2048;

            for (int i = 0; i < count; ++i) {
                uint64_t e = 0, ch = 0, rep = 0;
                if (!M.R(arr + (uint64_t)i * g_o.entry_size + g_o.entry_value, e) || !e) continue;
                if (!M.R(e + g_o.char_data, ch) || !ch) continue;
                if (!M.R(ch + g_o.replicated, rep) || !rep) continue;

                Vec3 pos;
                if (!M.R(rep + g_o.repl_pos, pos) || !Finite(pos)) continue;

                float d = Len(Sub(pos, cam.pos));
                if (d > g_cfg.range) continue;

                Vec3 head = pos;
                uint64_t hp = 0;
                if (M.R(e + g_o.head_pos, hp) && hp) {
                    Vec3 h2;
                    if (M.R(hp + 0x10, h2) && Finite(h2)) head = h2;
                }
                if (Len(Sub(head, pos)) < 0.2f) head = V3(pos.x, pos.y + 1.7f, pos.z);

                float fx, fy, hx, hy;
                if (!W2S(cam, pos, fx, fy)) continue;
                if (!W2S(cam, head, hx, hy)) continue;

                float hgt = fy - hy;
                if (hgt < 6.f || hgt > 1600.f) continue;
                float wid = hgt * 0.45f;
                if (wid < 3.f) wid = 3.f;
                int cx = (int)((hx + fx) * 0.5f);

                float armor = 0;
                M.R(e + g_o.bc_armor, armor);

                int alpha = 255;
                if (g_cfg.fade > 0.f && d > g_cfg.range * 0.5f) {
                    float t = (d - g_cfg.range * 0.5f) / (g_cfg.range * 0.5f);
                    alpha = (int)(255.f * (1.f - t * (g_cfg.fade / 100.f)));
                    if (alpha < 30) alpha = 30;
                }
                BYTE a = (BYTE)alpha;
                COLORREF col = RGB(a, (BYTE)(a * 0.85f), (BYTE)(a * 0.85f));

                if (g_cfg.box) {
                    HGDIOBJ op = SelectObject(mdc, g_penBox);
                    HBRUSH ob = (HBRUSH)SelectObject(mdc, GetStockObject(NULL_BRUSH));
                    Rectangle(mdc, (int)(cx - wid / 2), (int)hy, (int)(cx + wid / 2), (int)fy);
                    SelectObject(mdc, ob);
                    SelectObject(mdc, op);
                }

                if (g_cfg.skel) {
                    HGDIOBJ sp = SelectObject(mdc, g_penBone);
                    MoveToEx(mdc, cx, (int)hy, nullptr);
                    LineTo(mdc, cx, (int)fy);
                    MoveToEx(mdc, (int)(cx - wid / 2), (int)(hy + hgt * 0.3f), nullptr);
                    LineTo(mdc, (int)(cx + wid / 2), (int)(hy + hgt * 0.3f));
                    SelectObject(mdc, sp);
                }

                if (g_cfg.armor && armor > 0.f) {
                    int bh = (int)(hgt * 0.6f);
                    RECT bo{ (int)(cx - wid / 2) - 6, (int)hy, (int)(cx - wid / 2) - 3, (int)hy + bh };
                    FillRect(mdc, &bo, g_off);
                    float f = armor / 100.f; if (f > 1.f) f = 1.f;
                    RECT bf{ bo.left, (int)(bo.bottom - bh * f), bo.right, bo.bottom };
                    FillRect(mdc, &bf, g_on);
                }

                wchar_t buf[64]{};
                if (g_cfg.name) {
                    uint64_t s1 = 0, s2 = 0, s3 = 0, s4 = 0;
                    if (M.Chain<uint64_t>(e, s1, { g_o.slots }) &&
                        M.Chain<uint64_t>(s1, s2, { g_o.slot_ents }) &&
                        M.Chain<uint64_t>(s2, s3, { g_o.slot_data }) &&
                        M.Chain<uint64_t>(s3, s4, { g_o.slot_nick })) {
                        int len = 0;
                        if (M.R(s4 + g_o.str_len, len) && len > 0 && len < 32) {
                            if (M.Buf(s4 + g_o.str_chars, buf, len * 2)) buf[len] = 0;
                        }
                    }
                    if (buf[0]) Text(mdc, cx - (int)(wcslen(buf) * 3.5f), (int)hy - 16, col, buf);
                }

                if (g_cfg.dist) {
                    swprintf_s(buf, L"%dm", (int)d);
                    Text(mdc, cx - 8, (int)fy + 3, col, buf);
                }
            }
        }
    }

    int py = g_py;
    Panel(mdc, g_px, py, g_pw, 40);
    Text(mdc, g_px + 10, py + 8, RGB(88, 140, 255), L"ROBRUN");
    {
        std::lock_guard<std::mutex> l(g_diagMx);
        TextA(mdc, g_px + 70, py + 9, RGB(150, 150, 150), g_diagPub);
    }

    int ty = py + 48;
    Panel(mdc, g_px, ty, g_pw, 22);
    RECT t1{ g_px + 4, ty + 4, g_px + 64, ty + 18 };
    RECT t2{ g_px + 68, ty + 4, g_px + 132, ty + 18 };
    FillRect(mdc, g_cfg.tab == 0 ? &t1 : &t2, g_on);
    Text(mdc, g_px + 16, ty + 4, RGB(255, 255, 255), L"ESP");
    Text(mdc, g_px + 76, ty + 4, RGB(255, 255, 255), L"SETTINGS");

    int ry = ty + 28;
    Panel(mdc, g_px, ry, g_pw, 300);

    const wchar_t* names[] = { L"Box", L"Skeleton", L"Name", L"Health", L"Distance", L"Armor" };
    bool* vals[] = { &g_cfg.box, &g_cfg.skel, &g_cfg.name, &g_cfg.health, &g_cfg.dist, &g_cfg.armor };

    if (g_cfg.tab == 0) {
        for (int i = 0; i < 6; ++i) {
            Text(mdc, g_px + 14, ry + 8 + i * ROW, RGB(225, 225, 225), names[i]);
            Pill(mdc, g_px + g_pw - 46, ry + 6 + i * ROW, *vals[i]);
        }
        int sy = ry + 8 + 6 * ROW + 6;
        wchar_t lb[32]{};
        swprintf_s(lb, L"Range  %dm", (int)g_cfg.range);
        Slide(mdc, g_px + 14, sy, g_pw - 28, (g_cfg.range - 50.f) / 550.f, lb);
        swprintf_s(lb, L"Fade  %d%%", (int)g_cfg.fade);
        Slide(mdc, g_px + 14, sy + 36, g_pw - 28, g_cfg.fade / 100.f, lb);
    } else {
        Text(mdc, g_px + 14, ry + 8, RGB(225, 225, 225), L"No recoil");
        Pill(mdc, g_px + g_pw - 46, ry + 6, g_cfg.recoil);
        Slide(mdc, g_px + 14, ry + 42, g_pw - 28, g_cfg.strength / 3.f, L"Strength");
        Text(mdc, g_px + 14, ry + 82, RGB(140, 140, 140), L"INSERT = menu");
    }

    {
        std::lock_guard<std::mutex> l(g_diagMx);
        TextA(mdc, g_px + 14, ry + 268, RGB(140, 140, 140), g_diagPub);
    }

    SelectObject(mdc, of);
    BitBlt(dc, 0, 0, g_sw, g_sh, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteObject(bmp);
    DeleteDC(mdc);
}

// ------------------------------------------------------------
static void Click(int mx, int my) {
    int ty = g_py + 48;
    if (my >= ty + 4 && my <= ty + 18) {
        if (mx >= g_px + 4 && mx <= g_px + 64) { g_cfg.tab = 0; return; }
        if (mx >= g_px + 68 && mx <= g_px + 132) { g_cfg.tab = 1; return; }
    }
    int ry = ty + 28;
    if (g_cfg.tab == 0) {
        bool* vals[] = { &g_cfg.box, &g_cfg.skel, &g_cfg.name, &g_cfg.health, &g_cfg.dist, &g_cfg.armor };
        for (int i = 0; i < 6; ++i) {
            int y = ry + 6 + i * ROW;
            if (my >= y && my <= y + 16 && mx >= g_px + 8) { *vals[i] = !*vals[i]; return; }
        }
        int sy = ry + 8 + 6 * ROW + 6;
        if (my >= sy + 6 && my <= sy + 24) {
            float f = (float)(mx - g_px - 14) / (float)(g_pw - 34);
            if (f < 0) f = 0; if (f > 1) f = 1;
            g_cfg.range = 50.f + f * 550.f;
            return;
        }
        if (my >= sy + 42 && my <= sy + 60) {
            float f = (float)(mx - g_px - 14) / (float)(g_pw - 34);
            if (f < 0) f = 0; if (f > 1) f = 1;
            g_cfg.fade = f * 100.f;
            return;
        }
    } else {
        if (my >= ry + 6 && my <= ry + 22 && mx >= g_px + 8) { g_cfg.recoil = !g_cfg.recoil; return; }
        if (my >= ry + 48 && my <= ry + 66) {
            float f = (float)(mx - g_px - 14) / (float)(g_pw - 34);
            if (f < 0) f = 0; if (f > 1) f = 1;
            g_cfg.strength = f * 3.f;
            return;
        }
    }
}

// ------------------------------------------------------------
static void RenderThread() {
    auto lastDiag = std::chrono::steady_clock::now();
    bool prevDown = false;

    while (g_run) {
        auto t0 = std::chrono::steady_clock::now();

        if (GetAsyncKeyState(VK_INSERT) & 1) {
            bool m = !g_menu;
            g_menu = m;
            LONG ex = GetWindowLongW(g_hwnd, GWL_EXSTYLE);
            if (m) ex &= ~WS_EX_TRANSPARENT; else ex |= WS_EX_TRANSPARENT;
            SetWindowLongW(g_hwnd, GWL_EXSTYLE, ex);
        }

        if (g_menu) {
            POINT p{}; GetCursorPos(&p);
            bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (down && !prevDown) Click(p.x, p.y);
            prevDown = down;
        }

        Cam cam;
        BuildCam(cam);

        HDC dc = GetDC(g_hwnd);
        if (dc) {
            std::lock_guard<std::recursive_mutex> l(g_cfgMx);
            DrawEsp(dc, cam);
            ReleaseDC(g_hwnd, dc);
        }

        auto now = std::chrono::steady_clock::now();
        if (now - lastDiag > std::chrono::seconds(4)) {
            std::lock_guard<std::mutex> l(g_diagMx);
            strncpy_s(g_diagPub, g_diag, _TRUNCATE);
            lastDiag = now;
        }

        auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (el < 16) Sleep((DWORD)(16 - el));
    }
}

static void AttachThread() {
    while (g_run) {
        if (!g_alive) {
            if (Attach()) g_alive = true;
            else Sleep(2000);
        } else {
            DWORD code = 0;
            if (!GetExitCodeProcess(g_hProc, &code) || code != STILL_ACTIVE) {
                g_alive = false;
                if (g_hProc) { CloseHandle(g_hProc); g_hProc = nullptr; }
                g_mod = 0;
            }
            Sleep(1000);
        }
    }
}

static void RecoilThread() {
    while (g_run) {
        if (g_cfg.recoil && (GetAsyncKeyState(VK_LBUTTON) & 0x8000)) {
            INPUT in{};
            in.type = INPUT_MOUSE;
            in.mi.dwFlags = MOUSEEVENTF_MOVE;
            in.mi.dx = (LONG)(1.0f * g_cfg.strength);
            in.mi.dy = (LONG)(2.0f * g_cfg.strength);
            SendInput(1, &in, sizeof in);
            Sleep(12);
        } else Sleep(8);
    }
}

// ------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { g_run = false; PostQuitMessage(0); return 0; }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r{ 0, 0, g_sw, g_sh };
        FillRect(dc, &r, g_bg);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, LPWSTR, int) {
    if (!IsAdmin()) RelaunchElevated();

    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (nt) {
        g_NtOpenProcess = (pNtOpenProcess)GetProcAddress(nt, "NtOpenProcess");
        g_NtQIP = (pNtQueryInformationProcess)GetProcAddress(nt, "NtQueryInformationProcess");
        g_NtQSI = (pNtQuerySystemInformation)GetProcAddress(nt, "NtQuerySystemInformation");
    }
    if (!g_NtOpenProcess || !g_NtQIP) {
        MessageBoxW(nullptr, L"ntdll exports missing", L"robrun", MB_ICONERROR);
        return 1;
    }

    g_sw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g_sh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int ox = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int oy = GetSystemMetrics(SM_YVIRTUALSCREEN);

    InitGdi();

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"RRoverlay";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"RRoverlay", L"rr", WS_POPUP,
        ox, oy, g_sw, g_sh,
        nullptr, nullptr, hi, nullptr);

    if (!g_hwnd) return 1;

    SetLayeredWindowAttributes(g_hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(g_hwnd, SW_SHOW);

    std::thread t1(AttachThread); t1.detach();
    std::thread t2(RecoilThread); t2.detach();
    std::thread t3([] { FetchOffsets(); }); t3.detach();

    std::thread rt(RenderThread);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_run = false;
    rt.join();
    return 0;
}
