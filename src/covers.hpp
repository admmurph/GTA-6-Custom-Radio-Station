// covers.hpp  --  playlist covers as wheel station logos (no game code here; see custom_logo for that).
//
// A wheel station can show a picture by naming one of the spare logo textures in the game's interface
// pack (custom_logo_spares) as its logo; when the wheel opens, the game loads that texture and the
// plugin hands it the picture. A spare the game has loaded keeps its picture for the session, so every
// cover gets a spare of its own, and a station that switches playlists switches spares.
//
// Covers are downloaded and encoded on a thread of their own; the game thread only asks and names.
#pragma once

#include "radio_engine.hpp"   // LogFn

#include <cstdint>
#include <string>
#include <vector>

namespace fm {

// cache_dir: where downloaded covers are kept (plugins\gta6-custom-radio\cache\covers).
// in_use: the logos the wheel names already (the game's stations): never handed out as spares.
void covers_start(LogFn log, const std::wstring& cache_dir, const std::vector<uint64_t>& in_use);
void covers_stop();

// Game thread. key: "subsonic:<playlist key>" or "plex:<ratingKey>". The texture to name as the
// station's logo, once the cover is ready; 0 while it is on its way or when there is none.
uint64_t covers_texture(const std::string& key);
// Game thread, every tick: is the radio wheel open? A cover whose texture the game did not load at a
// wheel opening is moved to another spare (the game had that one already).
void covers_wheel(bool open);

} // namespace fm
