# HakimOS

**Nederlands** | [English](README.md)

Maakt van een oude Android-tablet een Stream Deck voor je Windows-pc. De tablet start direct in de app op een minimaal mainline Linux-systeem (zonder Android) en hangt via USB aan de pc. Een klein programma op de pc doet het echte werk, zodat de tablet licht en snel blijft.

## Wat het kan

- **Bediening**: tabbladen met knoppen, sliders en draaiknoppen die je zelf indeelt. Windows-volume, microfoon, volume per programma (met niveaubalkjes), mediatoetsen, programma's en websites openen, sneltoetsen, pc vergrendelen.
- **Studio**: sleep-editor op de pc met uitklapmenu's. Wijzigingen staan meteen op de tablet. Per widget pictogrammen, emoji, eigen plaatjes, kleuren en groottes, plus thema's (ook per tabblad).
- **Extensies**: installeren, bijwerken en verwijderen via de ingebouwde winkel.
  - Weer met animaties (regen, sneeuw, mist, onweer, zon, maan)
  - Muziek met albumcover als achtergrond
  - Live vliegtuigenkaart, pc-monitoring (processor, videokaart, geheugen, schijf, netwerk)
  - Tweede scherm (spiegelt een pc-monitor), tekenen op je pc-scherm (1 vinger tekent, 2 wijzen, 3 wissen)
  - Soundboard, equalizer-presets, downloads, agenda, pomodoro, werkomgevingen, willekeurig spel starten, programmeer-sneltoetsen
- **Op de tablet**: spelletjes (dobbelsteen, munt, reactie, boter-kaas-en-eieren, memory), de Hakim-mascotte en intro, geluid bij aanraken, de fysieke aan/uit- en volumeknoppen.
- **Koppelen**: de pc onthoudt je tablets. Een onbekende tablet opent deze pagina. Tabbladen wisselen automatisch per programma en je kunt een tabblad exporteren en importeren.
- Extensies draaien alleen zolang hun tabblad open staat, dus er kost niets prestaties als je er niet naar kijkt.

## Onderdelen

| Map / bestand | Wat |
|---|---|
| `agent/` | Rust-programma op de pc: voert acties uit, stuurt de indeling en status naar de tablet, streamt het gespiegelde scherm, tekent de overlay, serveert Studio |
| `agent/src/studio.html` | Studio, de editor |
| `shell/` | De interface op de tablet (C + LVGL, DRM + evdev). Draait ook als venster op Windows |
| `extensions/` | De extensies. Elke heeft een `manifest.json` |
| `registry/` | Het register dat de winkel in Studio leest: zips, beschrijvingen, schermafbeeldingen, wijzigingen |
| `profiles/default.json` | De standaardindeling |
| `make_bootimg.py` | Maakt een boot-image met de app, op basis van een mainline TWRP-image |
| `tools/` | `grab.py` (screenshot van de tablet), `make_registry.py` (maakt het register opnieuw) |

## Ondersteund

- **Samsung Galaxy Tab E 9.6 (SM-T560)**: werkt. Niet de SM-T560NU, dat is andere hardware.
- Samsung Galaxy Tab S2 9.7 (SM-T813): gepland.
- Pc: Windows 11. Linux-ondersteuning in de agent is onaf en ongetest.

De tablet heeft in deze opzet geen Bluetooth of Wi-Fi, dus alles gaat via USB.

## Bouwen (Windows)

Nodig: Rust, Python 3 en git.

```powershell
rustup toolchain install stable-x86_64-pc-windows-gnu
pip install ziglang
python build.py          # agent + desktop-shell -> build/
python build_tablet.py   # shell voor de tablet (armv7)
```

## Installeren op de pc

Zet Android platform-tools (adb) in `build/platform-tools/` en draai:

```powershell
.\install.ps1
```

Dit installeert naar `%USERPROFILE%\tabdeck`, start de agent bij het inloggen en zet een Studio-snelkoppeling op je bureaublad. Open Studio via die snelkoppeling.

## Op de tablet zetten

> **Let op:** dit vervangt de Android-kernel. Android start daarna niet meer en een fout kan de tablet onbruikbaar maken. Maak eerst backups, vooral van `efs`.

1. Flash de mainline TWRP uit [denizkoekden/gtelwifi-mainline](https://github.com/denizkoekden/gtelwifi-mainline) op de recovery-partitie.
2. Kopieer in TWRP via adb `KERNEL` (`mmcblk0p20`), `RECOVERY` (`mmcblk0p21`) en `efs` (`mmcblk0p17`) naar je pc.
3. Maak het image: `python make_bootimg.py RECOVERY-twrp.img build/tabdeck-boot.img`
4. Test het eerst op de recovery-partitie. Werkt het, schrijf het dan naar `KERNEL` en zet TWRP terug op recovery.

Kernel, device tree en ramdisk komen uit die TWRP (GPL-2.0) en zitten niet in deze repo.

## Extensies

Open **Studio > Extensie-winkel** om een extensie te installeren of bij te werken. De lijst met beschrijving, installatiegids, vereisten, schermafbeeldingen en wijzigingen staat in [registry/](registry/README.md). De winkel leest het register van GitHub en gebruikt de kopie die met HakimOS is geïnstalleerd als GitHub niet bereikbaar is.

Zelf een extensie maken: kopieer een voorbeeld uit `extensions/`, verhoog `version` in `manifest.json` en draai `python tools/make_registry.py` om het register en de zips opnieuw te maken.

Een extensie kan programma's op je pc draaien, dus installeer alleen extensies van mensen die je vertrouwt.
