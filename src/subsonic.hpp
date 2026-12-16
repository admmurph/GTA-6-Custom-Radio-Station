// subsonic.hpp  --  music from a Subsonic-compatible server on the Custom station (no game code here).
//
// Navidrome, Gonic, Airsonic-Advanced, Ampache, LMS, Funkwhale and the other servers that speak the
// Subsonic API (the one players like Supersonic, Feishin and DSub use). The server's playlists, its
// starred songs or its whole library become music sources on Custom. As with Plex, songs are downloaded
// as they come up (the playing one and the next) into cache\subsonic and play like local files. Songs in
// a format the mod can't decode are converted to MP3 by the server.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "youtube.hpp"   // YtTrack, LogFn

namespace fm {

struct SubsonicConfig {
    std::wstring dir;       // plugins\gta6-custom-radio (songs are kept in cache\subsonic)
    std::string server;     // e.g. http://192.168.1.20:4533
    std::string user;
    std::string password;   // never written to the log; sent as a salted token unless the server can't
    std::string api_key;    // OpenSubsonic API key: used instead of user + password when set
    int cache_mb = 2048;    // song cache size limit
    bool scrobble = true;   // tell the server what plays (play counts, Last.fm through the server)
};

// wanted: the sources asked for in subsonic.txt: a playlist's name, "library" (all the music), "starred"
// (the starred songs), "*" (every playlist). on_list(index, name, tracks, playlist key) runs on Subsonic's
// thread: index = the entry of `wanted` it answers, or -1 for a playlist found through "*" (a new source
// to add). An empty list = it couldn't be read.
void subsonic_start(LogFn log, const SubsonicConfig& cfg, std::vector<std::string> wanted,
                    std::function<void(int, std::string, std::vector<YtTrack>, std::string)> on_list);
void subsonic_stop();
// The connection in a few words for the player ("" = nothing to say yet); n changes with it.
std::string subsonic_status(unsigned& n);

// Subsonic songs share YouTube's track list type; their ids start with "sub:" (never part of a YouTube id).
inline bool subsonic_track(const std::string& id) { return id.rfind("sub:", 0) == 0; }
bool subsonic_cached(const std::string& id, std::wstring& path);   // downloaded already
bool subsonic_downloading(const std::string& id);                  // being downloaded, or waits its turn
bool subsonic_failed(const std::string& id);                       // its download failed
void subsonic_prefetch(const std::vector<std::string>& ids);       // queue songs for download
void subsonic_fetch_now(const std::string& id);                    // download this one first
// A subsonic.txt source line: what it plays ("library", "genre:Rock", a playlist's name, ... ; the part
// after '=' in "Name = genre:Rock") and the name Custom shows for it.
std::string subsonic_source_body(const std::string& line);
std::string subsonic_source_name(const std::string& line);
// A playlist's cover picture (key as on_list gave it) downloaded into `file`; false when the playlist
// has none or the download failed. Blocks; not on the game thread.
bool subsonic_cover(const std::string& key, const std::wstring& file);
// A song's cover art: its id on the server ("" = none; songs of an album share it), and that picture
// downloaded into `file` (blocks; not on the game thread).
std::string subsonic_song_art(const std::string& id);
bool subsonic_art(const std::string& art, const std::wstring& file);
// A Subsonic song (id "sub:...") started at time_ms (Unix ms): played = false says it plays now;
// true records it as played (once it has played long enough). Any thread; sent in the background.
void subsonic_scrobble(const std::string& id, unsigned long long time_ms, bool played);

// For tests: the file extension the mod plays a song as, from the server's suffix and content type
// (empty = have the server convert it to MP3), and the extension of downloaded bytes by their content
// (empty = not audio the mod knows, e.g. an error answer).
std::string subsonic_extension_for(std::string suffix, std::string content_type, int channels);
std::string subsonic_sniff(const unsigned char* p, size_t n);

} // namespace fm
