// art.cpp  --  the playing song's picture for the Now Playing card; see art.hpp.
#include "art.hpp"

#include "plex.hpp"
#include "subsonic.hpp"

#include <windows.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "winhttp.lib")

namespace fm {
namespace {

using Microsoft::WRL::ComPtr;

LogFn g_log = nullptr;
std::wstring g_dir;          // <radio folder>\cache\art
std::mutex g_mu;
std::condition_variable g_cv;
std::thread g_thread;
bool g_quit = false;
// The latest request and its answer (under g_mu).
std::string g_want_id;
std::wstring g_want_file;
unsigned g_want_n = 0, g_done_n = 0;
std::string g_ready;         // VISE image path for g_done_n ("" = none)
std::wstring g_ready_file;   // its full path in cache\art
// VISE draws images only from its own folder (<VISE>\scripts): pictures are copied to
// <that>\gta6-custom-radio-art for it. Empty = no such folder (only the window overlay draws them).
std::wstring g_image_dir;
std::string g_image_prefix;   // VISE's path to g_image_dir ("gta6-custom-radio/art/")

constexpr UINT kSize = 256;

std::wstring widen(const std::string& s)
{
    std::wstring w(s.size(), L'\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    w.resize(n > 0 ? n : 0);
    return w;
}

uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull)
{
    for (size_t i = 0; i < n; ++i) { h ^= static_cast<const uint8_t*>(p)[i]; h *= 1099511628211ull; }
    return h;
}

std::string hex64(uint64_t v)
{
    char b[17];
    snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

bool youtube_id(const std::string& id)
{
    if (id.size() != 11) return false;
    for (char c : id)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_') return false;
    return true;
}

// https GET into a file (YouTube's thumbnails). True with HTTP 200.
bool download(const std::wstring& host, const std::wstring& path, const std::wstring& file)
{
    bool ok = false;
    HINTERNET ses = WinHttpOpen(L"GTA6CustomRadio/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!ses) return false;
    WinHttpSetTimeouts(ses, 5000, 8000, 10000, 15000);
    HINTERNET con = WinHttpConnect(ses, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    if (req && WinHttpSendRequest(req, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        if (status == 200) {
            if (FILE* f = _wfopen(file.c_str(), L"wb")) {
                std::vector<char> buf(1 << 16);
                ok = true;
                for (DWORD got = 0;;) {
                    if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) { ok = false; break; }
                    if (!got) break;
                    if (fwrite(buf.data(), 1, got, f) != got) { ok = false; break; }
                }
                fclose(f);
                if (!ok) DeleteFileW(file.c_str());
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

ComPtr<IWICImagingFactory> factory()
{
    ComPtr<IWICImagingFactory> f;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

// `src` cropped to `crop` (or its centre square when empty), scaled to kSize x kSize, saved as PNG.
bool save_square(IWICImagingFactory* wic, IWICBitmapSource* src, WICRect crop, const std::wstring& out)
{
    UINT w = 0, h = 0;
    if (FAILED(src->GetSize(&w, &h)) || !w || !h) return false;
    if (crop.Width <= 0 || crop.Height <= 0 || UINT(crop.X + crop.Width) > w || UINT(crop.Y + crop.Height) > h) {
        const UINT side = std::min(w, h);
        crop = {INT((w - side) / 2), INT((h - side) / 2), INT(side), INT(side)};
    }
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scale;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(src, &crop)) ||
        FAILED(wic->CreateBitmapScaler(&scale)) || FAILED(scale->Initialize(clip.Get(), kSize, kSize, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scale.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    const std::wstring part = out + L".part";
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    bool ok = SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(part.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
              SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
              SUCCEEDED(frame->SetSize(kSize, kSize));
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    ok = ok && SUCCEEDED(frame->SetPixelFormat(&fmt)) && fmt == GUID_WICPixelFormat32bppBGRA &&
         SUCCEEDED(frame->WriteSource(conv.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    frame.Reset();
    enc.Reset();
    stream.Reset();
    if (ok) ok = MoveFileExW(part.c_str(), out.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(part.c_str());
    return ok;
}

bool from_image_file(IWICImagingFactory* wic, const std::wstring& in, WICRect crop, const std::wstring& out)
{
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(wic->CreateDecoderFromFilename(in.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return false;
    return save_square(wic, frame.Get(), crop, out);
}

// A local song's embedded picture, through Windows' thumbnails (none when the file has no picture).
bool from_song_file(IWICImagingFactory* wic, const std::wstring& song, const std::wstring& out)
{
    ComPtr<IShellItemImageFactory> item;
    if (FAILED(SHCreateItemFromParsingName(song.c_str(), nullptr, IID_PPV_ARGS(&item)))) return false;
    HBITMAP bmp = nullptr;
    if (FAILED(item->GetImage({INT(kSize), INT(kSize)}, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bmp)) || !bmp) return false;
    ComPtr<IWICBitmap> b;
    const bool ok = SUCCEEDED(wic->CreateBitmapFromHBITMAP(bmp, nullptr, WICBitmapIgnoreAlpha, &b)) &&
                    save_square(wic, b.Get(), {}, out);
    DeleteObject(bmp);
    return ok;
}

// The picture for a song: its file in cache\art ("" = none). Downloads / extracts it when new.
std::wstring make(IWICImagingFactory* wic, const std::string& id, const std::wstring& file, std::string& rel)
{
    std::string key, server_art;
    int kind = 0;   // 1 Subsonic, 2 Plex, 3 YouTube, 4 local file
    if (subsonic_track(id)) {
        server_art = subsonic_song_art(id);
        if (!server_art.empty()) { kind = 1; key = "s-" + hex64(fnv(server_art.data(), server_art.size())); }
    } else if (plex_track(id)) {
        server_art = plex_song_art(id);
        if (!server_art.empty()) { kind = 2; key = "p-" + hex64(fnv(server_art.data(), server_art.size())); }
    } else if (youtube_id(id)) {
        kind = 3;
        key = "y-" + id;
    } else if (!file.empty()) {
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fa)) {
            uint64_t h = fnv(file.data(), file.size() * sizeof(wchar_t));
            h = fnv(&fa.ftLastWriteTime, sizeof fa.ftLastWriteTime, h);
            kind = 4;
            key = "f-" + hex64(h);
        }
    }
    if (!kind) return {};
    rel = "cache/art/" + key + ".png";
    const std::wstring out = g_dir + L"\\" + widen(key) + L".png";
    if (GetFileAttributesW(out.c_str()) != INVALID_FILE_ATTRIBUTES) return out;
    // Not there yet (or no picture last time: a marker file says so).
    const std::wstring none = g_dir + L"\\" + widen(key) + L".none";
    if (GetFileAttributesW(none.c_str()) != INVALID_FILE_ATTRIBUTES) return {};
    const std::wstring tmp = g_dir + L"\\" + widen(key) + L".dl";
    bool ok = false, unreachable = false;
    if (kind == 1 || kind == 2) {
        const bool got = kind == 1 ? subsonic_art(server_art, tmp) : plex_art(server_art, tmp);
        ok = got && from_image_file(wic, tmp, {}, out);
        unreachable = !got;
    } else if (kind == 3) {
        // hqdefault is 480x360 with the 16:9 picture in its middle 480x270: take that band's centre.
        const bool got = download(L"i.ytimg.com", L"/vi/" + widen(id) + L"/hqdefault.jpg", tmp);
        ok = got && from_image_file(wic, tmp, {105, 45, 270, 270}, out);
        unreachable = !got;
    } else {
        ok = from_song_file(wic, file, out);
    }
    DeleteFileW(tmp.c_str());
    if (!ok && !unreachable) {
        if (FILE* f = _wfopen(none.c_str(), L"wb")) fclose(f);   // don't try again every play
    }
    return ok ? out : std::wstring();
}

// Keeps cache\art to the newest 3000 pictures.
void prune()
{
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(g_dir, ec))
        if (e.is_regular_file(ec)) files.emplace_back(e.last_write_time(ec), e.path());
    if (files.size() <= 3000) return;
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + 3000 < files.size(); ++i) std::filesystem::remove(files[i].second, ec);
}

void worker()
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // Windows' thumbnails want an STA
    {
        auto wic = factory();
        prune();
        for (;;) {
            std::string id;
            std::wstring file;
            unsigned n = 0;
            {
                std::unique_lock<std::mutex> lk(g_mu);
                g_cv.wait(lk, [] { return g_quit || g_want_n != g_done_n; });
                if (g_quit) break;
                id = g_want_id;
                file = g_want_file;
                n = g_want_n;
            }
            std::string rel;
            const std::wstring out = wic ? make(wic.Get(), id, file, rel) : std::wstring();
            std::string vise;
            if (!out.empty() && !g_image_dir.empty()) {
                const size_t slash = rel.rfind('/');
                const std::string name = rel.substr(slash + 1);
                const std::wstring copy = g_image_dir + L"\\" + widen(name);
                if (GetFileAttributesW(copy.c_str()) != INVALID_FILE_ATTRIBUTES || CopyFileW(out.c_str(), copy.c_str(), TRUE))
                    vise = g_image_prefix + name;
            }
            std::lock_guard<std::mutex> lk(g_mu);
            if (n != g_want_n) continue;   // the song changed meanwhile: do the new one
            g_done_n = n;
            g_ready = vise;
            g_ready_file = out;
        }
    }
    CoUninitialize();
}

} // namespace

void art_start(LogFn log, const std::wstring& radio_dir, const std::wstring& vise_images, const std::string& vise_prefix)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_image_dir.clear();
    g_image_prefix = vise_prefix;
    if (!vise_images.empty()) {
        // A fresh folder each session (VISE keeps what it drew until the game closes anyway).
        const std::filesystem::path d = std::filesystem::path(vise_images);
        std::error_code ec;
        std::filesystem::remove_all(d, ec);
        std::filesystem::create_directories(d, ec);
        if (std::filesystem::is_directory(d, ec)) g_image_dir = d.wstring();
        if (log) log("art: song pictures for VISE's overlay go to %ls", g_image_dir.c_str());
    }
    CreateDirectoryW((radio_dir + L"\\cache").c_str(), nullptr);
    g_dir = radio_dir + L"\\cache\\art";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    g_quit = false;
    g_thread = std::thread(worker);
}

void art_stop()
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_quit = true;
    }
    g_cv.notify_all();
    if (g_thread.joinable()) g_thread.join();
}

void art_want(const std::string& id, const std::wstring& file)
{
    if (!g_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (id == g_want_id && file == g_want_file && g_want_n) return;
        g_want_id = id;
        g_want_file = file;
        ++g_want_n;
        g_ready.clear();
        g_ready_file.clear();
    }
    g_cv.notify_all();
}

bool art_current(std::string& vise_path, std::wstring& file)
{
    std::lock_guard<std::mutex> lk(g_mu);
    const bool done = g_done_n == g_want_n;
    vise_path = done ? g_ready : std::string();
    file = done ? g_ready_file : std::wstring();
    return !file.empty();
}

} // namespace fm
