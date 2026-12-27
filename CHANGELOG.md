# Changelog

What changed in each version of XZ Mods for the XDJ-XZ, newest first. XZ Mods is independent and experimental:
test each build with your own tracks before a set, and keep a known working USB.

## Unreleased

- Four-stem sets: VOCALS, HARMONICS, BASS and DRUMS, lossless, each with its own level, on all four decks. A set takes about half the space of a three-stem set the app makes. For now a command in the source code prepares them (`python -m builder.raw4`). OverCue sets play as before.
- MODERN, 4 DECKS: the four waveforms stand directly on top of each other, and the stems of the deck you choose are large sliders in one panel below them. Dots beside each waveform show every deck's stems.
- MODERN shows the STEMS waveform on decks 3 and 4 too.

## 0.8.0 - 2026-12-15

One MODS menu for both play screens.

- Switch between CLASSIC and MODERN without having to find the controls again. UTILITY sits at the top of the same rail in both interfaces. Hold MENU in CLASSIC for the original player settings.
- To see CPU, RAM and temperature in the CLASSIC top bar, open SCREEN, then SYSTEM READOUT. The readout starts off.
- Assign MODS OFF to the button above LINK or its SHIFT combination to hide the mods for this session. Use the same combination to bring them back. The default button assignments stay the same.
- MODERN shows album covers in track lists, INFO and deck headers. Choose ALBUM ARTWORK under DISPLAY (LCD) in UTILITY to hide them.
- USB apps can draw on the jog displays while in the foreground. The player takes the displays back when the app closes.
- The desktop app and its manual now support Hebrew. The player keeps its existing language options.
- Preview the files to remove before uninstalling XZ Mods from a USB. You can also uninstall the desktop app on Windows and macOS.
- Smaller downloads leave the source archives out of the desktop installer. The matching source files and checksums are available with the release.
- Experimental. For the XDJ-XZ on firmware 1.26 only.
- Update the app and use it to update your mod USB. Restart the player with that USB to load the new menu. Keep a working spare and test with your music before a set.

## 0.7.2 - 2026-12-13

Preparing stems works again, and a retagged track gets its stems back.

- Preparing stems on the Stems page works again. In 0.7.0 and 0.7.1 every selected track stopped with an error as soon as its stems were written to the USB ("Job.progress() got multiple values for keyword argument 'eta_seconds'"), so no stems reached the USB.
- A track whose tags were changed after its stems were prepared gets its stems back. Changing a tag changes the file but not its audio, and the player then refused the stems ("Overcue stems do not match this source file"); preparing them again did not help. Preparing the track again now updates the USB, and stems that come out the same are kept.
- Experimental. For the XDJ-XZ on version 1.26 only.
- Both fixes are in the app, so updating the app is enough for them. The mods the stick loads work as in 0.7.1.
- For a retagged track the player already refuses: prepare its stems again with this version.
- Everything else is as in 0.7.1.

## 0.7.1 - 2026-12-10

Decks 3 and 4 hold the beat with MASTER TEMPO on and leave loops without a skip.

- Decks 3 and 4 keep a steady beat with MASTER TEMPO (key lock) on. Before, drum hits wandered up to 58 ms from where the tempo puts them and back, by a different amount from one beat to the next, so the track seemed to speed up and slow down. On the XZ at +6% and -6% the hits now land within 3 ms of their place (before, typically 14 ms).
- Decks 3 and 4 with MASTER TEMPO on: setting, moving and leaving a loop keeps the audio continuous. Before, each of these could skip up to 12 ms.
- Decks 3 and 4: leaving a loop with RELOOP/EXIT or the beat loop pad plays straight on from the loop's end. Before, the audio after the exit came up to 15 ms early, by a different amount each time; on the XZ, 6 of 8 exits were exact to within half a millisecond. An exit pressed in the last few hundredths of a second before the loop goes round still lands within about 10 ms.
- Experimental. For the XDJ-XZ on version 1.26 only.
- Update every XZ Mods stick after updating the app: plug it in and choose Back up and update loader on the USB page. These fixes are in the mods the stick loads, so they need the updated stick.
- Everything else is as in 0.7.0.

## 0.7.0 - 2026-12-09

Big rekordbox libraries open in MODERN in seconds, decks 3 and 4 loop, slip, quantize and sync as the player does, MODERN finds every USB drive, MY TAG filter, other players can browse the XZ's USB again, and live stems from a computer (experimental).

- MODERN reads both libraries rekordbox can export to a USB, the Device Library and Device Library Plus, and lists each track once. On a USB whose Device Library holds 1,559 tracks and whose Device Library Plus holds 9,290, MODERN listed 1,559 before and lists 9,290 now. A USB with only Device Library Plus opens in BROWSE too, where before it read as a USB without a library. Tracks only in Device Library Plus load on decks 1 and 2 too, with their beat grid, waveform, hot cues and key: on that USB, decks 1 and 2 refused all 7,731 of them before; now 26 of 26 loads of MP3 and FLAC tracks only in Device Library Plus took 1.3 to 3.3 seconds (the Device Library's own tracks 2.1 to 2.8), played, synced, looped on whole beats and called their hot cues. Such a track is not added to the USB's HISTORY or TAG LIST, and its rating cannot be changed on the XZ.
- The app's Stems page lists and prepares tracks that only Device Library Plus holds on the USB, and live stems find them too. Before, the app read only the Device Library and showed none of them.
- MODERN's FILTER panel filters by MY TAG: tick the tags you gave tracks in your DJ software, then ALL TAGS (tracks with every tag) or ANY TAG (tracks with at least one). TRACK FILTER works as on the player: press it to turn the filter on or off, hold it for a second for the conditions. The conditions are kept for each USB.
- Live stems from a computer (experimental, on by default; switch them off in MODS > STEMS > LIVE STEMS). A track without prepared stems on the USB gets stems from OverCue Desktop's Live Stems or from the XZ Mods app on the same Pro DJ Link network, on deck 1 or 2, whenever one of them is on the network; without one, nothing changes on the XZ. With OverCue Desktop, both decks asking at once got their stems in 10 of 10 tests, listed 3 to 13 seconds after the ask. The deck plays the normal track until the stems are in memory; stems never play from the network.
- Live stems on two decks at once: the deck you hear (playing, with its channel on air) now gets its stems first, and the other deck's stems wait until the first deck is well ahead. In a test with OverCue Desktop and two tracks started together, the deck on air had its stems 58 to 60 seconds after PLAY instead of 225 to 277, and after swapping the faders the newly audible deck played the full track over its muted stems for 13 to 16 seconds instead of 44 to 47. A waiting deck shows WAITING FOR DECK 1 (or 2) on PLAY, and stem buttons are dimmed while the stems cannot act yet.
- Live stem waveforms draw as the stems arrive, starting at the playhead and filling outward in both directions. Sections that are ready draw in STEMS colours while the rest stays in 3BAND until analyzed, and the placeholder notice clears as soon as the first stem blocks appear. Before, a track had to finish arriving before any stem waveform appeared; on the XZ, the first stem blocks now appear about 4 seconds after stems become usable, with STEMS waveforms drawing at 15% built.
- Big rekordbox libraries open in MODERN in seconds. A 19,500-track library had not finished opening after 10 minutes on the XZ and now opens in about 8 seconds; 40,000 tracks in about 17 seconds. Lists, search and playlists of such a library build from what the open already read: on a computer, the first track list of 19,500 tracks took 236 seconds before and under a quarter of a second now (GitHub #8).
- While one USB's library opens, the other USB can be browsed and loaded from, and pulling out or putting in a stick is noticed within a second. Before, the other USB read NOT CONNECTED until the open had finished, and a stick change went unnoticed meanwhile (GitHub #8).
- Tracks without an artist, album or genre show none in MODERN's lists, INFO and deck panels. Before, they showed the title of the library's first track (all 47 such tracks on one 1,559-track USB) (GitHub #8).
- Repair library in the app no longer calls a healthy library damaged. A healthy 1,559-track USB was reported as not repairable ("Database row points outside its heap"); it now reads healthy. Nothing was ever written on that verdict (GitHub #8).
- Scrolling waveforms on PLAY stay smooth at the screen's full 61.5 Hz refresh rate without brief pauses. A crystal-locked VSYNC flywheel now bridges intermittent kernel VSYNC interrupt misses inside vertical blanking, and UI status refreshes gather data outside the screen lock: in our two-deck live-stems and browsing tests, frame pauses of 30 ms or more dropped from 48.8 a minute to 0.3 to 0.7 a minute, uncopied frame drops fell from 211 to 0, and UI lock holds over 4 ms fell from 37.3 a minute (up to 33 ms) to 0, with zero torn lane refreshes.
- Decks 3 and 4: loading a track onto deck 3 or 4 while other decks play no longer causes load-time audio dropouts. Track opening, parsing, and MP3 decode cache pre-faulting now run off the real-time audio workers on a background loader thread: across 15-minute four-deck soaks, real-time worker minor page faults during loads fell by 99% (129 before, 0 to 1 per run after) and peak synchronous load stalls dropped from 293 ms to under 11 ms.
- Decks 3 and 4: VINYL SPEED ADJUST now matches the player's own touch brake and release start ramps (up to 5.5 seconds across the full knob curve) and follows live UTILITY > VINYL SPEED ADJUST mode changes (TOUCH & RELEASE, TOUCH, and RELEASE) for PLAY, PAUSE, and platter touch and release.
- Decks 3 and 4: MP3 files tagged with lowercase Lame3.100 encoder headers now align to the same beat-grid timeline as decks 1 and 2 (correcting a 25 ms early offset to 0.0 ms on hardware). MODERN's rekordbox database parser also handles third-party exporter edge cases (high-byte Latin-1 strings, odd UTF-16 lengths, ratings over 5, and alternate track subtypes) without dropping pages.
- Reloading a track whose live stems are already cached on the server now brings the stems back within a second, even while the other deck is separating a new track, instead of waiting behind it. Removing repeated USB track hashing during live-stem loads also cut alignment start times across 15-minute two-deck soaks from 36 to 43 seconds median to 24 seconds, with reloads starting from 0.0 seconds in 3 of 4 repeats (was 40 to 47 seconds).
- Longer tracks keep their full live stems in memory without unnecessary refusals. The memory budget now counts a conservative share of clean, unmapped USB file cache while keeping its 64 MB safety reserve intact: in our two-deck 96 kHz test, a 6:47 track now holds all 35 of 35 segments with 0 memory refusals (before, it was refused and capped at 21 to 26 segments). Live stems also build up to 30 seconds ahead of the playhead across segments before filling behind it.
- Prepared stems work with MASTER TEMPO (key lock) on. Before, a deck playing with MASTER TEMPO on never lined its stems up with the track, so it played its full mix and the stem controls did nothing on it. On the XZ, both decks lined up with MASTER TEMPO on and with it off, within 0.05 ms of each other.
- Stem levels set on a paused deck with prepared stems hold from the first beat after PLAY: an incoming track cued with its drums or vocals off starts without them. Before, the deck played its full mix for the first 0.4 to 5 seconds after PLAY, until its own audio had lined the stems up. A paused deck now lines its stems up from the track file while it waits, and PLAY a second after moving the cue keeps the stems with no blocks played without them in 5 of 5 alternating fresh loads (before, about 0.7 seconds of the full mix).
- A deck with prepared stems that has just started playing keeps its stems while you load a track on the other deck. Before, its stems could run out during the other deck's load and it played its full mix: in our test, 8.3 seconds with its drums off. Now there is no gap, and the other deck loads as fast as before.
- Two devices reading the XZ's USB over Pro DJ Link at the same time (other players, rekordbox, a stems computer) no longer stop the XZ's player. Before, two readers stopped it within 9 to 41 seconds; with the fix two readers ran 10 of 10 five-minute tests and three readers 3 of 3.
- A stems computer reading tracks from the XZ while a deck plays no longer has its reads refused halfway (about 7 refusals a minute before, none after). OverCue Desktop's requests while decks played went from 0 of 6 to 20 of 20.
- MODERN finds every USB drive the player itself mounts: portable SSDs and hard drives, sticks behind a hub or card reader, and drives with two partitions. Before, MODERN missed 7 of 12 such layouts that CLASSIC read.
- MODERN reads the whole rekordbox library. Before, part of the library was skipped: on one 1559-track USB, 848 tracks showed no artwork, 168 no album and 441 no genre in MODERN. Now none are missing.
- Very large libraries open in MODERN. With 60,000 tracks, 8 of 9 lists stayed at LIST NOT READ YET; now every list opens.
- A USB without a rekordbox library opens in MODERN's BROWSE, listed by folder: its SOURCE tile reads READY BY FOLDER, BROWSE opens on FOLDER, TRACK lists every music file by name, and the files load on decks 1 to 4 (Apple Lossless and video files do not play, as in CLASSIC). A file your DJ software analysed on that USB brings its beat grid and waveform. A USB whose library MODERN cannot read is listed the same way (LIBRARY NOT READ) instead of only opening in the CLASSIC browser. MENU > CLASSIC BROWSER opens the stick in the XZ's own browser, for TAG LIST and tags. On a USB with 12,078 music files in 2,054 folders, its top folders listed within a tenth of a second and the whole USB in 6 to 24 seconds; MP3, FLAC and WAV files loaded on decks 1 and 2 in 0.9 to 3.6 seconds and played. A LOAD of such a file to deck 1 or 2 always loads it, or says DECK 1 (or 2) DID NOT LOAD THE TRACK within 5 seconds; before, a LOAD pressed while another file was being read for the other deck or the highlighted row could wait for ever without a word.
- MODERN's SOURCE screen says where a tile opens with the name the XZ gives its other interface: CLASSIC BROWSER on the tile, and OPENS IN THE CLASSIC BROWSER when it is highlighted, for LINK, REKORDBOX and a USB MODERN cannot list. Your interface stays MODERN and comes back when you leave that browser. Before, it said DECK'S OWN SCREEN, which read like a screen belonging to one deck.
- On MODERN's SOURCE screen, pushing the encoder on a USB tile for a stick MODERN cannot list (CAN'T READ) opens that stick in the CLASSIC browser, as pressing its USB key again does. Before, the push only showed the play screen for a moment and MODERN came back; a touch there now says to push the encoder, as on LINK.
- The desktop app's setup names the two screens as the XZ does, MODERN and CLASSIC, and says CLASSIC is the XZ's normal screen with MODS added. Before, it offered a New interface or a Standard XDJ-XZ interface that kept "the deck's own screen".
- Loading a track to deck 2 from MODERN while deck 1 plays loads it paused at the start, as the player's own LOAD does. Before, it started playing at deck 1's position (3 of 3 tests).
- Pressing LOAD twice in MODERN makes Instant Doubles: the deck takes the other deck's track at its position, as on the player.
- TRACK SEARCH (and holding it with the jog) on decks 1 and 2 moves through the MODERN list the track came from. Before, it did nothing after a MODERN load (0 of 4 tests; 4 of 4 now).
- NEEDLE SEARCH on the waveform overview works on decks 1 and 2 in MODERN, with NEEDLE LOCK as on the player (8 of 8 cases match the player; before 2 of 8).
- TAG TRACK: a press adds a track to the TAG LIST and only holding the button removes it, as on the player. Before, a press on a listed track removed it.
- A track turns green (played) after about a minute of play, as on the player, not as soon as it loads.
- ON AIR shows on decks 1 and 2 in MODERN, following UTILITY > ON AIR DISPLAY.
- Decks 3 and 4: holding LOOP IN for a second keeps playing into its 4-beat loop instead of jumping back about 2 beats.
- Decks 3 and 4: with SLIP on, leaving a loop and releasing a scratch go back to where the track would have been (was up to 6.8 seconds behind); Slip Scratch Play works.
- Decks 3 and 4: REVERSE with QUANTIZE on turns on the next beat (was up to 180 ms off the beat).
- Decks 3 and 4: 4/8 BEAT on a paused loop halves or doubles the loop instead of calling a memory point.
- Decks 3 and 4: a needle search while the platter is held keeps the deck held until you let go (it started playing at once).
- Decks 3 and 4: in HOT CUE CALL the stored pads flash, as on the player.
- Decks 3 and 4: SHIFT with TRACK SEARCH followed by SHIFT no longer switches the side to deck 3 or 4 by mistake.
- Decks 3 and 4: beat jumps land on time. Before, every jump landed about 43 ms late; now within 5 ms.
- Decks 3 and 4: nudging the jog forward while the deck plays in reverse slows it down, as on the player (it sped it up).
- Other players on Pro DJ Link (CDJs, XDJs) can browse the XZ's USB again. Since the XZ Mods loader restarts the player at start-up, the XZ's track database stayed registered on a port where nothing answered, so other players froze on the device menu. The loader now clears that registration before it starts the player; on the XZ the database answered again within 1.5 seconds (GitHub #6).
- With the XZ Mods stick in USB 1 and another stick in USB 2 at power-on, USB 2 no longer stays unusable until you pull it out and put it back. The loader no longer sends the player a second, garbled mount notice for a stick that mounts late (GitHub #6).
- Decks 3 and 4 follow the TEMPO slider in exactly the player's own steps. Before, about half of the slider positions were one step off, so decks 3 and 4 drifted against decks 1 and 2 at the same displayed tempo, by up to 0.05% at +-10% (GitHub #5).
- Decks 3 and 4 use the player's own jog scale: one platter turn moves the same amount of audio as on decks 1 and 2 (was 1.8% less), so backspins and scratches travel as far (GitHub #5).
- Nudging the outer jog on decks 3 and 4 bends the speed as the player does on decks 1 and 2: nothing for a very slow touch, and at most 42%. Before, a normal nudge bent about twice as much (GitHub #5).
- In MODERN, the BEAT FX readout shows REVERB and PITCH values within -100 to 100, as CLASSIC does.
- In MODERN, the stem pads keep their stem colours. Before, a pad showed the player's own colour for an instant whenever the XZ was busy updating its own screen data, which in a four-deck test happened about 800 times a minute across the pads; now never.
- On the play screen, a picture that is finished late is shown whole one refresh later instead of being copied in while the screen is already being drawn. That copy could show one deck's waveform a frame behind the other for one refresh; in our tests it happened about once every few minutes before and not at all with the fix.
- Write to USB in the app no longer fails with a certificate error (CERTIFICATE_VERIFY_FAILED) on computers that lack the certificates the firmware download needs. The app now checks downloads with the computer's own certificate check and with certificates it brings along. If a download still fails, it says which file to save from the browser and where (GitHub #7).
- Writing a USB no longer stops when the app cannot use its private storage (seen on a Mac). The loader is written; only the report identity is left out (GitHub #4).
- While stems are written to the USB, the app shows how far it is: megabytes written, percent and time left.
- A stem file the app cannot read, such as M4A (AAC or Apple Lossless), is refused by name with what to do instead (export WAV, AIFF, FLAC, OGG or MP3), also inside a ZIP. Before, it ended in a decoder error (GitHub #1).
- The app's two helper programs carry a version and publisher record, which removes the static reasons antivirus scanners had to flag them (GitHub #2).
- XZ Mods' own network ports moved out of the Pro DJ Link range (the XZ Screen and status service now use TCP 46710, discovery UDP 46706). The app still finds XZs on older versions.
- Experimental. For the XDJ-XZ on version 1.26 only.
- Update every XZ Mods stick after updating the app: plug it in and choose Back up and update loader on the USB page. The Pro DJ Link and USB 2 fixes are in the loader, so they need the updated stick, and they take effect from the next power-on.
- Live stems are experimental and on by default: they act only while a computer serves live stems on the network, and MODS > STEMS > LIVE STEMS switches them off. Avoid loading tracks from the XZ's USB on two other linked devices at the very same moment.

## 0.6.0 - 2026-11-17

Steadier four-deck audio, stems held in memory and ready in seconds, and beat-locked SYNC on decks 3 and 4.

- Stems are held in memory. Decks 1 and 2 keep the whole track's stems in memory and no longer read them from the USB while they play.
- Tracks with stems load in about 3 to 5 seconds (was 13 to 24), about the same as with stems off. 44.1 kHz stems are usable about 15 seconds after loading with two decks playing, about 21 seconds with four (was 46 seconds to almost 5 minutes).
- 44.1 kHz stems are the recommended kind. The XZ plays at 44.1 kHz, and 96 kHz stems cost it about six times as much processor time to prepare. In OverCue Desktop, choose the 44.1 kHz stem setting. 96 kHz stems still play.
- The XZ Mods app makes 44.1 kHz stems by default. They take about 30% less space. For a USB you also use on players running OverCue, choose Change next to Stems for on the Stems page and pick XDJ-XZ and OverCue players. Prepare again removes a track's old stems once the new ones pass their check.
- Recording tracklist (off by default): turn on MODS > PLAY > RECORDING TRACKLIST. When a recording ends, a text file beside it lists the tracks that were on air with their times, plus a cue sheet. Nothing is written while it records. It is also written when you end a recording with USB STOP.
- While MASTER REC records, the screen shows a red dot and the recording time.
- In MODERN, LOOP IN / OUT adjust is shown on all four decks: the edge you move turns yellow, with its time beside it.
- In the four-deck view (MODERN), each deck shows a small picture of the XZ's two jog wheels. White: this side is on this deck now. Grey: this deck's side is on its other deck. Dotted: the other side.
- With four decks, the strip at the bottom of BROWSE, INFO and UTILITY shows the title of the track on each deck (MODERN).
- In MODERN, the highlight (the cursor row, the deck in focus, lit controls) is a deeper blue, so white lettering on it is easier to read.
- PRO DJ LINK DECKS 3/4 (MODS > CONNECT > NETWORK, experimental, off by default) shows decks 3 and 4 on the network as players 3 and 4. Handing the tempo master to or from another player is not supported yet.
- ABLETON LINK (MODS > CONNECT > NETWORK, experimental, off by default) sends the XZ's master tempo and beat to an Ableton Link session. It only sends; the XZ does not follow the session.
- LINK on the MODERN play screen: in the top bar, left of the BEAT FX readout, one touch switches ABLETON LINK on or off (experimental), and the number beside it is how many other apps are in the Link session. The SINGLE / CONTINUE, A. HOT CUE and A. CUE lamps beside it are smaller, so the BEAT FX readout keeps its effect time.
- Four decks over the loopback cable (experimental) in MODERN: when you plug the cable in, the play screen switches to 4 DECKS in mixer order (3 1 2 4) by itself and the DECK VIEW picker opens for a few seconds. When you pull it, the play screen goes back to 2 DECKS after about a second and a half, and a side on deck 3 or 4 goes back to deck 1 or 2.
- The desktop app has a new look: the sections run down the left side, in black and grey, with yellow only on the logo and the main button.
- The XZ Mods mark has a yellow XZ on the XZ's start-up screen, its ABOUT page and the empty-deck banner. On an empty MODERN play screen it is small and grey.
- Decks 3 and 4 no longer go silent for about a quarter of a second every 30 seconds. This was in every published beta.
- Decks 3 and 4 no longer lose audio in small gaps while stems are being prepared, and no longer stall while other decks load.
- Loading all four decks within a few seconds no longer leaves gaps on deck 3 or 4: 0 of 6 tests had a gap (before, every test had gaps of 4 to 43 ms each). A deck 3 or 4 track is copied to memory as soon as it is loaded, and the deck no longer waits on the USB stick while other decks load.
- The deck 3 and 4 audio link no longer drops (ROUTE LOST) during four-deck play.
- The XZ no longer freezes about 15 minutes after start or when you swap sticks.
- The screen no longer stutters: no missed refreshes in a 20-minute four-deck run (was about 16 every 30 seconds, with hitches up to 0.4 seconds).
- No more memory leak. After some hours the XZ could lose about 500 MB. This was also in Beta.2.
- Long soak: about an hour with four decks playing while decks 1 and 2 loaded new stem tracks every few minutes, 12 rounds in all. No audio gap on deck 3 or 4 in any round.
- Stem tracks load reliably. Before, stems could fail to load, or the player could quit, once one stem track was loaded.
- Stem mute and solo act at once (were up to 2 seconds late, with silence in between). Beat jumps and loops with stems are smoother.
- SYNC on decks 3 and 4 locks to the beat: in 54 of 54 checks within 1.6 ms of the master, typically within 0.4 ms. Before, their beat grid did not load. Speed corrections while synced are much smaller.
- SYNC works across all four decks. Deck 3 or 4 following a master on deck 1 or 2 locked in 39 of 40 readings, typically within 0.5 ms. Following the other of the two through tempo changes it locked in 74 of 77, and locked again within 0.8 seconds of each change. Decks 1 and 2 follow deck 3 or 4 as master to within 0.5 % without the out-of-sync warning. The screen, the audio and Pro DJ Link always name the same master deck.
- With deck 3 or 4 as master, SYNC on deck 1 or 2 now lines the deck up on the master's beat. Before, it matched only the tempo, however often you pressed SYNC.
- In MODERN, USB 1, USB 2 and LINK no longer leave a CLASSIC screen up. USB 1 and USB 2 open that stick's BROWSE, or SOURCE when that slot has no stick to browse, also from a stock screen. LINK shows SOURCE with LINK highlighted; press LINK again for the stock LINK screen.
- On decks 3 and 4, hot cues load and saving cues works.
- LOOP IN / OUT adjust on decks 3 and 4: the loop keeps playing while you turn the jog. Before, every jog tick restarted it. Not yet confirmed by ear on the XZ.
- LOAD right after you insert a stick works. The stock player refuses loads for about 30 seconds after a stick goes in; XZ Mods now repeats the load until it lands.
- USB STOP leaves the stick clean with everything loaded, also while recording. A deck 3 or 4 track fully in RAM keeps playing; one still read from that stick stops. Stems whose whole track is in memory keep working; others end and the deck plays the normal track.
- In MODERN, the LOAD menu loads only the deck you highlighted. With four decks in mixer order its rows read DECK 3, 1, 2, 4, like the lanes. With the menu open, a LOAD key first moves the highlight to its deck; a second press loads. Before, it could replace a playing track.
- LOAD LOCK protects decks 3 and 4: a playing deck 3 or 4 takes no new track while LOAD LOCK is on.
- The tempo readout fits its box. Values like +16.00 % no longer run into the BPM box, and WIDE shows one decimal (-100.0).
- Recordings made with XZ Mods running were checked and are clean.
- XZ Mods 0.6.0 is a full release, not a beta. The app no longer shows Beta, and from now on it offers you full releases only.
- 0.6.0 is also out for Mac, added on 20 November 2026: DMGs for Apple Silicon and Intel on macOS 14 or later. Macs on 0.2.1 or the Mac beta update from inside the app. Stem generation runs on Apple Silicon; an Intel Mac imports stems prepared elsewhere. The Mac app is not notarized by Apple, so macOS may ask you to approve its first launch.
- Games are off unless you install them. They no longer start with the player. Add them to a USB from the app under Tools > Game downloads.
- The app's USB setup no longer adds the free games by itself. To add them, choose Add free games in its review step.
- No notice covers the waveforms any more. Notices that only repeat what the screen already shows, such as a new master deck or a loop being set, are no longer shown. The others appear in the top bar for a few seconds, in place of the BEAT FX readout (MODERN) or METRICS (CLASSIC). When NEEDLE LOCK refuses a touch, its mark on the deck lights instead.
- The Manual in the app covers the new screens and settings: four decks, stems in memory, the REC mark and recording tracklist, PRO DJ LINK and ABLETON LINK, LOAD LOCK and the top bar's LINK and notices.
- Ableton Link support uses the official Ableton Link library, which is licensed under the GNU General Public License version 2 or later. It runs as a separate helper program (xz-link-peer). Its complete source code is attached to this release as xz-link-peer-source.tar.gz (sha256 13f3fb66930a3ce4f09c99f7f40a107d6d872377c74c63476fcce7d9bc2e74a5) and included with the app's license notices; the license texts are in the app (About > Open license notices) and on the USB stick (licenses/xz-link-peer/).
- Experimental. For the XDJ-XZ on version 1.26 only.
- Update every XZ Mods stick after updating the app: plug it in and choose Back up and update loader on the USB page. A stick with an older beta switches the XZ back to that beta when you insert it.
- To get 44.1 kHz stems, make your stems again in the app or in OverCue Desktop. 96 kHz stems are slow to prepare on the XZ and can fall behind with four decks playing and long tracks.
- Not in this release: stems on decks 3 and 4, OverCue Live Stems, and an option for black-outlined lettering on the screen.
- Decks 3 and 4 start a little late: each start has 13 to 56 ms of late audio in the first half second. This is not a dropout in the middle of a track.
- Decks 1 and 2 have no automatic dropout counter and are judged by ear. A stutter was heard once, in a test that loaded all four decks at the same moment, on a test build that has since changed.
- A beat jump past the end of a track with stems plays about 6 ms of the full mix.
- The MASTER and SYNC lamps can stay wrong in one known case with deck 3 or 4 as master. The master and SYNC state behind them was right at every step checked; the lamps themselves could not be read by the test.
- USB STOP while a deck 3 or 4 track still plays from that stick stops it with a hard cut.
- The recording tracklist is lost if the stick is pulled out without USB STOP. Turning the setting on during a recording gives that recording no list.
- The new switches for Pro DJ Link on decks 3 and 4 and for Ableton Link have not been measured with four decks and stems playing. Ableton Link's fix for a forced beat jump every second was measured on the XZ: no forced jump in 30 seconds with a steady master (before: 19). It has had little use beyond that: try it at home before a gig.
- The LOAD menu and LOAD LOCK changes, and LOOP IN / OUT adjust on decks 3 and 4, were checked in tests on a computer; checks on the XZ are still to come. The loop adjust display, the tempo readout and the side marks were seen on the XZ.
- The new switches on the XZ (PRO DJ LINK DECKS 3/4, ABLETON LINK, RECORDING TRACKLIST) show in English in every language.

## 0.5.1-Beta.2 - 2026-11-06

OverCue's newest stems play, decks 3 and 4 hold SYNC and spin back properly, and AIFF tracks get stems.

- Stems prepared by OverCue Desktop 2.2.26 and later, with four files per track, play on the XZ, and Check OverCue track accepts them. Older stems keep working.
- AIFF tracks on the USB can be prepared and their stems imported.
- Decks 3 and 4 stay in sync with SYNC on when the XZ's USB audio runs slightly slow, instead of drifting.
- A backspin on deck 3 or 4 coasts until the platter stops, and play carries on from there. Nudging with the outer jog bends the speed gently instead of jumping.
- Stem marks in Browse stay visible on USBs with a large OverCue library.
- Stems that XZ Mods writes to a USB that OverCue Desktop upgraded also show up on CDJ-3000s running OverCue firmware 0.14.
- When the app cannot read an audio file, it says why, for example a damaged file or an unsupported format.
- USB sticks that Windows reports as fixed disks appear in the USB list.
- Experimental. For the XDJ-XZ on version 1.26 only.
- To get the deck 3 and 4 and stem fixes on the XZ, update the loader on your USB after updating the app.
- Hardware testing of this build is still in progress.

## 0.5.1-Beta.1 - 2026-11-01

Write to USB works on a Mac, and the Mac app updates itself.

- The Mac app checks for updates at launch and installs them, like the Windows app.
- On a Mac, Write to USB works again. It stopped with "Reports and the owner connection need Windows private storage".
- Experimental. For the XDJ-XZ on version 1.26 only.
- On a Mac with 0.5.1-Beta, download this version once from the beta page. Later versions install from the app.
- Hardware testing of this build is still in progress.

## 0.5.1-Beta - 2026-10-30

MODERN and CLASSIC switch reliably, a steadier VJ.Tools screen, and XZ Mods in 15 languages.

- The XZ Mods app, its Manual and the MODS menu on the player can be shown in 15 languages. Choose the language in the app, and on the player under MODS > EXTRAS. The translations are machine-made and still being reviewed.
- MODERN starts when you chose it, and the button above LINK switches between MODERN and CLASSIC both ways.
- CLASSIC's top buttons stay steady.
- In CLASSIC, the key readouts beside the decks stay steady.
- The VJ.Tools screen stays on while the computer reconnects, and shows only while a computer is connected.
- Decks 3 and 4 come back when the loopback cable is plugged back in or moved to the other top port, and RETRY works.
- After you plug the loopback cable back in, the card says what it waits for, for example STOP DECKS 1 AND 2.
- In MODERN, the first tap after you leave Wave Rider or Rhythm Lab works.
- Clearer wording across the app, including About, DJ Profile and the help topics.
- Experimental. For the XDJ-XZ on version 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.13.4 - 2026-10-29

CLASSIC switches cleanly, and decks 3 and 4 come back after a replug.

- CLASSIC no longer gets stuck when switching interfaces, and its top buttons no longer flicker while the loopback cable is in.
- Decks 3 and 4 come back when the loopback cable is plugged back in or moved to the other top port, and RETRY works.
- After you plug the loopback cable back in, the card says what it waits for, for example STOP DECKS 1 AND 2.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.13.2 - 2026-10-29

Decks 3 and 4 handle SYNC and MASTER like decks 1 and 2.

- A new app layout: the sections run along the top, a side list sits on the left, and each page is on a raised card.
- Press MASTER on a playing deck 3 or 4 and it is master at once, with no waiting notice.
- Pause the master and MASTER passes at once to the next playing deck. A deck with SYNC on comes first.
- Pause a deck 1 or 2 master and a playing deck 3 or 4 takes MASTER at once. If the other of decks 1 and 2 is playing, MASTER goes there instead, as with two decks.
- In VINYL mode, hold the master's platter top and MASTER passes to the other synced, playing deck.
- Load a new track on the master and MASTER passes to the other playing deck. The loading deck keeps SYNC on at the tempo the decks shared.
- A MASTER handover never changes the tempo.
- With no master yet, the first deck to play becomes master, decks 3 and 4 included.
- Nudge a synced deck from the side and it keeps the new alignment: SYNC stays on, the tempo stays matched and the SYNC button flashes. Press SYNC off and on to snap back to the beat.
- Press SYNC off and the deck keeps its position and the synced tempo.
- A short hold on the master's platter top no longer leaves a synced deck slightly off tempo for up to 20 seconds.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.13.1 - 2026-10-29

SYNC and MASTER hand over cleanly between all four decks.

- When a deck 3 or 4 gives up MASTER and no other deck takes it, the MASTER lamps go dark and SYNC is free again. Before, SYNC could stay stuck following a deck that no longer led.
- In VINYL mode MASTER passes to the next playing deck when you press pause, while the deck slows down.
- When the master stops and the next deck is a playing deck 1 or 2, MASTER passes at once instead of waiting for the stopping deck to finish braking.
- When a deck 1 or 2 master stops, a playing deck 3 or 4 takes MASTER after a moment, even if it was paused while the master played.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.13 - 2026-10-28

A visual Manual, a menu map and button pictures.

- The Manual has step-by-step videos for four-deck setup, the sound path, RAM and USB, beat jump and SYNC.
- How-to videos beside the manual sections show the player's screen next to the control you press, turn or tap, in step, so you can follow without reading the words.
- A menu map in the Manual: every screen as a flow chart, with the control that opens each one, search, zoom and a link to the section that explains it.
- Each button named in the app and the Manual has a picture, lit and unlit, so you can find it on the player.
- The interface step of the USB guide leads with the button above LINK, with a video of the screen switching.
- DJ Profile, Updates and About have their own places in the app. XZ Screen moved into Tools.
- After the music USB comes out and goes back in, waveforms and loads come back even if the first read fails.
- Decks 3 and 4 start with decks 1 and 2 empty (from 22.12).
- The button above LINK is called that everywhere, and its MODS page shows the buttons in the order they sit on the player.
- The browsing chapter no longer mentions PLAYLIST and SEARCH keys the player does not have.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.12 - 2026-10-28

Four decks start with empty decks.

- Decks 3 and 4 start as soon as the loopback cable is in, with decks 1 and 2 empty, one track loaded or both loaded and paused. Before, they waited until both decks had a track loaded and paused.
- Decks 3 and 4 also start when the cable is already in when XZ Mods starts. No RESCAN needed.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.11 - 2026-10-28

Four decks from either port and a Manual in the app.

- Four decks start as soon as the loopback cable is in, with empty decks and with the cable already plugged in when XZ Mods starts. No RESCAN needed.
- The loopback cable works in either top port, USB 1 or USB 2. Music goes in the other top port, or through one USB 2.0 hub there for several sticks. Decks 3 and 4 can start with no music stick at all.
- When the music USB goes out, a deck playing its whole track from RAM keeps playing and shows WHOLE TRACK IN RAM · PLAYABLE in place of its waveform.
- In the four-deck view, STEMS hides the stem buttons with one press and shows them with the next. A deck whose track has no stems shows no stem buttons and keeps its whole waveform.
- The app has a Manual tab: every chapter with pictures, numbered points, search, and animated explainers for four-deck setup, SYNC, beat jump, 3-band waveforms, RAM tracks and the USB diary.
- Feedback has its own place in the app. Report a problem, request a feature or ask a question, and follow it in My reports. Reports sent from the XZ wait there for your words.
- A new About page: what XZ Mods is, who makes it, links to the source, issues, releases and websites, plain disclaimers and the open-source licenses.
- The USB guide no longer stops at four decks. Four decks are explained while the USB is written and on the final page, with the cable animation and a link to the Manual.
- The app opens at a size that fits your screen, has Back on every step, and writes the loader to any writable USB stick or into a folder.
- Settings, UTILITY and SHORTCUT changes, deck 3 and 4 cues and the USB diary save again when the XZ starts from the USB loader.
- Choosing a value in UTILITY or SHORTCUT changes it instead of going back unchanged. NEEDLE LOCK is in SHORTCUT.
- Hot cue marks on decks 1 and 2 in MODERN no longer vanish when a pad holds a cue without an OUT point or a pad is unused.
- On decks 3 and 4, TRACK SEARCH respects AUTO CUE, and BEAT JUMP works on tracks without a detected BPM (120 BPM).
- The KEYS page shows the master deck plainly instead of a SET UP KEYS button with nothing to set up.
- The button above LINK is named correctly everywhere. By default it switches between CLASSIC and MODERN.
- Hot cue preview, the X-PAD sampler and groove pads are no longer listed, because they are not built yet.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1 or USB 2, music in the other top port.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.10 - 2026-10-28

RAM card, loopback card, Feedback and any USB stick.

- When the music USB goes out, a deck playing its whole track from RAM shows a card in place of its waveform: WHOLE TRACK IN RAM · PLAYABLE, and how to get the waveform back. Title, time, BPM, tempo, key, lamps and hot cues stay on screen. This works on every deck, in MODERN and CLASSIC.
- With the loopback cable in, CLASSIC shows a LOOPBACK CABLE CONNECTED card.
- Feedback has its own place in the app on every page. Report a problem, request a feature or ask a question there, and follow everything you sent in My reports. A count shows reports waiting from your XZ.
- The app is laid out as a tool: a compact header, Tools grouped into Your USB, Your XZ and This app, and the version at the foot of the side list.
- The window opens at a size that fits your screen and can shrink to 760 x 520. Every step of the USB guide has a Back button, and Cancel or Back from the first step opens a list of the USB sticks plugged in, with Write to a folder instead at the end.
- The loader can go on any writable USB stick, FAT32, exFAT or NTFS.
- When the player shows a warning, MODERN shows it once in the player's words and everything keeps working. An open MODS stays open, with the warning in the strip at its top.
- Choose a folder instead now writes the loader into the folder, ready to copy to a USB. It used to stop at the review step with an error.
- Hot cue marks on decks 1 and 2 in MODERN no longer vanish when one pad holds a cue without an OUT point or a pad is unused.
- The KEYS page no longer offers KEY SYNC and SET UP KEYS on the master deck.
- The UTILITY and SHORTCUT pages in the manual match the lock notes and NEEDLE LOCK.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.9 - 2026-10-27

Fixes from DJ reports, and bug reports you can follow.

- Tools has a new Report a problem or share an idea page. You fill in one box, and the app adds cleaned-up details from your XZ Mods USB, which you can see and untick before anything is sent. Each report gets a reference, and My reports shows where it stands.
- A report sent from the XZ (MODS > EXTRAS > REPORT AN ISSUE) now waits in My reports under From your XZ, so you can add what happened. While the app is open, a Windows notification tells you when one arrives.
- Settings save again when the XZ starts from the USB loader. Since preview.19 a loader start kept XZ Mods settings, deck 3 and 4 cues, UTILITY and SHORTCUT changes and the USB diary only until the next restart.
- Choosing a value in UTILITY or SHORTCUT, such as NEEDLE LOCK, changes it again instead of going back to the list unchanged.
- Hot cue marks on decks 1 and 2 in MODERN no longer vanish when one pad holds a cue without an OUT point or a pad is unused.
- On decks 3 and 4, TRACK SEARCH previous and next track respect AUTO CUE: the new track waits at its cue instead of playing.
- BEAT JUMP on decks 3 and 4 works again on tracks without a detected BPM, counting beats at 120 BPM as decks 1 and 2 do.
- The KEYS page no longer offers KEY SYNC and SET UP KEYS on the master deck. It says the deck is the master.
- Hot cue preview, the X-PAD sampler and groove pads are no longer listed in MODS, because they are not built yet.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.8 - 2026-10-27

A diary on every USB stick for bug reports.

- While the XZ plays, XZ Mods keeps a small diary on every USB stick in VJ.Tools/XZ-Mods-diary, at most 4 MB per stick, oldest part replaced first. It holds settings, state changes, the notices shown and a reading every 10 seconds of CPU, RAM, missed audio, SYNC drift, key shift load and USB read speed, so a later bug report can show what happened.
- The diary never holds track titles, file paths or serial numbers, never writes to the XZ itself, pauses while a stick loads a track or copies to RAM, and skips read-only or full sticks.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.7 - 2026-10-27

Key shift on every deck, and SYNC that snaps back.

- Every deck can key shift and KEY SYNC at the same time. A new shift is refused only if the XZ has too little audio time to spare (KEY SHIFT REFUSED: AUDIO LOAD TOO HIGH). A shift already playing is never cut.
- MODS > SCREEN > SYSTEM READOUT shows the audio load of decks 3 and 4 and how many decks are key shifting.
- Turning SYNC off and on again on deck 3 or 4 snaps it to the master's nearest beat (or the QUANTIZE beat value), as decks 1 and 2 do.
- The SYNC button lights while deck 3 or 4 has SYNC on, and the MASTER button lights on the side showing the master deck, including deck 3 or 4.
- Key shifting uses less than half the processor time it did, with the same sound.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.6 - 2026-10-27

SYNC without waiting, key sync and RAM tracks on decks 3 and 4.

- KEY shift and KEY SYNC on decks 3 and 4: KEY UP, KEY DOWN and RESET from MODS > PLAY > KEYS, the play-screen key popup or SHIFT + SYNC. Any deck can match its key to the master deck.
- RAM TRACKS on decks 3 and 4 while the loopback cable is connected. The track keeps playing from memory if the music USB is pulled. All four decks share one budget: up to 64 MiB a track and 128 MiB in all.
- MODS > SCREEN > 3-BAND COLOURS: choose the colour of the lows, mids and highs. STANDARD keeps each interface's own colour. The choice applies in MODERN, CLASSIC and on decks 3 and 4.
- Every MODS setting is saved to the USB stick, including waveform colour and position, key display, zoom, USB colours, hidden lamps and titles, browse columns and 3-band colours. They no longer reset when the player restarts.
- SYNC never shows WAIT. Pressing SYNC lights the button and matches the master's BPM at once, even when either deck is paused. The beat locks as soon as both decks play. The screen shows SYNC with the master's deck number, BPM when only the tempo can follow, or LIMIT when the master's tempo is out of reach.
- Decks 3 and 4 keep following the master's tempo when its beat position is briefly unavailable: while it is scratched, after a load, and on tracks without a beat grid or inside a loop.
- When deck 4 is the tempo master and stops, a playing deck 1 or 2 takes over before deck 3. From deck 3, MASTER passes to deck 4 first.
- The RAM TRACKS page says LOOPBACK CABLE NOT CONNECTED for decks 3 and 4 without the cable, beside its SET UP FOUR DECKS button.
- SYSTEM READOUT moved to its own row at the bottom of MODS > SCREEN.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.5 - 2026-10-26

The track menu with two decks.

- In MODERN, pushing the rotary selector on a track opens the track menu with two decks too (LOAD TO DECK 1, LOAD TO DECK 2, CUE/LOOP LIST, CANCEL). The cursor starts on the deck you are on, so two pushes load there. LOAD 1 and LOAD 2 still load directly.
- MODERN deck alerts show a clean separator between the alert name and the code.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.4 - 2026-10-26

Deck errors stay visible in MODS.

- In MODERN, a deck error (E-7206, E-8302, E-8304, E-8305, E-8306) stays visible while MODS is open: a red line at the bottom of MODS names the deck and the code. Tap it to return to the play screen.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.3 - 2026-10-26

One MODS menu and new deck badges.

- One MODS menu for both interfaces: the CLASSIC layout, with MODERN's picture choices, UTILITY on the rail and a new LAMPS AND TITLES page.
- New deck number badges: decks 1 and 2 white on grey, decks 3 and 4 black on white.
- A short MENU press opens MODS on screens where MENU has no other job. Holding MENU still opens the player's own settings.
- The MODERN browse screen starts with the preview waveform hidden. PREVIEW shows it and the choice is remembered.
- The DECKS button is always on the play screen. A saved hide no longer removes it.
- Per-deck errors show their code on the MODERN play screen.
- The USB setup in the app explains how MODS opens and what the button next to LINK does.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.2 - 2026-10-26

Deck colours, two-deck focus and a cable animation.

- Each deck has its own colour on the four-deck screens (1 yellow, 2 aqua, 3 rose, 4 violet): on the waveform tags, the bottom channels, the side tags and the DECKS button, so the top and the mixer-order bottom match at a glance.
- 2 DECKS shows the two decks the sides control. Press SHIFT twice on a side to switch the deck and its waveform together. CLASSIC has its own view of decks 3 and 4.
- A loopback cable animation shows where the cable goes, on the deck 3 and 4 cards, the 4 DECKS pages and the desktop four-deck guide.
- The BEAT JUMP PADS page is simpler: the pads show each jump in beats and bars, and one tap on a size sets the selected pair.
- The CLASSIC top bar buttons fit the black strip and no longer cover the DECK 1 tab, the BEAT FX header or the waveforms.
- Decks 3 and 4 react to the loopback cable as soon as it appears instead of checking once a second.
- On beat jump page 1, pushing a greyed pair with the rotary selector no longer changes sizes you cannot see.
- Experimental. XDJ-XZ firmware 1.26 only.
- Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22.1 - 2026-10-26

MODS menu, deck views and beat jump.

- A redesigned MODS menu organised by what you want to do: HOME, PLAY, STEMS, SCREEN, 4 DECKS, CONNECT and EXTRAS, with explanations and picture controls.
- Saved DECK VIEW choices: 2 DECKS, 4 DECKS 1 2 3 4, and 4 DECKS MIXER ORDER 3 1 2 4, with a play-screen button and a picker in both interfaces.
- The four-deck view can be chosen without the loopback cable. A status card offers RESCAN and TWO DECKS.
- The CLASSIC four-deck layout has four bottom channels in mixer order and four deck tags.
- Gate Cue and Smart Cue work on decks 3 and 4.
- Beat jump uses your set distances on all four decks. Decks 3 and 4 used fixed 1/2/4/8 distances and ignored page 2.
- Jump refusals show on the play screen.
- MODERN follows stem order, the key display setting and colour-compatible keys.
- Experimental. XDJ-XZ firmware 1.26 only.
- Hardware testing of this build is still in progress.

## 0.5.0-preview.22 - 2026-10-25

Steadier waveforms and saved reports.

- Waveforms and beat grids stay correct when you change tracks, in both interfaces.
- A four-deck start that fails no longer leaves a half-started deck behind.
- Changing the category or summary of a report on the XZ needs a fresh review before it can be sent.
- A stalled report upload stops at its time limit and is not marked as sent until it is checked.
- Reopen, review or discard saved reports in the Loader, including when the 32-draft limit is reached.
- Experimental. XDJ-XZ firmware 1.26 only. Stop decks 1 and 2 before decks 3 and 4 start. Loopback cable in USB 1, music in USB 2.
- Hardware testing of this build is still in progress. Some lamps on decks 3 and 4, half and double BPM matching, stems and key shift on decks 3 and 4, and pulling the music USB during playback are not finished in this build.

## 0.5.0-preview.21 - 2026-10-25

Four decks wait for a late music USB, and private reports.

- Decks 3 and 4 wait for a music USB that mounts late instead of giving up at startup.
- Later partitions on a stick, sticks without serial numbers and HFS+ sticks work alongside FAT and exFAT.
- The Loader offers a four-deck setup check. A saved older build is never replaced without you choosing it.
- Preview and send cleaned-up diagnostics from the Loader or from the Support menu on the XZ. Logs stay private. A separate GitHub draft lets you post a public issue yourself.
- Report previews and receipt QR codes on the XZ, in both interfaces. Nothing uploads automatically.
- Includes the changes prepared for preview.20, which was not released on its own.
- Experimental. XDJ-XZ firmware 1.26 only. Loopback cable in USB 1, music in USB 2. Pulling the music USB during playback, RAM tracks, and stems and key shift on decks 3 and 4 are not available in this build. Hardware testing of this build is still in progress.

## 0.5.0-preview.19 - 2026-10-24

New version numbering.

- Experimental four decks for XDJ-XZ firmware 1.26, with an animated guide to the USB loopback cable.
- One layout control switches between two decks, four decks in order 1 2 3 4 and mixer order 3 1 2 4. Both interfaces work with the rotary selector and BACK.
- A NETWORK tab brings adapter and IPv4 settings together with network updates. About has credits, QR links, licenses and optional support links.
- Decks 3 and 4 have performance pad modes, reverse, slip, quantize, memory and hot cues that are kept, vinyl coast and tempo slider pickup.
- SYNC tempo matching no longer depends on the tempo range. Turning SYNC off or taking MASTER keeps the matched speed until you pick up the tempo slider, and changing the range does not make the speed jump.
- BPM readouts no longer wander because beat positions were rounded.
- Four-deck start and reconnect show a reason when something stops.
- Jog deck badges sit alongside BPM, key, time and the position indicator. Fixes for browse, closing menus and held buttons.
- The beta is now numbered 0.5. This is the same build as 0.3.0-preview.19, and you do not need to update your USB for it.
- Windows 10 or 11, 64-bit. XDJ-XZ firmware 1.26. Update the USB loader after updating the app. Keep the music stick in USB 2 and put the loopback cable in USB 1 after you remove the loader stick.
- Four decks and the MASTER handover between decks are experimental. Test the build with your tracks before a set.
- Some lamps on decks 3 and 4 are not finished. Half and double BPM matching is not available; a tempo out of reach shows LIMIT.
- RAM tracks, pulling or swapping the music USB during playback, and stems and key shift on decks 3 and 4 are not available in this beta.
- In this preview, settings changed on the XZ are not saved. Set your startup preferences in the USB setup. The beta channel is separate from stable 0.2.1.

## 0.3.0-preview.19 - 2026-10-24

Experimental four decks.

- Experimental four decks for XDJ-XZ firmware 1.26, with an animated guide to the USB loopback cable.
- One layout control switches between two decks, four decks in order 1 2 3 4 and mixer order 3 1 2 4. Both interfaces work with the rotary selector and BACK.
- A NETWORK tab brings adapter and IPv4 settings together with network updates. About has credits, QR links, licenses and optional support links.
- Decks 3 and 4 have performance pad modes, reverse, slip, quantize, memory and hot cues that are kept, vinyl coast and tempo slider pickup.
- SYNC tempo matching no longer depends on the tempo range. Turning SYNC off or taking MASTER keeps the matched speed until you pick up the tempo slider, and changing the range does not make the speed jump.
- BPM readouts no longer wander because beat positions were rounded.
- Four-deck start and reconnect show a reason when something stops.
- Jog deck badges sit alongside BPM, key, time and the position indicator. Fixes for browse, closing menus and held buttons.
- Windows 10 or 11, 64-bit. XDJ-XZ firmware 1.26. Update the USB loader after updating the app. Keep the music stick in USB 2 and put the loopback cable in USB 1 after you remove the loader stick.
- Four decks and the MASTER handover between decks are experimental. Test the build with your tracks before a set.
- Some lamps on decks 3 and 4 are not finished. Half and double BPM matching is not available; a tempo out of reach shows LIMIT.
- RAM tracks, pulling or swapping the music USB during playback, and stems and key shift on decks 3 and 4 are not available in this beta.
- In this preview, settings changed on the XZ are not saved. Set your startup preferences in the USB setup. The beta channel is separate from stable 0.2.1.

## 0.3.0-preview.18 - 2026-10-20

MODERN and CLASSIC with experimental decks 3 and 4.

- Brings together the MODERN and CLASSIC interfaces, DJ Profile 1.0 and the latest USB loader.
- MODERN has one MODS menu, small stem buttons beside the hot cues, separate stem layouts and a BYPASS button. Four-deck layouts keep these controls for decks 1 and 2.
- Experimental decks 3 and 4 over a USB loopback cable, with loops, tempo ranges and pickup, Master Tempo, vinyl playback in both directions, AIFF files and both interface layouts.
- In a test on the XZ, MP3 decoding ran about 14 times faster with the same output.
- Key Sync can turn off during a short gap in track data without undoing a newer track or pitch change, and Master Tempo goes back to how it was.
- The beta checks its own update channel at launch and refuses downgrades.
- Update the USB loader to use this build. Updating the app alone does not change your USB.
- Four decks need a USB loopback cable. Smooth audio and long sessions are not verified yet.
- Slow waveform loading is still being looked at. On decks 3 and 4, AAC/M4A files, jog displays, PLAY/CUE lamps, beat sync, reverse, slip, quantize and memory cues are not finished.

## 0.3.0-preview.17 - 2026-10-19

DJ Profile 1.0.

- DJ Profile 1.0: each DJ's profile has its own folder on the USB, following the open DJ Profile standard. The first save on an older USB moves its profiles to the new layout and keeps a copy of the old files on this computer. The XZ reads and writes the new layout and shows the USB's colour.
- Update the loader on your USB to use it. Updating the app alone does not change the USB.

## 0.3.0-preview.16 - 2026-10-19

Profile track check.

- The profile track wizard checks the USB and tells you whether the track reached the USB's music library. A draft of the open DJ Profile 1.0 standard is in spec/djprofile.
- Updating this app does not change the loader on your USB.

## 0.3.0-preview.15 - 2026-10-19

Choose your screen when you set up the USB.

- Installing or updating a USB asks which screen the XZ shows: the new interface (the default) or the standard XDJ-XZ interface. Each option shows the screen it gives, and a picture shows how to switch later in MODS > APPEARANCE > INTERFACE.
- MODS > APPEARANCE starts with INTERFACE (MODERN or CLASSIC), then that interface's themes, the waveform style, key display and stem colours.
- A fresh USB written with the screen choice gets its settings file, so the XZ shows the screen you chose.
- Update the USB loader to use it. Settings saved by older loaders keep their look.

## 0.3.0-preview.14 - 2026-10-18

Safer eject.

- Eject is only offered for USB drives and card readers. An internal disk chosen by mistake is never dismounted.
- Same USB loader as preview.12. Updating this app does not change the loader on your USB.

## 0.3.0-preview.13 - 2026-10-18

Eject the USB from the app.

- When the app finishes writing to your USB it offers Eject USB, so you can unplug it straight away.
- Tick "Eject the USB when writing finishes" and the app ejects it by itself after every write. The choice is remembered on this computer.
- Choosing a USB shows "Reading the USB" with a spinner the moment you click, instead of a pause with no sign anything happened.
- Same USB loader as preview.12. Updating this app does not change the loader on your USB.

## 0.3.0-preview.12 - 2026-10-18

A new performance theme.

- A new theme in MODS > Appearance, later the MODERN interface: black panels with outlined captions, blue selection, red tempo and quantize marks, and a three-band waveform with blue lows, amber mids and cream highs.
- Its MODS menu has a grey category rail, value rows with ON/OFF chips, radio choices, DECK tags, pad chips and a BEAT LOOP strip. Turn the rotary selector to move, push to select, and press BACK to go up.
- Update the USB loader to get it. The theme is saved on the USB like every other theme.

## 0.3.0-preview.11 - 2026-10-14

A simpler app.

- The app has four places: USB, Stems, XZ Screen and Tools. DJ Profile, Repair library, Network updates, XZ Mods version, App updates and About are in Tools.
- Plug in your USB and it appears. The USB page shows one status (not installed, update available or up to date) with one button, plus your DJ profile, games and stems at a glance.
- Installing or updating is a short guided flow: your DJ profile if you want one, a plain list of what will be written, then write. Music, playlists and prepared stems are never touched.
- On a Mac, only local USB drives are offered, not disk images or network shares. The XZ's network address is suggested first for network updates.
- Same USB loader as preview.10. Updating this app does not change the loader on your USB.

## 0.3.0-preview.10 - 2026-10-14

Smart Cue fix.

- Includes the smoother XZ Screen stream from preview.9.
- Smart Cue updates the main cue without cancelling what the deck is doing. This fixes hot cues stopping on release with Gate Cue off.
- Update the USB loader to get both. Hardware testing of this build is still in progress.

## 0.3.0-preview.9 - 2026-10-14

A smoother XZ Screen.

- Live Streamer sends a smoother, lossless picture of the XZ's screen, shown using your graphics card. The badge shows the frame rate it measures.
- The app preview and OBS share one connection to the XZ. A slow viewer skips old pictures instead of falling behind.
- The Windows installer backs up the previous app resources before replacing them.
- Update the USB loader for the smoother stream. An older loader keeps its working preview and offers an update button.
- The frame rate on the XZ while it plays is still being measured.

## 0.3.0-preview.8 - 2026-10-14

See the XZ screen on your computer.

- Live Streamer shows the XZ screen on this computer and gives you a local OBS Browser Source URL. The preview refreshes up to once per second.
- USB stems load by themselves when a prepared track is loaded. Newer 44.1 kHz FLAC stem sets play alongside the older formats.
- Stem controls show why a deck is unavailable, loading or aligning. Turning USB stems on is one action, and the menu keeps USB stems apart from stems played from a computer.
- The desktop stem list names the supported FLAC formats and no longer marks unknown formats as ready.
- Update the USB loader for screen viewing and the new stem format.

## 0.3.0-preview.7 - 2026-10-12

Shorter USB setup.

- Set up USB is five steps: USB, Loadout, DJ Profile, Write, Done.
- A new USB gets every free game that works on the XZ (Doom shareware, Chex Quest, Freedoom Phase 2). Untick any of them in Custom installation. A USB that already has the loader keeps its games.
- Your USB's colour is read correctly.
- Repair library can fix another kind of USB library damage, with a backup and undo while the files stay unchanged.
- Loader updates accept the current default settings profile instead of rejecting it as too large.
- My House is removed. It needs a game engine that does not run on the XZ.
- The settings editor is gone from the app. Change settings in the MODS menu on the XZ.

## 0.3.0-preview.6 - 2026-10-12

DJ Profile in USB setup.

- A DJ Profile step in Set up USB. Type your DJ name, drop your logo, and the Write step saves the profile with the loader. Skip it if you don't want one yet.
- Drag a PNG or JPEG anywhere onto the window while the profile editor is open, or use Choose file. Several files at once become alternates.
- A new profile starts in this USB's colour, marked among eight swatches. Any other colour is one click away.
- The editor shows the name, logo and colour. Tagline, links, other names and the note fold away under one optional heading.

## 0.3.0-preview.5 - 2026-10-12

DJ Profile page, games and an update preview.

- A DJ Profile page: your DJ name, a tagline, an accent colour, up to eight logos and links. A live preview shows the MODS header and the logo tile. Profiles are saved on the USB only.
- Profile track: for players that do not read extra files from the USB, the app makes a silent MP3 that carries your name, logos and links in its tags. A short guide checks it is silent and shows how to add it to a DJ PROFILE playlist.
- Update preview: when the USB holds an older loader, see what changes on your XZ, grouped as New, Improved and Fixed.
- A Games page and a NonEssentials step for choosing games.
- The USB loadout tree and settings colours lay out correctly in the installed app.
- XDJ-XZ firmware 1.26.
- Not hardware-verified: test the loader on your XZ before a set.

## 0.3.0-preview.4 - 2026-10-12

Your USB as a file tree.

- The Loadout step shows the USB as folders and files: the loader, settings, loader backups, each game, prepared stems and your music library, each marked Up to date, Update available, Not on USB or Never changed. Tick what to add or update.
- Set up USB is five steps: USB, Loadout, Settings, Write, Done.
- XDJ-XZ firmware 1.26.
- Not hardware-verified: test the loader on your XZ before a set.

## 0.3.0-preview.3 - 2026-10-11

One guided USB setup.

- Set up USB is one guided flow: find the USB, see what is on it, add or update the loader, pick games, edit settings, write, done.
- Games are a choice. Free downloads are listed with their sizes and only downloaded when ticked. Beat Arcade, Wave Rider, Rhythm Lab and Static Surfer stay built into the loader.
- The settings editor is laid out like the MODS menu on the XZ, with an info dock that explains the control under the pointer.
- One write at the end: the loader (backed up first), the chosen games and your settings go to the USB together, then the USB is read back.
- A USB without an exported music library is now found by the USB finder.
- Preparing or updating a loader no longer forces every free game onto the USB.
- XDJ-XZ firmware 1.26.
- Not hardware-verified: test the loader on your XZ before a set.

## 0.3.0-preview.2 - 2026-10-10

MP3 stems on the player's timeline.

- The stems page marks older MP3 stems with Prepare again and explains why. Select those tracks and prepare them again.
- Stems prepared from MP3s now line up with the player's own timing. Before, stems from most MP3s started 25 ms early. WAV, FLAC and untagged MP3s were never affected.
- Installing this preview does not change your USB.

## 0.3.0-preview.1 - 2026-10-10

One Prepare stems page and a new separation engine.

- Prepare stems is one flow: pick the USB, see every track as Ready or Missing with its size, select, and press Prepare.
- Prepare stems from MP3 exports and from 24-bit, float and any-rate WAV or FLAC. AIFF and AAC are listed as not yet supported.
- Every track shows the USB space its stems will take, and the selection shows the total and the space left after it.
- Import stems made elsewhere (Suno, Demucs, UVR or a DAW), as files or a ZIP. Roles are assigned by name, timing and level are checked against the track, and stems from another song are refused.
- A new separation engine uses the GPU when there is one: Balanced, Fast and Light presets, all MIT-licensed, with a live percentage and a time estimate.
- The STEMS scrolling waveform and stem overview now work for tracks XZ Mods prepared.
- Imported VBR MP3 stems decode correctly, and adding waveforms to a track can no longer lock it out if the USB is unplugged.
- Engine setup checks your computer, picks a preset, installs what it needs and runs a 30-second test before the first batch.
- The Vocal focus preset is retired. Balanced replaces it with a better vocal model under the same licence.
- Installing this preview does not change your USB.

## 0.2.1 - 2026-10-02

- XZ Mods 0.2.1 is the hotfix for 0.2.0. Use it for new loaders and loader updates.
- Includes the 0.2.0 feature set: FLAC stems, selected-track batches, layered waveforms, Beat Arcade, Wave Rider and game downloads.
- Corrects the old 0.1.9 labels in the bundled app so its version is correct before the startup check finishes.
- Identifies the hotfix consistently in the app, backend, signed updater feed and website.
- The files XZ Mods puts on the USB for the player are the same verified files shipped with 0.2.0. This hotfix updates the desktop app and version labels.
- Installing this app does not change your USB. Prepare or update its loader separately when ready.
- A portable folder is not replaced by the Windows installer. After installing, open XZ Mods from the desktop shortcut; to stay portable, replace the folder with the current ZIP.
- Mac previews remain ad-hoc signed and not notarized. My House still needs a game engine that does not run on the XZ.

## 0.2.0 - 2026-10-02

- Apple Silicon and Intel Mac utilities for macOS 14 or later. Apple Silicon can generate stems; both architectures can import stems and use USB, settings, waveform and game tools.
- Play stems in the current OverCue FLAC format as well as the older format. Generate and Import now write FLAC stems and check all seven playback mixes.
- Prepare selected tracks as a batch, reuse verified stems, see each track's progress, cancel safely, and retry failed tracks.
- Layered Vocals, Drums and Harmonics waveforms with a live playhead, plus a 3-band waveform preparation tool with a backup.
- Beat Arcade rhythm games and Wave Rider, a jog-wheel game driven by the loaded track's real waveform. Open them when wanted through MODS > Extras > Games.
- Games setup downloads Doom shareware, Chex Quest and Freedoom from their own distributions, checks the downloads, and prepares supported data on the selected USB. Bring your own licensed commercial IWAD.
- Long tracks are prepared through files on disk, so the app no longer holds whole tracks and seven mixes in memory.
- Vocal focus uses less memory, and long FLAC sources are read in parts.
- Waveforms refresh more reliably and themes draw better, with deck transport and stem controls unchanged.
- Beat Arcade and Wave Rider stay closed during normal startup. The automatic game opening switch is only a local test option.
- Installing or updating the desktop app does not update an existing USB. Open USB loader and use Back up and update loader.
- Mac packages use an ad-hoc signature and are not notarized. Follow the Mac setup instructions before opening the downloaded utility.
- The newest XZ Mods version on the player remains experimental. Game controls, phase alignment on real songs and long two-deck sessions are still being tested. My House stays listed as unavailable.

## 0.1.10 - 2026-10-02

- Apple Silicon and Intel Mac utilities for macOS 14 or later. Apple Silicon can generate stems; both architectures can import stems and use USB, settings, waveform and game tools.
- Play stems in the current OverCue FLAC format as well as the older format. Generate and Import now write FLAC stems and check all seven playback mixes.
- Prepare selected tracks as a batch, reuse verified stems, see each track's progress, cancel safely, and retry failed tracks.
- Layered Vocals, Drums and Harmonics waveforms with a live playhead, plus a 3-band waveform preparation tool with a backup.
- Beat Arcade rhythm games and Wave Rider, a jog-wheel game driven by the loaded track's real waveform. Open them when wanted through MODS > Extras > Games.
- Games setup downloads Doom shareware, Chex Quest and Freedoom from their own distributions, checks the downloads, and prepares supported data on the selected USB. Bring your own licensed commercial IWAD.
- Long tracks are prepared through files on disk, so the app no longer holds whole tracks and seven mixes in memory.
- Vocal focus uses less memory, and long FLAC sources are read in parts.
- Waveforms refresh more reliably and themes draw better, with deck transport and stem controls unchanged.
- Beat Arcade and Wave Rider stay closed during normal startup. The automatic game opening switch is only a local test option.
- Installing or updating the desktop app does not update an existing USB. Open USB loader and use Back up and update loader.
- Mac packages use an ad-hoc signature and are not notarized. Follow the Mac setup instructions before opening the downloaded utility.
- The newest XZ Mods version on the player remains experimental. Game controls, phase alignment on real songs and long two-deck sessions are still being tested. My House stays listed as unavailable.

## 0.1.9 - 2026-09-28

- Play-screen artwork for the Game Boy, Super Nintendo, Windows 95, Game Boy Color, Aqua and DMG theme families.
- Dedicated Glass panels with readable data wells and clearer focus states.
- Separate green LCD waveform areas for DMG, and theme-specific title bars for Windows 95, RPG, Aqua and DMG.
- More saturated LCARS orange and violet, connected panel rails, and corrected deck-2 title colors.
- Fixed title text contrast and antialiasing against each theme's background.
- Preserved stronger waveform and cue colors instead of washing them toward the text color.
- Reduced oversized Glass menu capsules and overpowering background gradients.
- Kept cue regions, playheads, tempo readouts and transparent artwork masks protected.
- After installing, use USB loader > Back up and update loader to put these changes on an existing USB. Installing the app alone does not update the USB.
- Theme IDs and saved selections are unchanged.

## 0.1.8 - 2026-09-28

- Install XZ Mods with the Windows installer, or download the optional portable ZIP.
- The app checks for updates at startup. Review the release notes, then download and install a signed update.
- Update an existing USB loader with a backup and restore option, and edit the settings saved on your USB.
- Use 24 themes with consistent MODS menu positions and a top-right Close button.
- Customize four backward/forward Beat Jump pairs on each of two pages under Controls. Hold Shift and tap Beat Jump for page 2.
- Page 2 is enabled by default with 16, 32, 64 and 128 beats. Labels show both beats and bars; red/orange pad shades identify the second page.
- Assign stem shortcuts through an eight-pad diagram in Controls.
- Browse your exported USB library with automatic drive selection, free space and stem status. Generate stems with Open-Unmix HQ or Vocal focus.
- Import multiple instrument stems, assign them to Drums, Vocals or Harmonics, and combine them into OverCue files for an exported track.
- Fixed track-title contrast in LCARS and Analog themes.
- Keep theme, pad and Beat Jump settings saved between restarts when the settings USB is writable.
- Fixed the narrow, vertically wrapped Prepare a new USB card and rewrote the app instructions.
- Fixed Open-Unmix model loading and Vocal focus processing on Windows CPUs.
- Allow exFAT music libraries in the stem browser and importer, separately from the loader USB requirements.
- Removed the 3-band waveform, DJ branding and VJ.Tools pages from the Windows app.

## 0.1.7 - 2026-09-28

- Browse tracks from your exported USB library with automatic drive selection, free space and stem status.
- Generate stems from the track list using Open-Unmix HQ or Vocal focus.
- Import multiple instrument stems, assign them to drums, vocals or harmonics, and combine them into OverCue files.
- Check for app updates from the Builder.
- Download and install updates through the Windows installer. A portable ZIP is also available.
- Read new features and fixes before updating. The app opens the release notes after an update.
- Finished jobs now release their files before another operation or app update starts.
- Fixed the narrow, vertically wrapped text in Prepare a new USB.
- Rewrote app instructions and simplified the About page.
- Fixed Open-Unmix HQ failing to load its model files.
- Fixed Vocal focus failing on Windows CPUs.
- Read and prepare stems on exFAT music USBs, which the loader USB itself does not allow.
- Removed the 3-band waveform tools while they are being corrected.

## 0.1.6 - 2026-09-28

- Update an existing USB loader with a verified backup and restore option.
- Edit the themes, stem shortcuts and beat-jump sizes saved on a USB.
- Use separate eight-pad setup views for Stem Shortcuts and Beat Jump in Controls.
- Restore readable track titles in LCARS and Analog themes.
- Save theme, pad-bank and stem-row settings between reloads.
- Keep beat-jump page 2 enabled by default and distinguish its pads with red/orange shades.
- Move the MODS Close button to the top-right corner.
- Remove DJ branding and VJ.Tools pages from the Windows Builder and simplify its wording.

## 0.1.5 - 2026-09-25

Prepare the loader with one USB selection.

- Add **Choose USB and prepare loader**. Choose a suitable FAT/FAT32 USB and the app gets and checks the files it needs, then builds the loader and writes `autoexec.bin` to the USB root. You no longer need to collect the files yourself.
- Unsuitable drives are rejected before downloading. Music stays in place, and preparation refuses to replace an existing loader.
- Checked files are kept for later builds. Local-file and staging-folder options remain in Advanced.

The owner prepared a USB with this version and started the XDJ-XZ with MODS running. Long performances and experimental controls are tested separately.

## 0.1.4 - 2026-09-25

USB startup fix.

- A line-ending fix in the loader files lets startup continue to MODS.
- The audio, stem controls, themes and pad colors from 0.1.3 stay the same.

USB loaders made with 0.1.3 need rebuilding. The fix is also in 0.1.5 and later.

## 0.1.3 - 2026-09-25

See both decks, with clearer stem controls.

- Two compact stem rows sit below the waveforms. Tap to mute and drag horizontally to adjust volume.
- Both pad banks get corrected brightness and primary stem colors that stay independent of your screen theme.
- The standalone builder and the VJ.Tools Library use the same checked files.
- Real XZ screenshots and an illustrated user guide explain the controls and preparation.

Stem rows, clean playback and pad colors were checked on the player. The USB startup issue in this version was fixed in 0.1.4.

## 0.1.2 - 2026-09-23

Choose your stem pads and keep the other bank's hot cues.

- Choose A-D or E-H. The saved pad-bank option puts Vocals, Harmonics, Drums and Bypass on your chosen bank. The inactive bank keeps its normal hot cues.
- Screen controls, stem waveforms and pad colors use the same order, with brighter default colors.
- The VJ.Tools corner button appears only with a live, enabled connection. Touches stay with the view on screen.

## 0.1.1 - 2026-09-23

Play prepared OverCue stems on the XZ. Developer preview for XDJ-XZ firmware 1.26.

- XZ Mods reads OverCue stem bundles beside the matching exported track. **Check OverCue track** checks the original and all seven prepared mixes without changing the USB.
- Touch and pad mute state agree, both deck waveforms stay visible, and hiding the stem rows leaves the audio settings as they are.
- Background streaming and prepared combinations reduce decoder work and stop a loop wrap from bringing back a muted stem.

A checked file does not prove audible alignment or long two-deck sessions.
