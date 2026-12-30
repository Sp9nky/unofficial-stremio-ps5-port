# Unofficial Stremio PS5 Port

[![Support me on Ko-fi](https://img.shields.io/badge/Ko--fi-Support_this_project-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/sp9nky)
[![Join us on Discord](https://img.shields.io/badge/Discord-Join_us-5865F2?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/fJzFmvFqVf)

> [!IMPORTANT]
> **An error while updating?** This is known for version 1.6.1 and older ("The helper did not answer"), above
> all on firmware 14: uninstall Stremio, then [install the newest version](#install).
>
> **Coming from 0.x?** Remove it first. Since 1.0 the app is in the **Games** section of the
> home screen, no longer under Media.
>
> **No Stremio streaming server is needed.** Torrents are downloaded by the app's own torrent
> engine, and direct links (debrid services, for example) play straight from their source.

A Stremio client for jailbroken PlayStation 5 consoles, running as a native
app on the home screen: browse your catalogs and library, pick a stream, and
watch it, all with the DualSense.

> **Unofficial.** This project is not affiliated with, endorsed by or
> supported by Stremio, or by Sony Interactive Entertainment. It has no
> connection with either. "Stremio" and its logo are trademarks of their
> owner; "PlayStation", "PS5" and "DualSense" are trademarks of Sony
> Interactive Entertainment Inc. No Sony code, SDK, keys or firmware files
> are included.

## Screenshots

<table>
  <tr>
    <td width="50%"><a href="docs/screenshots/home.jpg"><img src="docs/screenshots/home.jpg" alt="The home screen"></a><br><sub><b>Home</b>: the wallpaper of the title you are on, and your rows</sub></td>
    <td width="50%"><a href="docs/screenshots/continue-watching.jpg"><img src="docs/screenshots/continue-watching.jpg" alt="Continue Watching"></a><br><sub><b>Continue Watching</b>: play now, or choose another episode or stream</sub></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/screenshots/discover.jpg"><img src="docs/screenshots/discover.jpg" alt="Discover"></a><br><sub><b>Discover</b>: browse any catalog, with a preview</sub></td>
    <td width="50%"><a href="docs/screenshots/library.jpg"><img src="docs/screenshots/library.jpg" alt="Library"></a><br><sub><b>Library</b>: everything you saved or watched</sub></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/screenshots/episodes.jpg"><img src="docs/screenshots/episodes.jpg" alt="Episodes"></a><br><sub><b>Episodes</b>: seasons, what you have watched, where you stopped</sub></td>
    <td width="50%"><a href="docs/screenshots/streams.jpg"><img src="docs/screenshots/streams.jpg" alt="Streams"></a><br><sub><b>Streams</b>: pick the add-on and the quality; the colours come from the artwork</sub></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/screenshots/player.jpg"><img src="docs/screenshots/player.jpg" alt="The player"></a><br><sub><b>Player</b>: in the title's own colours, with its logo</sub></td>
    <td width="50%"><a href="docs/screenshots/search.jpg"><img src="docs/screenshots/search.jpg" alt="Search"></a><br><sub><b>Search</b>: with the PS5's own keyboard</sub></td>
  </tr>
  <tr>
    <td width="50%"><a href="docs/screenshots/skip-intro.jpg"><img src="docs/screenshots/skip-intro.jpg" alt="Skip intro"></a><br><sub><b>Skip intro</b>: one press when an episode's intro starts</sub></td>
    <td width="50%"><a href="docs/screenshots/next-episode.jpg"><img src="docs/screenshots/next-episode.jpg" alt="Next episode"></a><br><sub><b>Next episode</b>: offered when the credits start</sub></td>
  </tr>
</table>

The titles, artwork and add-ons in these pictures are invented (made by `tools/preview`).

What's new in each version: see the [releases](https://github.com/Sp9nky/unofficial-stremio-ps5-port/releases).

## Features

- **Sign in** with your Stremio account (QR code / link code); your addons
  and library sync from your account.
- **Board, Discover, Library, Addons, Settings** pages in Stremio's colours,
  with poster art, wallpapers and smooth scrolling.
- **Search** with the PS5's on-screen keyboard; what you type shows in the search bar at once.
- **Title pages** in the colours of the artwork, with seasons and episodes, and pickers
  for the add-on and the quality (4K, 1080p, 720p, ...) of the streams.
- **Player** (FFmpeg, hardware decoding) with subtitles (from addons), audio
  track selection, seeking, and resume (Continue Watching). It takes the colours of the
  title's artwork and shows its logo.
- **Skip intro** and **next episode**: a button when the intro of an episode starts, and a card
  with the next one at the credits. The times come from the file or from
  [IntroDB](https://introdb.app); nothing is skipped by itself, and Settings turns both off.
- **HDR**: HDR10 and HLG videos go out as real HDR when the screen supports it.
- **Real-Debrid and Torbox**: Real-Debrid through your addon, Torbox connected in Settings.
- **Usenet streams** from addons that send an NZB with your provider's servers: the app gets the
  articles itself, over TLS, just ahead of what you're watching. Plain, split and uncompressed RAR releases play, also password-protected ones
  when the NZB has the password. The best ones are looked up at your provider first, and those
  that are gone leave the list.
- **Torrent statistics** (peers, speed, progress) while a torrent starts.
- **Profiles**: one Stremio account per person, chosen on a Who's watching? screen.
- **Updates inside the app**: it finds, downloads, verifies and installs new versions.
- **One native app**: no launcher, no payload sender and no server needed.

## Requirements

- A jailbroken PS5 that can run homebrew titles, with
  [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) (or another
  tool that registers app folders from `/data/homebrew/`) and fake-signed app support (e.g.
  [kstuff](https://github.com/EchoStretch/kstuff) /
  [etaHEN](https://github.com/etaHEN/etaHEN)).
- It should work on every firmware that can run homebrew titles this way. It has been tested on
  **11.60** and **13.60**; others are not confirmed.

## Install

1. Install **Stremio** from ProsperoStore, or download `PPSA77711.zip` from the
   [Releases](../../releases/latest) page (not the `.ffpfsc`: that one is for the updater of
   version 1.2 and older), extract it, and copy the `PPSA77711` folder to
   `/data/homebrew/` on the console (FTP, PS5 Upload, ...).
2. ShadowMountPlus registers it (and restores `eboot.bin`'s execute permission):
   start **Stremio** from the **Games** section of the home screen.
3. Sign in to your Stremio account on the first screen (QR code or link), or choose
   **Continue without account**. You can also sign in later in **Settings**.

Keep only one copy: delete any old `PPSA77711.ffpfsc` before copying the folder.

You can update inside the app (**Settings, Check for updates**, or the message at
start-up). To update by hand, close Stremio first, then replace the folder.

If updating shows an error (known for 1.6.1 and older, above all on firmware 14): uninstall
Stremio, delete `PPSA77711` or `PPSA77711.ffpfsc` from `/data/homebrew/`, and install the newest
version. You only have to sign in again. From 1.6.2 on, Stremio updates itself without the
helper that failed.

The app keeps its settings, artwork cache and log in its
own storage (`/download0/stremio`, 512 MB), the same place as before, so
your sign-in should carry over; if it doesn't, sign in again. **Settings, Clear cache**
deletes the saved pictures; the oldest also go by themselves.

## Controls

| Where | Button | Action |
| --- | --- | --- |
| Everywhere | ✕ / ○ | select / back (○ from any page goes to the Board) |
| | D-pad, left stick | move |
| | △ | search |
| Board | □ | See all (not on Continue Watching) |
| | ✕ on a Continue Watching card | play now / choose another episode / choose another stream |
| | Options, on a Continue Watching card | remove it (asks first) |
| Addons | □ | reload the addons |
| | ✕ on an addon you added by URL | remove it |
| Title page, episodes | ✕ | choose the episode |
| | L1 / R1 | previous / next season |
| | △ | mark the episode watched / not watched |
| Title page, streams | ✕ | play |
| | □ / △ | choose the add-on / the quality |
| Player | Left stick left / right | move through the film: a flick is 10 s, hold to go faster, let go to jump there |
| | L1 / R1 | back / forward 1 min |
| | △ / □ | audio menu / subtitle menu |
| | Touchpad | pause / play |
| | D-pad, ✕ | move between the buttons on screen, press one (pause / play when they are hidden) |
| | D-pad down | hide the buttons |
| Skip intro | ✕ | skip the intro |
| Next episode card | ✕ / ○ | play the next episode / hide the card and keep watching |
| Both, with the player's buttons open | D-pad up / down | go to them / back to the buttons |
| Player menus | D-pad up / down, ✕ | move, choose |
| | D-pad right / left | from the subtitles to their size and timing, and back |
| | L1 / R1 | a page up / down |
| | ○, or △ / □ again | close |
| Player | ○ | stop, or cancel the jump while moving through the film |

## Building

Builds run on Linux or WSL (Ubuntu 24.04 tested):

```bash
./build.sh
```

The script installs what it needs (clang 18, the
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) with its prebuilt
libraries,
[ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) (formerly `github.com/blackbearreloaded/ps5-native-app-boilerplate`)
for the PS5 tooling, and
[ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui) (formerly `github.com/blackbearreloaded/ps5-homebrew-ui`),
whose own script gets the [ps5-opengl](https://github.com/BlackBearRevived/ps5-opengl) SDK,
a pinned release that is checked against its SHA-256), then writes:

- `dist/PPSA77711.ffpfsc`: the app as one image file, for `/data/homebrew/`
- `dist/PPSA77711/` (and `.zip`): the same as a folder (if you copy the folder
  instead, make sure `eboot.bin` keeps its execute permission)

`tools/preview/preview.sh` renders the screens on a PC (Linux or WSL with
Mesa's software OpenGL) as pictures, with invented sample art, for working on
the design without a console.

### How it works

Stremio is compiled with the payload SDK's compiler, linked with the full C++
runtime and the OpenGL SDK, and turned into a signed native `eboot.bin` by the
boilerplate's converter (`gl/build.sh`). The screens are drawn by the
ps5-homebrew-ui toolkit (vendored in `third_party/hui`) with OpenGL 4.6 on the
console's GPU. A native title runs in a sandbox with a minimal C runtime, so
`native/` adds what the libraries need there:

- `heap.c`: the malloc heap in direct memory (a title's flexible memory is
  only a few hundred MB), 32-byte aligned, leaving room for the video decoder;
- `posix_fixes.c`: thread stacks (8 MB, or 1 MB for threads that only wait), `pipe()` as a socket pair;
- `console_curl.c`: name lookup through the console's resolver, socket fixes;
- `kernel_mem.c`: memory mapping through the console's own library;
- `ps5_modules.c`: loads the on-screen keyboard modules before first use;
- `hui_runtime_shims.c`: the process-level shims the OpenGL runtime needs;
- `stubs/`: link stubs for system modules the SDK has none for (the video
  decoder and the keyboard that types into the search bar).

`native/check_imports.py` lists any system function that would resolve to a
module the console doesn't load into an app.

### Project layout

```
gl/           the app's logic and entry point: accounts, catalogs, library, search,
              playback, the artwork cache, the PS5 keyboard dialog, the main loop
ui/           the screens and their look: Board, Discover, Library, Addons, Settings,
              title page, player controls, pop-ups, the boot screen
src/          what is underneath: the Stremio API, HTTP, the FFmpeg player and hardware
              decoder, subtitles, audio output
src/torrent/  the built-in torrent engine and the player's torrent input
src/usenet/   the Usenet engine: NZB, NNTP, yEnc, RAR volumes, and the player's Usenet input
native/       native PS5 build: link script, runtime fixes, stubs
updater/      installing an update: the app itself does it (in_place.h), or a helper outside it
              where the app can't; the helper also frees up storage
third_party/  hui (ps5-homebrew-ui, vendored), dht, nlohmann/json, stb_image
app/          what the console reads: icons, fonts, certificates, the home-screen
              icon and pictures (sce_sys), licenses/ (license texts shipped inside the app)
tools/        tests/ (each run_*_test.sh is one test), preview/ (renders the screens on a PC),
              make_thai_table.py (where Thai marks go), newest_kit.sh (the firmwares the update
              helper knows), make_icons.sh (icons from
              stremio-icons), make_boot_art.py and make_dds.ps1 (the boot screen's name and
              the console's start-up pictures)
```

## Status and known limitations

- Usenet: compressed RAR, 7z and ZIP releases can't be streamed, and there is no par2 repair.
- The PS5 doesn't let the app accept incoming connections, so torrents only
  use peers the app can connect to; torrents with few reachable seeders start
  slowly or stop to buffer.
- Some formats (AV1, 4K HEVC coded in tiles) decode in software and can
  stutter at 4K.
- Dolby Vision plays its HDR10 layer; profile 5 files have no HDR10 layer and can show
  wrong colours.
- Hebrew, Thai, Chinese, Japanese and Korean text has fonts, but Indian scripts (Hindi,
  Tamil...) don't, and the interface isn't mirrored for right-to-left languages.
  Picture-based subtitles (PGS, VobSub) aren't supported.
- Some wallpapers are only available in 1280x720 at the image service Stremio
  uses; they are enlarged and sharpened, but cannot look as sharp as full HD ones.
- A Stremio streaming server is optional: set one in Settings if you prefer it
  for torrents. Once it is set, torrents play through it.

## Contributors

Thank you to everyone who helps to make this app better:

- [CandyIsaChad](https://github.com/CandyIsaChad): found and fixed the videos that froze at their end (1.5.1)
- [arvkmr](https://github.com/arvkmr): Usenet streams, and found and fixed the crash in the first episode of a series (1.5.3)
- [ChillQuant](https://github.com/ChillQuant): Thai text, with its marks in the right places (1.5.2)
- [Keytachi](https://github.com/Keytachi): the idea of showing one add-on's streams at a time, with a working
  version of it, which became the add-on picker (1.5)

## Credits and licenses

Licensed under the [GNU GPL v3.0](LICENSE). This app stands on the work of many
developers; thank you to all of them:

- **[IntroDB](https://introdb.app)** and the people who fill it in: when intros and credits start
  and end. The app asks it with an episode's IMDb number, season and episode, and nothing else.
- **BlackBearReloaded**: [ps5-homebrew-ui](https://github.com/BlackBearRevived/ps5-homebrew-ui) (formerly `github.com/blackbearreloaded/ps5-homebrew-ui`),
  the OpenGL interface toolkit this version is built on (renderer, controller
  input, text and shapes, runtime shims; vendored in `third_party/hui`), and its
  sound mixer and the *Glass* interface sounds (from ProsperoEden, generated with
  ElevenLabs Sound Effects);
  [ps5-opengl](https://github.com/BlackBearRevived/ps5-opengl), which makes
  OpenGL 4.6 run on the PS5, together with [Mesa](https://mesa3d.org/) and
  OpenGNM PSBC; and
  [ps5-native-app-boilerplate](https://github.com/BlackBearRevived/ps5-native-app-boilerplate) (formerly `github.com/blackbearreloaded/ps5-native-app-boilerplate`),
  the native-app foundation and tooling (with parts derived from
  [SharpProspero](https://github.com/SvenGDK/SharpProspero) by SvenGDK). The
  self-update notes of its [ProsperoStore](https://github.com/blackbearreloaded/ProsperoStore)
  inspired how this app updates itself (a helper started through the payload loader);
  no code was taken from it: the helper and the update code were written for this app.
- The [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) and its
  [PacBrew](https://github.com/ps5-payload-dev/pacbrew-repo) libraries
  (FFmpeg, libcurl, OpenSSL, libwebp, GNU FriBidi, miniupnpc and more).
- The Kodi ports for PS5, [PS5MC](https://github.com/VivaLaVent/PS5MC) and
  [kodi-ps5](https://github.com/VivaLaVent/kodi-ps5) (Team Kodi, VivaLaVent):
  techniques for the heap, thread stacks and the keyboard dialog, and, in 1.1, how HDR
  is switched on (only for HDR10 and HLG video, and only when the display link reports
  HDR), the HLG-to-PQ and interface-compositing maths, refresh-rate matching on VRR
  links, and sending video to the GPU as rectangle textures.
- [Nuvio PS5](https://github.com/theghostonline1/Nuvio-PS5) (formerly `github.com/theghostonline/Nuvio-PS5`) (Husam Osman): the
  hardware video decoding and parallel downloads were ported from it; in 1.1 also the
  choice of the audio track, the automatic subtitles, the 10-bit SDR video path, the
  read-ahead in memory and how a failed download piece is tried again. Its Nuvio TV web
  app, [NuvioTVSmart](https://github.com/NuvioMedia/NuvioTVSmart) (NuvioMedia), is where
  the Real-Debrid and Torbox handling was ported from.
- [EVO Player](https://github.com/sainsaji/EVO-PLAYER-PS5) (sainsaji): the in-place HDR
  switch of the console's screen, which Nuvio PS5 and PS5MC build on.
- [dht](https://github.com/jech/dht) (Juliusz Chroboczek) and
  [miniupnpc](https://github.com/miniupnp/miniupnp) (Thomas Bernard): the
  torrent engine's peer discovery and port mapping.
- [stb](https://github.com/nothings/stb) (Sean Barrett): image loading, and the
  font baking behind the interface's text;
  [nlohmann/json](https://github.com/nlohmann/json) (Niels Lohmann);
  [libwebp](https://chromium.googlesource.com/webm/libwebp) (Google): the
  posters' format; Inigo Quilez's published distance functions, behind the
  shapes the toolkit draws.
- Fonts: [Inter](https://github.com/rsms/inter) (The Inter Project Authors),
  [Montserrat](https://github.com/JulietaUla/Montserrat) (The Montserrat Project
  Authors) and [DejaVu](https://dejavu-fonts.github.io/) for the interface (the
  toolkit also ships Press Start 2P and Patrick Hand); Noto Sans, Noto Emoji and
  Noto Naskh Arabic UI, Noto Sans Hebrew and Thai, and Noto Sans CJK / Source Han Sans
  (Google, Adobe; subsets for Japanese, Chinese and Korean subtitles) for other scripts.
- Build tools: [MkPFS](https://github.com/PSBrew/MkPFS) (PSBrew) for packaging,
  Microsoft's [DirectXTex](https://github.com/microsoft/DirectXTex) for the
  console's start-up pictures, [librsvg](https://gitlab.gnome.org/GNOME/librsvg)
  for the icons and [Pillow](https://python-pillow.org/) for the pictures and
  the screen previews.
- On the console, the app relies on
  [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) (drakmor),
  [etaHEN](https://github.com/etaHEN/etaHEN) and
  [kstuff](https://github.com/EchoStretch/kstuff); none of them is included.
- [Stremio](https://github.com/Stremio): [stremio-icons](https://github.com/Stremio/stremio-icons)
  and [stremio-video](https://github.com/Stremio/stremio-video), and the logo
  from [dashboard-icons](https://github.com/homarr-labs/dashboard-icons)
  (homarr-labs). [stremio-core](https://github.com/Stremio/stremio-core) is the
  reference for how the account's library, Continue Watching, watched episodes and the
  torrent settings behave (no code was taken from it). The app uses Stremio's public
  services for your account.
- [Real-Debrid](https://real-debrid.com/) and [Torbox](https://torbox.app/) are services
  of their own companies: the app only uses their public interfaces, with your own key or
  account. The addons you install are yours and are not part of this app.
- Posters, wallpapers and descriptions come from the addons you use and from
  Stremio's own catalog and image service, and belong to their owners.

See [THIRD_PARTY.md](THIRD_PARTY.md) for every component, where it is used and
its license.

## Note

This project was built with the help of AI.
