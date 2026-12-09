#pragma once
#include <windows.h>
#include <urlmon.h>
#include <string>
#include <fstream>
#include <iterator>
#include <cctype>

// ============================================================================
//  offsets.h - every number the cheat needs, in one table.
//
//  Baked defaults are build 27148287 (4 Dec 2026). At startup the table is
//  replaced by the live one, so a game patch does not kill the tool. If the
//  fetch fails the baked values stay and the cheat still runs.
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

inline Offsets g_off = {
    136730128, 0x90, 0x50, 0x18, 0x20, 0x10, 24,
    0x38, 0x40, 0x20, 0x20,
    0x60, 0x10, 0xE8, 0x1B8, 0x18,
    0x248, 0x18, 0x10, 0x20, 0x10, 0x14,
    0x60, 0xD0,
    136249544, 0x8, 0x10, 0x10, 0x50, 0x170,
    0xB8
};

inline const char* OFFSET_URL =
    "https://raw.githubusercontent.com/iGhaster/Offsets/main/offsets.json";

// pull one "key": { "value": N } out of the json
inline bool GetJsonNum(const std::string& s, const char* key, uint64_t& out) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = s.find(k);
    if (p == std::string::npos) return false;
    size_t v = s.find("\"value\"", p);
    if (v == std::string::npos || v - p > 64) return false;
    size_t c = s.find(':', v);
    if (c == std::string::npos) return false;

    size_t i = c + 1;
    while (i < s.size() && (s[i] == ' ' || s[i] == '"' || s[i] == '\t')) ++i;

    bool hex = (i + 1 < s.size() && s[i] == '0' &&
                (s[i + 1] == 'x' || s[i + 1] == 'X'));
    if (hex) i += 2;

    uint64_t val = 0;
    bool any = false;
    for (; i < s.size(); ++i) {
        char ch = s[i];
        if (!hex && ch >= '0' && ch <= '9') {
            val = val * 10 + uint64_t(ch - '0');
            any = true;
        } else if (hex && isxdigit((unsigned char)ch)) {
            val = val * 16 + uint64_t(isdigit((unsigned char)ch)
                                      ? ch - '0'
                                      : (tolower(ch) - 'a' + 10));
            any = true;
        } else {
            break;
        }
    }
    if (!any) return false;
    out = val;
    return true;
}

// download + apply. returns true only if the table looked sane.
inline bool LoadOffsetsFromNet() {
    char tmp[MAX_PATH]{};
    if (!GetTempPathA(MAX_PATH, tmp)) return false;
    std::string path = std::string(tmp) + "robrun_offsets.json";

    DeleteFileA(path.c_str());
    if (URLDownloadToFileA(nullptr, OFFSET_URL, path.c_str(), 0, nullptr) != S_OK)
        return false;

    std::ifstream f(path, std::ios::binary);
    if (!f) { DeleteFileA(path.c_str()); return false; }
    std::string s((std::istreambuf_iterator<char>(f)),
                   std::istreambuf_iterator<char>());
    f.close();
    DeleteFileA(path.c_str());
    if (s.size() < 500) return false;

    Offsets o = g_off;
    struct { const char* k; uint64_t* d; } map[] = {
        {"battle_model_ti", &o.battle_model_ti},
        {"battle_entities", &o.battle_entities},
        {"ents_models",     &o.ents_models},
        {"dict_entries",    &o.dict_entries},
        {"arr_data",        &o.arr_data},
        {"entry_value",     &o.entry_value},
        {"entry_size",      &o.entry_size},
        {"char_id",         &o.char_id},
        {"char_data",       &o.char_data},
        {"data_common",     &o.data_common},
        {"common_role",     &o.common_role},
        {"replicated",      &o.replicated},
        {"repl_pos",        &o.repl_pos},
        {"head_pos",        &o.head_pos},
        {"bc_armor",        &o.bc_armor},
        {"ko_phase",        &o.ko_phase},
        {"slots",           &o.slots},
        {"slot_ents",       &o.slot_ents},
        {"slot_data",       &o.slot_data},
        {"slot_nick",       &o.slot_nick},
        {"str_len",         &o.str_len},
        {"str_chars",       &o.str_chars},
        {"world_entities",  &o.world_entities},
        {"player",          &o.player},
        {"cmcore_ti",       &o.cmcore_ti},
        {"cmcore_inst",     &o.cmcore_inst},
        {"cmcore_brains",   &o.cmcore_brains},
        {"list_items",      &o.list_items},
        {"brain_cam",       &o.brain_cam},
        {"cam_fov",         &o.cam_fov},
        {"il2_statics",     &o.il2_statics},
    };
    for (auto& e : map) GetJsonNum(s, e.k, *e.d);

    // a garbage table would point the walker at nonsense
    if (o.battle_model_ti < 0x1000000 || o.battle_model_ti > 0x20000000) return false;
    if (o.entry_size < 16 || o.entry_size > 64) return false;
    if (o.il2_statics < 0x40 || o.il2_statics > 0x200) return false;

    g_off = o;
    return true;
}
