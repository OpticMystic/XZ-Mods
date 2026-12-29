---
interface: both
settings: stems, stems_overlay, modern_stems, stem_order, stem_drums_color, stem_harmonics_color, stem_vocals_color, live_stems
---

Stems split a track into its parts so you can mute them live. XZ Mods plays three stems per track: **VOCALS**, **HARMONICS** (everything melodic that is not a voice) and **DRUMS**. You mute them from the pads or from buttons on the screen, change their levels by sliding, and switch back to the whole track with **BYPASS**. A track prepared as a [four-stem set](#four-stem-sets) has **BASS** as a stem of its own. Prepared stems work on all four decks. [Live stems](#live-stems-from-a-computer) work on decks 1 and 2.

> **Note.** MODERN labels the harmonics stem **INST** and the vocals stem **VOCAL** on its stem buttons. They are the same stems.

## Prepare stems

The player cannot split a track itself. You prepare stems on your computer, once per track, and they travel on the USB beside your music.

1. Prepare the stems in the XZ Mods app on your computer, or in OverCue Desktop. See [The XZ Mods app](desktop-app).
2. Your tracks can be WAV, AIFF, FLAC, MP3 or AAC (M4A). Stems work the same with all of them, on every deck.
3. Keep the stems on the same USB as the music. Your original files and the library your DJ software exported stay unchanged.
4. On the player, load the original track through the normal browser and wait a moment for its stems to load.

A track without prepared stems plays as normal. Its stem buttons say why, and the button at their end tells you what to do (see [Stem readiness](#stem-readiness)).

### Stems from OverCue Desktop

In OverCue Desktop's Settings, choose the 44.1 kHz FLAC stems option. The XZ plays at 44.1 kHz, so it copies these stems straight into memory. A track's stems are ready sooner, the player does less work while it plays, and the stems take less space on the USB.

OverCue's default is 96 kHz. These stems still play, but the XZ has to convert them while it plays. That takes about a third of one processor core per deck, and they take longer to become ready. With four decks playing, they become ready more slowly than the track plays.

| Stems option in OverCue Desktop | On the XZ |
|---|---|
| 44.1 kHz FLAC | The best choice. They are ready sooner and the player does less work |
| 96 kHz, the default | Stems play, but the player converts them while it plays. Keep it only for a USB you also play on players running OverCue: they play 44.1 kHz stem tracks without stems |
| 44.1 kHz WAV | XZ Mods does not read these stems |

The 44.1 kHz FLAC option is in OverCue Desktop 2.2.10 and later on Mac and 2.2.11 and later on Windows. Since 2.2.34, OverCue labels these options by player model, so look for the one that makes 44.1 kHz FLAC stems.

### Stems you already have

Stems you prepared earlier keep playing, and you do not have to prepare them again for the XZ. A three-stem set is seven files a track when the XZ Mods app or an older OverCue Desktop made it: the three stems, three pairs of them and the full mix. OverCue Desktop 2.2.26 and later makes four files, without the pairs. The XZ plays both the same way on all four decks, with the same buttons and pads. The seven files only take more space.

One USB can hold both kinds, and [four-stem sets](#four-stem-sets) beside them.

### Four-stem sets

A four-stem set splits a track into **VOCALS**, **HARMONICS**, **BASS** and **DRUMS**. The four parts add up to your track exactly, so nothing is lost while they all play at 100 %, and each has its own level from 0 to 100 %. On the USB a set takes about half the space of the three-stem sets the app makes.

The app's own Stems page makes three-stem sets. For now four-stem sets come from a command in the app's source code. On an Apple silicon Mac:

1. Set up the stem engine on the app's [Stems page](desktop-app#set-up-the-stem-engine). The command uses the same engine.
2. Get the [source code](https://github.com/OpticMystic/XZ-Mods), open Terminal in its folder `source/xdj-xz-toolkit` and run `python3 -m pip install cryptography pycdlib` once.
3. Plug in the USB with your exported music. `python3 -m builder.raw4 --usb "/Volumes/MY USB" --playlists` lists its playlists. Put your USB's name in place of `MY USB`.
4. Run `python3 -m builder.raw4 --usb "/Volumes/MY USB" --playlist "Friday"` to prepare every track of a playlist. For one track, give its file in the USB's `Contents` folder instead: `python3 -m builder.raw4 "/Volumes/MY USB/Contents/Artist/Track.flac"`.
5. Eject the USB, plug it into the XZ and load the track as usual.

On Windows the command also needs `--resources` and `--data`, the folders of the installed app and of its data. `python -m builder.raw4 --help` lists every option.

Every format the app reads works: WAV, AIFF, FLAC, MP3 and AAC (M4A). The track can be at 44.1, 48, 88.2 or 96 kHz; the player lines its 44.1 kHz stems up with it on every deck. A track that already has its four-stem set is left as it is.

- A four-stem set lies beside a track's three-stem set and does not change it. The XZ plays the four-stem set of a track that has both.
- Players running OverCue do not read four-stem sets. Keep the three-stem set for a USB you also play there.
- Running the preparation command again repairs missing or incomplete stem files before skipping a track. If a stem still sounds damaged, use `--again` to rebuild it.
- To remove all four-stem sets from a USB, delete its `XZ_STEMS` folder on your computer. The app's uninstall leaves that folder in place.
- On the pads, pad D is **BASS** instead of BYPASS while the deck's track has four stems. BYPASS stays on the screen.
- The STEMS waveform draws bass and harmonics as one layer. It goes grey when both are muted. It follows the prepared set the player uses. If that set has no readable stem waveform, the player uses the other prepared set's waveform when one is available; otherwise it draws the normal 3BAND waveform.

### Stems are held in memory

When you load a track with prepared stems, the player copies its stems into its memory. While the track plays, its stems no longer read the USB, so mute, solo, beat jumps and loops act at once. The track itself loads in a few seconds, as it does with stems off. With 44.1 kHz stems, the stems are ready about 15 seconds after the load with two decks playing, and about 20 seconds with four. Until then the stem buttons say so (see [Stem readiness](#stem-readiness)), and the deck plays the normal track.

If one stem goes silent for a moment at the same place in a track every time, the USB stored that part of the stem wrong. The other stems play on. Prepare the track again, and replace the USB if it happens with more tracks.

The four decks share the memory for stems. A paused deck keeps its share too: when you are done with a track on deck 3 or 4, [unload it](four-decks#unload-deck-3-or-4) and the other decks take the room. When it cannot hold every track's stems whole, which happens sooner with four-stem sets, each deck keeps the part around its play position, its cue and its hot cues, and loads the rest as it plays. A deck whose stems you use (a stem muted or turned down) comes before one whose stems you do not. Such decks first get room for their hot cues; what is left goes to the one you started with first. That holds for all four decks.

On deck 3 or 4 the stems line up with the track while it loads, so a stem you mute before you press [[PLAY/PAUSE]] stays silent from the first beat.

If you press **USB STOP** for the stick a deck plays from, stems whose whole track is already in memory keep working. Otherwise that deck's stems end and it plays the normal track.

### Right after a big jump

A hot cue, a long beat jump or a search can land in a part of the track whose stems are not in memory yet. What you hear until they are there depends on the levels you set:

| Your stems | Until the new part is ready |
|---|---|
| All playing at 100 % | The normal track. You hear no difference |
| One turned down | The whole deck, as quiet as the stem you turned down most |
| One muted | The whole deck is silent, so the muted stem stays silent too |

The player loads the part you jumped to before anything else, so this is usually a fraction of a second. It can take longer just after a load, or while the USB is busy with other decks. The first seconds at every hot cue are loaded early, so jumps to your hot cues are the safest. If you would rather hear the whole track than silence, tap **BYPASS** before the jump and tap it again after it.

This is the same on all four decks. [Live stems](#live-stems-from-a-computer) play the normal track there instead.

## Live stems from a computer

**Experimental.** A computer on the same Pro DJ Link network can prepare stems while a track is loaded, so a track without prepared stems on the USB gets stems too. Two programs can do it: OverCue Desktop on its Live Stems page (version 2.2.70 or later on Windows, 2.2.69 on Mac), or the XZ Mods app itself (**Tools**, **Live stems**; see [The XZ Mods app](desktop-app)).

1. Connect the computer to the same network as the XZ, so that both are on its Pro DJ Link.
2. On the computer, start Live Stems in OverCue Desktop, or turn on **Live stems** in the XZ Mods app.
3. On the XZ there is nothing to turn on: **LIVE STEMS** (MODS, **STEMS** on the section rail) is on by default. Until a computer serves live stems on the network, nothing about it shows on the play screen. Turn it off there if you do not want the XZ to ask.
4. Load a track that has no prepared stems on deck 1 or 2. The deck asks the computer for its stems by itself.

The deck plays the normal track until its stems are in the player's memory, then the stem buttons work as with prepared stems. Stems never play from the network: only what is already in memory plays, so a beat jump into a part that has not arrived yet plays the normal track there. If the computer goes away, the stems already in memory keep playing and the rest of the track plays normally.

If both programs serve live stems on the network, the XZ uses the XZ Mods app. Both decks can ask at once, and both get their stems. The computer prepares one track at a time, the one asked for last first, so the other deck's stems take a little longer. Prepared stems on the USB always come first: a track that has them never asks the computer.

## Turn stems on

Open MODS, choose **STEMS** on the section rail, and turn **USB STEMS** on. It is on by default. With it off, every pad keeps its normal job and the stem buttons say **STEMS ARE OFF** or **STEMS OFF**.

```nav nav-a-stem-toggle Turn stems on
```

```figure classic:theme-{look}-stems-section MODS · STEMS
The STEMS page with USB stems on. The first layout, BY THE CUES, needs MODERN. BYPASS BUTTON sets whether MODERN shows the bypass control.
1 @ 445,116 USB STEMS | Plays prepared stems from the USB. Off gives every pad its normal job back. Without the stem engine on the USB it reads SET UP USB STEMS and starts the setup.
2 @ 775,116 STEMS IN DJ SOFTWARE | Sets up stem control for DJ software on a computer. See [Stems in DJ software](#stems-in-dj-software).
3 @ 400,180 STEM PADS | Which pad mode gives stem pads, the stem order and the pad lights. See [Stem pads](#stem-pads).
4 @ 400,245 Stem buttons on screen | Where the stem buttons sit on the play screen. The outlined tile is the current layout.
5 @ 328,316 STEM COLOURS | The colour of each stem. See [Stem colours](#stem-colours).
6 @ 725,425 WORKS ON | The decks the highlighted setting applies to.
7 @ 300,382 LIVE STEMS | Experimental, on by default; switched off in this picture. Stems that a computer on the Link prepares while the track is loaded. See [Live stems from a computer](#live-stems-from-a-computer).
```

## Stem buttons on the play screen

Each deck gets three stem buttons and **BYPASS**, and a fourth button, **BASS**, while its track has a [four-stem set](#four-stem-sets). Tap a stem button to mute that stem, and tap it again to bring it back. A muted stem goes dark and keeps its level in its label.

```nav nav-a-stem-layouts Stem buttons on the play screen
```

### MODERN stem buttons {modern}

```nav stem-mute-bypass MODERN stem buttons {modern}
```

```figure modern:stems-bypass-below-full PLAY · STEMS {modern}
BELOW / FULL rows. Deck 1 plays its stems with INST muted. Deck 2 is bypassed and plays the whole track.
1 @ 708,40 STEMS | Lit blue while stems are on. Tap to step to the next layout. The marks under the label show which one is current. In 4 DECKS it steps through one panel, a row on each waveform, and hidden.
2 @ 240,90 DRUMS | Tap to mute. Slide sideways to set the level. The fill and the percentage show it.
3 @ 395,90 VOCAL | The vocals stem.
4 @ 595,90 INST | Muted. It goes dark and keeps its level in the label.
5 @ 750,90 BYPASS | Grey while the stems play.
6 @ 690,200 BYPASS lit | Lit white, the deck plays the original track and every stem button goes dark. Tap again to hear the stems as you left them.
```

On the stem rows, at full or half height, each stem button is also a fader. Put a finger on it and slide right to raise the level or left to lower it. One button's width covers the whole range. The fill and the percentage follow your finger. A tap without a slide toggles the mute. The small buttons beside the hot cues mute only.

In 2 DECKS, **STEMS** in the top bar steps through six layouts in this order: beside the hot cues, below each deck at full height, below at half height, at the outer edges at full height, at the outer edges at half height, and hidden. You can also pick one in MODS under **STEMS**. MODERN keeps its own layout (`modern_stems`), so switching to CLASSIC and back does not change it. The default is the small buttons beside the hot cues.

```gallery {modern}
modern:stems-layout-pad-row BY THE CUES: small buttons beside the hot-cue lamps (the default)
modern:stems-layout-below-full BELOW / FULL: a full row under each deck's waveform
modern:stems-layout-below-half BELOW / HALF: half-height rows, more room for the waveforms
modern:stems-layout-outside-full OUTER / FULL: above deck 1 and below deck 2
modern:stems-layout-outside-half OUTER / HALF
modern:stems-layout-hidden HIDDEN: full-height waveforms, stems still play
```

The marks under **STEMS** follow the same order, so the lit mark tells you the layout without looking at the decks.

```gallery {modern}
modern:stems-header-0-pads First mark: BY THE CUES
modern:stems-header-1 Second mark: BELOW / FULL
modern:stems-header-2 Third mark: BELOW / HALF
modern:stems-header-3 Fourth mark: OUTER / FULL
modern:stems-header-4 Fifth mark: OUTER / HALF
modern:stems-header-5-hidden Sixth mark: HIDDEN
```

**BYPASS BUTTON** in MODS under **STEMS** shows or hides the BYPASS button. Hidden, the stem buttons take its room and the pads still bypass.

```gallery {modern}
modern:stems-bypass-pads BYPASS beside the hot cues, deck 2 bypassed
modern:stems-bypass-pad-row An older loader that does not report the layout: small buttons with BYPASS
modern:stems-bypass-below-half BYPASS on half rows
modern:stems-bypass-outside-full BYPASS at the outer edges
modern:stems-bypass-outside-half BYPASS at the outer edges, half height
modern:stems-bypass-hidden-setting BYPASS BUTTON hidden: three wider stem buttons
```

```gallery {modern}
modern:stems-four-pads A four-stem set on deck 1: BASS beside the other three, INST muted. Deck 2 has three stems
modern:stems-four-below-full The same on full rows
modern:stems-four-below-half The same on half rows
```

```gallery {modern}
modern:stems-fader-mid-drag Sliding deck 1's DRUMS down to 36 %
modern:stems-muted-vs-playing Deck 2 with DRUMS and VOCAL muted beside deck 1 playing all three
modern:play-stems-on STEMS is lit because stems are on. No deck has reported its stems yet, so no buttons show
modern:play-stems-muted STEMS waveform with stems muted on both decks
modern:r5-play-stems-slip-traffic VOCAL muted on deck 2
modern:r5-play-stems-muted-green-key Two stems muted on deck 2, with stem colours of the DJ's own choice
modern:r5-play-no-stems-hot-cue-row A track without stems: only the hot-cue lamps
```

If stems are off when you tap **STEMS**, the layout still changes, and a notice says **STEM ROWS SHOW ONCE STEMS ARE ON IN MODS**.

### Stem buttons in 4 DECKS {modern}

In a 4 DECKS view the four waveforms stand directly on top of each other, so you can follow the beat lines straight down through all four decks. The stems have one panel below them. **STEMS** steps through three places there, one tap each: this panel, a row of buttons on every deck's own waveform, and hidden. The screen says **STEM BUTTONS IN ONE PANEL**, **STEM BUTTONS ON EACH WAVEFORM** or **STEM BUTTONS HIDDEN**. **STEMS** is lit while buttons show and has no layout marks. Your 2 DECKS layout does not change, and XZ Mods saves the 4 DECKS choice on the USB separately.

```nav nav-a-four-stems Stem buttons in 4 DECKS {modern}
```

```figure modern:play-4deck-four-stems-tab-3 PLAY · 4 DECKS stem panel {modern}
Decks 1, 3 and 4 have four stems, deck 2 has three. The panel shows deck 3, with VOCAL and BASS muted.
1 @ 116,281 Deck tabs | D1 to D4 choose whose stems the panel shows. They stand in the order of the waveforms: 1 2 3 4, or 3 1 2 4 in mixer order. A red line means a stem is muted on that deck.
2 @ 253,281 Stem | Tap to mute. Slide sideways to set the level from 0 to 100 %.
3 @ 432,281 Level | The fill and the percentage show it.
4 @ 765,281 BYP | BYPASS. Plays the original track over the stems.
5 @ 72,83 Dots | Every deck's stems at a glance: V, I, B and D. A dot is filled as far as the level, and grey while the stem is muted.
```

The panel follows the deck you have active. A tab shows another deck and changes nothing else. When you make another deck active, the panel follows again.

A deck whose track has no prepared stems has no dots, and the panel says so when you choose its tab. When no deck has stems, there is no panel and the waveforms take its room. While decks 3 and 4 are not connected, decks 1 and 2 have their stem buttons in a half row under the waveform instead.

### CLASSIC stem rows {classic}

In CLASSIC the stem rows sit inside the player's own waveform area, one row per deck.

```nav classic-stems CLASSIC stem rows {classic}
```

```figure classic:theme-0-inline PLAY · STEM ROWS {classic}
Two full rows. Deck 1 plays HARMONICS at 70 % with DRUMS muted.
1 @ 66,48 VOCALS | Tap to mute. Slide sideways to set the level.
2 @ 200,48 Level | The fill and the percentage show the stem's level.
3 @ 335,48 Muted | A muted stem goes dark and reads MUTE with the level it returns to.
4 @ 470,48 BYPASS | D1 OFF means deck 1 plays its stems. Tap to play the original track.
```

In 2 DECKS, the **STEMS** button in the top right corner of the play screen steps the rows through five layouts: BELOW / FULL, BELOW / HALF, OUTER / FULL, OUTER / HALF and HIDDEN, then back to BELOW / FULL. Its five marks show the current one. Half rows give each waveform more height. HIDDEN gives the player's waveforms their full size back while the stems keep playing. CLASSIC keeps its own layout (`stems_overlay`).

While four decks show in CLASSIC, no stem rows are drawn, and **STEMS** stays dark. A tap changes nothing and says **STEM BUTTONS SHOW IN 2 DECKS VIEW**. The layout comes back when you return to two decks.

## Stem pads

The pads mute stems too, without looking at the screen. Open **STEM PADS** on the STEMS page.

```nav physical-stem-pads Stem pads
```

```figure classic:theme-{look}-stem-pads MODS · STEM PADS
HOT CUE gives stem pads on A to D, in the order VOCALS, HARMONICS, DRUMS.
1 @ 405,54 Pad mode button | Pick the pad mode that gives stem pads: HOT CUE, BEAT LOOP, SLIP LOOP or BEAT JUMP. The other modes keep their normal pads.
2 @ 314,190 Stem pads | Pads A, B and C mute the three stems in the order below.
3 @ 499,190 BYPASS pad | Pad D plays the original track while lit. With a four-stem set it mutes BASS.
4 @ 314,265 Other pads | Pads E to H keep their normal job.
5 @ 650,143 STEMS ON | Put the stems on pads A to D or on pads E to H.
6 @ 760,206 Order | The stem order on the pads and on the screen. Push, then turn to change it.
7 @ 760,290 Pad lights | STEM COLOURS lights the stem pads in their stem colours and dims a muted one. OFF leaves the lights to the player.
8 @ 480,330 SHIFT shortcut | SHIFT + HOT CUE, BEAT LOOP or SLIP LOOP always gives stem pads, whatever mode you picked.
```

The stem pads follow the deck that side controls. When the side controls deck 3 or 4, its pads mute that deck's stems, with the same colours, order and BYPASS pad. The pads do this only while the track on deck 3 or 4 has stems. With any other track they stay hot cues, and [[SHIFT]] + [[HOT CUE]] stays HOT CUE CALL.

Mute and bypass are performance state. They are not saved, and every track starts with all stems playing.

### Stem order

The order puts the stems where your fingers expect them. It changes the pads and the stem buttons on the screen together. There are six orders.

```nav mods-stems-values-all Stem order
```

| Order | Pads A, B, C |
|---|---|
| VOCALS / HARMONICS / DRUMS | The default |
| VOCALS / DRUMS / HARMONICS | |
| HARMONICS / VOCALS / DRUMS | |
| HARMONICS / DRUMS / VOCALS | |
| DRUMS / VOCALS / HARMONICS | |
| DRUMS / HARMONICS / VOCALS | |

The layered STEMS waveform and the stem row for DJ software keep their own order. With four stems, pads A, B and C follow the order and pad D is BASS. The 4 DECKS view puts BASS beside INST, in the panel and on the waveforms.

## Stem colours

Each stem has a colour on the pads, the stem buttons and the STEMS waveform. The STEMS waveform looks the same on all four decks. In the ORIGINAL theme drums are blue, harmonics red and vocals green. Every theme has its own shades.

```nav stem-colours Stem colours
```

```figure classic:theme-{look}-stem-colors MODS · STEM COLOURS
All three stems follow the theme.
1 @ 232,62 Stem | DRUMS, HARMONICS and VOCALS each have their own column.
2 @ 205,151 THEME | Follows the theme you chose. The outlined tile is the current choice.
3 @ 360,300 Bass | A four-stem track's bass always follows the theme.
4 @ 470,341 Preview | The three colours as the STEMS waveform draws them.
5 @ 470,399 RESET STEM COLORS | Puts all three back to THEME.
```

The choices are THEME, BLUE, RED, GREEN, AMBER, PURPLE, CYAN, PINK and WHITE. A fixed colour stays when you change theme.

```gallery {modern}
modern:stems-custom-colours Amber drums, cyan harmonics and pink vocals on half rows
modern:stems-waveform-two-tone-wide The STEMS waveform zoomed out
modern:stems-waveform-two-tone-close The STEMS waveform zoomed in
modern:play-stems-zoom-in The STEMS waveform at full zoom on the play screen
modern:play-stems-deck2-not-ready Deck 2 without a stem waveform: it draws 3-BAND and says NO STEMS (or LOADING STEMS... while loading)
```

## Stem readiness

Each deck's stem buttons tell you whether its stems can play. When they cannot, the stem buttons go dark and the last button names the reason. Where you can fix it from the player, that button does it.

```nav nav-a-usb-setup Stem readiness
```

| On the stem row | What it means | What to do |
|---|---|---|
| STEMS READY | The stems play | Nothing |
| NO STEM ENGINE, with SET UP | The USB loader has no stem engine | Update the USB loader with XZ Mods on your computer, then restart the player |
| STEMS OFF, with TURN ON | USB STEMS is off | Tap TURN ON, or turn USB STEMS on in MODS |
| NO TRACK LOADED | The deck is empty | Load a track from USB on this deck |
| NOT PREPARED, with HOW TO FIX | This track has no prepared stems | Prepare it in XZ Mods on your computer, then load it again |
| LOADING STEMS | The stems are loading from USB | Wait a moment |
| PLAY TO ALIGN | The stems are loaded and wait for the track | Press PLAY. The stems lock to the track a few seconds in |
| STEM SET ERROR, with HOW TO FIX | A stem file is missing or damaged | Verify the track in XZ Mods on your computer |

```gallery {classic}
classic:theme-0-inline-usb-ready STEMS READY on deck 1
classic:theme-0-inline-usb-engine NO STEM ENGINE on both decks
classic:theme-0-inline-usb-off STEMS OFF on both decks
classic:theme-0-inline-usb-no-track NO TRACK LOADED on deck 1
classic:theme-0-inline-usb-not-prepared NOT PREPARED on deck 1, with HOW TO FIX
classic:theme-0-inline-usb-loading LOADING STEMS on deck 1
classic:theme-0-inline-usb-aligning PLAY TO ALIGN on deck 1
classic:theme-0-inline-usb-error STEM SET ERROR on deck 1
classic:theme-0-inline-unavailable USB STEMS off and no deck ready: TURN ON for all decks
```

In MODERN the stem row of a deck whose stems cannot play says why: **LOADING STEMS...** while the player still looks for the track's stems or loads them, **NO STEMS ON THIS TRACK** once it has looked and found none, **STEM SET ERROR** when a stem file is missing or damaged, or **STEMS ARE OFF**. Only the hot-cue lamps stay in the pad row. In 4 DECKS the stem panel says it when you choose that deck.

```gallery {modern}
modern:stems-loading-and-none LOADING STEMS... on deck 1, NO STEMS ON THIS TRACK on deck 2
```

### USB STEMS setup

Tap **SET UP** or **HOW TO FIX** on a stem row, or **SET UP USB STEMS** in MODS, to open USB STEMS setup. It checks one deck at a time and walks you through the three steps: check the engine, turn stems on, load a prepared track.

```figure classic:theme-0-usb-setup-aligning MODS · USB STEMS
Deck 1 has found its OverCue stems and waits for PLAY.
1 @ 290,20 DECK 1 / DECK 2 | The deck this setup checks.
2 @ 485,82 Steps | Check the engine, turn stems on, load a prepared track.
3 @ 330,140 Deck status | Where this deck stands now.
4 @ 275,162 FOUND | The stem format found for this track.
5 @ 430,184 Next step | What to do next, in one line.
6 @ 470,328 Action | Does the next step, or checks the deck again.
```

```gallery
classic:theme-0-usb-setup-ready STEMS READY: STEMS READY / BACK TO PLAY
classic:theme-0-usb-setup-engine NO STEM ENGINE
classic:theme-0-usb-setup-off STEMS OFF
classic:theme-0-usb-setup-no-track NO TRACK LOADED
classic:theme-0-usb-setup-not-prepared NOT PREPARED
classic:theme-0-usb-setup-loading LOADING STEMS
classic:theme-0-usb-setup-error STEM SET ERROR, with the missing file named
classic:theme-0-stem-setup The setup page reached from MODS
```

## Stems in DJ software {experimental}

When the XZ plays from DJ software on a computer over USB, the stem buttons can switch the software's stems instead. Open **STEMS IN DJ SOFTWARE** on the STEMS page and follow its four steps for each deck: **DETECT**, **MAP STEMS**, **LIVE TEST** and **CONFIRM**.

```nav pc-stems Stems in DJ software
```

> **Experimental.** Stem switching works after the live test. Levels and BYPASS for DJ software need more checking, and the software has no stem bypass over USB.

```figure classic:theme-{look}-pc-stems MODS · STEMS IN DJ SOFTWARE
Deck 1 before setup, with no computer deck found yet.
1 @ 240,84 Deck | The deck this setup checks.
2 @ 560,84 Status | The deck's source, the link to the computer and whether stem switching has been tested.
3 @ 466,142 Steps | DETECT, MAP STEMS, LIVE TEST and CONFIRM.
4 @ 590,356 DETECT PC | Checks that this deck plays from the computer.
```

Connect the XZ to the computer by USB and open your DJ software in Performance mode before you start. A deck playing from the computer then shows a stem row for the software, with three or four stems.

```gallery {classic}
classic:theme-0-inline-pc4-ready Four software stems ready on deck 1, the XZ's own stems on deck 2
classic:theme-0-inline-pc4-feedback Four stems with the software's on and off state shown
classic:theme-0-inline-pc4-pending A switch sent, waiting for the software to confirm
classic:theme-0-inline-pc4-pressed A stem button held down
classic:theme-0-inline-pc4-setup Not tested yet: SET UP
classic:theme-0-inline-pc4-link-lost PC LINK LOST: nothing is sent
classic:theme-0-inline-pc4-unknown Source not confirmed yet
classic:theme-0-inline-pc3-ready Three software stems ready
classic:theme-0-inline-pc3-feedback Three stems with feedback
classic:theme-0-inline-pc3-pending Three stems, a switch pending
classic:theme-0-inline-pc3-pressed Three stems, a button held
classic:theme-0-inline-pc3-setup Three stems, not tested yet
classic:theme-0-inline-pc3-link-lost Three stems, PC link lost
classic:theme-0-inline-pc3-unknown Three stems, source not confirmed
```

```gallery {classic}
classic:theme-0-pc4-setup-setup Setup, four stems, before the live test
classic:theme-0-pc4-setup-ready Setup done, four stems
classic:theme-0-pc4-setup-feedback Four stems with feedback
classic:theme-0-pc4-setup-pending Four stems, a switch pending
classic:theme-0-pc4-setup-link-lost Four stems, link lost
classic:theme-0-pc4-setup-unknown Four stems, source not confirmed
classic:theme-0-pc3-setup-setup Setup, three stems, before the live test
classic:theme-0-pc3-setup-ready Setup done, three stems
classic:theme-0-pc3-setup-feedback Three stems with feedback
classic:theme-0-pc3-setup-pending Three stems, a switch pending
classic:theme-0-pc3-setup-link-lost Three stems, link lost
classic:theme-0-pc3-setup-unknown Three stems, source not confirmed
```

## If stems do not play

| You see | What to do |
|---|---|
| No stem buttons at all in MODERN | Tap **STEMS** in the top bar until the layout you want shows. HIDDEN shows none. In 4 DECKS, tap **STEMS** once. A deck whose track has no stems shows none |
| LOADING STEMS... | Wait a moment. The buttons appear when the first seconds of the stems are in memory |
| STEMS ARE OFF | Turn USB STEMS on in MODS under **STEMS** |
| NO STEMS ON THIS TRACK or NOT PREPARED | Prepare the track in the XZ Mods app, copy it to the USB, then load it again |
| PLAY TO ALIGN does not go away | Let the track play for a few seconds. If it stays, check the track in the XZ Mods app |
| No stem buttons for decks 3 and 4 in CLASSIC | CLASSIC draws stem rows for decks 1 and 2 only. Use the stem pads, or MODERN |
| No stems on deck 3 or 4, but the same track has them on deck 1 or 2 | Decks 3 and 4 play stem sets from OverCue Desktop or the XZ Mods app. Sets in other formats and live stems play on decks 1 and 2 only |
