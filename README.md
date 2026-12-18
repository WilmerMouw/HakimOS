# HakimOS

Maakt van een oude Samsung-tablet een Stream Deck voor je pc: volume (ook per programma), microfoon, media, apps en sneltoetsen. De tablet draait mainline Linux met alleen deze app en hangt via USB aan de pc.

## Wat het kan

- Tabbladen met knoppen, sliders en draaiknoppen, zelf in te delen
- Volume van Windows, de microfoon en losse programma's
- Media bedienen, websites en programma's openen, sneltoetsen, pc vergrendelen
- **Studio**: editor op de pc, wijzigingen staan meteen op de tablet
- Geluid bij aanraken, met de volumeknoppen van de tablet harder of zachter

## Onderdelen

| Map / bestand | Wat |
|---|---|
| `agent/` | Rust-programma op de pc: voert acties uit, stuurt de indeling en status naar de tablet, serveert Studio |
| `agent/src/studio.html` | Studio, de editor waarin je knoppen sleept en instelt |
| `shell/` | De interface op de tablet (C + LVGL, DRM + evdev). Draait ook als venster op Windows |
| `profiles/default.json` | De standaardindeling |
| `make_bootimg.py` | Maakt een boot-image met de app, op basis van een mainline TWRP-image |
| `tools/grab.py` | Screenshot van wat de tablet nu toont |

## Ondersteund

- **Samsung Galaxy Tab E 9.6 (SM-T560)**: werkt. Niet de SM-T560NU, dat is andere hardware.
- Samsung Galaxy Tab S2 9.7 (SM-T813): gepland.
- Pc: Windows 11. Linux-ondersteuning in de agent is onaf en ongetest.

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

Dit installeert naar `%USERPROFILE%\tabdeck`, start de agent bij het inloggen en zet "HakimOS Studio" op je bureaublad.

## Op de tablet zetten

> **Let op:** dit vervangt de Android-kernel. Android start daarna niet meer en een fout kan de tablet onbruikbaar maken. Maak eerst backups, vooral van `efs`.

1. Flash de mainline TWRP uit [denizkoekden/gtelwifi-mainline](https://github.com/denizkoekden/gtelwifi-mainline) op de recovery-partitie.
2. Kopieer in TWRP via adb `KERNEL` (`mmcblk0p20`), `RECOVERY` (`mmcblk0p21`) en `efs` (`mmcblk0p17`) naar je pc.
3. Maak het image: `python make_bootimg.py RECOVERY-twrp.img build/tabdeck-boot.img`
4. Test het eerst op de recovery-partitie. Werkt het, schrijf het dan naar `KERNEL` en zet TWRP terug op recovery.

Kernel, device tree en ramdisk komen uit die TWRP (GPL-2.0) en zitten niet in deze repo.

## Extensies

Extensies voegen widgets en knoppen toe (weer, muziek met cover, tekenen op je pc, wereldkaart, equalizer, ...).
Open **Studio > Extensie-winkel** om er een te installeren of bij te werken. De lijst met beschrijving,
installatiegids, vereisten, schermafbeeldingen en wijzigingen staat in [registry/](registry/README.md).

Zelf een extensie maken: zie een voorbeeld in `extensions/`, verhoog `version` in `manifest.json` en draai
`python tools/make_registry.py` om het register en de zips opnieuw te maken.
