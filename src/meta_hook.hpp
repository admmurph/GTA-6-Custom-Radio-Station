#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// Hooks the audio metadata lookup so the station hash of Custom resolves to its settings object.
bool meta_hook_install(LogFn log);
void meta_hook_set_custom_settings(void* settings);
// The same for any of our wheel stations (Custom or an extra station), by its hash.
void meta_hook_set_settings(uint32_t hash, void* settings);

} // namespace fm
