#include "settings.h"
#include "src/Content/profiles.h"
#include "renderer_default.h"
#include "Game/heap_report.h"
#include "Game/party_mode.h"
#include "Hooks/frame_pacing.h"
#include "Lights/hotspot_plan.h"
#include "Render/renderer_mode.h"
#include <rex/logging.h>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <string_view>

using rex::cvar::Lifecycle;

// a heap size up to what a heap can be (heap_report.h's kMaxHeapSize): more
// fails at boot
static bool ValidHeapSize(std::string_view v) {
    double d;
    return rex::cvar::ParseDouble(v, d) && d >= 0 && d <= band3::heap_report::kMaxHeapSize;
}

// Band3/Game

REXCVAR_DEFINE_BOOL(fast_start, false, "Band3/Game",
    "Skip the splash screens once the game has finished loading")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(lang, "", "Band3/Game",
    "Set the game's language: eng, esl (Spanish), fre, ita or deu. Leave empty for the default")
    .allowed({"", "eng", "esl", "fre", "ita", "deu"})
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(disable_metamusic, false, "Band3/Game",
    "Turn off the background menu music")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(forced_venue, "false", "Band3/Game",
    "Play every song in one venue, from the next venue load. false = the game picks. Takes a "
    "venue (arena_04), a class (arena, big_club, small_club, festival, video), visualizer (a "
    "video venue showing the music visualizer), an imported group (theater, rb1, rb2: Rock Band "
    "1 and 2 venues in the game folder), none for a black background, or a comma separated list "
    "to pick from at random");

REXCVAR_DEFINE_STRING(venue_era, "mixed", "Band3/Game",
    "Choose which game's venues to use when the game picks a club or arena, once Rock Band 1 or "
    "2 venues are imported into the game folder: mixed (a game at random, then one of its venues "
    "of that kind), rb3, rb2 or rb1. A game with no venue of that kind is skipped, and theaters "
    "stand in for big clubs. Not available online, where other players may not have them. "
    "Applies from the next venue the game picks");

REXCVAR_DEFINE_STRING(intro_movie, "game", "Band3/Videos",
    "Choose the intro movie at startup: game (Rock Band 3 Deluxe's, or Rock Band 3's without "
    "Deluxe), rb3 (Rock Band 3's, with Deluxe), rb2 or rb1 (Rock Band 2 or 1's, from "
    "videos/rb2/rb2_cinematic.bik or videos/rb1/rb_cinematic.bik in the game folder), random "
    "(any of those available) or none (with Deluxe). Replaces Deluxe's own intro setting, which "
    "is hidden from its menu");

REXCVAR_DEFINE_STRING(ingame_sounds, "rb3", "Band3/Audio",
    "Choose the sounds during songs (misses, failing out, being saved, overdrive, the count-in "
    "clicks): rb3 (Rock Band 3's) or classic (Rock Band 1 and 2's, from "
    "sfx/classic/gen/ingame_bank.milo_xbox in the game folder, with Rock Band 3's for any they "
    "didn't have). Applies the next time the game loads its sounds");

REXCVAR_DEFINE_BOOL(overdrive_audio, true, "Band3/Audio",
    "Make a player's part a little louder in overdrive, with some reverb (drums, keys, pro guitar "
    "and vocals; the game has its own for guitar), and the crowd louder. A part without audio of "
    "its own in the song only raises the crowd");

REXCVAR_DEFINE_STRING(credits_movie, "game", "Band3/Videos",
    "Choose the end credits movie: game (Rock Band 3's), rb2 or rb1 (Rock Band 2 or 1's, from "
    "videos/rb2/rb2_endcredits.bik or videos/rb1/rb_endcredits.bik in the game folder) or random "
    "(any of those available)");

REXCVAR_DEFINE_BOOL(music_videos, true, "Band3/Videos",
    "Play a song's music video in the video venues, instead of their background clips, when "
    "music_videos_folder has one: <shortname>.mp4 (or .mkv, .mov, .webm...), and optionally "
    "<shortname>.ini with Clone Hero's video_start_time. Set forced_venue to video to always use "
    "a video venue. Applies from the next song");

REXCVAR_DEFINE_INT32(music_video_venue_chance, 100, "Band3/Videos",
    "Set how often a song with a music video plays in a video venue, in percent: 0 (never), 25, "
    "50, 75 or 100 (always). A forced venue and the black background modifier override this. "
    "Applies from the next venue the game picks")
    .range(0, 100);

REXCVAR_DEFINE_BOOL(music_video_hide_band, true, "Band3/Videos",
    "Hide the band while a song's music video plays, so only the video shows behind the "
    "highways. The venue's lights and Stage Kits still work");

REXCVAR_DEFINE_BOOL(music_video_song_marks, true, "Band3/Videos",
    "Show a video icon in the Music Library's song list beside each song with a music video, "
    "while music_videos is on. Videos added while the game runs are marked within a few seconds");

REXCVAR_DEFINE_BOOL(music_video_as_is, true, "Band3/Videos",
    "Show music videos without the video venue's colour filter, film grain, glow and trails");

REXCVAR_DEFINE_BOOL(music_video_full_rate, true, "Band3/Videos",
    "Draw the venue every frame while a music video plays (or at the slowest rate of 60 or more "
    "the video's divides, above 60 Hz), so 24, 25, 30, 50 and 60 fps videos play evenly. Takes "
    "about twice the venue's drawing. Turn off to use the venue's rate (24 or 30 fps), which "
    "holds some frames longer and skips others. Visualizers run at 60 fps with this on");

REXCVAR_DEFINE_BOOL(music_video_auto_sync, true, "Band3/Videos",
    "Line up each music video with its song by sound when the song is picked, and save a clear "
    "match as video_start_time in the video's .ini. If the song's audio file can't be read, the "
    "match is made from what plays, about 45 s in. An .ini that already sets one is left alone");

REXCVAR_DEFINE_STRING(music_videos_folder, "videos", "Band3/Videos",
    "Set the folder to look for music videos in (empty: videos). A relative folder is relative "
    "to band3_config.ini's folder (or band3's own folder if there is no ini)");

REXCVAR_DEFINE_STRING(music_video_ytdlp_path, "", "Band3/Videos",
    "Set the yt-dlp program file (yt-dlp.exe) used to find and download music videos. Leave "
    "empty to look on PATH. Not included with band3: get it from github.com/yt-dlp/yt-dlp");

REXCVAR_DEFINE_STRING(music_video_ytdlp_args, "", "Band3/Videos",
    "Add yt-dlp options for finding and downloading music videos, as typed on its command line, "
    "e.g. --cookies-from-browser firefox for videos YouTube asks you to sign in for");

REXCVAR_DEFINE_INT32(music_video_max_height, 1080, "Band3/Videos",
    "Set the tallest music video to download, in lines: 480, 720, 1080, 1440 or 2160. Taller "
    "ones take more space and are harder to play")
    .range(144, 4320);

REXCVAR_DEFINE_BOOL(music_video_prefer_60fps, true, "Band3/Videos",
    "Download 60 fps versions of music videos that have one, instead of 30 fps. Turn on "
    "music_video_full_rate to see every frame");

REXCVAR_DEFINE_BOOL(music_video_auto_accept, true, "Band3/Videos",
    "Download a music video without asking when it's a clear match: its title, channel and "
    "length look right and its sound matches the song's. When this is off, choose from every "
    "song's results on the Music Videos screen");

REXCVAR_DEFINE_BOOL(music_video_keep_audio, false, "Band3/Videos",
    "Keep a downloaded music video's sound (in the videos folder's .sync folder), so it can be "
    "synced again. Otherwise it's deleted once the video is synced. It's never played in the game");

REXCVAR_DEFINE_STRING(music_video_fit, "fit", "Band3/Videos",
    "Choose how to fit a music video that isn't the shape of the screen: fit (all of it, with "
    "black bars), fill (the whole screen, with its edges cut off) or stretch");

REXCVAR_DEFINE_BOOL(visualizers, false, "Band3/Videos",
    "Show a music visualizer in a video venue, instead of its background clips, for songs whose "
    "music video isn't showing. It's drawn from the song's beats, sections and instruments, its "
    "album art's colours and the venue's lights. Applies from the next venue the game picks");

REXCVAR_DEFINE_INT32(visualizer_venue_chance, 100, "Band3/Videos",
    "Set how often a song plays in a visualizer venue while visualizers is on, in percent: 0 "
    "(never), 25, 50, 75 or 100 (always). A song that's showing its music video keeps it. A "
    "forced venue and the black background modifier override this. Set forced_venue to "
    "visualizer for every song. Applies from the next venue the game picks")
    .range(0, 100);

REXCVAR_DEFINE_STRING(visualizer_style, "auto", "Band3/Videos",
    "Choose the visualizer's look: auto (picked for each song from its genre, to suit the band "
    "being shown or not), album_art, band (a light for each instrument where its player stands), "
    "warp, lyrics, led_wall, spectrum or milkdrop (MilkDrop presets from "
    "visualizer_presets_folder, played by projectM). A song's own style overrides this: press "
    "the visualizer style key during it, or set visualizer in its .ini in the videos folder")
    .allowed({"auto", "album_art", "band", "warp", "lyrics", "led_wall", "spectrum", "milkdrop"});

REXCVAR_DEFINE_STRING(visualizer_presets_folder, "milkdrop", "Band3/Videos",
    "Set the folder with MilkDrop presets (.milk files, subfolders too) for the milkdrop "
    "visualizer (empty: milkdrop). A pack's textures folder can go in it. A relative folder is "
    "relative to band3_config.ini's folder (or band3's own folder if there is no ini). Needs "
    "projectM, which is included on Windows and Linux");

REXCVAR_DEFINE_BOOL(visualizer_hide_band, false, "Band3/Videos",
    "Hide the band while a visualizer shows, so only the visualizer shows behind the highways");

REXCVAR_DEFINE_STRING(visualizer_intensity, "normal", "Band3/Videos",
    "Set how much a visualizer moves and how bright it gets: calm, normal or wild")
    .allowed({"calm", "normal", "wild"});

REXCVAR_DEFINE_BOOL(visualizer_no_flashing, false, "Band3/Videos",
    "Limit a visualizer to three brightness rises a second, and keep the venue's strobe off it");

REXCVAR_DEFINE_STRING(username, "", "Band3/Advanced/Retired",
    "Retired: name profiles in Settings > Game > Profile instead. On the command line (the test "
    "harness's --username), sets player 1's name for that session. In band3.toml, only names the "
    "first profile when profiles are first created");

REXCVAR_DEFINE_BOOL(steam_deck_defaults, true, "Band3/Game",
    "Start fullscreen and letterboxed on a Steam Deck, at 60 Hz with vsync on and the FPS "
    "counter off, unless band3.toml or the command line sets those")
    .lifecycle(Lifecycle::kRequiresRestart);

// read by src/gpu_clock_watch.cpp
REXCVAR_DEFINE_INT32(gpu_clock, 0, "Band3/Game",
    "Hold the GPU at this clock in MHz on SteamOS while the game runs. Overrides the Quick "
    "Access menu's Manual GPU Clock, and restores it when band3 closes or this is set to 0. A "
    "banner appears if the clock can't be set. A Steam Deck's GPU goes from 200 to 1600. Higher "
    "uses more battery and runs hotter. 0 = leave it to SteamOS")
    .range(0, 3000);

REXCVAR_DEFINE_BOOL(autosave, true, "Band3/Game",
    "Save profiles after songs and setlist edits. When this is off, save from the options menu, "
    "e.g. to test with autoplay without changing your profile");

REXCVAR_DEFINE_BOOL(score_history, true, "Band3/Game",
    "Keep every finished song's results (score, stars, notes hit, streak, overdrive) in "
    "score_history.jsonl in the user data folder, for the web page's History tab and its played "
    "and stars filters. Autoplay songs aren't kept");

REXCVAR_DEFINE_BOOL(skip_profile_prompt, true, "Band3/Game",
    "Let players join as guests when every profile is already signed in. Turn off to choose No "
    "Profile, Choose Profile or Swap to User each time, as on a console");

REXCVAR_DEFINE_BOOL(duplicate_parts, true, "Band3/Game",
    "Let more than one player pick the same part, such as two guitarists or two drummers, in "
    "Quickplay songs and setlists, with any instrument in any player slot. Not available in "
    "online games, battles, career, tour or training. Online joins are turned away while a part "
    "is shared");

REXCVAR_DEFINE_BOOL(head_to_head, true, "Band3/Game",
    "Add Rock Band 1's Head to Head to Play Now: two players on one part play Score Duel or Tug "
    "of War against each other. Not available online");

REXCVAR_DEFINE_BOOL(open_and_tap_notes, false, "Band3/Game",
    "Play the open notes and tap notes that Clone Hero, YARG and Guitar Hero charts add to PART "
    "GUITAR and PART BASS (experimental). Strum with no frets held for an open note, or let go "
    "of every fret for an open HOPO. Fret a tap without strumming, whether or not the note "
    "before was hit. A chart needs [ENHANCED_OPENS] with notes 95, 83 and 71 (expert, hard, "
    "medium), Phase Shift's open and tap sysex events, or note 104 for taps. Other songs play as "
    "usual. Not available online. Applies to songs loaded afterwards");

REXCVAR_DEFINE_DOUBLE(song_speed, 1.0, "Band3/Game",
    "Play songs faster or slower: 1.5 is half again as fast, 0.75 three quarters. A speed other "
    "than 1 set by practice mode or Rock Band 3 Deluxe's song speed is kept. Applies from the "
    "next song")
    .range(0.1, 10.0);

REXCVAR_DEFINE_DOUBLE(track_speed, 1.0, "Band3/Game",
    "Scroll the note highway faster or slower: 2 is twice as fast, with the notes twice as far "
    "apart. Applies from the next song")
    .range(0.1, 10.0);

REXCVAR_DEFINE_BOOL(casual_timing, false, "Band3/Game",
    "Keep the timing windows from shrinking below casual_timing_window on fast runs of notes. "
    "Songs played with this on don't save a score. Not available online");

REXCVAR_DEFINE_INT32(casual_timing_window, 150, "Band3/Game",
    "Set the smallest a note's timing window gets with casual_timing on, each side, in ms. A "
    "window is never wider than the track's own (100 ms, 125 on Pro Guitar), so at 150 windows "
    "never shrink, as in Guitar Hero: Van Halen. 0 is the game's own timing")
    .range(0, 150);

REXCVAR_DEFINE_BOOL(unlock_clothing, false, "Band3/Game",
    "Unlock every piece of clothing, tattoo and face paint for your characters, and the "
    "video venues, without earning them (RB3Enhanced's UnlockClothing)");

REXCVAR_DEFINE_BOOL(gold_on_all_difficulties, false, "Band3/Game",
    "Earn gold stars on every difficulty, not only expert (RB3Enhanced's "
    "AllowGoldOnAllDifficulties). Applies from the next song");

REXCVAR_DEFINE_BOOL(game_origin_icons, true, "Band3/Game",
    "Show an icon in the song list for the game or pack each song came from "
    "(RB3Enhanced's GameOriginIcons). Needs Rock Band 3 Deluxe's icons and a song list "
    "with a game_origin_icon slot. Applies the next time the song list opens");

REXCVAR_DEFINE_STRING(content_folders, "songs", "Band3/Game",
    "Set the folders with DLC and custom songs to play without installing them, separated by "
    "'|'. Subfolders count too. A relative folder is relative to band3_config.ini's folder (or "
    "band3's own folder if there is no ini)")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(show_launcher, true, "Band3/Game",
    "Show the launcher before the game starts. When this is off, hold Shift while band3 starts, "
    "or start it with --launcher, to open the launcher")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(launcher_style, "rb3", "Band3/Game",
    "Choose how the launcher and the in-game settings look: rb3 (Rock Band 3's own textures) or "
    "simple (solid colour boxes on a plain background, easier to read)")
    .allowed({"rb3", "simple"});

// src/Net/update_check.h
REXCVAR_DEFINE_STRING(update_check, "ask", "Band3/Game",
    "Check GitHub for a newer nightly when the launcher opens: on, off, or ask (the launcher "
    "asks once). Select Update now to download it, install it over this build and restart. "
    "Nothing is downloaded before that. Nightly builds only")
    .allowed({"ask", "on", "off"});

// Band3/Graphics

// native on Windows, emulated elsewhere: renderer_default.h says why it's
// chosen at build time. src/Render/renderer_mode.h has its rules. Not
// kRequiresRestart: emulated and both switch at once. First in Band3/Graphics,
// whose cvars F4 lists in the order they're defined: its description says
// which of the groups apply.
REXCVAR_DEFINE_STRING(renderer, band3::settings::kDefaultRenderer, "Band3/Graphics",
    "Choose what draws the picture. native: band3's own renderer, with no emulated Xbox 360 GPU "
    "(the default on Windows and the Steam Deck). emulated: the emulated GPU alone (the default "
    "elsewhere). both: the two together, for debugging. Press F8 to switch between their "
    "pictures. Changing to or from native applies at the next start. Band3/Graphics/Native "
    "applies to native and both; Band3/Graphics/Emulated and the settings under GPU apply to "
    "emulated and both")
    .allowed({"native", "emulated", "both"});

REXCVAR_DEFINE_INT32(rnd_sync, 1, "Band3/Graphics",
    "Set vertical sync: -1 = the game's own, 0 = off, 1 = on")
    .range(-1, 1)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(disable_approximate_lights, true, "Band3/Graphics",
    "Turn off approximate lighting, to work around a graphical bug in current ReXGlue");

REXCVAR_DEFINE_BOOL(disable_hair_shader, false, "Band3/Graphics",
    "Turn off the hair shader variation on materials. Applies to materials loaded afterwards");

REXCVAR_DEFINE_BOOL(compress_character_textures, false, "Band3/Graphics",
    "Compress character textures. Needs the emulated GPU (renderer emulated or both) and "
    "readback resolve, or the textures look wrong. Ignored with renderer native. Applies to "
    "characters loaded afterwards");

REXCVAR_DEFINE_INT32(background_fps, 0, "Band3/Graphics",
    "Set the venue's frame rate under even/odd rendering: 0 = the venue's own (30 in most), or a "
    "number of fps up to the refresh rate. Replaces Rock Band 3 Deluxe's Venue FPS, which is "
    "hidden from its menu and kept at 30; use 60 for the same effect")
    .range(0, 240);

// src/Hooks/frame_pacing.h says what the cap does in place of the vblank
REXCVAR_DEFINE_STRING(frame_cap, "display", "Band3/Graphics",
    "Choose what sets the game's frame rate. display (the default): the display's exact refresh "
    "rate (119.88 Hz, not 120), for fixed-refresh displays. auto: 5% less than that, or at least "
    "4 fps, for G-Sync and FreeSync displays; on a fixed-refresh display it repeats a frame now "
    "and then. A number of Hz (24 to 240), e.g. 117. off: the emulated console's vertical blank, "
    "set by vsync and video_mode_refresh_rate (60 unless set). With a cap on, vsync is off and "
    "video_mode_refresh_rate follows the cap unless set. display and auto are off when the "
    "display's rate can't be read")
    .validator([](std::string_view v) { return band3::pacing::ParseFrameCap(v).has_value(); });

REXCVAR_DEFINE_BOOL(debug_overlay, false, "Band3/Graphics",
    "Show the game's frame rate in a corner of the window. Hit timing follows this rate. Amber "
    "or red means it's below frame_cap");

// src/Launcher/ui/fps_counter.h
REXCVAR_DEFINE_STRING(fps_counter_style, "simple", "Band3/Graphics",
    "Choose what the FPS counter shows: simple (the game's frame rate) or detailed (also its "
    "frame time, its target rate, the window's rate, how long a frame waits to be shown with the "
    "native renderer, band3's CPU and memory use, and GPU load and memory: band3's on Windows, "
    "the whole GPU's on Linux)")
    .allowed({"simple", "detailed"});

REXCVAR_DEFINE_STRING(fps_counter_corner, "top_left", "Band3/Graphics",
    "Choose which corner of the window the FPS counter goes in: top_left, top_right, bottom_left "
    "or bottom_right")
    .allowed({"top_left", "top_right", "bottom_left", "bottom_right"});

// Band3/Graphics/Native: the native renderer, with renderer native or both

REXCVAR_DEFINE_INT32(native_max_height, 0, "Band3/Graphics/Native",
    "Limit how many lines the native renderer draws. A taller window has its picture scaled up "
    "to fill it, for 4K on a GPU that can't draw it at full size. 0 = the window's size")
    .range(0, 4320);

// read by src/Render/native_view.cpp (RasterOptions::upscale_width) and gpu_view.cpp's FSR passes
REXCVAR_DEFINE_BOOL(native_fsr, false, "Band3/Graphics/Native",
    "Scale up a picture capped by native_max_height with AMD FidelityFX Super Resolution 1, for "
    "sharper edges and text than a plain stretch. No effect without a cap, or when the window is "
    "no taller than it. 4:3 windows, VR and the CRT output keep their own scaling. Needs "
    "fsr_shaders.gen.h built for the GPU's API (tools/shaders/build_shaders.py fsr.hlsl). "
    "Applies from the next frame");

REXCVAR_DEFINE_INT32(native_fsr_sharpness, 90, "Band3/Graphics/Native",
    "Set how much FSR sharpens the scaled-up picture with native_fsr on, in percent. 100 is the "
    "strongest, 50 is half that and 0 a quarter. Applies from the next frame")
    .range(0, 100);

// read by src/Render/native_view.cpp, which hands it to src/Hooks/aspect.cpp
REXCVAR_DEFINE_BOOL(native_fill_window, true, "Band3/Graphics/Native",
    "Draw the game at the window's shape instead of 16:9 with black bars. A wider window (21:9) "
    "shows more to the sides and a taller one (16:10) more above and below, with the HUD and "
    "tracks in the middle 16:9. A 4:3 window (5:4 to a little over 4:3) uses crt_aspect "
    "relayout's layout. The emulated GPU's picture stays 16:9");

// read by src/Render/scene_capture.cpp (NativeAnisotropy, renderer_mode.h)
REXCVAR_DEFINE_INT32(native_anisotropic, -1, "Band3/Graphics/Native",
    "Set the native renderer's anisotropic filtering, numbered as in anisotropic_override: 0 = "
    "off, 1 = 1x, 2 = 2x, 3 = 4x, 4 = 8x, 5 = 16x. -1 (the default) follows anisotropic_override "
    "with renderer both, and otherwise keeps the game's own")
    .range(-1, 5);

REXCVAR_DEFINE_INT32(native_view_msaa, 2, "Band3/Graphics/Native",
    "Set the native renderer's samples per pixel for the HUD, the track and the menus: 1 = none, "
    "2 = the game's own, 4 = smoother. The venue isn't multisampled")
    .range(1, 4)
    .validator([](std::string_view v) { return v == "1" || v == "2" || v == "4"; });

REXCVAR_DEFINE_BOOL(native_soft_shadows, false, "Band3/Graphics/Native",
    "Keep the characters' self-shadows as soft as the game's 512x512 ones when "
    "native_view_shadow_scale is higher, with the extra detail. Needs mesh.hlsl rebuilt "
    "(tools/shaders/build_shaders.py mesh.hlsl). Applies from the next frame");

REXCVAR_DEFINE_BOOL(native_per_pixel_lighting, false, "Band3/Graphics/Native",
    "Light per pixel what the game lights per vertex, most visibly the drum kits' shells, "
    "cymbals and stands: round, smooth highlights instead of triangular ones, and glints on "
    "chrome. Venues, the crowd and the band look the same. This isn't how the original game "
    "looks. Applies from the next frame");

REXCVAR_DEFINE_BOOL(native_animated_gems, false, "Band3/Graphics/Native",
    "Fill the glass of the notes with moving plasma in each note's colour, which also lights the "
    "track around it: guitar, bass, keys and drum gems, hammer-ons, kick bars, Pro Drums "
    "cymbals, Pro Keys gems and the tails of long notes. Use the whammy bar to spread a held "
    "tail's two strands and speed them up. A tail let go early goes dim. Hits light the track "
    "too. This isn't how the original game looks. Applies from the next frame");

REXCVAR_DEFINE_BOOL(native_track_bloom, false, "Band3/Graphics/Native",
    "Let the light of notes, tails and hits glow past their edges on the highway. The game's own "
    "bloom only covers the venue. This isn't how the original game looks. Applies from the next "
    "frame");

// read by src/Render/sharp_textures.cpp
REXCVAR_DEFINE_BOOL(native_sharp_strikeline, false, "Band3/Graphics/Native",
    "Redraw the strikeline in high resolution: the buttons, which light up from inside on a hit "
    "and while a note is held, and the brackets around them. Custom strikelines stay as they are. "
    "Applies within a few seconds");

REXCVAR_DEFINE_BOOL(native_sharp_rails, false, "Band3/Graphics/Native",
    "Redraw the rails beside the track and the beat lines across it in high resolution. Custom "
    "ones stay as they are. Applies within a few seconds");

REXCVAR_DEFINE_BOOL(native_sharp_hit_effects, false, "Band3/Graphics/Native",
    "Redraw what a hit throws off in high resolution: broken glass, sparks, smoke, the ring and "
    "the note's metal caps. Custom ones stay as they are. Applies within a few seconds");

REXCVAR_DEFINE_BOOL(native_sharp_text, false, "Band3/Graphics/Native",
    "Redraw the game's main font in high resolution, for lyrics, names, scores and the song list. "
    "Custom fonts stay as they are. Applies within a few seconds");

REXCVAR_DEFINE_BOOL(native_sharp_score, false, "Band3/Graphics/Native",
    "Redraw the scoreboard, stars, multiplier and crowd meter in high resolution. Custom ones "
    "stay as they are. Applies within a few seconds");

REXCVAR_DEFINE_BOOL(native_less_banding, false, "Band3/Graphics/Native",
    "Reduce colour banding in smoke, haze, glows and dark fades: the venue is drawn at 16 bits a "
    "channel instead of 8 and the finished picture is dithered. Uses a little more graphics "
    "memory and bandwidth. The dither needs post.hlsl rebuilt (tools/shaders/build_shaders.py "
    "post.hlsl). Turning this on during a song causes a short stutter. Applies from the next "
    "frame");

// read by src/Render/sync_gpu/sync_graphics_system.cpp and src/Render/hdr_present.cpp
REXCVAR_DEFINE_BOOL(native_hdr, false, "Band3/Graphics/Native",
    "Show the game in HDR (Windows, renderer native), with stage lights, note hits and glows "
    "brighter than white. Turn on HDR for the display in Windows too (Settings > System > "
    "Display > Use HDR). SDR displays and 4:3 windows keep the SDR picture")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(native_hdr_white, 0, "Band3/Graphics/Native",
    "Set how bright white is in the menus, the HUD and the picture with native_hdr on, in nits. "
    "0 = Windows' SDR content brightness, read when the game starts or its window changes "
    "display. Applies from the next frame")
    .range(0, 1000);

REXCVAR_DEFINE_INT32(native_hdr_peak, 0, "Band3/Graphics/Native",
    "Set how bright the brightest highlights get with native_hdr on, in nits. 0 = the display's "
    "reported maximum. Applies from the next frame")
    .range(0, 10000);

REXCVAR_DEFINE_BOOL(native_flare_occlusion, false, "Band3/Graphics/Native",
    "Hide or dim lens flares behind characters and the set, as a 360 does. They follow a frame "
    "or two late. Needs native_query_sample_count -1 and the enhance shaders "
    "(tools/shaders/build_shaders.py enhance.hlsl). Applies from the next frame");

REXCVAR_DEFINE_BOOL(native_fxaa, false, "Band3/Graphics/Native",
    "Smooth the venue's and the band's edges with FXAA. The HUD, tracks and menus use "
    "native_view_msaa instead. Takes well under a millisecond of GPU time and looks a little "
    "softer. Needs the enhance shaders (tools/shaders/build_shaders.py enhance.hlsl). Applies "
    "from the next frame");

REXCVAR_DEFINE_INT32(native_supersampling, 100, "Band3/Graphics/Native",
    "Draw the picture at this many percent of its size each way (after native_max_height) and "
    "scale it down, to smooth the edges of the venue, the band, hair and the crowd. 150 takes "
    "about 2.3 times the GPU work, 200 four times. 100 = off. Applies from the next frame")
    .range(100, 200)
    .validator([](std::string_view v) { return v == "100" || v == "150" || v == "200"; });

// read by src/Render/native_view.cpp and src/Test/test_server.cpp's captures (post_model.h's
// PostOnlyFor)
REXCVAR_DEFINE_BOOL(native_post_effects, true, "Band3/Graphics/Native",
    "Show the camera's bloom, glare, depth of field and motion blur. Turn off on a slower GPU. "
    "The venue's colours, spotlight haze, soft particles and film grain stay. Applies from the "
    "next frame");

REXCVAR_DEFINE_BOOL(native_bloom, true, "Band3/Graphics/Native",
    "Show the camera's bloom (the glow around bright lights) and glare. Needs "
    "native_post_effects. Applies from the next frame");

REXCVAR_DEFINE_BOOL(native_depth_of_field, true, "Band3/Graphics/Native",
    "Blur what's out of the camera's focus. Needs native_post_effects. Applies from the next "
    "frame");

REXCVAR_DEFINE_BOOL(native_motion_blur, true, "Band3/Graphics/Native",
    "Show the camera's motion blur. Needs native_post_effects. The venues' own trails stay. "
    "Applies from the next frame");

// Band3/Graphics/CRT: the picture and sound streamed to a MiSTer running the Groovy_MiSTer
// core, for a CRT TV (src/Groovy/groovy_sender.h); native renderer only

REXCVAR_DEFINE_BOOL(crt_output, false, "Band3/Graphics/CRT",
    "Send the game's picture and sound over the network to a MiSTer running the Groovy_MiSTer "
    "core, for a CRT TV at NTSC 480i or PAL 576i (crt_video). Load the core on the MiSTer first. "
    "The window's picture doesn't change. The game runs at the CRT's field rate (59.94 or 50 a "
    "second) while this is on. Run the game's calibration again for the CRT");

REXCVAR_DEFINE_STRING(crt_mister_address, "", "Band3/Graphics/CRT",
    "Set the MiSTer's address or host name for crt_output (UDP port 32100)");

REXCVAR_DEFINE_STRING(crt_video, "ntsc", "Band3/Graphics/CRT",
    "Choose the CRT's video standard: ntsc (480i at 59.94 fields a second) or pal (576i at 50, "
    "with the game running at 50 frames a second). Uses MiSTer_GroovyRelay's modelines")
    .allowed({"ntsc", "pal"});

REXCVAR_DEFINE_STRING(crt_aspect, "relayout", "Band3/Graphics/CRT",
    "Choose how to fit the 16:9 game to a 4:3 CRT. relayout: the middle of the scene, with the "
    "tracks, HUD and menus moved in and scaled to fit. letterbox: the whole picture with bars, "
    "as a 360 on a 4:3 TV. crop: the middle 4:3. anamorphic: squeezed into 4:3, for a 16:9 CRT")
    .allowed({"relayout", "letterbox", "crop", "anamorphic"});

REXCVAR_DEFINE_STRING(crt_flicker_filter, "light", "Band3/Graphics/CRT",
    "Blend each line a little with the ones above and below it, so thin lines don't flicker on "
    "an interlaced CRT, as a 360 does: off, light or full")
    .allowed({"off", "light", "full"});

REXCVAR_DEFINE_STRING(crt_field_order, "bff", "Band3/Graphics/CRT",
    "Choose the field order: bff, or tff only if something between the MiSTer and the TV swaps "
    "the fields")
    .allowed({"bff", "tff"});

REXCVAR_DEFINE_DOUBLE(crt_h_size, 100.0, "Band3/Graphics/CRT",
    "Set the picture's width, in percent of the CRT's (80 to 100). Lower it to see edges the CRT "
    "cuts off; the border is black. Same as MiSTer_GroovyRelay's picture_h_size")
    .range(80.0, 100.0);

REXCVAR_DEFINE_DOUBLE(crt_v_size, 100.0, "Band3/Graphics/CRT",
    "Set the picture's height, in percent of the CRT's (80 to 100). Same as MiSTer_GroovyRelay's "
    "picture_v_size")
    .range(80.0, 100.0);

REXCVAR_DEFINE_INT32(crt_h_offset, 0, "Band3/Graphics/CRT",
    "Move the picture right (+) or left (-), in pixels of 720. Same as MiSTer_GroovyRelay's "
    "picture_h_offset")
    .range(-72, 72);

REXCVAR_DEFINE_INT32(crt_v_offset, 0, "Band3/Graphics/CRT",
    "Move the picture down (+) or up (-), in lines of a field. Same as MiSTer_GroovyRelay's "
    "picture_v_offset")
    .range(-28, 28);

REXCVAR_DEFINE_INT32(crt_safe_area, 90, "Band3/Graphics/CRT",
    "Set how much of the picture the tracks and HUD can use with crt_aspect relayout, in percent "
    "each way, so the CRT's edges don't cut them off")
    .range(80, 100);

REXCVAR_DEFINE_BOOL(crt_audio, true, "Band3/Graphics/CRT",
    "Send the game's sound to the MiSTer too, in stereo. The PC's sound still plays; mute it "
    "(audio_mute) to hear only the MiSTer");

REXCVAR_DEFINE_BOOL(crt_lz4, true, "Band3/Graphics/CRT",
    "Compress each field (LZ4), for a third or less of the network traffic. Uncompressed is 518 "
    "KB a field, 31 MB/s");

REXCVAR_DEFINE_BOOL(crt_pattern, false, "Band3/Graphics/CRT",
    "Show MiSTer_GroovyRelay's calibration pattern on the CRT instead of the game (a grid, the "
    "95 and 90 percent safe areas and a circle), to set the picture's size and position");

REXCVAR_DEFINE_DOUBLE(crt_frame_lead_ms, 4.0, "Band3/Graphics/CRT",
    "Set how long before each field is sent the game's frame should be ready, in ms. Lower is "
    "less delay. Raise it if the CRT repeats frames")
    .range(1.0, 12.0);

// Band3/Graphics/Emulated: the emulated GPU, with renderer emulated or both. The emulated GPU's
// own settings (vsync, resolution_scale, ...) are the plugin's, in its categories.

// read by src/Render/gpu_skip.cpp, by name
REXCVAR_DEFINE_STRING(emulated_gpu_while_native, "skip_draws", "Band3/Graphics/Emulated",
    "Choose what the emulated GPU still does while the native picture shows, with renderer both. "
    "skip_draws: skip draws nobody sees, but keep what's drawn once (outfits), so the emulated "
    "picture is right when you press F8. full: draw everything. swap_only: also skip clears, "
    "resolves, the flares' occlusion tests and what's drawn once. That's for testing: the "
    "emulated picture may then show black outfits and portraits until they're drawn again")
    .allowed({"full", "skip_draws", "swap_only"});

// Band3/Audio

REXCVAR_DEFINE_INT32(game_volume, 125, "Band3/Audio",
    "Set the game's volume, in percent. 100 is Rock Band 3's own level, which is quieter than "
    "most other apps. Loud peaks are rounded off above that instead of clipping. Also applies to "
    "usb_mic_monitor. Home Assistant's Volume is applied on top")
    .range(0, 200);

// Ambient mode (src/Ambient/ambient.h)
REXCVAR_DEFINE_INT32(ambient_idle_minutes, 3, "Band3/Audio",
    "Play random songs without their vocals, with a screensaver, after this many minutes in the "
    "menus with nobody doing anything. Any button, key or the mouse ends it. 0 = only when the "
    "party queue's host page starts it")
    .range(0, 120);

REXCVAR_DEFINE_INT32(ambient_volume, 70, "Band3/Audio",
    "Set how loud ambient mode's songs are, in percent of the volume songs play at")
    .range(0, 100);

REXCVAR_DEFINE_BOOL(usb_mics, true, "Band3/Audio",
    "Sing through microphones on this PC, as Xbox 360 USB microphones")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(usb_mic_devices, "", "Band3/Audio",
    "Set the microphones to sing through: their names or parts of them, comma separated, one per "
    "mic slot (up to 3). Leave empty for the system's default recording device")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(usb_mic_monitor, false, "Band3/Audio",
    "Play the microphones to the speakers in about 30 ms instead of 80, with the game's mic EQ, "
    "compressor and volume. The game still adds its reverb and overdrive echo, but not its "
    "gentle pitch correction (Solo vocals)");

// Band3/Controllers

REXCVAR_DEFINE_INT32(controller_type, 7, "Band3/Controllers",
    "Choose what gamepads and the keyboard play as: -1 = the game's own choice, 1 = vocals, 7 = "
    "guitar, 8 = drums. Instruments that report their own type (Xbox 360 instruments with "
    "input_backend = xinput, the virtual instrument) keep it")
    .range(-1, 255)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(guitar_type, "auto", "Band3/Controllers",
    "Choose how guitars are treated: auto (as each one reports itself), rock_band (with a pickup "
    "switch for the overdrive effect) or guitar_hero (with no effect switch). On rock_band, "
    "tilting a Guitar Hero guitar face up changes the effect. auto can't tell on Linux or for "
    "guitars that aren't Xbox 360 ones; use guitar_hero for a Guitar Hero guitar there")
    .allowed({"auto", "rock_band", "guitar_hero"})
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(hid_instruments, true, "Band3/Controllers",
    "Use PS3, Wii, PS4 and PS5 Rock Band guitars and drum kits (and the MIDI Pro Adapter in drum "
    "mode) and PS3 and PC Guitar Hero guitars through their USB dongles, and on Windows Xbox One "
    "ones through GameInput 3")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(menu_shortcut, true, "Band3/Controllers",
    "Press both sticks and hold for a second to open the pause menu. Add the left bumper to open the "
    "Instrument Lab");

REXCVAR_DEFINE_BOOL(mouse_menus, true, "Band3/Controllers",
    "Use the mouse in the game's menus: point at a button or a list's row to highlight it, "
    "left click to select (A), right click to go back (B), and use the wheel to move up and down. "
    "Off during songs, where A and B are frets");

REXCVAR_DEFINE_BOOL(keyboard_search, true, "Band3/Controllers",
    "Type in the song list to search it, as with RB3Enhanced on the Xbox 360. Needs a Rock Band "
    "3 Deluxe with keyboard search. While searching, use the arrows, Enter and Backspace to "
    "edit; keys that type don't press controller buttons. Off during songs");

REXCVAR_DEFINE_STRING(hidden_characters, "", "Band3/Game",
    "Hide these characters from the game's lists and random picks, and replace them in slots "
    "saved with one. Takes their names, separated by ';'. Set on the Characters screen in "
    "Settings > Game. The game's own 19 can't be hidden");

REXCVAR_DEFINE_STRING(favorite_characters, "", "Band3/Game",
    "List these characters under Favorites at the top of the overshell's character list, as well "
    "as in their own section. Takes their names, separated by ';'. Set on the Characters screen "
    "in Settings > Game (press X on a character). Hidden characters stay hidden");

REXCVAR_DEFINE_BOOL(party_mode, false, "Band3/Game",
    "Hide the menu items in party_hidden_items, so guests with instruments can't open them (by "
    "default Career, Training, Play a Show, the Music Store, Options, Quit and PC Menu). While "
    "PC Menu is hidden, the controller shortcut for the pause menu is off too; press Escape to "
    "open it. Main menu buttons change at once, the Start menu's the next time it opens");

REXCVAR_DEFINE_STRING(party_hidden_items, band3::party::kDefaultList, "Band3/Game",
    "Choose the menu items party_mode hides, separated by ';': career, training, play_a_show, "
    "music_store, options, quit, head_to_head, pc_menu, power_off, quit_song, restart_song, "
    "deluxe_settings. Set on the Party mode items screen in Settings > Game. Items the game "
    "doesn't have (Play a Show without Rock Band 3 Deluxe) are ignored");

// Opt-in players (src/Hooks/opt_in.h)
REXCVAR_DEFINE_BOOL(opt_in_players, false, "Band3/Game",
    "Have players opt in to each Quickplay song instead of dropping out. Press any button while "
    "parts are being chosen to play the song. Anyone who doesn't sits it out, and the song starts "
    "without them. With All Instruments Mode on, sing or tap the microphone to have vocals. Press "
    "Start to join during a song, which doesn't pause it");

REXCVAR_DEFINE_INT32(opt_in_seconds, 10, "Band3/Game",
    "Set how long opt_in_players waits for others once someone has opted in, in seconds")
    .range(3, 60);

REXCVAR_DEFINE_INT32(opt_in_mic_level, -35, "Band3/Game",
    "Set how loud singing must be to opt in to vocals with opt_in_players, in dBFS. Raise it if "
    "music in the room opts in by itself. A tap must be 20 dB louder")
    .range(-60, -20);

REXCVAR_DEFINE_STRING(left_out_controllers, "", "Band3/Controllers",
    "Leave these controllers out of the band, as if they weren't connected, so the others take "
    "the players. Takes name|guid, separated by ';'. Set by pressing X in Test Controllers. Use "
    "it for a Steam Deck's own controls while it's docked");

REXCVAR_DEFINE_BOOL(leave_out_deck_controls, true, "Band3/Controllers",
    "Leave a Steam Deck's own controls out of the band while another controller is connected, so "
    "a docked Deck doesn't take a player");

REXCVAR_DEFINE_BOOL(steam_input_direct, true, "Band3/Controllers",
    "Read controllers directly on Linux when Steam Input provides virtual pads, and leave out "
    "the pads that copy them, so each keeps its own type and name. Pads that copy nothing, such "
    "as the Deck's own controls, still work")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(xbox360_wireless_adapter, true, "Band3/Controllers",
    "Read Xbox 360 wireless adapters directly on Linux, so guitars play as guitars and drum kits "
    "as drums. The system's driver reads them all as gamepads; it gets the adapter back when "
    "band3 closes")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(joypad_lag, "", "Band3/Controllers",
    "Set the extra lag the game allows per controller type, as type=ms, comma separated (e.g. "
    "5=20,8=30). type=ms/video/audio also sets the calibration tests' lag; a blank part keeps "
    "the game's. Overrides any set by a script. Replaces Rock Band 3 Deluxe's Controller Input "
    "Offsets, which are hidden from its menu (the saved ones were copied here the first time). "
    "Find each player's type on the Instrument Lab's Lag tab")
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Controllers/MIDI drums

REXCVAR_DEFINE_BOOL(midi_drums, false, "Band3/Controllers/MIDI drums",
    "Play a MIDI drum kit as a Rock Band pro drum kit, without a MIDI Pro Adapter")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(midi_drums_device, "", "Band3/Controllers/MIDI drums",
    "Set the MIDI input port, or part of its name. Leave empty for the first one no other MIDI "
    "instrument is using")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(midi_drums_notes, "", "Band3/Controllers/MIDI drums",
    "Choose which pad a note plays, as note=Part, comma separated (e.g. 44=Kick,40=Snare), in "
    "RPCS3's format. Parts: Kick, HihatPedal, Snare, SnareRim, HiTom, LowTom, FloorTom, Hihat, "
    "Ride, Crash, None")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(midi_drums_pulse_ms, 30, "Band3/Controllers/MIDI drums",
    "Set how long each hit is held, in milliseconds. Keep it longer than a game frame. Two "
    "cymbals hit together play this far apart")
    .range(20, 100)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(midi_drums_min_velocity, 10, "Band3/Controllers/MIDI drums",
    "Ignore hits quieter than this (1-127)")
    .range(1, 127)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(midi_drums_combos, true, "Band3/Controllers/MIDI drums",
    "Use the kit in menus: press the hi-hat pedal three times, then hit the snare for Start, hit "
    "the rim for Select, or press the kick to hold it (for RB3's song category menu)")
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Controllers/MIDI keyboard

REXCVAR_DEFINE_BOOL(midi_keys, false, "Band3/Controllers/MIDI keyboard",
    "Play a MIDI keyboard as a Rock Band keytar, for Keys and Pro Keys")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(midi_keys_device, "", "Band3/Controllers/MIDI keyboard",
    "Set the MIDI input port, or part of its name. Leave empty for the first one no other MIDI "
    "instrument is using")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(midi_keys_base_note, 48, "Band3/Controllers/MIDI keyboard",
    "Set the MIDI note of the keytar's lowest C: 48 (C3) on most 25-key keyboards. The 25 keys "
    "from there up play the keytar's")
    .range(0, 103);

// Band3/Controllers/MIDI guitar (experimental)

REXCVAR_DEFINE_BOOL(midi_guitar, false, "Band3/Controllers/MIDI guitar",
    "Play a guitar with a hexaphonic MIDI pickup (Fishman TriplePlay, Roland GK) as a Pro Guitar "
    "(experimental, untested with a real guitar). Set the pickup to send each string on its own "
    "channel")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(midi_guitar_device, "", "Band3/Controllers/MIDI guitar",
    "Set the MIDI input port, or part of its name. Leave empty for the first one no other MIDI "
    "instrument is using")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(midi_guitar_channels, "6 5 4 3 2 1", "Band3/Controllers/MIDI guitar",
    "Set each string's MIDI channel, low E first, 1-16, or - for none. Most pickups send string "
    "1 (high E) on channel 1. For a 4-string bass: 4 3 2 1 - -");

REXCVAR_DEFINE_STRING(midi_guitar_tuning, "E2 A2 D3 G3 B3 E4", "Band3/Controllers/MIDI guitar",
    "Set each string's open note, low E first, as names (E2, F#3, Bb1) or MIDI note numbers. "
    "Drop D: D2 A2 D3 G3 B3 E4. Bass: E1 A1 D2 G2 C3 F3");

REXCVAR_DEFINE_INT32(midi_guitar_overdrive_cc, 64, "Band3/Controllers/MIDI guitar",
    "Set the MIDI controller number that deploys overdrive in a song. 64 is a sustain pedal")
    .range(0, 119);

REXCVAR_DEFINE_STRING(midi_guitar_overdrive_device, "", "Band3/Controllers/MIDI guitar",
    "Set a second MIDI input port for the overdrive pedal if the pickup has no pedal input, such "
    "as a MIDI foot controller or a keyboard's sustain jack. Leave empty to use the guitar's port")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(midi_guitar_invert_pedal, false, "Band3/Controllers/MIDI guitar",
    "Swap pressed and released, for a footswitch that works backwards");

// Band3/Online

REXCVAR_DEFINE_BOOL(gocentral, false, "Band3/Online",
    "Connect to a GoCentral server, a fan-run stand-in for Rock Central, for leaderboards, "
    "battles and setlist sharing. Needs gocentral_address and a name on player 1's profile. That "
    "name is your account there, with no password, so pick one nobody else uses")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(gocentral_address, "rockband.idiosynchronic.com", "Band3/Online",
    "Set the GoCentral server to connect to: rockband.idiosynchronic.com, unless you run one")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(gocentral_song_names, true, "Band3/Online",
    "Send the title and artist of each song you upload a score for, so the GoCentral server's "
    "status page can name DLC and custom songs. They go to the band3-rooms server at "
    "gocentral_address, if there is one. Nothing else is sent")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(liveless, false, "Band3/Online",
    "Play online with other band3 and RB3Enhanced players without Xbox Live (RB3Enhanced's "
    "Liveless). Search for an online game to join liveless_connect's")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(liveless_connect, "127.0.0.1", "Band3/Online",
    "Set the address of the game to join when searching online, with :port if it isn't 9103. Use "
    "127.0.0.1 to host")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(liveless_external_ip, "", "Band3/Online",
    "Set the address players use to reach this PC: your public IP for players over the internet. "
    "Leave empty for this PC's address on the local network")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(liveless_port, 9103, "Band3/Online",
    "Set the UDP port for online play. Players joining you need it open. RB3Enhanced's is 9103. "
    "Use another (such as 9203) for a second band3 on this PC to join the first")
    .range(1024, 65000)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(liveless_port_mapping, true, "Band3/Online",
    "Ask the router to open liveless_port to this PC (PCP, NAT-PMP or UPnP) while the game is "
    "online, so players over the internet can reach you. The port closes when the game leaves "
    "online or band3 closes. At startup, only the router's public address is requested")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(liveless_rooms, false, "Band3/Online",
    "Join friends with a room code (1-8 letters and digits) through a Liveless Rooms server "
    "(RB3Enhanced's), instead of typing an address. Needs liveless")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(liveless_rooms_server, "rockband.idiosynchronic.com", "Band3/Online",
    "Set the Liveless Rooms server's host name (host[:port], port 19532 by default), exactly as "
    "the server is configured: rockband.idiosynchronic.com, unless you run one. Players joining "
    "each other need the same one. Logging in registers your username there")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(lan_play_announce, true, "Band3/Online",
    "Show this game to band3 players on the same network, with player 1's name, and let them "
    "join without a code while it's online with room in its band. Only sent from a private "
    "address (10.x, 172.16-31.x, 192.168.x, 100.64-127.x). Needs liveless")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(lan_guest_audio, false, "Band3/Online",
    "Play the song's audio on this PC after joining a game from the LAN list, instead of "
    "listening to the host's speakers. Needs liveless")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(events_enabled, false, "Band3/Online",
    "Send RB3Enhanced-compatible events over UDP: Stage Kit lighting, song, band, venue and "
    "screen info, and RB3 Deluxe's rb3e_send_event_string data. They're also sent while a "
    "wireless Stage Kit is found (pico_discovery), because the kits need them");

REXCVAR_DEFINE_STRING(events_target, "255.255.255.255", "Band3/Online",
    "Set where to send events. 255.255.255.255 broadcasts to the local network. If receivers see "
    "nothing, use your subnet's broadcast address or one device's IP")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(events_port, 21070, "Band3/Online",
    "Set the UDP port to send events to")
    .range(1, 65535)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(discord_enabled, false, "Band3/Online",
    "Show the current song as Discord Rich Presence. Needs the Discord desktop app")
    .lifecycle(Lifecycle::kRequiresRestart);

// off until a join between two real Discord accounts has been seen to work
// (docs/online.md, Ask to Join)
REXCVAR_DEFINE_BOOL(discord_join, false, "Band3/Online",
    "Let Discord friends ask to join your game from your Discord profile, and join theirs. "
    "Answer each request in band3. Needs discord_enabled, liveless, a public address and a "
    "reachable UDP liveless_port. The friend needs band3 running")
    .lifecycle(Lifecycle::kRequiresRestart);

// scrobbling (src/Net/scrobble.h)
REXCVAR_DEFINE_BOOL(lastfm_enabled, false, "Band3/Online",
    "Scrobble the songs you play to Last.fm. Sign in from the settings (Last.fm account), or "
    "allow it in the browser page that opens at the next start")
    .lifecycle(Lifecycle::kRequiresRestart);

// set by signing in, so changed in game too: the scrobbler takes a new one at
// once (scrobble::SetLastfmSession)
REXCVAR_DEFINE_STRING(lastfm_session, "", "Band3/Online",
    "Store the Last.fm session from signing in. Clear it to sign out. Never written to the log");

REXCVAR_DEFINE_STRING(lastfm_user, "", "Band3/Online",
    "Store the Last.fm user name to show in the settings. Set with lastfm_session");

REXCVAR_DEFINE_STRING(lastfm_api_key, "", "Band3/Advanced/Scrobbling",
    "Use your own Last.fm API key (last.fm/api/account/create) instead of the built-in one. "
    "Needs lastfm_api_secret too. Sign in again after changing it")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(lastfm_api_secret, "", "Band3/Advanced/Scrobbling",
    "Set lastfm_api_key's shared secret. Never written to the log")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(listenbrainz_enabled, false, "Band3/Online",
    "Submit the songs you play to ListenBrainz, with the user token from "
    "listenbrainz.org/settings")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(listenbrainz_token, "", "Band3/Online",
    "Set your ListenBrainz user token (listenbrainz.org/settings). Never written to the log")
    .lifecycle(Lifecycle::kRequiresRestart);

// Discord song requests (src/Net/song_requests.h): pairing sets the server,
// token and bot ID and saves them itself, so they change in game too
REXCVAR_DEFINE_BOOL(requests_enabled, true, "Band3/Online",
    "Find Discord song request bots (band3-bot) on the local network, and download the songs "
    "people ask the paired one for. Pair a bot in Settings > Online to start");

REXCVAR_DEFINE_STRING(requests_server, "", "Band3/Online",
    "Set the song request bot's address (http://host:port) if pairing can't find it on the "
    "network. Pairing fills this in");

REXCVAR_DEFINE_STRING(requests_token, "", "Band3/Online",
    "Store the paired song request bot's token. Set by pairing. Never shown or written to the log");

REXCVAR_DEFINE_STRING(requests_bot_id, "", "Band3/Online",
    "Store the paired song request bot's ID. Set by pairing");

REXCVAR_DEFINE_STRING(requests_game_id, "", "Band3/Online",
    "Store this game's ID for song request bots. Generated once");

REXCVAR_DEFINE_BOOL(requests_share_library, true, "Band3/Online",
    "Send the paired song request bot your song list and album art, for its browse page and its "
    "requests");

REXCVAR_DEFINE_BOOL(http_enabled, false, "Band3/Online",
    "Serve RB3Enhanced's web page and API to this PC and the local network, to browse the song "
    "library from a phone and select songs in the Music Library")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(http_port, 21070, "Band3/Online",
    "Set the web server's TCP port (RB3Enhanced's is 21070)")
    .range(1, 65535)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(http_address, "0.0.0.0", "Band3/Online",
    "Set the address the web server listens on: 0.0.0.0 for the local network, 127.0.0.1 for "
    "this PC only")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(http_allow_cors, false, "Band3/Online",
    "Let web pages from other sites use the web server's API (Access-Control-Allow-Origin)");

REXCVAR_DEFINE_BOOL(http_allow_scripts, false, "Band3/Online",
    "Let the web server's /execute run DTA scripts sent to it. Anyone on the local network "
    "could then run any script in the game");

REXCVAR_DEFINE_BOOL(http_rhythmverse, true, "Band3/Online",
    "Search RhythmVerse (rhythmverse.co) for custom songs from the web page, and download those "
    "on RhythmVerse, MediaFire, Google Drive, Dropbox or dingorb into a rhythmverse folder in "
    "the first of content_folders. You can play them without a restart. Checks for newer "
    "versions of them at startup");

REXCVAR_DEFINE_BOOL(http_qr_code, true, "Band3/Online",
    "Show a QR code for the web page, and its address, at the top of the Music Library. Scan it "
    "to open the page on a phone");

// The party queue (src/Party/party.h), served by the web server
REXCVAR_DEFINE_BOOL(party_queue, false, "Band3/Online",
    "Run a party's songs from phones. Guests ask for songs and sign up for instruments on the "
    "web page, taking turns. The host runs the queue and the game at /host, and can keep the "
    "instruments out of the menus. Needs http_enabled");

REXCVAR_DEFINE_STRING(party_host_pin, "", "Band3/Online",
    "Set the PIN for the party queue's host page. Leave empty to generate one the first time "
    "party_queue is on. Changing it signs every host out");

// Home Assistant (src/Net/home_assistant.h): a host or a webhook URL turns it on
REXCVAR_DEFINE_STRING(ha_mqtt_host, "", "Band3/Online",
    "Set Home Assistant's MQTT broker (host name or address), to send it the song, score, screen "
    "and more as Home Assistant entities. Leave empty to turn MQTT off")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(ha_mqtt_port, 1883, "Band3/Online",
    "Set the TCP port of Home Assistant's MQTT broker. The usual one is 1883")
    .range(1, 65535)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(ha_mqtt_username, "", "Band3/Online",
    "Set the user name for the MQTT broker. Leave empty to connect without one")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(ha_mqtt_password, "", "Band3/Online",
    "Set the password for the MQTT broker. Only sent with a user name. Never written to the log")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(ha_discovery_prefix, "homeassistant", "Band3/Online",
    "Set Home Assistant's MQTT discovery prefix. The usual one is homeassistant")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(ha_stagekit, false, "Band3/Online",
    "Send Home Assistant the Stage Kit's lights, strobe and fog too. They change many times a "
    "second, so leave them out of Home Assistant's recorder")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(ha_commands, true, "Band3/Online",
    "Control the game from Home Assistant over MQTT: pause and resume the song, pick a song in "
    "the Music Library, force the venue for this session, and set or mute the volume")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(ha_commands_quit, false, "Band3/Online",
    "Add a Quit band3 button in Home Assistant, which closes the game even in the middle of a "
    "song. Needs ha_commands")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(ha_webhook_url, "", "Band3/Online",
    "Set a Home Assistant webhook URL to call when a song starts, ends or changes, in the RB3E "
    "Dashboard's format, so its rb3e_lighting automation works unchanged. Leave empty to turn it "
    "off")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(rb3e_mode, true, "Band3/Online",
    "Report RB3Enhanced as running to the game's scripts (RB3E and RB3E_HAS_VERSION are "
    "defined), so Rock Band 3 Deluxe turns on its RB3E features: its version line, party mode, "
    "song lookups, and clearing the song cache and restarting after an update")
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Lights

REXCVAR_DEFINE_BOOL(stagekit_usb, true, "Band3/Lights",
    "Light the Stage Kits plugged into this PC along with the game: Santroller Stage Kits (in "
    "HID mode) and Xbox 360 Stage Kits (XInput, each using one of Windows' four XInput slots). "
    "They don't take a player's place");

REXCVAR_DEFINE_BOOL(black_background_lights, false, "Band3/Lights",
    "Keep the Stage Kits lit with RB3Enhanced's Black Background modifier, by playing in a video "
    "venue drawn black with the band hidden. The venue still loads and draws, at a venue's usual "
    "cost");

REXCVAR_DEFINE_BOOL(pico_discovery, true, "Band3/Lights",
    "Find the RB3E Dashboard's wireless Stage Kits (Pico W) on the network, to light them along "
    "with the game and test them in Settings > Lights. Turn off while the RB3E Dashboard is "
    "running, because a Pico only answers the last program that found it. Not used under the "
    "test harness");

REXCVAR_DEFINE_BOOL(wifi_hotspot, false, "Band3/Lights",
    "Start a Wi-Fi network while band3 runs, so wireless Stage Kits (Pico W) and phones can join "
    "where there's no other Wi-Fi. The Music Library's QR code shows its name and password. On a "
    "Steam Deck running Linux, it uses NetworkManager (nmcli) on 2.4 GHz, and the Deck leaves "
    "its current network until you quit band3 or turn this off. Without dnsmasq, which SteamOS "
    "doesn't have, devices pick their own link-local addresses (169.254.x.x) and the QR code "
    "doesn't show how to join. On Windows, it uses Wi-Fi Direct, which needs a Wi-Fi card that "
    "can cast to a wireless display but no internet connection. Windows picks the band and the "
    "addresses (192.168.137.x), and the PC stays on its own network if the card allows. Not "
    "available through Proton or under the test harness");

REXCVAR_DEFINE_STRING(wifi_hotspot_name, "band3", "Band3/Lights",
    "Set the hotspot's network name (SSID): 1 to 32 bytes")
    .validator([](std::string_view v) { return band3::lights::hotspot::ValidName(v); });

REXCVAR_DEFINE_STRING(wifi_hotspot_password, "", "Band3/Lights",
    "Set the hotspot's WPA2 password: 8 to 63 letters, digits and symbols. Needed to start the "
    "hotspot. Shown on screen with the Music Library's QR code while the hotspot is on")
    .validator([](std::string_view v) {
        return v.empty() || band3::lights::hotspot::ValidPassword(v);
    });

// Band3/Advanced: the Settings screen's Advanced category, by subcategory

// Band3/Advanced/Memory

REXCVAR_DEFINE_INT32(main_heap_size, 0, "Band3/Advanced/Memory",
    "Set the main heap size in bytes. 0 = 134000000, the largest allowed (mem.dta's is "
    "105000000, or 119000000 with Rock Band 3 Deluxe)")
    .range(0, band3::heap_report::kMaxHeapSize)
    .validator(ValidHeapSize)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(char_heap_size, 0, "Band3/Advanced/Memory",
    "Set the character heap size in bytes. 0 = mem.dta's 32000000. The largest allowed is "
    "134000000")
    .range(0, band3::heap_report::kMaxHeapSize)
    .validator(ValidHeapSize)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(max_song_count, 32000, "Band3/Advanced/Memory",
    "Set the most songs to load, DLC and custom songs included (Rock Band 3's is 3000, Rock Band "
    "3 Deluxe's 8000, and 32000 Deluxe's on a PS3 with more memory)")
    .range(3000, 32000)
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Advanced/Scrobbling: where scrobbles go, for a test server

REXCVAR_DEFINE_STRING(lastfm_api_url, "https://ws.audioscrobbler.com/2.0/",
    "Band3/Advanced/Scrobbling",
    "Set Last.fm's API address, for scrobbling (lastfm_enabled)")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(listenbrainz_api_url, "https://api.listenbrainz.org",
    "Band3/Advanced/Scrobbling",
    "Set ListenBrainz's API address, for scrobbling (listenbrainz_enabled)")
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Advanced/Game code

REXCVAR_DEFINE_BOOL(native_math, true, "Band3/Advanced/Game code",
    "Use native C++ replacements for the game's math functions (sin, cos, pow, "
    "vector/matrix ops)");

REXCVAR_DEFINE_BOOL(native_camera_shake, true, "Band3/Advanced/Game code",
    "Use the replacement camera shake, which looks the same at any frame rate")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(console_hair_physics, true, "Band3/Advanced/Game code",
    "Run the characters' hair and cloth physics (hair, beards, coats, skirts, chains, wings) at "
    "the console's 30 steps a second at any frame rate, and draw the pose between steps so it "
    "moves smoothly. Also times the characters' look-at and head filters as on a console. Turn "
    "off to step the hair every time the game polls the venue: at 120 or 240 fps, hair then "
    "drags and swings about twice as far as on a console");

REXCVAR_DEFINE_BOOL(vr_show_all, false, "Band3/Advanced/Game code",
    "Draw the whole world in every camera shot for VR (experimental), including what each shot "
    "hides and what lies outside the game's camera")
    .debug_only();

REXCVAR_DEFINE_BOOL(audio_xapo_nonblocking, true, "Band3/Advanced/Game code",
    "Answer the game's checks of whether each sound effect is still playing with the audio "
    "thread's newest result, instead of waiting for its next pass (up to about 10 ms, more than "
    "a frame at 120 Hz). Turn off to wait, as on a console");

REXCVAR_DEFINE_BOOL(audio_idle_bypass, true, "Band3/Advanced/Game code",
    "Skip the game's audio effects while they only process silence: the microphones' pitch "
    "correction, EQ, compressor and echo while no microphone is connected, and the reverb and "
    "other effects while nothing reaches them. Each is skipped after its output stays below -144 "
    "dB for 5 seconds (about 20 for the microphones' compressor), and runs again on the next "
    "sound. Nothing is skipped while a microphone is connected. Saves about 1.5-1.8 ms of the "
    "audio thread's CPU a frame in a song on a Ryzen 6850U laptop. Turn off to run every effect "
    "all the time, as on a console");

REXCVAR_DEFINE_BOOL(native_vorbis, true, "Band3/Advanced/Game code",
    "Run the inverse MDCT and the codebook decoding of the game's Vorbis decoder as native code, "
    "which is over half the decoding. The output is identical. Saves about 0.6 ms of the decode "
    "thread's CPU a frame in a song (of 1.3) on a Ryzen 6850U laptop. Turn off to use the game's "
    "own code");

REXCVAR_DEFINE_BOOL(fast_heap_search, true, "Band3/Advanced/Game code",
    "Find room for the game's memory allocations faster on Linux, by skipping each allocated "
    "region whole instead of one page at a time. Allocations go in the same place either way. "
    "Saves bursts that took about 40 ms of the game thread in 28 s of a song on a Steam Deck");

REXCVAR_DEFINE_BOOL(fast_heap_search_check, false, "Band3/Advanced/Game code",
    "Check fast_heap_search on Linux: use the SDK's own search for each allocation, and log any "
    "place fast_heap_search wouldn't have picked (there should be none)");

REXCVAR_DEFINE_BOOL(preload_song_start_resources, true, "Band3/Advanced/Game code",
    "Keep ui/resource/fonts/instruments_icons_rings.milo loaded for the whole session, instead "
    "of reading it again as each song starts, which can make that frame late. Uses one small "
    "font's memory");

REXCVAR_DEFINE_BOOL(music_read_ahead, true, "Band3/Advanced/Game code",
    "Read a playing song's audio from the drive a few seconds before the game does. The game reads "
    "it on the thread that makes its frames, so a slow or sleeping drive makes a frame late. Turn "
    "off to leave all the reading to the game");

REXCVAR_DEFINE_BOOL(fix_array_leak, true, "Band3/Advanced/Game code",
    "Free the copy the game's script command {array X} makes once nothing uses it. The game "
    "never frees them, and Rock Band 3 Deluxe makes about 220 KB of them a song, which over a "
    "few hours splits up memory until a venue can't load. Turn off to keep every copy, as on a "
    "console");

REXCVAR_DEFINE_BOOL(fix_ifdef_leak, true, "Band3/Advanced/Game code",
    "Free what a data file holds in a false #ifdef or #ifndef branch when the game skips it. The "
    "game never frees it, which costs Rock Band 3 Deluxe about 7 KB of the small-object pool a "
    "song. Turn off to keep it, as on a console");

REXCVAR_DEFINE_BOOL(fix_gold_star_leak, true, "Band3/Advanced/Game code",
    "Make Rock Band 3 Deluxe's gold star flash once for the track panel instead of again every "
    "song. Deluxe never frees the old ones, which take about 10 blocks of the main heap a song. "
    "Turn off to make them every song, as on a console");

REXCVAR_DEFINE_BOOL(native_vorbis_check, false, "Band3/Advanced/Game code",
    "Check native_vorbis: run both versions of the inverse MDCT and codebook decoding on all "
    "song audio, play the game's, and log every 5 seconds how many samples and values differ and "
    "by how much (there should be none). Uses more CPU than either version");

// Band3/Advanced/Graphics

REXCVAR_DEFINE_BOOL(fullbright, false, "Band3/Advanced/Graphics",
    "Light most things at full brightness, by taking the environ off materials. Applies to "
    "materials loaded afterwards");

REXCVAR_DEFINE_BOOL(fix_unbaked_ao, true, "Band3/Advanced/Graphics",
    "Light meshes that ask for ambient occlusion but have none baked as bare surfaces. Otherwise "
    "parts of many custom characters made with glTFMilo go black when the light shines from one "
    "side. Turn off to light them as on a console. Applies to meshes loaded afterwards");

REXCVAR_DEFINE_BOOL(disable_even_odd_rendering, false, "Band3/Advanced/Graphics",
    "Process every render command each frame instead of alternating even and odd frames");

REXCVAR_DEFINE_BOOL(force_self_shadow, false, "Band3/Advanced/Graphics",
    "Draw the band's self-shadows in every camera shot, including the ones that turn them off. "
    "Characters far from the camera (unless force_band_detail is on) and the crowd still have "
    "none. Some shots may show shadow artifacts the game avoided. Applies from the next shot");

REXCVAR_DEFINE_BOOL(force_hair_physics, false, "Band3/Advanced/Graphics",
    "Run the band's hair and cloth physics in every camera shot, including the far ones that "
    "hold them still. Those shots also draw each band member at the detail their size on screen "
    "needs, instead of a lower one. Applies from the next shot");

REXCVAR_DEFINE_BOOL(force_band_detail, false, "Band3/Advanced/Graphics",
    "Draw the band at full detail at any distance, instead of with simpler meshes. Far members "
    "also get their self-shadows (in every shot with force_self_shadow) and moving hair. Applies "
    "at once, or from the next shot in shots that ask for lower detail");

REXCVAR_DEFINE_BOOL(force_crowd_detail, false, "Band3/Advanced/Graphics",
    "Draw the flat crowd from the sharpest picture of each crowd member, 256x512, in every "
    "venue. Some venues use 128x256 or 64x128. Applies at once");

REXCVAR_DEFINE_BOOL(force_reflection_detail, false, "Band3/Advanced/Graphics",
    "Draw characters in reflections (shiny floors) at full detail whenever the characters are at "
    "full detail themselves. With force_band_detail, that's always for the band. Applies at once");

REXCVAR_DEFINE_BOOL(force_3d_crowd, false, "Band3/Advanced/Graphics",
    "Draw the whole crowd as 3D characters in every shot (experimental), instead of a few with "
    "the rest as flat cards. Needs a much faster CPU and GPU, and up close 3D members can look "
    "worse than the cards. Applies from the next shot");

// Band3/Advanced/Native renderer

REXCVAR_DEFINE_STRING(native_view_backend, "gpu", "Band3/Advanced/Native renderer",
    "Choose what draws the native renderer's picture and the native view (F9, experimental): "
    "gpu, or cpu for the reference rasterizer. Uses the CPU if the GPU can't start")
    .allowed({"cpu", "gpu"});

REXCVAR_DEFINE_BOOL(native_present_zero_copy, true, "Band3/Advanced/Native renderer",
    "Show the native renderer's frames directly from the GPU (Direct3D 12, when it shares the "
    "game's device). Turn off to read each frame back and upload it, as on other platforms, for "
    "comparison");

REXCVAR_DEFINE_BOOL(native_present_pacing, true, "Band3/Advanced/Native renderer",
    "Show each native renderer frame a steady delay after the game presents it, about as long as "
    "the slowest recent frame took, so quick frames don't bunch up. Turn off to show each one as "
    "soon as it's drawn. Only used while the game runs under 1.5 times the display's refresh "
    "rate, frame_cap isn't auto, and native_phase_lock isn't steering the cap on a display of "
    "100 Hz or more");

REXCVAR_DEFINE_BOOL(native_present_trace, false, "Band3/Advanced/Native renderer",
    "Log when each native renderer frame is presented, taken, submitted, finished and published, "
    "its record and GPU wait times, and each paint with the frame it shows, to find why a frame "
    "was repeated or skipped. Kept in memory until the test harness's present_stats reads it (a "
    "reset drops it). About 120 lines a second");

REXCVAR_DEFINE_BOOL(native_phase_lock, true, "Band3/Advanced/Native renderer",
    "Time the frame cap so each native renderer frame reaches the window a set time "
    "(native_phase_lock_slack) before the paint that shows it, so slightly slow frames aren't "
    "shown late. Needs a cap at the display's rate (display, or a matching number)");

REXCVAR_DEFINE_INT32(native_phase_lock_slack, 0, "Band3/Advanced/Native renderer",
    "Set how long before its paint the median frame should reach the window with "
    "native_phase_lock, in percent of a refresh (10 to 90). Lower is less lag, until slightly "
    "slow frames miss their paint. 0 (the default) uses 65 on displays of 100 Hz or more and 50 "
    "below that")
    .range(0, 90);

REXCVAR_DEFINE_BOOL(native_present_request_paint, true, "Band3/Advanced/Native renderer",
    "Ask the window to paint each time the native renderer has a new frame, with renderer "
    "native. Turn off to let the window paint only when something else asks, for comparison");

REXCVAR_DEFINE_BOOL(native_present_pipeline, false, "Band3/Advanced/Native renderer",
    "Record the next frame while the GPU draws the one before, on the zero-copy path, for higher "
    "frame rates. Leave this off: it hangs AMD GPUs and steadily uses more video memory (about "
    "10 MB a second at 120 Hz)");

REXCVAR_DEFINE_BOOL(native_upload_pipeline, true, "Band3/Advanced/Native renderer",
    "Record the next frame while the GPU draws and reads back the one before, on the upload path "
    "(Vulkan, where the window can't sample the native renderer's frames directly). Turn off to "
    "wait for each frame and its read-back");

REXCVAR_DEFINE_BOOL(native_world_ahead, false, "Band3/Advanced/Native renderer",
    "Draw each world frame's venue on the GPU right after that frame, with even/odd rendering "
    "(experimental), so the post frame after it has less to do. This cuts latency on slower "
    "GPUs, but can skip more frames on fast ones, so it's measured every few seconds and only "
    "used while it skips fewer. On uses it on any GPU. Off leaves it to native_world_ahead_auto. "
    "The GPU work isn't waited for, which once hung AMD GPUs in another setup (not seen with "
    "this one). Not used with native_present_pipeline, or on Linux with native_upload_pipeline "
    "(on by default)");

REXCVAR_DEFINE_BOOL(native_world_ahead_auto, true, "Band3/Advanced/Native renderer",
    "Use native_world_ahead on integrated GPUs and the Steam Deck, where it cuts latency and "
    "repeated frames. Turn off to use it only when native_world_ahead is on. Not used on Linux "
    "with native_upload_pipeline (on by default). Check the log for which applied, with the "
    "GPU's name");

// read by src/Render/query_answers.cpp and the sync-only GPU
REXCVAR_DEFINE_INT32(native_query_sample_count, -1, "Band3/Advanced/Native renderer",
    "Set how many pixels the occlusion queries (the lens flares' visibility tests) report as "
    "drawn. -1 (the default): the pixels each test covers on screen, as on a 360 with nothing in "
    "front, so flares draw at full strength. 0 or more: that number with renderer native, and "
    "query_occlusion_fake_sample_count with the emulated GPU (1000, which leaves a large flare "
    "at a few percent of its strength)")
    .range(-1, 1000000);

REXCVAR_DEFINE_BOOL(native_query_log, false, "Band3/Advanced/Native renderer",
    "Log the results of the occlusion queries (the lens flares' visibility tests): the first 50 "
    "reads, then up to one a second. With renderer native, also log the counts from the first 20 "
    "query packets. Turn off and on again to log as many more");

REXCVAR_DEFINE_INT32(native_sync_short_wait_us, 0, "Band3/Advanced/Native renderer",
    "Set how long the GPU's command processor sleeps between polls of a short wait (interval "
    "under 0x100) with renderer native, in microseconds. 0 yields and polls again at once, as "
    "the emulated GPU does")
    .range(0, 16000);

REXCVAR_DEFINE_BOOL(native_vblank_free_running, false, "Band3/Advanced/Native renderer",
    "Raise the vertical blank every millisecond with renderer native, whatever the frame cap. "
    "With frame_cap off and rnd_sync 0, the game then runs uncapped, for measuring. Otherwise it "
    "runs at the game's refresh rate, unless the frame cap paces the game");

REXCVAR_DEFINE_INT32(native_slow_frame_ms, 12, "Band3/Advanced/Native renderer",
    "Log each native renderer frame that takes longer than this many milliseconds to draw, GPU "
    "wait included, with what kind of frame it was, where the time went and what it had to send "
    "or make. A few a second at most. 0 = off")
    .range(0, 10000);

REXCVAR_DEFINE_BOOL(native_gpu_timestamps, false, "Band3/Advanced/Native renderer",
    "Time each part of the native renderer's frames on the GPU (the world, its texture passes, "
    "post-processing, the overlay...), for the slow-frame log and the test harness. Direct3D 12 "
    "and Vulkan only. Adds 0.1 to 0.2 ms to each frame, so leave this off unless you're measuring");

REXCVAR_DEFINE_BOOL(native_gpu_draw_profile, false, "Band3/Advanced/Native renderer",
    "Time each world draw on the GPU too, with native_gpu_timestamps, and log the slowest meshes "
    "and materials every 10 seconds. Costs GPU time of its own, so leave this off unless you're "
    "profiling");

REXCVAR_DEFINE_BOOL(native_bc_textures, true, "Band3/Advanced/Native renderer",
    "Keep the game's compressed textures (DXT1, DXT3, DXT5, DXN) compressed on the GPU, as BC1, "
    "BC2, BC3 and BC5, where it supports them. Loads faster and uses a quarter to an eighth of "
    "the video memory. Colours may differ by a step or two of rounding. Turn off to decode them "
    "to RGBA, for comparison. Applies to textures loaded afterwards");

REXCVAR_DEFINE_BOOL(native_r8_textures, true, "Band3/Advanced/Native renderer",
    "Keep the game's one-channel textures (its movies' planes) at one byte a texel on the GPU "
    "instead of four, where it supports R8. The picture is the same. Turn off to send them as "
    "RGBA, for comparison. Applies to textures loaded afterwards");

REXCVAR_DEFINE_BOOL(native_keep_carried_passes, true, "Band3/Advanced/Native renderer",
    "Keep textures the game drew in an earlier frame (the characters' outfits, skin and hair) "
    "instead of drawing them again every frame. The picture is the same. Saves about 4 ms of GPU "
    "time a frame at 1080p on a Steam Deck. Turn off to draw them every frame, for comparison");

REXCVAR_DEFINE_BOOL(native_keep_repeated_passes, true, "Band3/Advanced/Native renderer",
    "Keep a texture the game draws the same way again (the crowd's pictures, the faces) instead "
    "of redrawing it, in repeated frames and VR's second eye. The picture is the same. Turn off "
    "to draw it every time, for comparison");

REXCVAR_DEFINE_INT32(native_deferred_decode_threads, 2, "Band3/Advanced/Native renderer",
    "Set how many threads help decode new textures and meshes when a song starts or the camera "
    "cuts (over 4 MB of them), so the picture holds for less time. They sleep otherwise. 0 "
    "decodes on the renderer's own thread")
    .range(0, 3);

REXCVAR_DEFINE_BOOL(native_view_inline_mips, true, "Band3/Advanced/Native renderer",
    "Make the mips of textures the game draws into (the crowd's, several times a frame) in the "
    "native renderer's own command buffers, which halves the command buffers a frame. The result "
    "is the same. Direct3D 12 only. Turn off to use SDL's, for comparison");

REXCVAR_DEFINE_BOOL(native_view_premake_targets, true, "Band3/Advanced/Native renderer",
    "Make the textures the game draws into (outfits, faces, the crowd) between frames as they "
    "load, instead of in the frame that first draws them, which could take 25 ms longer at a "
    "song's first camera cut. The picture is the same. Turn off for comparison");

REXCVAR_DEFINE_BOOL(native_view_premake_arrays, true, "Band3/Advanced/Native renderer",
    "Make texture arrays between frames as the game loads the textures, instead of in the frame "
    "that first draws them, which could take 12 ms longer at the start of a song. The picture is "
    "the same. Turn off for comparison");

REXCVAR_DEFINE_INT32(native_view_submit_points, 1, "Band3/Advanced/Native renderer",
    "Choose when the native renderer hands parts of a frame to the GPU: 0 = after each texture "
    "pass with mips (the crowd's, in a song), 1 = also once the world is recorded, so the GPU "
    "starts on it sooner. The picture is the same")
    .range(0, 1);

REXCVAR_DEFINE_BOOL(native_view_mip_submits, true, "Band3/Advanced/Native renderer",
    "Hand the GPU a frame's work after each texture pass with mips (the crowd's, in a song), so "
    "it starts sooner. Turn off to keep them in the frame's command buffer: post frames wait "
    "about 0.35 ms more, but this avoids occasional stalls in AMD's Direct3D 12 driver. Only "
    "with native_view_inline_mips. The picture is the same");

REXCVAR_DEFINE_BOOL(native_view_record_targets, false, "Band3/Advanced/Native renderer",
    "Record the passes the game draws into textures (outfits, the crowd, blurs) even while the "
    "native view (experimental) is off. Some are drawn only once, in the main menu, so turn this "
    "on at launch (--native_view_record_targets=true). Costs a little game-thread time while "
    "characters load");

REXCVAR_DEFINE_BOOL(native_view_normal_maps, true, "Band3/Advanced/Native renderer",
    "Shade normal maps and detail maps in the native view (experimental) and the test harness's "
    "captures. Turn off to shade with the vertex normal, for comparison");

REXCVAR_DEFINE_BOOL(native_view_texture_filtering, true, "Band3/Advanced/Native renderer",
    "Filter textures in the native view (experimental) and the test harness's captures as the "
    "game does. Turn off to use each texture's nearest texel at full size, for comparison");

REXCVAR_DEFINE_BOOL(native_view_hardware_sampling, true, "Band3/Advanced/Native renderer",
    "Filter textures with the GPU's own samplers instead of in the shader, where they fill their "
    "texture array layer, for much less GPU time. Rounding may differ slightly. Textures the "
    "samplers can't do still use the shader. Turn off to filter everything in the shader");

REXCVAR_DEFINE_BOOL(native_view_wide_layers, true, "Band3/Advanced/Native renderer",
    "Keep wide textures (a menu's 512x64 panel) in texture array layers of their own shape, so "
    "the GPU's samplers can filter them. Needs native_view_hardware_sampling. Saves 2.3 ms of "
    "GPU time a song select frame at 1080p on a Steam Deck, for about 20 MB more texture memory")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(native_view_shader_variants, true, "Band3/Advanced/Native renderer",
    "Draw common venue materials with smaller versions of the mesh shader, for less GPU time. "
    "The picture is the same. Turn off to use the one full shader for everything");

REXCVAR_DEFINE_BOOL(native_view_instancing, true, "Band3/Advanced/Native renderer",
    "Draw runs of the same mesh (the crowd's cards) as one instanced draw, for much less CPU "
    "time. The picture is the same. Turn off to draw each by itself, for comparison");

REXCVAR_DEFINE_BOOL(native_view_hoist_passes, true, "Band3/Advanced/Native renderer",
    "Draw the pictures the game draws into one texture repeatedly (the crowd's) into a layer "
    "each, before the world, for less CPU time. The picture is the same. Turn off to draw them "
    "where the game does, for comparison");

REXCVAR_DEFINE_BOOL(vr, false, "Band3/Advanced/Native renderer",
    "Show the game in a VR headset through OpenXR (Windows, experimental): the venue in 3D from "
    "where you stand (vr_viewpoint), and the track, the HUD and the menus in front of you "
    "(vr_hud). Needs the native renderer and an OpenXR runtime such as SteamVR. Connect the "
    "headset and start the runtime before band3. The window shows the left eye")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(vr_viewpoint, "game_camera", "Band3/Advanced/Native renderer",
    "Choose where you are in the venue during songs with vr on. game_camera: at the game's "
    "camera, seeing the venue in 3D through a window (vr_window_width) that fades to black at "
    "each cut. front_row: at the barrier in front of the stage, facing the band. on_stage: among "
    "the band, facing the audience. venue: behind and above the audience. The last three stay "
    "put and draw the whole band and crowd in every shot (as vr_show_all). Menus always use the "
    "game camera's window. Applies at once")
    .allowed({"game_camera", "front_row", "on_stage", "venue"});

REXCVAR_DEFINE_STRING(vr_viewpoint_offset, "", "Band3/Advanced/Native renderer",
    "Move the front_row, on_stage or venue viewpoint, as right,ahead,up in metres and optionally "
    "a turn in degrees, counterclockwise from above, e.g. 1,-0.5,0.3,15. Leave empty for no "
    "offset. Applies at once")
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_hold_band, true, "Band3/Advanced/Native renderer",
    "Keep the band members where they are at the game's camera cuts, with vr_viewpoint "
    "front_row, on_stage or venue. They still walk and turn as they play, and are drawn slowly "
    "back if they stray more than half a metre or 60 degrees. Turn off to let them jump to each "
    "shot's marks. Applies at the next cut")
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_crowd_clear, 1.5, "Band3/Advanced/Native renderer",
    "Hide the crowd within this many metres of you across the floor, with vr_viewpoint "
    "front_row, on_stage or venue, so you don't stand inside someone's picture. 0 draws them "
    "all. Applies at once")
    .range(0.0, 20.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_eye_scale, 0.8, "Band3/Advanced/Native renderer",
    "Set each eye's resolution, times the headset's own, with vr_viewpoint front_row, on_stage "
    "or venue. 0.8 is two thirds of the pixels and a little softer. Applies at once")
    .range(0.5, 1.5);

REXCVAR_DEFINE_DOUBLE(vr_window_eye_scale, 1.0, "Band3/Advanced/Native renderer",
    "Set each eye's resolution, times the headset's own, while you see the venue through the "
    "game camera's window (vr_viewpoint game_camera, and every menu). Applies at once")
    .range(0.5, 1.5)
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_shared_eyes, true, "Band3/Advanced/Native renderer",
    "Draw what both eyes see the same (the crowd's pictures, the outfits, the shadows) once a "
    "frame, for less CPU and GPU time. The picture is the same. Turn off to draw each eye whole, "
    "for comparison. Applies at once")
    .debug_only();

REXCVAR_DEFINE_INT32(vr_impostor_frames, 2, "Band3/Advanced/Native renderer",
    "Spread redrawing the crowd's pictures over this many frames, with vr_shared_eyes and "
    "vr_viewpoint front_row, on_stage or venue. 1 draws every one every frame. Applies at once")
    .range(1, 4)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_window_width, 100.0, "Band3/Advanced/Native renderer",
    "Set how wide the game camera's window looks in VR, in degrees across from where you were at "
    "the last recenter. Its height follows at 16:9. Every shot fills it, so a narrow shot is "
    "magnified and its depth flattened, as with a long lens. Applies at once")
    .range(20.0, 150.0);

REXCVAR_DEFINE_DOUBLE(vr_window_max_squeeze, 2.0, "Band3/Advanced/Native renderer",
    "Limit how much the game camera's window may flatten a narrow shot's depth to fill it, "
    "during songs. A narrower shot (a close-up) fills only the middle of the window, dark around "
    "it. 0 always fills the window. Menus always fill it. Applies at once")
    .range(0.0, 20.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_window_dim, 1.0, "Band3/Advanced/Native renderer",
    "Set how dark it is around the game camera's window, from 0 (the venue shows) to 1 (black). "
    "Applies at once")
    .range(0.0, 1.0)
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_window_quads, false, "Band3/Advanced/Native renderer",
    "Draw the dark around the game camera's window and the fade at each cut as headset "
    "compositor layers over the picture, for comparison. When this is off they're drawn under "
    "the track, which can reach past the window's edge and doesn't fade at cuts. Applies at once")
    .debug_only();

REXCVAR_DEFINE_INT32(vr_cut_fade_ms, 120, "Band3/Advanced/Native renderer",
    "Set how long the headset's picture takes to fade back in from black at each camera cut, and "
    "as the window comes and goes, in milliseconds. The panel doesn't fade. 0 = no fade. Applies "
    "at once")
    .range(0, 2000)
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_hud_in_window, false, "Band3/Advanced/Native renderer",
    "Show the HUD (and the track, with vr_track_3d off) in the game camera's window during "
    "songs, as with menus, instead of on its own panel (vr_hud_below, vr_hud_width). Applies at "
    "once")
    .debug_only();

REXCVAR_DEFINE_STRING(vr_anchor, "0,-1250,520,0", "Band3/Advanced/Native renderer",
    "Set where the headset starts in the venue during songs until the band has been found, with "
    "a vr_viewpoint other than game_camera: x,y,z in inches (x right, y towards the stage, z up) "
    "and a turn in degrees, counterclockwise from above (0 faces the stage). The default is "
    "above and behind arena_04's crowd in front of the stage. Leave empty to follow the game's "
    "camera")
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_world_scale, 1.0, "Band3/Advanced/Native renderer",
    "Set how much smaller than life size the venue looks in VR. A head movement goes this many "
    "times as far in it. 1 = life size")
    .range(0.1, 100.0)
    .debug_only();

REXCVAR_DEFINE_STRING(vr_game_rate, "auto", "Band3/Advanced/Native renderer",
    "Set the rate the game runs at while the headset is in use, instead of frame_cap. auto: the "
    "headset's refresh rate, so everything moves with each refresh. A number of Hz (24 to 240). "
    "off: frame_cap's, as without VR. Applies at once")
    .validator([](std::string_view v) { return band3::pacing::ValidVrGameRate(v); })
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_gpu_queue_wait, true, "Band3/Advanced/Native renderer",
    "Hand each frame to the headset as soon as its drawing is submitted, and let the GPU wait "
    "before copying it. Turn off to have the CPU wait for the GPU first, for comparison. Applies "
    "at once")
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_fake_pose, false, "Band3/Advanced/Native renderer",
    "Turn the head slowly from side to side instead of reading the headset, to test without one "
    "(SteamVR's null driver doesn't move)")
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_hud, true, "Band3/Advanced/Native renderer",
    "Show the HUD and the menus (and the track, with vr_track_3d off) on a flat panel in front "
    "of you in VR. Turn off to see only the venue. Applies at once")
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_distance, 1.8, "Band3/Advanced/Native renderer",
    "Set how far ahead of you the panel and the game camera's window are, in metres, from where "
    "you faced at the last recenter. The window keeps vr_window_width, so it's bigger further "
    "away. Applies at once")
    .range(0.3, 20.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_below, 0.25, "Band3/Advanced/Native renderer",
    "Set how far below your eyes the panel's centre is, in metres (negative raises it), when it "
    "isn't in the game camera's window. The panel tilts back to face you. Applies at once")
    .range(-5.0, 5.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_width, 55.0, "Band3/Advanced/Native renderer",
    "Set how wide the panel looks when it isn't in the game camera's window, in degrees across. "
    "Its height follows at 16:9. Applies at once")
    .range(10.0, 160.0)
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_hud_recenter, false, "Band3/Advanced/Native renderer",
    "Move the panel back in front of where you face now. Change this either way to do it. The "
    "panel also moves when the headset recenters")
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_hud_split, true, "Band3/Advanced/Native renderer",
    "Split the HUD into pieces during songs, with vr_track_3d: the band meter beside the track's "
    "left edge, the score and stars beside its right, and the lyrics, vocals and song title "
    "above the game camera's window (vr_lyrics_*). Turn off to show the whole HUD on one panel, "
    "for comparison. Menus and the pause menu always use the whole panel. Applies at once")
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_piece_width, 55.0, "Band3/Advanced/Native renderer",
    "Set how big the HUD's pieces are with vr_hud_split, as how wide the whole picture would "
    "look, in degrees. 55 matches vr_hud_width's default. Applies at once")
    .range(10.0, 160.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_side_gap, 0.05, "Band3/Advanced/Native renderer",
    "Set the space between the track's edge and the band meter or score beside it with "
    "vr_hud_split, in metres. Applies at once")
    .range(-1.0, 2.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_hud_side_max, 40.0, "Band3/Advanced/Native renderer",
    "Set how far from straight ahead the band meter and score can go beside the outermost tracks "
    "with vr_hud_split, in degrees. Past that, with several players, they go above the middle of "
    "the tracks. Applies at once")
    .range(0.0, 90.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_lyrics_height, 0.05, "Band3/Advanced/Native renderer",
    "Set how far above the game camera's window the strip with the lyrics, vocals and song title "
    "starts with vr_hud_split, in metres (negative brings it down over the window). Applies at "
    "once")
    .range(-3.0, 3.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_lyrics_distance, 2.5, "Band3/Advanced/Native renderer",
    "Set how far ahead the strip with the lyrics, vocals and song title is with vr_hud_split and "
    "a fixed vr_viewpoint, in metres. Applies at once")
    .range(0.5, 20.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_lyrics_elevation, 20.0, "Band3/Advanced/Native renderer",
    "Set how high the strip with the lyrics, vocals and song title starts with vr_hud_split and "
    "a fixed vr_viewpoint, in degrees above your eyes. Applies at once")
    .range(-45.0, 80.0)
    .debug_only();

REXCVAR_DEFINE_BOOL(vr_track_3d, true, "Band3/Advanced/Native renderer",
    "Show the track (the highway with its gems, smashers, Overdrive meter and multiplier) as a "
    "3D object in front of you during songs, instead of flat on the HUD panel. Players' tracks "
    "stay side by side as on the screen. Applies at once")
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_track_forward, 1.2, "Band3/Advanced/Native renderer",
    "Set how far ahead of you the track's strikeline (where you hit the gems) is with "
    "vr_track_3d, in metres along the floor, from where you faced at the last recenter. Applies "
    "at once")
    .range(0.2, 10.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_track_down, 0.3, "Band3/Advanced/Native renderer",
    "Set how far below your eyes the track's strikeline is with vr_track_3d, in metres (negative "
    "raises it). 0.3 at vr_track_forward 1.2 matches the game's own angle, 14 degrees. Applies "
    "at once")
    .range(-2.0, 3.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_track_pitch, 0.0, "Band3/Advanced/Native renderer",
    "Tilt the track's far end up toward you with vr_track_3d, in degrees from level. Applies at "
    "once")
    .range(-30.0, 80.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(vr_track_scale, 30.0, "Band3/Advanced/Native renderer",
    "Set how big the track is with vr_track_3d, in game units a metre. 30 makes it 0.65 m "
    "across; lower is bigger. Applies at once")
    .range(5.0, 200.0)
    .debug_only();

REXCVAR_DEFINE_DOUBLE(native_view_render_scale, 1.0, "Band3/Advanced/Native renderer",
    "Draw the native renderer's picture at this many times the window's size (after "
    "native_max_height), scaled to fit, to measure the GPU at sizes the window can't reach. 1 = "
    "the window's size")
    .range(0.25, 4.0)
    .debug_only();

REXCVAR_DEFINE_STRING(native_view_rt_fallback, "guest", "Band3/Advanced/Native renderer",
    "Choose what the native view's capture keeps of a texture the game draws at runtime "
    "(outfits, the crowd, blurs). guest: also decode what guest memory holds, which is only "
    "right with --readback_resolve=full. none: only which texture and version it is")
    .allowed({"guest", "none"});

REXCVAR_DEFINE_BOOL(native_view_target_scale, true, "Band3/Advanced/Native renderer",
    "Scale the spotlights' haze and the soft particles' smoke with the native renderer's "
    "picture: 1.5 times the game's size at 1080p, 3 times at 4K. Turn off for the game's sizes, "
    "made for 1280x720, for comparison");

REXCVAR_DEFINE_INT32(native_view_shadow_scale, 1, "Band3/Advanced/Native renderer",
    "Multiply the size of the characters' self-shadow maps in the native renderer and the native "
    "view (experimental), for sharper shadow edges. 1 = the game's 512x512")
    .range(1, 4);

REXCVAR_DEFINE_BOOL(native_view_capture_profile, false, "Band3/Advanced/Native renderer",
    "Time each step of the native view's capture on the game's thread (geometry, textures, shade "
    "states, bones...), for the test harness's native_view stats. Adds a clock read per step");

// Band3/Advanced/Logging

REXCVAR_DEFINE_BOOL(log_shake_timing, false, "Band3/Advanced/Logging",
    "Log the game's frame time against the wall clock once a second while the camera shakes")
    .debug_only();

REXCVAR_DEFINE_BOOL(log_net_calls, false, "Band3/Advanced/Logging",
    "Log each of the game's network calls (sockets, XNet) and what it returned");

REXCVAR_DEFINE_BOOL(perf_log, false, "Band3/Advanced/Logging",
    "Write a performance log to logs/perf-<date>-<time>.csv beside the executable, a line a "
    "second: paints, repeated and skipped frames, frame times, and renderer CPU and GPU times, "
    "plus the busiest threads, CPU and GPU load, clocks, power and temperature on Linux. Seconds "
    "with a dropped frame also go to a -frames.csv beside it. Read it with "
    "tools/perf_log_summary.py. Turn off and on again to start a new log");

REXCVAR_DEFINE_INT32(game_stall_log_ms, 100, "Band3/Advanced/Logging",
    "Log each game frame that takes longer than this many milliseconds, with samples of the game "
    "thread's stack and what else was going on, up to one every two seconds. Also warns when the "
    "window goes 5 s without a paint while the game runs. 0 = off")
    .range(0, 100000);

REXCVAR_DEFINE_BOOL(dred, false, "Band3/Advanced/Logging",
    "Turn on Direct3D 12's Device Removed Extended Data at startup (Windows), so the crash trace "
    "shows which command list and op the GPU stopped at if it hangs. Costs the GPU a small write "
    "per op. Always on under the test harness (band3ctl launch)");

// Band3/Advanced/Test harness

REXCVAR_DEFINE_INT32(test_port, 0, "Band3/Advanced/Test harness",
    "Accept test harness commands on this local TCP port, for tools/band3ctl.py. Connects the "
    "virtual instrument as player 1. 0 = off")
    .range(0, 65535)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(test_random_seed, 0, "Band3/Advanced/Test harness",
    "Seed the game's random numbers with this instead of the clock, so a fresh profile gets the "
    "same band on every launch, for render checks. 0 = off")
    .range(0, 2147483647)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(test_score_history, "", "Band3/Advanced/Test harness",
    "Keep score history in this file with test_port set, autoplay runs included. A harness "
    "session never writes to score_history.jsonl. Leave empty to keep none")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(autoplay, false, "Band3/Advanced/Test harness",
    "Play every part automatically from the next song start, for repeatable profiling runs and "
    "for checking a song without playing it");

REXCVAR_DEFINE_STRING(autoplay_players, "", "Band3/Advanced/Test harness",
    "Play these players' parts automatically: band slots 1-4 as listed in the harness's state, "
    "e.g. 1,4. Leave empty for no one. Applies at once, even during a song. autoplay plays every "
    "part");

REXCVAR_DEFINE_BOOL(stagekit_fake, false, "Band3/Advanced/Test harness",
    "Add a pretend USB Stage Kit that records the commands sent to it, for the harness's lights "
    "command. Needs stagekit_usb");

REXCVAR_DEFINE_BOOL(music_video_test_pattern, false, "Band3/Advanced/Test harness",
    "Draw a test pattern in place of the video venues' movie frames (their "
    "backgrounds): a white border, a grey ramp, a moving bar and four colour quadrants");

REXCVAR_DEFINE_BOOL(midi_keys_test_device, false, "Band3/Advanced/Test harness",
    "Report a MIDI keyboard named harness, with no port open, from the first message sent with "
    "the harness's midi command. Needs test_port and midi_keys")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(midi_guitar_test_device, false, "Band3/Advanced/Test harness",
    "Report a MIDI guitar named harness, with no port open, from the first message sent with the "
    "harness's midi_guitar command. Needs test_port and midi_guitar")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(virtual_instrument, false, "Band3/Advanced/Test harness",
    "Connect a virtual Xbox 360 instrument. Press F6 to play it from the Instrument Lab");

REXCVAR_DEFINE_STRING(virtual_instrument_type, "guitar", "Band3/Advanced/Test harness",
    "Choose the virtual instrument's type: guitar, drums, keys, pro_guitar_mustang or "
    "pro_guitar_squier. Changing it unplugs the instrument for a moment")
    .allowed({"guitar", "drums", "keys", "pro_guitar_mustang", "pro_guitar_squier"});

REXCVAR_DEFINE_INT32(virtual_instrument_player, 2, "Band3/Advanced/Test harness",
    "Set the player slot for the virtual instrument, 1-4. Other controllers keep their order "
    "around it")
    .range(1, 4);

REXCVAR_DEFINE_INT32(usb_mic_test_tone, 0, "Band3/Advanced/Test harness",
    "Sing a steady tone at this pitch in Hz into the first mic slot instead of using "
    "microphones, to check that the game hears it. 0 = off")
    .range(0, 2000)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(liveless_gateway, "", "Band3/Advanced/Test harness",
    "Set where liveless_port_mapping sends PCP and NAT-PMP (host[:port], port 5351 by default) "
    "instead of the router, to test against a stand-in. Leave empty for the default gateway, or "
    "to skip PCP and NAT-PMP under the test harness")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(liveless_upnp_url, "", "Band3/Advanced/Test harness",
    "Set the UPnP router description for liveless_port_mapping (http://host:port/desc.xml) "
    "instead of searching the network, to test against a stand-in. Leave empty to skip UPnP "
    "under the test harness")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_STRING(discord_test_ipc, "", "Band3/Advanced/Test harness",
    "Connect Discord presence and joining to a stand-in Discord (tools/fake_discord.py) on this "
    "IPC name instead of the Discord app: a named pipe on Windows, a socket path elsewhere. "
    "Needs test_port. Under the test harness, leave empty to connect to no Discord at all")
    .lifecycle(Lifecycle::kRequiresRestart);

// Band3/Advanced/Startup: read once as band3 starts, then cleared by band3
// itself. kInitOnly has the settings menus show them read-only; the SDK refuses
// SetFlagByName on them only once rex::cvar::FinalizeInit has run, which
// nothing calls (rexruntime.dll, 2026-10), so band3's own clearing still works.

REXCVAR_DEFINE_BOOL(launcher, false, "Band3/Advanced/Startup",
    "Show the launcher at this start, whatever show_launcher is set to. For the command line "
    "(--launcher), e.g. in Steam's launch options, or the environment. Ignored in band3.toml and "
    "never saved")
    .lifecycle(Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(pipewire_audio, false, "Band3/Advanced/Startup",
    "Play the game's sound and record the USB mics through PipeWire on Linux (experimental), "
    "instead of through SDL, with short buffers (pipewire_audio_frames), for less mic delay with "
    "usb_mic_monitor. Uses SDL if PipeWire isn't available")
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(pipewire_audio_frames, 256, "Band3/Advanced/Startup",
    "Set the PipeWire buffer size for pipewire_audio, in frames at 48 kHz (256 is 5.3 ms). "
    "PipeWire won't go below its clock.min-quantum (256 on SteamOS)")
    .range(32, 4096)
    .lifecycle(Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(relaunch_wait_pid, 0, "Band3/Advanced/Startup",
    "Wait for this process to close before starting. Set automatically when band3 relaunches "
    "itself (rb3e_relaunch_game), then cleared")
    .lifecycle(Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(deluxe_settings_taken, false, "Band3/Advanced/Startup",
    "Record that Rock Band 3 Deluxe's own Venue FPS, FPS counter, Controller Input Offsets, "
    "intro movie and song speed settings have been carried over. Set automatically at the first "
    "start with Deluxe, when those you had changed are copied to background_fps, debug_overlay, "
    "joypad_lag and intro_movie. They aren't read again after that");

REXCVAR_DEFINE_STRING(settings_reference, "", "Band3/Advanced/Startup",
    "Write the settings reference (docs/settings-reference.md: every setting, its default, "
    "values and description, from this build) to this file and quit without starting the game. "
    "Used by tools/settings_reference.py")
    .lifecycle(Lifecycle::kInitOnly);

// Band3/Advanced/Retired

// Retired: renderer took its place. Still read, once, so an old band3.toml or
// command line keeps working (Band3App::OnPostInitLogging,
// MigrateRendererSettings below); cleared once read, so neither save writes it
// again (the launcher removes its key, F4 writes only what isn't the default).
REXCVAR_DEFINE_STRING(emulated_gpu, "", "Band3/Advanced/Retired",
    "Retired: set renderer instead. Read once at startup, then cleared: off becomes renderer "
    "native; on with renderer native becomes both; on with renderer emulated stays emulated. A "
    "renderer set on the command line, or already both, wins")
    .allowed({"", "on", "off"})
    .lifecycle(Lifecycle::kRequiresRestart);

namespace band3::settings {

namespace {

// guest threads read these while F4 can reassign the cvars' strings on the UI
// thread, so they read copies that change callbacks keep current
struct TrackedString {
    std::mutex mutex;
    std::string value;

    void Set(std::string_view v) {
        std::lock_guard<std::mutex> lock(mutex);
        value.assign(v);
    }

    std::string Get() {
        std::lock_guard<std::mutex> lock(mutex);
        return value;
    }
};

TrackedString g_forced_venue;
std::atomic<double> g_song_speed{1.0};
std::atomic<double> g_track_speed{1.0};
TrackedString g_username;
StartupSettings g_startup{};
// every setting's value as the game started (SnapshotStartupValues)
std::map<std::string, std::string, std::less<>> g_startup_values;

void Track(TrackedString& tracked, std::string_view name) {
    tracked.Set(rex::cvar::GetFlagByName(name));
    rex::cvar::RegisterChangeCallback(name, [&tracked](std::string_view, std::string_view v) {
        tracked.Set(v);
    });
}

}

void SnapshotStartupSettings() {
    g_startup = {
        .controller_type = REXCVAR_GET(controller_type),
        .guitar_type = REXCVAR_GET(guitar_type),
        .rnd_sync = REXCVAR_GET(rnd_sync),
        .disable_metamusic = REXCVAR_GET(disable_metamusic),
        .main_heap_size = REXCVAR_GET(main_heap_size),
        .char_heap_size = REXCVAR_GET(char_heap_size),
        .max_song_count = REXCVAR_GET(max_song_count),
        .events_target = REXCVAR_GET(events_target),
        .events_port = REXCVAR_GET(events_port),
        .discord_enabled = REXCVAR_GET(discord_enabled),
        .discord_join = REXCVAR_GET(discord_join),
        .lastfm_enabled = REXCVAR_GET(lastfm_enabled),
        .lastfm_session = REXCVAR_GET(lastfm_session),
        .listenbrainz_enabled = REXCVAR_GET(listenbrainz_enabled),
        .listenbrainz_token = REXCVAR_GET(listenbrainz_token),
        .lastfm_api_url = REXCVAR_GET(lastfm_api_url),
        .listenbrainz_api_url = REXCVAR_GET(listenbrainz_api_url),
        .lastfm_api_key = REXCVAR_GET(lastfm_api_key),
        .lastfm_api_secret = REXCVAR_GET(lastfm_api_secret),
        .http_enabled = REXCVAR_GET(http_enabled),
        .http_port = REXCVAR_GET(http_port),
        .http_address = REXCVAR_GET(http_address),
        .ha_mqtt_host = REXCVAR_GET(ha_mqtt_host),
        .ha_mqtt_port = REXCVAR_GET(ha_mqtt_port),
        .ha_mqtt_username = REXCVAR_GET(ha_mqtt_username),
        .ha_mqtt_password = REXCVAR_GET(ha_mqtt_password),
        .ha_discovery_prefix = REXCVAR_GET(ha_discovery_prefix),
        .ha_stagekit = REXCVAR_GET(ha_stagekit),
        .ha_commands = REXCVAR_GET(ha_commands),
        .ha_commands_quit = REXCVAR_GET(ha_commands_quit),
        .ha_webhook_url = REXCVAR_GET(ha_webhook_url),
        .rb3e_mode = REXCVAR_GET(rb3e_mode),
        .gocentral = REXCVAR_GET(gocentral),
        .gocentral_address = REXCVAR_GET(gocentral_address),
        .gocentral_song_names = REXCVAR_GET(gocentral_song_names),
        .liveless = REXCVAR_GET(liveless),
        .liveless_connect = REXCVAR_GET(liveless_connect),
        .liveless_external_ip = REXCVAR_GET(liveless_external_ip),
        .liveless_port = REXCVAR_GET(liveless_port),
        .liveless_port_mapping = REXCVAR_GET(liveless_port_mapping),
        .liveless_rooms = REXCVAR_GET(liveless_rooms),
        .liveless_rooms_server = REXCVAR_GET(liveless_rooms_server),
        .liveless_gateway = REXCVAR_GET(liveless_gateway),
        .liveless_upnp_url = REXCVAR_GET(liveless_upnp_url),
        .lan_play_announce = REXCVAR_GET(lan_play_announce),
        .lan_guest_audio = REXCVAR_GET(lan_guest_audio),
        .discord_test_ipc = REXCVAR_GET(discord_test_ipc),
        .native_camera_shake = REXCVAR_GET(native_camera_shake),
    };
}

void SnapshotStartupValues() {
    g_startup_values.clear();
    for (const rex::cvar::FlagEntry& entry : rex::cvar::GetRegistry()) {
        if (entry.type == rex::cvar::FlagType::Command || !entry.getter) continue;
        g_startup_values[entry.name] = entry.getter();
    }
}

std::optional<std::string> StartupValue(std::string_view name) {
    const auto it = g_startup_values.find(name);
    if (it == g_startup_values.end()) return std::nullopt;
    return it->second;
}

bool ReadAtStartupOnly(std::string_view name) {
    static constexpr std::string_view kNames[] = {
        // SnapshotStartupSettings' (most are kRequiresRestart too)
        "controller_type", "guitar_type", "rnd_sync", "disable_metamusic", "main_heap_size", "char_heap_size",
        "max_song_count",
        "events_target", "events_port", "discord_enabled", "discord_join", "lastfm_enabled",
        "listenbrainz_enabled", "listenbrainz_token", "lastfm_api_url", "listenbrainz_api_url",
        "lastfm_api_key", "lastfm_api_secret",
        "http_enabled", "http_port",
        "http_address", "ha_mqtt_host", "ha_mqtt_port", "ha_mqtt_username", "ha_mqtt_password",
        "ha_discovery_prefix", "ha_stagekit", "ha_commands", "ha_commands_quit", "ha_webhook_url", "rb3e_mode", "gocentral", "gocentral_address", "gocentral_song_names", "liveless",
        "liveless_connect", "liveless_external_ip", "liveless_port", "liveless_port_mapping",
        "liveless_rooms", "liveless_rooms_server", "liveless_gateway", "liveless_upnp_url",
        "lan_play_announce", "lan_guest_audio", "discord_test_ipc",
        "native_camera_shake",
        // the emulated GPU reads FXAA once, as it's set up (GraphicsSystem::SetupGuestGpu;
        // see Band3App::StartFromLauncher)
        "swap_post_effect",
        // the input system is made once (input_system.h)
        "input_backend",
        // the folders the runtime was built with (Band3App::OnFinalizePaths)
        "game_data_root", "user_data_root", "cache_root", "content_folders",
    };
    return std::ranges::find(kNames, name) != std::end(kNames);
}

namespace {

render::SettingSource SourceOf(std::string_view name) {
    switch (rex::cvar::GetFlagSource(name)) {
    case rex::cvar::Source::kDefault: return render::SettingSource::kUnset;
    case rex::cvar::Source::kEnvironment: return render::SettingSource::kEnvironment;
    case rex::cvar::Source::kCommandLine: return render::SettingSource::kCommandLine;
    // nothing but the command line, the environment and band3.toml has set
    // anything this early
    default: return render::SettingSource::kConfig;
    }
}

}

void MigrateRendererSettings() {
    using render::SettingSource;
    const render::OldSetting emulated_gpu{REXCVAR_GET(emulated_gpu), SourceOf("emulated_gpu")};
    const render::OldSetting renderer{REXCVAR_GET(renderer), SourceOf("renderer")};
    const render::RendererMigration m = render::MigrateEmulatedGpu(emulated_gpu, renderer);
    if (!m.log.empty()) REXLOG_INFO("settings: {}", m.log);
    if (m.renderer) {
        // from the command line (or the environment) it's as fixed as if
        // renderer had been set there: the launcher shows it locked and
        // doesn't save it
        const bool fixed =
            m.source == SettingSource::kCommandLine || m.source == SettingSource::kEnvironment;
        const bool ok = fixed ? rex::cvar::SetFlagFromCommandLine("renderer", *m.renderer)
                              : rex::cvar::SetFlagByName("renderer", *m.renderer);
        if (!ok) REXLOG_WARN("settings: couldn't set renderer to {}", *m.renderer);
    }
    // read once: the launcher's save then removes its key from band3.toml,
    // and F4's leaves it out (it writes only what isn't the default)
    // (a restart-only setting, which the SDK would otherwise list as waiting on
    // one, as band3's startup does for audio_maxqframes)
    if (emulated_gpu.source != SettingSource::kUnset) {
        rex::cvar::ResetToDefault("emulated_gpu");
        rex::cvar::ClearPendingRestartFlags();
    }
}

void Init() {
    Track(g_forced_venue, "forced_venue");
    g_song_speed = REXCVAR_GET(song_speed);
    g_track_speed = REXCVAR_GET(track_speed);
    rex::cvar::RegisterChangeCallback("song_speed", [](std::string_view, std::string_view) {
        g_song_speed = REXCVAR_GET(song_speed);
    });
    rex::cvar::RegisterChangeCallback("track_speed", [](std::string_view, std::string_view) {
        g_track_speed = REXCVAR_GET(track_speed);
    });
    Track(g_username, "username");
}

const StartupSettings& Startup() { return g_startup; }
std::string ForcedVenue() { return g_forced_venue.Get(); }
void SetSessionVenue(std::string_view venue) { g_forced_venue.Set(venue); }
double SongSpeed() { return g_song_speed; }
double TrackSpeed() { return g_track_speed; }
void SetSessionSongSpeed(double speed) { g_song_speed = speed; }
void SetSessionTrackSpeed(double speed) { g_track_speed = speed; }
// pad 0's profile's name as the game started (src/Content/profiles.h), or the
// setting before the profiles are open (the launcher)
std::string Username() {
    auto& profiles = band3::profiles::Live();
    return profiles.IsStarted() ? profiles.StartupName() : g_username.Get();
}

}
