// art.hpp  --  the playing song's picture for the Now Playing card (no game code here).
//
// Subsonic and Plex songs: their album's cover from the server. YouTube: the video's thumbnail.
// Local files: the picture embedded in the file (through Windows' own thumbnails). Each picture is
// made a 256x256 PNG in cache\art, one per album (or video, or file), and found there next time.
#pragma once

#include "radio_engine.hpp"   // LogFn, NowPlaying

#include <string>

namespace fm {

void art_start(LogFn log, const std::wstring& radio_dir);
void art_stop();

// Game thread: the song that plays now (id and file as NowPlaying gives them).
void art_want(const std::string& id, const std::wstring& file);
// Its picture once ready, as a path under the radio folder with forward slashes
// ("cache/art/....png"); "" while it is on its way or when the song has none.
std::string art_current();

} // namespace fm
