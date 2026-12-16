// plex.cpp  --  music from a Plex Media Server (see plex.hpp).
//
// Plex's web API, as its own apps use it (answers asked for as JSON):
//   /library/sections                       the libraries (music ones have type "artist")
//   /library/sections/<key>/all?type=10      every song of a library
//   /playlists?playlistType=audio            the music playlists
//   /playlists/<ratingKey>/items             a playlist's songs
//   <a song's Media.Part.key>                the song's file, as it is on the server
//   /music/:/transcode/universal/start.mp3   the song converted to MP3 (formats the mod can't decode)
// Every request carries the token (X-Plex-Token).
#include "plex.hpp"
#include "json_lite.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwchar>
#include <iterator>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace fm {
namespace {

using json::Json;
using json::JsonParser;

LogFn g_log = nullptr;
PlexConfig g_cfg;
std::wstring g_cache;
std::atomic<bool> g_quit{false};
std::thread g_lister, g_loader;

struct Info {
    std::string part;    // the file's path on the server (Media.Part.key)
    std::string ext;     // ".mp3", ".flac", ... ; empty = have the server convert it to MP3
    std::string title;
    std::string thumb;   // the album's picture on the server (parentThumb), or the song's own
};
std::mutex g_mu;
std::condition_variable g_cv;
std::map<std::string, Info> g_info;   // by track id
std::deque<std::string> g_queue;      // songs waiting to be downloaded
std::string g_loading;                // the song being downloaded right now
std::string g_now;                    // the song that should play now (plex_fetch_now)
std::set<std::string> g_failed;

#define L(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

std::wstring widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::string lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string url_encode(const std::string& s)
{
    std::string out;
    char b[4];
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
        else { snprintf(b, sizeof b, "%%%02X", c); out += b; }
    }
    return out;
}

// The server's address for a path on it, with the token.
std::string url_for(const std::string& path)
{
    std::string u = g_cfg.server + path;
    u += path.find('?') == std::string::npos ? '?' : '&';
    return u + "X-Plex-Token=" + url_encode(g_cfg.token);
}

// A server on this PC or the home network: Plex's own certificate there is made out to *.plex.direct,
// not to the address, so for https to such an address the name on the certificate isn't checked.
bool private_host(const std::wstring& h)
{
    if (h == L"localhost") return true;
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (swscanf(h.c_str(), L"%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    return a == 127 || a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31) ||
           (a == 169 && b == 254);
}

// GET: the answer into *body, or (file set) into that file. Returns the HTTP status (0 = no answer).
unsigned long http_get(const std::string& url, std::string* body, const std::wstring& file = {})
{
    const std::wstring w = widen(url);
    URL_COMPONENTS uc{sizeof uc};
    std::vector<wchar_t> host(256), path(8192), extra(8192);
    uc.lpszHostName = host.data(); uc.dwHostNameLength = (DWORD)host.size();
    uc.lpszUrlPath = path.data(); uc.dwUrlPathLength = (DWORD)path.size();
    uc.lpszExtraInfo = extra.data(); uc.dwExtraInfoLength = (DWORD)extra.size();
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &uc)) return 0;
    const std::wstring target = std::wstring(path.data()) + extra.data();
    HINTERNET ses = WinHttpOpen(L"GTA6CustomRadio-Plex/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!ses) ses = WinHttpOpen(L"GTA6CustomRadio-Plex/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!ses) return 0;
    WinHttpSetTimeouts(ses, 5000, 8000, 15000, 60000);
    HINTERNET con = WinHttpConnect(ses, host.data(), uc.nPort, 0);
    const bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", target.c_str(), nullptr, nullptr, nullptr,
                                             https ? WINHTTP_FLAG_SECURE : 0)
                        : nullptr;
    unsigned long status = 0;
    if (req) {
        if (https && private_host(host.data())) {
            DWORD f = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                      SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
            WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &f, sizeof f);
        }
        const std::wstring hdr = L"Accept: application/json\r\nX-Plex-Product: GTA6 Custom Radio\r\n"
                                 L"X-Plex-Client-Identifier: gta6-custom-radio\r\nX-Plex-Platform: Windows\r\n"
                                 L"X-Plex-Token: " + widen(g_cfg.token) + L"\r\n";
        if (WinHttpSendRequest(req, hdr.c_str(), (DWORD)-1L, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD sz = sizeof status;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            if (status == 200) {
                FILE* f = nullptr;
                const std::wstring tmp = file + L".download";
                if (!file.empty() && !(f = _wfopen(tmp.c_str(), L"wb"))) status = 0;
                std::vector<char> buf(1 << 16);
                bool ok = status == 200;
                while (ok) {
                    DWORD got = 0;
                    if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) { ok = false; break; }
                    if (!got) break;
                    if (f) ok = fwrite(buf.data(), 1, got, f) == got;
                    else body->append(buf.data(), got);
                    if (g_quit) ok = false;
                }
                if (f) {
                    fclose(f);
                    if (ok) ok = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
                    if (!ok) DeleteFileW(tmp.c_str());
                }
                if (!ok) status = 0;
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return status;
}

// GET a path as JSON: the MediaContainer object, or nullptr (and why, in the log, once per call site).
bool get_json(const std::string& path, Json& root, const Json*& mc, unsigned long* status = nullptr)
{
    std::string body;
    const unsigned long st = http_get(url_for(path), &body);
    if (status) *status = st;
    if (st != 200) return false;
    JsonParser ps{body.data(), body.data() + body.size()};
    if (!ps.value(root) || root.kind != Json::Obj) return false;
    mc = root.get("MediaContainer");
    return mc && mc->kind == Json::Obj;
}

// A string or a number in the JSON, as text (Plex sends ids as text, sizes as numbers).
std::string text(const Json& j, const char* k)
{
    const Json* v = j.get(k);
    if (!v) return {};
    if (v->kind == Json::Str) return v->str;
    if (v->kind == Json::Num) { char b[32]; snprintf(b, sizeof b, "%.0f", v->num); return b; }
    return {};
}

// What the mod's own decoders play, by Plex's container and codec names; empty = convert to MP3.
std::string extension_for(std::string container, std::string codec)
{
    container = lower(container);
    codec = lower(codec);
    if (container == "mp3") return ".mp3";
    if (container == "flac") return ".flac";
    if (container == "ogg") return codec == "vorbis" || codec.empty() ? ".ogg" : "";
    if (container == "wav") return ".wav";
    if (container == "mp4" || container == "m4a" || container == "m4b" || container == "mov") return ".m4a";
    if (container == "aac") return ".aac";
    if (container == "asf" || container == "wma") return ".wma";
    return "";
}

// Songs from a list answer (playlist items or a library's songs).
std::vector<YtTrack> tracks_from(const Json& mc)
{
    std::vector<YtTrack> out;
    const Json* md = mc.get("Metadata");
    if (!md || md->kind != Json::Arr) return out;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const Json& m : md->arr) {
        if (m.kind != Json::Obj || (m.s("type") != "track" && !m.s("type").empty())) continue;
        const std::string rk = text(m, "ratingKey");
        const Json* media = m.get("Media");
        if (rk.empty() || !media || media->kind != Json::Arr || media->arr.empty()) continue;
        const Json& me = media->arr[0];
        const Json* parts = me.get("Part");
        if (!parts || parts->kind != Json::Arr || parts->arr.empty()) continue;
        const Json& pt = parts->arr[0];
        Info info;
        info.part = pt.s("key");
        if (info.part.empty()) continue;
        std::string container = pt.s("container");
        if (container.empty()) container = me.s("container");
        info.ext = extension_for(container, me.s("audioCodec"));
        if (me.n("audioChannels") > 2) info.ext.clear();   // surround: the server mixes it to stereo MP3
        YtTrack t;
        t.id = "plex-" + rk;
        t.title = m.s("title");
        t.artist = m.s("originalTitle");                    // the song's own artist, when not the album's
        if (t.artist.empty()) t.artist = m.s("grandparentTitle");
        t.duration = m.n("duration") / 1000.0;
        info.title = t.artist.empty() ? t.title : t.artist + " - " + t.title;
        info.thumb = m.s("parentThumb");
        if (info.thumb.empty()) info.thumb = m.s("thumb");
        g_info[t.id] = std::move(info);
        out.push_back(std::move(t));
    }
    return out;
}

bool reach_server(bool first)
{
    Json root;
    const Json* mc = nullptr;
    unsigned long st = 0;
    if (get_json("/library/sections", root, mc, &st)) return true;
    if (!first) return false;
    if (st == 401)
        L("plex: the server refused the token (HTTP 401): check token= in plex.txt");
    else if (st)
        L("plex: the server answered HTTP %lu; trying again every 30 s", st);
    else
        L("plex: can't reach the server at %s (is Plex running? is the address right?); trying again every 30 s",
          g_cfg.server.c_str());
    return false;
}

std::vector<YtTrack> library_tracks()
{
    std::vector<YtTrack> all;
    Json root;
    const Json* mc = nullptr;
    if (!get_json("/library/sections", root, mc)) return all;
    const Json* dirs = mc->get("Directory");
    if (!dirs || dirs->kind != Json::Arr) return all;
    for (const Json& d : dirs->arr) {
        if (d.kind != Json::Obj || d.s("type") != "artist" || g_quit) continue;
        Json r2;
        const Json* mc2 = nullptr;
        if (!get_json("/library/sections/" + text(d, "key") + "/all?type=10", r2, mc2)) {
            L("plex: couldn't read the library '%s'", d.s("title").c_str());
            continue;
        }
        auto t = tracks_from(*mc2);
        L("plex: library '%s': %zu song(s)", d.s("title").c_str(), t.size());
        all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
    }
    return all;
}

struct Playlist { std::string name, key; };
std::map<std::string, std::string> g_covers;   // playlist ratingKey -> its picture's path (under g_mu)

std::vector<Playlist> playlists()
{
    std::vector<Playlist> out;
    Json root;
    const Json* mc = nullptr;
    if (!get_json("/playlists?playlistType=audio", root, mc)) return out;
    if (const Json* md = mc->get("Metadata"); md && md->kind == Json::Arr)
        for (const Json& m : md->arr) {
            if (m.kind != Json::Obj || text(m, "ratingKey").empty()) continue;
            out.push_back({m.s("title"), text(m, "ratingKey")});
            std::string art = m.s("thumb");
            if (art.empty()) art = m.s("composite");
            if (!art.empty() && art[0] == '/') {
                std::lock_guard<std::mutex> lk(g_mu);
                g_covers[out.back().key] = art;
            }
        }
    return out;
}

std::vector<YtTrack> playlist_tracks(const Playlist& p)
{
    Json root;
    const Json* mc = nullptr;
    if (!get_json("/playlists/" + p.key + "/items", root, mc)) return {};
    return tracks_from(*mc);
}

void lister(std::vector<std::string> wanted, std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list)
{
    for (bool first = true; !reach_server(first); first = false)
        for (int i = 0; i < 300 && !g_quit; ++i) Sleep(100);
    if (g_quit) return;
    L("plex: connected to %s", g_cfg.server.c_str());
    std::vector<Playlist> lists;
    bool have_lists = false;
    std::set<std::string> named;   // playlists asked for by name: "*" leaves them out
    for (const auto& w : wanted)
        if (w != "*" && lower(w) != "library") named.insert(lower(w));
    for (size_t i = 0; i < wanted.size() && !g_quit; ++i) {
        const std::string& w = wanted[i];
        if (lower(w) == "library") {
            on_list((int)i, w, library_tracks(), "library");
            continue;
        }
        if (!have_lists) {
            lists = playlists();
            have_lists = true;
            L("plex: %zu music playlist(s) on the server", lists.size());
        }
        if (w == "*") {
            for (const Playlist& p : lists) {
                if (named.count(lower(p.name)) || g_quit) continue;
                auto t = playlist_tracks(p);
                L("plex: playlist '%s': %zu song(s)", p.name.c_str(), t.size());
                if (!t.empty()) on_list(-1, p.name, std::move(t), p.key);
            }
            continue;
        }
        const auto it = std::find_if(lists.begin(), lists.end(), [&](const Playlist& p) { return lower(p.name) == lower(w); });
        if (it == lists.end()) {
            L("plex: there's no music playlist named '%s' on the server", w.c_str());
            on_list((int)i, w, {}, {});
            continue;
        }
        auto t = playlist_tracks(*it);
        L("plex: playlist '%s': %zu song(s)", it->name.c_str(), t.size());
        on_list((int)i, w, std::move(t), it->key);
    }
}

// ---- song cache -----------------------------------------------------------------------------
std::wstring cache_base(const std::string& id) { return g_cache + L"\\" + widen(id.substr(5)); }   // "plex-123" -> 123

void prune_cache()
{
    struct F { std::wstring path; unsigned long long size; FILETIME used; };
    std::vector<F> files;
    unsigned long long total = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_cache + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const unsigned long long sz = (unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        files.push_back({g_cache + L"\\" + fd.cFileName, sz, fd.ftLastWriteTime});
        total += sz;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    const unsigned long long limit = (unsigned long long)std::max(256, g_cfg.cache_mb) << 20;
    std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return CompareFileTime(&a.used, &b.used) < 0; });
    for (const F& f : files) {
        if (total <= limit) break;
        if (DeleteFileW(f.path.c_str())) total -= f.size;   // a song that plays is open: not deleted
    }
}

void loader()
{
    for (;;) {
        std::string id;
        Info info;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_quit || !g_queue.empty(); });
            if (g_quit) return;
            id = g_queue.front();
            g_queue.pop_front();
            g_loading = id;
            const auto it = g_info.find(id);
            if (it != g_info.end()) info = it->second;
        }
        struct Done { ~Done() { std::lock_guard<std::mutex> lk(g_mu); g_loading.clear(); } } done;
        std::wstring have;
        if (plex_cached(id, have) || info.part.empty()) continue;
        const ULONGLONG t0 = GetTickCount64();
        unsigned long st;
        std::string ext = info.ext;
        if (!ext.empty()) {
            st = http_get(url_for(info.part), nullptr, cache_base(id) + widen(ext));
        } else {
            ext = ".mp3";
            st = http_get(url_for("/music/:/transcode/universal/start.mp3?path=" +
                                  url_encode("/library/metadata/" + id.substr(5)) +
                                  "&mediaIndex=0&partIndex=0&protocol=http&directPlay=0&directStream=0&musicBitrate=320"),
                          nullptr, cache_base(id) + L".mp3");
        }
        if (st == 200) {
            L("plex: got %s (%s, %.1f s)", info.title.c_str(), ext.c_str() + 1, (GetTickCount64() - t0) / 1000.0);
            prune_cache();
        } else if (!g_quit) {
            L("plex: couldn't get %s from the server (%s, HTTP %lu)", info.title.c_str(),
              info.ext.empty() ? "converted to mp3" : "file", st);
            std::lock_guard<std::mutex> lk(g_mu);
            g_failed.insert(id);
        }
    }
}

} // namespace

void plex_start(LogFn log, const PlexConfig& cfg, std::vector<std::string> wanted,
                std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list)
{
    g_log = log;
    g_cfg = cfg;
    while (!g_cfg.server.empty() && g_cfg.server.back() == '/') g_cfg.server.pop_back();
    if (g_cfg.server.find("://") == std::string::npos) g_cfg.server = "http://" + g_cfg.server;
    CreateDirectoryW((cfg.dir + L"\\cache").c_str(), nullptr);
    g_cache = cfg.dir + L"\\cache\\plex";
    CreateDirectoryW(g_cache.c_str(), nullptr);
    g_quit = false;
    L("plex: server %s, %zu source(s) asked for in plex.txt", g_cfg.server.c_str(), wanted.size());
    g_loader = std::thread(loader);
    g_lister = std::thread(lister, std::move(wanted), std::move(on_list));
}

void plex_stop()
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_quit = true;
    }
    g_cv.notify_all();
    if (g_lister.joinable()) g_lister.join();
    if (g_loader.joinable()) g_loader.join();
}

std::string plex_song_art(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_info.find(id);
    return it == g_info.end() || it->second.thumb.empty() || it->second.thumb[0] != '/' ? std::string() : it->second.thumb;
}

bool plex_art(const std::string& art, const std::wstring& file)
{
    if (art.empty() || g_quit) return false;
    return http_get(url_for("/photo/:/transcode?width=300&height=300&minSize=1&upscale=1&url=" + url_encode(art)),
                    nullptr, file) == 200 ||
           http_get(url_for(art), nullptr, file) == 200;
}

bool plex_cover(const std::string& key, const std::wstring& file)
{
    std::string art;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const auto it = g_covers.find(key);
        if (it == g_covers.end()) return false;
        art = it->second;
    }
    if (g_quit) return false;
    return http_get(url_for("/photo/:/transcode?width=256&height=256&minSize=1&upscale=1&url=" + url_encode(art)),
                    nullptr, file) == 200 ||
           http_get(url_for(art), nullptr, file) == 200;
}

bool plex_cached(const std::string& id, std::wstring& path)
{
    if (!plex_track(id) || g_cache.empty()) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((cache_base(id) + L".*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    do {
        const std::wstring n = fd.cFileName;
        if (n.size() > 9 && n.compare(n.size() - 9, 9, L".download") == 0) continue;
        if (fd.nFileSizeLow == 0 && fd.nFileSizeHigh == 0) continue;
        path = g_cache + L"\\" + n;
        ok = true;
    } while (!ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool plex_downloading(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_loading == id || std::find(g_queue.begin(), g_queue.end(), id) != g_queue.end();
}

bool plex_failed(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_failed.count(id) != 0;
}

void plex_prefetch(const std::vector<std::string>& ids)
{
    // Only what's asked for now (the playing song and the next): songs skipped past meanwhile drop out.
    std::lock_guard<std::mutex> lk(g_mu);
    std::deque<std::string> q;
    if (!g_queue.empty() && g_queue.front() == g_now) q.push_back(g_now);
    for (const auto& id : ids)
        if (plex_track(id) && !g_failed.count(id) && id != g_loading && std::find(q.begin(), q.end(), id) == q.end())
            q.push_back(id);
    g_queue.swap(q);
    g_cv.notify_all();
}

void plex_fetch_now(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (!plex_track(id) || id == g_loading) return;
    g_failed.erase(id);   // asked for again: try once more
    g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
    g_queue.push_front(id);
    g_now = id;
    g_cv.notify_all();
}

} // namespace fm
