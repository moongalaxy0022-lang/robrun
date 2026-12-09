#include <windows.h>
#include <cmath>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <thread>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "offsets.h"
#include "mem.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "shell32.lib")

// ============================================================================
//  RobRun external ESP - one file.
//  INSERT = menu, END = quit. Borderless windowed.
// ============================================================================

struct Config {
    bool  box = true, skel = true, name = true, hp = true, dist = true, armor = true;
    float range = 300.f, fade = 0.35f;
    bool  noRecoil = false;
    float recoil = 0.5f;
};

static Config   g_cfg;
static std::mutex g_cfgMx;
static std::atomic<bool> g_run{ true };
static std::atomic<bool> g_menu{ true };
static std::atomic<bool> g_attached{ false };
static std::atomic<int>  g_fps{ 0 };

static HWND  g_wnd = nullptr;
static HDC   g_memDC = nullptr;
static HBITMAP g_bmp = nullptr;
static HFONT g_font = nullptr, g_fontBig = nullptr;
static int   g_w = 0, g_h = 0;

static const COLORREF C_BG   = RGB(19, 19, 21);
static const COLORREF C_EDGE = RGB(40, 40, 46);
static const COLORREF C_TXT  = RGB(226, 226, 230);
static const COLORREF C_DIM  = RGB(128, 128, 138);
static const COLORREF C_ACC  = RGB(64, 140, 255);

// ---------------------------------------------------------------- config ---
static std::string CfgPath() {
    char p[MAX_PATH]{};
    GetEnvironmentVariableA("APPDATA", p, MAX_PATH);
    std::string d = std::string(p) + "\\RobRun";
    CreateDirectoryA(d.c_str(), nullptr);
    return d + "\\config.json";
}

static void SaveCfg() {
    std::lock_guard<std::mutex> l(g_cfgMx);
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
    std::lock_guard<std::mutex> l(g_cfgMx);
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

// ---------------------------------------------------------------- math -----
struct Vec3 { float x, y, z; };
static Vec3 Sub(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static Vec3 g_camPos{}, g_camFwd{}, g_camRight{}, g_camUp{};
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

// ---------------------------------------------------------------- entities -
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

static void Worker() {
    while (g_run) {
        if (!mem::Attach()) {
            g_attached = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        g_attached = true;

        // ---- camera ----
        g_haveCam = false;
        if (uintptr_t cls = mem::Ptr(mem::base + g_off.cmcore_ti)) {
            if (uintptr_t st = mem::Ptr(cls + g_off.il2_statics)) {
                if (uintptr_t inst = mem::Ptr(st + g_off.cmcore_inst)) {
                    if (uintptr_t br = mem::Ptr(inst + g_off.cmcore_brains)) {
                        if (uintptr_t items = mem::Ptr(br + g_off.list_items)) {
                            if (uintptr_t brain = mem::Ptr(items)) {
                                if (uintptr_t cam = mem::Ptr(brain + g_off.brain_cam)) {
                                    mem::Read(cam + g_off.cam_fov, g_fov);
                                    g_haveCam =
                                        mem::ReadVec3(cam + 0x10, g_camPos) &&
                                        mem::ReadVec3(cam + 0x3C, g_camFwd) &&
                                        mem::ReadVec3(cam + 0x48, g_camRight) &&
                                        mem::ReadVec3(cam + 0x54, g_camUp);
                                    if (g_fov < 20 || g_fov > 140) g_fov = 70.f;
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

                        if (uintptr_t cd = mem::Ptr(e + g_off.char_data)) {
                            if (uintptr_t cm = mem::Ptr(cd + g_off.data_common)) {
                                int role = 0;
                                mem::Read(cm + g_off.common_role, role);
                                out.role = role;
                            }
                        }

                        out.dist = sqrtf(Dot(Sub(out.pos, g_selfPos), Sub(out.pos, g_selfPos)));

                        // nickname via slot table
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

// ---------------------------------------------------------------- no recoil -
static void RecoilTick() {
    static float accum = 0.f;
    bool fire = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (!g_attached || !fire || g_menu) { accum = 0.f; return; }
    accum = min(accum + 0.35f, 4.f);
    float s = g_cfg.recoil * accum;
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = 0;
    in.mi.dy = (LONG)lroundf(s);
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &in, sizeof(INPUT));
}

// ---------------------------------------------------------------- drawing --
static void RoundedRect(HDC dc, int x, int y, int w, int h, int r, COLORREF fill, COLORREF edge) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN   p = CreatePen(PS_SOLID, 1, edge);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, x, y, x + w, y + h, r, r);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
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

        float t = 1.f - (e.dist / g_cfg.range);
        float alpha = min(1.f, g_cfg.fade + t * (1.f - g_cfg.fade));
        int  a = (int)(alpha * 255.f);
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

// ---------------------------------------------------------------- menu -----
struct Rect { int x, y, w, h; bool In(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

static int  g_tab = 0;
static int  g_drag = -1;

static const int MX = 40, MY = 40, MW = 300;

static Rect RowRect(int i) { return { MX + 16, MY + 92 + i * 34, MW - 32, 28 }; }
static Rect SliderRect(int i) { return { MX + 16, MY + 92 + i * 34, MW - 32, 22 }; }

static void DrawToggle(HDC dc, const Rect& r, const char* label, bool on) {
    Text(dc, r.x, r.y + 5, label, C_TXT, g_font);
    Rect pill{ r.x + r.w - 42, r.y + 3, 40, 22 };
    RoundedRect(dc, pill.x, pill.y, pill.w, pill.h, 11,
                on ? C_ACC : RGB(48, 48, 54), on ? C_ACC : C_EDGE);
    RoundedRect(dc, pill.x + (on ? 21 : 3), pill.y + 3, 16, 16, 8, RGB(240, 240, 244), RGB(240, 240, 244));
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
    Text(dc, MX + 16 + 62, MY + 18, g_attached ? "live" : "waiting",
         g_attached ? RGB(80, 220, 120) : C_DIM, g_font);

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
        DrawSlider(dc, SliderRect(7), "Fade",  g_cfg.fade,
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

// ---------------------------------------------------------------- input ----
static void Click(int x, int y, bool down) {
    if (!down) { g_drag = -1; return; }
    for (int i = 0; i < 2; ++i) {
        Rect r{ MX + 16 + i * 92, MY + 46, 88, 26 };
        if (r.In(x, y)) { g_tab = i; return; }
    }
    std::lock_guard<std::mutex> l(g_cfgMx);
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
    std::lock_guard<std::mutex> l(g_cfgMx);
    float v = (float)(x - (MX + 16)) / (float)(MW - 32);
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    if (g_drag == 6) g_cfg.range = 100.f + v * 500.f;
    else if (g_drag == 7) g_cfg.fade = v;
    else if (g_drag == 1) g_cfg.recoil = v;
}

// ---------------------------------------------------------------- window ---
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
            bool open = !g_menu;
            g_menu = open;
            SetClickThrough(!open);
            SetForegroundWindow(h);
        }
        if (w == 2) { g_run = false; }
        return 0;
    case WM_MOUSEMOVE: Drag(GET_X_LPARAM(l)); return 0;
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
