---
interface: both
settings: wave_mode, wave_position, wave_zoom
---

The play screen is where you spend the set. XZ Mods gives you two ways to draw it. MODERN replaces the whole screen with its own layout. CLASSIC keeps the XZ's normal screen and adds a row of buttons, the playing key and the stem rows to it. You choose between them in MODS under **SCREEN** (see [Screen, interfaces and themes](screen-and-themes)).

## The MODERN play screen {modern}

MODERN draws every deck the same way: a top bar across the screen, one waveform lane per deck with a narrow info column on its left, a row of hot-cue lamps, and a deck strip at the bottom. Two decks share the screen in halves. For four decks, see [Four decks](four-decks).

```nav nav-a-play-zoom-time The MODERN play screen {modern}
```

### Top bar {modern}

```nav nav-a-four-stems Top bar {modern}
```

```figure modern:play-full PLAY · TOP BAR {modern}
Deck 1 is the master, deck 2 plays in a 4-beat loop with KEY SYNC holding its key.
1 @ 70,40 SINGLE | CONTINUE | PLAY MODE. SINGLE stands over CONTINUE; the lit word is what a deck does at the end of a track: SINGLE stops, CONTINUE loads the next track in the list and plays it. Tap to switch.
2 @ 104,40 A. HOT CUE | Lit while HOT CUE AUTO LOAD is on. Red means every track brings its hot cues, white means only the tracks marked for it in the library. Tap to step through ON, the library setting and OFF.
3 @ 160,40 A. CUE | Lit while AUTO CUE is on, so the cue point lands where the music starts. Tap to switch it.
4 @ 380,40 BEAT FX | The effect, its beat and time, the FX BPM and the channel it is on. It fills red while the effect is on.
5 @ 603,40 DECKS | Shows which decks the sides drive and opens DECK VIEW. See [Four decks](four-decks).
6 @ 650,40 INFO | Opens INFO for the active deck's track.
7 @ 708,40 STEMS | Steps the stem buttons through their layouts. Lit blue while stems are on. In 4 DECKS it steps through one panel, a row on each waveform, and hidden. See [Stems](stems).
8 @ 772,40 MODS | Opens MODS.
```

A lamp label in grey shows a mode the player does not let XZ Mods change from the screen. Change it in the player's own UTILITY instead (hold [[MENU]]). You can hide the three lamps in MODS under **SCREEN**, **LAMPS AND TITLES**. LINK and the BEAT FX readout then take their room.

**LINK**, between A. CUE and the BEAT FX readout, switches Ableton Link on and off. One touch does what MODS > CONNECT > NETWORK > **ABLETON LINK** does, and the choice is saved. Off, LINK is grey. On, it turns blue, and the number beside it is how many other apps are in the Ableton Link session: a white square with a number means at least one app follows the XZ's tempo. A blue outline with a dash means it is starting. Dark red with **!** means it could not start; the NETWORK page says why. Ableton Link is experimental: try it at home before a gig. See [Pro DJ Link and Ableton Link](connect#pro-dj-link-and-ableton-link).

When a long effect name, its beat and the effect time do not all fit in the BEAT FX readout, the time is left out so the name stays whole.

```gallery {modern}
modern:play-fx-on ECHO on: the readout fills red, with the beat, the time in milliseconds and the FX BPM
modern:play-fx-off PING PONG chosen but off: a quiet outline
modern:play-fx-reverb An effect without beats shows its name alone
modern:play-fx-long VINYL BRAKE with a long time: the time gives way so the name stays whole. The FX BPM is set by TAP
modern:play-fx-unknown The first moments after start, before the effect has been read
modern:key-indicators-hidden MODE LAMPS and QUANTIZE LAMP hidden: the readout starts at the left edge
modern:key-indicators-hidden-fx-on The same with ECHO on
```

### The REC mark {modern}

While the player's own recorder records (MASTER REC), a red dot and the recording time show between the BEAT FX readout and **DECKS**. On BROWSE, INFO, SOURCE, UTILITY, SHORTCUT and the MODS pages the mark sits in the top bar, left of **X**. The time counts from the moment recording starts and runs on through **TRACK MARK**. After an hour the whole mark turns red and its dot blinks, so a recording you forgot about stands out. If the time cannot be read, the mark says **REC**. Nothing shows while the player does not record.

The mark only shows what the recorder does. Start and stop recording with the player's own controls. To get a list of the tracks you played with each recording, see [Recording](extras#recording).

```figure modern:play-2deck-fx-off-calm PLAY · REC mark {modern}
Three seconds into a recording.
1 @ 560,40 REC mark | The red dot says the player records. The time is how long this recording has run.
```

```gallery {modern}
modern:play-2deck-fx-lit-long After an hour the mark turns red and the dot blinks. BEAT FX keeps its place
modern:play-2deck-fx-off-ten A ten-hour recording still fits
modern:play-2deck-fx-off-no-clock The time cannot be read: REC
modern:play-4deck-fx-off-calm Four decks: the mark in the same place
modern:browse-calm BROWSE: the mark left of X
```

### Deck column and waveform lanes {modern}

```figure modern:play-full PLAY · DECKS AND LANES {modern}
Each deck gets an info column and a scrolling waveform. The playhead is the red line in the middle.
1 @ 108,38 DECK tag | Tap to make this the active deck. The blue tile marks the active deck. The dashes beside the name count the beats of the bar.
2 @ 108,62 Source | Where the track came from: USB1 or USB2.
3 @ 108,105 Key | The key the deck plays now. Green or amber means it mixes with the master deck's key. See [Key](#key-and-key-sync).
4 @ 75,199 KEY SYNC | Replaces the KEY caption while KEY SYNC holds this deck's key.
5 @ 108,222 Tuning | How many cents the playing key sits off the nearest semitone.
6 @ 88,248 ORIGINAL | The track's analysed key, shown once the playing key has moved away from it.
7 @ 494,44 Beat countdown | Bars and beats to the next cue ahead of the playhead, as bars.beats. The small triangle has that cue's colour.
8 @ 282,134 Bar number | Counts bars every four bars, so you can count phrases.
9 @ 178,162 Loop | A running loop shades the waveform and names its length.
10 @ 436,100 Playhead | The current position. The waveform scrolls past it.
11 @ 700,253 ZOOM | How far the waveforms are zoomed. Turn the rotary encoder to zoom in or out.
12 @ 245,277 Hot-cue lamps | Pads A to H in their cue colours. A dark lamp is an empty pad.
13 @ 308,38 Phase meter | How this deck's beats stand against the master's. See [Phase meter, cue names and deck status](#phase-meter-cue-names-and-deck-status).
```

### Phase meter, cue names and deck status {modern}

```figure modern:play-extras PLAY · PHASE, NAMES, STATUS {modern}
Deck 1 is the master. Deck 2 runs a little behind it, with SLIP on and its pads in SLIP LOOP.
1 @ 335,40 Master's beat | The orange row of the phase meter is the master's bar, one block a beat. The lit block is the beat it plays now.
2 @ 372,166 This deck's beat | The row under it is this deck's bar. It stands left of the master's row while the deck is behind and right of it while the deck is ahead. Its lit block turns green when the beats meet.
3 @ 250,56 Cue name | The name your DJ software gave a hot cue stands beside its letter.
4 @ 510,60 Next cue | The countdown to the next cue carries the name too, for hot cues and memory cues.
5 @ 425,390 SLIP | On while SLIP is on. It fills while the track plays on silently underneath.
6 @ 472,390 Pad mode | What the pads do now.
7 @ 520,390 GATE | GATE CUE is switched on in MODS. SMART stands for SMART CUE.
```

**Phase meter.** Read it from left to right: beat 1 to beat 4 of the bar. When the two rows stand under each other and the green block is under the orange one, the deck is on the beat and on the same beat of the bar as the master. Green under another block means the beats meet but the bars do not: the deck is one, two or three beats out. The master itself shows its own row only. A deck shows no meter while no deck is master, or while it or the master has no beat grid. The meter only shows the two decks' positions. It moves nothing.

**Cue names.** A name is shown while there is room up to the next cue mark, and a long one is cut short with "...". It belongs to the cue you named: store another cue on the pad and the name goes. Decks 1 to 4 read the names from the USB your DJ software exported.

**Status.** Under the time, each deck says what its buttons are set to: **SLIP** and **REV** while they are on, then what the pads do (**HOT CUE**, **BEAT LOOP**, **SLIP LOOP**, **BEAT JUMP**, **CUE CALL** while hot cues are being called, **STEMS** on the page where the pads switch stems), then **GATE** and **SMART** when those are switched on in MODS. When everything is on at once, the words at the end give way. With four decks on screen the words stand under each title in a short form: CUE, LOOP, S.LOOP, JUMP, CALL. On decks 3 and 4, **PADS OFF** (or OFF) means [[SHIFT]] + [[HOT CUE]] switched the pads off.

```gallery {modern}
modern:play-extras-aligned The same moment with the beats together: the block turns green. REV is on
modern:play-4deck-extras Four decks: the meter in each lane's title line, names on the waveforms, status under the titles
```

### Look ahead in a playing track {modern}

While [NEEDLE LOCK](#shortcut) keeps a playing deck from being searched, a finger on its overview looks ahead instead. The deck's lane shows the waveform at that place, framed in blue, with the bars and beats to it from the playhead and its time. Slide the finger to look further on or back. Lift it and the lane returns to the playhead. The track plays on all the while, and nothing is sent to the deck.

```figure modern:play-look-ahead PLAY · LOOK AHEAD {modern}
Deck 1 plays while a finger on its overview looks ahead.
1 @ 515,60 AHEAD | How far on the place is, in bars and beats, and its time in the track. BACK stands there for a place already played.
2 @ 430,100 White line | The place under your finger. It is not the playhead, which is always red.
3 @ 180,440 Finger's place | The same place on the overview. The red line is still the playhead.
4 @ 340,434 NEEDLE LOCK | Lights to say the touch did not search.
```

```gallery {modern}
modern:play-4deck-look-ahead Looking ahead on deck 3 with four decks on screen
```

With NEEDLE LOCK on UNLOCK, or on a paused deck, a touch on the overview searches as before.

While you adjust a loop (press [[IN/CUE]] or [[OUT]] during a loop, then turn the jog), the end you are moving is a yellow line with a yellow box beside it: **IN** or **OUT** and that point's time. The other end stays orange. If the end is off screen, the box waits at the lane's edge with an arrow towards it. The yellow goes when adjusting ends, by the button or after ten seconds without input. All four decks show it the same way.

Turn the rotary encoder on the play screen to zoom both lanes together. There are seven zoom steps. The zoom is kept when you leave the screen, and saved to the USB with your other settings.

```gallery {modern}
modern:play-zoom-in Zoomed fully in on deck 2
modern:play-zoom-out Zoomed fully out
modern:play-left WAVEFORM CURRENT POSITION set to LEFT: more of what is coming up. This choice is saved to the USB too
```

### Deck strip {modern}

```figure modern:play-full PLAY · DECK STRIP {modern}
The two deck strips. Deck 1 is the tempo master, deck 2 is synced to it.
1 @ 30,288 DECK badge | The deck this strip belongs to, lit when it is the active deck.
2 @ 250,303 Title and artist | The loaded track.
3 @ 368,302 Play state | A triangle while the deck plays, two bars while it is paused.
4 @ 52,345 TRACK | The track's number in the list it was loaded from.
5 @ 150,380 REMAIN / TIME | The lit word says how the time counts: REMAIN counts down to the end, TIME counts up from the start. Tap the time to switch.
6 @ 178,315 QUANTIZE | Red while QUANTIZE is on, with the beat value loops and cues snap to.
7 @ 265,313 Tempo range | The tempo slider's range, for example ±10.
8 @ 262,375 MT | MASTER TEMPO. It blinks while KEY SYNC holds the key.
9 @ 700,375 SYNC | Lit while the deck is synced.
10 @ 399,350 BPM | The deck's playing BPM. MASTER marks the tempo master.
11 @ 190,395 Cue marks | Hot cues as lettered chips and memory cues as red marks above the overview.
12 @ 200,425 Overview | The whole track. The lighter part is what has played.
13 @ 112,470 Minute scale | Minutes to the end in REMAIN, from the start in TIME.
14 @ 72,377 Pad mode | What the deck's pads do now. SLIP, REV, GATE and SMART stand beside it while they are on. See [Phase meter, cue names and deck status](#phase-meter-cue-names-and-deck-status).
```

In the last 30 seconds of a track the overview's playing address flashes slowly, and in the last 15 seconds it flashes fast, in either time mode.

The tempo shows two decimals in the ±6, ±10 and ±16 ranges and one decimal in WIDE, in the player's own steps: **+16.00 %**, **-100.0 %**.

```gallery {modern}
modern:play-ending-flash Deck 1 in its last 12 seconds, the end warning flashing
modern:play-not-loaded Deck 2 with no track: Not Loaded. in its lane and strip
modern:play-track-123 A three-digit track number
modern:play-time-mode-writable TIME MODE that you can switch by touch: the lit word is white
modern:play-unknown The first frame after start, before anything has been read: dashes everywhere
```

When no deck has a track, MODERN shows a calm screen instead of empty lanes: the logo of your DJ profile with your DJ name, or the XZ Mods logo when the USB has no profile logo, and **PRESS BROWSE TO CHOOSE MUSIC**. The top bar stays, so DECKS, STEMS and MODS work as usual. See [DJ profiles](connect) for your own logo.

### Phrases {modern}

When your DJ software has analysed a track's phrases, a thin coloured line runs along the foot of that deck's overview. Each colour is one phrase, so you can see where the next build, drop or break starts in the whole track. All four decks show it.

```gallery {modern}
modern:play-phrases Deck 1 with a high mood track, deck 2 with a mid mood one
modern:play-4deck-phrases Four decks. Deck 4's track has no phrase analysis, so it has no line
```

The colours are the ones your DJ software uses. It gives each track a mood, and the mood decides which phrases the track has:

| Mood | Phrases and colours |
|---|---|
| High | Intro red, Up violet to blue, Down brown, Chorus green, Outro blue |
| Mid | Intro red, Verse 1 to 6 blue to violet, Bridge yellow, Chorus green, Outro grey-blue |
| Low | Intro pink, Verse 1 and 2 lilac, Bridge pale yellow, Chorus pale green, Outro grey-blue |

The line needs the track's phrase analysis and its beat grid on the USB. Turn on phrase analysis in your DJ software, analyse the track again and export it. A track without them shows the plain overview. The line only shows phrases: touch the overview to search as usual.

### Key and KEY SYNC {modern}

The large key in each deck's column is the key the deck plays right now. Tempo with MASTER TEMPO off, a key shift and KEY SYNC all move it. Its colour compares it with the master deck's key. Green means it mixes with the master's key: the same key, its relative major or minor, or one step away on the key wheel, tuned within 25 cents of the master. Amber means it would mix, but it is detuned by more than 25 cents. White means neither, and the master deck itself is always white. Turn KEY MATCH COLOURS off in **SCREEN** and every key is white. The cents beside it show how far it sits off the semitone, so you can match by ear. Once the playing key leaves the track's analysed key, ORIGINAL shows the analysed key below it.

```nav key-shift-sync Key and KEY SYNC {modern}
```

While KEY SYNC holds a deck's key, the KEY caption becomes a blue **KEY SYNC** chip and the deck's **MT** lamp blinks, half a second lit and half a second dark.

```gallery {modern}
modern:key-sync-lit KEY SYNC holds Bbm, MT lit
modern:key-sync-dark Half a second later, MT dark
modern:key-tempo-cents MASTER TEMPO off: +2.20 % lifts A minor by 38 cents, still Am
modern:key-tempo-semitone At +6.10 % the playing key reaches Bbm
modern:key-alphanumeric Keys written as wheel numbers, with a key shift on deck 1
modern:play-key-alphanumeric The whole play screen with wheel-number keys
modern:key-old-runtime An older loader without the analysed key: the key and its key-shift step
modern:key-unknown-and-odd No key read on deck 1, and a key name too long for the large face on deck 2
```

You choose how keys are written (as on the USB, musical or wheel numbers) and whether the playing key shows at all in MODS under **SCREEN**. See [Screen, interfaces and themes](screen-and-themes).

### Waveform colours {modern}

MODS under **SCREEN** offers four waveform colours for MODERN. They change the lanes and the overviews together. Your choice is saved to the USB. **3-BAND COLOURS**, beside LAMPS AND TITLES, changes the colour of each band; see [3-band colours](screen-and-themes#3-band-colours).

```nav nav-a-play-colours Waveform colours {modern}
```

| Choice | What you see |
|---|---|
| STOCK | One blue waveform with white peaks |
| RGB | Lows red, mids green, highs blue |
| 3-BAND | Lows blue, mids amber, highs white, or the colours you chose in **3-BAND COLOURS** |
| STEMS | Drums, harmonics and vocals in their stem colours. A track without stems shows 3-BAND |

```gallery {modern}
modern:play-blue STOCK
modern:play-rgb RGB
modern:play-full 3-BAND
modern:play-stems STEMS
```

**USB COLORS** (MODS, **SCREEN**, **LAMPS AND TITLES**) lets each deck take the colours saved on the USB stick its track came from.

```gallery {modern}
modern:usb-colors-play DECK + WAVE: the deck tile takes the stick's colour and the waveform the stick's waveform colour
modern:usb-colors-deck-only DECK ONLY: only the deck tile takes the stick's colour
modern:usb-colors-off OFF: every deck uses the player's own colours
```

### Notices {modern}

When something you asked for does not happen, a notice appears in the top bar, in place of the BEAT FX readout, for two and a half seconds. It never covers the waveforms. It says what went wrong in one line, for example **DECK 1 DID NOT LOAD THE TRACK**. A longer notice also covers the lamps and LINK at the left of the top bar, and the longest takes two lines. A notice that would only repeat what the screen already shows, such as a new master deck or a loop being set, does not appear. [Messages and troubleshooting](troubleshooting) explains each one.

```nav nav-a-choose-track-error Notices {modern}
```

```gallery {modern}
modern:play-notice A notice in the top bar
modern:play-notice-long The longest notice takes two lines
modern:play-notice-expired The same screen once the notice has gone
```

If a deck cannot go on, its lane turns red and names the problem, for example **EMERGENCY LOOP** (the deck repeats its last four beats until you load a track, see [If a stick is pulled while it plays](four-decks#if-a-stick-is-pulled-while-it-plays)) or **CANNOT READ THE TRACK** with the player's error code. Tap **CHOOSE TRACK** on the red band to make that deck active and open BROWSE.

```gallery {modern}
modern:parity-alert-emergency EMERGENCY LOOP on deck 2
modern:parity-alert-read CANNOT READ THE TRACK with error E-8302
```

A deck that plays its whole track from RAM after the music USB went out is not in trouble, so its lane says so in teal instead: **WHOLE TRACK IN RAM · PLAYABLE**, in the waveform's place. See [RAM tracks](performance#when-the-music-usb-goes-out).

## SHORTCUT {modern}

Press [[SHORTCUT]] on the play screen to see the settings you change most during a set on one page. It has the same four groups as the player's own SHORTCUT screen: PLAYER SETTINGS, DECK STATUS, DEVICE SETTINGS and MY SETTINGS. Press [[BACK]] or tap the arrow in the top left corner to return to the play screen.

```nav shortcut SHORTCUT {modern}
```

```figure modern:screen-shortcut SHORTCUT {modern}
The SHORTCUT screen with quantize, waveform and time settings for both decks.
1 @ 205,68 Highlighted row | Turn the encoder to move between rows. The line under the title explains the highlighted row.
2 @ 90,130 Locked value | A lock and READ ONLY HERE mean XZ Mods shows this value but cannot change it here. Pushing or tapping it does nothing.
3 @ 240,174 Choice buttons | Tap a value to change it. The lit button is the current value.
4 @ 480,107 DECK 1 lamps | QUANTIZE (or Q1), SYNC, SLIP, MASTER and the time mode for deck 1. Tap QUANTIZE to switch it, tap REMAIN or TIME to change the time mode.
5 @ 788,64 LINK lamp | Shows whether the player is linked to other players.
6 @ 480,200 Jumps | TRACK, PLAYLIST and SEARCH open those lists. MATCHING opens matching tracks. Without a USB library MODERN can list, they open SOURCE.
7 @ 200,280 DEVICE SETTINGS | Waveform colour, playhead position, key display format and waveform zoom. These change the MODERN screen at once.
8 @ 600,295 MY SETTINGS | Time mode, play mode and auto cue for the decks.
```

Which rows you can change depends on what the player lets XZ Mods write. A locked row shows its value and the reason it is read-only. A short [[MENU]] on SHORTCUT opens MODS.

NEEDLE LOCK appears in PLAYER SETTINGS when the player reports it. LOCK prevents a waveform touch from searching a playing deck; when it refuses a touch, the NEEDLE LOCK mark on that deck's overview lights and the lane [looks ahead](#look-ahead-in-a-playing-track) for as long as you hold the finger there. To search, pause the deck, or hold its platter with [[VINYL]] on, or choose UNLOCK when that setting is writable.

```gallery {modern}
modern:settings-shortcut-full HOT CUE AUTO LOAD has choices; QUANTIZE BEAT VALUE and AUTO CUE LEVEL are read-only in this fixture
modern:shortcut-runtime-table QUANTIZE BEAT VALUE as four choices, play mode and auto cue locked
modern:r5-shortcut-graphic-stems The waveform colour row with STEMS chosen
modern:settings-shortcut-read-only The player's own settings shown as values while it is not accepting changes. DEVICE SETTINGS still change the MODERN screen
```

With four decks, SHORTCUT also shows DECK SELECT. See [Four decks](four-decks).

## The CLASSIC play screen {classic}

CLASSIC keeps the familiar play screen, in the classic theme you chose, with a row of XZ Mods buttons across the top, the playing key under each deck's key, and stem rows under the waveforms. Everything else stays where the XDJ-XZ operating instructions put it.

```nav classic-stems The CLASSIC play screen {classic}
```

```figure capture:classic-play PLAY · CLASSIC {classic}
The ORIGINAL theme with stems on in the BELOW / HALF layout. Deck 1's playing key has moved from 2A to 11A.
1 @ 120,10 VJ.TOOLS | Switches to the VJ.Tools screen when a VJ.Tools computer is connected. See [Connect and DJ profiles](connect).
2 @ 220,30 DECKS | Shows which decks the sides drive and opens DECK VIEW. See [Four decks](four-decks).
3 @ 440,30 Metrics | The optional CPU, memory and temperature readout is shown here. Turn it on under MODS › SCREEN › SYSTEM READOUT. It starts off. See [System readout](screen-and-themes#system-readout).
4 @ 678,30 STEMS | Steps the stem rows through their layouts. The marks under the label show the current one. Dark in 4 DECKS, which has no stem rows. See [Stems](stems).
5 @ 789,28 MODS | Opens MODS.
6 @ 110,140 Playing key | Shown under the player's own key. The analysed key, an arrow, then the key the deck plays now, with its tuning in cents.
7 @ 110,280 Same key | When the playing key has not moved, KEY and the key, with the cents.
8 @ 400,150 Stem rows | VOCALS, DRUMS, HARMONICS and BYPASS for each deck. See [Stems](stems).
```

This picture shows CLASSIC with the XZ Mods buttons and stem rows. Everything else on it is the player's own: the deck tabs, source, key, BEAT FX, ZOOM, the deck strips with A.HOTCUE, A.CUE, QUANTIZE, TEMPO and the BPM box. The XDJ-XZ operating instructions explain those.

The key line replaces the player's beat countdown under the key. You choose the key notation and whether the playing key shows in MODS under **SCREEN**.

While the player's own recorder records, the REC mark (a red dot and the recording time) shows in the top band, left of **DECKS**, and in the MODS header. After an hour it turns red and its dot blinks. See [The REC mark](#the-rec-mark) for what it shows.

```figure capture:classic-play-stems PLAY · CLASSIC, FULL ROWS {classic}
An earlier capture with stems in the BELOW / FULL layout, the rows taller with room for the stem level bars. Stem colours here follow an older default. Today drums are blue and harmonics red; see [Stem colours](stems#stem-colours).
```

### Scrolling waveform {classic}

In CLASSIC, **SCREEN** offers three scrolling waveforms. The setting is `wave_mode` on the USB.

```nav nav-a-classic-wave-choices Scrolling waveform {classic}
```

| Choice | What you see |
|---|---|
| STOCK | The player's own scrolling waveform |
| 3-BAND | Layered lows, mids and highs (the default). **3-BAND COLOURS** chooses their colours; see [3-band colours](screen-and-themes#3-band-colours) |
| STEMS | Drums, harmonics and vocals layered in their stem colours. A track without prepared stems shows 3-BAND |

The overview in each deck strip stays the player's own in every choice.

When a deck plays its whole track from RAM after the music USB went out, a teal card in its lane says **WHOLE TRACK IN RAM · PLAYABLE** where the waveform was. See [RAM tracks](performance#when-the-music-usb-goes-out).

## If something looks wrong

```nav nav-a-playing-key If something looks wrong
```

| You see | Why | What to do |
|---|---|---|
| Dashes instead of numbers | The value has not been read yet, or the deck has no track | Wait a moment, or load a track |
| A grey mode lamp that does not react | The player does not let XZ Mods change that mode | Change it in UTILITY (hold [[MENU]]) |
| LOADING STEMS... or NO STEMS in a lane | STEMS waveform chosen, while stems are still loading or when the track has no stems | Wait if loading, or prepare the track's stems. See [Stems](stems) |
| The key stays white on every deck | No master deck, or KEY MATCH COLOURS is off | Set a tempo master, or turn KEY MATCH COLOURS on in **SCREEN** |
