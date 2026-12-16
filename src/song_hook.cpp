// song_hook.cpp  --  the radio wheel's song title / artist lines for Custom.
//
// Found in game_scarlett_master.exe (1.0.2.1):
//   0x4C0BBD0  AUDIO::_FIND_ENTITY_RADIO_SONG_TEXT impl   (one caller: its native handler 0x4BF3A10)
//   0x4C0BD00  AUDIO::_FIND_ENTITY_RADIO_ARTIST_TEXT impl (one caller: its native handler 0x4BF39B0)
//              u32 impl(const u64 entity_handle[2]): entity -> radio station -> playing track
//              (0x5103000) -> text id (0x2462C30, from the track's {offsetMs, textId} table at +0xBC/+0xC0),
//              returns joaat(sprintf("%dS" / "%dA", id)), or 0 when there is no track or the id is 0 or 1.
// The wheel script calls these for the vehicle and shows the returned labels as its two small lines.
// 0x2462C30 has no other callers, so the two natives are the only way the wheel gets song text.
//
// Custom has no game track, so the game answers 0. These hooks call the game first and change ONLY
// that case: when the answer is 0 and the entity is the vehicle playing Custom, they return Custom's
// own song / artist label, which text_hook answers with the playing file's title and artist.

#include "song_hook.hpp"
#include "text_hook.hpp"
#include "wheel_inject.hpp"
#include "wheel_probe.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace fm {
static thread_local unsigned lookup_depth=0;
SongLookupScope::SongLookupScope(){++lookup_depth;}
SongLookupScope::~SongLookupScope(){--lookup_depth;}
namespace {

constexpr uintptr_t kSongTextRva = 0x4C0BBD0;
constexpr uintptr_t kArtistTextRva = 0x4C0BD00;
// push rsi; sub rsp,50h; mov rax,[rcx]; mov rcx,[rcx+8]; mov [rsp+28h],rax  (17 bytes, no RIP-relative)
constexpr uint8_t kPrologue[17] = {0x56, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x01, 0x48,
                                   0x8B, 0x49, 0x08, 0x48, 0x89, 0x44, 0x24, 0x28};

using TextImpl = uint32_t(__fastcall*)(const uint64_t* entity);
TextImpl g_orig[2] = {nullptr, nullptr};   // 0 = song, 1 = artist
uint8_t* g_mem = nullptr;                  // trampolines at +0x00 and +0x40
bool g_installed = false;

std::atomic<uint64_t> g_veh_lo{0}, g_veh_hi{0};   // vehicle playing Custom (0 = none)

// Diagnostics: the last entity the wheel asked about while the game had no text for it.
std::atomic<uint64_t> g_asked_lo{0}, g_asked_hi{0};
std::atomic<uint32_t> g_answered{0};
std::atomic<unsigned long long> g_last_answer_ms{0};
std::atomic<unsigned long long> g_last_call_ms{0};     // any station: the open wheel asks every frame   // the wheel polls these every frame while it is open
uint64_t g_reported_lo = 0, g_reported_hi = 0;
uint32_t g_reported_answered = 0;

constexpr int kMaxRadios = 8;
std::atomic<uint64_t> g_radio_lo[kMaxRadios], g_radio_hi[kMaxRadios];
std::atomic<int> g_radio_n{0};

std::atomic<uint64_t> g_player_lo{0}, g_player_hi{0};   // the vehicle the player sits in

// The game's own lookup "entity -> its radio station" (what AUDIO::_GET_ENTITY_RADIO_STATION's handler
// calls, game+0x4C08790: void impl(u32* station, const u64 entity[2])). The song-line handler that calls
// us holds the audio lock already, so the inner function is called directly. Exact in every frame.
constexpr uintptr_t kStationOfRva = 0x4C08790;
constexpr uint8_t kStationOfPrologue[8] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x89};
using StationOfFn = uintptr_t(__fastcall*)(uint32_t* station, const uint64_t* entity);
StationOfFn g_station_of = nullptr;

uint32_t station_of(const uint64_t* entity)
{
    uint32_t h = 0;
    __try { g_station_of(&h, entity); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return h;
}

// Plays Custom: its radio's station is Custom, and either the game has a song line for it (radio on and
// playing) or it is the vehicle the plugin knows plays Custom (no game song underneath: silent copy).
bool plays_custom(const uint64_t* entity, uint32_t game_line)
{
    const uint64_t lo = entity[0], hi = entity[1];
    const bool known = lo == g_veh_lo.load(std::memory_order_relaxed) && hi == g_veh_hi.load(std::memory_order_relaxed);
    (void)game_line;
    if (g_station_of) return is_mod_station(station_of(entity));
    if (known) return true;
    const int n = g_radio_n.load(std::memory_order_acquire);
    for (int i = 0; i < n && i < kMaxRadios; ++i)
        if (lo == g_radio_lo[i].load(std::memory_order_relaxed) && hi == g_radio_hi[i].load(std::memory_order_relaxed)) return true;
    return false;
}

std::atomic<unsigned long long> g_last_radio_answer_ms{0};   // a speaker's menu asked for Custom's line
LogFn g_log = nullptr;

uint32_t answer(int which, const uint64_t* entity)
{
    const uint32_t r = g_orig[which](entity);
    if (lookup_depth || !entity) return r;
    g_last_call_ms.store(GetTickCount64(), std::memory_order_relaxed);
    const uint64_t lo = entity[0], hi = entity[1];
    if (!r) {
        g_asked_lo.store(lo, std::memory_order_relaxed);
        g_asked_hi.store(hi, std::memory_order_relaxed);
    }
    // Custom may have a game song underneath (game sound keeps the copied station's songs): its name is
    // never shown; whatever plays Custom (car, speaker) gets Custom's own lines.
    const bool player = lo == g_player_lo.load(std::memory_order_relaxed) && hi == g_player_hi.load(std::memory_order_relaxed);
    if (!(lo | hi) || !plays_custom(entity, r)) {
        return r;
    }
    const bool known_car = lo == g_veh_lo.load(std::memory_order_relaxed) && hi == g_veh_hi.load(std::memory_order_relaxed);
    if (!player && !known_car) g_last_radio_answer_ms.store(GetTickCount64(), std::memory_order_relaxed);
    if (!text_hook_ready()) return r;
    // The asked radio's station's own lines when it has them: right the moment the radio lands on a
    // station, before the plugin has switched its player.
    uint32_t label = 0;
    if (!g_station_of || !text_hook_station_song(station_of(entity), which == 1, label))
        label = text_hook_song_label(which == 1);
    if (label) {
        g_answered.fetch_add(1, std::memory_order_relaxed);
        g_last_answer_ms.store(GetTickCount64(), std::memory_order_relaxed);
    }
    return label;
}

uint32_t __fastcall song_detour(const uint64_t* entity) { return answer(0, entity); }
uint32_t __fastcall artist_detour(const uint64_t* entity) { return answer(1, entity); }

bool rd(uintptr_t a, void* out, size_t n)
{
    __try { memcpy(out, reinterpret_cast<const void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Writes the trampoline (the 17 original bytes, then jmp [rip] back) and patches target with
// jmp [rip] -> detour over its first 14 bytes (whole instructions; the rest is never reached).
bool hook(uint8_t* target, uint8_t* tramp, void* detour)
{
    const uint8_t jmp_abs[6] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(tramp, kPrologue, sizeof kPrologue);
    memcpy(tramp + 17, jmp_abs, 6);
    const uint64_t back = (uint64_t)(uintptr_t)(target + 17);
    memcpy(tramp + 23, &back, 8);

    uint8_t patch[17];
    memcpy(patch, jmp_abs, 6);
    const uint64_t to = (uint64_t)(uintptr_t)detour;
    memcpy(patch + 6, &to, 8);
    memset(patch + 14, 0xCC, 3);   // int3 padding up to the next whole instruction
    DWORD old = 0;
    if (!VirtualProtect(target, 17, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(target, patch, 17);
    FlushInstructionCache(GetCurrentProcess(), target, 17);
    DWORD tmp;
    VirtualProtect(target, 17, old, &tmp);
    return true;
}

} // namespace

bool song_hook_install(LogFn L)
{
    g_log = L;
    if (g_installed) return true;
    uint8_t* base = find_game_base();
    if (!base) return false;
    uint8_t* song = base + kSongTextRva;
    uint8_t* artist = base + kArtistTextRva;
    uint8_t a[17] = {}, b[17] = {};
    if (!rd((uintptr_t)song, a, 17) || !rd((uintptr_t)artist, b, 17) || memcmp(a, kPrologue, 17) != 0 ||
        memcmp(b, kPrologue, 17) != 0) {
        L("song: radio song text functions not where expected; the wheel's song lines stay empty on Custom");
        return false;
    }
    g_mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_mem) { L("song: alloc failed"); return false; }
    g_orig[0] = reinterpret_cast<TextImpl>(g_mem);
    g_orig[1] = reinterpret_cast<TextImpl>(g_mem + 0x40);
    if (!hook(song, g_mem, reinterpret_cast<void*>(&song_detour))) { L("song: VirtualProtect failed"); return false; }
    if (!hook(artist, g_mem + 0x40, reinterpret_cast<void*>(&artist_detour))) {
        // Undo the first hook so both stay consistent.
        DWORD old = 0, tmp;
        if (VirtualProtect(song, 17, PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(song, kPrologue, 17);
            FlushInstructionCache(GetCurrentProcess(), song, 17);
            VirtualProtect(song, 17, old, &tmp);
        }
        L("song: VirtualProtect failed");
        return false;
    }
    g_installed = true;
    {
        uint8_t* base = find_game_base();
        uint8_t cur[8] = {};
        if (base && rd((uintptr_t)(base + kStationOfRva), cur, 8) && memcmp(cur, kStationOfPrologue, 8) == 0) {
            g_station_of = reinterpret_cast<StationOfFn>(base + kStationOfRva);
            L("song: entity station lookup found; song lines follow each radio's station exactly");
        } else {
            L("song: entity station lookup not where expected; using the plugin's own state");
        }
    }
    L("song: hooked the radio song / artist text natives at game+%X / game+%X (answer only for Custom)",
      (unsigned)kSongTextRva, (unsigned)kArtistTextRva);
    return true;
}

unsigned long long song_hook_last_radio_answer_ms() { return g_last_radio_answer_ms.load(); }

void song_hook_set_radios(const std::vector<std::pair<uint64_t, uint64_t>>& radios)
{
    const int n = (int)(std::min)(radios.size(), (size_t)kMaxRadios);
    g_radio_n.store(0, std::memory_order_release);
    for (int i = 0; i < n; ++i) {
        g_radio_lo[i].store(radios[i].first, std::memory_order_relaxed);
        g_radio_hi[i].store(radios[i].second, std::memory_order_relaxed);
    }
    g_radio_n.store(n, std::memory_order_release);
}

void song_hook_set_player_vehicle(uint64_t lo, uint64_t hi)
{
    g_player_hi.store(hi, std::memory_order_relaxed);
    g_player_lo.store(lo, std::memory_order_relaxed);
}

void song_hook_set_vehicle(uint64_t lo, uint64_t hi)
{
    g_veh_hi.store(hi, std::memory_order_relaxed);
    g_veh_lo.store(lo, std::memory_order_relaxed);
}

void song_hook_report(LogFn L)
{
    if (!g_installed) return;
    const uint64_t lo = g_asked_lo.load(), hi = g_asked_hi.load();
    static int reports = 0;
    if ((lo | hi) && (lo != g_reported_lo || hi != g_reported_hi) && reports < 6) {
        ++reports;
        g_reported_lo = lo;
        g_reported_hi = hi;
        L("song: the game had no song text for vehicle %016llx:%016llx (Custom's vehicle %016llx:%016llx)",
          (unsigned long long)lo, (unsigned long long)hi, (unsigned long long)g_veh_lo.load(),
          (unsigned long long)g_veh_hi.load());
    }
    const uint32_t n = g_answered.load();
    if (n && !g_reported_answered) L("song: the radio wheel now gets Custom's song / artist lines");
    g_reported_answered = n;
}

unsigned long long song_hook_last_answer_ms() { return g_last_answer_ms.load(); }
unsigned long long song_hook_last_call_ms() { return g_last_call_ms.load(); }

} // namespace fm
