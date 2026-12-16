// radio_engine.hpp  --  GTA6 Custom Radio: audio side (no game code here).
//
// Owns one worker thread that decodes the current station and feeds it to the
// Windows waveOut device. The game thread only sends commands through the
// thread-safe methods below; nothing here touches game memory.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "spatial_dsp.hpp"
#include "youtube.hpp"

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct Station {
    std::wstring name;   // shown in the log
    std::string  url;    // empty = local music station
    bool youtube = false;   // url is a YouTube / YouTube Music link (songs come from set_tracks)
    int  media = 0;         // 1 = Spotify, 2 = Apple Music, 3 = TIDAL: an app / web player steered through Windows' media controls
};

struct NowPlaying {
    std::string text;     // "Artist - Title" (or the title / file name / stream title alone)
    std::string title;    // song title alone
    std::string artist;   // empty when the file has no artist tag
    double pos_s = 0, len_s = 0;   // position / length of the current song in seconds (0 = unknown)
    std::string id;       // the song's id on its server or YouTube ("sub:...", "plex-..."); empty for files
    std::wstring file;    // a local song's file (empty for server, YouTube and stream songs)
    unsigned play = 0;    // changes every time a song starts (also the same song again)
    int station = -1;     // the source it plays on (-1 = none yet), to tell it from the selected source
};

class RadioEngine {
public:
    void start(LogFn log, std::vector<Station> stations, std::vector<std::wstring> local_files,
               bool shuffle, int volume, int start_station);
    void stop();

    // Commands (any thread).
    void set_playing(bool playing);   // false = paused (device paused, stream dropped after a while)
    // Merely loading a saved source or hearing a distant car is not a player request.
    bool request_media() {
        const int i=station_.load();
        if(!is_spotify(i))return false;
        requested_media_=i;
        return true;
    }
    bool media_requested(int index) const { return index>=0 && requested_media_.load()==index; }
    bool select_station(int index); // restore a previously saved, now available source
    void next_station();
    void prev_station();
    void next_track();                // local music: next file; stream: next station
    void prev_track();                // local music: previous file (restart if >3 s in); stream: previous station
    void change_volume(int delta);
    void set_gain(float g) { gain_ = g; }
    // true: the music goes to the game's sound engine (game_audio.cpp) and this engine's own output is silent.
    void set_game_feed(bool on) { game_feed_ = on; }   // extra 0..1 factor (e.g. distance to the car), smoothed
    // Where the sound comes from, for playback heard from outside (see spatial_dsp.hpp); smoothed.
    void set_spatial(const SpatialParams& p) { std::lock_guard<std::mutex> lk(spatial_mx_); spatial_ = p; }
    void seek_by(int ms);             // scrub the current song (local files); negative = back
    void set_shuffle(bool on);
    // Repeat (issue #57): the song playing now is marked to play again, repeat_count times (0 = until
    // the mark is taken off). Changing the song or the source takes it off; so does using it up.
    void set_repeat(bool on) { repeat_left_ = repeat_count_.load(); repeat_ = on; }
    void set_repeat_count(int n) { repeat_count_ = n < 0 ? 0 : n; repeat_left_ = repeat_count_.load(); }
    bool repeat() const { return repeat_; }
    // Radio clock: while Custom isn't heard but the game runs on (another station, out of the car,
    // radio off), its music "keeps playing"; coming back skips ahead by that time, across songs.
    void set_radio_clock(bool on) { clock_on_ = on; }
    // false while the time shouldn't count: paused by you, the pause menu, the game in the background.
    void set_clock_running(bool on) { clock_running_ = on; }
    void heartbeat();                 // called every game tick; audio pauses if ticks stop (game paused)
    void set_tracks(int station, std::vector<YtTrack> tracks);   // a YouTube station's songs (any thread)
    int track_list_state(int station); // 0 checking, 1 ready, 2 failed
    // A new list of local music files (any thread): new songs join the play order at random places among
    // the ones not played yet, removed ones drop out, the song playing goes on.
    void set_files(std::vector<std::wstring> files);

    int          volume() const { return volume_.load(); }
    int          station_index() const { return station_.load(); }
    bool         media_source(int i) const { return is_spotify(i); }   // Spotify, Apple Music or TIDAL
    size_t       station_count() const { return (size_t)count(); }
    // Adds a music source while running (any thread; e.g. a YouTube link added in game). Returns its
    // index, or -1 when the list is full (kMaxStations).
    int          add_station(Station s);
    static constexpr int kMaxLibraryStations=64, kMaxStations=kMaxLibraryStations+3; // Spotify, Apple Music and TIDAL each have a slot
    std::wstring station_name(int i) const;
    // A source's link ("plex:<name>", "subsonic:<name>", a YouTube link; empty = local music) and kind.
    std::string  station_url(int i) const;
    bool         station_youtube(int i) const;   // its songs come from set_tracks (YouTube, Plex, Subsonic)
    // Takes a source off Custom (or puts it back), e.g. a link removed from youtube.txt while the game
    // runs. Its place stays (indices don't move); switching sources skips it. Taking off the source that
    // plays moves to the next one.
    void         set_station_off(int i, bool off);
    bool         station_off(int i) const { return i >= 0 && i < kMaxStations && off_[i].load(); }
    int          visible_count() const;          // sources on Custom (not taken off)
    int          visible_pos(int i) const;       // its place among them, from 0

    // Now playing, from the file's tags (or the file name / stream title).
    // now_playing_seq() changes every time it changes, so callers can poll cheaply.
    NowPlaying   now_playing() const;
    unsigned     now_playing_seq() const { return title_seq_.load(); }

private:
    void worker();
    void publish_title(const std::string& text, const std::string& song, const std::string& artist, int station = -2);   // -2 = keep the song's source
    void publish_song(const std::string& id, const std::wstring& file, int station);   // a song starts

    mutable std::mutex title_mx_;
    NowPlaying np_;
    std::atomic<unsigned> title_seq_{0};

    LogFn log_ = nullptr;
    // Room for kMaxStations is reserved at start, so adding one never moves the others: readers on
    // other threads use count() and the entries below it, which never change once counted.
    std::vector<Station> stations_;
    std::atomic<int> nst_{0};
    std::mutex add_mu_;
    int count() const { return nst_.load(std::memory_order_acquire); }
    std::vector<std::wstring> files_;        // worker thread only (after start)
    std::mutex files_mu_;
    std::vector<std::wstring> new_files_;    // from set_files, picked up by the worker
    std::atomic<bool> files_new_{false};
    std::mutex yt_mu_;
    using Playlist = std::shared_ptr<const std::vector<YtTrack>>;
    std::vector<Playlist> yt_;   // immutable per-station snapshots; null = loading, empty = failed
    std::atomic<bool> shuffle_{true};
    std::atomic<bool> repeat_{false};
    std::atomic<int> repeat_count_{1}, repeat_left_{1};
    std::atomic<bool> clock_on_{false};
    std::atomic<bool> clock_running_{false};
    std::atomic<bool> reshuffle_req_{false};

    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::atomic<int> requested_media_{-1};
    std::atomic<bool> playing_{false};
    std::atomic<int>  volume_{90};
    std::atomic<float> gain_{1.0f};
    std::atomic<bool> game_feed_{false};
    mutable std::mutex spatial_mx_;
    SpatialParams spatial_{};
    SpatialParams spatial() const { std::lock_guard<std::mutex> lk(spatial_mx_); return spatial_; }
    std::atomic<int>  station_{0};
    std::array<std::atomic<bool>, kMaxStations> off_{};
    std::atomic<int>  station_gen_{0};   // bumped on station change / skip
    std::atomic<unsigned long long> hb_ms_{0};
    std::atomic<int>  track_cmd_{0};
    std::atomic<int>  seek_ms_{0};     // 0 = next file, 2 = previous file
    std::atomic<unsigned long long> np_pos_{0}, np_len_{0};   // frames
    std::atomic<unsigned> np_rate_{0};
    bool is_stream(int i) const { return i >= 0 && i < count() && !stations_[i].url.empty() && !stations_[i].youtube; }
    bool is_spotify(int i) const { return i >= 0 && i < count() && stations_[i].media != 0; }
};

} // namespace fm
