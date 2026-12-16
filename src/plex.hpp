// plex.hpp  --  music from a Plex Media Server on the Custom station (no game code here).
//
// The server's music playlists (or its whole music library) become music sources on Custom. Their songs
// are downloaded from the server as they come up (the playing one and the next) into cache\plex and play
// like local files: same decoders, same loudness evening-out, same sound through the game. Songs in a
// format the mod can't decode are converted to MP3 by the server.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "youtube.hpp"   // YtTrack, LogFn

namespace fm {

struct PlexConfig {
    std::wstring dir;       // plugins\gta6-custom-radio (songs are kept in cache\plex)
    std::string server;     // e.g. http://192.168.1.20:32400
    std::string token;      // X-Plex-Token (never written to the log)
    int cache_mb = 2048;    // song cache size limit
};

// wanted: the sources asked for in plex.txt: a playlist's name, "library" (all the music), "*" (every music
// playlist). on_list(index, name, tracks, playlist key) runs on Plex's thread: index = the entry of `wanted` it answers,
// or -1 for a playlist found through "*" (a new source to add). An empty list = it couldn't be read.
void plex_start(LogFn log, const PlexConfig& cfg, std::vector<std::string> wanted,
                std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list);
void plex_stop();

// Plex songs share YouTube's track list type; their ids start with "plex-".
inline bool plex_track(const std::string& id) { return id.rfind("plex-", 0) == 0; }
bool plex_cached(const std::string& id, std::wstring& path);   // downloaded already
bool plex_downloading(const std::string& id);                  // being downloaded, or waits its turn
bool plex_failed(const std::string& id);                       // its download failed
void plex_prefetch(const std::vector<std::string>& ids);       // queue songs for download
void plex_fetch_now(const std::string& id);                    // download this one first
// A playlist's picture (key as on_list gave it) downloaded into `file`; false when the playlist has
// none or the download failed. Blocks; not on the game thread.
bool plex_cover(const std::string& key, const std::wstring& file);
// A song's album picture: its path on the server ("" = none), and that picture downloaded into `file`
// (blocks; not on the game thread).
std::string plex_song_art(const std::string& id);
bool plex_art(const std::string& art, const std::wstring& file);

} // namespace fm
