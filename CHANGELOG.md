# Changelog

Downloads and install notes are on the
[Releases](https://github.com/ReaMesh/ReaMesh/releases) page.

## 1.5.0

<sub>January 2, 2027</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-banner-dark.png">
  <img alt="ReaMesh 1.5: the Chat screen of the session Nightfall with messages from the Singer, the Bassist and the Drummer, next to REAPER's arrange view, where their notes hang under the items" src="proprietary/changelog/1.5.0-banner-light.png">
</picture>

ReaMesh 1.5 adds notes you stick under items and a chat, and the app has new screens.
It works with 1.4, 1.3 and 1.2, so sessions can mix these versions. Chat and notes need
a host on 1.5. A guest on an older version sees no chat, and a new note reaches them as
a ping with the start of its text.

### Notes under items

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-notes-dark.png">
  <img alt="Notes under the items in REAPER's arrange view, each in the color of its author. The Bassist's note under the vocals is open, and the floating people list shows a new chat message and a new note" src="proprietary/changelog/1.5.0-notes-light.png">
</picture>

You can stick a note under an item in REAPER's arrange view. Right-click the item and
pick "ReaMesh: Stick a note here", type the text and press Enter. Everyone in the
session sees it as a slip of paper in your color. The action of the same name and the
note icon in the floating people list do the same for the selected item at the cursor.
Without one, the note hangs from the ruler.

The note moves along when its item is moved, put on another track, trimmed, split or
glued. Copies of the item don't get it. Drag a note to put it under another item, rest
the pointer on it to read all of it, and tick its circle when it's done: it leaves the
arrange view and stays in the app under "done".

- Everyone can add, move and tick off notes. Only the author can change the text, and
  only the author and the host can delete a note.
- The app lists the project's notes in order, jumps to them and moves them. The host
  can delete all of them or the ones that are done.
- Notes are saved in the project file and work without a session too, and while the app
  is closed. Guests have them in their copy. Anyone who gets the project file can read
  them.
- A project holds up to 300 notes with up to 500 characters each.

Notes replace the ping with a few typed words from 1.4, whose text was gone after a
few seconds. The plain ping stays and now shows in the arrange view too. While the host
is on an older version, the floating people list still offers the ping with a note.

### Pings in the arrange view

A ping now also shows right in REAPER's arrange view: a line through all tracks in the
color of whoever sent it, with their name at the top. It stays for 8 seconds and keeps
its place when you scroll or zoom. Your view and playback stay where they are. Jump to
the ping from the floating people list and the line shows once more.

### Chat

Write to everyone in the session from the chat icon in the floating people list or the
new Chat screen in the app. New messages show in the floating people list for a few
seconds, or after the take if you are recording.

- Whoever joins later gets the last 200 messages.
- When the session ends, its chat stays readable in the Lobby until you close it or
  start another session.
- The chat isn't saved. As the host you can turn on "Save chat in the project" in
  Settings; the Chat screen then tells everyone, and the messages are there again the
  next time you host the project.
- A saved chat stays in the project until you clear the chat or turn the setting off
  while hosting. If the setting is off and the project still has an older chat in it,
  the Chat screen tells you and offers to remove it.
- The host can clear the chat for everyone.
- A message or note that couldn't be sent stays under "Not sent" until you close
  REAPER. You can copy it from there.

### Undo leaves the others' edits alone

REAPER's undo puts the whole project back to an earlier state, and that used to take
back what others had changed since. Undo now takes back your own last edit and leaves
theirs.

Undoing the deletion of an item or a track also brings it back for everyone. Until now
the item stayed gone for the others, and a track came back empty.

### New screens in the ReaMesh app

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-app-dark.png">
  <img alt="Three windows of the ReaMesh app: the Lobby with two sessions and the open project, the Session screen with the Drummer, the Singer and the Bassist, and the Display page of the settings" src="proprietary/changelog/1.5.0-app-light.png">
</picture>

- The Lobby has the sessions at the top and your open project, ready to host, at the
  bottom. Your picture in the corner opens your name and color.
- The Session screen gives everyone a row with the track they are on, and the invite
  link has its own button at the bottom.
- The invite is called a link everywhere now. The Lobby finds it in a whole pasted
  message and says so when what you pasted is a relay code.
- Before you host, everything that needs a look is in one list: how much gets copied
  and how much room there is, a cloud folder, or a folder full of other files.
- Every screen works with the keyboard alone. Escape goes back, and you continue where
  you left off.
- After this update, the app shows once what is new. Settings → Help opens it again.

### Joining

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-join-dark.png">
  <img alt="Joining Nightfall: the question before the join with the host, the size and the plugins, then the project at 62 percent, with the Bassist and the Singer sending it" src="proprietary/changelog/1.5.0-join-light.png">
</picture>

The question before a join is no longer a dialog. The join screen asks it, and then
shows the project as it arrives.

- A session you join opens in a REAPER tab of its own, so your own project stays open
  next to it. If you'd rather have it in the current tab, in place of the project there,
  turn that off in Settings → REAPER.
- When a project loads plugins the host's list didn't name, you can open it without
  plugins instead of leaving.

### Settings

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-settings-dark.png">
  <img alt="The Display and REAPER pages of the settings" src="proprietary/changelog/1.5.0-settings-light.png">
</picture>

- Settings are sorted into General, REAPER, Display, Network and Help, and the
  pages slide from one to the next. The relays are under Network now.
- Settings → REAPER → Joined projects opens a copy with one button and keeps the rest
  in a menu.
- "Show notes in REAPER" turns the notes in the arrange view off.

### Getting started

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.5.0-setup-dark.png">
  <img alt="The setup in three steps: name and color, how you work together, and REAPER" src="proprietary/changelog/1.5.0-setup-light.png">
</picture>

A new installation starts with a setup in three steps: your name and color, how you work
together, and REAPER. The last step asks only for what is still missing there and moves
on by itself.

Working with people outside your network takes Tailscale or a relay of your own.
Settings → Network has the steps for Tailscale and a link to the relay guide. You
also get there from the setup, the Lobby, a session that is only on your network and an
invite link that gets no answer.

The app now connects the moment REAPER is ready and says when REAPER is still starting.
If you turn on "Open REAPER when ReaMesh starts" in Settings → REAPER, it opens REAPER
for you.

### Other changes

- Going to another project in REAPER during a session now asks first, because it ends the
  session, and so does quitting REAPER. While the question is open, the others don't see
  you as "REAPER isn't responding". If you left for another project, the Lobby has a
  button that takes you back.
- Removing someone from the session can be undone for a few seconds.
- When something doesn't work, the app says why and what helps: Bluetooth that is
  switched off, a relay that turned your key down, a full disk, a folder that can't be
  read, or an update that failed.
- On macOS 15 and later, a Lobby that stays empty points to the permission for the local
  network.
- New REAPER actions: stick a note here, write a message to everyone, jump to the next
  or the previous open note, and show or hide the notes.
- Clicking a ping in the floating people list while you follow someone ends the
  following, so your view stays where you jumped to.
- Following someone no longer touches the transport while you record.
- Leaving, stopping and quitting warn you while your recordings are on their way to the
  host, or your guests' files to you.
- If your copy has changes the host never got, coming back to the session keeps that
  version in a project file of its own.
- Items whose media never arrived are in the project now, with the media offline. It
  loads when the file turns up.
- The update button says that ReaMesh restarts and that a running session stays up in
  REAPER.

### Fixes

- Choosing Cancel when REAPER asks to save changes during a join now leaves the
  session. Before, ReaMesh went on in the project that was open and wrote the host's
  tracks into it.
- Switching to another project during a session can no longer delete the session's
  tracks and items for everyone. This could happen where ReaMesh greys out items that
  somebody else is editing, for example on Linux without a compositor.
- Joining a project with thousands of items no longer freezes REAPER. With 10,000 items
  it stood still for about half a minute, now it takes a second or two.
- A move or trim no longer gets lost when somebody else's edit arrives before you let go
  of the mouse button. When they changed the same item meanwhile, their edit stays and
  yours snaps back.
- Joining right after the host saved the project works. Before, the join failed at once
  or after standing still for a minute.
- A tempo change no longer moves and stretches the others' items twice.
- When a host's computer goes to sleep or loses its network, guests notice instead of
  staying in a session without a host. They come back only to that same host, and
  whoever joined with an invite link keeps dialing it while waiting.
- When the host's computer stood still for a few seconds, guests are back right after
  it. Before, it could take a minute, or a guest stayed in the session and got no more
  edits. The same could happen over a slow connection.
- Someone who leaves right after joining no longer stays in the list for seconds.
- When a media download breaks off, the session goes on and the project can be edited.
- REAPER asks to save a session's project when only the others have changed it.
- An edit that snaps back restores the item completely, with its color.
- Files from outside the project are copied in for every take of an item, also for
  sections and reversed takes. Folders linked into the project folder are shared too.
- An invite link that starts the ReaMesh app is no longer lost.
- With several REAPERs open, quitting the app leaves the session of each one, the
  floating people list stays when you switch between them, and the window buttons stay
  in reach. Resetting your network identity covers all of them.
- Text in dialogs, menus and tooltips no longer jumps by a pixel.
- ReaMesh Setup on Windows puts beta versions in the right order, 10 after 9.
- A relay no longer drops an update because of a mistake in its config or a port in
  use, and `sudo reamesh-relay update` no longer runs or follows files that the
  relay's own user could have swapped.
- Dependencies were updated past known security advisories.

**Full changelog**: [v1.4.1...v1.5.0](https://github.com/ReaMesh/ReaMesh/compare/v1.4.1...v1.5.0)

## 1.4.1

<sub>December 18, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.4.1-banner-dark.png">
  <img alt="ReaMesh 1.4.1: three ReaMesh windows around the session Nightfall. Ben on macOS 12 is in the session, Sam on macOS 11 sees it in the Lobby and can join, and Lena on Windows hosts it" src="proprietary/changelog/1.4.1-banner-light.png">
</picture>

ReaMesh 1.4.1 is a small update to 1.4. It works with 1.4, 1.3 and 1.2, so nobody in
a session has to update for it.

### The window on macOS 11 and 12

On macOS 11 (Big Sur) and macOS 12 (Monterey), the ReaMesh window opened black and
could not be moved or resized, while Settings still worked. The window now loads on
both. It affected Apple silicon and Intel Macs alike. Reported in
[#31](https://github.com/ReaMesh/ReaMesh/issues/31).

### Other changes

- On macOS, zooming the window keeps its narrow layout instead of stretching it
  across the screen.
- On Windows and Linux, a double-click on the title bar brings the window back to its
  default size.

### Fixes

- In ReaMesh Setup on Windows, the content no longer jumps as the window appears.
- Dependencies were updated past known security advisories.

**Full changelog**: [v1.4.0...v1.4.1](https://github.com/ReaMesh/ReaMesh/compare/v1.4.0...v1.4.1)

## 1.4.0

<sub>December 2, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.4.0-banner-dark.png">
  <img alt="ReaMesh 1.4: three ReaMesh windows in the same session, Nightfall. Ben on macOS and Lena on Windows, who hosts, see everyone in the session, while Sam on Linux is downloading the project from Lena and Ben" src="proprietary/changelog/1.4.0-banner-light.png">
</picture>

ReaMesh 1.4 works with 1.3 and 1.2. Sessions can mix these versions, so there is no
need for everyone to update at the same time. The live previews of edits below only
show between people on 1.4.

### ReaMesh on Linux

ReaMesh now runs on 64-bit Linux, next to macOS and Windows, and all three share
sessions with each other. It comes as an AppImage, which updates itself, and as a
.deb, whose updates ask for the administrator password. Linux gets the same
releases as the other two, on the Stable and the Beta channel.

Everything works as on the other systems:

- The extension draws the others' cursors and edit marks over REAPER's arrange
  view.
- The floating people list follows REAPER's window, and a ping note can be typed
  into it.
- Invite links open the app straight into the join.
- The Bluetooth search for nearby sessions works through BlueZ.
- REAPER installed from Flathub is found, started and followed like any other.

The app has its own icon, rounded window corners and the Inter font, and the
packages carry AppStream metadata, so software centers show a proper entry. You need
glibc 2.35 or later (Ubuntu 22.04, Debian 12, Fedora 36 and newer) and REAPER for
Linux 7.12 or later.

### See edits before they land

When someone drags an item edge, a fade or its curve, a crossfade or the volume
line, you see the result on their items while they hold the mouse button. Razor
edits show while they are drawn and moved. When someone records, a box grows on each
track they record on, until the take arrives.

### Pings with a note

The ping button in the floating people list has a second option: type a few words,
press Enter, and they show with the ping for everyone.

### REAPER actions

ReaMesh adds actions to REAPER's Actions list, so you can put them on a key or a
toolbar: ping the edit cursor, follow the host, follow whoever pinged last, follow
the next person, stop following, jump to the latest ping, add a marker there, show or
hide the floating people list and the others' cursors, and open the ReaMesh app. On a
toolbar, the follow and show/hide buttons light up while they are on.

### A new installer for Windows

ReaMesh Setup replaces the old NSIS installer. It looks like the app: the ReaMesh R
fills up while it installs, and it says which version it installs, or from which
version to which it updates. You can pick the folder and whether you want a desktop
shortcut, and Setup closes a running ReaMesh by itself. If WebView2 is missing, it
offers to install it.

An update installs over the existing installation and keeps your settings. Removing
ReaMesh can also take the extension out of REAPER and delete your settings and
profile, if you tick those options.

### Other changes

- On macOS, the invite code can be shared through the share menu, AirDrop included.
  Cmd+C (Ctrl+C on Windows and Linux) copies it while you host.
- Sessions of hosts you joined before come first in the Lobby.
- When the last session couldn't be rejoined, the Lobby says whether it is open
  again, whether the host can't be reached right now, or whether it is gone.
- The join dialog says when the download would run through a relay and count toward
  its traffic.
- If you joined without plugins, the Session screen lets you join again with them.
- Leaving while files are still arriving asks first.
- The download screen dims the people who aren't sending you anything right now.
- People who share a name are numbered in the people lists.
- An edit that snaps back shows one notice at a time, and the first one explains the
  editing lock.
- When a session ends and your copy is only temporary, the floating people list
  offers Save as.
- Settings → Joined projects opens a copy in REAPER and shows when a saved copy was
  saved.
- Enter answers a dialog with its main button.
- On macOS, the Dock icon no longer bounces and gets no badge when someone joins.
- On Windows, a right-click on the title bar opens the window menu.
- On macOS, ReaMesh can be installed with Homebrew:
  `brew install --cask reamesh/tap/reamesh`.

### Fixes

- When a host quits or crashes, guests notice within seconds, and a stopped session
  leaves every Lobby at once instead of lingering.
- Guests keep trying to reach a host that dropped out, and waking from sleep or
  changing networks no longer counts as the host being gone.
- A REAPER that is just starting is found within seconds.
- Media whose file name differs only in upper and lower case from the file on disk
  is found.
- On Windows, finding nearby sessions over Bluetooth keeps working after a guest
  connects. A nearby host and a scanner no longer keep reading each other when the
  host's address changes.
- The others' cursors show the right shape on fade handles.
- Dependencies were updated past known security advisories.

**Full changelog**: [v1.3.0...v1.4.0](https://github.com/ReaMesh/ReaMesh/compare/v1.3.0...v1.4.0)

## 1.3.0

<sub>November 17, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.3.0-banner-dark.png">
  <img alt="ReaMesh 1.3: the ReaMesh window asking whether to join Nightfall, with three missing plugins listed first, how many tracks use each and where to get them, next to the session where Sam joined without plugins and shows as view only" src="proprietary/changelog/1.3.0-banner-light.png">
</picture>

ReaMesh 1.3 works with 1.2. Sessions can mix both versions, so there is no need for
everyone to update at the same time.

### Missing plugins, and where to get them

The join dialog now lists the plugins you don't have first, with how many tracks
use each one and a link to where you can get it. If you have a plugin, but in
another format than the project uses, the dialog says which format is needed and
which one you have. The plugins you already have are folded into one line.

The choice in the dialog is now called "With plugins" and "Without plugins". The
people list shows who joined without plugins, so the others know that person
only watches.

### Copied media gets its own folder

When you host, files the project uses from outside its folder are copied into
the project. They used to land next to the project file, so a project saved onto
the desktop filled the desktop. They now go into the media folder set in
REAPER's project settings, or into "Media" if none is set.

Settings → Copied media lets you choose a folder next to the project instead, or
name your own. Your own folder name can contain the project name, the author and
the date, for example "Nightfall Media" next to Nightfall.rpp. A file of the same
name that is already there is reused only when it is the same file.

Before you host a project saved straight onto the desktop, into Downloads,
Documents or your home folder, or into a folder with thousands of other files,
ReaMesh says so and offers to save it into a folder of its own first.

### Other changes

- Notices from a relay show as cards at the top of the Lobby. Each one can be
  closed, and a notice turns amber once its time window has begun.
- The line under the project you host says where others can see it: "Local
  network only", or the local network and the relays that list it.
- Settings → Help links to ReaMesh on GitHub. After a few sessions with others,
  the Lobby asks once for a star, and never again after a click either way.
- After an update on macOS, the app opens again in its place in the Dock instead
  of as a second icon.
- Acknowledgements fade in instead of appearing all at once after a pause.

### Fixes

- Hosting no longer fails when the project folder contains a subfolder that
  can't be read.
- The hint to restart REAPER after an update disappears as soon as REAPER has
  quit. Installing or removing the extension only asks for a restart while
  REAPER is running.
- Dependencies were updated past known security advisories.

## 1.2.0

<sub>November 5, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.2.0-banner-dark.png">
  <img alt="ReaMesh 1.2: a REAPER project with Lena's, Sam's and Alex's cursors shaped like the tools they are using, next to the session window, where Lena and Alex are connected via a relay and Sam directly" src="proprietary/changelog/1.2.0-banner-light.png">
</picture>

Everyone in a session needs ReaMesh 1.2. It can't join sessions hosted with 1.1,
and 1.1 can't join sessions hosted with 1.2. The Lobby greys out sessions from
another version and says who has to update.

### Work together over the internet

Until now, computers had to reach each other over a local network or a VPN. They
can now also connect across the internet through a relay: a small server you run
yourself, for your band, studio or circle of collaborators. There is no public
relay and no account.

Paste the relay's code in Settings → Relay. While you host, your invite code also
names the relay, so guests set nothing up. Computers connect directly whenever
their routers allow it and use the relay only when that fails. The people list
shows how each person is connected. The relay forwards encrypted traffic it can't
read, and a session reachable through a relay always has a secret: its password,
or for an open session a random secret inside the invite code.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.2.0-relay-dark.png">
  <img alt="Two ReaMesh windows. Lena's Lobby lists the sessions on Studio Relay, with a switch for whether her own session shows up there. Ben's session shows the invite code online via Studio Relay and how each guest is connected" src="proprietary/changelog/1.2.0-relay-light.png">
</picture>

A relay can also keep a session list, if its operator turns that on. Everyone with
a key then sees in the Lobby what the others host through it and joins with one
click. As a host you choose per relay whether your session shows up there.

### Run your own relay

The relay ships with this release for the first time: static builds for Linux on
x86_64 and aarch64, and a Docker image. On its first start it prints the relay code
to hand out. [The relay's README](https://github.com/ReaMesh/ReaMesh/tree/main/relay)
covers setup, including a small VPS or a Raspberry Pi at home.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.2.0-relay-server-dark.png">
  <img alt="A terminal with the ReaMesh R and the relay's start screen, then reamesh-relay status with this month's traffic and budget, the hosts online and the traffic per key" src="proprietary/changelog/1.2.0-relay-server-light.png">
</picture>

- `reamesh-relay status` shows the traffic, the budget and who is online.
- Each person can get their own key, with a last day, a limit on hosts and a monthly
  budget. Removing a key takes that person's access away within seconds.
- `notice set` sends a message to everyone using the relay, shown in the app.
- A running relay updates itself. It checks the signature of a new version and
  restarts into it only while nothing is being relayed.

### See what the others are doing

A person's cursor in the arrange view now takes the shape of the tool they are using:
trimming an item edge, dragging a fade, adjusting a crossfade, slip editing or
making a razor edit. The shapes morph into each other as they move.

<img alt="Close-up of the arrange view: Lena's cursor between two items, Alex's on a fade and Sam's as a razor, each in their own color with a name tag" src="proprietary/changelog/1.2.0-tool-cursors.png">

### Keep your copy

When a session ends, your copy of the project is saved with everything you worked on.
The Lobby shows the last session with a way back in, and you can save the copy to a
folder of your choice. Settings → Joined projects shows how many days each copy has
left and lets you keep one for good.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.2.0-copies-dark.png">
  <img alt="The Lobby with the last session and a Save as button for your copy, next to the Joined projects list with the days each copy has left" src="proprietary/changelog/1.2.0-copies-light.png">
</picture>

A saved or kept copy stays linked to its project. Joining that project again updates
the copy in its own folder and keeps the project file it replaces. If you changed the
copy yourself, ReaMesh asks first. After a save as, an open tab moves over to the new
folder when that is safe.

### Other changes

- In the floating people list, one click on the eye follows a person, and Ping sends
  right away. Pings appear below the list, and the notice that someone is editing
  also shows when the list is collapsed.
- The people lists show a track's name. A new setting switches back to numbers only.
- When a session ends on its own, the floating list stays up and says why.
- Items whose media never arrived are reported in the floating list, with a retry.
- The Lobby shows each session's project size, and the password field opens when you
  click Join. An empty list offers the Bluetooth search.
- An untitled project can be saved and hosted in one click.
- A join that won't fit on the disk is refused before it starts.
- A new hosting run shows up in the Lobby at once.
- Hosting and joining no longer fail on an iPhone hotspot on macOS.
- Tooltips, buttons, dialogs and screen changes have new, calmer animations, and
  Settings keeps its scroll position.
- On Windows, the window can no longer be maximized.

### Security

- Lobby announcements stay on the local network and never cross a relay.
- The number of connections is limited in total, per person and per address.
- Opening a relay link only asks whether to add it. Nothing is contacted before you
  agree.
- Resetting your network identity now asks first, since others stop recognizing you.
- Dependencies were updated past known security advisories.

### Good to know

Relays built from source before this release don't update themselves. Install this
version once, and they keep themselves up to date from then on.

## 1.1.0

<sub>October 21, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.1.0-banner-dark.png">
  <img alt="ReaMesh 1.1: a REAPER arrange view with Lena's, Sam's and Alex's cursors, a dashed outline where Sam's item will land, and items outlined in the color of the person editing them" src="proprietary/changelog/1.1.0-banner-light.png">
</picture>

Everyone in a session needs ReaMesh 1.1. It can't join sessions hosted with 1.0,
and 1.0 can't join sessions hosted with 1.1. The Lobby greys out sessions from
another version and says who has to update.

### See where the others are working

You now see the other people's mouse pointers inside REAPER's arrange view, with
their name and color. A pointer fades out when its owner switches to an FX
window, the mixer or the MIDI editor, and comes back when they return to the
arrange.

<img alt="Lena's cursor with her name tag over a MIDI item, and an audio item dimmed and outlined because someone else is editing it" src="proprietary/changelog/1.1.0-cursors.png">

Items someone else is editing are dimmed and outlined in that person's color.
When someone drags items, you see a dashed outline of where they will land.
Volume, pan, width and the plug-in parameter someone is turning update live while
they hold the mouse button, not only after they let go.

If you follow someone, their pointer is highlighted and your view keeps up with
the items they drag. If you edit an item that someone else is already working on,
your change snaps back right away.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.1.0-editing-outline-dark.png">
  <img alt="Ben's and Lena's REAPER windows side by side: Lena's cursor and a pink outline on the item she is editing appear on Ben's screen, with a notice that Lena is editing Lead Vox" src="proprietary/changelog/1.1.0-editing-outline-light.png">
</picture>

Two new settings let you hide the others' pointers or stop sharing your own.

### Find sessions over Bluetooth

Some networks, guest Wi-Fi for example, block the discovery ReaMesh uses to list
sessions in the Lobby. The app can now use Bluetooth to find hosts nearby, on
macOS and Windows. It stays off until you turn it on: the Lobby asks once, and the
switch is in Settings. Bluetooth only carries the host's network address. The
session itself still runs over the network, so both computers need to reach each
other there.

### Other changes

- Marker and region ruler lanes are synced on REAPER 7.72 and later.
- Edits in large projects go out faster, and big updates are compressed.
- Settings has a new Joined projects list with the copies of projects you joined,
  their size and when you last used them. You can open a copy's folder or move it
  to the Trash (Recycle Bin on Windows). Unused copies are now kept for 7 days
  instead of 3.
- On macOS, Settings opens in its own window and has the same options as on
  Windows.
- Guests who can only reach each other through the host, for example after joining
  by invite link, now see each other in the session.
- Hosting again no longer leaves an old second entry in other people's Lobby.
- On first setup the extension is installed when you click Install, so the setup
  screen can tell you to restart REAPER.

### Security

- When a session has a passphrase, the host now has to prove it knows the
  passphrase before you download anything. A copied session with the same name can
  no longer pick up a working key from people who type the passphrase into it.
- The connection between the app and REAPER needs a key that changes every time
  REAPER starts, so other programs on your computer can't control ReaMesh.
- Invite links ignore local-only addresses and wait until you click Join.
- Incoming changes are checked before they reach REAPER, and media paths that
  point outside the project folder are refused.

### Good to know

On macOS, the system may ask for Bluetooth permission again after this update.

**Full changelog**: [v1.0.0...v1.1.0](https://github.com/ReaMesh/ReaMesh/compare/v1.0.0...v1.1.0)

## 1.0.0

<sub>October 15, 2026</sub>

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.0.0-banner-dark.png">
  <img alt="ReaMesh 1.0: a REAPER project during playback with the floating people list showing who is on which track, and an item in grey because someone else is editing it" src="proprietary/changelog/1.0.0-banner-light.png">
</picture>

The first release. ReaMesh lets several people work on one REAPER project at the
same time, each in their own REAPER, on macOS and Windows. There is no account and
no server: computers connect directly over a local network or VPN.

### Host and join

One person hosts their open project, and the others get a local copy and work on
it live.

- Sessions on your network show up in the Lobby by themselves. For a VPN, or a
  network where discovery doesn't work, send an invite link: clicking it opens
  ReaMesh on the join screen. It works as long as both computers can reach each
  other directly.
- Before you join, you see who is hosting, how big the project is and which of its
  plug-ins you are missing. If you don't have them, you can join without effects in
  view-only mode.
- Only the files the project uses are shared: the project file, its media, files
  that plug-in state points to, and sub-projects. Everything else in the folder
  stays private.
- Downloads come from everyone in the session, and files you already have are
  skipped. Large projects open right away with placeholder items while the media
  keeps coming in. You can look around, and editing unlocks when loading is done.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.0.0-joining-dark.png">
  <img alt="The ReaMesh app: sessions on the network, the check before joining with host, size and plug-ins, the project download, and the session with its people and invite code" src="proprietary/changelog/1.0.0-joining-light.png">
</picture>

### What stays in sync

Edits reach the others in about a second.

| Part of the project | Shared edits |
| --- | --- |
| Tracks | Add, remove, reorder, names, volume, pan, colors, folders and lane settings |
| Audio and MIDI items | Move, split, trim, fades, takes, take FX and MIDI content |
| Effects and automation | Track FX, input FX, plug-in state and track envelopes |
| Routing and groups | Sends, receives, send envelopes and group/VCA assignments |
| Project settings | Tempo, time signatures, markers, regions, notes, title, author and timebase |
| Media files | New recordings and imported files transfer in the background |

Track mute, solo, record arm, monitoring and window layout stay yours. The master
track, hardware outputs, pooled automation items, marker ruler lanes and project
extension state aren't synced.

### Work on the same project without conflicts

Whoever edits something first holds it until two seconds after their last change.
If someone else changes it in that time, their edit snaps back and they see who is
working on it. This applies to the host as well. Items others are editing turn grey
on your screen.

Other people's edits don't add undo points, so Ctrl+Z (Cmd+Z on macOS) starts with
your own work. REAPER's undo restores whole snapshots though, so undoing an earlier
action can roll back changes you received, and that rollback syncs too.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="proprietary/changelog/1.0.0-editing-lock-dark.png">
  <img alt="Ben's and Lena's REAPER windows side by side: the item Lena is editing is grey on Ben's screen, with a notice that Lena is editing Lead Vox" src="proprietary/changelog/1.0.0-editing-lock-light.png">
</picture>

### See who is there

- A small floating list over REAPER shows who is connected and which track they
  are on.
- Follow someone to keep up with their playback, selected track, view, item
  selection and open effect window.
- Ping a spot on the timeline. Everyone can jump to it or turn it into a marker.
- Hosts can remove a guest, or block their device for 30 minutes.
- If the host's computer drops out, guests reconnect on their own when the session
  comes back.

### Private by choice

- Add a passphrase to a session and only people who know it can download, edit or
  appear in the session. Session messages are then encrypted too. Session names stay
  visible on the network, and open sessions don't have this extra encryption.
- Only join people you trust: a shared project can load plug-ins on your computer.
  ReaMesh asks before you join, and checks the downloaded project for plug-ins the
  host didn't list before opening it.

### The ReaMesh app

- The app installs the REAPER extension for you. You need REAPER 7.12 or later.
- macOS 11 or later (Apple silicon and Intel) and 64-bit Windows.
- English and German.
- Updates download in the background and install when you restart the app, from the
  Stable or Beta channel.

<sub>Backgrounds by Pawel Czerwinski and Andrew Kliatskyi on Unsplash.</sub>
