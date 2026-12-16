#pragma once

#include <vise.h>

#include "radio_engine.hpp"
#include "wheel_probe.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fm {

// Keep device identity separate: "A" may be a keyboard key or an Xbox button.
struct ControlHint {
    std::string action,keyboard,buttons;
};
// SUB_Audio: the inventory list fades first. Its details stack (including
// the playbar) and proxy prompts are children on entry, siblings on exit.
// Both renderers sample this one clock, independently of the legend option.
struct WheelFade {
    static constexpr uint64_t list_ms=100, fade_ms=100;
    uint64_t edge=0;
    float from=0;
    bool exiting=false;

    // MOTION_DURATION_XFAST + CUSTOM_BEZIER_040_000_059_100.
    // Time is the X coordinate, not the Bezier parameter.
    static float ease(float x){
        if(x<=0.f)return 0.f;
        if(x>=1.f)return 1.f;
        float lo=0,hi=1;
        for(int i=0;i<16;++i){
            const float t=(lo+hi)*.5f,u=1-t;
            const float time=t*(1.2f*u*u+1.77f*t*u+t*t);
            if(time<x)lo=t;else hi=t;
        }
        const float t=(lo+hi)*.5f;
        return t*t*(3-2*t);
    }
    float sample(uint64_t now) const {
        if(!edge)return 0.f;
        const uint64_t age=now>edge ? now-edge : 0;
        if(exiting)return from*(1-ease(float(age)/fade_ms));
        const uint64_t delay=from>0 ? 0 : list_ms;
        if(age<=delay)return from;
        return from+(1-from)*ease(float(age-delay)/fade_ms);
    }
    void begin(uint64_t now){
        from=sample(now);
        edge=now;
        exiting=false;
    }
    void end(uint64_t now){
        if(!edge || exiting)return;
        from=sample(now);
        edge=now;
        exiting=true;
    }
};
namespace hud {
// A callback is not a permanent lease. Don't paint a second copy over a
// frozen frame: switch only while new game state is still arriving.
enum class Route { layers, bridge, waiting };
inline Route route(uint64_t now,uint64_t drawn,uint64_t tick){
    if(!drawn)return Route::layers;
    if(now<=drawn || now-drawn<1500)return Route::bridge;
    return tick>drawn && (tick>=now || now-tick<350) ? Route::layers : Route::waiting;
}
} // namespace hud

namespace hud {
// The vehicle name above the radar is a temporary feed inside the main HUD,
// not the vehicle details shown at the lower right during quick-select.
// Keep inferred space separate from explicit component reports.
struct CornerContext {
    bool gameplay=false, vehicle_name=false, car_wheel=false;
};

struct CornerTracker {
    uint64_t until=0, protected_card=0;
    bool car_wheel=false;
    CornerContext update(uint64_t now,bool car,bool same_car,bool wheel,uint64_t card){
        if(!car){
            *this={};
            return {!wheel,false,false};
        }
        // The host doesn't expose this feed's rectangle. On vehicle entry
        // and return from quick-select, allow the same six seconds as the
        // station metadata lookup. Don't slide a live card down mid-fade.
        if(!same_car || (car_wheel && !wheel)){
            until=now+6000;
            protected_card=0;
        }
        car_wheel=wheel;
        if(!card || (protected_card && protected_card!=card))protected_card=0;
        if(card && !wheel && now<until)protected_card=card;
        return {!wheel,!wheel && card && card==protected_card,wheel};
    }
};
} // namespace hud

struct CornerHud {
    WheelHud map=WheelHud::unknown, gps=WheelHud::unknown, vehicle=WheelHud::unknown;
    float scale=1.f;
    bool edges=false;
    hud::CornerContext context{};
    bool radar_space() const {
        return map==WheelHud::shown || (map==WheelHud::unknown && context.gameplay);
    }
    bool name_space() const {return context.vehicle_name && radar_space();}
    bool stats_space() const {
        return vehicle==WheelHud::shown || (vehicle==WheelHud::unknown && context.car_wheel);
    }
};

struct OverlayState {
    CornerHud corners{};
    WheelFade wheel_fade;
    bool wheel_source=false;       // source notification from a wheel action
    bool   show = false;           // draw now (radio wheel open on the Custom song)
    bool   seek_prompts = false;  // speaker progress bars are read-only
    double pos_s = 0, len_s = 0;   // song position / length, seconds
    float  x = 0, y = 0, w = 0, h = 0;   // bar rectangle, fractions of the game window
    float  text_size = 0.019f;     // time text height, fraction of the window height
    uint8_t fill[4] = {253, 138, 180, 255};     // RGBA, played part
    uint8_t back[4] = {255, 255, 255, 90};    // RGBA, rest of the bar
    // Volume: a vertical bar under the song bar, shown for a few seconds after a change.
    int    vol = 0;                // 0..100
    unsigned long long vol_ms = 0; // GetTickCount64() of the last change (0 = never)
    float  vol_hold_s = 2.0f;      // fully visible this long, then fades out
    float  vol_h = 0.085f;         // bar height, fraction of the window height
    // Shown for a few seconds above the song bar: "Source: <name>" after switching music source, or a
    // short message (e.g. a YouTube link added in game).
    std::string source;
    unsigned long long source_ms = 0;
    // "Now playing" card after skipping to another song: bottom left, above where the game shows the
    // vehicle's name. np_x = its left edge, np_y = its bottom edge (fractions of the screen).
    std::string np_title, np_artist;
    std::string np_art;            // the song's picture, "cache/art/....png" under the radio folder ("" = none)
    std::wstring np_art_file;      // the same picture's full path
    unsigned long long np_ms = 0;  // GetTickCount64() when it should show (0 = never)
    float np_hold_s = 4.0f;        // fully visible this long, then fades out over 0.5 s
    float np_x = 0.0165f, np_y = 0.695f;
    bool np_corner = false;   // in the lower right corner instead (the pause menu)
    // Controls box (bottom left) while the radio wheel is open: title and (action, buttons) rows.
    bool wheel_open = false;
    bool xbox_names = false;      // button labels: Xbox (LT/RT) instead of PlayStation (L2/R2)
    int game_w = 0, game_h = 0;   // the game's output size (VISE's overlay draws in it); 0 = use the window
    std::string controls_title;
    std::vector<ControlHint> controls;
};

// The game's main window (null if not found).
void* overlay_game_window();
void overlay_start(LogFn log);
// VISE 0.5+ ("overlay_draw"): draw the HUD through VISE's own overlay from a HUD callback.
void overlay_bind_vise_hud(const vise_host_api_v1* host);
void overlay_unbind_vise_hud();
void overlay_stop();
void overlay_update(const OverlayState& s);
// VISE's overlay reads fonts and images only from its own folder (<VISE>\scripts): prefix = where the
// radio's copies are in it ("gta6-custom-radio/", "" = none). game_font: the game's own fonts (the
// radio-menu-theme ones) on the panels, else Barlow.
void overlay_set_assets(const std::string& prefix, bool game_font);

} // namespace fm
