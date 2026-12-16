// covers.cpp  --  playlist covers as wheel station logos; see covers.hpp.
#include "covers.hpp"

#include "custom_logo.hpp"
#include "plex.hpp"
#include "subsonic.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace fm {
namespace {

LogFn g_log = nullptr;
std::wstring g_dir;
std::set<uint64_t> g_in_use;

enum class State { queued, ready, none };
struct Cover {
    State state = State::queued;
    uint64_t texture = 0;               // the spare it is on
    uint64_t offset = 0;                // that spare's place in the pack
    std::vector<uint8_t> picture;       // encoded; kept to move it to another spare
    unsigned long long named_ms = 0;    // first handed to the game thread on this spare
    unsigned long long asked_ms = 0;    // last asked for by the game thread
    int moves = 0;                      // spares given up on
};
std::mutex g_mu;
std::condition_variable g_cv;
std::map<std::string, Cover> g_covers;  // by key
std::deque<std::string> g_queue;        // keys for the worker: new covers and covers to move
std::thread g_thread;
bool g_quit = false;

// Worker only.
std::vector<LogoSpare> g_spares;
size_t g_next_spare = 0;
bool g_hooks = false;

unsigned long long now_ms() { return GetTickCount64(); }

std::wstring widen(const std::string& s)
{
    std::wstring w(s.size(), L'\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    w.resize(n > 0 ? n : 0);
    return w;
}

// A file name for a key: letters and digits kept, anything else spelled out.
std::wstring file_for(const std::string& key)
{
    std::string name;
    static const char* hex = "0123456789ABCDEF";
    for (unsigned char c : key) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) name += char(c);
        else { name += '_'; name += hex[c >> 4]; name += hex[c & 15]; }
    }
    return g_dir + L"\\" + widen(name) + L".img";
}

bool looks_like_picture(const std::wstring& file)
{
    unsigned char b[12] = {};
    FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    const size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n < 4) return false;
    return (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') || (b[0] == 0xFF && b[1] == 0xD8) ||
           (b[0] == 'G' && b[1] == 'I' && b[2] == 'F') || (b[0] == 'B' && b[1] == 'M') ||
           (n >= 12 && b[0] == 'R' && b[1] == 'I' && b[2] == 'F' && b[3] == 'F' && b[8] == 'W' && b[9] == 'E' &&
            b[10] == 'B' && b[11] == 'P');
}

// Downloads the cover (a fresh copy each session; the last one if the server can't be reached).
bool fetch(const std::string& key, std::wstring& file)
{
    file = file_for(key);
    const std::wstring part = file + L".part";
    bool got = false;
    if (key.rfind("subsonic:", 0) == 0) got = subsonic_cover(key.substr(9), part);
    else if (key.rfind("plex:", 0) == 0) got = plex_cover(key.substr(5), part);
    if (got && looks_like_picture(part)) {
        MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
        return true;
    }
    DeleteFileW(part.c_str());
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES && looks_like_picture(file);
}

// The next spare that is free; 0 when none is left.
bool next_spare(const std::vector<uint8_t>& picture, LogoSpare& out)
{
    while (g_next_spare < g_spares.size()) {
        const LogoSpare s = g_spares[g_next_spare++];
        if (g_in_use.count(s.id)) continue;
        if (custom_logo_claim(s.offset, picture)) { out = s; return true; }
    }
    return false;
}

bool wait_or_quit(unsigned ms)
{
    std::unique_lock<std::mutex> lk(g_mu);
    return g_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_quit; });
}

// The read hook and the pack's spares, once. False while DirectStorage isn't up (tries for a minute).
bool ready_to_claim()
{
    if (g_hooks) return true;
    std::string error;
    for (int tries = 0; tries < 60; ++tries) {
        error = custom_logo_hooks(g_log);
        if (error.empty()) break;
        if (wait_or_quit(1000)) return false;
    }
    if (!error.empty()) { g_log("covers: %s; stations keep their logos", error.c_str()); return false; }
    g_spares = custom_logo_spares(error);
    if (g_spares.empty()) { g_log("covers: %s; stations keep their logos", error.c_str()); return false; }
    // Spares from the end of the pack's list first: furthest from the textures in use.
    std::reverse(g_spares.begin(), g_spares.end());
    g_log("covers: %zu spare logo textures for covers", g_spares.size());
    g_hooks = true;
    return true;
}

void settle(const std::string& key, State state, const LogoSpare* spare, std::vector<uint8_t> picture)
{
    std::lock_guard<std::mutex> lk(g_mu);
    Cover& c = g_covers[key];
    c.state = state;
    c.named_ms = 0;
    if (spare) { c.texture = spare->id; c.offset = spare->offset; }
    if (!picture.empty()) c.picture = std::move(picture);
}

void worker()
{
    bool broken = false;   // no hook or no spares: every cover is "none"
    for (;;) {
        std::string key;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_quit || !g_queue.empty(); });
            if (g_quit) return;
            key = g_queue.front();
            g_queue.pop_front();
        }
        std::vector<uint8_t> picture;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            picture = g_covers[key].picture;   // set when the cover is moving to another spare
        }
        if (picture.empty()) {
            std::wstring file;
            if (!fetch(key, file)) {
                settle(key, State::none, nullptr, {});
                continue;
            }
            std::string error;
            picture = custom_logo_encode(file, error);
            if (picture.empty()) {
                g_log("covers: %s: %s", key.c_str(), error.c_str());
                settle(key, State::none, nullptr, {});
                continue;
            }
        }
        if (!broken && !ready_to_claim()) broken = true;
        if (broken) {
            settle(key, State::none, nullptr, {});
            continue;
        }
        LogoSpare spare{};
        if (!next_spare(picture, spare)) {
            g_log("covers: no spare logo textures left; %s keeps the station's logo", key.c_str());
            settle(key, State::none, nullptr, {});
            continue;
        }
        g_log("covers: %s is ready on spare %016llX", key.c_str(), (unsigned long long)spare.id);
        settle(key, State::ready, &spare, std::move(picture));
    }
}

// Game thread state for covers_wheel.
bool g_open = false;
unsigned long long g_open_ms = 0;
bool g_open_checked = true;

} // namespace

void covers_start(LogFn log, const std::wstring& cache_dir, const std::vector<uint64_t>& in_use)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_dir = cache_dir;
    CreateDirectoryW(cache_dir.c_str(), nullptr);
    g_in_use.insert(in_use.begin(), in_use.end());
    g_quit = false;
    g_thread = std::thread(worker);
}

void covers_stop()
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_quit = true;
    }
    g_cv.notify_all();
    if (g_thread.joinable()) g_thread.join();
}

uint64_t covers_texture(const std::string& key)
{
    if (key.empty() || !g_thread.joinable()) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    auto [it, added] = g_covers.try_emplace(key);
    Cover& c = it->second;
    if (added) {
        g_queue.push_back(key);
        g_cv.notify_all();
    }
    c.asked_ms = now_ms();
    if (c.state != State::ready) return 0;
    if (!c.named_ms) c.named_ms = c.asked_ms;
    return c.texture;
}

void covers_wheel(bool open)
{
    const unsigned long long now = now_ms();
    if (open && !g_open) { g_open_ms = now; g_open_checked = false; }
    g_open = open;
    // Two and a half seconds into an opening the wheel has loaded its logos: a cover named before the
    // opening and still asked for whose spare was never read is on a texture the game had already.
    if (g_open_checked || !open || now < g_open_ms + 2500) return;
    g_open_checked = true;
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [key, c] : g_covers) {
        if (c.state != State::ready || !c.named_ms || c.named_ms + 500 > g_open_ms || c.asked_ms < g_open_ms) continue;
        if (custom_logo_reads(c.offset) > 0) continue;
        if (++c.moves > 3) {
            g_log("covers: the game never loaded %s's texture; the station keeps its logo", key.c_str());
            c.state = State::none;
            continue;
        }
        g_log("covers: the game did not load spare %016llX for %s; moving it to another one",
              (unsigned long long)c.texture, key.c_str());
        c.state = State::queued;
        g_queue.push_back(key);
    }
    g_cv.notify_all();
}

} // namespace fm
