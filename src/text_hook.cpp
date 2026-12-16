// text_hook.cpp  --  give the Custom station its own wheel name (no other text is touched).
//
// Found in game_scarlett_master.exe (1.0.2.1):
//   0x375D280  GetText(ctx, labelHash, flag)            -> text source, then source->vfunc[1]
//   0x37580D0  FindTextSource(ctx, labelHash, ...)      (locked by 0xAB444B8)
//   0x3758400  walk loaded text dictionaries             -> calls 0x4FFE10 per dictionary
//   0x4FFE10   DictLookup(u32 dictionary, u32 labelHash) -> text object*, or null
//              (swiss table: 16-byte groups, entries {u32 hash, ..., object* at +8}); one caller.
//
// The PS5 mod hooked text lookup for the borrowed label and rewrote the string. Here 0x4FFE10 is
// hooked instead: a NEW label (kCustomLabel) returns a private copy of a real text object whose
// string pointer points at the user's name. Every other label goes straight to the original
// function, so no station's text is modified.

#include "text_hook.hpp"
#include <vise_game.hpp>
#include "wheel_probe.hpp"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

namespace fm {
namespace {

constexpr uintptr_t kDictLookupRva = 0x4FFE10;
constexpr uint8_t kPrologue[14] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xC8, 0xF7, 0xD0, 0xA9, 0xFF, 0xFF, 0x3F, 0x00};

using DictLookupFn = void*(__fastcall*)(uint32_t dict, uint32_t hash);
DictLookupFn g_orig = nullptr;
std::atomic<void*> g_template{nullptr};   // a real text object (for the template label)
std::atomic<void*> g_fake{nullptr};       // our object for kCustomLabel
uint32_t g_template_label = 0;
// g_mem layout: +0x000 Custom's name object, +0x020 song title object, +0x030 artist object,
// +0x400 / +0x800 name buffers, +0x1000 trampoline, +0x2000 / +0x2400 title buffers,
// +0x2800 / +0x2C00 artist buffers. Each text object is {vtable, text pointer}; the pointer is
// switched between its two buffers so a reader on another thread never sees half-written text.
uint8_t* g_mem = nullptr;
bool g_installed = false;
int g_kind = 0;                           // 1 = UTF-8, 2 = UTF-16 (as the template uses)
int g_active = 0;                         // which name buffer the fake object points at

constexpr size_t kMemSize = 0x4000;
constexpr size_t kNameBuf[2] = {0x400, 0x800};   // two 0x400-byte buffers (trampoline is at +0x1000)

// The wheel's song lines: labels joaat("<id>S") / joaat("<id>A") for a made-up text id that changes
// with every song (so the wheel never keeps stale text). 0 = no label.
constexpr uint32_t kSongTextIdBase = 9900000;
struct SongText {
    size_t obj;
    size_t buf[2];
    int active;
    std::atomic<uint32_t> label;
};
SongText g_song[2] = {{0x20, {0x2000, 0x2400}, 0, {0}}, {0x30, {0x2800, 0x2C00}, 0, {0}}};   // title, artist
std::atomic<bool> g_song_ready{false};
uint32_t g_song_n = 0;

// Each of our stations' own song lines (the song it plays, or will resume when the radio moves to it),
// so the wheel names the right song the moment the radio lands on the station. Same scheme as g_song;
// per station 0x2000 bytes: title object +0, artist object +0x10, buffers (0x400 bytes each, as
// write_text clears them) +0x400/+0x800 (title) and +0xC00/+0x1000 (artist).
// (Was 0x1000 bytes with the last buffer at +0xE00: clearing it zeroed the next station's objects,
// and the game crashed calling through a null vtable when it read that station's song line.)
constexpr int kStationSongs = 12;
constexpr size_t kStationSongStride = 0x2000;
constexpr size_t kStationSongBuf(int k, int which) { return 0x400 + size_t(k) * 0x800 + size_t(which) * 0x400; }
static_assert(kStationSongBuf(1, 1) + 0x400 <= kStationSongStride);
constexpr uint32_t kStationTextIdBase = 8800000;
uint8_t* g_smem = nullptr;
std::atomic<uint32_t> g_sstation[kStationSongs] = {};
std::atomic<uint32_t> g_slabel[kStationSongs][2] = {};
int g_sactive[kStationSongs][2] = {};
std::atomic<int> g_sn{0};
uint32_t g_ssong_n = 0;

// Writes text into a 0x400-byte buffer in the template's encoding. Returns false if it can't be encoded.
bool write_text(uint8_t* str, const std::string& text)
{
    memset(str, 0, 0x400);
    if (g_kind == 1) {
        size_t n = text.size() < 0x3FF ? text.size() : 0x3FF;
        while (n > 0 && n < text.size() && ((unsigned char)text[n] & 0xC0) == 0x80) --n;   // whole characters only
        memcpy(str, text.data(), n);
        return true;
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, reinterpret_cast<wchar_t*>(str), 0x1FF);
    if (n <= 0) {
        // Too long for the buffer: take the longest prefix that fits.
        std::wstring w(text.size() + 1, L'\0');
        const int m = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, w.data(), (int)w.size());
        if (m <= 0) return false;
        wchar_t* ws = reinterpret_cast<wchar_t*>(str);
        wcsncpy(ws, w.c_str(), 0x1FE);
        ws[0x1FE] = 0;   // the failed call may have left bytes here
    }
    return true;
}

// The extra wheel stations' names: label -> a text object of its own (same model as Custom's).
// g_xmem: per station 0x900 bytes: object at +0, name buffers at +0x100 and +0x500.
constexpr int kExtraNames = 8;
constexpr size_t kExtraStride = 0x900;
uint8_t* g_xmem = nullptr;
std::atomic<uint32_t> g_xlabel[kExtraNames] = {};
std::atomic<int> g_xn{0};
int g_xactive[kExtraNames] = {};

// "Open": the radio wheel asks for this prompt every frame while it is on screen (song bar signal).
constexpr uint32_t kWheelOpenLabel = 0x6CE078BDu;
std::atomic<unsigned long long> g_open_ms{0};

// Dictionaries the game has looked text up in (text_hook_lookup tries them for a label).
constexpr int kDicts = 8;
std::atomic<uint32_t> g_dicts[kDicts];
std::atomic<int> g_ndicts{0};

std::atomic<bool> menu_dictionary{false};
void* menu_label(uint32_t dict,uint32_t hash);
void* __fastcall detour(uint32_t dict, uint32_t hash)
{
    {
        const int n = g_ndicts.load(std::memory_order_relaxed);
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = g_dicts[i].load(std::memory_order_relaxed) == dict;
        if (!seen && n < kDicts) { g_dicts[n].store(dict, std::memory_order_relaxed); g_ndicts.store(n + 1, std::memory_order_release); }
    }
    if (hash == kWheelOpenLabel) g_open_ms.store(GetTickCount64(), std::memory_order_relaxed);
    if (hash == kCustomLabel) {
        if (void* f = g_fake.load()) return f;
    }
    for (int i = 0, n = g_xn.load(std::memory_order_acquire); i < n; ++i)
        if (hash && hash == g_xlabel[i].load(std::memory_order_acquire)) return g_xmem + i * kExtraStride;
    if (g_song_ready.load(std::memory_order_acquire)) {
        for (const SongText& s : g_song) {
            if (hash && hash == s.label.load(std::memory_order_acquire)) return g_mem + s.obj;
        }
        for (int i = 0, n = g_sn.load(std::memory_order_acquire); i < n; ++i)
            for (int k = 0; k < 2; ++k)
                if (hash && hash == g_slabel[i][k].load(std::memory_order_acquire))
                    return g_smem + i * kStationSongStride + k * 0x10;
    }
    if(((hash & 0xfffff000u)==0xc6ad0000u || hash==0x7021d371u) &&
       menu_dictionary.load(std::memory_order_acquire)){
        if(auto label=menu_label(dict,hash))return label;
    }
    void* r = g_orig(dict, hash);
    if (r && hash == g_template_label && !g_template.load()) g_template = r;
    return r;
}

uint32_t joaat(const char* s)
{
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        h += (uint8_t)c;
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

bool rd(uintptr_t a, void* out, size_t n)
{
    if (a < 0x10000) return false;
    __try { memcpy(out, reinterpret_cast<const void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// NUL-terminated printable text (UTF-8) or UTF-16 at p? Returns 1 = UTF-8, 2 = UTF-16, 0 = no.
int text_kind(uintptr_t p, char* preview, size_t pn)
{
    uint8_t b[128];
    if (p < 0x10000 || p > 0x7FFFFFFFFFFFull || !rd(p, b, sizeof b)) return 0;
    size_t n = 0;
    while (n < sizeof b && b[n] && (b[n] >= 0x20 || b[n] == '\t')) ++n;
    if (n >= 2 && n < sizeof b && b[n] == 0) {
        snprintf(preview, pn, "%.*s", (int)n, reinterpret_cast<char*>(b));
        return 1;
    }
    size_t w = 0;
    while (w * 2 + 1 < sizeof b && b[w * 2 + 1] == 0 && b[w * 2] >= 0x20) ++w;
    if (w >= 2 && w * 2 + 1 < sizeof b && b[w * 2] == 0 && b[w * 2 + 1] == 0) {
        size_t k = 0;
        for (; k < w && k + 1 < pn; ++k) preview[k] = (char)b[k * 2];
        preview[k] = 0;
        return 2;
    }
    return 0;
}

void* safe_lookup(uint32_t dict, uint32_t hash)
{
    __try { return g_orig(dict, hash); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

extern "C" const char* cr_radio_label(uint32_t hash);
void* menu_label(uint32_t dict,uint32_t hash){
    // Borrow the Settings label type, not the station-name buffers. The Rust
    // side owns the UTF-8 text rings. Keep stable objects for both generations.
    const char* text=cr_radio_label(hash);
    if(!text)return nullptr;
    struct Label { std::atomic<uintptr_t> type{}; std::atomic<const char*> text{}; };
    static_assert(sizeof(Label)==16);
    static Label labels[4097];
    static std::atomic<uintptr_t> type{};
    auto vt=type.load(std::memory_order_acquire);
    if(!vt){
        constexpr uint32_t settings=0x2226fb22u;
        auto source=safe_lookup(dict,settings);
        if(!source)source=safe_lookup(0xffffffffu,settings);
        uintptr_t object[2]{};
        if(!source || !rd(uintptr_t(source),object,sizeof(object)))return nullptr;
        auto base=uintptr_t(find_game_base());
        if(!base || object[0]<base || object[0]>=base+0x10000000u)return nullptr;
        char sample[8]{};
        if(text_kind(object[1],sample,sizeof(sample))!=1)return nullptr;
        vt=object[0];
        type.store(vt,std::memory_order_release);
    }
    auto& slot=labels[hash==0x7021d371u?4096u:hash&4095u];
    slot.type.store(vt,std::memory_order_relaxed);
    slot.text.store(text,std::memory_order_release);
    return &slot;
}
} // namespace

bool radio_menu_dictionary(bool enable){
    menu_dictionary.store(enable && g_installed,std::memory_order_release);
    return g_installed;
}

std::string text_hook_lookup(uint32_t hash)
{
    if (!g_orig || !hash || !g_kind) return {};
    void* obj = safe_lookup(0xFFFFFFFFu, hash);   // all dictionaries
    for (int i = 0, n = g_ndicts.load(std::memory_order_acquire); !obj && i < n; ++i)
        obj = safe_lookup(g_dicts[i].load(std::memory_order_relaxed), hash);
    if (!obj) return {};
    uint64_t p = 0;
    if (!rd((uintptr_t)obj + 8, &p, 8) || p < 0x10000 || p > 0x7FFFFFFFFFFFull) return {};
    uint8_t b[512] = {};
    if (!rd((uintptr_t)p, b, sizeof b - 2)) return {};
    if (g_kind == 1) {
        size_t n = 0;
        while (n < sizeof b - 2 && b[n]) ++n;
        return std::string(reinterpret_cast<char*>(b), n);
    }
    const wchar_t* w = reinterpret_cast<const wchar_t*>(b);
    size_t n = 0;
    while (n < (sizeof b - 2) / 2 && w[n]) ++n;
    if (!n) return {};
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, nullptr, 0, nullptr, nullptr);
    std::string out(m > 0 ? m : 0, '\0');
    if (m > 0) WideCharToMultiByte(CP_UTF8, 0, w, (int)n, out.data(), m, nullptr, nullptr);
    return out;
}

// 1.0.2.1: game+0x1CD5270 = "does label exist" (DOES_TEXT_LABEL_EXIST's work): takes the text lock
// game+0xAB444B8 (0x4B40 / release 0x4D9DAB0), calls GetText 0x375D280(&{0, -1}, hash, 1), which
// returns the label's text or null. These bytes (with their call and lock offsets) must match before
// we call any of it.
constexpr uintptr_t kLabelExistsRva = 0x1CD5270;
constexpr uint8_t kLabelExists[] = {
    0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8D, 0x3D, 0x3A, 0xF2, 0xE6, 0x08, 0x89, 0xCE, 0x48, 0x89, 0xF9,
    0xE8, 0xB8, 0xF8, 0x32, 0xFE, 0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x48, 0x8D, 0x4C, 0x24,
    0x28, 0x89, 0xF2, 0x41, 0xB0, 0x01, 0x48, 0x89, 0x01, 0xE8, 0xDC, 0x7F, 0xA8, 0x01, 0x48, 0x85, 0xC0, 0x48, 0x89,
    0xF9, 0x0F, 0x95, 0xC3, 0xE8, 0xFE, 0x87, 0x0C, 0x03, 0x89, 0xD8, 0x48, 0x83, 0xC4, 0x30, 0x5B, 0x5F, 0x5E, 0xC3};
constexpr uintptr_t kTextLockRva = 0xAB444B8, kLockRva = 0x4B40, kUnlockRva = 0x4D9DAB0, kGetTextRva = 0x375D280;

// Copies NUL-terminated text into b (at most bn - 1 bytes); 0 if it can't be read.
size_t copy_text(const char* p, char* b, size_t bn)
{
    size_t n = 0;
    __try {
        for (; n + 1 < bn && p[n]; ++n) b[n] = p[n];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return n;
}

std::string text_hook_game_text(uint32_t hash)
{
    static const int ok = [] {
        uint8_t* base = find_game_base();
        uint8_t cur[sizeof kLabelExists] = {};
        return base && rd((uintptr_t)(base + kLabelExistsRva), cur, sizeof cur) &&
                       memcmp(cur, kLabelExists, sizeof cur) == 0
                   ? 1
                   : 0;
    }();
    if (!ok || !hash) return {};
    uint8_t* base = find_game_base();
    using LockFn = void(__fastcall*)(void*);
    using GetTextFn = const char*(__fastcall*)(uint64_t*, uint32_t, uint8_t);
    void* lock = base + kTextLockRva;
    reinterpret_cast<LockFn>(base + kLockRva)(lock);
    uint64_t ctx = 0xFFFFFFFF00000000ull;
    const char* t = reinterpret_cast<GetTextFn>(base + kGetTextRva)(&ctx, hash, 1);
    char b[512];
    const size_t got = t ? copy_text(t, b, sizeof b) : 0;   // copied while the lock holds the text in place
    reinterpret_cast<LockFn>(base + kUnlockRva)(lock);
    return std::string(b, got);
}

bool text_hook_install(LogFn L, uint32_t template_label)
{
    if (g_installed) return true;
    uint8_t* base = find_game_base();
    if (!base) { L("text: game image not found"); return false; }
    uint8_t* target = base + kDictLookupRva;
    uint8_t cur[14] = {};
    if (!rd((uintptr_t)target, cur, 14) || memcmp(cur, kPrologue, 14) != 0) {
        L("text: dictionary lookup not where expected (different game build?), using fallback name");
        return false;
    }
    g_template_label = template_label;
    g_mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kMemSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_mem) { L("text: alloc failed"); return false; }

    // Trampoline: the 14 original bytes, then jmp [rip] back to target+14.
    uint8_t* tramp = g_mem + 0x1000;
    memcpy(tramp, kPrologue, 14);
    const uint8_t jmp_abs[6] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(tramp + 14, jmp_abs, 6);
    const uint64_t back = (uint64_t)(uintptr_t)(target + 14);
    memcpy(tramp + 20, &back, 8);
    g_orig = reinterpret_cast<DictLookupFn>(tramp);

    // Patch: jmp [rip] -> detour (exactly 14 bytes, over whole instructions).
    uint8_t patch[14];
    memcpy(patch, jmp_abs, 6);
    const uint64_t to = (uint64_t)(uintptr_t)&detour;
    memcpy(patch + 6, &to, 8);
    DWORD old = 0;
    if (!VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old)) { L("text: VirtualProtect failed"); return false; }
    memcpy(target, patch, 14);
    FlushInstructionCache(GetCurrentProcess(), target, 14);
    DWORD tmp;
    VirtualProtect(target, 14, old, &tmp);
    g_installed = true;
    L("text: hooked dictionary lookup at game+%X; Custom label %08X", (unsigned)kDictLookupRva, kCustomLabel);
    return true;
}

bool text_hook_have_template() { return g_template.load() != nullptr; }
bool text_hook_ready() { return g_fake.load() != nullptr; }
void text_hook_disable()
{
    g_song_ready = false;
    g_fake = nullptr;
}

bool text_hook_build(LogFn L, const std::string& name)
{
    if (g_fake.load()) return true;
    const uintptr_t t = (uintptr_t)g_template.load();
    if (!t || name.empty()) return false;
    uint8_t obj[0x100] = {};
    if (!rd(t, obj, sizeof obj)) { L("text: template object unreadable"); return false; }
    for (int off = 0; off < 0x40; off += 16) {
        L("text: template +%02X: %016llx %016llx", off, *reinterpret_cast<unsigned long long*>(obj + off),
          *reinterpret_cast<unsigned long long*>(obj + off + 8));
    }
    // Text objects are { vtable (in the game image), const char* text }: on 1.0.2.1 the text is at +8.
    const uintptr_t base = (uintptr_t)find_game_base();
    const uint64_t vt = *reinterpret_cast<uint64_t*>(obj);
    if (!base || vt < base || vt >= base + 0x10000000ull) {
        L("text: template object has no vtable at +0 (%llx); using fallback name", (unsigned long long)vt);
        return false;
    }
    const int field = 8;
    char preview[96] = {};
    const int kind = text_kind((uintptr_t)*reinterpret_cast<uint64_t*>(obj + field), preview, sizeof preview);
    if (!kind) { L("text: template +8 is not text; using fallback name"); return false; }
    L("text: template text at +%02X (%s): \"%s\"", field, kind == 1 ? "UTF-8" : "UTF-16", preview);

    uint8_t* fake = g_mem;
    memset(g_mem, 0, 0x1000);
    memcpy(fake, obj, 0x10);   // vtable + text pointer only
    g_kind = kind;
    g_active = 0;
    if (!write_text(g_mem + kNameBuf[0], name)) return false;
    const uint64_t sp = (uint64_t)(uintptr_t)(g_mem + kNameBuf[0]);
    memcpy(fake + field, &sp, 8);
    // The song title / artist objects: same model, each pointing at its first (empty) buffer.
    for (SongText& s : g_song) {
        memcpy(g_mem + s.obj, obj, 0x10);
        memset(g_mem + s.buf[0], 0, 0x400);
        const uint64_t bp = (uint64_t)(uintptr_t)(g_mem + s.buf[0]);
        memcpy(g_mem + s.obj + field, &bp, 8);
        s.active = 0;
        s.label = 0;
    }
    g_song_ready.store(true, std::memory_order_release);
    g_fake = fake;
    L("text: Custom label %08X now reads \"%s\"", kCustomLabel, name.c_str());
    return true;
}

bool text_hook_set(const std::string& text)
{
    if (!g_fake.load() || !g_kind || text.empty()) return false;
    // Fill the buffer the game is NOT reading, then switch the text pointer in one aligned
    // 8-byte store, so a lookup on another thread sees either the old or the new name.
    const int next = g_active ^ 1;
    if (!write_text(g_mem + kNameBuf[next], text)) return false;
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(g_mem + 8), (LONG64)(uintptr_t)(g_mem + kNameBuf[next]));
    g_active = next;
    return true;
}

bool text_hook_set_station(uint32_t label, const std::string& name)
{
    if (!g_fake.load() || !g_kind || !label || label == kCustomLabel || name.empty()) return false;
    if (!g_xmem) {
        g_xmem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kExtraNames * kExtraStride, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_xmem) return false;
    }
    const int n = g_xn.load();
    for (int i = 0; i < n; ++i) {
        if (g_xlabel[i].load() != label) continue;
        // Renamed: fill the buffer the game is not reading, then switch the pointer (as text_hook_set).
        uint8_t* obj = g_xmem + i * kExtraStride;
        const int next = g_xactive[i] ^ 1;
        uint8_t* buf = obj + 0x100 + next * 0x400;
        if (!write_text(buf, name)) return false;
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(obj + 8), (LONG64)(uintptr_t)buf);
        g_xactive[i] = next;
        return true;
    }
    if (n >= kExtraNames) return false;
    uint8_t* obj = g_xmem + n * kExtraStride;
    memset(obj, 0, kExtraStride);
    memcpy(obj, g_mem, 0x10);   // vtable + text pointer of Custom's object (a copy of the game's model)
    if (!write_text(obj + 0x100, name)) return false;
    const uint64_t sp = (uint64_t)(uintptr_t)(obj + 0x100);
    memcpy(obj + 8, &sp, 8);
    g_xactive[n] = 0;
    g_xlabel[n].store(label, std::memory_order_release);
    g_xn.store(n + 1, std::memory_order_release);
    return true;
}

bool text_hook_set_song(const std::string& title, const std::string& artist)
{
    if (!g_fake.load() || !g_kind || !g_song_ready.load()) return false;
    const uint32_t id = kSongTextIdBase + (g_song_n++ % 10000);
    const std::string* text[2] = {&title, &artist};
    for (int i = 0; i < 2; ++i) {
        SongText& s = g_song[i];
        if (text[i]->empty()) { s.label.store(0, std::memory_order_release); continue; }
        // Fill the buffer the game is not reading, switch the pointer, then publish the new label.
        const int next = s.active ^ 1;
        if (!write_text(g_mem + s.buf[next], *text[i])) { s.label.store(0, std::memory_order_release); continue; }
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(g_mem + s.obj + 8), (LONG64)(uintptr_t)(g_mem + s.buf[next]));
        s.active = next;
        char b[16];
        snprintf(b, sizeof b, "%u%c", id, i == 0 ? 'S' : 'A');
        s.label.store(joaat(b), std::memory_order_release);
    }
    return true;
}

bool text_hook_set_station_song(uint32_t station, const std::string& title, const std::string& artist)
{
    if (!station || !g_fake.load() || !g_kind || !g_song_ready.load()) return false;
    if (!g_smem) {
        g_smem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStationSongs * kStationSongStride, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_smem) return false;
    }
    int n = g_sn.load(), i = 0;
    while (i < n && g_sstation[i].load() != station) ++i;
    if (i == n) {
        if (n >= kStationSongs) return false;
        uint8_t* e = g_smem + i * kStationSongStride;
        memset(e, 0, kStationSongStride);
        for (int k = 0; k < 2; ++k) {
            memcpy(e + k * 0x10, g_mem + g_song[k].obj, 0x10);   // vtable + text pointer (the model)
            const uint64_t bp = (uint64_t)(uintptr_t)(e + kStationSongBuf(k, 0));
            memcpy(e + k * 0x10 + 8, &bp, 8);
            g_sactive[i][k] = 0;
            g_slabel[i][k].store(0);
        }
        g_sstation[i].store(station, std::memory_order_release);
        g_sn.store(n + 1, std::memory_order_release);
    }
    uint8_t* e = g_smem + i * kStationSongStride;
    const uint32_t id = kStationTextIdBase + (g_ssong_n++ % 100000);
    const std::string* text[2] = {&title, &artist};
    for (int k = 0; k < 2; ++k) {
        if (text[k]->empty()) { g_slabel[i][k].store(0, std::memory_order_release); continue; }
        const int next = g_sactive[i][k] ^ 1;
        uint8_t* buf = e + kStationSongBuf(k, next);
        if (!write_text(buf, *text[k])) { g_slabel[i][k].store(0, std::memory_order_release); continue; }
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(e + k * 0x10 + 8), (LONG64)(uintptr_t)buf);
        g_sactive[i][k] = next;
        char b[16];
        snprintf(b, sizeof b, "%u%c", id, k == 0 ? 'S' : 'A');
        g_slabel[i][k].store(joaat(b), std::memory_order_release);
    }
    return true;
}

bool text_hook_station_song(uint32_t station, bool artist, uint32_t& label)
{
    if (!station || !g_song_ready.load(std::memory_order_acquire)) return false;
    for (int i = 0, n = g_sn.load(std::memory_order_acquire); i < n; ++i)
        if (g_sstation[i].load(std::memory_order_acquire) == station) {
            label = g_slabel[i][artist ? 1 : 0].load(std::memory_order_acquire);
            return true;
        }
    return false;
}

uint32_t text_hook_song_label(bool artist)
{
    if (!g_fake.load(std::memory_order_relaxed)) return 0;
    return g_song[artist ? 1 : 0].label.load(std::memory_order_acquire);
}

unsigned long long text_hook_wheel_open_ms() { return g_open_ms.load(); }

} // namespace fm
