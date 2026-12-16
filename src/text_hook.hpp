#pragma once

#include "radio_engine.hpp"

#include <cstdint>
#include <string>

namespace fm {

// Text label used only by the Custom station's wheel entry (joaat("VIP_RADIO_CUSTOM")).
inline constexpr uint32_t kCustomLabel = 0xF60CF1EAu;

// Hooks the game's text dictionary lookup. template_label = a real label whose text object is
// copied as the model for Custom's (it is only read, never changed).
bool text_hook_install(LogFn log, uint32_t template_label);
bool text_hook_have_template();
// Allow the pause provider to publish only its own labels through the
// existing dictionary when the runner already supplies UI translations.
bool radio_menu_dictionary(bool enable);
// Builds Custom's text object once a template has been seen. Returns true when Custom has a name.
bool text_hook_build(LogFn log, const std::string& name);
bool text_hook_ready();
// Changes Custom's label text after text_hook_build succeeded (game thread). The game may keep
// showing the old text until the radio wheel is opened again.
bool text_hook_set(const std::string& text);
// An extra wheel station's name: the text the game gets for `label` (up to 8 stations; calling it
// again with the same label renames it). Needs text_hook_build first. Game thread.
bool text_hook_set_station(uint32_t label, const std::string& name);
// The radio wheel's song lines for Custom: sets the text of Custom's song title / artist labels
// (game thread). An empty string means no label (the game then shows no line).
bool text_hook_set_song(const std::string& title, const std::string& artist);
// Custom's current song title (artist = false) or artist (artist = true) label, or 0 for none.
// Safe from any thread.
uint32_t text_hook_song_label(bool artist);
// One of our stations' own song lines (station hash: Custom's or an extra station's): the song it
// plays, kept for when the radio comes back to it. Game thread.
bool text_hook_set_station_song(uint32_t station, const std::string& title, const std::string& artist);
// That station's line label (0 = none); false when the station has no song lines yet.
bool text_hook_station_song(uint32_t station, bool artist, uint32_t& label);
// GetTickCount64() of the last frame the radio wheel was on screen (0 = never).
unsigned long long text_hook_wheel_open_ms();
// The game's own text for a label (e.g. a game station's song line), "" if there is none. Needs
// text_hook_build first (it learns the game's text encoding). Game thread.
std::string text_hook_lookup(uint32_t hash);
// The game's own text for a label, looked up the way HUD::DOES_TEXT_LABEL_EXIST does (every text source,
// under the game's text lock). Game script thread only. "" if none (or not this game build).
std::string text_hook_game_text(uint32_t hash);
// Stop answering Custom's label (falls back to the game's normal lookup).
void text_hook_disable();

} // namespace fm
