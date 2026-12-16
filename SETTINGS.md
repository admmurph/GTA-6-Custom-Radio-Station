# Custom Radio v1.7.3 settings

Open **Pause → Custom Radio Settings**, then highlight a setting to see what it does and its factory default. Defaults below use the INI representation, not your saved values. The same help stays visible while you edit.

Switches save when flipped, list sliders save when you release them or stop adjusting, and choosing an option saves that choice. Text, recorded shortcuts and exact numeric edits use **Save**; backing out discards the draft. Type or paste a **Station name**. Backspace deletes, Enter saves, Esc cancels. The logo filename is INI-only and loads at startup. Switching apps keeps your page and unsaved text; come back to the game to continue.

**Restore default** resets the selected option immediately. **Restore all** resets just the current tab in one save. If a changed setting conflicts with a file edit, nothing is reset.

**Controls** groups controller wheel actions and keyboard shortcuts. Only seeking requires the Custom radio wheel or speaker screen. Hold **U** to rewind or **O** to seek forward. Other controller actions are in **Advanced**. **Controller icons** is in **Appearance**. To take every shortcut from one ready-made layout instead, see [Controls presets](#controls-presets).

**Settings** and **Advanced** refer to the in-game menu. **INI only** means the setting is kept out of the menu; its file is `plugins/gta6-custom-radio/radio.ini` under the game's `bin` folder.
Own-player settings apply only when the mod plays audio itself. When game audio is active, the game handles speaker range, direction and muffling.

## Playback & volume

| Key | Where | Default | What it does |
| --- | --- | --- | --- |
| `volume` | Settings | `90` | Sets Custom Radio volume independently. With game audio, 90% Custom roughly matches built-in stations at 100%; track loudness can differ. |
| `game_radio_volume` | Settings | `100` | Scales the built-in stations separately from Custom Radio. 100% leaves their level unchanged. The game's Media slider still applies, and the stock-volume adjustment needs its hook. |
| `shuffle` | Settings | `1` | Shuffles local, YouTube and Plex tracks. When Spotify is selected, the mod also asks its player to change shuffle. |
| `repeat_count` | Settings | `1` | How many more times the song plays when you repeat it (hold `pad_wheel_hold_repeat`, R3 by default). `0` repeats it until you hold R3 again or change the song. Works on local music, YouTube, Plex, and Spotify / Apple Music / TIDAL (the mod takes the app back to the start of the song just before it ends). |
| `radio_clock` | Settings | `1` | Keeps track libraries moving while tuned away or out of range. It does not advance Spotify or live streams, or run while paused. |
| `pause_when_unfocused` | Settings | `0` | Pauses Custom when you switch to another app. The radio settings window still counts as part of the game. |
| `level_songs` | Settings | `1` | Evens out local, YouTube and Plex track loudness. Uses ReplayGain when present; otherwise the mod measures loudness in the background. Starts with the next track. |
| `mode` | INI only | `wheel` | Choose Custom on the wheel, by shortcut, or when Radio Off is selected. `wheel` adds a station to the wheel; `hotkey` requires assigning a toggle shortcut first; `radio_off` plays Custom when you select Radio Off. |
| `game_sound` | INI only | `1` | Uses the game's speakers and effects instead of the mod's own player. Requires wheel mode, the shipped audio index, and a working hook. |
| `music_boost` | Advanced | `6` | Adds gain to Custom music played through the game. The slider runs from -12 to +18 dB (40% = 0 dB, 60% = +6 dB). The engine limits loud peaks. Opening Settings does not rewrite an older out-of-range INI value. |
| `level_target` | Advanced | `-12` | Sets the loudness for leveled songs. A higher number is louder. The slider runs from -20 to -10 LUFS (80% = -12 LUFS). For example, -10 is louder than -16. Starts with the next track. |
| `level_mode` | Advanced | `track` | Level songs individually, or keep their differences on tagged albums. Album mode uses album ReplayGain when present and otherwise falls back to track leveling. Starts with the next track. |
| `silence_clone` | INI only | `1` | Removes stock songs from the copied station in own-player mode. |
| `mute_game_radio` | INI only | `1` | Mutes the built-in station while Custom is selected in a car using the fallback player. Has no effect with working game audio or in Radio Off mode. |
| `media_slider` | INI only | `1` | Internal mixer channel for the Media slider. Minus one disables the hook. Leave at the default unless troubleshooting; the built-in stations volume adjustment needs this hook. |

## World radios

| Key | Where | Default | What it does |
| --- | --- | --- | --- |
| `world_genre` | Settings | `any` | Choose which world radios are allowed to pick Custom. **Any taste** uses the chance slider; **Off** prevents world radios from choosing Custom; **Specific genre** uses the game's taste matching. Fixed stations are not replaced by the chance slider. Requires game audio. Affects the next time a car or location chooses a station, not radios already playing. |
| `world_share` | Settings | `10` | Chance an eligible world radio picks Custom in Any taste mode. This is a percentage of eligible picks, not a percentage of all nearby vehicles. Affects the next time a car or location chooses a station, not radios already playing. |
| `car_share` / `place_share` | radio.ini only | Unset | With Any taste: separate chances (0-100) for cars and for places (shops, bars, clubs). Unset = `world_share`. |
| `play_outside_car` | INI only | `1` | Keeps Custom audible after you exit the car in own-player mode. The car radio must stay on and tuned to Custom. |
| `outside_range` | INI only | `35` | Controls how far Custom carries from your car in own-player mode. Range: 5-100 m. |
| `outside_volume` | INI only | `0.7` | Sets the level just outside your car in own-player mode. |
| `car_muffle` | INI only | `0.5` | Controls how muffled your car radio sounds outside in own-player mode. |
| `play_from_radios` | INI only | `1` | Plays from nearby speakers tuned to Custom in own-player mode. |
| `radio_range` | INI only | `15` | Controls how far Custom carries from speakers in own-player mode. Range: 5-100 m. |
| `radio_volume` | INI only | `0.8` | Sets the level next to a world speaker in own-player mode. |
| `spatial_sound` | INI only | `1` | Simulates direction and extra muffling in own-player mode. |

## Wheel & appearance

| Key | Where | Default | What it does |
| --- | --- | --- | --- |
| `station_name` | Settings | `Custom` | Changes the name of Custom on the radio wheel. Requires the mod's custom station text. Reopen the radio wheel to see the new name. |
| `custom_text` | INI only | `1` | Gives Custom its own name and song text on the radio wheel. |
| `station_icon` | INI only | `-1` | Fallback game icon: -1 uses the hidden Thrillbilly slot, 0 the legacy icon and 1-22 a numbered station. The default CUSTOM artwork uses the hidden slot. |
| `custom_logo` | INI only | `logo.png` | Your image in the radio folder takes priority. With no `logo.png`, the default and legacy slot use the CUSTOM image embedded in the plugin. Leave this setting empty for a game icon only. Loaded at startup. |
| `song_lines` | Settings | `1` | Shows the song title and artist under the station name on the wheel. Requires custom station text. Reopen the wheel to see the change. |
| `show_song` | INI only | `1` | Allows song information in the main label via the wheel text template. |
| `wheel_text` | INI only | `"{station}"` | Formats the main wheel label with station name, song or artist. Use `{station}`, `{title}`, `{artist}`, `{song}` and `~n~` for a line break. |
| `song_max_chars` | INI only | `40` | Limits wheel track text to 1-128 characters. Zero removes the limit. |
| `song_bar` | Settings | `1` | Shows track progress and duration on the wheel and speaker screens. |
| `now_playing` | Settings | `1` | Choose when the song title and artist pop up on screen. **Off** disables it. **On radio changes** includes skips, radio on, station changes and Custom source changes. **Every song** also shows it for new tracks on Custom. |
| `now_playing_art` | Settings | `1` | The Now Playing card shows the song's picture: the album cover from Subsonic or Plex, the video's thumbnail for YouTube, or the picture inside a local file. Pictures are kept in `cache\art`; VISE's overlay draws copies kept in its `scripts\gta6-custom-radio` folder. Through VISE's overlay, up to 48 different pictures show per session. |
| `game_font` | Settings | `1` | The Now Playing card, the controls and the song bar use the game's own fonts. **Off** uses Barlow. |
| `now_playing_game` | Settings | `1` | The card also names the songs of the game's own stations: when you tune one, and with **Every song** for each new song. **Off** shows it only for Custom and your playlist stations. |
| `now_playing_paused` | Settings | `0` | The pause menu shows the playing song in its lower right corner. **Off** hides the card while the game is paused; one that was showing comes back for the rest of its time after the pause. |
| `now_playing_seconds` | Advanced | `4` | The meter shows 500-10,000 ms. Exact entry and the INI use seconds (0.5-10). |
| `now_playing_x` | INI only | `0.0165` | Position of the card's left edge as a fraction of the screen width. |
| `now_playing_y` | INI only | `0.695` | Preferred bottom edge as a fraction of screen height. Moves up to clear the controls or a detected HUD panel. |
| `bar_x` | INI only | `0.4350` | Horizontal start of the wheel progress bar, relative to screen width. |
| `bar_y` | INI only | `0.2850` | Vertical position of the wheel progress bar, relative to screen height. |
| `bar_width` | INI only | `0.1220` | Width of the wheel progress bar as a fraction of screen width. |
| `bar_height` | INI only | `0.0055` | Thickness of the wheel progress bar as a fraction of screen height. |
| `bar_text` | INI only | `0.0250` | Size of the progress bar's time labels, relative to screen height. |
| `bar_color` | INI only | `FD8AB4` | Progress fill color: RRGGBB, or RRGGBBAA to include opacity. |
| `show_controls` | Settings | `1` | Shows animated keyboard, PlayStation or Xbox icons on the wheel and supported speaker screens. It does not hide Settings guidance. Lists only the active preset's device; with `controls_preset=auto` it switches to the device you used last. Held actions show their time, such as **(hold 4s)**. |
| `vol_bar_height` | INI only | `0.085` | Height of the wheel volume indicator relative to screen height. |
| `vol_bar_seconds` | INI only | `2` | After a volume change the bar stays on the open wheel for 0-10 seconds, then fades over half a second. Zero starts the fade immediately. |
| `speaker_bar_x` | INI only | `0.4350` | Horizontal position of the progress bar on speaker screens. |
| `speaker_bar_y` | INI only | `0.2800` | Vertical position of the progress bar on speaker screens. |

## Controls

### Controls presets

Choose **Controls preset** at the top of **Settings → Controls**, or set `controls_preset` in `radio.ini` (the first setting in a new file; an update adds it to the end of an existing one). It decides where every shortcut comes from. **Restart the game after changing it**; the menu reminds you when you save. Until then your current controls stay active.

| Value | What you get |
| --- | --- |
| `custom` | The default. Uses the individual `key_*` and `pad_*` lines below, which the in-game menu edits. |
| `auto` | The `keyboard` keys and the controller wheel buttons together, so you can switch device mid-game. The controls box shows only the device you used last: keyboard keys after keyboard or mouse input, controller buttons after a controller press, stick or trigger. Xbox or PlayStation names follow the controller in use (see **Controller icons**). |
| `xbox` | Xbox controller radio wheel controls only. |
| `dualsense` | The same controls on a DualSense, DualSense Edge or DualShock 4, written with PlayStation names. |
| `keyboard` | Keyboard shortcuts only. All controller shortcuts are unassigned, and the controls box and seek bar show no controller buttons. The triggers still seek if you pick up a controller. |

A preset is a complete, clean set: it assigns every binding except shuffle and Custom on/off, and anything not listed for it is unassigned. While a preset is selected, the other `key_*` and `pad_*` lines are ignored and the menu shows the preset's bindings greyed out; choose **Custom** to change them. `key_shuffle`, `pad_shuffle`, `key_toggle` and `pad_toggle` always come from your own lines, so you can assign them under any preset. **Restore all** on Controls first sets the preset back to Custom and keeps your own bindings. Your own lines stay in the file for when you return to `custom`.

The controller presets are built for the game's **press and hold D-pad Left** radio wheel. Your left thumb stays on D-pad Left, so the other D-pad directions are out of reach. On the open wheel the bumpers change stations and A / Cross turns the radio on and off. So the presets never use the D-pad, the bumpers, the left stick or A / Cross. Everything sits under your right thumb. The two centre buttons change songs with a tap and sources with a hold; the face buttons change volume, and holding R3 pauses:

| Action on the open wheel or speaker screen | `xbox` | `dualsense` | `keyboard` |
| :--- | :--- | :--- | :--- |
| Next / previous song | Tap Menu / View | Tap Options / Create | `=` / `-` |
| Next / previous source | Hold Menu / View (4 s) | Hold Options / Create (4 s) | `.` / `,` |
| Volume up / down | Y / B | Triangle / Circle | `0` / `9` |
| Seek forward / back | RT / LT | R2 / L2 | O / U (hold) |
| Play / pause | Hold RS (2 s) | Hold R3 (2 s) | P |
| Custom on/off, shuffle | Your own | Your own | Your own |

The `keyboard` keys fit a 60% keyboard (no Pause, Home, End, Page or arrow keys) and stay clear of the Vodka runner's default keys; songs and sources follow GTA V's song and station keys. O / U are also Vodka's trigger-pressure keys, but only inside its detected minigames.

`auto` has the `keyboard` column and the controller column at the same time. Xbox and DualSense use the same physical buttons, so `auto` works with either; the names on screen follow the controller you pressed last.

When a button has both a tap and a hold, the song changes when you let go, so a hold never also skips the song. Change the hold times under **Controls → Controller - Radio wheel** (`source_hold_seconds`, `pause_hold_seconds`: 0 to 10 seconds, half-second slider steps, 0 acts on press); they apply with any preset, and the controls box shows them, for example **Next source (hold 4s)**. They work the same in a car and on foot, with headphones or a speaker's radio screen.

Seeking with the triggers is built in and works the same in every preset. The controller presets leave the shortcuts for when the wheel is closed unassigned, because those would fire while you drive. Keyboard song, volume, source and pause keys work without the wheel, as described below. The preset doesn't change **Controller icons**: choose PlayStation there if your DualSense appears as an Xbox controller.

If the game is set to open the radio wheel with a single **press** of D-pad Left instead of holding it, the mod currently only accepts controller wheel controls while D-pad Left is held down.

### All bindings

| Key | Where | Default | What it does |
| --- | --- | --- | --- |
| `controls_preset` | Settings | `custom` | Takes every shortcut from the `auto` (Automatic), `xbox`, `dualsense` or `keyboard` preset. `custom` uses the bindings below. Restart the game after changing it. |
| `key_toggle` | Settings | Unassigned | Optional in wheel mode. LarpCity uses F8 for vehicle camera auto-centering. |
| `key_pause` | Settings | `PAUSE` | Pauses or resumes the current Custom source. |
| `key_next_track` | Settings | `END` | Skips to the next track in the current source. |
| `key_prev_track` | Settings | `HOME` | Plays the previous track in the current source. |
| `key_vol_up` | Settings | `=` | Raises Custom volume by five points without opening the wheel. |
| `key_vol_down` | Settings | `-` | Lowers Custom volume by five points without opening the wheel. |
| `pad_toggle` | Advanced | Unassigned | Turns Custom on or off in the car. |
| `pad_pause` | Advanced | Unassigned | Pauses or resumes the current Custom source. |
| `pad_next_track` | Advanced | Unassigned | Skips to the next track in the current source. |
| `pad_prev_track` | Advanced | Unassigned | Plays the previous track in the current source. |
| `pad_vol_up` | Advanced | Unassigned | Raises Custom volume by five points without opening the wheel. |
| `pad_vol_down` | Advanced | Unassigned | Lowers Custom volume by five points without opening the wheel. |
| `pad_shuffle` | Advanced | Unassigned | Temporarily toggles shuffle; asks Spotify to change shuffle if selected. |
| `pad_repeat` | Advanced | Unassigned | Repeats the song playing, or stops repeating it, at any time, e.g. `LB+DOWN`. |
| `pad_wheel_hold_repeat` | Settings | `RS` (R3) | Hold on the open wheel (for `pause_hold_seconds`) to repeat the song playing; hold again to stop. If play / pause is on the same button (the Xbox, PlayStation and Automatic presets), a tap plays / pauses and a hold repeats. |
| `scrub_step_seconds` | Controls → Radio wheel | `5` | On the Custom wheel or speaker screen, use R2/RT to fast-forward or L2/LT to rewind. Full presses move 1 to 20 seconds per step; a light press moves one second. Hold to repeat. |
| `key_scrub_fwd` | Settings | `O` | Hold to seek forward in one-second steps with the Custom radio wheel or speaker screen open. |
| `key_scrub_back` | Settings | `U` | Hold to seek backward in one-second steps with the Custom radio wheel or speaker screen open. |
| `key_shuffle` | Settings | Unassigned | Temporarily toggles shuffle; asks Spotify to change shuffle if selected. |
| `key_repeat` | Advanced | Unassigned | Repeats the song playing, or stops repeating it. |
| `wheel_volume` | Settings | `1` | Use the volume buttons on the car wheel or a supported speaker screen. Custom and built-in stations have separate levels. Both levels save automatically and persist after restart. The optional anytime shortcuts are independent. |
| `button_names` | Settings | `auto` | Controls labels in Settings, the radio wheel and supported speaker screens. Automatic follows the controller you pressed last and switches as soon as you use the other one; forcing a style does not change bindings. |
| `pad_wheel_vol_up` | Settings | `Y` | Raises the current station's volume on the wheel or a supported speaker screen. |
| `pad_wheel_vol_down` | Settings | `B` | Lowers the current station's volume on the wheel or a supported speaker screen. |
| `volume_step` | Settings | `5` | 1 to 10 percentage points per wheel press. Other volume shortcuts stay at five. |
| `pad_wheel_next_track` | Settings | `UP` | Next song with Custom selected on the wheel or a supported speaker screen. |
| `pad_wheel_prev_track` | Settings | `DOWN` | Previous song with Custom selected on the wheel or a supported speaker screen. |
| `pad_wheel_pause` | Settings | Unassigned | Hold on the wheel or a supported speaker screen to pause or resume Custom. |
| `pad_wheel_hold_next_source` | Settings | Unassigned | Hold on the wheel or speaker screen for the next source. Can share a button with `pad_wheel_next_track`: a tap then skips the song on release. |
| `pad_wheel_hold_prev_source` | Settings | Unassigned | Hold on the wheel or speaker screen for the previous source. Can share a button with `pad_wheel_prev_track`. |
| `pause_hold_seconds` | Settings | `2` | How long to hold `pad_wheel_pause`, 0-10 seconds. 0 acts on press. |
| `source_hold_seconds` | Settings | `4` | How long to hold the source hold buttons, 0-10 seconds. 0 acts on press, and a song tap on the same button never fires. |
| `pad_wheel_source` | Settings | `X` | Switches Custom's source from the wheel or a supported speaker. |
| `pad_next_source` | Advanced | Unassigned | Cycles forward through Custom's available music sources. |
| `pad_prev_source` | Advanced | Unassigned | Cycles backward through Custom's available music sources. |
| `key_next_source` | Settings | `PGDN` | Cycles forward through Custom's available music sources. |
| `key_prev_source` | Settings | `PGUP` | Cycles backward through Custom's available music sources. |

## Music sources

**Local Files** under **Sources → Library** lists the supported audio in the music folder and its subfolders. Use **Open Music Folder** to manage it in Explorer, or **Refresh list** after external edits. If the selected file is replaced before you confirm, nothing is moved. Deleted songs keep their original folder inside a separate recovery entry: to restore `removed-music\{entry}\Album\intro.wav`, move the file back to `music\Album\intro.wav`. If that name is already in use, keep both files rather than overwriting one.

**Plex** is configured in `plex.txt` next to `radio.ini`. It stores the server, access token, playlists/library selection and cache limit. Edit it outside the game and restart to reconnect. The game menu does not display the access token.

**Subsonic** (Navidrome, Gonic, Airsonic, Ampache and other Subsonic API servers) is configured in `subsonic.txt` next to `radio.ini`: server, user and password (or an OpenSubsonic API key), playlists/library/starred selection and cache limit. Edit it outside the game and restart to reconnect.

| Key | Where | Default | What it does |
| --- | --- | --- | --- |
| `youtube_auto_download` | INI only | `1` | Downloads missing helper tools for YouTube playback. If disabled, install yt-dlp, Deno and FFmpeg in the mod's tools folder yourself. |
| `youtube_auto_update` | INI only | `1` | Checks for a newer YouTube downloader when the game starts. |
| `youtube_cache_mb` | Advanced | `2048` | Sets the YouTube disk cache limit in MiB. Drag in 256 MiB steps or select the slider for presets or exact entry. Above 16 GiB (16,384 MiB), the menu warns about disk use. Exact entry allows up to 1,000,000 MiB. Off disables disk caching, not playback. |
| `youtube_preload` | Advanced | `off` | When a YouTube source starts playing, saves many of its upcoming songs in the background, then goes back to saving the next few. `songs` saves `youtube_preload_songs` songs; `size` saves up to `youtube_preload_mb` MiB. Songs already saved count. Runs once per source each game session, and again when you change a preload setting. The song about to play is always downloaded first. Needs the cache on. |
| `youtube_preload_songs` | Advanced | `50` | Number of upcoming songs to save with `youtube_preload=songs` (1–1000). Stops early if the cache would get full. |
| `youtube_preload_mb` | Advanced | `500` | Amount of music to save with `youtube_preload=size`, in MiB (50 or more). Can't be more than `youtube_cache_mb`: the menu refuses a larger value, the slider ends at the cache size, and lowering the cache lowers this with it. The preload also stops at 95% of the cache so it doesn't push its own songs out. |
| `spotify` | Settings | `1` | Adds Spotify to Custom Radio's sources. The desktop app can play through the game; web playback is not captured. Changes the source list when saved. |
| `spotify_player` | Advanced | `auto` | Automatic prefers the desktop app, which supports the game's directional sound and muffling. The web player uses your browser's audio directly. Takes effect next time you select Spotify. |
| `spotify_launch` | Advanced | `1` | Starts the closed Spotify desktop app when you request playback, not just because Spotify was saved as the last source. Does not open the web player. Used the next time you select Spotify. |
| `spotify_boost` | Advanced | `0` | Adds gain to Spotify audio captured and played through the game. Uses desktop app capture and adds gain on top of automatic leveling. The slider runs from -12 to +18 dB (40% = 0 dB). The web player is unaffected. Opening Settings does not rewrite an older out-of-range INI value. |
| `apple_music` | Settings | `0` | Adds Apple Music to Custom Radio's sources. The desktop app can play through the game; web playback is not captured. Changes the source list when saved. |
| `apple_music_player` | Advanced | `auto` | Automatic prefers the desktop app, which supports the game's directional sound and muffling. The web player uses your browser's audio directly. `window` (App window) reads the Apple Music app window directly if Windows media controls miss song info. Takes effect next time you select Apple Music. |
| `apple_music_launch` | Advanced | `1` | Starts the closed Apple Music desktop app when you request playback, not just because Apple Music was saved as the last source. Does not open the web player. Used the next time you select Apple Music. |
| `apple_music_boost` | Advanced | `0` | Adds gain to Apple Music audio captured and played through the game. Uses desktop app capture and adds gain on top of automatic leveling. The slider runs from -12 to +18 dB (40% = 0 dB). The web player is unaffected. Opening Settings does not rewrite an older out-of-range INI value. |
| `tidal` | Settings | `1` | Adds TIDAL to Custom Radio's sources. The desktop app plays through the game like Spotify does (no web player). Changes the source list when saved. |
| `tidal_launch` | Advanced | `1` | Starts the closed TIDAL desktop app when you request playback. Used the next time you select TIDAL. |
| `hide_uninstalled` | Settings | `1` | Hides streaming sources whose app is not installed on this PC (Spotify and TIDAL are checked; Apple Music is not). 0 = show every source you enabled. |
| `playlist_stations` | Settings | `0` | Wheel mode: every Subsonic, Plex and YouTube playlist gets its own station on the radio wheel (as many as `playlist_slots`), next to Custom unless `playlist_custom=0`. `wheel-stations.txt` is not used. Playlists found after the game starts are added as they arrive. Requires a game restart. |
| `playlist_slots` | Settings | `8` | With `playlist_stations=1`: how many playlist stations the radio wheel gets (1 to 8). With more playlists than stations, next / previous source on a playlist station moves it to the next playlist not on the wheel and renames it; the choices are kept between sessions. Requires a game restart. |
| `playlist_custom` | Settings | `1` | With `playlist_stations=1`: `1` keeps Custom on the wheel for the sources that aren't playlists (libraries, starred songs, music folder, streaming apps); its next / previous source skips the playlists. `0` leaves only the playlist stations. Requires a game restart. |
| `playlist_covers` | Settings | `1` | Wheel mode: a wheel station that plays a Subsonic or Plex playlist shows the playlist's cover as its logo. The wheel reads logos when it opens, so a new cover shows at the next opening. `0` keeps the usual logo. |
