// subsonic.cpp  --  music from a Subsonic-compatible server (see subsonic.hpp).
//
// The Subsonic REST API (answers asked for as JSON with f=json), as players such as Supersonic use it:
//   /rest/ping                                    is the server there, do the credentials work
//   /rest/getPlaylists, /rest/getPlaylist?id=     the playlists and a playlist's songs
//   /rest/getStarred2                             the starred songs
//   /rest/search3?query=                          every song, a page at a time (Navidrome, Gonic, ...)
//   /rest/getAlbumList2, /rest/getAlbum?id=       every song, album by album (servers without the above)
//   /rest/stream?id=&format=raw                   the song's file, as it is on the server
//   /rest/stream?id=&format=mp3&maxBitRate=320    the song converted to MP3 (formats the mod can't decode)
// Every request carries the credentials: an API key (OpenSubsonic), or the user name with a salted MD5
// token of the password, or (servers that can't check tokens, e.g. LDAP accounts) the hex-encoded
// password. None of them is ever written to the log.
#include "subsonic.hpp"
#include "json_lite.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace fm {
namespace {

using json::Json;
using json::JsonParser;

LogFn g_log = nullptr;
SubsonicConfig g_cfg;
std::wstring g_cache;
std::atomic<bool> g_quit{false};
std::thread g_lister, g_loader, g_scrobbler;

enum class Auth { key, token, hex };
std::atomic<Auth> g_auth{Auth::token};
std::string g_salt, g_token;   // the salted token, made once per session

struct Info {
    std::string sid;     // the song's id on the server
    std::string ext;     // ".mp3", ".flac", ... ; empty = have the server convert it to MP3
    std::string title;
    std::string cover;   // its cover art id (the album's, usually)
};
std::mutex g_mu;
std::condition_variable g_cv;
std::map<std::string, Info> g_info;   // by track id
std::deque<std::string> g_queue;      // songs waiting to be downloaded
struct Scrobble { std::string sid; unsigned long long time_ms; bool played; };
std::deque<Scrobble> g_scrobbles;      // plays to tell the server about (under g_mu)
std::string g_loading;                // the song being downloaded right now
std::string g_now;                    // the song that should play now (subsonic_fetch_now)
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

std::string trim_copy(std::string s)
{
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    size_t k = 0;
    while (k < s.size() && isspace((unsigned char)s[k])) ++k;
    return s.substr(k);
}

// A source line's kind of source, for "Name = kind" lines (lower case; "" = not a known kind).
bool known_kind(const std::string& body)
{
    std::string l = body;
    for (char& c : l) c = (char)tolower((unsigned char)c);
    return l == "library" || l == "starred" || l == "random" || l == "newest" || l == "frequent" || l == "recent" ||
           l == "highest" || (l.rfind("genre:", 0) == 0 && !trim_copy(l.substr(6)).empty()) ||
           (l.rfind("artist:", 0) == 0 && !trim_copy(l.substr(7)).empty());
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

std::string hex(const unsigned char* p, size_t n)
{
    static const char* d = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; ++i) { out += d[p[i] >> 4]; out += d[p[i] & 15]; }
    return out;
}

std::string md5_hex(const std::string& s)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    unsigned char out[16] = {};
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0 &&
              BCryptHashData(h, (PUCHAR)s.data(), (ULONG)s.size(), 0) == 0 &&
              BCryptFinishHash(h, out, sizeof out, 0) == 0;
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok ? hex(out, sizeof out) : std::string();
}

// The credentials part of a request. The token is the MD5 of the password followed by a random salt.
std::string auth_params()
{
    switch (g_auth.load()) {
    case Auth::key:
        return "apiKey=" + url_encode(g_cfg.api_key);
    case Auth::hex:
        return "u=" + url_encode(g_cfg.user) + "&p=enc:" +
               hex((const unsigned char*)g_cfg.password.data(), g_cfg.password.size());
    default:
        return "u=" + url_encode(g_cfg.user) + "&t=" + g_token + "&s=" + g_salt;
    }
}

// The server's address for an API call, with the credentials.
std::string url_for(const char* call, const std::string& params = {})
{
    std::string u = g_cfg.server + "/rest/" + call + ".view?" + auth_params() + "&v=1.16.1&c=gta6-custom-radio&f=json";
    if (!params.empty()) u += "&" + params;
    return u;
}

// A server on this PC or the home network: often reached by https with a self-made certificate there,
// so for https to such an address the certificate isn't checked.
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
    HINTERNET ses = WinHttpOpen(L"GTA6CustomRadio-Subsonic/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!ses) ses = WinHttpOpen(L"GTA6CustomRadio-Subsonic/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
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
        if (WinHttpSendRequest(req, L"Accept: application/json, */*\r\n", (DWORD)-1L, nullptr, 0, 0, 0) &&
            WinHttpReceiveResponse(req, nullptr)) {
            DWORD sz = sizeof status;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            if (status == 200) {
                FILE* f = nullptr;
                if (!file.empty() && !(f = _wfopen(file.c_str(), L"wb"))) status = 0;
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
                    if (!ok) DeleteFileW(file.c_str());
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

// A string or a number in the JSON, as text (ids are text on most servers, numbers on some).
std::string text(const Json& j, const char* k)
{
    const Json* v = j.get(k);
    if (!v) return {};
    if (v->kind == Json::Str) return v->str;
    if (v->kind == Json::Num) { char b[32]; snprintf(b, sizeof b, "%.0f", v->num); return b; }
    return {};
}

// A list in an answer: an array, or (older servers, for a list of one) the single object itself.
std::vector<const Json*> items(const Json* parent, const char* key)
{
    std::vector<const Json*> out;
    const Json* v = parent ? parent->get(key) : nullptr;
    if (!v) return out;
    if (v->kind == Json::Obj) out.push_back(v);
    else if (v->kind == Json::Arr)
        for (const Json& e : v->arr)
            if (e.kind == Json::Obj) out.push_back(&e);
    return out;
}

struct Answer {
    Json root;
    const Json* resp = nullptr;   // "subsonic-response", when status is "ok"
    unsigned long http = 0;
    int code = 0;                 // the server's error code (0 = none)
    std::string message;
};

// Call the API: true with a.resp set when the server answered "ok".
bool call(const char* name, const std::string& params, Answer& a)
{
    std::string body;
    a.http = http_get(url_for(name, params), &body);
    if (a.http != 200) return false;
    JsonParser ps{body.data(), body.data() + body.size()};
    if (!ps.value(a.root) || a.root.kind != Json::Obj) { a.message = "the answer isn't Subsonic JSON"; return false; }
    const Json* r = a.root.get("subsonic-response");
    if (!r || r->kind != Json::Obj) { a.message = "the answer isn't Subsonic JSON"; return false; }
    if (r->s("status") != "ok") {
        if (const Json* e = r->get("error"); e && e->kind == Json::Obj) {
            a.code = (int)e->n("code");
            a.message = e->s("message");
        }
        return false;
    }
    a.resp = r;
    return true;
}

// What a player should hear about the connection, in a few words (under g_mu); see subsonic_status.
std::string g_status;
unsigned g_status_n = 0;
void set_status(std::string s)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (s == g_status) return;
    g_status = std::move(s);
    ++g_status_n;
}

bool reach_server(bool first)
{
    Answer a;
    if (call("ping", {}, a)) return true;
    if (a.code == 41 && g_auth == Auth::token) {
        // The account can't be checked by token (e.g. LDAP): send the password itself, hex-encoded.
        L("subsonic: the server can't check a password token for this account; sending the password instead");
        g_auth = Auth::hex;
        Answer b;
        if (call("ping", {}, b)) return true;
        a = std::move(b);
    }
    set_status(a.code == 40   ? "Subsonic: wrong user name or password (subsonic.txt)"
               : a.code == 42 ? "Subsonic: the server takes no API keys; use user and password"
               : a.code == 44 ? "Subsonic: the server refused the API key (subsonic.txt)"
               : a.code       ? "Subsonic: the server answered an error; see radio.log"
               : a.http       ? "Subsonic: no Subsonic server at that address (subsonic.txt)"
                              : "Subsonic: can't reach the server; is it running?");
    if (!first) return false;
    if (a.code == 40)
        L("subsonic: the server refused the user name or password (error 40): check user= and password= in subsonic.txt");
    else if (a.code == 42 && g_auth == Auth::key)
        L("subsonic: the server doesn't take API keys (error 42): use user= and password= in subsonic.txt instead");
    else if (a.code == 44)
        L("subsonic: the server refused the API key (error 44): check apikey= in subsonic.txt");
    else if (a.code)
        L("subsonic: the server answered error %d (%s); trying again every 30 s", a.code, a.message.c_str());
    else if (a.http == 200)
        L("subsonic: %s at %s (is the address right? it may need the path the server is under); trying again every 30 s",
          a.message.c_str(), g_cfg.server.c_str());
    else if (a.http)
        L("subsonic: the server answered HTTP %lu; trying again every 30 s", a.http);
    else
        L("subsonic: can't reach the server at %s (is it running? is the address right?); trying again every 30 s",
          g_cfg.server.c_str());
    return false;
}

}   // namespace

std::string subsonic_extension_for(std::string suffix, std::string content_type, int channels)
{
    if (channels > 2) return "";   // surround: the server mixes it to stereo MP3
    suffix = lower(suffix);
    content_type = lower(content_type);
    if (suffix == "mp3") return ".mp3";
    if (suffix == "flac") return ".flac";
    if (suffix == "ogg" || suffix == "oga") return content_type.find("opus") == std::string::npos ? ".ogg" : "";
    if (suffix == "wav") return ".wav";
    if (suffix == "m4a" || suffix == "mp4" || suffix == "m4b" || suffix == "alac") return ".m4a";
    if (suffix == "aac") return ".aac";
    if (suffix == "wma") return ".wma";
    return "";
}

std::string subsonic_sniff(const unsigned char* p, size_t n)
{
    if (n >= 4 && !memcmp(p, "fLaC", 4)) return ".flac";
    if (n >= 3 && !memcmp(p, "ID3", 3)) return ".mp3";
    if (n >= 36 && !memcmp(p, "OggS", 4)) return memcmp(p + 28, "OpusHead", 8) ? ".ogg" : "";
    if (n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVE", 4)) return ".wav";
    if (n >= 8 && !memcmp(p + 4, "ftyp", 4)) return ".m4a";
    if (n >= 4 && p[0] == 0x30 && p[1] == 0x26 && p[2] == 0xB2 && p[3] == 0x75) return ".wma";
    if (n >= 2 && p[0] == 0xFF && (p[1] & 0xE0) == 0xE0)   // an MPEG audio frame: layer bits 00 = AAC (ADTS)
        return (p[1] & 0x06) == 0 ? ".aac" : ".mp3";
    return "";
}

namespace {

// Songs from a list of song entries (a playlist's, the starred ones, a page of the library).
std::vector<YtTrack> tracks_from(const std::vector<const Json*>& songs)
{
    std::vector<YtTrack> out;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const Json* m : songs) {
        if (const Json* v = m->get("isVideo"); v && v->kind == Json::Bool && v->num) continue;
        const std::string sid = text(*m, "id");
        if (sid.empty()) continue;
        Info info;
        info.sid = sid;
        info.ext = subsonic_extension_for(m->s("suffix"), m->s("contentType"), (int)m->n("channelCount"));
        YtTrack t;
        t.id = "sub:" + sid;
        t.title = m->s("title");
        t.artist = m->s("artist");
        t.duration = m->n("duration");   // seconds
        info.title = t.artist.empty() ? t.title : t.artist + " - " + t.title;
        info.cover = text(*m, "coverArt");
        g_info[t.id] = std::move(info);
        out.push_back(std::move(t));
    }
    return out;
}

constexpr size_t kMaxLibrary = 50000;

std::vector<YtTrack> library_by_albums()
{
    std::vector<YtTrack> all;
    for (int offset = 0; !g_quit && all.size() < kMaxLibrary; offset += 500) {
        Answer a;
        if (!call("getAlbumList2", "type=alphabeticalByName&size=500&offset=" + std::to_string(offset), a)) {
            L("subsonic: couldn't read the album list (%s)", a.message.empty() ? "no answer" : a.message.c_str());
            break;
        }
        const auto albums = items(a.resp->get("albumList2"), "album");
        for (const Json* al : albums) {
            if (g_quit) break;
            Answer b;
            if (!call("getAlbum", "id=" + url_encode(text(*al, "id")), b)) continue;
            auto t = tracks_from(items(b.resp->get("album"), "song"));
            all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
        }
        if (albums.size() < 500) break;
    }
    return all;
}

std::vector<YtTrack> library_tracks()
{
    std::vector<YtTrack> all;
    for (int offset = 0; !g_quit && all.size() < kMaxLibrary; offset += 500) {
        Answer a;
        if (!call("search3", "query=&artistCount=0&albumCount=0&songCount=500&songOffset=" + std::to_string(offset), a))
            break;
        auto t = tracks_from(items(a.resp->get("searchResult3"), "song"));
        const size_t n = t.size();
        all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
        if (n < 500) break;
    }
    if (all.empty() && !g_quit) {
        L("subsonic: the server doesn't list every song through search; reading the library album by album");
        all = library_by_albums();
    }
    L("subsonic: library: %zu song(s)", all.size());
    return all;
}

std::vector<YtTrack> starred_tracks()
{
    Answer a;
    if (!call("getStarred2", {}, a)) {
        L("subsonic: couldn't read the starred songs (%s)", a.message.empty() ? "no answer" : a.message.c_str());
        return {};
    }
    auto t = tracks_from(items(a.resp->get("starred2"), "song"));
    L("subsonic: starred: %zu song(s)", t.size());
    return t;
}

// Songs from the albums of one of the server's album lists (newest, frequent, recent, highest).
std::vector<YtTrack> album_list_tracks(const std::string& type, int albums)
{
    std::vector<YtTrack> all;
    Answer a;
    if (!call("getAlbumList2", "type=" + type + "&size=" + std::to_string(albums), a)) return all;
    for (const Json* al : items(a.resp->get("albumList2"), "album")) {
        if (g_quit) break;
        Answer b;
        if (!call("getAlbum", "id=" + url_encode(text(*al, "id")), b)) continue;
        auto t = tracks_from(items(b.resp->get("album"), "song"));
        all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
    }
    return all;
}

std::vector<YtTrack> genre_tracks(const std::string& genre)
{
    std::vector<YtTrack> all;
    for (int offset = 0; !g_quit && all.size() < 5000; offset += 500) {
        Answer a;
        if (!call("getSongsByGenre", "genre=" + url_encode(genre) + "&count=500&offset=" + std::to_string(offset), a)) break;
        auto t = tracks_from(items(a.resp->get("songsByGenre"), "song"));
        const size_t n = t.size();
        all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
        if (n < 500) break;
    }
    return all;
}

// An artist's radio: songs like theirs (the server's similar songs, which need it to know about
// similar artists, e.g. through Last.fm), else their own songs.
std::vector<YtTrack> artist_tracks(const std::string& name)
{
    Answer a;
    if (!call("search3", "query=" + url_encode(name) + "&artistCount=5&albumCount=0&songCount=0", a)) return {};
    std::string id;
    for (const Json* ar : items(a.resp->get("searchResult3"), "artist"))
        if (lower(ar->s("name")) == lower(name) || id.empty()) id = text(*ar, "id");
    if (id.empty()) {
        L("subsonic: no artist named '%s' on the server", name.c_str());
        return {};
    }
    std::vector<YtTrack> all;
    Answer s;
    if (call("getSimilarSongs2", "id=" + url_encode(id) + "&count=200", s))
        all = tracks_from(items(s.resp->get("similarSongs2"), "song"));
    if (all.size() < 20) {
        Answer b;
        if (call("getArtist", "id=" + url_encode(id), b))
            for (const Json* al : items(b.resp->get("artist"), "album")) {
                if (g_quit) break;
                Answer c;
                if (!call("getAlbum", "id=" + url_encode(text(*al, "id")), c)) continue;
                auto t = tracks_from(items(c.resp->get("album"), "song"));
                all.insert(all.end(), std::make_move_iterator(t.begin()), std::make_move_iterator(t.end()));
            }
    }
    return all;
}

// The songs of a source line that isn't a playlist (library and starred aside); false = not one.
bool special_tracks(const std::string& body, std::vector<YtTrack>& out)
{
    const std::string l = lower(body);
    if (!known_kind(body)) return false;
    if (l == "random") {
        Answer a;
        if (call("getRandomSongs", "size=500", a)) out = tracks_from(items(a.resp->get("randomSongs"), "song"));
    } else if (l == "newest" || l == "frequent" || l == "recent" || l == "highest") {
        out = album_list_tracks(l, 60);
    } else if (l.rfind("genre:", 0) == 0) {
        out = genre_tracks(trim_copy(body.substr(6)));
    } else if (l.rfind("artist:", 0) == 0) {
        out = artist_tracks(trim_copy(body.substr(7)));
    } else {
        return false;
    }
    return true;
}

struct Playlist { std::string name, key; };
std::map<std::string, std::string> g_covers;   // playlist key -> its cover art id (under g_mu)

std::vector<Playlist> playlists()
{
    std::vector<Playlist> out;
    Answer a;
    if (!call("getPlaylists", {}, a)) return out;
    for (const Json* p : items(a.resp->get("playlists"), "playlist")) {
        if (text(*p, "id").empty()) continue;
        out.push_back({p->s("name"), text(*p, "id")});
        if (const std::string art = text(*p, "coverArt"); !art.empty()) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_covers[out.back().key] = art;
        }
    }
    return out;
}

std::vector<YtTrack> playlist_tracks(const Playlist& p)
{
    Answer a;
    if (!call("getPlaylist", "id=" + url_encode(p.key), a)) return {};
    return tracks_from(items(a.resp->get("playlist"), "entry"));
}

void lister(std::vector<std::string> wanted, std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list)
{
    for (bool first = true; !reach_server(first); first = false)
        for (int i = 0; i < 300 && !g_quit; ++i) Sleep(100);
    if (g_quit) return;
    L("subsonic: connected to %s", g_cfg.server.c_str());
    size_t songs = 0, sources = 0;
    auto counted = [&](int i, std::string name, std::vector<YtTrack> t, std::string key) {
        if (!t.empty()) { ++sources; songs += t.size(); }
        on_list(i, std::move(name), std::move(t), std::move(key));
    };
    std::vector<Playlist> lists;
    bool have_lists = false;
    std::set<std::string> named;   // playlists asked for by name: "*" leaves them out
    for (const auto& w : wanted)
        if (w != "*" && lower(w) != "library" && lower(w) != "starred") named.insert(lower(w));
    for (size_t i = 0; i < wanted.size() && !g_quit; ++i) {
        const std::string& w = wanted[i];
        if (std::vector<YtTrack> t; special_tracks(subsonic_source_body(w), t)) {
            L("subsonic: %s: %zu song(s)", subsonic_source_name(w).c_str(), t.size());
            counted((int)i, w, std::move(t), lower(subsonic_source_body(w)));
            continue;
        }
        if (lower(subsonic_source_body(w)) == "library") {
            counted((int)i, w, library_tracks(), "library");
            continue;
        }
        if (lower(subsonic_source_body(w)) == "starred") {
            counted((int)i, w, starred_tracks(), "starred");
            continue;
        }
        if (!have_lists) {
            lists = playlists();
            have_lists = true;
            L("subsonic: %zu playlist(s) on the server", lists.size());
        }
        if (w == "*") {
            for (const Playlist& p : lists) {
                if (named.count(lower(p.name)) || g_quit) continue;
                auto t = playlist_tracks(p);
                L("subsonic: playlist '%s': %zu song(s)", p.name.c_str(), t.size());
                if (!t.empty()) counted(-1, p.name, std::move(t), p.key);
            }
            continue;
        }
        const auto it = std::find_if(lists.begin(), lists.end(), [&](const Playlist& p) { return lower(p.name) == lower(w); });
        if (it == lists.end()) {
            L("subsonic: there's no playlist named '%s' on the server", w.c_str());
            counted((int)i, w, {}, {});
            continue;
        }
        auto t = playlist_tracks(*it);
        L("subsonic: playlist '%s': %zu song(s)", it->name.c_str(), t.size());
        counted((int)i, w, std::move(t), it->key);
    }
    set_status(sources ? "Subsonic: connected, " + std::to_string(sources) + (sources == 1 ? " source, " : " sources, ") +
                             std::to_string(songs) + " songs"
                       : "Subsonic: connected, but no music found; see radio.log");
}

// ---- song cache -----------------------------------------------------------------------------
// A song's file name: its server id, with anything but letters, digits, '-' and '_' spelled out, so
// that no id can leave the cache folder or look like an extension.
std::wstring cache_base(const std::string& id)
{
    std::string name;
    char b[4];
    for (unsigned char c : id.substr(4)) {   // "sub:xyz" -> xyz
        if (isalnum(c) || c == '-' || c == '_') name += (char)c;
        else { snprintf(b, sizeof b, "~%02x", c); name += b; }
    }
    if (name.size() > 120) {
        uint64_t h = 14695981039346656037ull;
        for (unsigned char c : id) { h ^= c; h *= 1099511628211ull; }
        char hb[24];
        snprintf(hb, sizeof hb, "h%016llx", (unsigned long long)h);
        name = hb;
    }
    return g_cache + L"\\" + widen(name);
}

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

// Download one way (the file as it is, or converted to MP3) into the cache. The kind of file is read
// from its first bytes: the server's suffix can be wrong, and a server that can't convert sends the file
// as it is. Returns the extension it was kept as; empty = not audio the mod plays (why, in *why).
std::string download(const std::string& id, const Info& info, bool convert, unsigned long& http, std::string& why)
{
    const std::wstring tmp = cache_base(id) + L".download";
    http = http_get(url_for("stream", "id=" + url_encode(info.sid) +
                                          (convert ? "&format=mp3&maxBitRate=320" : "&format=raw")),
                    nullptr, tmp);
    if (http != 200) return "";
    unsigned char head[64] = {};
    size_t n = 0;
    std::string start;
    if (FILE* f = _wfopen(tmp.c_str(), L"rb")) {
        n = fread(head, 1, sizeof head, f);
        if (n && (head[0] == '{' || head[0] == '<')) {   // an error answer instead of a song
            char b[1024];
            fseek(f, 0, SEEK_SET);
            start.assign(b, fread(b, 1, sizeof b, f));
        }
        fclose(f);
    }
    const std::string ext = subsonic_sniff(head, n);
    if (ext.empty()) {
        DeleteFileW(tmp.c_str());
        if (!start.empty()) {
            JsonParser ps{start.data(), start.data() + start.size()};
            Json r;
            const Json* e = nullptr;
            if (ps.value(r) && (e = r.get("subsonic-response")) && (e = e->get("error"))) why = e->s("message");
            else why = "the server sent an error instead of the song";
        } else {
            why = n ? "a format the mod can't play" : "an empty file";
        }
        return "";
    }
    if (!MoveFileExW(tmp.c_str(), (cache_base(id) + widen(ext)).c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        why = "couldn't write to the cache";
        return "";
    }
    return ext;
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
        if (subsonic_cached(id, have) || info.sid.empty()) continue;
        const ULONGLONG t0 = GetTickCount64();
        unsigned long st = 0;
        std::string why;
        bool converted = info.ext.empty();
        std::string ext = download(id, info, converted, st, why);
        if (ext.empty() && !converted && !g_quit) {   // the file as it is didn't work out: have it converted
            converted = true;
            ext = download(id, info, true, st, why);
        }
        if (!ext.empty()) {
            L("subsonic: got %s (%s%s, %.1f s)", info.title.c_str(), ext.c_str() + 1, converted ? ", converted" : "",
              (GetTickCount64() - t0) / 1000.0);
            prune_cache();
        } else if (!g_quit) {
            if (st == 200)
                L("subsonic: couldn't get %s from the server (%s)", info.title.c_str(), why.c_str());
            else
                L("subsonic: couldn't get %s from the server (HTTP %lu)", info.title.c_str(), st);
            std::lock_guard<std::mutex> lk(g_mu);
            g_failed.insert(id);
        }
    }
}

} // namespace

namespace {
// Tells the server what plays (its "now playing" list) and what was played (play counts, "recently
// played", and Last.fm / ListenBrainz when the server passes plays on).
void scrobbler()
{
    bool told = false;
    for (;;) {
        Scrobble s;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_quit || !g_scrobbles.empty(); });
            if (g_quit) return;
            s = g_scrobbles.front();
            g_scrobbles.pop_front();
        }
        Answer a;
        const bool ok = call("scrobble", "id=" + url_encode(s.sid) + "&time=" + std::to_string(s.time_ms) +
                                         "&submission=" + (s.played ? "true" : "false"), a);
        if (!ok && !told) {
            L("subsonic: the server didn't take a play (HTTP %lu%s%s); plays aren't recorded on it", a.http,
              a.message.empty() ? "" : ": ", a.message.c_str());
            told = true;
        } else if (ok && s.played && !told) {
            L("subsonic: plays are recorded on the server");
            told = true;
        }
    }
}
} // namespace

void subsonic_scrobble(const std::string& id, unsigned long long time_ms, bool played)
{
    if (!subsonic_track(id) || g_cfg.server.empty()) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_quit || !g_scrobbler.joinable() || g_scrobbles.size() > 50) return;
        g_scrobbles.push_back({id.substr(4), time_ms, played});
    }
    g_cv.notify_all();
}

void subsonic_start(LogFn log, const SubsonicConfig& cfg, std::vector<std::string> wanted,
                    std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list)
{
    g_log = log;
    g_cfg = cfg;
    while (!g_cfg.server.empty() && g_cfg.server.back() == '/') g_cfg.server.pop_back();
    if (g_cfg.server.size() >= 5 && lower(g_cfg.server.substr(g_cfg.server.size() - 5)) == "/rest")
        g_cfg.server.resize(g_cfg.server.size() - 5);   // the API's own folder: added to each call
    if (g_cfg.server.find("://") == std::string::npos) g_cfg.server = "http://" + g_cfg.server;
    if (!g_cfg.api_key.empty()) {
        g_auth = Auth::key;
    } else {
        g_auth = Auth::token;
        unsigned char r[8] = {};
        BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        g_salt = hex(r, sizeof r);
        g_token = md5_hex(g_cfg.password + g_salt);
        if (g_token.empty()) g_auth = Auth::hex;
    }
    CreateDirectoryW((cfg.dir + L"\\cache").c_str(), nullptr);
    g_cache = cfg.dir + L"\\cache\\subsonic";
    CreateDirectoryW(g_cache.c_str(), nullptr);
    g_quit = false;
    L("subsonic: server %s, %zu source(s) asked for in subsonic.txt", g_cfg.server.c_str(), wanted.size());
    g_loader = std::thread(loader);
    g_lister = std::thread(lister, std::move(wanted), std::move(on_list));
    if (cfg.scrobble) g_scrobbler = std::thread(scrobbler);
}

void subsonic_stop()
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_quit = true;
    }
    g_cv.notify_all();
    if (g_lister.joinable()) g_lister.join();
    if (g_loader.joinable()) g_loader.join();
    if (g_scrobbler.joinable()) g_scrobbler.join();
}

std::string subsonic_source_body(const std::string& line)
{
    const size_t eq = line.find('=');
    if (eq != std::string::npos) {
        const std::string right = trim_copy(line.substr(eq + 1));
        if (known_kind(right)) return right;
    }
    return trim_copy(line);
}

std::string subsonic_source_name(const std::string& line)
{
    const size_t eq = line.find('=');
    if (eq != std::string::npos && known_kind(trim_copy(line.substr(eq + 1)))) {
        const std::string left = trim_copy(line.substr(0, eq));
        if (!left.empty()) return left;
    }
    const std::string body = subsonic_source_body(line);
    const std::string l = lower(body);
    if (l == "library") return "Subsonic Library";
    if (l == "starred") return "Starred";
    if (l == "random") return "Random Mix";
    if (l == "newest") return "Newest Albums";
    if (l == "frequent") return "Most Played";
    if (l == "recent") return "Recently Played";
    if (l == "highest") return "Top Rated";
    if (known_kind(body) && l.rfind("genre:", 0) == 0) return trim_copy(body.substr(6));
    if (known_kind(body) && l.rfind("artist:", 0) == 0) return trim_copy(body.substr(7)) + " Radio";
    return body;
}

bool subsonic_cover(const std::string& key, const std::wstring& file)
{
    std::string art;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const auto it = g_covers.find(key);
        if (it == g_covers.end()) return false;
        art = it->second;
    }
    if (g_cfg.server.empty() || g_quit) return false;
    return http_get(url_for("getCoverArt", "id=" + url_encode(art) + "&size=256"), nullptr, file) == 200;
}

std::string subsonic_song_art(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_info.find(id);
    return it == g_info.end() ? std::string() : it->second.cover;
}

bool subsonic_art(const std::string& art, const std::wstring& file)
{
    if (art.empty() || g_cfg.server.empty() || g_quit) return false;
    return http_get(url_for("getCoverArt", "id=" + url_encode(art) + "&size=300"), nullptr, file) == 200;
}

std::string subsonic_status(unsigned& n)
{
    std::lock_guard<std::mutex> lk(g_mu);
    n = g_status_n;
    return g_status;
}

bool subsonic_cached(const std::string& id, std::wstring& path)
{
    if (!subsonic_track(id) || g_cache.empty()) return false;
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

bool subsonic_downloading(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_loading == id || std::find(g_queue.begin(), g_queue.end(), id) != g_queue.end();
}

bool subsonic_failed(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_failed.count(id) != 0;
}

void subsonic_prefetch(const std::vector<std::string>& ids)
{
    // Only what's asked for now (the playing song and the next): songs skipped past meanwhile drop out.
    std::lock_guard<std::mutex> lk(g_mu);
    std::deque<std::string> q;
    if (!g_queue.empty() && g_queue.front() == g_now) q.push_back(g_now);
    for (const auto& id : ids)
        if (subsonic_track(id) && !g_failed.count(id) && id != g_loading && std::find(q.begin(), q.end(), id) == q.end())
            q.push_back(id);
    g_queue.swap(q);
    g_cv.notify_all();
}

void subsonic_fetch_now(const std::string& id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (!subsonic_track(id) || id == g_loading) return;
    g_failed.erase(id);   // asked for again: try once more
    g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
    g_queue.push_front(id);
    g_now = id;
    g_cv.notify_all();
}

} // namespace fm
