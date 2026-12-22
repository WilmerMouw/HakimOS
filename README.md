# HakimOS

[Nederlands](README.nl.md) | **English**

Turns an old Android tablet into a Stream Deck-style control surface for your Windows PC. The tablet boots straight into the app on a minimal mainline Linux system (no Android) and connects to the PC over USB. A small agent on the PC does the real work, so the tablet stays light and fast.

## What it does

- **Controls**: tabs with buttons, sliders and knobs you arrange yourself. Windows volume, microphone, per-app volume (with level meters), media keys, launching programs and websites, shortcuts, locking the PC.
- **Studio**: a drag-and-drop editor on the PC with drop-down sections. Changes show up on the tablet instantly. Per-widget icons, emoji, your own images, colors and sizes, plus themes (also per tab).
- **Extensions**: add widgets and features (weather, music, monitoring, drawing, and more). Install, update and remove them from the built-in store.
- **On the tablet**: games (dice, coin, reaction, tic-tac-toe, memory), the Hakim mascot and intro, touch sounds, hardware power and volume keys.
- **Pairing**: the PC remembers your tablets. An unknown tablet opens this page. Tabs can switch automatically per program, and a tab can be exported and imported.
- Extensions only run while their tab is open, so nothing costs performance when you are not looking at it.

## Parts

| Folder / file | What |
|---|---|
| `agent/` | Rust program on the PC: runs actions, sends the layout and state to the tablet, streams the screen mirror, draws the overlay, serves Studio |
| `agent/src/studio.html` | Studio, the editor |
| `shell/` | The interface on the tablet (C + LVGL, DRM + evdev). Also runs as a window on Windows |
| `extensions/` | The extensions. Each one has a `manifest.json` |
| `registry/` | The extension registry the Studio store reads: zips, descriptions, screenshots, changelogs |
| `profiles/default.json` | The default layout |
| `make_bootimg.py` | Builds a boot image with the app, based on a mainline TWRP image |
| `tools/` | `grab.py` (screenshot of the tablet), `make_registry.py` (rebuilds the registry) |

## Supported

- **Samsung Galaxy Tab E 9.6 (SM-T560)**: works. Not the SM-T560NU, which is different hardware.
- Samsung Galaxy Tab S2 9.7 (SM-T813): planned.
- PC: Windows 11, or Ubuntu with fewer features (see [Install the Studio on Linux](#install-the-studio-on-linux-ubuntu)).

The tablet has no Bluetooth or Wi-Fi in this setup, so everything goes over USB.

## Build (Windows)

You need Rust, Python 3 and git.

```powershell
rustup toolchain install stable-x86_64-pc-windows-gnu
pip install ziglang
python build.py          # agent + desktop shell -> build/
python build_tablet.py   # shell for the tablet (armv7)
```

## Install on the PC

Put the Android platform-tools (adb) in `build/platform-tools/`, then run:

```powershell
.\install.ps1
```

This installs to `%USERPROFILE%\tabdeck`, starts the agent at login, and puts a Studio shortcut on your desktop. Open Studio from that shortcut.

## Install the Studio on Linux (Ubuntu)

The agent and Studio also run on Ubuntu (22.04 or newer, with PipeWire, the default since 22.10). The tablet side is the same: you put HakimOS on the tablet as described below, and plug it into the Linux PC over USB.

**1. Get the code**

```bash
sudo apt-get install -y git
git clone https://github.com/WilmerMouw/HakimOS.git
cd HakimOS
```

**2. Run the installer** (asks for your sudo password once, then needs a few minutes to build):

```bash
bash install-linux.sh
```

It installs these packages: `build-essential pkg-config curl git adb xdotool wireplumber pipewire-pulse python3 playerctl pulseaudio-utils`, installs Rust (via rustup) if you do not have it, builds the agent, copies everything to `~/.local/share/hakimos`, and starts the agent as a systemd user service at login. A **HakimOS Studio** entry appears in your app menu.

**3. Open Studio** from the app menu, or run `~/.local/share/hakimos/bin/tabdeck-agent --studio`. It opens in your default browser.

**4. Connect the tablet**: plug in the USB cable and accept "Allow USB debugging" if the tablet asks. `adb devices` should list it.

What works on Linux, and what does not yet:

| Works | Windows only (for now) |
|---|---|
| Studio, layouts, tabs, themes, buttons, shortcuts (via `xdotool`, X11 session), launching programs and websites, locking the PC, system volume and microphone (via `wpctl`), games and other extensions that do not need PowerShell | Per-app volume and level meters, tab switching per program, screen mirror (second monitor), drawing on the PC screen, audio output switching, Discord screen sharing of the tablet |

You do **not** need PowerShell on Linux. The extensions weather, PC monitor, calendar, downloads, Pomodoro, world map, soundboard and music have a Python version (`python3` is already on Ubuntu) that is used automatically. Music needs `playerctl` (the installer adds it, no cover art yet; the soundboard uses `paplay`). Not on Linux yet: equalizer, game launcher, work environment.

Note: the Linux version could not be tested on a real Ubuntu machine yet. If something fails, open an issue with the output of `journalctl --user -u hakimos-agent`.

To remove it again: `systemctl --user disable --now hakimos-agent` and delete `~/.local/share/hakimos`.

## Put it on the tablet

> **Warning:** this replaces the Android kernel. Android will no longer start, and a mistake can brick the tablet. Make backups first, especially of `efs`.

1. Flash the mainline TWRP from [denizkoekden/gtelwifi-mainline](https://github.com/denizkoekden/gtelwifi-mainline) to the recovery partition.
2. In TWRP, copy `KERNEL` (`mmcblk0p20`), `RECOVERY` (`mmcblk0p21`) and `efs` (`mmcblk0p17`) to your PC over adb.
3. Build the image: `python make_bootimg.py RECOVERY-twrp.img build/tabdeck-boot.img`
4. Test it on the recovery partition first. If it works, write it to `KERNEL` and put TWRP back on recovery.

The kernel, device tree and ramdisk come from that TWRP (GPL-2.0) and are not in this repo.

## Extensions

Open **Studio > Extension store** to install or update an extension. The list, with description, install guide, requirements, screenshots and changelog, is in [registry/](registry/README.md). The store reads the registry from GitHub and falls back to the copy installed with HakimOS when it cannot reach it.

To make your own: copy an example from `extensions/`, raise `version` in `manifest.json`, and run `python tools/make_registry.py` to rebuild the registry and zips.

An extension can run programs on your PC, so only install extensions from people you trust.

## Commando's, klembord en geluidsuitgang

- **Commando-knop:** in de Studio kies je bij een knop *Commando uitvoeren (cmd of PowerShell)*. Het draait onzichtbaar op de pc; de tablet toont daarna kort *Klaar* of *Fout* met de laatste regel uitvoer. Na 25 seconden wordt het gestopt.
- **Klembord:** widget met de laatste 20 gekopieerde teksten (alleen in het geheugen). Tik op een regel om hem weer te kopiëren. Wachtwoordmanagers die hun kopie als geheim markeren worden overgeslagen.
- **Geluidsuitgang:** widget om het standaard geluidsapparaat van Windows te kiezen, en een knop *Geluid wisselen* die naar het volgende apparaat gaat. Windows moet de apparaten als aparte uitgangen kennen.

## Veel meer instelbaar (Studio)

Alles hieronder stel je in via de Studio; het staat in het profiel (`default.json`).

- **Per onderdeel** (`look, opacity, border, borderColor, radius, glow, glowColor, color2, gradH, pressColor, pressScale, textColor, valueColor, valueSize, iconColor, labelPos, upper`) en gedrag (`confirm, confirmText, doneText, cooldown, silent, longAction, hidden, step`). Een knop met actie `page:N` springt naar tabblad N.
- **Per tabblad**: `hideTab, tabColor, tabTextColor, tabIcon, gap, radius, look`.
- **Hele tablet** (`ui`): `tabPos, tabHeight, tabFont, tabStyle, showClock, clock24, showBattery, showStatus, statusSize, startPage, idleReturnMin, dimAfterSec, dimLevel, toastSec, toastPos`.
- **Beginscherm zonder pc** (`launcher`): titel, ondertitel, kleuren, tegelgrootte, per app naam/kleur/verbergen.
- Klembord- en geluidsuitgang-widgets: titel, regelhoogte, tekstgrootte, kleuren, apparaten verbergen.

## Tabletscherm delen in Discord

Maak een knop "Tabletscherm delen in Discord" (actie `share.open`). Die opent op de pc een venster "HakimOS tablet" (`http://127.0.0.1:8788/tablet`) met het beeld van de tablet (ongeveer 6 beelden per seconde, alleen zolang het venster open is). Deel dat venster in Discord via Scherm delen, tabblad Vensters.

Andere tablet of ander scherm: zie [docs/NIEUWE-TABLET.md](docs/NIEUWE-TABLET.md).

## Hé Hakim (voice, Dutch)
Say "hé Hakim, open Spotify", "volume op 30", "volgende nummer" or a button's name. The tablet listens (`shell/micd.c`), the PC understands it with [Vosk](https://alphacephei.com/vosk/) (Dutch model, offline, CPU only) and runs it (`agent/src/hakim.rs`).
- Once: `tools/get-vosk.ps1` (97 MB: a Dutch and an English speech model), then `install.ps1`. Turn it on in Studio, or add a "Let Hakim listen" button.
- The recogniser starts when the tablet hears sound and closes after 15 seconds of silence, so idle costs no extra memory.
- "open ..." works for every program and game on the PC (Start menu, Store, desktop, Steam, Epic, GOG, installed programs). An unknown name is searched for only at that moment and then remembered (`hakim-apps.json`); the first time he learns how all names sound (about 1.5 minutes).
- He only wakes up for "(hé) Hakim" at the start of a sentence.
- Sums (offline) and questions: Wikipedia, Wikidata and Open-Meteo get only the words of the question, without a key or account; what has no short answer opens as a search in your browser. Can be turned off in Studio.
- Grey microphone in the top bar = waiting for "hé Hakim". Blue edge and the book Hakim = listening to a command. He answers in a speech bubble and with Windows' own Dutch voice, on the tablet or the PC (Studio setting). Sound and text are never stored.
- Windows only for now, tested on the Tab E. The tablet needs `micd` in `/mnt/tabdata/bt/`.
