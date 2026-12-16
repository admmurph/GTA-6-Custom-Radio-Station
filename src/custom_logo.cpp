// Custom's own logo picture: see custom_logo.hpp.
//
// The texture (radio_mudclub, Thrillbilly Mud Club Radio) is 256x256 BC7 in the console's tiled layout
// (Gfx10 S4K: 16 x 16 blocks of 16 bytes per 4 KiB tile), 65536 bytes, one mip. The game reads it
// with DirectStorage when the wheel's logos load; the plugin hands that read the encoded picture.
#include "custom_logo.hpp"
#include "wheel_probe.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>

namespace fm {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kSize = 256;                 // pixels
constexpr int kBlocks = kSize / 4;         // 64 x 64 BC7 blocks
constexpr size_t kTexBytes = 65536;

LogFn g_log = nullptr;
std::thread g_thread;
std::atomic<bool> g_stop{false};

// ---- the picture -------------------------------------------------------------------------------
// Read the PNG from this module (the ASI, or the offline test executable).
HRESULT open_picture(IWICImagingFactory* factory, const std::wstring& path, IWICBitmapDecoder** out)
{
    if (!path.empty())
        return factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, out);
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&open_picture), &self))
        return HRESULT_FROM_WIN32(GetLastError());
    const auto info = FindResourceW(self, L"RADIO_DEFAULT_LOGO", MAKEINTRESOURCEW(10)); // RCDATA
    if (!info) return HRESULT_FROM_WIN32(GetLastError());
    const auto data = LoadResource(self, info);
    auto bytes = data ? static_cast<BYTE*>(LockResource(data)) : nullptr;
    const auto size = SizeofResource(self, info);
    if (!bytes || !size) return E_FAIL;
    ComPtr<IWICStream> stream;
    HRESULT hr = factory->CreateStream(&stream);
    if (FAILED(hr)) return hr;
    hr = stream->InitializeFromMemory(bytes, size);
    if (FAILED(hr)) return hr;
    return factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, out);
}

bool load_rgba(const std::wstring& path, std::vector<uint8_t>& rgba, std::string& error)
{
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> f;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        ComPtr<IWICBitmapScaler> scaler;
        UINT w = 0, h = 0;
        HRESULT hr = S_OK;
        char code[32];
        if (FAILED(hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
            std::snprintf(code, sizeof(code), " (%08lX)", (unsigned long)hr);
            error = std::string("Windows' image decoder is not available") + code;
        } else if (FAILED(hr = open_picture(f.Get(), path, &dec))) {
            std::snprintf(code, sizeof(code), " (%08lX)", (unsigned long)hr);
            error = std::string("cannot open the picture (missing, or not a format Windows can read)") + code;
        }
        else if (FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h)
            error = "cannot read the picture";
        else if (FAILED(f->CreateFormatConverter(&conv)) ||
                 FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom)))
            error = "cannot convert the picture to RGBA";
        else {
            IWICBitmapSource* src = conv.Get();
            if (w != kSize || h != kSize) {
                if (FAILED(f->CreateBitmapScaler(&scaler)) ||
                    FAILED(scaler->Initialize(conv.Get(), kSize, kSize, WICBitmapInterpolationModeHighQualityCubic))) {
                    error = "cannot resize the picture";
                    src = nullptr;
                } else {
                    src = scaler.Get();
                }
            }
            rgba.assign(size_t(kSize) * kSize * 4, 0);
            if (src && SUCCEEDED(src->CopyPixels(nullptr, kSize * 4, (UINT)rgba.size(), rgba.data())))
                ok = true;
            else if (src)
                error = "cannot read the picture's pixels";
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

// ---- BC7 mode 6 (one subset, RGBA 7.7.7.7 endpoints with a p-bit each, 4-bit indices) ---------
constexpr int kWeights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Fit {
    long long err = -1;
    int e0[4]{}, e1[4]{}, pb0 = 0, pb1 = 0, idx[16]{};
};

void encode_block(const int p[16][4], uint8_t out[16])
{
    int lo[4], hi[4];
    for (int c = 0; c < 4; ++c) {
        lo[c] = 255; hi[c] = 0;
        for (int i = 0; i < 16; ++i) { lo[c] = std::min(lo[c], p[i][c]); hi[c] = std::max(hi[c], p[i][c]); }
    }
    Fit best;
    for (int round = 0; round < 2; ++round) {
        for (int pb0 = 0; pb0 < 2; ++pb0)
            for (int pb1 = 0; pb1 < 2; ++pb1) {
                Fit f;
                f.pb0 = pb0; f.pb1 = pb1;
                int c0[4], c1[4];
                for (int c = 0; c < 4; ++c) {
                    f.e0[c] = std::clamp((lo[c] - pb0 + 1) >> 1, 0, 127);
                    f.e1[c] = std::clamp((hi[c] - pb1 + 1) >> 1, 0, 127);
                    c0[c] = (f.e0[c] << 1) | pb0;
                    c1[c] = (f.e1[c] << 1) | pb1;
                }
                int pal[16][4];
                for (int k = 0; k < 16; ++k)
                    for (int c = 0; c < 4; ++c) pal[k][c] = ((64 - kWeights[k]) * c0[c] + kWeights[k] * c1[c] + 32) >> 6;
                f.err = 0;
                for (int i = 0; i < 16; ++i) {
                    int bk = 0;
                    long long bd = -1;
                    for (int k = 0; k < 16; ++k) {
                        long long d = 0;
                        for (int c = 0; c < 4; ++c) { const long long t = p[i][c] - pal[k][c]; d += t * t; }
                        if (bd < 0 || d < bd) { bd = d; bk = k; }
                    }
                    f.idx[i] = bk;
                    f.err += bd;
                }
                if (best.err < 0 || f.err < best.err) best = f;
            }
        // Endpoints refit once by least squares on the chosen indices.
        double a11 = 0, a12 = 0, a22 = 0;
        for (int i = 0; i < 16; ++i) {
            const double w = kWeights[best.idx[i]] / 64.0;
            a11 += (1 - w) * (1 - w); a12 += (1 - w) * w; a22 += w * w;
        }
        const double det = a11 * a22 - a12 * a12;
        if (det > 1e-9) {
            for (int c = 0; c < 4; ++c) {
                double b1 = 0, b2 = 0;
                for (int i = 0; i < 16; ++i) {
                    const double w = kWeights[best.idx[i]] / 64.0;
                    b1 += (1 - w) * p[i][c]; b2 += w * p[i][c];
                }
                lo[c] = std::clamp((int)std::nearbyint((a22 * b1 - a12 * b2) / det), 0, 255);
                hi[c] = std::clamp((int)std::nearbyint((a11 * b2 - a12 * b1) / det), 0, 255);
            }
        }
    }
    // The first pixel's index must have its top bit clear: swap the endpoints if it does not.
    if (best.idx[0] >= 8) {
        for (int c = 0; c < 4; ++c) std::swap(best.e0[c], best.e1[c]);
        std::swap(best.pb0, best.pb1);
        for (int& i : best.idx) i = 15 - i;
    }
    std::memset(out, 0, 16);
    int pos = 0;
    auto put = [&](uint32_t v, int bits) {
        for (int b = 0; b < bits; ++b, ++pos)
            if (v >> b & 1) out[pos >> 3] |= uint8_t(1u << (pos & 7));
    };
    put(1u << 6, 7);                                   // mode 6
    for (int c = 0; c < 4; ++c) { put(best.e0[c], 7); put(best.e1[c], 7); }
    put(best.pb0, 1);
    put(best.pb1, 1);
    put(best.idx[0], 3);
    for (int i = 1; i < 16; ++i) put(best.idx[i], 4);
}

// Byte offset of block (x, y) in the tiled texture: 4 KiB tiles of 16 x 16 blocks, row-major, and
// inside a tile the block's bits in the order y0 y1 x0 x1 y2 x2 y3 x3.
size_t tiled_offset(int x, int y)
{
    static constexpr struct { bool is_x; int bit; } kEq[8] = {
        {false, 0}, {false, 1}, {true, 0}, {true, 1}, {false, 2}, {true, 2}, {false, 3}, {true, 3}};
    unsigned a = 0;
    for (int k = 0; k < 8; ++k) a |= unsigned(((kEq[k].is_x ? x % 16 : y % 16) >> kEq[k].bit) & 1) << k;
    const size_t tile = size_t(y / 16) * (kBlocks / 16) + x / 16;
    return tile * 4096 + a * 16;
}

// ---- the game's DirectStorage --------------------------------------------------------------------
// The title reads the texture with one DirectStorage request: zlib data from ttdb_ui.ttpf, inflated
// into its memory. Runners provide XCRDAPI.dll's interface (larp in its own code), and the title calls
// it through its objects' method tables; the plugin replaces two methods: opening a file (to know
// ttdb_ui.ttpf's file objects) and enqueuing a request. The texture's request is passed on reading
// the encoded picture from memory instead.

// A read request as the title builds it, 0x48 bytes.
struct DsRequest {
    uint64_t options;
    void* destination;
    uint64_t page_offset;
    uint32_t destination_size;
    uint32_t pad0;
    const void* source;          // a file object, or with kMemorySource an address
    uint64_t offset;
    uint32_t source_size;
    uint32_t intermediate_size;
    uint64_t tag;
    const char* name;
};
static_assert(sizeof(DsRequest) == 0x48, "DirectStorage request layout");

struct DsQueueDesc {
    uint64_t source_type;
    uint16_t capacity;
    int8_t priority;
    const char* name;
    uint64_t unknown;
};

constexpr uint64_t kZlib = 1;
constexpr uint64_t kBcpack = 0xFull << 1;
constexpr uint64_t kPageDestination = 1ull << 21;
constexpr uint64_t kMemorySource = 1ull << 22;

// GTA VI 1.0.2.1 (game_scarlett_master.exe): where XCRDAPI.dll!DStorageGetFactory's address is kept,
// and where the texture's compressed data lies in ttdb_ui.ttpf.
constexpr uintptr_t kGetFactoryIatRva = 0x6793FB8;
constexpr uint64_t kLogoOffset = 0xDE2B600;
constexpr uint32_t kLogoPacked = 55167;
constexpr GUID kFactoryIid = {0x62959D11, 0xD45F, 0x4884, {0xA0, 0xA3, 0xF7, 0x86, 0x2E, 0xA2, 0x43, 0xAE}};
constexpr int kOpenFileSlot = 4, kCreateQueueSlot = 10, kEnqueueSlot = 3;

using GetFactoryFn = HRESULT (*)(const GUID*, void**);
using OpenFileFn = HRESULT (*)(void*, const wchar_t*, const GUID*, void**);
using CreateQueueFn = HRESULT (*)(void*, const DsQueueDesc*, const GUID*, void**);
using EnqueueFn = void (*)(void*, const DsRequest*);

std::vector<uint8_t> g_picture;                // the encoded picture; set before g_have_picture
std::atomic<bool> g_have_picture{false};       // Custom's own logo is swapped only with a picture
std::mutex g_install_mutex;                    // the hooks go in once, for Custom's logo or the spares
bool g_installed = false;
std::atomic<OpenFileFn> g_open_file{nullptr};
std::atomic<EnqueueFn> g_enqueue{nullptr};
void** g_open_file_slot = nullptr;
void** g_enqueue_slot = nullptr;
std::atomic<void*> g_ui_files[8]{};            // ttdb_ui.ttpf's file objects, as they are opened
std::atomic<int> g_logged{0};
std::atomic<int> g_swapped{0};
std::atomic<bool> g_seen_read{false};

bool ends_with_ui_pool(const wchar_t* path)
{
    static constexpr wchar_t kName[] = L"ttdb_ui.ttpf";
    constexpr size_t n = sizeof(kName) / sizeof(kName[0]) - 1;
    const size_t len = std::wcslen(path);
    return len >= n && _wcsicmp(path + len - n, kName) == 0 && (len == n || path[len - n - 1] == L'\\' || path[len - n - 1] == L'/');
}

// ---- spare logo textures ------------------------------------------------------------------------
// A picture handed to the game's read of one spare texture (by its place in ttdb_ui.ttpf).
struct Claim {
    std::atomic<uint64_t> offset{0};   // set last: the hook only looks at published claims
    std::vector<uint8_t> picture;
    std::atomic<int> reads{0};
};
constexpr int kMaxClaims = 256;
Claim g_claims[kMaxClaims];
std::atomic<int> g_nclaims{0};
std::mutex g_pack_mutex;
std::vector<std::wstring> g_pack_paths;   // ttdb_ui.ttpf paths the game opened

const Claim* claim_for(const DsRequest& r)
{
    if (r.destination_size != kTexBytes || (r.options & (kMemorySource | kPageDestination))) return nullptr;
    const int n = g_nclaims.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_claims[i].offset.load(std::memory_order_acquire) == r.offset) {
            bool any_known = false, known = false;
            for (auto& slot : g_ui_files) {
                void* f = slot.load();
                if (!f) break;
                any_known = true;
                if (f == r.source) known = true;
            }
            return !any_known || known ? &g_claims[i] : nullptr;
        }
    return nullptr;
}

HRESULT hooked_open_file(void* factory, const wchar_t* path, const GUID* iid, void** out)
{
    const HRESULT hr = g_open_file.load()(factory, path, iid, out);
    if (SUCCEEDED(hr) && path && ends_with_ui_pool(path)) {
        std::lock_guard<std::mutex> lock(g_pack_mutex);
        if (g_pack_paths.size() < 8) g_pack_paths.emplace_back(path);
    }
    if (SUCCEEDED(hr) && path && out && *out && ends_with_ui_pool(path)) {
        for (auto& slot : g_ui_files) {
            void* expected = nullptr;
            if (slot.compare_exchange_strong(expected, *out)) break;
        }
    }
    return hr;
}

// 0: not the texture; 1: the texture's request from a known ttdb_ui.ttpf; 2: from a file not seen opened.
int logo_request(const DsRequest& r)
{
    if (r.offset != kLogoOffset || r.source_size != kLogoPacked || r.destination_size != kTexBytes) return 0;
    if (r.options & (kMemorySource | kPageDestination | kBcpack) || !(r.options & kZlib)) return 0;
    bool any_known = false;
    for (auto& slot : g_ui_files) {
        void* f = slot.load();
        if (!f) break;
        any_known = true;
        if (f == r.source) return 1;
    }
    return any_known ? 0 : 2;
}

void hooked_enqueue(void* queue, const DsRequest* request)
{
    const EnqueueFn next = g_enqueue.load();
    if (!g_seen_read.exchange(true)) g_log("logo: the game's DirectStorage reads now pass through the plugin");
    if (request && g_nclaims.load(std::memory_order_relaxed)) {
        if (const Claim* c = claim_for(*request)) {
            DsRequest mine = *request;
            mine.options = (request->options & ~(kZlib | kBcpack)) | kMemorySource;
            mine.source = c->picture.data();
            mine.offset = 0;
            mine.source_size = uint32_t(kTexBytes);
            mine.intermediate_size = 0;
            const int n = const_cast<Claim*>(c)->reads.fetch_add(1) + 1;
            g_log("logo: the game loads spare %llX (read %d); it gets its picture", (unsigned long long)c->offset.load(), n);
            next(queue, &mine);
            return;
        }
    }
    if (request && request->offset == kLogoOffset && g_have_picture.load(std::memory_order_acquire)) {
        if (const int how = logo_request(*request)) {
            DsRequest mine = *request;
            mine.options = (request->options & ~kZlib) | kMemorySource;
            mine.source = g_picture.data();
            mine.offset = 0;
            mine.source_size = uint32_t(kTexBytes);
            mine.intermediate_size = 0;
            if (g_swapped.fetch_add(1) < 4)
                g_log("logo: the game is loading the logo texture; it gets your picture%s",
                      how == 2 ? " (the pool file was opened before the plugin started; matched by position)" : "");
            next(queue, &mine);
            return;
        }
        if (g_logged.fetch_add(1) < 4)
            g_log("logo: a read at the logo's position that is not the logo (options %llX, %u -> %u bytes); left alone",
                  (unsigned long long)request->options, request->source_size, request->destination_size);
    }
    next(queue, request);
}

bool readable_ptr(const void* p, size_t n, bool exec)
{
    MEMORY_BASIC_INFORMATION mbi{};
    if (!p || !VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    if (exec && !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    return static_cast<const uint8_t*>(p) + n <= static_cast<const uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
}

// Calls into the runner, guarded: a runner that does not offer these the way larp does fails here
// instead of taking the game down.
HRESULT seh_get_factory(GetFactoryFn fn, void** out)
{
    __try {
        return fn(&kFactoryIid, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return E_FAIL;
    }
}

HRESULT seh_create_queue(CreateQueueFn fn, void* factory, const DsQueueDesc* desc, void** out)
{
    __try {
        return fn(factory, desc, nullptr, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return E_FAIL;
    }
}

bool patch_slot(void** slot, void* fn, void** old)
{
    DWORD prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &prot)) return false;
    *old = InterlockedExchangePointer(slot, fn);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), prot, &ignored);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return true;
}

// Finds the runner's DirectStorage methods and puts the hooks in. Empty on success, else why not.
std::string install_hooks()
{
    uint8_t* const game = find_game_base();
    if (!game) return "the game was not found in memory";
    auto** const iat = reinterpret_cast<void**>(game + kGetFactoryIatRva);
    if (!readable_ptr(iat, sizeof(void*), false)) return "the game's DirectStorage import is not readable (another game version?)";
    auto* const get_factory = reinterpret_cast<GetFactoryFn>(*iat);
    if (!readable_ptr(reinterpret_cast<void*>(get_factory), 1, true)) return "DirectStorage is not set up yet";

    void* factory = nullptr;
    if (FAILED(seh_get_factory(get_factory, &factory)) || !readable_ptr(factory, sizeof(void*), false))
        return "DirectStorage did not hand out its factory";
    auto** const factory_methods = *static_cast<void***>(factory);
    if (!readable_ptr(factory_methods, sizeof(void*) * (kCreateQueueSlot + 1), false)) return "DirectStorage's factory looks different";

    // A queue of our own shows the method table every queue shares. It stays open and empty.
    const DsQueueDesc desc{0, 128, 0, "custom-radio logo", 1};
    void* queue = nullptr;
    auto* const create_queue = reinterpret_cast<CreateQueueFn>(factory_methods[kCreateQueueSlot]);
    if (!readable_ptr(reinterpret_cast<void*>(create_queue), 1, true) ||
        FAILED(seh_create_queue(create_queue, factory, &desc, &queue)) || !readable_ptr(queue, sizeof(void*), false))
        return "DirectStorage did not make a queue";
    auto** const queue_methods = *static_cast<void***>(queue);
    if (!readable_ptr(queue_methods, sizeof(void*) * (kEnqueueSlot + 1), false) ||
        !readable_ptr(queue_methods[kEnqueueSlot], 1, true) || !readable_ptr(factory_methods[kOpenFileSlot], 1, true))
        return "DirectStorage's queue looks different";

    g_enqueue = reinterpret_cast<EnqueueFn>(queue_methods[kEnqueueSlot]);
    g_open_file = reinterpret_cast<OpenFileFn>(factory_methods[kOpenFileSlot]);
    void* old = nullptr;
    if (!patch_slot(&factory_methods[kOpenFileSlot], reinterpret_cast<void*>(&hooked_open_file), &old))
        return "cannot change DirectStorage's file method";
    g_open_file_slot = &factory_methods[kOpenFileSlot];
    if (!patch_slot(&queue_methods[kEnqueueSlot], reinterpret_cast<void*>(&hooked_enqueue), &old)) {
        patch_slot(g_open_file_slot, reinterpret_cast<void*>(g_open_file.load()), &old);
        g_open_file_slot = nullptr;
        return "cannot change DirectStorage's queue method";
    }
    g_enqueue_slot = &queue_methods[kEnqueueSlot];
    return {};
}

void remove_hooks()
{
    void* old = nullptr;
    if (g_enqueue_slot) patch_slot(g_enqueue_slot, reinterpret_cast<void*>(g_enqueue.load()), &old);
    if (g_open_file_slot) patch_slot(g_open_file_slot, reinterpret_cast<void*>(g_open_file.load()), &old);
    g_enqueue_slot = g_open_file_slot = nullptr;
}

void sleep_for(double seconds)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(seconds * 1000));
    while (!g_stop.load() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

std::string install_once()
{
    std::lock_guard<std::mutex> lock(g_install_mutex);
    if (g_installed) return {};
    std::string error = install_hooks();
    g_installed = error.empty();
    return error;
}

void worker(std::wstring path)
{
    std::string error;
    g_picture = custom_logo_encode(path, error);
    if (g_picture.empty()) {
        g_log("logo: %s; Custom shows the Thrillbilly logo instead", error.c_str());
        return;
    }
    g_have_picture.store(true, std::memory_order_release);
    // DirectStorage is set up early; give it a minute in case the plugin starts first.
    for (int tries = 0; !g_stop.load(); ++tries) {
        error = install_once();
        if (error.empty()) {
            g_log("logo: your picture is ready (%zu bytes); the game will get it when it loads the logo", g_picture.size());
            return;
        }
        if (tries >= 60) break;
        sleep_for(1.0);
    }
    if (!g_stop.load()) g_log("logo: %s; Custom shows the Thrillbilly logo instead", error.c_str());
}

} // namespace

std::vector<uint8_t> custom_logo_encode(const std::wstring& image_path, std::string& error)
{
    std::vector<uint8_t> rgba;
    if (!load_rgba(image_path, rgba, error)) return {};
    std::vector<uint8_t> tiled(kTexBytes);
    int px[16][4];
    for (int by = 0; by < kBlocks; ++by)
        for (int bx = 0; bx < kBlocks; ++bx) {
            for (int i = 0; i < 16; ++i) {
                const uint8_t* s = &rgba[(size_t(by * 4 + i / 4) * kSize + bx * 4 + i % 4) * 4];
                for (int c = 0; c < 4; ++c) px[i][c] = s[c];
            }
            encode_block(px, &tiled[tiled_offset(bx, by)]);
        }
    return tiled;
}

namespace {

// The index at the start of ttdb_ui.ttpf ("RDS5", GTA VI 1.0.2.1):
//   +0x04 u32 n1; +0x18 n1 blocks of 8 bytes: {u32 file offset / 0x100 (low 24 bits) | flags << 24,
//         u32 first 16 KiB chunk (low 16 bits, counting on past 0xFFFF) | size << 16}
//   then "ETPF", +0x08 u32 n2, +0x10 n2 textures of 16 bytes {u64 description (size, format),
//         u64 chunk * 4 + ... (low 20 bits; flags above)}, then the n2 textures' 64-bit ids, sorted.
// A texture's id is what a wheel station's UI record names as its logo.
uint32_t rd32le(const std::vector<uint8_t>& d, size_t o) { uint32_t v; std::memcpy(&v, &d[o], 4); return v; }
uint64_t rd64le(const std::vector<uint8_t>& d, size_t o) { uint64_t v; std::memcpy(&v, &d[o], 8); return v; }

bool parse_pack(const std::wstring& path, std::vector<LogoSpare>& out, std::string& error)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) { error = "cannot open the interface pack"; return false; }
    std::vector<uint8_t> d(0x100000);
    f.read(reinterpret_cast<char*>(d.data()), (std::streamsize)d.size());
    d.resize((size_t)f.gcount());
    if (d.size() < 0x100 || std::memcmp(d.data(), "RDS5", 4) != 0) { error = "not an RDS5 pack"; return false; }
    const uint32_t n1 = rd32le(d, 4);
    const size_t t1_end = 0x18 + size_t(n1) * 8;
    if (!n1 || t1_end + 0x1010 > d.size()) { error = "pack index too large"; return false; }
    size_t etpf = t1_end;
    while (etpf < t1_end + 0x1000 && std::memcmp(&d[etpf], "ETPF", 4) != 0) etpf += 4;
    if (std::memcmp(&d[etpf], "ETPF", 4) != 0) { error = "no texture table in the pack"; return false; }
    const uint32_t n2 = rd32le(d, etpf + 8);
    const size_t ents = etpf + 0x10, ids = ents + size_t(n2) * 16;
    if (!n2 || ids + size_t(n2) * 8 > d.size()) { error = "texture table too large"; return false; }
    std::vector<uint64_t> chunk(n1), offset(n1);
    uint64_t base = 0;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < n1; ++i) {
        const uint32_t a = rd32le(d, 0x18 + 8 * i), b = rd32le(d, 0x18 + 8 * i + 4);
        const uint32_t lo = b & 0xFFFF;
        if (i && lo < prev) base += 0x10000;
        prev = lo;
        chunk[i] = base + lo;
        offset[i] = uint64_t(a & 0xFFFFFF) * 0x100;
    }
    auto locate = [&](uint64_t a) -> uint64_t {
        const uint64_t c = (a & 0xFFFFF) >> 2;
        const auto it = std::lower_bound(chunk.begin(), chunk.end() - 1, c);
        return it != chunk.end() - 1 && *it == c ? offset[size_t(it - chunk.begin())] : 0;
    };
    // The logo's own description picks the textures that can hold a logo picture.
    uint64_t want = 0;
    for (uint32_t k = 0; k < n2 && !want; ++k)
        if (locate(rd64le(d, ents + 16 * k + 8)) == kLogoOffset) want = rd64le(d, ents + 16 * k);
    if (!want) { error = "the logo was not found in the pack (another game version?)"; return false; }
    // Some 16 KiB chunks start more than one texture, and the index doesn't say which block is whose:
    // only textures alone in their chunk (one texture, one block) are offered as spares.
    std::map<uint64_t, int> textures_in;
    for (uint32_t k = 0; k < n2; ++k) ++textures_in[(rd64le(d, ents + 16 * k + 8) & 0xFFFFF) >> 2];
    auto blocks_in = [&](uint64_t c) {
        const auto lo = std::lower_bound(chunk.begin(), chunk.end() - 1, c);
        return std::upper_bound(lo, chunk.end() - 1, c) - lo;
    };
    out.clear();
    for (uint32_t k = 0; k < n2; ++k) {
        if (rd64le(d, ents + 16 * k) != want) continue;
        const uint64_t a = rd64le(d, ents + 16 * k + 8), c = (a & 0xFFFFF) >> 2;
        if (textures_in[c] != 1 || blocks_in(c) != 1) continue;
        const uint64_t off = locate(a);
        if (off && off != kLogoOffset) out.push_back({rd64le(d, ids + 8 * k), off});
    }
    return true;
}

std::vector<std::wstring> pack_candidates()
{
    std::vector<std::wstring> c;
    {
        std::lock_guard<std::mutex> lock(g_pack_mutex);
        c = g_pack_paths;
    }
    // Vodka: game-dir.txt next to the runner names the game folder.
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        std::wstring dir(exe, n);
        dir.resize(dir.find_last_of(L"\\/") + 1);
        std::ifstream g(dir + L"game-dir.txt");
        std::string line;
        if (g && std::getline(g, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) c.push_back(std::wstring(line.begin(), line.end()) + L"\\data\\ttdb\\ui\\ttdb_ui.ttpf");
        }
    }
    return c;
}

} // namespace

std::vector<LogoSpare> custom_logo_spares(std::string& error)
{
    static std::vector<LogoSpare> cached;
    if (!cached.empty()) return cached;
    std::string why = "the game's interface pack was not found";
    for (const auto& path : pack_candidates()) {
        std::vector<LogoSpare> s;
        std::string e;
        if (parse_pack(path, s, e) && !s.empty()) { cached = std::move(s); return cached; }
        why = e;
    }
    error = why;
    return {};
}

std::string custom_logo_hooks(LogFn log)
{
    if (!g_log) g_log = log;
    return install_once();
}

bool custom_logo_claim(uint64_t offset, const std::vector<uint8_t>& picture)
{
    if (picture.size() != kTexBytes) return false;
    const int n = g_nclaims.load();
    for (int i = 0; i < n; ++i)
        if (g_claims[i].offset.load() == offset) return false;   // taken: the game may have it already
    if (n >= kMaxClaims) return false;
    g_claims[n].picture = picture;
    g_claims[n].offset.store(offset, std::memory_order_release);
    g_nclaims.store(n + 1, std::memory_order_release);
    return true;
}

int custom_logo_reads(uint64_t offset)
{
    const int n = g_nclaims.load();
    for (int i = 0; i < n; ++i)
        if (g_claims[i].offset.load() == offset) return g_claims[i].reads.load();
    return -1;
}

bool custom_logo_start(LogFn log, const std::wstring& image_path)
{
    if (g_thread.joinable()) return false;
    g_log = log;
    g_stop = false;
    g_thread = std::thread(worker, image_path);
    return true;
}

void custom_logo_stop()
{
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    std::lock_guard<std::mutex> lock(g_install_mutex);
    remove_hooks();
    g_installed = false;
}

} // namespace fm
