// art.hpp  --  the playing song's picture for the Now Playing card (no game code here).
//
// Subsonic and Plex songs: their album's cover from the server. YouTube: the video's thumbnail.
// Local files: the picture embedded in the file (through Windows' own thumbnails). Each picture is
// made a 256x256 PNG in cache\art, one per album (or video, or file), and found there next time.
#pragma once

#include "radio_engine.hpp"   // LogFn, NowPlaying

#include <string>

namespace fm {

// vise_images: a folder VISE's overlay can draw from, emptied now ("" = none); vise_prefix: VISE's
// path to it ("gta6-custom-radio/art/").
void art_start(LogFn log, const std::wstring& radio_dir, const std::wstring& vise_images, const std::string& vise_prefix);
void art_stop();

// Game thread: the song that plays now (id and file as NowPlaying gives them).
void art_want(const std::string& id, const std::wstring& file);
// Its picture once ready: the path VISE's overlay draws it by ("" if VISE's folder is unknown) and
// its full path in cache\art. False while it is on its way or when the song has none.
bool art_current(std::string& vise_path, std::wstring& file);

} // namespace fm
