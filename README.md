<h1><picture><source media="(prefers-color-scheme: dark)" srcset="proprietary/logo/lockup-dark.png"><img alt="ReaMesh" src="proprietary/logo/lockup-light.png" height="48"></picture></h1>

<a href="https://github.com/ReaMesh/ReaMesh/releases/latest"><picture><source media="(prefers-color-scheme: dark)" srcset="https://shieldcn.dev/github/release/ReaMesh/ReaMesh.svg?label=Release&amp;color=3f3f46&amp;logo=ri%3AGoTag&amp;variant=outline&amp;mode=dark&amp;valueColor=f0f6fc&amp;labelTextColor=f0f6fc&amp;logoColor=f0f6fc&amp;labelOpacity=1&amp;size=sm"><img alt="Latest release" src="https://shieldcn.dev/github/release/ReaMesh/ReaMesh.svg?label=Release&amp;color=d4d4d8&amp;logo=ri%3AGoTag&amp;variant=outline&amp;mode=light&amp;valueColor=1f2328&amp;labelTextColor=1f2328&amp;logoColor=1f2328&amp;labelOpacity=1&amp;size=sm"></picture></a>
<a href="https://github.com/ReaMesh/ReaMesh/releases"><picture><source media="(prefers-color-scheme: dark)" srcset="https://shieldcn.dev/badge/dynamic/json.svg?url=https%3A%2F%2Fgithub.com%2FReaMesh%2FReaMesh%2Freleases%2Fdownload%2Fupdater%2Fdownloads.json&amp;query=%24.downloads&amp;variant=outline&amp;label=Downloads&amp;color=3f3f46&amp;logo=ri%3AGoDownload&amp;mode=dark&amp;valueColor=f0f6fc&amp;labelTextColor=f0f6fc&amp;logoColor=f0f6fc&amp;labelOpacity=1&amp;size=sm"><img alt="Downloads" src="https://shieldcn.dev/badge/dynamic/json.svg?url=https%3A%2F%2Fgithub.com%2FReaMesh%2FReaMesh%2Freleases%2Fdownload%2Fupdater%2Fdownloads.json&amp;query=%24.downloads&amp;variant=outline&amp;label=Downloads&amp;color=d4d4d8&amp;logo=ri%3AGoDownload&amp;mode=light&amp;valueColor=1f2328&amp;labelTextColor=1f2328&amp;logoColor=1f2328&amp;labelOpacity=1&amp;size=sm"></picture></a>
<picture><source media="(prefers-color-scheme: dark)" srcset="docs/badges/platforms-dark.svg"><img alt="Platforms: Windows, macOS and Linux" src="docs/badges/platforms-light.svg"></picture>
<picture><source media="(prefers-color-scheme: dark)" srcset="https://shieldcn.dev/badge/REAPER-7.12%2B-3f3f46.svg?logo=ri%3ALuAudioWaveform&amp;variant=outline&amp;mode=dark&amp;valueColor=f0f6fc&amp;labelTextColor=f0f6fc&amp;logoColor=f0f6fc&amp;labelOpacity=1&amp;size=sm"><img alt="REAPER 7.12 or newer" src="https://shieldcn.dev/badge/REAPER-7.12%2B-d4d4d8.svg?logo=ri%3ALuAudioWaveform&amp;variant=outline&amp;mode=light&amp;valueColor=1f2328&amp;labelTextColor=1f2328&amp;logoColor=1f2328&amp;labelOpacity=1&amp;size=sm"></picture>
<a href="LICENSE"><picture><source media="(prefers-color-scheme: dark)" srcset="https://shieldcn.dev/badge/License-GPL--3.0--only-3f3f46.svg?variant=outline&amp;logo=ri%3AGoLaw&amp;mode=dark&amp;valueColor=f0f6fc&amp;labelTextColor=f0f6fc&amp;logoColor=f0f6fc&amp;labelOpacity=1&amp;size=sm"><img alt="License: GPL-3.0-only" src="https://shieldcn.dev/badge/License-GPL--3.0--only-d4d4d8.svg?variant=outline&amp;logo=ri%3AGoLaw&amp;mode=light&amp;valueColor=1f2328&amp;labelTextColor=1f2328&amp;logoColor=1f2328&amp;labelOpacity=1&amp;size=sm"></picture></a>

Work on a REAPER project together. ReaMesh shares project files and keeps edits
in sync between computers on a local network or VPN, or over the internet
through a relay you run yourself. No account needed.

One person hosts a project, the others join and get a local copy. Everyone can
then edit tracks, arrange audio and MIDI, and work on effects. A desktop app
handles sessions, invitations and setup alongside REAPER.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/hero-dark.png">
  <img alt="REAPER on a MacBook during a shared ReaMesh session: the Bassist's pointer on the bass, a vocal item the Singer is editing, dimmed and outlined in her color, two notes under items, the people overlay, and the ReaMesh app beside it" src="proprietary/screenshots/hero-light.png">
</picture>

## Getting started

You'll need REAPER 7.12 or newer and the ReaMesh app on each computer. See
[Releases](https://github.com/ReaMesh/ReaMesh/releases) for packaged builds, or
[build from source](#building-from-source). ReaMesh runs on macOS 11 or later,
64-bit Windows and 64-bit Linux (glibc 2.35 or later, as an AppImage or a
.deb). All three share sessions with each other. On macOS you can
also install it with [Homebrew](https://github.com/ReaMesh/homebrew-tap):

```sh
brew install --cask reamesh/tap/reamesh
```

1. Open ReaMesh and follow the setup to install its bundled REAPER extension.
   If your REAPER resource folder isn't found, select it manually.

   <picture>
     <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/setup-dark.png">
     <img alt="ReaMesh setup: a name and a color, then the button that installs the REAPER extension" src="proprietary/screenshots/setup-light.png" width="560">
   </picture>

2. Restart (or open) REAPER so it loads the extension. ReaMesh connects
   automatically.
3. Save a project in its own folder, then host it from the app. You can set a
   passphrase when creating the session.
4. On the other computer, join from the lobby, open the host's invite link or
   paste it in the lobby. ReaMesh downloads the project and opens it in a REAPER
   tab of its own.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/screens-dark.png">
  <img alt="The ReaMesh app: sessions on the network, the question before joining with host, size and plugins, the project arriving, and the session with everyone's track" src="proprietary/screenshots/screens-light.png">
</picture>

Everyone needs a compatible ReaMesh version. Sessions hosted with an
incompatible one are greyed out in the lobby.

**Hosting shares only the files the project uses**: the project file, the media
its items play, files that plugin state points to (a sampler's samples, an
impulse response) and sub-projects. Other files in the folder stay private.
Media items that point outside the project folder are copied into it so they
can be shared; files a plugin loads from outside the folder aren't shared.
Dotfiles, `.rpp-bak` backups and `.reapeaks` caches are never sent.

Sessions are discovered automatically on the LAN. For a VPN or a network where
discovery doesn't work, use an invite link. An invite link is valid only while
that hosting session is running.

To work together over the internet without a VPN, run your own relay
(`reamesh-relay`) and paste its relay code in Settings → Network. There is no
public relay. While you host, the invite link also names your relay (never its
access key), so guests set nothing up. Computers connect directly when they
can, punching through NATs where possible, and use the relay only when that
fails. The relay forwards encrypted traffic it can't read. A session reachable
through a relay always has a secret: its password, or for an open session a
random secret that travels inside the invite link. Open sessions stay open on
the local network.

A relay can also keep a session list, if its operator turns that on: everyone with
a key then sees in their lobby what the others host through it, and joins with a
click. The host chooses per relay whether a session shows up there.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/invite-dark.png">
  <img alt="Inviting by link: the host copies the invite link from the session, the guest pastes it in the lobby and confirms the join" src="proprietary/screenshots/invite-light.png">
</picture>

<sub>Backgrounds by Pawel Czerwinski and Andrew Kliatskyi on Unsplash.</sub>

## What syncs

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/live-sync-dark.webp">
  <img alt="Two REAPER windows side by side, the Singer's and the Bassist's: the Singer drags a vocal item while the Bassist's screen shows her pointer and where the item will land, then it moves there; then the Bassist moves a pad item the same way on the Singer's screen" src="proprietary/screenshots/live-sync-light.webp">
</picture>

| Part of the project | Shared edits |
| --- | --- |
| Tracks | Add, remove, reorder, names, volume, pan, colors, folders and lane settings |
| Audio and MIDI items | Move, split, trim, fades, takes, take FX and MIDI content |
| Effects and automation | Track FX, input FX, plugin state and track envelopes |
| Routing and groups | Sends, receives, send envelopes and group/VCA assignments |
| Project settings | Tempo, time signatures, markers, regions, ruler lanes, project notes, title, author and timebase |
| Notes on items | Add, edit, move, tick off and delete (see [Chat and notes](#chat-and-notes)) |
| Media files | New recordings and imported files transfer in the background |

Track mute, solo, record arm, monitoring and window layout stay local. Item mute
does sync. Master-track state, hardware outputs, pooled automation items and
what other extensions and scripts store in the project aren't synced.

An optional floating roster shows who's connected. You can follow someone's
playback, selected track, view, item selection and open effect window, ping a
spot on the timeline that everyone can jump to, write to everyone or stick a
note under an item. Hosts can remove guests or block their device for 30
minutes.

Everyone's mouse pointer appears right in REAPER's arrange view,
on the same spot of the song whatever each person's zoom and scroll. While
someone drags items you see where they will land, their faders and plugin
knobs move as they turn them. A pointer shows only while it is over the arrange.
Showing other people's pointers and sharing your own are both settings.

## Chat and notes

**Notes** are slips of paper under the items in REAPER's arrange view, in the
color of whoever wrote them. Right-click an item and pick "ReaMesh: Stick a note
here", run the action of the same name, or click the note icon in the floating
roster. The action and the icon use the selected item at the cursor; without one
the note hangs from the ruler. Enter keeps the note, Shift+Enter starts a new
line and Esc drops it.

A note moves along with its item when the item is moved, put on another track,
trimmed, split or glued. Copies of the item don't get it, and if the item is
deleted, the note hangs from the ruler at its last place. Drag a note to put it
somewhere else, rest the pointer on it to read all of it, and tick its circle
when it's done. It then leaves the arrange view and stays in the app's list of
notes.

Everyone in the session can add, move and tick off notes. Only the author can
change the text, and only the author and the host can delete a note. Notes are
saved in the project file, guests' copies included, and work without a session
too, and while the app is closed. The app's settings and a REAPER action hide
them. On Linux without a compositor there are no slips in the arrange view: a new
note is typed into a small dialog, and the app's list shows the notes.

The **chat** is for words without a place in the song. Write from the chat icon
in the roster or the Chat screen in the app. Whoever joins later gets the last
200 messages. Messages can't be changed afterwards, but the host can clear the
chat. It isn't saved unless the host turns on "Save chat in the project" in the
settings; the Chat screen then says so to everyone. A saved chat stays in the
project until the host clears the chat or turns the setting off while hosting.
With the setting off, an older chat in the hosted project stays in the file, and
the Chat screen offers to remove it.

Anyone who gets the project file can read the notes, and a saved chat, in it. A
guest with an older ReaMesh sees no chat, and a new note reaches them as a ping
with the start of its text. If the host's ReaMesh is older, the session has no
chat and no notes.

## Working together

Whoever edits a field first holds it until two seconds after their last change.
Competing edits snap back, including the host's. Whole items, FX chains and sets
of track envelopes each count as one field, so working on different tracks or
items avoids conflicts. An item someone else is editing is dimmed with an
outline in their color (point at it to see who).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/screenshots/edit-lock-dark.png">
  <img alt="The Singer is editing the Lead Vox item: on the Bassist's screen the item is dimmed with a pink outline and her pointer is on it, and the overlay says that the Singer is editing Lead Vox right now after the Bassist's change snapped back" src="proprietary/screenshots/edit-lock-light.png">
</picture>

Remote edits don't create undo points. Undo takes back your own last edit and
leaves what others have changed since.

Large projects can open while media is still downloading. Missing items appear
as placeholders, and the project stays view-only until loading finishes. When
the host stops the session, everyone keeps their local project copy.

To use the project's effects, you'll need the plugins installed locally. The
join preview checks for them in REAPER's plugin caches. You can also join without
effects in view-only mode.

Only join people you trust: shared projects can load plugins on your computer.
Passphrase-protected sessions restrict downloading and editing and encrypt
session messages, chat and notes included. Session names remain public for
discovery. Open sessions don't have this extra message encryption, so others on
the network can read along.

## Building from source

Install Rust, Bun, CMake 3.20 or newer, and the
[Tauri system dependencies](https://v2.tauri.app/start/prerequisites/) for your
platform. On Windows, use the MSVC toolchain and run the script from Git Bash.
On macOS, install the Xcode command-line tools. On Linux (Debian/Ubuntu
package names), also install `build-essential cmake file patchelf libssl-dev
libxdo-dev librsvg2-dev libgtk-3-dev libwebkit2gtk-4.1-dev libcairo2-dev
libpango1.0-dev libx11-dev libxext-dev libxfixes-dev`.

The macOS config includes the maintainer's signing identity. Before a local
build, set `bundle.macOS.signingIdentity` in
[`app/src-tauri/tauri.conf.json`](app/src-tauri/tauri.conf.json) to your own
identity, or `"-"` for [ad-hoc signing](https://v2.tauri.app/distribute/sign/macos/#ad-hoc-signing).

From the repository root:

```sh
./build.sh
```

This builds the Rust core, REAPER extension and ReaMesh app. `cbindgen` is
optional; without it, the build uses the checked-in FFI header.

| Output | Location |
| --- | --- |
| Windows installer | `app/src-tauri/target/release/bundle/setup/` |
| macOS app | `app/src-tauri/target/release/bundle/macos/ReaMesh.app` |
| Linux AppImage and .deb | `app/src-tauri/target/release/bundle/appimage/`, `.../bundle/deb/` |
| Windows extension | `extension/build/Release/reaper_reamesh.dll` |
| macOS extension | `extension/build/reaper_reamesh.dylib` |
| Linux extension | `extension/build/reaper_reamesh.so` |

After building the extension, run the app in development mode:

```sh
cd app
bun install
bun run tauri dev
```

REAPER must be running with the extension installed for live session data.
The app uses Bun for package management.

### Checks

Run these from the repository root:

```sh
cargo test --manifest-path rust/Cargo.toml -- --test-threads=1
cd app
bun install
bun run build
bun run test
```

Rust session tests use real sockets and, under `cargo test`, must run serially
(`cargo nextest run` runs them side by side). There are also
[C ABI smoke tests](tools/ffi_smoke.cpp),
[state-chunk tests](tools/chunk_test.cpp) and
[tests for how notes follow their items](tools/notes_test.cpp).

## Code layout

- [`extension/`](extension/): C++ extension that reads and applies REAPER state
  on its main thread.
- [`rust/`](rust/): networking, file transfers and shared state using libp2p,
  Tokio and yrs. The host coordinates edits and editing locks.
- [`app/`](app/): the ReaMesh desktop app, built with Tauri 2, React and shadcn/ui.

The extension and Rust core communicate through a C ABI. The ReaMesh app
talks to the extension over a localhost WebSocket.

## Contributing

Bug reports and pull requests are welcome. For larger changes, open an issue
first so we can discuss the approach. See [CONTRIBUTING.md](CONTRIBUTING.md)
for development guidelines.
Report security issues privately using the process in [SECURITY.md](SECURITY.md).

ReaMesh is built with AI coding assistance.

## License and trademark

ReaMesh is licensed under [GPL-3.0-only](LICENSE). Third-party licenses are
listed in [THIRD_PARTY.md](THIRD_PARTY.md).

The ReaMesh name and logo aren't covered by the GPL. Modified versions must use
a different name and logo and must not present themselves as the ReaMesh project.
References such as "based on ReaMesh" are fine.
The logo, icons, installer artwork and screenshots are kept in [`proprietary/`](proprietary/).

REAPER is a trademark of Cockos Incorporated. ReaMesh is not affiliated with Cockos.
