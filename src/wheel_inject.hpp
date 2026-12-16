#pragma once

#include "radio_engine.hpp"

#include <cstdint>
#include <vector>

namespace fm {

inline constexpr uint32_t kCustomHash = 0xF60CF1EAu;   // joaat("VIP_RADIO_CUSTOM"), same as PS5

// Stations this plugin puts on the wheel: slot 0 is Custom, slots 1.. are extra stations (each
// playing one chosen source). An extra station's hash is also its text label.
inline constexpr int kMaxWheelStations = 9;
// Registers an extra station (or updates its label). Returns its slot, or -1 when all slots are taken.
// It goes on the wheel at the next wheel_inject, also while the game runs.
int wheel_add_station(uint32_t hash, uint32_t label);
int wheel_station_count();                 // Custom included
uint32_t wheel_station_hash(int slot);     // 0 for no such slot
int wheel_slot_of(uint32_t hash);          // -1 = not one of ours, 0 = Custom (any thread)
inline bool is_mod_station(uint32_t hash) { return wheel_slot_of(hash) >= 0; }
int wheel_current_slot();                  // the station the radio object has current, if ours
void* wheel_station_settings(int slot);    // the station's RadioStationSettings copy, or null
bool wheel_all_on_wheel();                 // Custom (unless hidden) and every extra station are on the wheel
// Keep Custom off the wheel (playlist_stations): only the extra stations go on it. Set before wheel_inject.
void wheel_set_custom_hidden(bool hidden);

// Adds Custom and the extra stations to the radio wheel (only those not there yet). Logs every step.
bool wheel_inject(LogFn log);
bool wheel_custom_on_wheel();
// 0 = default donor logo, N = use the logo of wheel station N (1-based). Applies on next inject.
void wheel_set_icon_slot(int slot);
// Empty the clone's copied track lists so the game plays nothing on Custom (default on).
void wheel_set_silence(bool on);
// World mix: the game genre Custom carries ("hip_hop", "country", ...; "none" = no genre, so only the
// player ever tunes to it). Set before wheel_inject.
void wheel_set_world_genre(const char* name);
// Puts Custom's genre back if the game changed it (cheap; the plugin calls it every 2 seconds).
void wheel_keep_genre(LogFn log);
// Text label for Custom's name on the wheel.
void wheel_set_label(uint32_t label);
bool wheel_custom_is_current();
uintptr_t wheel_clone();
// Custom's RadioStationSettings copy (what the game resolves the Custom hash to), or null.
void* wheel_custom_settings();
// The logo (texture id in the game's interface pack) the station's wheel record names. The wheel
// reads it when it opens. Game thread.
bool wheel_set_station_logo(uint32_t hash, uint64_t texture);
uint64_t wheel_station_logo(uint32_t hash);   // 0 = no record
// Every logo the wheel's records name (game stations and ours).
std::vector<uint64_t> wheel_ui_logos();

} // namespace fm
