# GTA6 Custom Radio

Add your own station to GTA VI's radio wheel. Play local music, YouTube playlists, Plex, a Subsonic server or Spotify. With game audio on, you can hear the music coming from your car, muffled through closed doors and fading as you walk away.

Rename the station, change controls and manage music from the pause menu. Add your own [station logo](#station-logo) with a single image file. Tune in from a car or a speaker, or let other drivers and shops pick Custom too. Custom doesn't add in-game DJ breaks or commercials.

**[Download installer](https://github.com/admmurph/GTA-6-Custom-Radio-Station/releases/latest/download/Install-GTA6-Custom-Radio.cmd)** · [Download ZIP](https://github.com/admmurph/GTA-6-Custom-Radio-Station/releases/latest/download/GTA6-Custom-Radio.zip) · [What's new](.github/release_notes.md) · [All settings](SETTINGS.md)

## Quick start

For **GTA VI 1.0.2.1 on Windows** with a VISE-compatible runner. Using Frontier? Read the [Frontier setup instructions](#frontier) first.

1. **Close the game** and its launcher.
2. **Download only [`Install-GTA6-Custom-Radio.cmd`](https://github.com/admmurph/GTA-6-Custom-Radio-Station/releases/latest/download/Install-GTA6-Custom-Radio.cmd)** and double-click it. It downloads the rest by itself, so there's no ZIP to extract. If Windows warns about the file, choose **Run** (or **More info → Run anyway**).
3. **Type 1** (Install / Update) and press Enter.
4. **Pick your runner.** The installer lists the runners it finds on your PC: type the number of the one you play with. Your runner is the program you start GTA VI with (`vodka.exe`, `larp.exe`, `vesper.exe`, `victory.exe`, ...). If yours isn't listed, see [If the installer can't find your runner](#if-the-installer-cant-find-your-runner).
5. **VISE prompt:** choose **1** for a fresh install, or **2** if VISE already works in your runner. [Which one?](#which-vise-option-should-i-pick)
6. **Add music.** Start the game and open **Pause → Custom Radio Settings → Sources → Local Files → Open Music Folder**. Drop in your songs or [choose another source](#music-sources).
7. **Tune in.** Get in a car and select **Custom** on the radio wheel. With the wheel open, switch sources with **Page Down** on keyboard, **X** on Xbox or **Square** on PlayStation. For one ready-made layout per device, set a [controls preset](#controls-presets).

![Custom Radio playing Blinding Lights by The Weeknd, with Now Playing, playback progress and keyboard and controller shortcuts](docs/screenshot.png)

[Controls](#controls) · [Settings](#in-game-settings) · [Install or update](#install-or-update) · [FAQ](#faq) · [Troubleshooting](#troubleshooting) · [Credits](#credits)

## Listening in the game

- **Cars:** Turn off the radio to silence Custom. To leave the engine and radio running when you get out, double-tap the exit button.
- **Speakers:** Tune a supported speaker or stereo to Custom. Its low, medium or high volume setting applies on top of Custom's volume.
- **Pausing:** Music pauses with the game. Switching apps alone doesn't pause it by default. To change that, enable **Playback → Pause when unfocused**.
- **Coming back:** Custom remembers your last music source. If your car loads on a different station, select Custom again. Spotify waits for you to request playback.

## Music sources

### Local files

Add songs or entire folders to `music`. Custom scans subfolders and picks up changes within a few seconds. New songs join the queue without reshuffling the tracks still to come.

- **Formats:** MP3, FLAC, WAV, OGG, MP4, M4A, AAC and WMA. Windows decodes the last four. Windows N editions may need the Media Feature Pack. MP4 videos play as audio.
- **Song names:** The wheel uses the title and artist tags when available. Otherwise it shows the filename.
- **Remove a song:** Open **Sources → Local Files**, select a song, choose **Remove song** and confirm. The mod moves it to `removed-music` in your [radio folder](#where-your-files-live).
- **Undo a removal:** Move the song back into `music`. Keep the original album subfolder if you want it, and avoid overwriting a song with the same name. Files deleted in Explorer don't go to `removed-music`.

### YouTube and YouTube Music

**Videos and playlists must be public or unlisted. Private links won't play.** This applies to the songs inside a playlist too.

1. Copy a video or playlist link.
2. Open **Sources → YouTube Links → Add copied link**.
3. Wait for **Ready**, then tune to Custom and switch to the new source. If the status is **Failed**, open the entry and choose **Retry link**.

Different links to the same video count once. Playlists stay separate.

**No free slot** means the source list is full. Remove an unused source and restart the game.

On first use, the mod downloads yt-dlp, Deno and FFmpeg to `tools` (about 150 MB). Watch the `youtube:` lines in `radio.log` for progress. New songs can take a few seconds to start. The mod downloads ahead and checks for yt-dlp updates automatically by default.

Removing a link leaves downloaded audio in the cache. The default YouTube cache limit is **2 GiB**. Change it under **Advanced → YouTube**.

**Preload** (also under **Advanced → YouTube**) helps with big playlists, where most songs aren't saved yet and each one has to stream before it plays. When a YouTube source starts, the mod saves its upcoming songs in the background, either a number of songs or a total size (for example 500 MiB), and then goes back to saving just the next few. Songs already saved count, the preload size can't be more than the cache, and it runs once per source each game session. Each saved song is logged as `youtube: saved …` in `radio.log`, with how long it took.

You can also edit `youtube.txt` while playing. Use one link per line. To name a source, put its name before the link, for example `Chill Mix=https://music.youtube.com/playlist?list=…`.

Only download music you're allowed to use. Check [YouTube's terms](https://www.youtube.com/static?template=terms) before using this feature.

### Spotify

Start a song in Spotify, then select **Spotify** as your source on Custom. You sign in through Spotify, not the mod. The mod uses Windows media controls.

- **Desktop app:** With game audio and Windows process capture available, Spotify plays through the car or speaker with the game's sound effects. The mod lowers Spotify's own output so you don't hear it twice. If capture fails, it tries direct playback.
- **Web player:** Audio goes straight through the browser, without the game's directional sound or muffling. Leave game audio on for your other sources. Volume changes affect the **whole browser**, so keep other tabs quiet.

When you switch sources or close the game normally, the mod restores the mixer levels it changed. It respects later manual adjustments.

**Advanced → Spotify → Player** defaults to **Automatic**, which prefers the desktop app. **Open Spotify if closed** can launch the app when you select Spotify. Loading a save alone doesn't start it. If your car loads on Custom and Spotify is silent, switch away and back.

### Plex

Start the game once, then open `plex.txt` in your [radio folder](#where-your-files-live). Fill in `server=` with your server address and port, for example `http://127.0.0.1:32400` for this PC. Fill in `token=` with your Plex token.

To find it in Plex Web, open a song's **… → Get Info → View XML** and look for `X-Plex-Token` in the address. **Keep the token and `plex.txt` private.**

Choose what to put on the wheel, then restart the game:

- `*` for all music playlists, one source per playlist.
- `library` for your whole library as one source.
- One playlist name per line to include only those playlists.

Custom downloads songs from your server as you play and fetches the next one ahead. Plex has a separate cache in `cache\plex`. Set its size in `plex.txt` with `cache_mb` (default **2048 MiB**).

### Subsonic (Navidrome, Gonic, Airsonic, Ampache, ...)

Works with any server that speaks the Subsonic API, the one players like Supersonic, Feishin and DSub connect to. Start the game once, then open `subsonic.txt` in your [radio folder](#where-your-files-live). Fill in `server=` with the address you give your player app, for example `http://127.0.0.1:4533` for Navidrome on this PC (include the path if the server is under one). Fill in `user=` and `password=`, or `apikey=` on servers that hand out OpenSubsonic API keys. The password is sent as a salted token, not as itself. **Keep `subsonic.txt` private.**

Choose what to put on the wheel, then restart the game:

- `*` for all playlists, one source per playlist.
- `library` for your whole library as one source.
- `starred` for your starred songs.
- One playlist name per line to include only those playlists.

Songs play as they are on the server when the mod can decode them; others (Opus, APE, surround and so on) are converted to MP3 by the server. Subsonic has its own cache in `cache\subsonic`, sized with `cache_mb` in `subsonic.txt` (default **2048 MiB**).

### Playlists on the wheel

Turn on **Settings → Music sources → Playlists on the wheel** (`playlist_stations=1` in `radio.ini`) and restart the game. Every playlist gets its own station, named after the playlist it plays. Subsonic, Plex and YouTube playlists count.

Custom stays on the wheel next to them for your other sources (libraries, starred songs, your music folder, the streaming apps); its next source button skips the playlists. To have only the playlist stations, turn off **Custom with playlists** (`playlist_custom=0`).

Each Subsonic and Plex playlist station shows the playlist's cover on the wheel (**Playlist covers**, `playlist_covers=1`). A new cover appears the next time the wheel opens.

**Playlist stations** (`playlist_slots`, 1 to 8, default 8) sets how many stations the wheel gets. With more playlists than stations, tune a playlist station and press next source (or previous source): the station moves to the next playlist that isn't on the wheel and takes its name. The wheel keeps your choices for the next session. Playlists that load after the game starts (a server's playlists, a YouTube link added in game) fill empty stations as they arrive. With the setting off, `wheel-stations.txt` can still put chosen sources on the wheel next to Custom.

## Controls

These are the defaults for a fresh install (`controls_preset=custom`). Updates keep your existing bindings. The wheel shows your assigned shortcuts. A dash means unassigned. The Custom on/off shortcut and controller shortcuts for when the wheel is closed start unassigned.

| Action | Keyboard | Xbox | PlayStation |
| :--- | :--- | :--- | :--- |
| Next / previous song | End / Home | D-pad ↑ / ↓ | D-pad ↑ / ↓ |
| Play / pause | Pause | — | — |
| Rewind / fast-forward | U / O | LT / RT | L2 / R2 |
| Volume down / up | `-` / `=` | B / Y | Circle / Triangle |
| Next source | Page Down | X | Square |
| Previous source | Page Up | — | — |

**Keyboard:** Only seeking requires the wheel or a supported speaker screen. Song and source shortcuts work when Custom is selected nearby. Volume keys always adjust Custom.

**Controller:** Use the listed buttons with the wheel or speaker screen open. Volume buttons adjust Custom or the built-in stations separately, five points per press by default. For optional shortcuts with the wheel closed, see **Advanced → Controller - Anytime**.

DualSense, DualSense Edge and DualShock 4 work directly without DSX or DS4Windows. If your controller appears as an Xbox device, choose PlayStation under **Appearance → Controller icons**. This only changes the prompts.

**Previous song:** For local, YouTube and Plex tracks, this restarts the current song once you're more than three seconds in. Press again near the beginning to go back a song. Spotify handles Previous itself.

**Seeking:** With Custom playing, release the accelerator or brake before using the triggers. A light press or a keyboard step moves one second. A full press moves five seconds by default. Adjust **Seek step** under **Controls → Controller - Radio wheel**. Hold to repeat. Live streams can't seek. Spotify controls depend on the player.

**Rebinding:** Select the action under **Controls** or **Advanced → Controller - Anytime**. Choose **Change key** or **Change button**, release the controls, then press your new key or button combination. Review it and choose **Save**. Don't include the button that opens the wheel in a wheel binding.

### Controls presets

Choose **Controls preset** at the top of **Settings → Controls** (or set `controls_preset` in `radio.ini`) to replace every shortcut with one clean layout, then **restart the game**. The menu reminds you when you save.

| Value | What you get |
| :--- | :--- |
| `custom` | The default. Your own bindings from the menu or the `key_` and `pad_` lines. |
| `auto` | The keyboard keys and the controller buttons below, all at once. The controls box shows the device you used last and switches as soon as you change device. |
| `xbox` / `dualsense` | Controller buttons only, with Xbox or PlayStation names. |
| `keyboard` | Keyboard keys only. The controls box and seek bar show no controller buttons. |

The controller layout suits the game's **hold D-pad Left** radio wheel. Everything sits under your right thumb, leaving the D-pad, bumpers (stations) and A / Cross (radio on and off) to the game:

| Action on the open wheel or speaker screen | Xbox | PlayStation | Keyboard |
| :--- | :--- | :--- | :--- |
| Next / previous song | Tap Menu / View | Tap Options / Create | `=` / `-` |
| Next / previous source | Hold Menu / View for 4 s | Hold Options / Create for 4 s | `.` / `,` |
| Play / pause | Hold RS for 2 s | Hold R3 for 2 s | P |
| Volume up / down | Y / B | Triangle / Circle | `0` / `9` |
| Fast-forward / rewind | RT / LT | R2 / L2 | O / U |

The keyboard keys work without opening the wheel and fit any keyboard, including 60% ones without Pause, Home, End or Page keys. Songs and sources use GTA V's song and station keys. Shuffle and Custom on/off are never set by a preset: assign your own keys or buttons for them at any time.

A tap changes the song when you let go, so holding never also skips. Change the hold times under **Controls → Controller - Radio wheel**; the controls box shows them, for example **Next source (hold 4s)**. Holds work in a car and on foot, with headphones or at a speaker. While a preset is set, the menu shows its bindings greyed out; choose **Custom** to change them. Shuffle and Custom on/off stay editable. See [Controls presets](SETTINGS.md#controls-presets) for details.

## In-game settings

Open **Pause → Custom Radio Settings**, directly below **Settings**. There's no separate gameplay shortcut. Highlight a setting to see its default and when changes take effect.

| I want to… | What to change |
| :--- | :--- |
| Match the other stations' volume | In **Playback**, start with Custom at **90%** and built-in stations at **100%**. With game audio, these are roughly equal. It varies by song. The two levels save separately. |
| Play songs in order | Turn off **Playback → Shuffle** for local, YouTube and Plex tracks. Spotify follows if supported. The shuffle shortcut only changes the current session. |
| Repeat a song | Hold **R3** on the radio wheel for 2 seconds while the song plays; hold again to stop. **Playback → Repeat times** sets how many more times it plays (0 = until you stop it). Works on every source but live streams. If play / pause is also on R3, a quick press plays or pauses. |
| Play music kept in another folder | Put a Windows shortcut to that folder in the `music` folder. Its songs play on Custom without being copied. |
| Resume where I left off when tuning back in | Turn off **Playback → Radio Clock**. By default, track lists keep moving while you're tuned away or out of range. Pausing stops the clock. Spotify and live streams are excluded. |
| Even out quiet and loud songs | **Playback → Even out song volume** is on by default. Custom uses ReplayGain tags or measures the track. Adjust the target under **Advanced → Audio**. Changes start with the next song. |
| Hear Custom in other cars | With game audio on, set **World → Genre filter** to **Any taste**, then adjust **Custom Radio chance**. At 10%, about one in ten eligible station choices is Custom. Fixed stations and radios already playing don't change. Choose **Off** to stop new picks. For different chances in cars and in places (shops, bars, clubs), set `car_share` and `place_share` in `radio.ini`. |
| Rename the station | Edit **Appearance → Station name**, save and reopen the wheel. |

Sliders and switches save automatically. Choose **Save** for text, exact numbers and bindings. **Restore default** resets one setting. **Restore all** resets only the current tab. Both act immediately and leave music and links alone.

See the [menu guide](docs/pause-row.md) for editing and the [settings reference](SETTINGS.md) for every option, including INI-only settings. Restart after editing `radio.ini` directly.

### Station logo

The **CUSTOM** artwork is built in. Put a square `logo.png` (ideally 256 × 256) beside `radio.ini` and restart to use your own. To restore the artwork, move your image out, keep `custom_logo=logo.png` and `station_icon=-1`, then restart. Leave `custom_logo=` empty to use the game's icon instead.

### Fonts and button icons

Open `radio-menu-theme` in the radio folder. Replace `body.ttf` or `heading.ttf`, or swap individual PNGs in `prompts` using the [same filenames](src/menu_prompts.hpp). Restart the game. The installer fills in missing files without replacing your overrides. The fonts aren't installed in Windows. If the theme doesn't load, the mod has fallback fonts and button graphics.

## Install or update

Close the game and its launcher, then run `Install-GTA6-Custom-Radio.cmd` and type **1** (Install / Update). Updating works the same way as installing.

- **Installer on its own (easiest):** download just `Install-GTA6-Custom-Radio.cmd` and run it. It downloads the latest release of this fork each time.
- **ZIP:** extract the whole ZIP anywhere *except* your game or runner folder (Downloads is fine), then run the installer inside the extracted `GTA6-Custom-Radio` folder. It installs exactly the version you extracted. Don't copy the ZIP's files into your game yourself: the installer puts them in the right place and keeps your settings.

### If the installer can't find your runner

The installer looks for runners that are running, in your Downloads, Desktop, Documents and Games folders, and then on every drive. When it asks for the runner folder you can also:

- **Drag your runner's `.exe` into the installer window** and press Enter. This is the surest way.
- **Paste the folder's path:** open the folder in File Explorer, click the address bar and copy it, then paste it into the installer window (Ctrl+V or right-click) and press Enter.
- Type **B** to pick the folder in a window, or **S** to search all drives again.

A folder above the runner works too (for example the folder you unzipped the runner into): the installer looks inside it. Don't pick the GTA VI game files folder (the one with `.rpf` files), the installer refuses it.

Neither updates the radio in the background. Updates keep your settings, bindings, music, logo and YouTube links. Coming from 1.6.x? Use the new installer rather than replacing just the ASI so you also get the fonts and icons.

### Which VISE option should I pick?

VISE loads the mod. On standalone runners, the **second prompt** lets you choose:

| Choose | What happens |
| :--- | :--- |
| **1 · VISE and Custom Radio** | Checks for the latest VISE release and installs or updates it if needed, then installs the radio. If you already turned off the overlay, setup asks before enabling it. |
| **2 · Custom Radio only** | Installs the radio without changing VISE, its settings or input plugins. Choose this to keep a working version. |
| **0 · Cancel** | Stops before changing files. |

**Enter** chooses 2 if the installer finds any signs of VISE, even an incomplete installation. Otherwise it chooses 1. If you see **No complete VISE install detected**, choose **1** to install VISE unless your runner provides its own compatible loader.

Custom Radio has been tested with **VISE 0.4.0 and 0.5.0**. If either is already working, choose **2** to update just the radio. Other versions may work. If setup reports an incompatible interface, the radio won't load with that version.

<details>
<summary>Command-line installs</summary>

Replace `C:\Games\Larp` with your runner folder. The first command requests both components without prompting. The second leaves VISE alone.

```bat
Install-GTA6-Custom-Radio.cmd /install "C:\Games\Larp"
Install-GTA6-Custom-Radio.cmd /install "C:\Games\Larp" /skipvise
```

</details>

### Runner compatibility

Windows is the tested platform. The installer recognizes `larp.exe` (including CNF-Larp), `larpslop.exe`, `vodka.exe`, `vesper.exe`, `victory.exe`, `foxhound.exe`, `darner.exe` and `oceandrive.exe`. Detection doesn't guarantee every build works. On Nerr, check for an existing input loader before agreeing to replace it.

### Frontier

Turn off **Custom Radio** in the launcher but leave the integrated host on. Select the runner folder, not `script-host`. The installer uses the built-in host. If its folders are missing, repair Frontier first. Don't install a second VISE. Uninstall the external radio before re-enabling the built-in one.

### Where your files live

| Setup | Radio folder |
| :--- | :--- |
| Standalone | `<runner EXE folder>\plugins\gta6-custom-radio\` |
| Frontier | `<runner>\bin\script-host\gta6-custom-radio\` |

Larp usually keeps its executable in `bin`. If `vodka.exe` is in the main folder, look for `plugins` right there.

**Back up** `music`, `removed-music`, `radio.ini`, `youtube.txt`, `plex.txt`, `subsonic.txt`, `logo.png` and any custom theme files before moving installations.

<details>
<summary>Free up space or reset saved playback</summary>

Close the game first.

- `cache` holds downloaded YouTube songs and the separate `cache\plex` folder. Clear only the cache you want to rebuild. The mod will download those songs again.
- `tools` contains YouTube helpers. Missing tools download again if `youtube_auto_download=1`.
- `loudness.txt` stores measurements. Deleting it makes the mod measure songs again.
- `state.ini` remembers the last station and source. Remove it only to forget those choices.

</details>

### Uninstall

Close the game and choose **[2] Uninstall** on the **first** installer screen. Answer **No** to **“Delete that folder too?”** to keep your songs, settings, links and recoverable tracks. VISE stays installed. Frontier keeps its shared profile.

<details>
<summary>Manual install, update and removal on standalone runners</summary>

Install [VISE](https://github.com/letilav0/VISE/releases/latest) first. For a new installation, copy the extracted `plugins` folder next to the runner EXE. Remove any old `gta6-fm.asi` before starting. The new radio won't load alongside it.

To update, replace `gta6-custom-radio.asi` in `plugins` and both `custom-index.lsix` and `dj-index.lsix` in the radio folder. Copy `fonts` and `radio-menu-theme` without overwriting personal files. Keep your own `radio.ini` and `youtube.txt`.

To remove the mod by hand, delete only `plugins\gta6-custom-radio.asi`.

</details>

## FAQ

**Can I add music while playing?** Yes. Add files to `music` or links under **Sources → YouTube Links**. Plex configuration changes need a restart.

**Can I use Spotify Free?** Yes. The mod doesn't require Premium. Ads and [Spotify's playback rules](https://support.spotify.com/us/article/shuffle-play/) still apply.

**Can I use a private YouTube playlist?** No. Make it unlisted or public first.

**Can I use my own logo?** Yes. Put `logo.png` next to `radio.ini` and restart.

**Will an update delete my music or settings?** No. Use **Install / Update**, not Uninstall.

**Can I keep my VISE version?** Yes. Choose **Custom Radio only** at the second prompt. You still need a compatible loader.

## Troubleshooting

| Symptom | Check first |
| :--- | :--- |
| No `radio.log` | Check the [radio folder](#where-your-files-live) for the runner you actually launched. On standalone setups, `gta6-custom-radio.asi` goes in `plugins`, beside the radio folder. Check `vise.log` for loading errors. |
| `abi_mismatch` in `vise.log` | Using Custom Radio 1.7.0 with VISE 0.4.0? Update the radio to 1.7.1 or newer. Otherwise check the VISE version your runner loaded. |
| No settings row | On VISE 0.5.0, update Custom Radio to 1.7.3 or newer and let your save finish loading. If the row is still missing, pause and look for **Custom Radio Settings** at the lower left. If another mod owns the screen, this alternate panel works best with a mouse. Try borderless mode. |
| No Custom station | Get out of the car and back in. Check `wheel:` lines in `radio.log` and look for an old `gta6-fm.asi`. |
| No sound | Check the selected source, Custom volume and the game's Media volume. For a speaker, also check its own volume. |
| No Local Music source | Put a supported song in the active profile's `music` folder. Wait a few seconds and refresh **Sources → Local Files**. |
| Two songs playing at once | With game audio, check both `.lsix` files match game version 1.0.2.1. With the mod's own player, check `silence_clone=1`. A brief note at the start is a [known limitation](#known-limitations). |
| Black screen while loading | Close the game, try `custom_text=0` in `radio.ini` and restart. This disables custom station text. |
| YouTube won't play | Check link visibility and internet access, then look for `youtube:` in the log. Check `youtube_auto_update=1`, restart and retry the link. |
| Spotify isn't detected | Play a song and check Windows media controls. If `0x80070422` appears in the log, a required service may be disabled. Check Windows' Now Playing Session Manager (`NPSMSvc`). |
| Spotify is silent after quitting | Play a song and check Spotify's volume and mute switch in Windows Volume Mixer. |
| Missing progress bar or legend | In **Appearance**, check **Show progress bar** and **Show radio controls**. Check `enable_overlay` in `vise.ini`. With `enable_overlay=true`, the mod can draw through VISE. If it uses a separate window instead, try borderless or windowed mode. Game-only recordings may miss that window. Check `radio HUD:` in the log. |
| Wrong buttons or missing icons | Check your bindings, `controls_preset` in `radio.ini` and **Appearance → Controller icons**. Use the full installer to restore missing theme files. |
| Can't rebind in the menu | A controls preset owns every binding. Set **Controls → Controls preset** to **Custom** and restart. |
| New settings are missing from `radio.ini` | The mod adds them when it starts. If they're still missing, the installer ran on its own and fetched the public release instead of the build you extracted. Run it from the extracted folder, beside `plugins` and `SOURCE.txt`. |
| Inputs happen twice | If Larp or Vodka already handles keyboard input, close the game, rename `plugins\vise-mnk.asi` to `vise-mnk.asi.off` and restart. Rename it back to undo. |

### Reporting a problem

**Save the logs before restarting.** In the radio folder, `radio.log` covers the current run and `radio.log.1` keeps the previous non-empty log. Another restart can replace it. If there's no radio log, send `vise.log` from beside your standalone runner executable.

[Report a problem](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/issues) with your runner, VISE and radio versions, the source, steps and symptoms. For cuts or crackling, include the track and approximate time. For missing or overlapping UI, include a screenshot and HUD size. Remove private details. Never post tokens, `plex.txt` or `subsonic.txt`.

## Known limitations

- The radio indexes target GTA VI **1.0.2.1**. Other game revisions may not work.
- [Linux and Proton support](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/issues/33) is incomplete. Spotify, YouTube and switching apps can behave differently.
- Some players report [brief cuts](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/issues/30) or crackling. We're investigating.
- You may hear a moment of the original song before Custom takes over. Nearby Back Country radios can lose DJ lines or swap audio with Custom when both play the same recording.
- Linked music folders support playback but not in-game removal.
- Some runners need the alternate settings panel instead of the native pause menu.
- Controller wheel controls need D-pad Left held down. The game's single-press radio wheel option isn't supported for them yet.
- The Spotify web player doesn't get game audio effects.

<details>
<summary>Technical notes, building from source and licenses</summary>

## Technical notes

VISE loads the plugin without modifying the game's files. Game audio uses the `.lsix` indexes to recognize radio songs and DJ recordings. The indexes contain fingerprints, not audio. The pause menu uses the game's widgets when available. The wheel display uses VISE's drawing callbacks or a separate click-through window.

## Building from source

Use Visual Studio 2022 with C++ and the Windows SDK, CMake 3.24+ and stable Rust with Cargo for `x86_64-pc-windows-msvc`. From the repository root:

```bat
git clone --branch v0.4.0 --depth 1 https://github.com/letilav0/VISE vise-sdk-src
cmake -S . -B build -A x64 -DVISE_ROOT=vise-sdk-src
cmake --build build --config Release
```

Output: `build\modules\Release\gta6-custom-radio.asi`. The release build uses the VISE 0.4.0 SDK (ABI 1.1). CI checks that the packaged plugin still loads against that interface and runs offline pause menu tests for both 0.4.0 and 0.5.0. Those tests don't cover future VISE versions.

See the [native settings adapter license](third_party/radio-native/LICENSE) (GPL-3.0-or-later), [MinHook license](third_party/minhook/LICENSE.txt) and [release data generators](tools/README.md). The original GTA6-FM is provided as-is for educational and personal use.

</details>

## Credits

This mod is a PC/VISE port of **GTA6-FM** by **mastersword64**, originally a PS5 mod:
https://github.com/mastersword64/GTA6-FM

It's built on his work: the idea, the radio-wheel approach and the music player design all come
from GTA6-FM. The audio decoders (dr_mp3, dr_flac,
dr_wav by David Reid, stb_vorbis by Sean Barrett) come with his project.
It runs on **VISE** by letilav0: https://github.com/letilav0/VISE

### Contributors

| | Contribution |
| :--- | :--- |
| [mastersword64](https://github.com/mastersword64) | [GTA6-FM](https://github.com/mastersword64/GTA6-FM): the original PS5 mod this is built on |
| [letilav0](https://github.com/letilav0) | [VISE](https://github.com/letilav0/VISE): the script extender and SDK the mod runs on |
| [kunaiss](https://github.com/kunaiss) | GTA6 Custom Radio: the PC/VISE port |
| [gcardoso93](https://github.com/gcardoso93) | Song title and artist on the radio wheel, the fix for a crash after loading a save, and YouTube songs that aren't downloaded yet playing again (HTTP 403), with a faster start and scrubbing |
| [Switchbladd](https://github.com/Switchbladd) | **Settings:** The native Custom Radio Settings menu, control remapping, custom station logos and the settings guide.<br>**Controls and HUD:** Direct PlayStation support, skipping and seeking on the radio wheel and speakers, the controls legend, updated Now Playing panel and progress bar, HUD positioning, button icons and Cyrillic fonts.<br>**Music library:** Managing local files and YouTube links in-game, adding music or removing the current song during playback, Radio Clock, remembering the selected playlist and preserving queue order.<br>**Audio:** Routing music (including Spotify) through the game, world radios and speakers (`world_genre`), WMA support, the `music_boost` limiter, the volume curve, saved volume levels and fixes for the Spotify mixer and web player.<br>**Compatibility:** VISE 0.4.0 and 0.5.0 support, optional VISE updates in the installer, upgrade safeguards and automated compatibility tests. |
| [JaredWogan](https://github.com/JaredWogan) | In-game audio on runners that decode sound on their own threads, such as vodka |
| [Mbappinho](https://github.com/Mbappinho) | The fix for a crash when a media player hands back an empty session |
