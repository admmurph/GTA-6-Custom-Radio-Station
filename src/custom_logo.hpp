#pragma once

#include "radio_engine.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fm {

// Custom's own logo picture. Custom borrows the logo slot of Thrillbilly Mud Club Radio, a hidden
// station that is not on the wheel (station_icon = -1). The game reads that logo's texture (256x256
// BC7) with DirectStorage; the plugin hands that read the user's picture instead.
// Nothing on disk is changed. The read is recognised by its place in ttdb_ui.ttpf (GTA VI 1.0.2.1); if
// it does not come, the wheel shows the Thrillbilly logo.
// An empty image_path selects the bundled CUSTOM artwork for both functions.
// An explicit blank custom_logo INI entry skips the image loader altogether.
bool custom_logo_start(LogFn log, const std::wstring& image_path);
void custom_logo_stop();

// Spare logo textures: 256x256 textures in the game's interface pack (ttdb_ui.ttpf) in the logo's
// format. A wheel station shows a picture by naming a spare the game has not loaded yet as its logo
// (wheel_set_station_logo); when the game loads it, the plugin hands it the claimed picture.
struct LogoSpare { uint64_t id; uint64_t offset; };   // texture id, place in the pack
std::vector<LogoSpare> custom_logo_spares(std::string& error);   // reads the pack's index once
// The picture (custom_logo_encode) the game gets when it reads the spare at `offset`. One picture per
// spare for the session: false when the spare is taken.
// Not thread-safe: claim from one thread only.
bool custom_logo_claim(uint64_t offset, const std::vector<uint8_t>& picture);
// Puts the read hook in (once) when no Custom logo picture did; "" = in, else why not (yet). Retry
// until DirectStorage is up. Not on the game thread.
std::string custom_logo_hooks(LogFn log);
int custom_logo_reads(uint64_t offset);   // times the game has read a claimed spare (-1 = not claimed)

// The picture (any format Windows decodes: PNG, JPG, BMP, GIF, TIFF, ...) scaled to 256x256 and
// encoded as the game stores the texture: BC7, tiled. 65536 bytes; empty on failure (`error` says why).
std::vector<uint8_t> custom_logo_encode(const std::wstring& image_path, std::string& error);

} // namespace fm
