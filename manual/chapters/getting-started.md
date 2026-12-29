---
interface: both
settings: interface
---

XZ Mods is software for the XDJ-XZ that starts from a USB stick. It adds a MODS menu, stems you can mute live, custom beat jump, four decks over a loopback cable, DJ profiles, themes and games. It can also replace the whole play screen with its own MODERN interface.

## What changes and what stays the same

XZ Mods runs from the USB. Start the player without the USB and it is as it was.

```nav utility What changes and what stays the same
```

- The player picks up the XZ Mods loader (`autoexec.bin`) from the USB at start and runs XZ Mods from there.
- Your music, the library your DJ software exported and your playlists stay as they are. XZ Mods adds its own folders beside them.
- The player's own settings are still there. Hold [[MENU]] to open UTILITY, as without XZ Mods.
- Settings you change in MODS are saved on the USB, so they travel with it to another XZ running XZ Mods.

### Start without XZ Mods

1. Switch the player off.
2. Start it without the XZ Mods USB, or with a USB that has no `autoexec.bin` on it.

The player starts without XZ Mods. Plug the XZ Mods USB back in and start again to load XZ Mods. If you play from a separate music stick, that stick works without XZ Mods as before.

## What you need

| Item | What you need |
|---|---|
| Player | XDJ-XZ on firmware 1.26. No other firmware version is supported |
| Computer | 64-bit Windows with WebView2, or a Mac with macOS 14 or later, to prepare the USB |
| Stems | Made on a Windows computer or an Apple silicon Mac. An Intel Mac can import stems made elsewhere |
| USB | A USB stick for the loader. It can be your music USB, or a separate loader stick |
| Four decks | A USB-B to USB-A cable. See [Four decks](four-decks#what-you-need) {experimental} |

The app gets and checks the files it needs. Nothing from the player's maker is included in the XZ Mods download.

If a download is interrupted or fails verification, the app makes up to three attempts. Each attempt starts again and must pass the same size and checksum checks. If it still fails, the error distinguishes an incomplete download from a checksum mismatch. Check your connection and try again. If it continues, include that error when reporting the problem.

> **Caution.** Test every new USB at home before you use it in a set.

## Prepare a USB

You prepare the USB in the XZ Mods app on your computer. It does not format the drive or touch your music.

1. Install the XZ Mods app and open it.
2. Plug in your USB. The app finds it and opens it. With several USBs plugged in, choose yours from the list.
3. Choose **Install XZ Mods**.
4. Follow the short guide: your DJ profile, the screen the XZ starts with, then a checklist of what it will write. **Back** returns to the step before.
5. Choose **Write to USB**, then **Eject USB**.

```figure app:install-review XZ Mods app · Install XZ Mods
The checklist before the write. Music, playlists and prepared stems are never touched.
1 @ 605,238 Loader | XZ Mods itself.
2 @ 747,284 Games | Free games, only if you add them. A fresh USB gets none.
3 @ 559,330 Interface | The screen the XZ starts with.
4 @ 895,716 Write to USB | Writes everything in the checklist.
```

Every step of the app is in [The XZ Mods app](desktop-app#usb). To add stems to your tracks, see [Stems](stems).

## First start

```nav b-first-menu First start
```

1. Plug the USB into **USB 1** or **USB 2** on the top of the XDJ-XZ.
2. Switch the player on.
3. Wait for XZ Mods to start. Load a track as usual and check it plays.
4. Press [[MENU]] on the play screen, or touch **MODS** at the top right, to open the MODS menu. HOME is the first page.

Plug the USB in before you switch the player on. An XZ that is already on keeps playing when you plug it in, and loads XZ Mods the next time you switch it on. In the app, **Restart a running XZ on plug-in** changes that for the USB you write: see [Install or update XZ Mods](desktop-app#install-or-update-xz-mods).

If you use a separate loader stick, keep it in until XZ Mods has started. Keep the USB with your music and stems in while you play.

### MODERN on first start {modern}

MODERN draws the whole play screen. The player's controls work as before, and the top bar adds a few buttons.

```figure modern:play-full MODERN · Play screen
The MODERN play screen with a track on each deck.
1 @ 772,32 MODS | Opens the MODS menu, like a short press of MENU.
2 @ 708,32 STEMS | Steps the stem buttons through their places, and hides them.
3 @ 603,32 DECKS | Chooses two or four decks.
4 @ 62,105 Deck lanes | One waveform lane per deck, with its source and key.
5 @ 200,288 Deck panel | The track, time, tempo and BPM of each deck.
```

The rest of the play screen is in [The play screen](play-screen).

### CLASSIC on first start {classic}

CLASSIC keeps the XZ's normal play screen and adds MODS to it. Touch **MODS** at the top right, or press [[MENU]], to open the menu. A classic theme can restyle the screen. See [Screen, interfaces and themes](screen-and-themes).

```nav physical-above-link CLASSIC on first start {classic}
```

## Choose MODERN or CLASSIC

The XZ starts in the interface saved on the USB. You choose it in the app before the first start, and you can change it on the player at any time. Nothing else changes when you switch. Your settings, stems and decks stay as they are.

| Interface | What you see |
|---|---|
| MODERN | XZ Mods draws the whole screen: bigger waveforms, a browse sidebar and a stems row with mute buttons. Marked Beta in the app |
| CLASSIC | The XZ's normal play screen, with MODS added. Classic themes can restyle it |

A new USB starts in MODERN unless you choose CLASSIC in the app.

```figure app:install-screen XZ Mods app · Install XZ Mods
Choose the screen the XZ shows: MODERN or CLASSIC.
1 @ 501,489 MODERN | XZ Mods draws the whole screen.
2 @ 1040,364 CLASSIC | The XZ's normal screen with MODS added.
```

### Switch on the player

There are two ways to switch.

- Press the button above [[LINK]]. Out of the box it switches between MODERN and CLASSIC, and the screen says which one you are in. You can give it another job in **PLAY** › **BUTTON ABOVE LINK**.
- Open MODS, go to **SCREEN** and choose **CLASSIC** or **MODERN** under **INTERFACE**.

```nav physical-above-link Switch on the player | The button above LINK
interface-choice | MODS › SCREEN › INTERFACE
```

```figure classic:theme-{look}-screen MODS · SCREEN
INTERFACE is the first choice on the SCREEN page.
1 @ 200,53 INTERFACE | The interface the XZ shows. The change saves to the USB.
2 @ 199,140 CLASSIC | The XZ's normal screen with MODS.
3 @ 329,140 MODERN | The full-screen XZ Mods layout.
4 @ 239,164 THEME | Sets the CLASSIC play screen theme. MODS keeps its layout in both interfaces.
5 @ 165,425 Explanation | What the highlighted choice does.
6 @ 715,442 Save state | Confirms the change is saved to the USB.
```

> **Tip.** Press [[MENU]] on either play screen to open MODS. Turn and push the encoder to choose a setting and press [[BACK]] to go up a level. Hold [[MENU]] for UTILITY.

## Updating

There are two things to update, and they update separately.

```nav updates Updating
```

| What | How |
|---|---|
| The app on your computer | The app checks at launch and offers the update, on Windows and on a Mac. See [App updates](desktop-app#app-updates) |
| XZ Mods on your USB | Open the USB in the app. When it says **Update available**, choose **Update USB**. The app backs up the old loader first |
| XZ Mods over the network | Send the update from the app and download it on the player. See [Updates over the network](connect#updates-over-the-network) {experimental} |

> **Caution.** Updating the app does not change the USB. After an app update, open the USB page and choose **Update USB**.

Music, your exported library and your saved settings stay in place through an update. A USB built with **Keep this version on the USB** stays on its build and ignores network updates. See [XZ Mods version](desktop-app#xz-mods-version).

If something does not work after an update, see [Messages and troubleshooting](troubleshooting).
