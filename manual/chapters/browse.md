---
interface: both
settings: browse_preview, browse_1, browse_2, browse_3, browse_key_prefix, browse_traffic, modern_browse_columns
---

This chapter covers finding a track and putting it on a deck. MODERN has its own browse screens, built for touch and the rotary encoder. CLASSIC uses the XZ's normal browse screens and adds the key, colours for compatible keys and a few labels to them.

## Browsing in MODERN {modern}

Press [[BROWSE]] or [[TAG LIST]] to open that list, or hold [[BROWSE]] for SEARCH. PLAYLIST is in the BROWSE category rail and on the SHORTCUT screen. Press [[BACK]] to go up one level. At the top of a list [[BACK]] opens SOURCE, where you pick the USB to browse.

```nav browse-category-folder Browsing in MODERN {modern}
```

```figure modern:browse-touched-load BROWSE · TRACK {modern}
The TRACK category of USB1, sorted by title, with PREVIEW on and a row touched.
1 @ 64,46 Source | The USB you are browsing, in its own colour. Tap to open SOURCE.
2 @ 63,140 Category rail | ARTIST, ALBUM, TRACK, KEY, BPM, GENRE, RATING, COLOR, PLAYLIST, FOLDER, HISTORY and MATCHING. Tap one, or drag the rail to see the rest.
3 @ 88,40 BACK | Goes up one level.
4 @ 563,40 PREVIEW | Shows or hides the preview waveform column.
5 @ 635,40 INFO | Opens the INFO panel for the highlighted track.
6 @ 366,61 Column title | The arrow marks the column the list is sorted by. The number in brackets is how many items the list holds.
7 @ 120,245 Preview | A small waveform of each track, so you can see breaks and builds before you load.
8 @ 230,131 Played | A green note marks a track you have played.
9 @ 630,212 On a deck | A blue number says the track is loaded on that deck.
10 @ 600,306 LOAD | Appears on the row you touched. Tap 1 or 2 to load the track on that deck.
11 @ 785,306 Key colour | A row lit green mixes with the master deck's key. An amber key would mix, but it is out of tune with the master.
12 @ 110,418 Deck strip | Both decks' time, overview, tempo, key and BPM stay in view while you browse.
```

### Moving through a list {modern}

```nav encoder-list Moving through a list {modern}
```

| Control | What it does |
|---|---|
| Turn the encoder | Moves the highlight one row |
| Push the encoder | Opens a folder. On a track, opens the **LOAD TRACK** menu: LOAD TO DECK for each deck, in the order of the lanes, CUE / LOOP LIST when the track has memory points and the deck can load at one, and CANCEL. The active deck is highlighted, so a second push loads it there |
| Hold the encoder | Turns letter jump on. Turning then jumps by first letter, or by page where the list has no index. Push or hold again to stop |
| Drag or flick the list | Scrolls |
| Tap a row | Highlights it and shows LOAD |
| [[BACK]] | Up one level. At the top, opens SOURCE |
| [[MENU]] | Opens the list's MENU panel: sort, columns and the track menu |
| [[INFO]] | Opens or closes the INFO panel |

```gallery {modern}
modern:browse-full PREVIEW off: the PREVIEW OFF tile and the full width for the columns
modern:browse-preview-on PREVIEW on
modern:browse-jump-letter Letter jump: the letter shows large while you turn
modern:browse-jump-page Page jump in a list with no letter index
modern:browse-deep The highlight near the end of a long list
modern:browse-window-gap Rows still on their way from the USB stay blank for a moment
modern:browse-folders The PLAYLIST category: folders and playlists
modern:browse-rail-scrolled The category rail dragged down to HISTORY and MATCHING
modern:browse-long-strings Long names are cut to fit their column
modern:screen-browse BROWSE before the USB's library has been read: LIST NOT READ YET
modern:screen-playlist PLAYLIST before it has been read
modern:screen-tag-list TAG LIST before it has been read
modern:screen-search SEARCH before the library has been read
modern:browse-deck2-not-loaded Deck 2 empty in the deck strip
```

The preview column starts hidden. One tap on **PREVIEW** shows it, and XZ Mods remembers your choice on the USB (`browse_preview`). PREVIEW is touch only.

### Tracks that mix with the master deck {modern}

Rows light up green when the track mixes with the key the master deck plays now: a green edge, a green background and a green key. Track lists, playlists, the tag list and search results all do it.

| Master plays | Green rows |
|---|---|
| 8A (Am) | 8A (Am), 7A (Dm), 9A (Em) and 8B (C) |
| 12B (E) | 12B (E), 11B (A), 1B (B) and 12A (Dbm) |

- The rule is the same key, one step either way on the key wheel, or the relative major or minor. It works the same whether your keys are written as numbers or as letters.
- Any deck can be the master, decks 3 and 4 included. The list follows when the master moves to another deck, or when its key changes with a new track, a key shift or the tempo with MASTER TEMPO off.
- An amber key would mix, but the master is more than 25 cents off its tuning. The row is not lit.
- The highlighted row stays blue and keeps the green edge.
- The row lights with the KEY column hidden too.
- Nothing lights without a master deck, or when the master's track or the listed track has no key.

**KEY MATCH COLOURS** in **SCREEN** turns this on and off. It is on by default.

### Loading a track {modern}

There are three ways to load the highlighted track:

```nav browse-load Loading a track {modern}
```

- Tap the row, then tap **1** or **2** on its LOAD chip.
- Push the encoder twice to load on the active deck, or push, turn to another deck and push.
- Press the [[LOAD]] button of the deck you want.

If no track is highlighted, [[LOAD]] says **SELECT A TRACK, THEN PRESS LOAD**. On a screen that is not a track list it says **OPEN A TRACK LIST TO LOAD**. To load onto decks 3 and 4, see [Four decks](four-decks).

While the **LOAD TRACK** menu is open, a [[LOAD]] key loads only when the highlighted row names its own deck. Otherwise the first press moves the highlight to that deck, and a second press loads. With **LOAD LOCK** on in UTILITY, a playing deck takes no new track: its row is dimmed and the screen says **LOAD LOCK: DECK 1 IS PLAYING**, with the deck's number.

For about 30 seconds after you insert a stick, the player itself refuses to load from it. If you load an empty deck 1 or 2 in that time, the screen says **USB STARTING / DECK 1 LOADS WHEN READY** and XZ Mods repeats the load until it lands. You do not need to press [[LOAD]] again. A deck that already has a track is not loaded later by surprise: load it again once the stick is ready.

```gallery {modern}
modern:browse-touched-load-deck2 The same row with deck 2 active: its 2 is highlighted
modern:browse-touched-load-off Loading not available on this list: the row highlights without LOAD
modern:browse-touched-load-off-notice SELECT A TRACK, THEN PRESS LOAD
```

### Stepping through the list from the deck {modern}

[[TRACK SEARCH]] follows the list a track was loaded from. Forward loads the next track. Back returns to the start of the track, and back twice quickly loads the previous one.

To go further, hold [[TRACK SEARCH]] in either direction and turn the jog. Each eighth of a turn moves one track, and a notice counts along, such as **TRACK 5 OF 48**. Stop turning for a moment, or let go of the button, and the deck loads the track you stopped on. The tracks you passed are not loaded.

A playing deck 1 or 2 plays the new track as soon as it is loaded, and a paused one waits at its cue. Decks 3 and 4 follow [AUTO CUE](four-decks#what-decks-3-and-4-can-do). [[TRACK SEARCH]] works while a deck plays even when **LOAD LOCK** is on, as on the player.

### INFO panel {modern}

Press [[INFO]] or tap **INFO** to open a panel with the highlighted track's details beside the list. The list narrows to make room. Tracks with exported artwork on the USB also show album cover thumbnails in MODERN track lists, the INFO panel, the INFO screen and play deck headers, unless **ALBUM ARTWORK** is set to **HIDE** in MODERN UTILITY (**DISPLAY (LCD)**).

```nav browse-rating-edit INFO panel {modern}
```

```gallery {modern}
modern:browse-info The INFO panel: BPM, KEY, TIME, RATING, COLOR, PLAYED and ON DECK
modern:r5-browse-info-panel The INFO panel opened with [[INFO]] while matching rows are lit
modern:r5-browse-traffic-keys Rows lit green against deck 1's Fm
```

### Sort, columns and the track menu {modern}

Press [[MENU]] or tap a column title. The MENU panel opens on the right with the sort order, the columns to show, and the actions for the highlighted track.

Tick **COMMENT** under COLUMNS to see the comment your DJ software saved with each track. It takes the place of other columns only when you ask for more than fit: then COMMENT is the first to go, and TITLE always keeps its room. You can sort by it too.

```nav browse-cue-loop-load Sort, columns and the track menu {modern}
```

```figure modern:parity-track-menu BROWSE · MENU {modern}
The MENU panel on a track list, with three tracks already in the tag list.
1 @ 600,100 TRACK | Actions for the highlighted track.
2 @ 700,130 ADD TO TAG LIST | Adds the track to the tag list. On a track already in it this reads REMOVE FROM TAG LIST.
3 @ 690,164 CUE/LOOP LIST | Not on the player in this version.
4 @ 690,198 MARK PLAYED | Marks the track played. A played track offers MARK UNPLAYED.
5 @ 650,266 SEARCH | Opens SEARCH.
6 @ 395,150 Tag marks | Tracks in the tag list carry a check mark.
7 @ 776,40 Close | Closes the panel. [[MENU]] and [[BACK]] close it too.
```

```gallery {modern}
modern:r5-browse-menu-sort Sort by: one choice at a time
modern:r5-browse-menu-columns COLUMNS: tick the columns the list shows
modern:browse-preview-off-columns Six columns with PREVIEW off, sorted by BPM, highest first
modern:browse-preview-off-color-time COLOR and TIME columns
modern:browse-comment-column COMMENT: the note saved with each track. A long one takes two lines
modern:browse-comment-info INFO beside the list shows the highlighted track's comment at its foot
modern:parity-tag-marks Check marks on tracks in the tag list
modern:parity-history-menu HISTORY: ADD ALL TO TAG LIST, DELETE HISTORY and DELETE ALL HISTORIES
```

### Filter {modern}

Tap **FILTER**, or hold [[TRACK FILTER]] for a second, to set the filters and narrow the list without leaving it. Press [[TRACK FILTER]] to turn the filter off and on again: the filters you set stay. While the panel is open, [[TRACK FILTER]] closes it. Each USB keeps its own filters while it stays in. The filters stay on while you move between categories, and the header shows a chip for each one that is on.

```nav filter Filter {modern}
```

| Filter | What it keeps |
|---|---|
| BPM | Tracks within a range of the master deck's BPM, for example MASTER ±6 |
| MATCH MASTER KEY | Tracks whose key mixes with the master deck's key |
| CHOSEN KEY | Tracks whose key mixes with a key you pick, with no master deck needed. Push the rotary selector, turn it to the key, and push again. **OFF** is between the last key and the first. It replaces MATCH MASTER KEY |
| AT LEAST | Tracks rated at least that many stars. Tick **ONLY THIS RATING** for tracks with exactly that many, as the player's own filter does. The row then reads **EXACTLY** |
| COLOR | Tracks with any of the colours you tick |
| MY TAG | Tracks with the MY TAGs you tick. **ALL TAGS** keeps tracks that carry every one, **ANY TAG** tracks that carry at least one. The tags come from your DJ software: tag tracks there and export again |

Tap a chip to turn that filter off and keep the others. When there is no room for every chip, the last one counts the rest, for example **+1**, and opens the panel. **CLEAR ALL FILTERS** in the panel turns every filter off.

The master deck can be any of the four decks. Its BPM and key are read when you change a filter, turn the filter on, or open the panel. Filters that compare with the master deck need one. Without it you see **NO MASTER DECK: BPM FILTER OFF** or **NO MASTER KEY: KEY FILTER OFF**.

```gallery {modern}
modern:r5-browse-filter-panel TRACK FILTER with BPM, key, rating and colour filters on
modern:r5-browse-filter-chosen A BPM range, a chosen key and an exact rating
modern:r5-browse-filter-chip One chip for each filter in the header. Tap a chip to turn that filter off
```

### Search {modern}

Hold [[BROWSE]] (SEARCH is printed above it), or tap SEARCH on the SHORTCUT screen. Type on the keyboard and the list updates as you type. **SEARCH** puts the keyboard away so you can scroll the results. **DELETE** removes a letter and **CLEAR** empties the field.

```nav search Search {modern}
```

```figure modern:browse-search-typing SEARCH {modern}
Typing NEON. Eleven tracks match so far.
1 @ 500,18 Search field | What you have typed.
2 @ 225,61 Count | How many tracks match.
3 @ 720,326 SEARCH | Puts the keyboard away and moves to the results.
4 @ 726,232 DELETE | Removes the last letter.
5 @ 400,410 Key | The key you touched is outlined.
```

```gallery {modern}
modern:browse-search-empty SEARCH before you type
modern:browse-search-results The results with the keyboard put away
```

### Tag list {modern}

The tag list is a quick list of tracks you want to play next. It holds up to 100 tracks and shows how many it has in the header. XZ Mods keeps it on the USB in `XZMODS/playlists.txt`, with your playlist changes. To add a track, use ADD TO TAG LIST in the [[MENU]] panel. To add a whole folder, highlight it and use ADD ALL TO TAG LIST.

```nav tag-list Tag list {modern}
```

```gallery {modern}
modern:browse-tag-list The tag list with 12 of 100 tracks, one row touched
modern:browse-tag-list-full The tag list full at 100 tracks
modern:parity-tag-list-menu MENU in the tag list: REMOVE FROM TAG LIST, CREATE PLAYLIST and REMOVE ALL TRACKS
modern:parity-tag-to-playlist CREATE PLAYLIST: the tag list saved as a new playlist
modern:parity-tag-clear-armed REMOVE ALL TRACKS armed: push again to clear the tag list
```

### Playlists {modern}

Tap **PLAYLIST** in the BROWSE category rail, or on the SHORTCUT screen, to open the USB's playlists. You can also make your own and change them on the player. Press [[MENU]] in the playlist list or inside a playlist.

```nav playlists Playlists {modern}
```

| In the MENU panel | What it does |
|---|---|
| NEW PLAYLIST | Makes a playlist in the folder that is open. Type its name on the keyboard |
| RENAME | Renames the highlighted playlist |
| DELETE | Deletes the highlighted playlist. Push again to confirm |
| ADD TO PLAYLIST | Adds the highlighted track to a playlist you pick. Every playlist on the USB is listed |
| REMOVE FROM PLAYLIST | Takes the highlighted track out of the playlist |
| MOVE TRACK | Picks up a track. Turn the encoder to move it, push to drop it |

Playlists, the tag list, played marks and histories can change only on a USB that is not read-only. Changes made on the player are saved on the same USB in `XZMODS/playlists.txt`. They never change the library your DJ software exported, so your DJ software and the CLASSIC browse screens do not show them. A playlist you changed on the player is marked in the list. In HISTORY the [[MENU]] panel offers DELETE HISTORY and DELETE ALL HISTORIES, each after a second push. If the USB is read-only you see **THIS STICK IS READ-ONLY: PLAYLISTS CANNOT CHANGE**. If it is full you see **THE STICK IS FULL: PLAYLIST NOT SAVED**.

```figure modern:r5-playlist-menu PLAYLIST · MENU {modern}
The playlist list with its MENU panel open and DELETE highlighted.
1 @ 612,302 PLAYLIST | Actions for the playlist list.
2 @ 690,334 NEW PLAYLIST | Makes a playlist here.
3 @ 640,368 RENAME | Renames the highlighted playlist.
4 @ 650,402 DELETE | Deletes it after a second push.
5 @ 545,180 Sort and columns | The same sort and column choices as in BROWSE.
```

```gallery {modern}
modern:browse-playlist A playlist's tracks
modern:browse-playlist-folders Playlist folders
modern:r5-playlist-delete-armed DELETE armed: push again to delete
modern:r5-playlist-new-name Naming a new playlist on the keyboard
modern:r5-playlist-add-to ADD TO PLAYLIST: pick the playlist
modern:r5-playlist-move-track A track picked up to move
modern:r5-playlist-edited-marks A playlist changed on the player, marked in the list
```

## SOURCE {modern}

SOURCE shows every place music can come from, one tile each, named as the player's own source keys are printed: **USB 1**, **USB 2**, **LINK** and the library link from a computer or phone. A bar under the tiles says what the **REAR USB** port is used for. Press [[BACK]] at the top of a list, tap the source tile at the top left of BROWSE, or press the USB 1 or USB 2 key while that stick is not ready.

```nav source SOURCE {modern}
```

```figure modern:source-06-no-cable SOURCE {modern}
USB 1 is being browsed and plays on decks 1 and 2. USB 2 is still loading. No loopback cable is in, so the rear USB port is free for a computer.
1 @ 95,68 BROWSING | The source BROWSE shows now.
2 @ 100,226 Name and colour | The USB's name and the colour saved on it.
3 @ 330,205 Status | READY, READY BY FOLDER, LOADING, CAN'T READ, DECK 3/4 CABLE or NO REKORDBOX USB. See the table below.
4 @ 115,270 FREE | Free space on the USB, with a bar for how full it is.
5 @ 110,330 DECK | The decks playing a track from this stick.
6 @ 565,256 LINK | Linked players over the LAN port, and DJ software over the rear USB port. Opens in the CLASSIC browser.
7 @ 760,285 REKORDBOX OVER LAN and OVER USB | A library shared from a computer or phone, over the LAN port or the rear USB port. Opens in the CLASSIC browser.
8 @ 446,22 Hint | What opening the highlighted tile does, or why it cannot open.
9 @ 160,374 REAR USB | What the rear USB port holds now, and what that means.
```

Turn the encoder to pick a tile and push to open it. Touch a tile once to highlight it and again to open it. A USB stick opens in BROWSE: its library, or its folders when it has none. LINK and the library link open in the CLASSIC browser, and so does a stick that says CAN'T READ: push the encoder for those, because touch cannot open them yet. Your interface stays MODERN: it comes back by itself when you leave the CLASSIC browser, or at once when you hold [[BACK]] or press a source key. A tile that cannot open is skipped.

The player's source keys answer in MODERN too. **USB 1** or **USB 2** opens that stick in BROWSE when it is ready, and SOURCE with that tile highlighted when it is not. [[LINK]] opens SOURCE with the LINK tile highlighted; press it again to open LINK in the CLASSIC browser. While the CLASSIC browser is up, for example after that second press, USB 1, USB 2 or [[LINK]] brings MODERN back with that key's screen. Holding [[BACK]] brings MODERN back too.

| A USB tile says | What it means |
|---|---|
| READY | Its library is read. Open it to browse. |
| READY BY FOLDER | The stick has music but no exported library. Open it to browse its folders and files. NO LIBRARY is written under it, or LIBRARY NOT READ when the stick has a library MODERN could not read. While the stick is still being read, the count says TRACKS SO FAR. |
| LOADING | The player is still reading its library. |
| CAN'T READ | The stick is in, but MODERN could not read it at all. Try the CLASSIC browser: push the encoder on the tile, or press its USB key again. |
| DECK 3/4 CABLE | This top port holds the loopback cable for decks 3 and 4, not music. |
| NO REKORDBOX USB | No USB stick is in this port. A phone shows this too. |

Your DJ software can export two libraries to a USB: the Device Library and Device Library Plus, and the two can hold different tracks. MODERN lists the tracks of both, each track once, and a stick with only Device Library Plus opens in BROWSE too. The Device Library's tracks show as soon as the tile reads READY; tracks only in Device Library Plus join a few seconds later. Every track loads on every deck with its beat grid, waveform, hot cues and key. A track only in Device Library Plus is not added to the USB's HISTORY or TAG LIST, and its rating cannot be changed on the XZ.

### Several sticks on a hub {modern} {experimental}

When a [USB hub](four-decks#add-music-and-a-usb-hub) holds two or more sticks with exported libraries, the tile of its port shows **HUB** and their number. Open the tile, or press the port's **USB 1** or **USB 2** key, for the list. A stick keeps its letter (USB 1A, 1B, and so on) until it leaves. With one stick on the hub, the tile and the key work as without a hub.

```figure modern:source-13-hub-drives USB 1 HUB: CHOOSE A DRIVE {modern}
Three sticks on a hub in USB 1. The second one is highlighted; the third is still loading.
1 @ 312,114 Letter, colour and name | The stick, with the name and colour of its active DJ profile when it has one.
2 @ 500,114 Decks | The decks that hold a track from this stick.
3 @ 535,209 State | BROWSING, LOADING or the number of tracks.
4 @ 684,114 DECKS 1/2 | Decks 1 and 2 play from this stick only. Load tracks of the other sticks on deck 3 or 4.
5 @ 612,161 EJECT | Ejects this stick alone. Touch it, then touch **EJECT NOW?**.
```

Turn the encoder to pick a stick and push to browse it, or touch it once to highlight it and again to open it. Pressing the same USB key again steps through the list. [[BACK]] closes it.

To take one stick out while the others play, touch **EJECT** and then **EJECT NOW?**, or hold the encoder on the stick and then push it. Turning the encoder cancels. Keep the stick connected until the player says **SAFE TO REMOVE**. **IN USE: NOT EJECTED** means something still reads it: try again, or use **USB STOP**, which stops every stick on that port. The stick marked **DECKS 1/2** is only stopped by **USB STOP**.

```gallery {modern}
modern:source-12-hub The tile of a port with a hub
modern:source-14-hub-eject The second step of EJECT
modern:source-15-hub-ejecting A stick being ejected
```

### A USB without a library {modern}

A USB stick with music files and no exported library opens in BROWSE too, by folder, and so does a stick whose library MODERN could not read. Its tile says READY BY FOLDER. BROWSE then has two categories: **FOLDER**, the stick's folders and music files by name, and **TRACK**, every music file on the stick by name. SEARCH finds files by name. MODERN lists the files the XZ plays: MP3, AAC (.m4a, .aac, .mp4), WAV, AIFF and FLAC, down to the eighth folder level, and at most 10,000 in one folder.

```figure modern:folders-06-browse-load-chip BROWSE · FOLDER {modern}
A folder on a USB without a library, with a file touched.
1 @ 30,24 Source | The USB you are browsing. Tap to open SOURCE.
2 @ 30,110 FOLDER and TRACK | The two categories a USB without a library has.
3 @ 160,24 Folder | The folder you are in, with the one above it.
4 @ 120,100 Folder row | Push or tap to open it.
5 @ 240,138 File | A music file, by its name. A number at the right edge shows the deck it is on.
6 @ 700,213 LOAD | Load the touched file on the active deck, or on deck 1 or 2.
```

The stick opens as soon as its top folder is read, and each folder is read when you open it. The rest of the stick is read in the background: until it is done, TRACK and SEARCH show the files found so far and say STILL READING THE STICK when they find nothing yet. A large stick can take a few minutes.

Every music file the XZ plays loads on decks 1 to 4; Apple Lossless and video files do not play, as in CLASSIC. A file your DJ software has analysed on this stick, even one it did not export, brings its beat grid, waveform and hot cues, so SYNC and QUANTIZE work as for a library track. A file that was never analysed plays without them; while it plays, the XZ works out its waveform and saves it on the stick, as it does in CLASSIC. The decks show the file name as the title. MODERN itself writes nothing to such a stick: no HISTORY, TAG LIST or playlists. For those, or to see the files with the tags the XZ reads from them, open the stick in the CLASSIC browser: in BROWSE press [[MENU]] and push the encoder on **CLASSIC BROWSER**.

```gallery {modern}
modern:folders-01-source-reading USB 2 without a library, still being read
modern:folders-02-source-read USB 2 without a library, read
modern:folders-03-source-library-not-read USB 2 with a library MODERN could not read
modern:folders-04-browse-root The stick's top folder
modern:folders-05-browse-folder A folder: files by name
modern:folders-07-browse-info INFO of a file
modern:folders-08-browse-menu MENU with CLASSIC BROWSER
modern:folders-09-browse-folder-reading A folder being read
modern:folders-10-browse-folder-no-music A folder without music files
modern:folders-11-browse-track-reading TRACK while the stick is still being read
modern:folders-12-browse-track-reading-empty TRACK before any file is found
modern:folders-13-search-file-names SEARCH by file name
```

The **REAR USB** bar follows the loopback cable for [decks 3 and 4](four-decks):

| The bar says | What it means |
|---|---|
| DECK 3/4 CABLE | Decks 3 and 4 play through this port. While the cable is in, DJ software and rekordbox over a USB cable cannot connect there. Linked players and rekordbox over LAN still work. The LINK and library tiles mark their USB half with an amber cross and REAR USB IN USE. |
| DECKS 3/4 STARTING | Decks 3 and 4 are starting. |
| DECKS 3/4 STOPPED | Decks 3 and 4 could not start. The bar gives the reason. |
| NO DECK 3/4 CABLE | A computer can use this port. Decks 3 and 4 need the loopback cable here, from a top USB port. |
| FOR A COMPUTER | Four decks are not installed on this USB loader. A computer connects here. |

```gallery {modern}
modern:source-01-cable-in The loopback cable in USB 2: decks 3 and 4 play through the rear USB port
modern:source-03-cable-in-rekordbox The library link with the cable in: over LAN only
modern:source-04-cable-in-usb2-key USB 2 highlighted while it holds the cable
modern:source-05-cable-in-no-music The cable in, and no music stick in the other port
modern:source-08-starting Decks 3 and 4 starting
modern:source-09-failed Decks 3 and 4 could not start
modern:source-11-unreadable A stick whose library cannot be read
modern:source-none-connected Nothing connected
modern:source-stock-link LINK opens in the CLASSIC browser
modern:source-stock-export The library link opens in the CLASSIC browser
modern:source-unknown Before the sources have been read
modern:screen-source SOURCE opened before anything has been read
modern:r5-source-via-back SOURCE reached with [[BACK]] from the top of BROWSE
modern:r5-source-usb2-missing USB 2 asked for with nothing in it
modern:r5-browse-absent-usb2 BROWSE on a USB that has been removed: no old rows remain
```

## INFO {modern}

Press [[INFO]] on the play screen, or tap the INFO icon in the top bar, to see everything about a loaded track. Decks 3 and 4 show the same fields as decks 1 and 2, as long as the USB they were loaded from is connected. Their stars can be read here, not changed. Their tabs also have **UNLOAD**, which empties a paused deck; see [Unload deck 3 or 4](four-decks#unload-deck-3-or-4).

```figure modern:info-deck1-full INFO {modern}
INFO for deck 1's track.
1 @ 258,22 Deck tabs | Switch between the decks' tracks.
2 @ 610,22 Close | Back to where you were. [[INFO]] and [[BACK]] close it too.
3 @ 225,150 Artwork | The track's artwork, when the USB has it.
4 @ 222,275 RATING | The track's stars.
5 @ 395,128 Linked field | A field with an arrow opens BROWSE with every track that shares it. ARTIST, ALBUM, KEY, BPM and GENRE are linked.
6 @ 379,230 KEY and BPM | Tap to open the KEY or BPM category at this value.
7 @ 540,340 COMMENT | The comment saved with the track in your DJ software.
8 @ 110,370 SOURCE | Where the track came from.
9 @ 200,436 Deck strip | Both decks stay in view.
```

```gallery {modern}
modern:info-deck2-long-title Deck 2's track with a long title
modern:info-focus-key The highlight on KEY, ready to push
modern:info-focus-genre The highlight on GENRE
modern:info-list-highlight INFO for the track highlighted in a list, in its own tab
modern:info-not-loaded A deck with no track
modern:info-no-browse INFO when browsing is not available: fields are not linked
modern:info-long-strings Long names cut to fit
modern:screen-info INFO opened before anything has been read
```

## Browsing in CLASSIC {classic}

CLASSIC keeps the XZ's normal browse screens: the same lists, keys and menus the XDJ-XZ operating instructions describe. XZ Mods adds three things to them.

- **The key in every row.** Each track row shows up to three fields from the library exported to your USB inside the title cell. The default is the title, then the key, then the BPM.
- **Key before title.** With **KEY BEFORE TITLE** on, the key leads the row, so you can read keys down the list.
- **Key match colours.** With **KEY MATCH COLOURS** on, a leading key is green when it mixes with the master deck's key, amber when it is detuned against it, and grey otherwise.

The table header names what the player's own [[MENU]] click changes: **SORT** over the title column and **COLUMN** over the right-hand column. The STEMS and MODS buttons stay at the top right.

These additions only use tracks on a USB with an exported library. A track XZ Mods cannot match in the export keeps the player's own row, and a field the export does not have is left out.

### Filter by MY TAG {classic}

In MODERN, MY TAG is a row of the FILTER panel: see [Filter](browse#filter). In CLASSIC, the player's own TRACK FILTER lists only the tracks that carry a MY TAG:

1. Switch to CLASSIC with the button above [[LINK]]. See [Choose MODERN or CLASSIC](getting-started#choose-modern-or-classic).
2. Open a track list from the library exported to your USB.
3. Hold [[TRACK FILTER]] for a second. The conditions screen opens.
4. Choose the MY TAG entries you want, and any BPM, key, rating or colour conditions.
5. Press [[TRACK FILTER]] to turn the filter on or off.

You can also set the conditions in your DJ software before you export. The player keeps them on each USB. MY TAG entries come from your DJ software: tracks you tag there show up here after you export them again.

## Browse settings

```nav nav-a-browse-settings Browse settings
```

| Setting | MODS | What it does | Default |
|---|---|---|---|
| `browse_preview` | PREVIEW tile in MODERN browse | Shows the preview waveform column in MODERN browse | Hidden |
| `browse_traffic` | **SCREEN**, KEY MATCH COLOURS | Colours keys that mix with the master deck's key, in both interfaces, and lights their rows in MODERN | On |
| `browse_key_prefix` | **SCREEN**, KEY BEFORE TITLE | Puts the key first in each CLASSIC browse row | On |
| `browse_1`, `browse_2`, `browse_3` | none | The three fields in each CLASSIC browse row, in order. Each is TITLE, ARTIST, KEY or BPM | TITLE, KEY, BPM |
| `modern_browse_columns` | COLUMNS in the MODERN [[MENU]] panel | The columns of the MODERN track list. TITLE always shows | Automatic |

MODS has no control for the three CLASSIC row fields in this version. They keep the values stored on the USB. In MODERN, choose columns from the [[MENU]] panel instead.

## If browsing goes wrong

```nav nav-a-browse-recovery If browsing goes wrong
```

| You see | What to do |
|---|---|
| USB1 IS NOT CONNECTED or USB2 IS NOT CONNECTED | Insert the USB, or pick another source |
| USB SOURCE CHANGED: SELECT TRACK AGAIN | The USB changed while you chose. Highlight the track again |
| LOAD LOCK: DECK 1 IS PLAYING (or another deck) | LOAD LOCK is on and that deck plays. Pause it, or turn LOAD LOCK off in UTILITY |
| USB STARTING / DECK 1 LOADS WHEN READY (or DECK 2) | The stick went in a moment ago. Wait: the track loads by itself when the player is ready |
| THAT DECK CANNOT LOAD THIS TRACK | Load it on another deck |
| DECKS 1/2 CANNOT LOAD THIS FILE: TRY DECK 3 OR 4 | Decks 1 and 2 cannot take this file from a USB without a library, for example because its path on the stick is too long. Load it on deck 3 or 4 |
| NOT IN DEVICE LIBRARY: LOAD ON DECK 3 OR 4 | Decks 1 and 2 cannot take this track from Device Library Plus, for example because its file path is too long. Load it on deck 3 or 4, or export it to the Device Library from your DJ software |
| HUB DRIVE NEEDS DECK 3 OR 4 | Decks 1 and 2 play from one stick on a USB hub, the one marked DECKS 1/2 in SOURCE. Load this track on deck 3 or 4 |
| USB 1B: SAFE TO REMOVE | The stick is ejected. Pull it out |
| USB 1B IS IN USE: NOT EJECTED | Something still reads the stick. Try again in a moment |
| USB 1A PLAYS ON DECKS 1/2: USE USB STOP | This stick is not ejected alone. USB STOP stops every stick on its port |
| LOAD FROM THIS LIST IS OFF | Load from a track list instead |
| LINK BROWSING IS NOT AVAILABLE YET or COMPUTER BROWSING IS NOT AVAILABLE YET | Switch to CLASSIC to browse that source |
| TOUCH CANNOT OPEN THIS YET: PUSH THE ENCODER | Highlight the tile and push the encoder |
| PLAYLIST CHANGE NOT APPLIED | Try again. If the USB is read-only or full, the notice says so |
