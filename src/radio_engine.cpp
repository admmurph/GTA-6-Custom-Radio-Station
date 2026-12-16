// radio_engine.cpp  --  GTA6 Custom Radio: decoding + playback thread.
//
// PS5 -> PC changes: the PS5 build decoded in a separate payload and pushed PCM over UDP
// to a ShellUI audio stub. Here the plugin already lives in the game process, so it simply
// opens a waveOut device at the source's own sample rate (no resampler needed) and plays.
// Streams use WinHTTP, so both http:// and https:// station URLs work.

#include "radio_engine.hpp"
#include "plex.hpp"
#include "subsonic.hpp"
#include "tags.hpp"
#include "spotify.hpp"
#include "game_audio.hpp"
#include "spotify_capture.hpp"
#include "level.hpp"
#include "mf_audio.hpp"
#include "loudness.hpp"
#include "shell_tags.hpp"
#include "share_open.h"

#include <windows.h>
#include <mmsystem.h>
#include <winhttp.h>
#include <objbase.h>

#include <algorithm>
#include <functional>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <unordered_map>

extern "C" {
#include "../third_party/dr_flac.h"
#include "../third_party/dr_mp3.h"
#include "../third_party/dr_wav.h"
}
#define STB_VORBIS_HEADER_ONLY
#include "../third_party/stb_vorbis.c"

namespace fm {
namespace {

// Volume 0-100 -> gain (issue #21). 100 is as loud as a song gets cleanly through the game (the music_boost
// limiter barely works there), about 90 matches the game's own stations, and each halving of the number is
// about 10 dB. Up to 70 it's within 1-2 dB of the old curve (volume / 100) squared.
float volume_gain(int volume)
{
    const float v = std::clamp(volume, 0, 100) / 100.0f;
    return 0.79f * std::pow(v, 1.66f);
}


std::string narrow(const std::wstring& w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string& s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring lower(std::wstring s)
{
    for (auto& c : s)
        c = (wchar_t)towlower(c);
    return s;
}

// ------------------------------------------------------------------------------------------
// Sources
// ------------------------------------------------------------------------------------------
struct Source {
    virtual ~Source() = default;
    unsigned channels = 0;
    unsigned rate = 0;
    std::string title;          // now-playing text (stream metadata or file name)
    std::string song;           // title alone (tag title, or the file name)
    std::string artist;         // artist tag; empty when unknown
    std::string track_id;       // id on its server or YouTube; empty for files and streams
    std::wstring file_path;     // the file it plays from (empty for streams)
    bool title_changed = false;
    // Returns frames written (interleaved s16). 0 = end of source / error.
    virtual size_t read(int16_t* out, size_t frames) = 0;
    // Jump to a PCM frame (local files only). Length in frames, 0 = unknown.
    virtual bool seek(uint64_t) { return false; }
    virtual uint64_t length() { return 0; }
    // True while the sound hasn't started yet (a YouTube song downloading): don't wait in read().
    virtual bool waiting() { return false; }
    std::string level_key;      // for evening out loudness (level.hpp); empty = not leveled (streams)
    TrackTags tags;             // a file's tags (ReplayGain values)
    bool has_tags = false;
};

struct Mp3File : Source {
    drmp3 mp3{};
    bool ok = false;
    explicit Mp3File(const std::wstring& p)
    {
        ok = drmp3_init_file_w(&mp3, p.c_str(), nullptr) != 0;
        if (ok) { channels = mp3.channels; rate = mp3.sampleRate; }
    }
    ~Mp3File() override { if (ok) drmp3_uninit(&mp3); }
    size_t read(int16_t* o, size_t f) override { return ok ? (size_t)drmp3_read_pcm_frames_s16(&mp3, f, o) : 0; }
    std::vector<drmp3_seek_point> points;
    uint64_t len = 0;
    bool indexed = false;
    void index()
    {
        // Built on first seek: lets later jumps go straight to the right spot instead of decoding from the start.
        if (indexed || !ok) return;
        indexed = true;
        const drmp3_uint64 cur = mp3.currentPCMFrame;
        len = drmp3_get_pcm_frame_count(&mp3);
        points.resize(1024);
        drmp3_uint32 n = (drmp3_uint32)points.size();
        if (drmp3_calculate_seek_points(&mp3, &n, points.data())) {
            points.resize(n);
            drmp3_bind_seek_table(&mp3, n, points.data());
        }
        drmp3_seek_to_pcm_frame(&mp3, cur);
    }
    bool seek(uint64_t f) override { index(); return ok && drmp3_seek_to_pcm_frame(&mp3, f); }
    uint64_t length() override { index(); return len; }
};

struct FlacFile : Source {
    drflac* fl = nullptr;
    explicit FlacFile(const std::wstring& p)
    {
        fl = drflac_open_file_w(p.c_str(), nullptr);
        if (fl) { channels = fl->channels; rate = fl->sampleRate; }
    }
    ~FlacFile() override { if (fl) drflac_close(fl); }
    size_t read(int16_t* o, size_t f) override { return fl ? (size_t)drflac_read_pcm_frames_s16(fl, f, o) : 0; }
    bool seek(uint64_t f) override { return fl && drflac_seek_to_pcm_frame(fl, f); }
    uint64_t length() override { return fl ? fl->totalPCMFrameCount : 0; }
};

struct WavFile : Source {
    drwav wav{};
    bool ok = false;
    explicit WavFile(const std::wstring& p)
    {
        ok = drwav_init_file_w(&wav, p.c_str(), nullptr) != 0;
        if (ok) { channels = wav.channels; rate = wav.sampleRate; }
    }
    ~WavFile() override { if (ok) drwav_uninit(&wav); }
    size_t read(int16_t* o, size_t f) override { return ok ? (size_t)drwav_read_pcm_frames_s16(&wav, f, o) : 0; }
    bool seek(uint64_t f) override { return ok && drwav_seek_to_pcm_frame(&wav, f); }
    uint64_t length() override { return ok ? wav.totalPCMFrameCount : 0; }
};

struct OggFile : Source {
    stb_vorbis* v = nullptr;
    explicit OggFile(const std::wstring& p)
    {
        FILE* fp = fm_wfopen_shared(p.c_str());   // can still be deleted while it plays
        if (!fp)
            return;
        int err = 0;
        v = stb_vorbis_open_file(fp, 1, &err, nullptr);   // closes fp on stb_vorbis_close
        if (!v) { fclose(fp); return; }
        const stb_vorbis_info info = stb_vorbis_get_info(v);
        channels = (unsigned)info.channels;
        rate = info.sample_rate;
    }
    ~OggFile() override { if (v) stb_vorbis_close(v); }
    bool seek(uint64_t f) override { return v && stb_vorbis_seek(v, (unsigned)f); }
    uint64_t length() override { return v ? stb_vorbis_stream_length_in_samples(v) : 0; }
    size_t read(int16_t* o, size_t f) override
    {
        if (!v) return 0;
        return (size_t)stb_vorbis_get_samples_short_interleaved(v, (int)channels, o, (int)(f * channels));
    }
};

// MP4 / M4A / AAC / WMA: decoded by Windows (Media Foundation, mf_audio.cpp).
struct Mp4File : Source {
    MfAudioFile mf;
    bool ok = false;
    explicit Mp4File(const std::wstring& p)
    {
        ok = mf.open(p);
        if (ok) { channels = mf.channels(); rate = mf.rate(); }
    }
    size_t read(int16_t* o, size_t f) override { return ok ? mf.read(o, f) : 0; }
    bool seek(uint64_t f) override { return ok && mf.seek(f); }
    uint64_t length() override { return ok ? mf.length() : 0; }
};

// A YouTube song: ffmpeg decodes the cached file, or what yt-dlp downloads, to 48 kHz stereo.
// A song the cache is downloading right now waits for that download instead of starting a second one
// next to it (two downloads of the same song at once only make both slower).
struct YtSource : Source {
    PcmProcess proc;
    std::string id, input;
    bool is_page = false;
    bool background = false;   // measuring, not playing
    bool await = false;        // waiting for the cache's download of this song
    unsigned long long await_ms = 0;
    double duration = 0;
    bool ok = false;
    uint64_t pos = 0;    // frames given out (or skipped) so far
    uint64_t skip = 0;   // frames still to skip (a jump ahead while the song downloads)
    YtSource(std::string vid, std::string in, bool page, double dur, bool bg=false)
        : id(std::move(vid)), input(std::move(in)), is_page(page), background(bg), duration(dur)
    {
        channels = 2;
        rate = 48000;
        yt_pin_cache(id,true); // pin before looking up the file, also across seeks
        if (!background) {
            std::wstring path;
            if (yt_cached(id,path)) { input=narrow(path); is_page=false; }
            else if (yt_downloading(id)) await=true;
        }
        if (await) {
            ok = true;
            await_ms = GetTickCount64();
        } else {
            ok = proc.start(input, 0, is_page, background);
        }
    }
    ~YtSource() override { proc.stop(); yt_pin_cache(id,false); }
    size_t read(int16_t* o, size_t f) override
    {
        const size_t n = ok && !await ? proc.read(o, f) : 0;
        pos += n;
        return n;
    }
    bool seek(uint64_t f) override
    {
        if (await) {   // starts there once the download is done
            pos = f;
            return true;
        }
        // Downloaded meanwhile: jump inside the file (at once).
        std::wstring cached;
        if (is_page && yt_cached(id, cached)) {
            input = narrow(cached);
            is_page = false;
        }
        // Still downloading: a jump ahead skips the sound as it arrives (much faster than starting
        // the download again). A jump back starts it again from there.
        if (is_page && f >= pos) {
            skip = f - pos;
            pos = f;
            return true;
        }
        skip = 0;
        ok = proc.start(input, (double)f / rate, is_page, background);
        pos = f;
        return ok;
    }
    uint64_t length() override { return (uint64_t)(duration * rate); }
    bool waiting() override
    {
        if (!ok) return false;
        if (await) {
            std::wstring cached;
            if (yt_cached(id, cached)) {
                input = narrow(cached);
                is_page = false;
            } else if (yt_downloading(id) && GetTickCount64() - await_ms < 30000) {
                return true;
            } else {   // the download stopped (or takes too long): stream it instead
                input = "https://www.youtube.com/watch?v=" + id;
                is_page = true;
            }
            await = false;
            ok = proc.start(input, (double)pos / rate, is_page, background);
            if (!ok) return false;
        }
        if (skip) {
            if (!proc.discard(skip)) skip = 0;   // ended: read() says so
            return skip > 0;
        }
        return !proc.ready();
    }
};

// A Plex or Subsonic song: downloaded from the server (the cache usually has it already: it's fetched
// while the song before it plays), then played like a local file. keep_waiting() false = you switched
// away meanwhile.
std::unique_ptr<Source> open_file(const std::wstring& path);   // below

bool server_track(const std::string& id) { return plex_track(id) || subsonic_track(id); }

std::unique_ptr<Source> open_server_song(const YtTrack& t, const std::function<bool()>& keep_waiting)
{
    const bool sub = subsonic_track(t.id);
    const auto cached = [&](std::wstring& p) { return sub ? subsonic_cached(t.id, p) : plex_cached(t.id, p); };
    const auto fetch_now = [&] { sub ? subsonic_fetch_now(t.id) : plex_fetch_now(t.id); };
    std::wstring path;
    if (!cached(path)) {
        fetch_now();
        const unsigned long long t0 = GetTickCount64();
        while (!cached(path)) {
            if (!keep_waiting() || (sub ? subsonic_failed(t.id) : plex_failed(t.id)) || GetTickCount64() - t0 > 120000)
                return nullptr;
            if (!(sub ? subsonic_downloading(t.id) : plex_downloading(t.id))) fetch_now();
            Sleep(50);
        }
    }
    auto s = open_file(path);
    if (!s) return nullptr;
    // The server's own song and artist names (what its apps show), not the file's tags.
    if (!t.title.empty()) {
        s->song = t.title;
        s->artist = t.artist;
        s->title = t.artist.empty() ? t.title : t.artist + " - " + t.title;
    }
    return s;
}

std::unique_ptr<Source> open_youtube(const YtTrack& t)
{
    auto s=std::make_unique<YtSource>(t.id,"https://www.youtube.com/watch?v="+t.id,true,t.duration);
    if (!s->ok) return nullptr;
    s->song = t.title;
    s->artist = t.artist;
    s->title = t.artist.empty() ? t.title : t.artist + " - " + t.title;
    s->title_changed = true;
    s->level_key = level_key_youtube(t.id);
    return s;
}

std::unique_ptr<Source> open_file(const std::wstring& path)
{
    const std::wstring l = lower(path);
    auto ends = [&](const wchar_t* e) { const size_t n = wcslen(e); return l.size() >= n && l.compare(l.size() - n, n, e) == 0; };
    std::unique_ptr<Source> s;
    if (ends(L".mp3")) s = std::make_unique<Mp3File>(path);
    else if (ends(L".flac")) s = std::make_unique<FlacFile>(path);
    else if (ends(L".wav")) s = std::make_unique<WavFile>(path);
    else if (ends(L".ogg")) s = std::make_unique<OggFile>(path);
    else if (ends(L".mp4") || ends(L".m4a") || ends(L".aac") || ends(L".wma")) s = std::make_unique<Mp4File>(path);
    const bool built_in = !dynamic_cast<Mp4File*>(s.get());
    if (!s || s->channels == 0 || s->channels > 2 || s->rate == 0)
        return nullptr;
    s->file_path = path;
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);
    // Title / artist from the file's tags; the file name when it has none.
    TrackTags tags;
    if (FILE* tf = _wfopen(path.c_str(), L"rb")) {
        read_tags(tf, tags);
        fclose(tf);
    }
    // WMA (and an M4A whose tags weren't found): the tags Windows reads (what Explorer shows).
    if (tags.title.empty() && tags.artist.empty() && !built_in) {
        double secs = 0;
        shell_tags(path, tags.title, tags.artist, secs);
    }
    s->title = format_track(tags, narrow(name));
    s->song = tags.title.empty() ? narrow(name) : tags.title;
    s->artist = tags.title.empty() ? std::string() : tags.artist;
    s->title_changed = true;
    s->level_key = level_key_file(path);
    s->tags = tags;
    s->has_tags = true;
    return s;
}

// ---- internet radio (WinHTTP, http + https, Shoutcast/Icecast ICY metadata) --------------
class HttpConn {
public:
    ~HttpConn() { close(); }

    void close()
    {
        if (req_) WinHttpCloseHandle(req_);
        if (con_) WinHttpCloseHandle(con_);
        if (ses_) WinHttpCloseHandle(ses_);
        req_ = con_ = ses_ = nullptr;
    }

    // Opens the URL and receives the response headers. Returns HTTP status (0 = failure).
    DWORD open(const std::wstring& url, LogFn log)
    {
        close();
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256] = {}, path[2048] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = 255;
        uc.lpszUrlPath = path; uc.dwUrlPathLength = 2047;
        wchar_t extra[2048] = {};
        uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2047;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
            log("custom-radio: bad station URL '%s'", narrow(url).c_str());
            return 0;
        }
        std::wstring full_path = std::wstring(path) + extra;
        if (full_path.empty()) full_path = L"/";

        ses_ = WinHttpOpen(L"GTA6-Custom-Radio/1.0 (VISE)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
        if (!ses_)
            ses_ = WinHttpOpen(L"GTA6-Custom-Radio/1.0 (VISE)", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0);
        if (!ses_) return 0;
        WinHttpSetTimeouts(ses_, 8000, 8000, 8000, 10000);
        con_ = WinHttpConnect(ses_, host, uc.nPort, 0);
        if (!con_) return 0;
        const DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
        req_ = WinHttpOpenRequest(con_, L"GET", full_path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!req_) return 0;
        const wchar_t* hdr = L"Icy-MetaData: 1\r\n";
        if (!WinHttpSendRequest(req_, hdr, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(req_, nullptr)) {
            log("custom-radio: connect failed for '%s' (error %lu)", narrow(url).c_str(), GetLastError());
            return 0;
        }
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(req_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &sz, WINHTTP_NO_HEADER_INDEX);
        return status;
    }

    std::wstring header(const wchar_t* name)
    {
        wchar_t buf[512] = {};
        DWORD sz = sizeof(buf);
        if (!WinHttpQueryHeaders(req_, WINHTTP_QUERY_CUSTOM, name, buf, &sz, WINHTTP_NO_HEADER_INDEX))
            return {};
        return buf;
    }

    std::wstring content_type()
    {
        wchar_t buf[256] = {};
        DWORD sz = sizeof(buf);
        if (!WinHttpQueryHeaders(req_, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX, buf, &sz,
                                 WINHTTP_NO_HEADER_INDEX))
            return {};
        return lower(buf);
    }

    // Blocking read of up to n bytes. 0 = closed/error.
    size_t read(void* dst, size_t n)
    {
        DWORD got = 0;
        if (!req_ || !WinHttpReadData(req_, dst, (DWORD)n, &got))
            return 0;
        return got;
    }

private:
    HINTERNET ses_ = nullptr, con_ = nullptr, req_ = nullptr;
};

struct Mp3Stream : Source {
    HttpConn http;
    drmp3 mp3{};
    bool ok = false;
    int metaint = 0;
    int until_meta = 0;
    const std::atomic<int>* gen = nullptr;
    int my_gen = 0;

    // Raw body bytes with ICY metadata blocks removed.
    size_t raw_read(uint8_t* out, size_t n)
    {
        size_t total = 0;
        while (total < n) {
            if (gen && gen->load() != my_gen)
                return total;   // station changed: let the decoder bail out
            if (metaint > 0 && until_meta == 0) {
                uint8_t len = 0;
                if (http.read(&len, 1) != 1) return total;
                const size_t mlen = (size_t)len * 16;
                std::string meta(mlen, '\0');
                size_t got = 0;
                while (got < mlen) {
                    const size_t r = http.read(meta.data() + got, mlen - got);
                    if (!r) return total;
                    got += r;
                }
                parse_meta(meta);
                until_meta = metaint;
                continue;
            }
            size_t want = n - total;
            if (metaint > 0 && want > (size_t)until_meta) want = (size_t)until_meta;
            const size_t r = http.read(out + total, want);
            if (!r) return total;
            total += r;
            if (metaint > 0) until_meta -= (int)r;
        }
        return total;
    }

    void parse_meta(const std::string& m)
    {
        const size_t a = m.find("StreamTitle='");
        if (a == std::string::npos) return;
        const size_t b = m.find("';", a + 13);
        std::string t = m.substr(a + 13, b == std::string::npos ? std::string::npos : b - (a + 13));
        if (!t.empty() && t != title) { title = t; title_changed = true; }
    }

    static size_t on_read(void* user, void* out, size_t n)
    {
        return static_cast<Mp3Stream*>(user)->raw_read(static_cast<uint8_t*>(out), n);
    }

    ~Mp3Stream() override { if (ok) drmp3_uninit(&mp3); }

    size_t read(int16_t* o, size_t f) override { return ok ? (size_t)drmp3_read_pcm_frames_s16(&mp3, f, o) : 0; }
};

// Pulls the first stream URL out of an .m3u / .pls playlist body.
std::string playlist_first_url(const std::string& body)
{
    size_t pos = 0;
    while (pos < body.size()) {
        size_t e = body.find_first_of("\r\n", pos);
        if (e == std::string::npos) e = body.size();
        std::string line = body.substr(pos, e - pos);
        pos = e + 1;
        const size_t eq = line.find('=');
        if (line.rfind("File", 0) == 0 && eq != std::string::npos) line = line.substr(eq + 1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.rfind("http://", 0) == 0 || line.rfind("https://", 0) == 0) return line;
    }
    return {};
}

std::unique_ptr<Source> open_stream(std::string url, LogFn log, const std::atomic<int>* gen, int my_gen)
{
    for (int hop = 0; hop < 2; ++hop) {
        auto s = std::make_unique<Mp3Stream>();
        const DWORD status = s->http.open(widen(url), log);
        if (status == 0) return nullptr;
        if (status >= 400) {
            log("custom-radio: station returned HTTP %lu: %s", status, url.c_str());
            return nullptr;
        }
        const std::wstring ct = s->http.content_type();
        const bool is_playlist = ct.find(L"mpegurl") != std::wstring::npos || ct.find(L"scpls") != std::wstring::npos ||
                                 ct.find(L"x-pls") != std::wstring::npos;
        if (is_playlist) {
            std::string body;
            char buf[4096];
            size_t r;
            while (body.size() < 65536 && (r = s->http.read(buf, sizeof buf)) > 0) body.append(buf, r);
            const std::string next = playlist_first_url(body);
            if (next.empty()) { log("custom-radio: playlist had no stream URL: %s", url.c_str()); return nullptr; }
            log("custom-radio: playlist -> %s", next.c_str());
            url = next;
            continue;
        }
        if (ct.find(L"ogg") != std::wstring::npos || ct.find(L"aac") != std::wstring::npos ||
            ct.find(L"mp4") != std::wstring::npos) {
            log("custom-radio: unsupported stream format '%s' (MP3 streams only): %s", narrow(ct).c_str(), url.c_str());
            return nullptr;
        }
        const std::wstring mi = s->http.header(L"icy-metaint");
        s->metaint = mi.empty() ? 0 : _wtoi(mi.c_str());
        s->until_meta = s->metaint;
        s->gen = gen;
        s->my_gen = my_gen;
        const std::wstring icy_name = s->http.header(L"icy-name");
        if (!drmp3_init(&s->mp3, &Mp3Stream::on_read, nullptr, nullptr, nullptr, s.get(), nullptr)) {
            log("custom-radio: could not decode stream (not MP3?): %s", url.c_str());
            return nullptr;
        }
        s->ok = true;
        s->channels = s->mp3.channels;
        s->rate = s->mp3.sampleRate;
        if (s->channels == 0 || s->channels > 2 || s->rate == 0) return nullptr;
        if (s->title.empty() && !icy_name.empty()) { s->title = narrow(icy_name); s->title_changed = true; }
        log("custom-radio: stream connected (%u Hz, %u ch, metaint %d): %s", s->rate, s->channels, s->metaint, url.c_str());
        return s;
    }
    return nullptr;
}

// ------------------------------------------------------------------------------------------
// waveOut output
// ------------------------------------------------------------------------------------------
class Output {
public:
    static constexpr int kBuffers = 6;

    ~Output() { close(); }

    bool matches(unsigned ch, unsigned rate) const { return dev_ && ch == ch_ && rate == rate_; }

    bool open(unsigned ch, unsigned rate)
    {
        close();
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = (WORD)ch;
        wf.nSamplesPerSec = rate;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = (WORD)(ch * 2);
        wf.nAvgBytesPerSec = rate * wf.nBlockAlign;
        if (waveOutOpen(&dev_, WAVE_MAPPER, &wf, (DWORD_PTR)event_, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
            dev_ = nullptr;
            return false;
        }
        ch_ = ch;
        rate_ = rate;
        frames_per_buf_ = rate / 20;   // 50 ms per buffer, ~300 ms queued
        for (auto& b : bufs_) {
            b.data.assign((size_t)frames_per_buf_ * ch, 0);
            b.hdr = WAVEHDR{};
            b.hdr.lpData = reinterpret_cast<LPSTR>(b.data.data());
            b.hdr.dwBufferLength = (DWORD)(b.data.size() * 2);
            waveOutPrepareHeader(dev_, &b.hdr, sizeof(WAVEHDR));
            b.hdr.dwFlags |= WHDR_DONE;   // free
        }
        paused_ = false;
        return true;
    }

    void close()
    {
        if (dev_) {
            waveOutReset(dev_);
            for (auto& b : bufs_) waveOutUnprepareHeader(dev_, &b.hdr, sizeof(WAVEHDR));
            waveOutClose(dev_);
            dev_ = nullptr;
        }
        if (event_) { CloseHandle(event_); event_ = nullptr; }
    }

    void pause()
    {
        if (dev_ && !paused_) { waveOutPause(dev_); paused_ = true; }
    }
    void resume()
    {
        if (dev_ && paused_) { waveOutRestart(dev_); paused_ = false; }
    }
    void flush()
    {
        if (dev_) waveOutReset(dev_);   // marks all queued buffers done
        game_feed_flush();              // the game's copy too: play the new audio at once
    }

    // Returns a free buffer's sample pointer, or nullptr after waiting up to wait_ms.
    int16_t* acquire(int wait_ms, size_t* frames)
    {
        for (int attempt = 0; attempt < 2; ++attempt) {
            for (auto& b : bufs_) {
                if (b.hdr.dwFlags & WHDR_DONE) {
                    cur_ = &b;
                    *frames = frames_per_buf_;
                    return b.data.data();
                }
            }
            if (attempt == 0) WaitForSingleObject(event_, (DWORD)wait_ms);
        }
        return nullptr;
    }

    void submit(size_t frames, int volume, float extra = 1.0f, const SpatialParams& sp = {})
    {
        if (!cur_) return;
        // Perceptual curve (volume_gain); extra is ramped across the buffer.
        const float g = std::min(1.0f, volume_gain(volume));
        const size_t n = frames * ch_;
        const float from = last_extra_, step = frames ? (extra - from) / (float)frames : 0.f;
        auto gain_at = [&](size_t f) { return g * (from + step * (float)f); };
        if (ch_ == 2) {
            dsp_.prepare(rate_);
            dsp_.process(cur_->data.data(), frames, sp, gain_at);
        } else {
            for (size_t f = 0; f < frames; ++f)
                for (unsigned c = 0; c < ch_; ++c) cur_->data[f * ch_ + c] = (int16_t)(cur_->data[f * ch_ + c] * gain_at(f));
        }
        last_extra_ = extra;
        cur_->hdr.dwBufferLength = (DWORD)(n * 2);
        cur_->hdr.dwFlags &= ~WHDR_DONE;
        waveOutWrite(dev_, &cur_->hdr, sizeof(WAVEHDR));
        cur_ = nullptr;
    }

private:
    float last_extra_ = 1.0f;
    SpatialDsp dsp_;
    struct Buf {
        std::vector<int16_t> data;
        WAVEHDR hdr{};
    };
    HWAVEOUT dev_ = nullptr;
    HANDLE event_ = nullptr;
    unsigned ch_ = 0, rate_ = 0;
    size_t frames_per_buf_ = 0;
    Buf bufs_[kBuffers];
    Buf* cur_ = nullptr;
    bool paused_ = false;
};

// Evens out how loud songs are (level.hpp): the song's gain glides to its target (a measurement can
// arrive while it plays), and a limiter keeps a raised quiet song from clipping. Stereo 16-bit in place.
struct Leveler {
    bool on = false;
    float target = 1.0f, cur = 1.0f, lim = 1.0f;
    unsigned rate = 48000;
    void start(float db, unsigned r)
    {
        on = true;
        rate = r ? r : 48000;
        target = cur = std::pow(10.0f, db / 20.0f);
        lim = 1.0f;
    }
    void change(float db) { target = std::pow(10.0f, db / 20.0f); }
    void process(int16_t* b, size_t frames)
    {
        if (!on) return;
        const float glide = 1.0f - std::exp(-1.0f / (0.2f * rate));     // ~200 ms to a new gain
        const float release = 1.0f - std::exp(-1.0f / (0.25f * rate));  // limiter lets go in ~250 ms
        const float ceiling = 0.95f * 32767.0f;
        for (size_t f = 0; f < frames; ++f) {
            cur += (target - cur) * glide;
            const float l = b[f * 2] * cur, r = b[f * 2 + 1] * cur;
            const float pk = std::max(std::fabs(l), std::fabs(r));
            if (pk * lim > ceiling) lim = ceiling / pk;
            else lim += (1.0f - lim) * release;
            b[f * 2] = (int16_t)std::clamp(l * lim, -32768.0f, 32767.0f);
            b[f * 2 + 1] = (int16_t)std::clamp(r * lim, -32768.0f, 32767.0f);
        }
    }
};

} // namespace

bool level_measure_song(const std::string& key, double* lufs, double* peak, const std::atomic<bool>& stop)
{
    std::unique_ptr<Source> s;
    if (key.rfind("f:", 0) == 0) {
        s = open_file(widen(key.substr(2)));
    } else if (key.rfind("yt:", 0) == 0) {
        std::wstring path;
        const std::string id = key.substr(3);
        if (!yt_cached(id, path)) return false;
        auto y = std::make_unique<YtSource>(id, narrow(path), false, 0.0, true);   // lowest priority
        if (!y->ok) return false;
        s = std::move(y);
    }
    if (!s || !s->rate || !s->channels) return false;
    LoudnessMeter m;
    m.reset(s->rate, s->channels);
    std::vector<int16_t> buf(4096 * 2);
    for (;;) {
        if (stop) return false;
        const size_t n = s->read(buf.data(), 4096);
        if (!n) break;
        m.add(buf.data(), n);
    }
    if (m.seconds() < 1.0) return false;
    *lufs = m.integrated();
    *peak = m.peak();
    return true;
}

// ------------------------------------------------------------------------------------------
// RadioEngine
// ------------------------------------------------------------------------------------------
void RadioEngine::start(LogFn log, std::vector<Station> stations, std::vector<std::wstring> local_files,
                        bool shuffle, int volume, int start_station)
{
    log_ = log;
    stations_ = std::move(stations);
    if ((int)stations_.size() > kMaxStations) stations_.resize(kMaxStations);
    stations_.reserve(kMaxStations);
    for (auto& hidden : off_) hidden = false;
    nst_.store((int)stations_.size(), std::memory_order_release);
    files_ = std::move(local_files);
    shuffle_ = shuffle;
    volume_ = std::clamp(volume, 0, 100);
    if (start_station < 0 || start_station >= count()) start_station = 0;
    requested_media_ = -1;
    station_ = start_station;
    {
        std::lock_guard<std::mutex> lk(yt_mu_);
        yt_.assign(kMaxStations, {});
    }
    quit_ = false;
    thread_ = std::thread([this] { worker(); });
}

void RadioEngine::stop()
{
    quit_ = true;
    station_gen_++;
    if (thread_.joinable()) thread_.join();
}

void RadioEngine::set_playing(bool p) { playing_ = p; }

int RadioEngine::add_station(Station s)
{
    std::lock_guard<std::mutex> lk(add_mu_);
    const int n = count();
    if (n >= kMaxStations) return -1;
    {
        std::lock_guard<std::mutex> yl(yt_mu_);
        yt_[n].reset();
    }
    stations_.push_back(std::move(s));   // within the reserved room: nothing moves
    nst_.store(n + 1, std::memory_order_release);
    return n;
}

bool RadioEngine::select_station(int i)
{
    if (i < 0 || i >= count() || station_off(i)) return false;
    if (station_ != i) requested_media_ = -1;
    if (station_.exchange(i) != i) station_gen_++;
    return true;
}

void RadioEngine::next_station()
{
    const int n = count();
    if (n == 0) return;
    int i = station_.load();
    for (int k = 0; k < n; ++k) {   // the next one not taken off
        i = (i + 1) % n;
        if (!station_off(i)) break;
    }
    requested_media_ = -1;
    station_ = i;
    station_gen_++;
}

void RadioEngine::prev_station()
{
    const int n = count();
    if (n == 0) return;
    int i = station_.load();
    for (int k = 0; k < n; ++k) {
        i = (i + n - 1) % n;
        if (!station_off(i)) break;
    }
    requested_media_ = -1;
    station_ = i;
    station_gen_++;
}

void RadioEngine::set_station_off(int i, bool off)
{
    if (i < 0 || i >= count()) return;
    off_[i] = off;
    if (off && station_.load() == i && visible_count() > 0) next_station();
}

int RadioEngine::visible_count() const
{
    int v = 0;
    for (int i = 0; i < count(); ++i) v += station_off(i) ? 0 : 1;
    return v;
}

int RadioEngine::visible_pos(int i) const
{
    int v = 0;
    for (int k = 0; k < i && k < count(); ++k) v += station_off(k) ? 0 : 1;
    return v;
}

void RadioEngine::set_shuffle(bool on)
{
    shuffle_ = on;
    reshuffle_req_ = true;
    if (is_spotify(station_.load())) spotify_set_shuffle(on);
}

void RadioEngine::next_track()
{
    repeat_ = false;   // another song: the repeat was for the one playing
    if (is_spotify(station_.load())) { spotify_next(); return; }
    if (is_stream(station_.load())) { next_station(); return; }
    track_cmd_ = 0;
    station_gen_++;
}

void RadioEngine::prev_track()
{
    repeat_ = false;
    if (is_spotify(station_.load())) { spotify_prev(); return; }
    if (is_stream(station_.load())) { prev_station(); return; }
    track_cmd_ = 2;
    station_gen_++;
}

void RadioEngine::heartbeat() { hb_ms_ = GetTickCount64(); }

void RadioEngine::set_tracks(int station, std::vector<YtTrack> tracks)
{
    std::lock_guard<std::mutex> lk(yt_mu_);
    if (station < 0 || station >= (int)yt_.size()) return;
    // Download one song now, so the station has one ready to start at once the first time too.
    if (!tracks.empty()) yt_prefetch({tracks[shuffle_ ? (size_t)(GetTickCount64() % tracks.size()) : 0].id});
    std::vector<std::string> ids;
    for (const YtTrack& t : tracks)
        if (!server_track(t.id)) ids.push_back(t.id);   // Plex and Subsonic songs are measured as the files they become
    if (!ids.empty()) level_note_youtube(ids);
    yt_[station] = std::make_shared<const std::vector<YtTrack>>(std::move(tracks));
}

int RadioEngine::track_list_state(int station)
{
    std::lock_guard<std::mutex> lk(yt_mu_);
    if (station < 0 || station >= (int)yt_.size() || !yt_[station]) return 0;
    return yt_[station]->empty() ? 2 : 1;
}

void RadioEngine::set_files(std::vector<std::wstring> files)
{
    std::lock_guard<std::mutex> lk(files_mu_);
    new_files_ = std::move(files);
    files_new_ = true;
}

void RadioEngine::seek_by(int ms)
{
    if (is_spotify(station_.load())) spotify_seek_by(ms);
    else seek_ms_ += ms;
}


void RadioEngine::change_volume(int d) { volume_ = std::clamp(volume_.load() + d, 0, 100); }

std::wstring RadioEngine::station_name(int i) const
{
    return (i >= 0 && i < count()) ? stations_[i].name : L"";
}

std::string RadioEngine::station_url(int i) const
{
    return (i >= 0 && i < count()) ? stations_[i].url : std::string();
}

bool RadioEngine::station_youtube(int i) const
{
    return i >= 0 && i < count() && stations_[i].youtube && !stations_[i].media;
}

void RadioEngine::publish_title(const std::string& text, const std::string& song, const std::string& artist, int station)
{
    std::lock_guard<std::mutex> lk(title_mx_);
    const bool moved = station != -2 && station != np_.station;
    if (station != -2) np_.station = station;
    if (text == np_.text && song == np_.title && artist == np_.artist && !moved) return;
    // Streams only send one line ("Artist - Title" usually): it becomes the title.
    np_.text = text;
    np_.title = song.empty() ? text : song;
    np_.artist = artist;
    title_seq_++;
}

void RadioEngine::publish_song(const std::string& id, const std::wstring& file, int station)
{
    std::lock_guard<std::mutex> lk(title_mx_);
    np_.station = station;
    np_.id = id;
    np_.file = id.empty() ? file : std::wstring();
    ++np_.play;
    title_seq_++;
}

NowPlaying RadioEngine::now_playing() const
{
    NowPlaying n;
    {
        std::lock_guard<std::mutex> lk(title_mx_);
        n = np_;
    }
    if (const unsigned r = np_rate_.load()) {
        // ~300 ms of audio is queued in the device ahead of what is heard.
        n.pos_s = std::max(0.0, (double)np_pos_.load() / r - 0.3);
        n.len_s = (double)np_len_.load() / r;
    }
    return n;
}

void RadioEngine::worker()
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Output out;
    // Playing through the game: the music is paced by the game, a local buffer replaces the device's.
    std::vector<int16_t> feed_buf;
    unsigned long long pace_clock = 0;   // no stream of the game reads Custom: real-time pacing from here
    double pace_ms = 0.0;
    std::unique_ptr<Source> src;
    int src_gen = -1;
    int src_station = -1;
    unsigned cur_rate_ = 0;

    std::mt19937 rng((unsigned)GetTickCount64());
    std::vector<size_t> order;
    size_t order_pos = 0;
    size_t cur_pos = 0;          // order index of the file now playing
    uint64_t played = 0;         // frames of the current file sent to the device
    int order_station = -1;
    Playlist tracks;   // the exact playlist indexed by order, even during concurrent refreshes
    std::wstring current_song;   // the open decoder's identity, even after its file is removed
    auto reshuffle = [&] {
        const bool remote = stations_[order_station].youtube;
        order.resize(remote ? (tracks ? tracks->size() : 0) : files_.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        if (shuffle_) std::shuffle(order.begin(), order.end(), rng);
        order_pos = 0;
        // A YouTube station starts on a song that is already downloaded, if there is one, so it
        // plays at once (the rest download while it plays).
        if (shuffle_ && tracks) {
            const auto& tr = *tracks;
            std::wstring path;
            for (size_t k = 0; k < order.size() && k < 2000; ++k)
                if (order[k] < tr.size() && yt_cached(tr[order[k]].id, path)) {
                    std::swap(order[0], order[k]);
                    break;
                }
        }
    };
    auto paused_since = std::chrono::steady_clock::now();
    bool was_playing = false;
    // Radio clock (see set_radio_clock): time away, and the part of it still to skip in the next songs.
    constexpr int kClockWalk = 40;   // songs passed over at most; after that, somewhere in the next one
    double away_s = 0, clock_skip_s = 0;
    int clock_walk = 0;
    auto clock_t = std::chrono::steady_clock::now();
    // Each source keeps its own clock: switching away remembers its song and place, and coming back finds
    // it moved on by the time since (only time the game ran and you hadn't paused Custom counts).
    double radio_s = 0;   // that time, counted since the start
    struct SourceMemo {
        bool valid = false;
        std::vector<size_t> order;
        size_t cur_pos = 0;
        double played_s = 0, at = 0;
        std::weak_ptr<const std::vector<YtTrack>> playlist;
        std::wstring song;   // which song (file, or YouTube id): the list must still be the same to resume
    };
    auto song_key = [&](int station, size_t pos) -> std::wstring {
        if (pos >= order.size()) return {};
        if (stations_[station].youtube) {
            return tracks && order[pos] < tracks->size() ? widen((*tracks)[order[pos]].id) : std::wstring();
        }
        return order[pos] < files_.size() ? files_[order[pos]] : std::wstring();
    };
    std::vector<SourceMemo> memo;   // per source; grows as needed (sources can be added while running)
    auto memo_at = [&](int station) -> SourceMemo& {
        if ((size_t)station >= memo.size()) memo.resize((size_t)station + 1);
        return memo[(size_t)station];
    };
    auto remember = [&] {   // called just before the playing song of a source is dropped for another source
        if (!src || !src->rate || src_station < 0 || src_station >= (int)station_count() || src_station != order_station ||
            is_stream(src_station) || is_spotify(src_station))
            return;
        SourceMemo& m = memo_at(src_station);
        m.valid = song_key(src_station, cur_pos) == current_song && !current_song.empty();
        m.playlist = tracks;
        m.order = order;
        m.cur_pos = cur_pos;
        m.played_s = (double)played / src->rate + away_s;
        m.at = radio_s;
        m.song = current_song;
    };
    int fail_streak = 0;
    int yt_fails = 0;   // YouTube songs in a row that gave no sound

    unsigned spot_song = 0;
    int spot_media = 0;
    Leveler lev;
    LevelConfig track_level;
    bool lev_known = true;                // the playing song's gain is known (or it isn't leveled)
    unsigned long long lev_poll = 0;
    while (!quit_) {
        if (count() == 0) { Sleep(200); continue; }

        // Spotify plays its own audio: the engine only steers it and reports its song.
        const int gen = station_gen_.load();
        const int st = station_.load();
        const bool spot = is_spotify(st);
        {
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::chrono::duration<double>(now - clock_t).count();
            clock_t = now;
            if (clock_on_ && clock_running_ && GetTickCount64() - hb_ms_.load() <= 300 && dt < 1.0) {
                radio_s += dt;
                if (!spot && !playing_) away_s += dt;
            }
        }
        const int media = spot ? stations_[st].media : 0;
        const bool requested = spot && media_requested(st);
        const bool play = requested && playing_ && GetTickCount64() - hb_ms_.load() <= 300;
        if (!play) spotify_set_playing(false);
        spotify_set_active(requested ? media : 0);
        if (play) spotify_set_playing(true);
        if (media != spot_media) { spot_media = media; spot_song = 0; }   // coming back shows its song again
        if (!spot) { spotcap_set(false, 0.0f); game_feed_set_live(false); }
        if (spot) {
            if (st != order_station) {
                remember();
                src.reset();
                out.flush();
                src_gen = src_station = -1;
                order_station = st;   // returning to the previous source now restores its own clock
                tracks.reset();
                away_s = clock_skip_s = 0; clock_walk = 0;
            }
            if (was_playing) { out.pause(); was_playing = false; }
            const float v = volume_gain(volume_.load());
            // Through the game: the desktop player's sound is recorded and fed to Custom like local music,
            // and the app itself is turned down so it isn't heard directly. If recording doesn't work, it
            // plays directly. Both capturable apps are desktop apps (Spotify, TIDAL).
            const SpotifyState sp = spotify_state();
            const bool feed = play && game_feed_.load() && (media == 1 || media == 2 || media == 3) && sp.target == media &&
                              sp.found && sp.desktop_app;
            spotcap_set(feed, v, media);
            game_feed_set_live(feed && !spotcap_failed(media));
            spotify_set_volume(feed && !spotcap_failed(media) ? kSpotifyQuietVolume : std::min(1.0f, v * gain_.load()));
            const char* app = media == 2 ? "Apple Music" : media == 3 ? "TIDAL" : "Spotify";
            if (sp.target != media) {
                // The controller hasn't switched over yet: don't show the last app's song.
                np_len_ = 0; np_pos_ = 0; seek_ms_ = 0;
                Sleep(50);
                continue;
            }
            {   // The app's song (unchanged, perhaps) is this source's now.
                std::lock_guard<std::mutex> lk(title_mx_);
                if (np_.station != station_.load()) { np_.station = station_.load(); title_seq_++; }
            }
            if (!sp.found && spot_song != ~0u) {
                spot_song = ~0u;
                publish_title(app, app, std::string("Open ") + app + " to play", station_.load());
            }
            if (sp.found && sp.song_id != spot_song) {
                spot_song = sp.song_id;
                if (sp.title.empty()) {
                    log_("custom-radio: [%s] nothing loaded in the player yet", app);
                    publish_title(app, app, std::string("Play a song in ") + app, station_.load());
                } else {
                    const std::string text = sp.artist.empty() ? sp.title : sp.artist + " - " + sp.title;
                    log_("custom-radio: [%s] %s", app, text.c_str());
                    publish_title(text, sp.title, sp.artist, station_.load());
                }
            }
            np_rate_ = 1000;
            np_len_ = (unsigned long long)(sp.len_s * 1000);
            np_pos_ = (unsigned long long)(sp.pos_s * 1000) + 300;   // now_playing() takes the output delay off
            seek_ms_ = 0;
            Sleep(50);
            continue;
        }

        if (!playing_ || GetTickCount64() - hb_ms_.load() > 300) {
            if (was_playing) { out.pause(); paused_since = std::chrono::steady_clock::now(); was_playing = false; }
            // Live streams can't really pause: drop the connection after 3 s and reconnect on resume.
            if (src && is_stream(src_station) &&
                std::chrono::steady_clock::now() - paused_since > std::chrono::seconds(3)) {
                src.reset();
                out.flush();
            }
            Sleep(30);
            continue;
        }

        if (files_new_.load()) {
            std::vector<std::wstring> nf;
            {
                std::lock_guard<std::mutex> lk(files_mu_);
                nf.swap(new_files_);
                files_new_ = false;   // consume notification and its payload under the same lock
            }
            const bool local_order = order_station >= 0 && order_station < count() &&
                                     stations_[order_station].url.empty() && !stations_[order_station].youtube &&
                                     stations_[order_station].media == 0;
            const auto& cur = current_song;
            std::unordered_map<std::wstring, size_t> idx;
            for (size_t i = 0; i < nf.size(); ++i) idx.emplace(nf[i], i);
            size_t kept = 0;
            for (const auto& f : files_) kept += idx.count(f);
            log_("custom-radio: music folder changed: %zu songs (%zu new, %zu removed)", nf.size(),
                 nf.size() - kept, files_.size() - kept);
            if (local_order && shuffle_) {
                // Keep the round going: songs already played stay played, new ones go somewhere in the rest.
                std::vector<bool> seen(nf.size(), false);
                std::vector<size_t> done, rest;
                for (size_t k = 0; k < order.size(); ++k) {
                    if (order[k] >= files_.size()) continue;
                    const auto it = idx.find(files_[order[k]]);
                    if (it == idx.end() || seen[it->second]) continue;
                    seen[it->second] = true;
                    (k < order_pos ? done : rest).push_back(it->second);
                }
                for (size_t i = 0; i < nf.size(); ++i) {
                    if (seen[i]) continue;
                    const size_t at = std::uniform_int_distribution<size_t>(0, rest.size())(rng);
                    rest.insert(rest.begin() + (ptrdiff_t)at, i);
                }
                order = std::move(done);
                order_pos = order.size();
                order.insert(order.end(), rest.begin(), rest.end());
                cur_pos = order_pos;   // "previous" then starts from the next song if the current one is gone
                if (const auto it = idx.find(cur); it != idx.end())
                    for (size_t k = 0; k < order_pos; ++k)
                        if (order[k] == it->second) cur_pos = k;
                files_ = std::move(nf);
            } else if (local_order) {
                // Keep the open song, or locate the next survivor in the old round (including wrap).
                // A second rescan before the decoder ends must still start from that survivor.
                if (const auto it = idx.find(cur); it != idx.end()) {
                    cur_pos = it->second;
                    order_pos = cur_pos + 1;
                } else {
                    size_t next = 0;   // entirely replaced library: start at its first song
                    for (size_t k = 0; k < order.size(); ++k) {
                        auto it = idx.find(files_[order[(order_pos + k) % order.size()]]);
                        if (it != idx.end()) { next = it->second; break; }
                    }
                    cur_pos = order_pos = next;
                }
                files_ = std::move(nf);
                order.resize(files_.size());
                for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            } else {
                files_ = std::move(nf);   // a YouTube source is playing: Local Music reshuffles when picked
            }
        }

        const bool switched = st != order_station;
        const bool shuffle_changed = reshuffle_req_.exchange(false);
        Playlist latest;
        // Need a new snapshot only when selecting a song or rebuilding the order. The current
        // decoder finishes on its existing snapshot; unrelated callbacks never touch this cursor.
        const bool selecting = switched || !src || gen != src_gen || shuffle_changed;
        if (selecting && stations_[st].youtube) {
            std::lock_guard<std::mutex> lk(yt_mu_);
            latest = yt_[st];
        }
        double back_s = -1;   // coming back to a source with its own clock: where it has got to
        if (switched) {
            if (src && st != src_station) remember();
            order_station = st;
            tracks = latest;
            reshuffle();
            SourceMemo& m = memo_at(st);
            std::vector<size_t> fresh;
            if (m.valid && m.playlist.lock() == tracks && m.order.size() == order.size() && m.cur_pos < order.size()) {
                fresh.swap(order);
                order = m.order;
                if (m.song.empty() || song_key(st, m.cur_pos) != m.song) {   // its songs changed: start afresh
                    order.swap(fresh);
                    m.valid = false;
                }
            } else {
                m.valid = false;
            }
            if (m.valid) {
                order_pos = m.cur_pos;   // its song again, then on by the time it "played" meanwhile
                back_s = m.played_s + (radio_s - m.at);
                log_("custom-radio: radio clock: back on %s after %.0f s", narrow(stations_[st].name).c_str(), radio_s - m.at);
            }
            m.valid = false;
        } else if (selecting && (shuffle_changed || latest != tracks)) {
            tracks = latest;
            reshuffle();
        }
        if (!src || gen != src_gen || st != src_station) {
            const bool user_change = src && (gen != src_gen || st != src_station);
            if (user_change) { away_s = 0; clock_skip_s = 0; clock_walk = 0; }   // you picked something: no skipping
            if (user_change && repeat_.exchange(false)) log_("custom-radio: repeat: off (another song or source)");
            if (back_s >= 0) { away_s = 0; clock_skip_s = back_s; clock_walk = 0; }
            src.reset();
            if (user_change) out.flush();
            const Station& s = stations_[st];
            if (s.youtube) {
                if (!tracks || tracks->empty()) {   // still loading the playlist (or it failed): wait, don't spin
                    for (int i = 0; i < 20 && !quit_ && station_gen_.load() == gen && station_.load() == st; ++i) Sleep(50);
                    src_gen = -1;
                    continue;
                }
                if (track_cmd_.exchange(0) == 2 && st == src_station) {
                    const bool restart = cur_rate_ && played > (uint64_t)cur_rate_ * 3;
                    order_pos = restart ? cur_pos : (cur_pos > 0 ? cur_pos - 1 : 0);
                }
                // Radio clock: songs that "played" while you were away, passed over by their listed length.
                while (clock_skip_s > 0 && clock_walk < kClockWalk && !order.empty()) {
                    if (order_pos >= order.size()) reshuffle();
                    const double d = (*tracks)[order[order_pos]].duration;
                    if (d <= 0 || clock_skip_s < d) break;
                    clock_skip_s -= d;
                    ++order_pos;
                    ++clock_walk;
                }
                for (size_t tries = 0; tries < std::min<size_t>(order.size(), 5) && !src && !quit_; ++tries) {
                    if (order_pos >= order.size()) reshuffle();
                    if (order.empty()) break;
                    cur_pos = order_pos;
                    const auto& t = (*tracks)[order[order_pos]];
                    const auto next_id = order_pos + 1 < order.size() ? (*tracks)[order[order_pos + 1]].id : std::string();
                    ++order_pos;
                    {
                        // Downloaded or downloading: get the next one ready. Not yet: it streams now, so
                        // download the next one first and this one after (for its loudness, and next time),
                        // instead of a second download of it right next to its stream.
                        std::wstring have;
                        if (yt_cached(t.id, have) || yt_downloading(t.id)) yt_prefetch({t.id, next_id});
                        else yt_prefetch({next_id, t.id});
                    }
                    {
                        // Preload: this source's songs from this one on, in the order they'll play.
                        std::vector<std::string> upcoming;
                        upcoming.reserve(order.size() - cur_pos);
                        for (size_t i = cur_pos; i < order.size(); ++i) upcoming.push_back((*tracks)[order[i]].id);
                        yt_preload(narrow(s.name), upcoming);
                    }
                    if (server_track(t.id)) {
                        // The server's names are known before the song is fetched: show them now, so
                        // the wheel's song lines change with the station, not after the download.
                        // open_server_song gives the source these same names.
                        if (!t.title.empty())
                            publish_title(t.artist.empty() ? t.title : t.artist + " - " + t.title, t.title, t.artist, st);
                        src = open_server_song(t, [&] { return !quit_ && station_gen_.load() == gen && station_.load() == st; });
                        if (!src && (quit_ || station_gen_.load() != gen || station_.load() != st)) break;   // you moved on
                    } else {
                        src = open_youtube(t);
                    }
                    if (!src) { log_("custom-radio: skipped %s (couldn't play it)", t.title.c_str()); continue; }
                    src->track_id = t.id;
                    np_len_ = src->length();
                    np_rate_ = src->rate;
                    np_pos_ = 0;
                }
            } else if (s.url.empty()) {
                // "Previous": restart the current file if it has played > 3 s, else step back one.
                if (track_cmd_.exchange(0) == 2 && st == src_station) {
                    const bool restart = cur_rate_ && played > (uint64_t)cur_rate_ * 3;
                    order_pos = restart ? cur_pos : (cur_pos > 0 ? cur_pos - 1 : 0);
                }
                // Local music: next file in the play order; skip unreadable files.
                for (size_t tries = 0; tries < files_.size() && !src; ++tries) {
                    if (order_pos >= order.size()) reshuffle();
                    cur_pos = order_pos;
                    const std::wstring& f = files_[order[order_pos++]];
                    src = open_file(f);
                    if (!src) { log_("custom-radio: skipped unreadable file %s", narrow(f).c_str()); continue; }
                    np_len_ = src->length();
                    np_rate_ = src->rate;
                    np_pos_ = 0;
                }
            } else {
                src = open_stream(s.url, log_, &station_gen_, gen);
            }
            if (!src && !quit_ && (station_gen_.load() != gen || station_.load() != st)) {   // moved on while it loaded
                src_gen = -1;
                continue;
            }
            src_gen = gen;
            src_station = st;
            if (!src) {
                ++fail_streak;
                const bool no_songs = s.url.empty() && !s.youtube && s.media == 0 && files_.empty();
                if (no_songs) {   // Local Music before any songs: waits for the music folder to get some
                    if (fail_streak == 1) {
                        log_("custom-radio: Local Music has no songs yet; songs put in the music folder play a few seconds later");
                        publish_title("No songs yet: put music in the music folder", "No songs yet", "");
                    }
                } else if (fail_streak == 1 || fail_streak % 10 == 0)
                    log_("custom-radio: station '%s' unavailable, retrying", narrow(s.name).c_str());
                for (int i = 0; i < 60 && !quit_ && station_gen_.load() == gen && station_.load() == st; ++i) Sleep(50);
                src_gen = -1;
                continue;
            }
            fail_streak = 0;
            current_song = is_stream(st) ? std::wstring() : song_key(st, cur_pos);
            played = 0;
            cur_rate_ = src->rate;
            if (clock_skip_s > 0 && !is_stream(st)) {
                const uint64_t len = src->length();
                const double len_s = len && src->rate ? (double)len / src->rate : 0;
                if (len_s > 0 && clock_skip_s >= len_s && clock_walk < kClockWalk) {
                    clock_skip_s -= len_s;   // this one "played" while you were away too
                    ++clock_walk;
                    src.reset();
                    continue;
                }
                double at = clock_skip_s;
                if (clock_walk >= kClockWalk && len_s > 0)   // away for very long: anywhere in this song
                    at = std::uniform_real_distribution<double>(0.0, len_s * 0.85)(rng);
                if (len_s > 0 && at < len_s && src->seek((uint64_t)(at * src->rate))) {
                    played = (uint64_t)(at * src->rate);
                    np_pos_ = played;
                }
                if (clock_walk)
                    log_("custom-radio: radio clock: %d song(s) went by, now %u:%02u into the next", clock_walk,
                         (unsigned)at / 60, (unsigned)at % 60);
                else
                    log_("custom-radio: radio clock: on to %u:%02u", (unsigned)at / 60, (unsigned)at % 60);
                clock_skip_s = 0;
                clock_walk = 0;
            }
            lev.on = false;
            lev_known = true;
            track_level = level_track_config();
            if (track_level.on && !src->level_key.empty()) {
                float db = 0.0f;
                std::string why;
                lev_known = level_gain(track_level, src->level_key, src->has_tags ? &src->tags : nullptr, &db, &why);
                lev.start(lev_known ? db : 0.0f, src->rate);
                lev_poll = GetTickCount64();
                if (lev_known) log_("level: %s: %s, gain %+.1f dB", src->title.c_str(), why.c_str(), db);
                else log_("level: %s: %s", src->title.c_str(), why.c_str());
            }
            log_("custom-radio: [%s] %s", narrow(s.name).c_str(), src->title.c_str());
            src->title_changed = false;
            publish_title(src->title, src->song, src->artist);
            publish_song(src->track_id, src->file_path, st);
            // Through the game the PC's sound device isn't needed: a device that can't open doesn't stop Custom.
            if (!out.matches(2, src->rate) && !out.open(2, src->rate) && !game_feed_.load()) {
                log_("custom-radio: could not open audio output (%u Hz, %u ch)", src->rate, src->channels);
                src.reset();
                Sleep(1000);
                continue;
            }
        }

        // A YouTube song still starting: check again shortly, so switching station still works at once.
        if (src->waiting()) {
            Sleep(20);
            continue;
        }

        // Radio clock: back after time away: on through the current song, then the next ones.
        if (!was_playing && away_s >= 3.0 && clock_on_ && src && src->rate && !is_stream(src_station)) {
            const double adv = away_s;
            away_s = 0;
            const uint64_t len = src->length();
            const uint64_t target = played + (uint64_t)(adv * src->rate);
            if (len && target >= len) {
                clock_skip_s = adv - (double)(len - std::min(len, played)) / src->rate;
                clock_walk = 0;
                src.reset();   // finished while you were away: the next song takes the rest
                out.flush();
                continue;
            }
            if (src->seek(target)) {
                out.flush();
                played = target;
                np_pos_ = played;
                log_("custom-radio: radio clock: %.0f s away, on to %u:%02u", adv, (unsigned)(played / src->rate) / 60,
                     (unsigned)(played / src->rate) % 60);
            }
        }
        if (!was_playing) away_s = 0;
        if (!was_playing) { out.resume(); was_playing = true; pace_clock = 0; }

        // Scrubbing: move through the current song (local files).
        if (const int ms = seek_ms_.exchange(0); ms != 0 && !is_stream(src_station) && src->rate) {
            const int64_t step = (int64_t)ms * src->rate / 1000;
            const int64_t target = std::max<int64_t>(0, (int64_t)played + step);
            const uint64_t len = src->length();
            if (len && (uint64_t)target >= len) {
                src.reset();            // past the end: next song
                out.flush();
                continue;
            }
            if (src->seek((uint64_t)target)) {
                out.flush();
                played = (uint64_t)target;
                np_pos_ = played;
                const unsigned pos = (unsigned)(played / src->rate), tot = (unsigned)(len / src->rate);
                log_("custom-radio: %s to %u:%02u / %u:%02u", ms > 0 ? "forward" : "back", pos / 60, pos % 60, tot / 60,
                     tot % 60);
            }
        }

        size_t frames = 0;
        int16_t* buf = nullptr;
        const bool through_game = game_feed_.load();
        if (through_game) {
            // Through the game: paced by how much of your music the game still has to read, not by the
            // PC's sound device. A device that stalls for a moment (a headset, a driver, Bluetooth) no
            // longer stops Custom's music in the game, and a game that reads ahead finds music ready.
            constexpr long long kFeedTarget = 48000LL * 7 / 10;   // keep about 0.7 s ready
            const long long depth = game_feed_depth();
            if (depth >= 0) {
                pace_clock = 0;
                if (depth >= kFeedTarget) { Sleep(5); continue; }
            } else {
                // No stream of the game reads Custom right now: keep time like a radio playing on.
                const unsigned long long now = GetTickCount64();
                if (!pace_clock) { pace_clock = now; pace_ms = 0.0; }
                if (pace_ms > (double)(now - pace_clock) + 300.0) { Sleep(5); continue; }
            }
            frames = src->rate / 20;   // 50 ms
            feed_buf.resize(frames * 2);
            buf = feed_buf.data();
        } else {
            buf = out.acquire(100, &frames);
            if (!buf) continue;
        }
        size_t got = 0;
        const unsigned long long read_t0 = GetTickCount64();
        while (got < frames) {
            const size_t r = src->read(buf + got * src->channels, frames - got);
            if (r == 0) break;
            got += r;
        }
        // A song whose sound comes in late (a download or decoder that fell behind) leaves a gap.
        if (const unsigned long long late = GetTickCount64() - read_t0; late > 250 && played > 0) {
            static unsigned long long last_note = 0;
            if (GetTickCount64() - last_note > 5000) {
                last_note = GetTickCount64();
                log_("custom-radio: the song's sound came %llu ms late (its download or decoder fell behind)", late);
            }
        }
        // The device is always stereo (so the sound can be placed left/right): widen a mono source.
        if (src->channels == 1)
            for (size_t f = got; f-- > 0;) buf[f * 2] = buf[f * 2 + 1] = buf[f];
        // Loudness: a measurement that arrives while the song plays glides in.
        if (!lev_known && GetTickCount64() - lev_poll > 500) {
            lev_poll = GetTickCount64();
            float db = 0.0f;
            std::string why;
            if (level_gain(track_level, src->level_key, src->has_tags ? &src->tags : nullptr, &db, &why)) {
                lev_known = true;
                lev.change(db);
                log_("level: %s: %s, gain now %+.1f dB", src->title.c_str(), why.c_str(), db);
            }
        }
        lev.process(buf, got);
        if (src->title_changed) {
            src->title_changed = false;
            log_("custom-radio: [%s] %s", narrow(stations_[src_station].name).c_str(), src->title.c_str());
            publish_title(src->title, src->song, src->artist);
        }
        if (got > 0) {
            if (through_game) {
                const float v = volume_gain(volume_.load());
                game_feed_push(buf, got, src->rate, v);
                if (pace_clock) pace_ms += got * 1000.0 / src->rate;
            } else {
                out.submit(got, volume_.load(), gain_.load(), spatial());
            }
            played += got;
            np_pos_ = played;
        }
        if (got < frames && station_gen_.load() == src_gen) {
            // A YouTube song that gave no sound at all: say so, and don't race through the playlist.
            if (stations_[src_station].youtube && played == 0) {
                log_(stations_[src_station].url.rfind("plex:", 0) == 0
                         ? "custom-radio: [%s] %s didn't play (the file from Plex couldn't be read)"
                     : stations_[src_station].url.rfind("subsonic:", 0) == 0
                         ? "custom-radio: [%s] %s didn't play (the file from the Subsonic server couldn't be read)"
                         : "custom-radio: [%s] %s didn't play (YouTube refused it, or it's unavailable)",
                     narrow(stations_[src_station].name).c_str(), src->title.c_str());
                if (++yt_fails % 5 == 0) {
                    log_("custom-radio: %d YouTube songs in a row didn't play; waiting 10 s", yt_fails);
                    for (int i = 0; i < 200 && !quit_ && station_gen_.load() == src_gen && station_.load() == src_station; ++i)
                        Sleep(50);
                }
            } else if (played > 0) {
                yt_fails = 0;
            }
            // Track finished (local) or stream dropped: open the next one.
            if (is_stream(src_station)) {
                log_("custom-radio: stream ended, reconnecting");
                Sleep(500);
            } else if (repeat_ && played > 0) {
                const int count = repeat_count_.load();
                if (count == 0 || repeat_left_.load() > 0) {
                    order_pos = cur_pos;   // repeat: the same song again
                    if (count > 0) --repeat_left_;
                    log_("custom-radio: repeat: the same song again%s",
                         count > 0 ? (" (" + std::to_string(repeat_left_.load()) + " more)").c_str() : "");
                } else {
                    repeat_ = false;
                    log_("custom-radio: repeat: played it %d more time(s); on to the next song", count);
                }
            }
            src.reset();
        }
    }
    src.reset();
    out.close();
    CoUninitialize();
}

} // namespace fm
