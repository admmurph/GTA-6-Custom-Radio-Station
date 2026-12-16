// wheel_inject.cpp  --  put a "Custom" station on the radio wheel (PC / Xbox build 1.0.2.1).
//
// Port of GTA6-FM's PS5 game_add_custom() + game_ui_entry() (src/player/game.c), with offsets
// confirmed by the wheel probe on the user's PC build:
//
//                         PS5 (PPSA38500)   PC 1.0.2.1   probe evidence
//   radio object ptr      eboot+0xDCEC6C0   +0x0AB5CDF8  object found, list/counts valid
//   UI table / count      +0x008 / +0x010   same         24 entries, fd094486 + 914c61b6 present
//   station list          +0x040            same         22 wheel stations in order
//   total count           +0x840            same         141
//   wheel count           +0x964            same         22
//   list-changed flag     +0x978            +0x978?      (byte written, see below)
//   current station       +0xF68            +0xF60       current-station pointer
//   station asset ptr     +0x368            +0x360       hashes resolve at +0x360
//   station self-ptrs     0/18/198/270      0/18/190/268
//
// The clone lives in memory this plugin allocates (PS5 had to borrow an unused BSS page).
// Instead of the PS5's field-by-field reset (its offsets before +0x190 are not known on PC yet),
// the template station is copied whole, its self-pointers are rebased, and the cloned asset
// gets the Custom hash with its track lists cleared, so the game has nothing to play on it.

#include "wheel_inject.hpp"
#include "wheel_probe.hpp"
#include "world_mix.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <atomic>
#include <string>

namespace fm {
namespace {

constexpr uintptr_t kRadioPtrRva = 0x0AB5CDF8;
constexpr uint32_t O_TAB = 0x8, O_TAB_CNT = 0x10, O_LIST = 0x40, O_COUNT = 0x840, O_WHEEL = 0x964;
constexpr uint32_t O_CHANGE = 0x978, O_CUR = 0xF60;
constexpr uint32_t ST_SIZE = 0x668;     // PS5 0x670, minus the 8-byte shift seen on PC
constexpr uint32_t ST_ASSET = 0x360;
constexpr uint32_t AS_OFF = 0x700, AS_MAX = 0x400;
constexpr uint32_t ICON_DONOR = 0x914C61B6u;
constexpr uint32_t kTemplateStationHash = 0xFD094486u;   // joaat("radio_mudclub"), Thrillbilly Mud Club Radio

uintptr_t g_obj = 0;
// Wheel stations this plugin adds: slot 0 is Custom, slots 1.. are the extra stations from
// wheel-stations.txt. Each clone is 0x1000 bytes of our own memory: station at +0, asset at +0x700.
struct Slot {
    uint8_t* mem = nullptr;
    bool built = false;
    uint32_t label = 0;
};
Slot g_slot[kMaxWheelStations];
std::atomic<uint32_t> g_hash[kMaxWheelStations] = {kCustomHash};   // read from game threads (hooks)
std::atomic<int> g_nslots{1};
uint8_t* g_clone = nullptr;   // = g_slot[0].mem (Custom)
bool g_built = false;         // Custom's clone is built
// The template station as first copied (all clones are made from this one copy, so stations added
// later don't need an idle wheel station at that moment).
uintptr_t g_tpl = 0;
uint8_t g_tpl_bytes[ST_SIZE] = {};
uint8_t g_tpl_asset[AS_MAX] = {};
uint32_t g_tpl_alen = 0;
int g_icon_slot = -1;
uint8_t* g_tab = nullptr;
bool g_silence = true;
bool g_custom_hidden = false;   // playlist_stations: Custom is built but never put on the wheel

// World mix: the genre Custom carries, so passing cars and world radios can pick it (see
// wheel_set_world_genre). Station +0x380 points at the station's genre object (game metadata type
// 0x15: header "15 xx aa aa aa 00 00 00", name hash joaat("RADIO_GENRE_<name>") at +8). Every
// genre-based pick in the game (a driver's taste, a shop's or bar's genre list) compares this
// pointer, so while it is empty the game never chooses Custom by itself.
constexpr uint32_t ST_GENRE = 0x380;
std::string g_genre_name;         // as written in radio.ini ("" = none)
uint64_t g_genre_want = 0;        // genre object Custom should carry (0 = none)
uint64_t g_tpl_genre = 0;         // the template station's own genre object (a known good one)
bool g_genre_resolved = false;

bool rd(uintptr_t a, void* out, size_t n)
{
    if (a < 0x10000) return false;
    __try { memcpy(out, reinterpret_cast<const void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool wr(uintptr_t a, const void* in, size_t n)
{
    if (a < 0x10000) return false;
    __try { memcpy(reinterpret_cast<void*>(a), in, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t rq(uintptr_t a) { uint64_t v = 0; rd(a, &v, 8); return v; }
uint32_t rd32(uintptr_t a) { uint32_t v = 0; rd(a, &v, 4); return v; }

uint32_t station_hash(uintptr_t s)
{
    const uint64_t a = rq(s + ST_ASSET);
    return a ? rd32(a + 8) : 0;
}

void hexdump(LogFn L, const char* tag, uintptr_t a, size_t n)
{
    for (size_t off = 0; off < n; off += 32) {
        uint8_t b[32] = {};
        rd(a + off, b, 32);
        char line[128];
        int k = snprintf(line, sizeof line, "%s +%03zX:", tag, off);
        for (int i = 0; i < 32; ++i) k += snprintf(line + k, sizeof line - k, i % 8 ? "%02x" : " %02x", b[i]);
        L("%s", line);
    }
}

int slot_of_ptr(uintptr_t p)
{
    const int n = g_nslots.load();
    for (int i = 0; i < n; ++i)
        if (g_slot[i].mem && (uintptr_t)g_slot[i].mem == p) return i;
    return -1;
}

bool on_list(uintptr_t p, const uint64_t* list, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i)
        if ((uintptr_t)list[i] == p) return true;
    return false;
}

bool is_genre_obj(uint64_t p)
{
    uint8_t h[8];
    return rd((uintptr_t)p, h, 8) && h[0] == 0x15 && h[2] == 0xAA && h[3] == 0xAA && h[4] == 0xAA &&
           h[5] == 0 && h[6] == 0 && h[7] == 0;
}

// A genre object the game is using, to search the others from: they all sit together in the game's
// radio data (about 1.5 KB for the 79 genres of 1.0.2.1).
uint64_t known_genre()
{
    if (is_genre_obj(g_tpl_genre)) return g_tpl_genre;
    const uint32_t wheel = g_obj ? rd32(g_obj + O_WHEEL) : 0;
    for (uint32_t i = 0; i < wheel && i < 64; ++i) {
        const uint64_t s = rq(g_obj + O_LIST + 8ull * i);
        if (s && slot_of_ptr((uintptr_t)s) < 0 && is_genre_obj(rq((uintptr_t)s + ST_GENRE)))
            return rq((uintptr_t)s + ST_GENRE);
    }
    return 0;
}

// The genre object with this name hash, searched near a known one.
uint64_t find_genre(uint64_t from, uint32_t hash)
{
    constexpr uint64_t kSpan = 0x4000;
    static uint8_t buf[2 * kSpan + 16];
    const uint64_t lo = (from - kSpan) & ~0xFFFull;
    const size_t n = sizeof buf - 16;
    for (size_t off = 0; off < n; off += 0x1000)   // page by page: an unreadable page stays zero
        if (!rd((uintptr_t)(lo + off), buf + off, 0x1000)) memset(buf + off, 0, 0x1000);
    memset(buf + n, 0, 16);
    for (size_t i = 0; i + 12 <= n; ++i) {
        if (buf[i] != 0x15 || buf[i + 2] != 0xAA || buf[i + 3] != 0xAA || buf[i + 4] != 0xAA ||
            buf[i + 5] || buf[i + 6] || buf[i + 7])
            continue;
        uint32_t h;
        memcpy(&h, buf + i + 8, 4);
        if (h == hash) return lo + i;
    }
    return 0;
}

void resolve_genre(LogFn L)
{
    g_genre_resolved = true;
    g_genre_want = 0;
    std::string name;
    for (char ch : g_genre_name) name += (ch >= 'A' && ch <= 'Z') ? char(ch - 'A' + 'a') : ch;
    if (name.empty() || name == "none" || name == "off" || name == "0") {
        L("world mix: Custom has no genre (world_genre=none)");
        return;
    }
    if (name == "any") {
        L("world mix: Custom has no genre of its own (world_genre=any): world_share decides how often");
        return;
    }
    const uint64_t from = known_genre();
    if (!from) { L("world mix: no station genre found to start from; Custom stays out of the mix"); return; }
    g_genre_want = find_genre(from, world_genre_hash(name.c_str()));
    if (g_genre_want)
        L("world mix: Custom has the genre '%s': cars and world radios that like it may play Custom",
          name.c_str());
    else
        L("world mix: the game has no genre '%s' (see the list in radio.ini); Custom stays out of the mix",
          name.c_str());
}

bool find_object(LogFn L)
{
    uint8_t* base = find_game_base();
    static bool said = false;
    if (!base) { if (!said) L("wheel: game image not found"); said = true; return false; }
    g_obj = (uintptr_t)rq((uintptr_t)base + kRadioPtrRva);
    if (!g_obj) { if (!said) L("wheel: radio object not created yet, waiting"); said = true; return false; }
    return true;
}

// A station's own name/logo record in the wheel's UI table ({station hash, text label, logo, 0}).
// The PS5 mod re-labelled the fd094486 (Thrillbilly) record instead; this appends a new one so
// every existing record stays exactly as the game made it.
void ui_entry(LogFn L, uint32_t wheel, uint32_t hash, uint32_t label)
{
    const uintptr_t tab = (uintptr_t)rq(g_obj + O_TAB);
    uint16_t cnt = 0, cap = 0;
    rd(g_obj + O_TAB_CNT, &cnt, 2);
    rd(g_obj + O_TAB_CNT + 2, &cap, 2);
    if (!tab || !cnt || cnt > 200) { L("wheel: ui table not as expected (%u)", cnt); return; }

    // Logo: copied by value from another record (that record is not changed).
    // station_icon = -1: the logo of the hidden station Custom is copied from (Thrillbilly Mud Club
    // Radio, not on the wheel); custom_logo.cpp gives that texture the user's own logo.
    uint32_t want = ICON_DONOR;
    if (g_icon_slot == -1)
        want = kTemplateStationHash;
    else if (g_icon_slot > 0 && (uint32_t)g_icon_slot < wheel)
        want = station_hash((uintptr_t)rq(g_obj + O_LIST + 8ull * (g_icon_slot - 1)));
    auto find_logo = [&](uint32_t h) -> uint64_t {
        for (uint16_t i = 0; i < cnt; ++i)
            if (rd32(tab + i * 0x18u) == h) return rq(tab + i * 0x18u + 8);
        return 0;
    };
    uint64_t logo = find_logo(want);
    if (!logo && want != ICON_DONOR) {
        L("wheel: no logo for station %08X (station_icon=%d), using the default", want, g_icon_slot);
        logo = find_logo(ICON_DONOR);
    }

    for (uint16_t i = 0; i < cnt; ++i)
        if (rd32(tab + i * 0x18u) == hash) {
            wr(tab + i * 0x18u + 4, &label, 4);
            if (logo) wr(tab + i * 0x18u + 8, &logo, 8);
            L("wheel: ui record %08X already present (%u), refreshed", hash, i);
            return;
        }

    uint8_t rec[0x18] = {};
    memcpy(rec, &hash, 4);
    memcpy(rec + 4, &label, 4);
    memcpy(rec + 8, &logo, 8);
    L("wheel: ui table %llx count %u capacity %u", (unsigned long long)tab, cnt, cap);
    if (cap > cnt && cap < 1024) {
        // Room in the game's own array (or in our copy): append in place.
        const uint16_t c1 = cnt + 1;
        if (wr(tab + cnt * 0x18u, rec, sizeof rec) && wr(g_obj + O_TAB_CNT, &c1, 2))
            L("wheel: ui record %08X appended (%u, label %08X)", hash, cnt, label);
        return;
    }
    // Full: move the table to our own (larger) copy. The game's array is left allocated.
    if (!g_tab) g_tab = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x4000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_tab || (cnt + 1u) * 0x18u > 0x4000) { L("wheel: ui table copy failed"); return; }
    if ((uintptr_t)g_tab != tab && !rd(tab, g_tab, cnt * 0x18u)) { L("wheel: ui table unreadable"); return; }
    memcpy(g_tab + cnt * 0x18u, rec, sizeof rec);
    const uint64_t nt = (uint64_t)(uintptr_t)g_tab;
    const uint16_t c1 = cnt + 1;
    bool ok = wr(g_obj + O_TAB, &nt, 8) && wr(g_obj + O_TAB_CNT, &c1, 2);
    if (ok && cap >= cnt && cap < 1024) { const uint16_t nc = c1; ok = wr(g_obj + O_TAB_CNT + 2, &nc, 2); }
    L("wheel: ui table moved to %p with a record %08X (label %08X) %s", g_tab, hash, label, ok ? "ok" : "FAILED");
}

// Keeps a copy of the template station (and its asset) for building clones from.
bool snapshot_template(LogFn L, uintptr_t tpl)
{
    if (!rd(tpl, g_tpl_bytes, ST_SIZE)) { L("wheel: template unreadable"); return false; }
    const uintptr_t asset = (uintptr_t)rq(tpl + ST_ASSET);
    if (!asset || !rd(asset, g_tpl_asset, AS_MAX)) { L("wheel: template asset unreadable"); return false; }
    g_tpl_alen = AS_MAX;
    for (uint32_t k = 12; k + 5 <= AS_MAX; ++k)
        if (g_tpl_asset[k] == 0x10 && g_tpl_asset[k + 2] == 0xa0 && g_tpl_asset[k + 3] == 0xaa && g_tpl_asset[k + 4] == 0xaa) {
            g_tpl_alen = k;
            break;
        }
    hexdump(L, "wheel: tpl-asset", asset, g_tpl_alen < 0x80 ? g_tpl_alen : 0x80);
    memcpy(&g_tpl_genre, g_tpl_bytes + ST_GENRE, 8);   // the template's genre, before any clone clears it
    g_tpl = tpl;
    return true;
}

bool build_clone(LogFn L, int slot)
{
    Slot& sl = g_slot[slot];
    const uint32_t hash = g_hash[slot].load();
    if (!sl.mem) {
        sl.mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!sl.mem) { L("wheel: VirtualAlloc failed"); return false; }
    }
    uint8_t* m = sl.mem;
    memset(m, 0, 0x1000);
    memcpy(m, g_tpl_bytes, ST_SIZE);
    const uintptr_t tpl = g_tpl;

    // Rebase pointers that point inside the template onto the clone.
    const uintptr_t c = (uintptr_t)m;
    int rebased = 0;
    for (uint32_t k = 0; k + 8 <= ST_SIZE; k += 8) {
        uint64_t v;
        memcpy(&v, m + k, 8);
        if (v >= tpl && v < tpl + ST_SIZE) { v = c + (v - tpl); memcpy(m + k, &v, 8); ++rebased; }
    }

    // PS5 game_add_custom() resets the clone to an empty, idle station. Offsets mapped to PC using the
    // template dumps (PS5 +0x14/+0x20/+0x120 unchanged on PC; PS5 +0x338.. and +0x370.. are 8 lower).
    auto put32 = [&](uint32_t o, uint32_t v) { memcpy(m + o, &v, 4); };
    auto put64 = [&](uint32_t o, uint64_t v) { memcpy(m + o, &v, 8); };
    put32(0x14, 0);                                   // inline list count
    memset(m + 0x20, 0, 0x100);                       // inline list storage (+0x18 still points here)
    put32(0x120, 10); put64(0x124, 0); put32(0x12C, 0);
    put64(0x330, 0xFFFFFFFFull); put32(0x338, 0); put64(0x340, 0x7F); put64(0x348, 0x7F);
    memset(m + 0x350, 0, 0x10);
    memset(m + 0x368, 0, 0x38);                       // playback state after the asset pointer
                                                      // (the genre at +0x380 too: set again below)
    put64(0x3A0, 0xBFF0000000000000ull);              // -1.0
    memset(m + 0x3E7, 0, 0x60A - 0x3E7);
    put32(0x61C, 0xFFFFFFFFu);                        // no physical slot
    if (g_silence) {
        // Runtime track lists copied from the template (pointer + count pairs): empty them so the
        // game has no song to stream on the station.
        put64(0x3C0, 0);
        put64(0x3D8, 0);
    }

    // Asset (RadioStationSettings): copy, give it the station's hash, drop its track lists (PS5 logic).
    uint8_t as[AS_MAX];
    memcpy(as, g_tpl_asset, AS_MAX);
    const uint32_t alen = g_tpl_alen;
    memcpy(as + 8, &hash, 4);
    if (alen > 0x48) { memset(as + 0x3c, 0, 4); memset(as + 0x40, 0, alen - 0x40); }
    memset(as + 0x38, 0, 4);
    memcpy(m + AS_OFF, as, alen);
    const uint64_t ca = c + AS_OFF;
    memcpy(m + ST_ASSET, &ca, 8);

    L("wheel: station %08X cloned to %p from template %llx (%d self-pointers rebased, asset %u bytes)", hash, m,
      (unsigned long long)tpl, rebased, alen);
    sl.built = true;
    if (slot == 0) {
        g_clone = m;
        g_built = true;
        resolve_genre(L);
        memcpy(m + ST_GENRE, &g_genre_want, 8);
    }
    // Extra stations carry no genre: the game never picks them for cars or places by itself.
    return true;
}

} // namespace

void wheel_set_world_genre(const char* name)
{
    g_genre_name = name ? name : "";
    g_genre_want = 0;
    g_genre_resolved = false;
}

void wheel_keep_genre(LogFn L)
{
    if (!g_built) return;
    if (!g_genre_resolved) resolve_genre(L);
    const int n = g_nslots.load();
    for (int i = 0; i < n; ++i) {
        if (!g_slot[i].built) continue;
        const uint64_t want = i == 0 ? g_genre_want : 0;
        uint64_t cur = 0;
        if (!rd((uintptr_t)g_slot[i].mem + ST_GENRE, &cur, 8) || cur == want) continue;
        wr((uintptr_t)g_slot[i].mem + ST_GENRE, &want, 8);
        static int s_said = 0;
        if (s_said++ < 3) L("world mix: the game changed station %08X's genre (%llx); set back", g_hash[i].load(),
                            (unsigned long long)cur);
    }
}

bool wheel_set_station_logo(uint32_t hash, uint64_t texture)
{
    if (!g_obj) return false;
    const uintptr_t tab = (uintptr_t)rq(g_obj + O_TAB);
    uint16_t cnt = 0;
    rd(g_obj + O_TAB_CNT, &cnt, 2);
    if (!tab || !cnt || cnt > 200) return false;
    for (uint16_t i = 0; i < cnt; ++i)
        if (rd32(tab + i * 0x18u) == hash) return wr(tab + i * 0x18u + 8, &texture, 8);
    return false;
}

uint64_t wheel_station_logo(uint32_t hash)
{
    if (!g_obj) return 0;
    const uintptr_t tab = (uintptr_t)rq(g_obj + O_TAB);
    uint16_t cnt = 0;
    rd(g_obj + O_TAB_CNT, &cnt, 2);
    if (!tab || !cnt || cnt > 200) return 0;
    for (uint16_t i = 0; i < cnt; ++i)
        if (rd32(tab + i * 0x18u) == hash) return rq(tab + i * 0x18u + 8);
    return 0;
}

std::vector<uint64_t> wheel_ui_logos()
{
    std::vector<uint64_t> out;
    if (!g_obj) return out;
    const uintptr_t tab = (uintptr_t)rq(g_obj + O_TAB);
    uint16_t cnt = 0;
    rd(g_obj + O_TAB_CNT, &cnt, 2);
    if (!tab || !cnt || cnt > 200) return out;
    for (uint16_t i = 0; i < cnt; ++i) out.push_back(rq(tab + i * 0x18u + 8));
    return out;
}

void wheel_set_icon_slot(int slot) { g_icon_slot = slot; }
void wheel_set_silence(bool on) { g_silence = on; }
void wheel_set_custom_hidden(bool hidden) { g_custom_hidden = hidden; }
void wheel_set_label(uint32_t label) { g_slot[0].label = label; }

int wheel_add_station(uint32_t hash, uint32_t label)
{
    if (const int s = wheel_slot_of(hash); s >= 0) { g_slot[s].label = label; return s; }
    const int n = g_nslots.load();
    if (n >= kMaxWheelStations) return -1;
    g_slot[n].label = label;
    g_hash[n].store(hash);
    g_nslots.store(n + 1);   // published after its hash
    return n;
}

int wheel_station_count() { return g_nslots.load(); }

uint32_t wheel_station_hash(int slot)
{
    return slot >= 0 && slot < g_nslots.load() ? g_hash[slot].load() : 0;
}

int wheel_slot_of(uint32_t hash)
{
    if (!hash) return -1;
    if (hash == kCustomHash) return 0;
    const int n = g_nslots.load();
    for (int i = 1; i < n; ++i)
        if (g_hash[i].load(std::memory_order_relaxed) == hash) return i;
    return -1;
}

void* wheel_station_settings(int slot)
{
    return slot >= 0 && slot < g_nslots.load() && g_slot[slot].built ? g_slot[slot].mem + AS_OFF : nullptr;
}

void* wheel_custom_settings() { return wheel_station_settings(0); }

uintptr_t wheel_clone() { return g_built ? (uintptr_t)g_clone : 0; }

bool wheel_custom_on_wheel()
{
    if (!g_obj || !g_built) return false;
    const uint32_t wheel = rd32(g_obj + O_WHEEL);
    if (wheel == 0 || wheel > 64) return false;
    for (uint32_t i = 0; i < wheel; ++i)
        if ((uintptr_t)rq(g_obj + O_LIST + 8ull * i) == (uintptr_t)g_clone) return true;
    return false;
}

bool wheel_all_on_wheel()
{
    if (!g_obj) return false;
    const uint32_t wheel = rd32(g_obj + O_WHEEL);
    if (wheel == 0 || wheel > 64) return false;
    uint64_t list[64] = {};
    if (!rd(g_obj + O_LIST, list, 8ull * wheel)) return false;
    const int n = g_nslots.load();
    for (int s = g_custom_hidden ? 1 : 0; s < n; ++s)
        if (!g_slot[s].built || !on_list((uintptr_t)g_slot[s].mem, list, wheel)) return false;
    return true;
}

bool wheel_custom_is_current()
{
    return g_obj && g_built && (uintptr_t)rq(g_obj + O_CUR) == (uintptr_t)g_clone;
}

int wheel_current_slot()
{
    if (!g_obj) return -1;
    return slot_of_ptr((uintptr_t)rq(g_obj + O_CUR));
}

bool wheel_inject(LogFn L)
{
    if (!find_object(L)) return false;
    if (wheel_all_on_wheel()) return true;

    uint32_t count = rd32(g_obj + O_COUNT), wheel = rd32(g_obj + O_WHEEL);
    if (count < 100 || count > 250 || wheel < 10 || wheel > 40) {
        L("wheel: obj %llx count %u wheel %u", (unsigned long long)g_obj, count, wheel);
        L("wheel: unexpected count/wheel, not touching anything");
        return false;
    }
    uint64_t list[256] = {};
    if (!rd(g_obj + O_LIST, list, 8ull * (count + 1))) { L("wheel: list unreadable"); return false; }

    // The template: an idle wheel station, copied once (later stations are built from that copy).
    if (!g_tpl) {
        const uintptr_t cur = (uintptr_t)rq(g_obj + O_CUR);
        uintptr_t tpl = 0;
        for (uint32_t i = 1; i < wheel && !tpl; ++i) {
            const uintptr_t s = (uintptr_t)list[i];
            if (!s || s == cur || slot_of_ptr(s) >= 0) continue;
            if (rq(s) == s && rq(s + 0x18) == s + 0x20 && rq(s + 0x190) == s + 0x198 && rq(s + 0x268) == s + 0x270)
                tpl = s;
        }
        if (!tpl) { L("wheel: no idle wheel station matched the template layout"); return false; }
        hexdump(L, "wheel: tpl", tpl, ST_SIZE);
        if (!snapshot_template(L, tpl)) return false;
    }

    // Our stations not on the wheel yet, in slot order (Custom first). A built station already in the
    // list beyond the wheel (e.g. the game rebuilt the wheel) is left alone, as before.
    const int n = g_nslots.load();
    int add[kMaxWheelStations];
    int nadd = 0;
    for (int s = 0; s < n; ++s) {
        if (!g_slot[s].built && !build_clone(L, s)) return false;
        if (s == 0 && g_custom_hidden) continue;   // playlist_stations: built (hooks use it), never on the wheel
        const uintptr_t p = (uintptr_t)g_slot[s].mem;
        if (on_list(p, list, wheel)) continue;
        if (on_list(p, list, count)) {
            static bool s_said[kMaxWheelStations] = {};
            if (!s_said[s])
                L("wheel: station %08X is in the station list but off the wheel (%u); not re-adding", g_hash[s].load(), wheel);
            s_said[s] = true;
            if (s == 0) return false;
            continue;
        }
        add[nadd++] = s;
    }
    if (!nadd) return g_custom_hidden || wheel_custom_on_wheel();
    L("wheel: obj %llx count %u wheel %u", (unsigned long long)g_obj, count, wheel);
    if (count + nadd >= 255) { L("wheel: station list full (%u)", count); return false; }

    // Insert at list[wheel] and shift the off-wheel stations up (their order is kept).
    const uint32_t c1 = count + nadd, w1 = wheel + nadd;
    bool ok = wr(g_obj + O_LIST + 8ull * (wheel + nadd), &list[wheel], 8ull * (count - wheel));
    ok = ok && wr(g_obj + O_COUNT, &c1, 4);
    for (int k = 0; ok && k < nadd; ++k) {
        const uint64_t clone = (uint64_t)(uintptr_t)g_slot[add[k]].mem;
        ok = wr(g_obj + O_LIST + 8ull * (wheel + k), &clone, 8);
    }
    ok = ok && wr(g_obj + O_WHEEL, &w1, 4);
    const uint8_t one = 1;
    ok = ok && wr(g_obj + O_CHANGE, &one, 1);
    if (!ok) { L("wheel: list write failed"); return false; }
    for (int k = 0; k < nadd; ++k)
        L("wheel: station %08X added to the wheel at slot %u (wheel now %u, total %u)", g_hash[add[k]].load(),
          wheel + k, w1, c1);
    hexdump(L, "wheel: obj", g_obj + 0x960, 0x40);
    for (int k = 0; k < nadd; ++k) {
        const Slot& sl = g_slot[add[k]];
        ui_entry(L, w1, g_hash[add[k]].load(), sl.label ? sl.label : kTemplateStationHash);
    }
    return true;
}

} // namespace fm
