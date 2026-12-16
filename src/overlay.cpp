// overlay.cpp  --  the song progress bar under the radio wheel's song lines.
//
// Drawn in a small click-through, always-on-top layered window placed over the game window (the
// same kind of overlay the VISE menu uses), so it needs no render hook and no other plugin.
// Its own thread draws; the game tick only hands over the numbers with overlay_update().

#include "overlay.hpp"
#include "radio_hud.hpp"
#include "menu_stock_assets.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <cstddef>
#include <vector>

#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi.h>
#undef small // RPC headers define this as char; the menu uses Face::small.

void gta6cr_uninstall_size_watch();   // below: the swap chain size watch

namespace fm {
namespace {

std::mutex g_mu;
OverlayState g_state;
uint64_t g_update_ms=0; // protected by g_mu
std::thread g_thread;
std::atomic<bool> g_quit{false};
LogFn g_log = nullptr;

// ---- VISE overlay draw bridge (vise_luau.h, vise_luau_ui_bridge_v1) -----------------------
// With enable_overlay=true, VISE draws an ImGui overlay INTO the game's frame and hands its
// draw functions to the first loaded plugin that exports vise_luau_set_ui_bridge, then calls
// that plugin's vise_luau_dispatch_ui every rendered frame. Plugins load in name order, so this
// one (gta6-...) is first: it draws the bars that way (they then show up in recordings) and
// passes both calls on, so other plugins (speedometer.asi, vise-luau.asi) keep working.
struct UiBridge {
    uint32_t size;
    void* ctx;
    void* begin_window; void* end_window; void* text; void* button; void* checkbox;
    void* slider_float; void* slider_int; void* separator; void* same_line;
    void* push_color; void* pop_color;
    void(__cdecl* draw_rect)(void*, float, float, float, float, float, float, float, float, float);
    void(__cdecl* draw_text)(void*, float, float, const char*, float, float, float, float);
    void(__cdecl* draw_line)(void*, float, float, float, float, float, float, float, float, float);
    int(__cdecl* draw_image)(void*, const char*, float, float, float, float, float, float, float, float);
    uint32_t(__cdecl* load_font)(void*, const char*, float);
    void* push_font; void* pop_font;
    void(__cdecl* measure_text)(void*, const char*, uint32_t, float*, float*);
    void(__cdecl* draw_text_ex)(void*, float, float, const char*, float, float, float, float, uint32_t);
    // VISE 0.5+: RGBA canvases we fill ourselves (see Sprite below).
    uint32_t(__cdecl* create_canvas)(void*, uint32_t, uint32_t);
    int(__cdecl* update_canvas)(void*, uint32_t, const uint8_t*, size_t, uint32_t);
    int(__cdecl* draw_canvas)(void*, uint32_t, float, float, float, float, float, float, float, float);
    void(__cdecl* destroy_canvas)(void*, uint32_t);
};
using SetBridgeFn = int(__cdecl*)(const UiBridge*);
using DispatchFn = int(__cdecl*)(int);

std::atomic<const UiBridge*> g_bridge{nullptr};
std::atomic<unsigned long long> g_bridge_frame_ms{0};   // last frame drawn through the bridge
std::atomic<bool> g_reload_fonts{false};
std::mutex g_assets_mu;
std::string g_asset_prefix;     // see overlay_set_assets
bool g_game_font = true;
std::atomic<bool> g_luau_bound{false};   // vise-luau handed us its bridge (it then calls the draw itself)
thread_local int g_depth = 0;                           // re-entry through another forwarding plugin

// Other loaded plugins exporting both bridge functions, in load order (never this one).
int next_plugins(SetBridgeFn* sets, DispatchFn* dispatches, int max)
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&next_plugins), &self);
    HMODULE mods[512] = {};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) return 0;
    int n = 0;
    for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 512 && n < max; ++i) {
        if (mods[i] == self) continue;
        auto set = reinterpret_cast<SetBridgeFn>(GetProcAddress(mods[i], "vise_luau_set_ui_bridge"));
        auto disp = reinterpret_cast<DispatchFn>(GetProcAddress(mods[i], "vise_luau_dispatch_ui"));
        if (set && disp) { sets[n] = set; dispatches[n] = disp; ++n; }
    }
    return n;
}

bool game_candidate(HWND w)
{
    if(!w || !IsWindow(w) || !IsWindowVisible(w) || GetWindow(w,GW_OWNER))return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if(pid!=GetCurrentProcessId() || (GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_NOACTIVATE))return false;
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    if(!wcscmp(cls,L"GTA6CR_Overlay"))return false;
    RECT r{};
    return GetClientRect(w,&r) && r.right>=320 && r.bottom>=180;
}

BOOL CALLBACK find_game_window(HWND w, LPARAM out)
{
    if(!game_candidate(w))return TRUE;
    auto& best=*reinterpret_cast<HWND*>(out);
    RECT a{},b{};
    GetClientRect(w,&a);
    if(!best || !GetClientRect(best,&b) || a.right*a.bottom>b.right*b.bottom)best=w;
    return TRUE;
}

std::string mmss(double t)
{
    const int s = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}

struct Canvas {
    int w = 0, h = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    uint32_t* px = nullptr;      // BGRA, premultiplied
    HDC mdc = nullptr;           // text mask
    HBITMAP mbmp = nullptr, mold = nullptr;
    uint32_t* mask = nullptr;

    bool resize(int nw, int nh)
    {
        if(nw<=0 || nh<=0)return false;
        if (nw == w && nh == h) return true;
        free();
        w = nw;
        h = nh;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
        old = (HBITMAP)SelectObject(dc, bmp);
        mdc = CreateCompatibleDC(screen);
        mbmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&mask), nullptr, 0);
        mold = (HBITMAP)SelectObject(mdc, mbmp);
        ReleaseDC(nullptr, screen);
        if(!px || !mask || !old || !mold){free();return false;}
        return true;
    }
    void free()
    {
        if (dc) { if(old)SelectObject(dc, old); DeleteDC(dc); }
        if (mdc) { if(mold)SelectObject(mdc, mold); DeleteDC(mdc); }
        if(bmp)DeleteObject(bmp);
        if(mbmp)DeleteObject(mbmp);
        bmp=mbmp=old=mold=nullptr;
        dc = mdc = nullptr;
        px = mask = nullptr;
        w = h = 0;
    }
};

// Premultiplied "over" of color (r,g,b) with alpha a (0..1).
inline void blend(uint32_t& d, float r, float g, float b, float a)
{
    if (a <= 0.f) return;
    const float ia = 1.f - a;
    const float db = (float)(d & 0xFF), dg = (float)((d >> 8) & 0xFF), dr = (float)((d >> 16) & 0xFF),
                da = (float)(d >> 24);
    const uint32_t ob = (uint32_t)std::lround(b * a * 255.f + db * ia);
    const uint32_t og = (uint32_t)std::lround(g * a * 255.f + dg * ia);
    const uint32_t orr = (uint32_t)std::lround(r * a * 255.f + dr * ia);
    const uint32_t oa = (uint32_t)std::lround(a * 255.f + da * ia);
    d = ob | og << 8 | orr << 16 | oa << 24;
}

// Plain filled rectangle (r,g,b,a 0..1), clipped to the canvas.
void fill_rect(Canvas& c, float x, float y, float w, float h, float r, float g, float b, float a)
{
    const int x0 = std::max(0, (int)std::lround(x)), y0 = std::max(0, (int)std::lround(y));
    const int x1 = std::min(c.w, (int)std::lround(x + w)), y1 = std::min(c.h, (int)std::lround(y + h));
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) blend(c.px[yy * c.w + xx], r, g, b, a);
}

std::wstring hud_text(const std::string& s){
    std::wstring w(s.size(),0);
    if(!s.empty())w.resize(MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),int(w.size())));
    return w;
}
// Text size with a font, measured on a scratch DC.
SIZE text_extent(HFONT font, const std::string& t)
{
    SIZE sz{};
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ of = SelectObject(dc, font);
    const auto str=hud_text(t);
    GetTextExtentPoint32W(dc,str.data(),int(str.size()),&sz);
    SelectObject(dc, of);
    DeleteDC(dc);
    return sz;
}

// A see-through, click-through window on top of the game (the bars' fallback when VISE does not draw).
HWND make_layer_window(const wchar_t* cls)
{
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls, L"",
                           WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

bool present(HWND wnd, Canvas& c, int x, int y, BYTE opacity=255)
{
    POINT dst{x, y}, src{0, 0};
    SIZE size{c.w, c.h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    const bool ok=UpdateLayeredWindow(wnd,screen,&dst,&size,c.dc,&src,0,&bf,ULW_ALPHA)!=FALSE;
    const auto error=ok?0:GetLastError();
    ReleaseDC(nullptr, screen);
    if(!ok && g_log){
        static uint64_t retry_log=0;
        if(GetTickCount64()>=retry_log){
            retry_log=GetTickCount64()+10000;
            g_log("radio HUD: window update failed (%lu); retrying",error);
        }
    }
    return ok;
}

// Draws text through a grayscale mask (GDI can't write alpha): soft shadow, then white
// (or the grey `shade`, without the shadow when `shadow` is false).
void text(Canvas& c, HFONT font, const std::string& s, int x, int y, int align, float fade = 1.f, float shade = 1.f,
          bool shadow = true)
{
    memset(c.mask, 0, (size_t)c.w * c.h * 4);
    HGDIOBJ of = SelectObject(c.mdc, font);
    SetBkMode(c.mdc, TRANSPARENT);
    SetTextColor(c.mdc, RGB(255, 255, 255));
    SIZE sz{};
    const auto str=hud_text(s);
    GetTextExtentPoint32W(c.mdc,str.data(),int(str.size()),&sz);
    const int tw = (int)sz.cx, th = (int)sz.cy;
    const int tx = align == 1 ? x - tw : align == 2 ? x - tw / 2 : x;
    const int ty = y - th / 2;
    TextOutW(c.mdc,tx,ty,str.data(),int(str.size()));
    SelectObject(c.mdc, of);
    const int sh = std::max(1, th / 14);   // shadow offset
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        const int ox = pass == 0 ? sh : 0, oy = pass == 0 ? sh : 0;
        const float v = pass == 0 ? 0.f : shade, k = (pass == 0 ? 0.6f : 1.f) * fade;
        for (int yy = std::max(0, ty); yy < std::min(c.h, ty + th); ++yy) {
            const int dy = yy + oy;
            if (dy < 0 || dy >= c.h) continue;
            for (int xx = std::max(0, tx); xx < std::min(c.w, tx + tw); ++xx) {
                const int dx = xx + ox;
                if (dx < 0 || dx >= c.w) continue;
                const uint32_t m = c.mask[yy * c.w + xx];
                const uint32_t cov = std::max({m & 0xFF, (m >> 8) & 0xFF, (m >> 16) & 0xFF});
                if (cov) blend(c.px[dy * c.w + dx], v, v, v, k * cov / 255.f);
            }
        }
    }
}

// The song's picture into the fallback window's canvas (premultiplied BGRA), scaled to size x size.
// The scaled pixels of the last picture are kept, so a fade doesn't decode it again.
void draw_art(Canvas& canvas,const std::wstring& file,int x,int y,int size,float fade)
{
    static std::wstring last_file;
    static int last_size=0;
    static std::vector<uint32_t> pix;
    if(file.empty() || size<=0)return;
    if(file!=last_file || size!=last_size){
        last_file=file;
        last_size=size;
        pix.clear();
        static thread_local bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)) || true;
        (void)com;
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scale;
        ComPtr<IWICFormatConverter> conv;
        std::vector<uint32_t> p(size_t(size)*size);
        if(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) &&
           SUCCEEDED(wic->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&dec)) &&
           SUCCEEDED(dec->GetFrame(0,&frame)) && SUCCEEDED(wic->CreateBitmapScaler(&scale)) &&
           SUCCEEDED(scale->Initialize(frame.Get(),UINT(size),UINT(size),WICBitmapInterpolationModeFant)) &&
           SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
           SUCCEEDED(conv->Initialize(scale.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0.0,WICBitmapPaletteTypeCustom)) &&
           SUCCEEDED(conv->CopyPixels(nullptr,UINT(size)*4,UINT(p.size()*4),reinterpret_cast<BYTE*>(p.data()))))
            pix=std::move(p);
    }
    if(pix.empty())return;
    (void)fade;   // the window's own alpha fades the whole card
    for(int j=0;j<size;++j){
        const int cy=y+j;
        if(cy<0 || cy>=canvas.h)continue;
        for(int i=0;i<size;++i){
            const int cx=x+i;
            if(cx<0 || cx>=canvas.w)continue;
            const uint32_t s=pix[size_t(j)*size+i];
            const uint32_t a=s>>24;
            uint32_t& d=canvas.px[size_t(cy)*canvas.w+cx];
            if(a==255){d=s;continue;}
            // s over d, both premultiplied.
            uint32_t out=0;
            for(int k=0;k<32;k+=8){
                const uint32_t sc=(s>>k)&255,dc=(d>>k)&255;
                out|=std::min<uint32_t>(255,sc+dc*(255-a)/255)<<k;
            }
            d=out;
        }
    }
}

// VISE keeps every picture it has drawn until the game closes, in slots it shares with the button
// icons and other mods: at most this many different song pictures per session.
bool art_drawable(const std::string& path)
{
    static std::vector<std::string> seen;
    static bool told=false;
    if(std::find(seen.begin(),seen.end(),path)!=seen.end())return true;
    if(seen.size()>=48){
        if(!told && g_log)g_log("bar: 48 song pictures shown this session; new ones show after a restart");
        told=true;
        return false;
    }
    seen.push_back(path);
    return true;
}

const menu::StockFaces& hud_assets()
{
    static const menu::StockFaces assets(menu::stock_local_theme(true));
    return assets;
}

void draw_glyph(Canvas& canvas,HFONT font,const hud::Glyph& g)
{
    const auto& icons=hud_assets();
    if(g.image && icons.draw_prompt(canvas.dc,int(g.x+(g.w-g.h)*.5f+.5f),int(g.y+.5f),int(g.h+.5f),g.image,3,255)){
        GdiFlush();
        return;
    }
    hud::keycap(g,[&](float x,float y,float w,float h,float shade,float radius){
        if(radius<=0){fill_rect(canvas,x,y,w,h,shade,shade,shade,1);return;}
        const float r=std::min({radius,w*.5f,h*.5f});
        for(int j=std::max(0,int(y));j<std::min(canvas.h,int(std::ceil(y+h)));++j){
            const float dy=std::max(0.f,std::abs(j+.5f-y-h*.5f)-h*.5f+r);
            for(int i=std::max(0,int(x));i<std::min(canvas.w,int(std::ceil(x+w)));++i){
                const float dx=std::max(0.f,std::abs(i+.5f-x-w*.5f)-w*.5f+r);
                const float alpha=std::clamp(r+.5f-std::sqrt(dx*dx+dy*dy),0.f,1.f);
                blend(canvas.px[j*canvas.w+i],shade,shade,shade,alpha);
            }
        }
    },[&](float x,float y,const std::string& label){
        text(canvas,font,label,int(x+.5f),int(y+g.th*.5f+.5f),0,1,.08f,false);
    });
}

// The HUD's faces as game_font says: the game's own (radio-menu-theme) or Barlow (fonts\).
bool hud_game_font()
{
    std::lock_guard<std::mutex> lk(g_assets_mu);
    return g_game_font;
}
const wchar_t* hud_face(bool heading)
{
    if (hud_game_font())
        if (const auto f = hud_assets().face(heading ? 2 : 1)) return f;
    static const bool barlow = [] {
        const auto d = hud_assets().theme.parent_path() / L"fonts";
        const bool a = AddFontResourceExW((d / L"Barlow-SemiBold.ttf").c_str(), FR_PRIVATE, nullptr) > 0;
        const bool b = AddFontResourceExW((d / L"BarlowCondensed-Bold.ttf").c_str(), FR_PRIVATE, nullptr) > 0;
        return a && b;
    }();
    if (barlow) return heading ? L"Barlow Condensed" : L"Barlow SemiBold";
    return heading ? L"Bahnschrift Condensed" : L"Segoe UI Semibold";
}
int hud_heading_weight()
{
    // The theme's heading face is bold already; Barlow Condensed is asked for in bold.
    return hud_game_font() && hud_assets().face(2) && !hud_assets().bundled[1] ? FW_NORMAL : FW_BOLD;
}
HFONT hud_font(bool heading, int px)
{
    return CreateFontW(-px, 0, 0, 0, heading ? hud_heading_weight() : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, hud_face(heading));
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void run()
{
    // Pixel-exact positions regardless of the process DPI mode.
    using SetCtxFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto f = reinterpret_cast<SetCtxFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext")))
        f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GTA6CR_Overlay";
    RegisterClassW(&wc);
    HWND wnd=nullptr, pnl=nullptr, srcw=nullptr, npw=nullptr;
    uint64_t repair_at=0;
    hud::Route last_route=hud::Route::waiting;
    uint64_t report_at=0;
    Canvas pcanvas, scanvas, ncanvas;
    HFONT pfont = nullptr, tfont = nullptr, hfont = nullptr, label_font = nullptr;
    int pfont_px = 0;
    bool pfont_game = true;
    bool pvis = false, svis = false, nvis = false;
    std::string pkey, skey, nkey;

    Canvas canvas;
    HFONT font = nullptr;
    int font_px = 0;
    HWND game = nullptr;
    bool visible = false;
    std::string last_key;

    while (!g_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);

        OverlayState s;
        uint64_t tick;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            s = g_state;
            tick=g_update_ms;
        }
        const auto now=GetTickCount64();
        if(now>=repair_at || (!game && now+1800>=repair_at)){
            // A runner can recreate its top-level window during a mode switch.
            // Keep the window already found while it still qualifies: a trainer or another mod's own
            // window of the same size made the HUD jump between the two (issue #60).
            const auto next=game && game_candidate(game) ? game : static_cast<HWND>(overlay_game_window());
            if(game!=next){
                game=next;
                pkey.clear();nkey.clear();skey.clear();last_key.clear();
            }
            auto repair=[&](HWND& window,bool& shown,std::string& key){
                if(window && GetWindowThreadProcessId(window,nullptr)==GetCurrentThreadId())return;
                window=make_layer_window(wc.lpszClassName);
                shown=false;
                key.clear();
            };
            repair(wnd,visible,last_key);repair(pnl,pvis,pkey);
            repair(srcw,svis,skey);repair(npw,nvis,nkey);
            if(g_log && (!repair_at || !wnd || !pnl || !srcw || !npw))
                g_log("radio HUD: overlay windows bar=%d controls=%d note=%d track=%d",
                      !!wnd,!!pnl,!!srcw,!!npw);
            repair_at=now+2000;
        }
        if(game && !game_candidate(game))game=nullptr;
        DWORD fg_pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &fg_pid);
        RECT rc{};
        POINT org{0, 0};
        const bool have = game && GetClientRect(game, &rc) && ClientToScreen(game, &org) && rc.right > 0 && rc.bottom > 0;
        // Volume bar: fully visible for vol_hold_s after a change, then fades out over 0.5 s.
        float vol_k = 0.f;
        if (s.vol_ms) {
            const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
            vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
        }
        const float reveal=s.wheel_fade.sample(GetTickCount64());
        const BYTE opacity=BYTE(std::lround(reveal*255.f));
        const bool song = s.show && s.len_s > 0;
        const auto drawn=g_bridge_frame_ms.load();
        const auto route=hud::route(now,drawn,tick);
        if(route!=last_route && g_log && now>=report_at){
            g_log("radio HUD: renderer=%s%s",route==hud::Route::bridge?"VISE":
                  route==hud::Route::waiting?"waiting for game":"window",
                  drawn && route==hud::Route::layers?" (VISE frames stopped)":"");
            last_route=route;
            report_at=now+1000;
        }
        const bool ingame=route==hud::Route::layers && have && !IsIconic(game) && fg_pid==GetCurrentProcessId();
        const bool show = ingame && wnd && opacity && (song || vol_k > 0);

        // Font for the controls box and the source note, sized to the window.
        if (have) {
            const int cpx = hud::card_px(float(rc.right),float(rc.bottom));
            const bool game_font = hud_game_font();
            if (cpx != pfont_px || game_font != pfont_game || !pfont || !tfont) {
                pfont_game = game_font;
                font_px = 0;   // the times' font too
                if (pfont) DeleteObject(pfont);
                pfont = hud_font(false, cpx);
                // Keep keycap text separate so changing the captions never changes its metrics.
                auto condensed=[&](HFONT& handle,float scale){
                    if(handle)DeleteObject(handle);
                    handle=hud_font(true,int(std::lround(cpx*scale)));
                };
                condensed(label_font,1.15f);
                condensed(hfont,1.28f);
                condensed(tfont,1.38f);
                pfont_px = cpx;
                pkey.clear();
                skey.clear();
                nkey.clear();
            }
        }
        // "Now playing" card: np_hold_s, then a 0.5 s fade.
        float np_k = 0.f;
        if (s.np_ms && !s.np_title.empty()) {
            const float age = (GetTickCount64() - s.np_ms) / 1000.f;
            np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
        }
        const bool ctl=ingame && pnl && pfont && opacity && s.wheel_open && !s.controls.empty();
        const bool playing=ingame && npw && np_k>0 && pfont && tfont;
        HFONT faces[]={label_font?label_font:pfont,tfont,hfont?hfont:tfont,pfont};
        auto cards=hud::layout(s,float(rc.right),float(rc.bottom),ctl,playing,
            [&](hud::Face face,const std::string& t){
                const SIZE sz=text_extent(faces[face],t);
                return hud::Size{float(sz.cx),float(sz.cy)};
            });
        auto panel=[&](HWND wnd,Canvas& canvas,const hud::Card& card,std::string& last,float fade){
            const int x=org.x+int(card.x), y=org.y+int(card.y);
            std::string key=std::to_string(x)+","+std::to_string(y)+","+std::to_string(card.w)+","+
                            std::to_string(card.h)+","+std::to_string(int(std::lround(fade*255)));
            for(const auto& t:card.labels)key+="|"+t.text;
            for(const auto& g:card.glyphs)key+="|"+g.key+(g.image?g.image:"");
            if(card.art_s>0)key+="|art:"+s.np_art;
            if(key==last)return;
            last.clear();
            if(!canvas.resize(int(card.w),int(card.h)))return;
            memset(canvas.px,0,size_t(canvas.w)*canvas.h*4);
            for(const auto& b:card.boxes)fill_rect(canvas,b.x,b.y,b.w,b.h,b.r,b.g,b.b,b.a);
            for(const auto& t:card.labels)
                text(canvas,faces[t.face],t.text,int(t.x+.5f),int(t.y+t.height*.5f+.5f),0,1.f,t.shade,false);
            for(const auto& glyph:card.glyphs)draw_glyph(canvas,pfont,glyph);
            if(card.art_s>0)draw_art(canvas,s.np_art_file,int(card.art_x+.5f),int(card.art_y+.5f),int(card.art_s+.5f),fade);
            if(present(wnd,canvas,x,y,BYTE(std::lround(fade*255))))last=key;
        };
        if (!playing) {
            if (nvis) { ShowWindow(npw, SW_HIDE); nvis = false; nkey.clear(); }
        } else {
            panel(npw,ncanvas,cards.track,nkey,np_k);
            if (!nvis) {
                SetWindowPos(npw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                nvis = true;
            }
        }
        if (!ctl) {
            if (pvis) { ShowWindow(pnl, SW_HIDE); pvis = false; pkey.clear(); }
        } else {
            panel(pnl,pcanvas,cards.controls,pkey,reveal);
            if (!pvis) {
                SetWindowPos(pnl, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                pvis = true;
            }
        }

        // "Source: ..." note above the song bar, 2.5 s then a 0.5 s fade.
        float src_k = 0.f;
        if (s.source_ms && !s.source.empty()) {
            const float age = (GetTickCount64() - s.source_ms) / 1000.f;
            src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
        }
        if(s.wheel_source)src_k*=reveal;
        if (!(ingame && srcw && src_k > 0 && pfont)) {
            if (svis) { ShowWindow(srcw, SW_HIDE); svis = false; skey.clear(); }
        } else {
            const std::string& t = s.source;
            const SIZE ts = text_extent(pfont, t);
            const int w = ts.cx + (int)(ts.cy * 1.2f), h = (int)(ts.cy * 1.5f);
            const float bxs = s.x * rc.right, bws = s.w * rc.right, bys = s.y * rc.bottom;
            const int x = org.x + (int)(bxs + bws / 2 - w / 2.f), y = org.y + (int)(bys - ts.cy * 2.6f);
            const int k = (int)(src_k * 32);
            const std::string key = t + "|" + std::to_string(x) + "," + std::to_string(y) + "|" + std::to_string(k);
            if (key != skey && scanvas.resize(w,h)) {
                memset(scanvas.px, 0, (size_t)w * h * 4);
                fill_rect(scanvas, 0, 0, (float)w, (float)h, 0, 0, 0, 0.55f * src_k);
                text(scanvas, pfont, t, (int)(ts.cy * 0.6f), h / 2, 0, src_k);
                if(present(srcw,scanvas,x,y))skey=key;
                else skey.clear();
            }
            if (!svis) {
                SetWindowPos(srcw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                svis = true;
            }
        }
        if (!show) {
            if (visible) { ShowWindow(wnd, SW_HIDE); visible = false; last_key.clear(); }
            continue;
        }

        const int sw = rc.right, sh = rc.bottom;
        const float bx = s.x * sw, by = s.y * sh, bw = s.w * sw, bh = std::max(3.f, s.h * sh);
        const int fpx = std::max(12, (int)std::lround(sh * s.text_size));
        if (fpx != font_px || !font) {
            if (font) DeleteObject(font);
            font = hud_font(false, fpx);
            font_px = fpx;
        }
        const float vh = std::max(40.f, s.vol_h * sh), vw = std::max(4.f, bh * 1.6f);
        const float vgap = fpx * 0.9f;                       // song bar -> volume bar
        const int pad = fpx * 7;                             // room for the times and the LT / RT prompts
        const int top = fpx;                                 // room above the song bar
        const int ww = (int)std::ceil(bw) + pad * 2;
        const int wh = top + (int)std::ceil(bh + vgap + vh) + fpx * 2;
        const int wx = org.x + (int)std::floor(bx) - pad, wy = org.y + (int)std::floor(by) - top;

        // Redraw only when something visible changed.
        const double pos = song ? std::clamp(s.pos_s, 0.0, s.len_s) : 0.0;
        const int fill_px = song ? (int)std::lround(bw * pos / s.len_s) : 0;
        const int vol_a = (int)(vol_k * 32);
        char key[200];
        snprintf(key, sizeof key, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%08x%08x,%d,%d", wx, wy, ww, wh, song, fill_px, (int)pos,
                 (int)s.len_s, s.vol, vol_a, *reinterpret_cast<const uint32_t*>(s.fill),
                 *reinterpret_cast<const uint32_t*>(s.back), (int)s.xbox_names, (int)s.seek_prompts);
        // Alpha changes even while the song position rounds to the same pixel.
        const std::string frame_key=std::string(key)+","+std::to_string(opacity);
        if (frame_key != last_key) {
            last_key.clear();
            if(!canvas.resize(ww,wh))continue;
            memset(canvas.px, 0, (size_t)ww * wh * 4);
            const float x0 = (float)pad, cy = top + bh / 2.f;
            auto paint=[&](const hud::Box& b){fill_rect(canvas,b.x,b.y,b.w,b.h,b.r,b.g,b.b,b.a);};
            if (song) {
                hud::meter(s,false,x0,float(top),bw,bh,float(pos/s.len_s),1,paint);
                const int gap = std::max(6, fpx / 2);
                const std::string lt = mmss(pos), rt = mmss(s.len_s);
                text(canvas, font, lt, (int)x0 - gap, (int)cy, 1);
                text(canvas, font, rt, (int)(x0 + bw) + gap, (int)cy, 0);
                if(s.seek_prompts && pfont)hud::triggers(s.xbox_names,
                    x0-2*gap-text_extent(font,lt).cx,x0+bw+2*gap+text_extent(font,rt).cx,cy,
                    [&](const std::string& t){
                        const auto sz=text_extent(pfont,t);
                        return hud::Size{float(sz.cx),float(sz.cy)};
                    },[&](const hud::Glyph& g){draw_glyph(canvas,pfont,g);});
            }
            if (vol_a > 0) {
                const float k = vol_a / 32.f;
                const float vx = x0 + bw / 2.f, vtop = top + bh + vgap, vbot = vtop + vh;
                hud::meter(s,true,vx-vw*.5f,vtop,vw,vh,s.vol/100.f,k,paint);
                text(canvas, font, std::to_string(s.vol), (int)vx, (int)(vbot + fpx * 0.9f), 2, k);
            }

            if(present(wnd,canvas,wx,wy,opacity))last_key=frame_key;
        }
        if (!visible) {
            SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            visible = true;
        }
    }
    canvas.free();
    pcanvas.free();
    scanvas.free();
    ncanvas.free();
    if (font) DeleteObject(font);
    if (pfont) DeleteObject(pfont);
    if (hfont) DeleteObject(hfont);
    if (label_font) DeleteObject(label_font);
    if (tfont) DeleteObject(tfont);
    if (pnl) DestroyWindow(pnl);
    if (srcw) DestroyWindow(srcw);
    if (npw) DestroyWindow(npw);
    DestroyWindow(wnd);
}

} // namespace

void* overlay_game_window()
{
    HWND g = nullptr;
    EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&g));
    return g;
}

void overlay_start(LogFn log)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_quit = false;
    g_thread = std::thread(run);
}

void overlay_stop()
{
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
    gta6cr_uninstall_size_watch();
}

void overlay_update(const OverlayState& s)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_state = s;
    g_update_ms=GetTickCount64();
}

} // namespace fm

// ---- drawing through the VISE overlay (render thread) -------------------------------------
namespace {

std::string mmss2(double t)
{
    const int v = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", v / 60, v % 60);
    return b;
}

HWND g_bridge_game = nullptr;

// ---- our own pictures on VISE's overlay ----------------------------------------------------------
// Each panel and each line of text is drawn by us (GDI, as the window overlay does) into an RGBA
// canvas VISE shows: VISE's own font loading breaks its text (see bridge_draw). A canvas is made a
// little bigger than needed so small changes (a time, a song title) reuse it, and uploaded only when
// what it shows changes.
struct Sprite {
    uint32_t id = 0;
    int w = 0, h = 0;
    std::string key;
    bool failed = false;
};
Sprite g_track, g_controls, g_time_l, g_time_r, g_source, g_volume;
constexpr int kGlyphSprites = 4;
Sprite g_glyphs[kGlyphSprites];
const fm::UiBridge* g_sprite_bridge = nullptr;   // the bridge the canvases were made with
fm::Canvas g_scratch;
std::vector<uint8_t> g_rgba;

void sprites_reset(const fm::UiBridge* b)
{
    Sprite* all[] = {&g_track, &g_controls, &g_time_l, &g_time_r, &g_source, &g_volume,
                     &g_glyphs[0], &g_glyphs[1], &g_glyphs[2], &g_glyphs[3]};
    for (Sprite* sp : all) {
        if (sp->id && b && b->destroy_canvas) b->destroy_canvas(b->ctx, sp->id);
        *sp = Sprite{};
    }
}

// Shows sprite `sp` at x, y (its own pixel size) with alpha `a`, painting it first when `key` changed.
// False if VISE couldn't take it (the caller then draws the plain way).
template <class Paint>
bool sprite_draw(const fm::UiBridge* b, Sprite& sp, const std::string& key, int w, int h, Paint paint, float x, float y,
                 float a)
{
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || sp.failed) return false;
    if (g_sprite_bridge != b) {
        sprites_reset(nullptr);   // a new bridge: the old canvases went with the old overlay
        g_sprite_bridge = b;
    }
    if (key != sp.key || !sp.id) {
        if (!sp.id || w > sp.w || h > sp.h) {
            if (sp.id) b->destroy_canvas(b->ctx, sp.id);
            sp.w = std::min(1024, (w + 31) / 32 * 32);
            sp.h = std::min(1024, (h + 15) / 16 * 16);
            sp.id = b->create_canvas(b->ctx, uint32_t(sp.w), uint32_t(sp.h));
            if (!sp.id) {
                sp.failed = true;
                if (fm::g_log) fm::g_log("radio HUD: VISE gave no canvas (%dx%d); that part uses VISE's font", sp.w, sp.h);
                return false;
            }
        }
        if (!g_scratch.resize(sp.w, sp.h)) return false;
        memset(g_scratch.px, 0, size_t(sp.w) * sp.h * 4);
        paint(g_scratch);
        GdiFlush();
        // Premultiplied BGRA -> straight RGBA, as VISE's overlay blends.
        g_rgba.resize(size_t(sp.w) * sp.h * 4);
        for (size_t i = 0, n = size_t(sp.w) * sp.h; i < n; ++i) {
            const uint32_t p = g_scratch.px[i];
            const uint32_t al = p >> 24;
            uint8_t* o = &g_rgba[i * 4];
            if (!al) { o[0] = o[1] = o[2] = o[3] = 0; continue; }
            o[0] = uint8_t(std::min<uint32_t>(255, ((p >> 16) & 255) * 255 / al));
            o[1] = uint8_t(std::min<uint32_t>(255, ((p >> 8) & 255) * 255 / al));
            o[2] = uint8_t(std::min<uint32_t>(255, (p & 255) * 255 / al));
            o[3] = uint8_t(al);
        }
        if (!b->update_canvas(b->ctx, sp.id, g_rgba.data(), g_rgba.size(), uint32_t(sp.w) * 4)) return false;
        sp.key = key;
    }
    return b->draw_canvas(b->ctx, sp.id, std::round(x), std::round(y), float(sp.w), float(sp.h), 1, 1, 1, a) != 0;
}

// The HUD's GDI fonts for VISE's overlay, sized to what it draws.
struct GdiFonts {
    int times_px = 0, ctl_px = 0;
    bool game = true;
    HFONT times = nullptr, ctl = nullptr, label = nullptr, head = nullptr, np = nullptr;
    void make(int t, int c, bool g)
    {
        for (HFONT f : {times, ctl, label, head, np})
            if (f) DeleteObject(f);
        times_px = t;
        ctl_px = c;
        game = g;
        times = fm::hud_font(false, t);
        ctl = fm::hud_font(false, c);
        label = fm::hud_font(true, int(std::lround(c * 1.15f)));
        head = fm::hud_font(true, int(std::lround(c * 1.28f)));
        np = fm::hud_font(true, std::max(14, int(std::lround(c * 1.38f))));
        // Every picture shows the new letters: paint them again.
        Sprite* all[] = {&g_track, &g_controls, &g_time_l, &g_time_r, &g_source, &g_volume,
                         &g_glyphs[0], &g_glyphs[1], &g_glyphs[2], &g_glyphs[3]};
        for (Sprite* sp : all) sp->key.clear();
    }
};
GdiFonts g_gdi;

// ---- the size VISE's overlay draws at ----------------------------------------------------------
// VISE's overlay draws on the game's swap chain, in its pixels. That isn't always the window's size:
// a runner can present a bigger (or smaller) picture scaled into the window (Nerr follows its own
// output setting), and VISE doesn't tell plugins the size. So, like VISE, we put a hook in the shared
// IDXGISwapChain function table (slot 8, Present) in front of VISE's own: it reads the size of the
// swap chain that is presenting to the game window and hands straight on. Nothing is drawn there.
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
std::atomic<PresentFn> g_prev_present{nullptr};
void** g_sc_vtable = nullptr;
std::atomic<uint32_t> g_sc_w{0}, g_sc_h{0};
std::atomic<unsigned long long> g_sc_ms{0};
std::atomic<HWND> g_sc_game{nullptr};

HRESULT STDMETHODCALLTYPE size_present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    __try {
        DXGI_SWAP_CHAIN_DESC d{};
        const HWND game = g_sc_game.load();
        if (sc && game && SUCCEEDED(sc->GetDesc(&d)) &&
            (d.OutputWindow == game || GetAncestor(d.OutputWindow, GA_ROOT) == game) &&
            d.BufferDesc.Width >= 320 && d.BufferDesc.Height >= 200) {
            g_sc_w = d.BufferDesc.Width;
            g_sc_h = d.BufferDesc.Height;
            g_sc_ms = GetTickCount64();
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    const PresentFn prev = g_prev_present.load();
    return prev ? prev(sc, sync, flags) : S_OK;
}

void install_size_watch()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GTA6CustomRadioSizeProbe";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!w) return;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 2;
    d.BufferDesc.Width = 64;
    d.BufferDesc.Height = 64;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = w;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) break;
    }
    if (SUCCEEDED(hr) && sc) {
        void** vt = *reinterpret_cast<void***>(sc);
        DWORD old = 0;
        if (VirtualProtect(&vt[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            g_prev_present = reinterpret_cast<PresentFn>(vt[8]);
            InterlockedExchangePointer(&vt[8], reinterpret_cast<void*>(&size_present));
            VirtualProtect(&vt[8], sizeof(void*), old, &old);
            g_sc_vtable = vt;
            if (fm::g_log) fm::g_log("bar: watching the swap chain's size (VISE's overlay draws in it)");
        }
    } else if (fm::g_log) {
        fm::g_log("bar: couldn't watch the swap chain's size (0x%08X); the bars follow the window", (unsigned)hr);
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(w);
}


bool bridge_draw(const fm::UiBridge* b)
{
    fm::OverlayState s;
    {
        std::lock_guard<std::mutex> lk(fm::g_mu);
        s = fm::g_state;
    }
    if(!b->draw_rect || (!b->draw_text &&
       (b->size<offsetof(fm::UiBridge,draw_text_ex)+sizeof(void*) || !b->draw_text_ex)))return false;
    if(fm::g_reload_fonts.exchange(false)){
        g_gdi.times_px=0;   // remake the fonts, paint every picture again
        g_bridge_game=nullptr;
        g_sc_ms=0;
    }
    if (!fm::game_candidate(g_bridge_game)) {
        g_bridge_game = nullptr;
        EnumWindows(fm::find_game_window, reinterpret_cast<LPARAM>(&g_bridge_game));
    }
    RECT rc{};
    if (!g_bridge_game || !GetClientRect(g_bridge_game, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;

    float vol_k = 0.f;
    if (s.vol_ms) {
        const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
        vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
    }
    const float reveal=s.wheel_fade.sample(GetTickCount64());
    vol_k*=reveal;
    const bool song = reveal>0 && s.show && s.len_s > 0;
    float src_k = 0.f;
    if (s.source_ms && !s.source.empty()) {
        const float age = (GetTickCount64() - s.source_ms) / 1000.f;
        src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
    }
    if(s.wheel_source)src_k*=reveal;
    const bool ctl=reveal>0.f && s.wheel_open && !s.controls.empty();
    float np_k = 0.f;
    if (s.np_ms && !s.np_title.empty()) {
        const float age = (GetTickCount64() - s.np_ms) / 1000.f;
        np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
    }
    if (!song && vol_k <= 0 && src_k <= 0 && !ctl && np_k <= 0) return true;

    // VISE's overlay draws in the swap chain's pixels (see install_size_watch); the window when unknown.
    g_sc_game = g_bridge_game;
    float sw = (float)rc.right, sh = (float)rc.bottom;
    if (GetTickCount64() - g_sc_ms.load() < 3000 && g_sc_w.load() && g_sc_h.load()) {
        sw = (float)g_sc_w.load();
        sh = (float)g_sc_h.load();
    }
    {
        static float said_w = 0, said_h = 0;
        if (sw != said_w || sh != said_h) {
            said_w = sw;
            said_h = sh;
            if (fm::g_log)
                fm::g_log("bar: VISE overlay draws at %.0fx%.0f (game window %ldx%ld)", sw, sh, rc.right, rc.bottom);
        }
    }
    const float bx = s.x * sw, by = s.y * sh, bw = s.w * sw, bh = std::max(3.f, s.h * sh);
    auto paint=[&](const fm::hud::Box& v){
        b->draw_rect(b->ctx,v.x,v.y,v.w,v.h,v.r,v.g,v.b,v.a,v.radius);
    };
    const bool can_measure = b->size >= offsetof(fm::UiBridge, measure_text) + sizeof(void*) && b->measure_text;
    const bool has_ex = b->size >= offsetof(fm::UiBridge, draw_text_ex) + sizeof(void*) && b->draw_text_ex;
    const bool canvases = b->size >= offsetof(fm::UiBridge, destroy_canvas) + sizeof(void*) && b->create_canvas &&
                          b->update_canvas && b->draw_canvas && b->destroy_canvas;
    {
        static bool said = false;
        if (!said && fm::g_log) {
            said = true;
            fm::g_log("radio HUD: VISE overlay %s", canvases ? "shows pictures of the panels drawn by the mod (game fonts)"
                                                            : "has no canvases: text uses its default font");
        }
    }
    // Text is drawn by us (GDI, the game's fonts) into canvases: fonts loaded through VISE's overlay
    // break all its text once it loads any picture (ImGui 1.91.6 frees the font's texture slot on
    // every font reload, and the next picture takes it). Without canvases: VISE's default font.
    const int times_px = std::max(12, (int)std::lround(sh * s.text_size));
    const int ctl_px = fm::hud::card_px(sw,sh);
    const bool game_font = fm::hud_game_font();
    if (canvases && (times_px != g_gdi.times_px || ctl_px != g_gdi.ctl_px || game_font != g_gdi.game))
        g_gdi.make(times_px, ctl_px, game_font);
    HFONT gfont = g_gdi.times;
    auto text_size = [&](const std::string& t, float& w, float& h) {
        if (canvases && gfont) {
            const SIZE sz = fm::text_extent(gfont, t);
            w = float(sz.cx);
            h = float(sz.cy);
            return;
        }
        w = 8.f * (float)t.size();
        h = 16.f;
        if (can_measure) b->measure_text(b->ctx, t.c_str(), 0, &w, &h);
    };
    // One line of text (white with a soft shadow, or a flat grey `shade`) with its top left at x, y.
    auto put_text = [&](Sprite& sp, float x, float y, const std::string& t, float shade, bool shadow, float a) {
        if (canvases && gfont) {
            const SIZE sz = fm::text_extent(gfont, t);
            const int pad = shadow ? std::max(1, int(sz.cy) / 14) + 1 : 1;
            char k[64];
            snprintf(k, sizeof k, "|%p|%.3f|%d", (void*)gfont, shade, int(shadow));
            const HFONT f = gfont;
            if (sprite_draw(b, sp, t + k, int(sz.cx) + pad, int(sz.cy) + pad, [&](fm::Canvas& c) {
                    fm::text(c, f, t, 0, int(sz.cy) / 2, 0, 1.f, shade, shadow);
                }, x, y, a))
                return;
        }
        if (shadow && b->draw_text) b->draw_text(b->ctx, x + 2, y + 2, t.c_str(), 0, 0, 0, 0.6f * a);
        if (has_ex) b->draw_text_ex(b->ctx, x, y, t.c_str(), shade, shade, shade, a, 0);
        else if (b->draw_text) b->draw_text(b->ctx, x, y, t.c_str(), shade, shade, shade, a);
    };

    // A button picture or keycap (the seek prompts beside the song bar).
    int glyph_n = 0;
    auto glyph=[&](const fm::hud::Glyph& g,float left,float top,float fade){
        if (canvases && g_gdi.ctl && glyph_n < kGlyphSprites) {
            Sprite& sp = g_glyphs[glyph_n++];
            const std::string key = g.key + (g.image ? g.image : "") + "|" + std::to_string(int(g.w)) + "x" +
                                    std::to_string(int(g.h)) + "|" + std::to_string(int(g.tw));
            fm::hud::Glyph at = g;
            at.x = 0;
            at.y = 0;
            if (sprite_draw(b, sp, key, int(std::ceil(g.w)) + 1, int(std::ceil(g.h)) + 1,
                            [&](fm::Canvas& c) { fm::draw_glyph(c, g_gdi.ctl, at); }, left + g.x, top + g.y, fade))
                return;
        }
        fm::hud::keycap(g,[&](float x,float y,float w,float h,float shade,float radius){
            b->draw_rect(b->ctx,left+x,top+y,w,h,shade,shade,shade,fade,radius);
        },[&](float x,float y,const std::string& label){
            if(has_ex)b->draw_text_ex(b->ctx,left+x,top+y,label.c_str(),.08f,.08f,.12f,fade,0);
        });
    };
    if (song) {
        const double pos = std::clamp(s.pos_s, 0.0, s.len_s);
        fm::hud::meter(s,false,bx,by,bw,bh,float(pos/s.len_s),reveal,paint);
        const std::string l = mmss2(pos), r = mmss2(s.len_s);
        float lw, lh, rw, rh;
        text_size(l, lw, lh);
        text_size(r, rw, rh);
        const float gap = std::max(8.f, lh * 0.5f), cy = by + bh / 2;
        put_text(g_time_l, bx - gap - lw, cy - lh / 2, l, 1, true, reveal);
        put_text(g_time_r, bx + bw + gap, cy - rh / 2, r, 1, true, reveal);
        if(s.seek_prompts){
            gfont=g_gdi.ctl;
            fm::hud::triggers(s.xbox_names,bx-2*gap-lw,bx+bw+2*gap+rw,cy,
                [&](const std::string& t){
                    float w,h;
                    text_size(t,w,h);
                    return fm::hud::Size{w,h};
                },[&](const fm::hud::Glyph& g){glyph(g,0,0,reveal);});
            gfont=g_gdi.times;
        }
    }
    if(ctl || np_k>0){
        HFONT faces[]={g_gdi.label,g_gdi.np,g_gdi.head,g_gdi.ctl};
        auto cards=fm::hud::layout(s,sw,sh,ctl,np_k>0,
            [&](fm::hud::Face face,const std::string& t){
                gfont=faces[face];
                float w,h;
                text_size(t,w,h);
                return fm::hud::Size{w,h};
            });
        gfont=g_gdi.times;
        auto panel=[&](Sprite& sp,const fm::hud::Card& card,float fade){
            // The whole card as one picture of ours, as the window overlay draws it.
            if(canvases && g_gdi.ctl){
                std::string key=std::to_string(int(card.w))+"x"+std::to_string(int(card.h));
                for(const auto& t:card.labels)
                    key+="|"+t.text+"@"+std::to_string(int(t.x))+","+std::to_string(int(t.y))+","+std::to_string(t.face);
                for(const auto& g:card.glyphs)key+="|"+g.key+(g.image?g.image:"");
                if(card.art_s>0)key+="|art:"+s.np_art;
                if(sprite_draw(b,sp,key,int(std::ceil(card.w)),int(std::ceil(card.h)),[&](fm::Canvas& c){
                        for(const auto& v:card.boxes)fm::fill_rect(c,v.x,v.y,v.w,v.h,v.r,v.g,v.b,v.a);
                        for(const auto& t:card.labels)
                            fm::text(c,faces[t.face],t.text,int(t.x+.5f),int(t.y+t.height*.5f+.5f),0,1.f,t.shade,false);
                        for(const auto& g:card.glyphs)fm::draw_glyph(c,g_gdi.ctl,g);
                        if(card.art_s>0)
                            fm::draw_art(c,s.np_art_file,int(card.art_x+.5f),int(card.art_y+.5f),int(card.art_s+.5f),1.f);
                    },card.x,card.y,fade))
                    return;
            }
            for(const auto& box:card.boxes)
                b->draw_rect(b->ctx,card.x+box.x,card.y+box.y,box.w,box.h,box.r,box.g,box.b,box.a*fade,box.radius);
            for(const auto& t:card.labels)
                if(has_ex)b->draw_text_ex(b->ctx,card.x+t.x,card.y+t.y,t.text.c_str(),t.shade,t.shade,t.shade,fade,0);
            for(const auto& g:card.glyphs)glyph(g,card.x,card.y,fade);
            if(card.art_s>0 && !s.np_art.empty() && fm::art_drawable(s.np_art) &&
               b->size>=offsetof(fm::UiBridge,draw_image)+sizeof(void*) && b->draw_image)
                b->draw_image(b->ctx,s.np_art.c_str(),card.x+card.art_x,card.y+card.art_y,card.art_s,card.art_s,1,1,1,fade);
        };
        if(ctl)panel(g_controls,cards.controls,reveal);
        if(np_k>0)panel(g_track,cards.track,np_k);
    }
    if (src_k > 0) {
        const std::string& t = s.source;
        float w, h;
        text_size(t, w, h);
        const float px = bx + bw / 2 - w / 2 - h * 0.6f, py = by - h * 2.6f;
        b->draw_rect(b->ctx, px, py, w + h * 1.2f, h * 1.5f, 0, 0, 0, 0.55f * src_k, h * 0.4f);
        put_text(g_source, px + h * 0.6f, py + h * 0.25f, t, 1, true, src_k);
    }
    if (vol_k > 0) {
        float tw, th;
        text_size("100", tw, th);
        const float vh = std::max(40.f, s.vol_h * sh), vw = std::max(4.f, bh * 1.6f);
        const float vx = bx + bw / 2 - vw / 2, vtop = by + bh + th * 0.9f;
        fm::hud::meter(s,true,vx,vtop,vw,vh,s.vol/100.f,vol_k,paint);
        const std::string v = std::to_string(s.vol);
        float w, h;
        text_size(v, w, h);
        put_text(g_volume, vx + vw / 2 - w / 2, vtop + vh + th * 0.3f, v, 1, true, vol_k);
    }
    return true;
}

} // namespace

void gta6cr_uninstall_size_watch()
{
    // Only take the hook out if nothing has replaced it since (VISE puts its own entry back itself).
    if (!g_sc_vtable) return;
    DWORD old = 0;
    if (VirtualProtect(&g_sc_vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        InterlockedCompareExchangePointer(&g_sc_vtable[8], reinterpret_cast<void*>(g_prev_present.load()),
                                          reinterpret_cast<void*>(&size_present));
        VirtualProtect(&g_sc_vtable[8], sizeof(void*), old, &old);
    }
    g_sc_vtable = nullptr;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_set_ui_bridge(const fm::UiBridge* bridge)
{
    // First call comes from VISE; a second one (depth 1) comes back from a plugin we passed it to.
    const int d = fm::g_depth;
    if (d == 0) {
        if (bridge && bridge->size < offsetof(fm::UiBridge, draw_line)) return 1;   // too old to use
        fm::g_luau_bound = bridge != nullptr;
        fm::g_bridge = bridge;
        fm::g_reload_fonts=true;
        fm::g_bridge_frame_ms=0;
        if (fm::g_log) fm::g_log("radio HUD: VISE overlay %s", bridge ? "bound" : "cleared");
        static std::atomic<bool> watching{false};
        if (bridge && !watching.exchange(true)) std::thread(install_size_watch).detach();
    }
    fm::SetBridgeFn sets[8];
    fm::DispatchFn disps[8];
    const int n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = sets[d](bridge);
        --fm::g_depth;
    }
    return d == 0 ? 0 : r;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_dispatch_ui(int overlay_open)
{
    const int d = fm::g_depth;
    if (d == 0) {
        if (const fm::UiBridge* b = fm::g_bridge.load()) {
            __try {
                const bool ok=bridge_draw(b);
                if(fm::g_bridge.load()==b)fm::g_bridge_frame_ms=ok?GetTickCount64():0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fm::g_bridge_frame_ms=0;
            }
        }
    }
    static fm::SetBridgeFn sets[8];
    static fm::DispatchFn disps[8];
    static int n = -1;
    if (n < 0) n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = disps[d](overlay_open);
        --fm::g_depth;
    }
    return r;
}

// ---- VISE 0.5+: a HUD draw callback of our own ------------------------------------------------
// VISE 0.4 / 0.5 hand the Luau UI bridge only to vise-luau.asi, so the mod never got it and drew in
// separate always-on-top windows (which a fullscreen game, or KWin under Linux, hides). With the
// "overlay_draw" capability (ABI 1.4) the mod registers its own per-frame HUD callback and takes the
// same draw bridge from vise_core.dll. The build SDK is ABI 1.1, so the 1.4 slots are read by offset.
namespace fm {
namespace {
using HudFn = void(VISE_CALL*)(void*, const void*);
struct HudOps {
    vise_status_t(VISE_CALL* add)(void*, HudFn, void*, vise_handle_t*);
    vise_status_t(VISE_CALL* remove)(void*, vise_handle_t);
};
constexpr size_t kHudOffset = 152;   // ABI 1.4, Windows x64: register_hud, then unregister_hud
UiBridge g_core_bridge{};
std::atomic<bool> g_core_tried{false};
void* g_hud_ctx = nullptr;
HudOps g_hud_ops{};
vise_handle_t g_hud{};

const UiBridge* core_bridge()
{
    if (g_core_bridge.size) return &g_core_bridge;
    if (g_core_tried.exchange(true)) return nullptr;
    using GetFn = int(VISE_CALL*)(void*, uint32_t);
    GetFn get = nullptr;
    if (HMODULE core = GetModuleHandleW(L"vise_core.dll")) get = reinterpret_cast<GetFn>(GetProcAddress(core, "vise_core_get_ui_bridge"));
    if (!get) {   // another file name: find the module that exports it
        HMODULE mods[512] = {};
        DWORD needed = 0;
        if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed))
            for (DWORD i = 0; i < needed / sizeof(HMODULE) && !get; ++i)
                get = reinterpret_cast<GetFn>(GetProcAddress(mods[i], "vise_core_get_ui_bridge"));
    }
    UiBridge b{};
    if (!get || !get(&b, sizeof b) || b.size < offsetof(UiBridge, draw_line) || !b.draw_rect) {
        if (g_log) g_log("radio HUD: VISE's draw bridge isn't available; the HUD uses its own windows");
        return nullptr;
    }
    g_core_bridge = b;
    g_bridge = &g_core_bridge;
    g_reload_fonts = true;
    if (g_log) g_log("radio HUD: VISE overlay bound (HUD callback)");
    static std::atomic<bool> watching{false};
    if (!watching.exchange(true)) std::thread(install_size_watch).detach();
    return &g_core_bridge;
}

void VISE_CALL hud_frame(void*, const void*)
{
    if (g_luau_bound.load()) return;   // vise-luau forwards its bridge and calls the draw itself
    const UiBridge* b = core_bridge();
    if (!b) return;
    __try {
        const bool ok = bridge_draw(b);
        g_bridge_frame_ms = ok ? GetTickCount64() : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_bridge_frame_ms = 0;
    }
}
} // namespace

void overlay_bind_vise_hud(const vise_host_api_v1* host)
{
    if (!host || host->abi_major != 1 || host->abi_minor < 4 || host->size < kHudOffset + sizeof(HudOps) ||
        !host->query_capability)
        return;
    int32_t present = 0;
    if (host->query_capability(host->ctx, {"overlay_draw", 12}, &present) != VISE_OK || !present) return;
    HudOps ops{};
    std::memcpy(&ops, reinterpret_cast<const unsigned char*>(host) + kHudOffset, sizeof ops);
    if (!ops.add || !ops.remove) return;
    if (ops.add(host->ctx, &hud_frame, nullptr, &g_hud) != VISE_OK) {
        if (g_log) g_log("radio HUD: VISE refused the HUD callback; the HUD uses its own windows");
        return;
    }
    g_hud_ctx = host->ctx;
    g_hud_ops = ops;
}

void overlay_unbind_vise_hud()
{
    if (g_hud_ops.remove && g_hud.id) g_hud_ops.remove(g_hud_ctx, g_hud);
    g_hud = {};
    g_hud_ops = {};
    if (g_bridge.load() == &g_core_bridge) g_bridge = nullptr;
}
void overlay_set_assets(const std::string& prefix, bool game_font)
{
    {
        std::lock_guard<std::mutex> lk(g_assets_mu);
        if (prefix == g_asset_prefix && game_font == g_game_font) return;
        g_asset_prefix = prefix;
        g_game_font = game_font;
    }
    g_reload_fonts = true;
}

} // namespace fm
