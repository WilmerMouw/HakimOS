# HakimOS

**Nederlands** | [English](README.md)

Maakt van een oude Android-tablet een Stream Deck voor je Windows-pc. De tablet start direct in de app op een minimaal mainline Linux-systeem (zonder Android) en hangt via USB aan de pc. Een klein programma op de pc doet het echte werk, zodat de tablet licht en snel blijft.

## Wat het kan

- **Bediening**: tabbladen met knoppen, sliders en draaiknoppen die je zelf indeelt. Windows-volume, microfoon, volume per programma (met niveaubalkjes), mediatoetsen, programma's en websites openen, sneltoetsen, pc vergrendelen.
- **Studio**: sleep-editor op de pc met uitklapmenu's. Wijzigingen staan meteen op de tablet. Per widget pictogrammen, emoji, eigen plaatjes, kleuren en groottes, plus thema's (ook per tabblad).
- **Extensies**: voegen widgets en functies toe (weer, muziek, monitoring, tekenen en meer). Installeren, bijwerken en verwijderen kan via de ingebouwde winkel.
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
- Pc: Windows 11, of Ubuntu met minder functies (zie [Studio installeren op Linux](#studio-installeren-op-linux-ubuntu)).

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

## Studio installeren op Linux (Ubuntu)

De agent en de Studio draaien ook op Ubuntu (22.04 of nieuwer, met PipeWire; dat is standaard sinds 22.10). Aan de tablet-kant verandert niets: je zet HakimOS op de tablet zoals hieronder staat en sluit hem met USB aan op de Linux-pc.

**1. Haal de code op**

```bash
sudo apt-get install -y git
git clone https://github.com/WilmerMouw/HakimOS.git
cd HakimOS
```

**2. Draai het installatieprogramma** (vraagt één keer je sudo-wachtwoord en bouwt daarna een paar minuten):

```bash
bash install-linux.sh
```

Het installeert deze pakketten: `build-essential pkg-config curl git adb xdotool wireplumber pipewire-pulse python3 playerctl pulseaudio-utils`, installeert Rust (via rustup) als je dat nog niet hebt, bouwt de agent, zet alles in `~/.local/share/hakimos` en start de agent bij het inloggen als systemd-gebruikersservice. In je app-menu komt **HakimOS Studio** te staan.

**3. Open de Studio** via het app-menu, of met `~/.local/share/hakimos/bin/tabdeck-agent --studio`. Hij opent in je standaardbrowser.

**4. Sluit de tablet aan**: steek de USB-kabel erin en kies "USB-foutopsporing toestaan" als de tablet dat vraagt. `adb devices` moet de tablet laten zien.

Wat werkt er op Linux, en wat nog niet:

| Werkt | Alleen Windows (voorlopig) |
|---|---|
| Studio, indelingen, tabbladen, thema's, knoppen, sneltoetsen (via `xdotool`, X11-sessie), programma's en websites openen, pc vergrendelen, systeemvolume en microfoon (via `wpctl`), spelletjes en andere extensies zonder PowerShell | Volume per programma en geluidsbalkjes, tabblad per programma, scherm spiegelen (tweede monitor), tekenen op het pc-scherm, geluidsuitgang wisselen, tabletscherm delen in Discord |

Je hebt op Linux **geen** PowerShell nodig. De extensies weer, pc-monitor, agenda, downloads, Pomodoro, wereldkaart, soundboard en muziek hebben een Python-versie (`python3` staat al op Ubuntu) die vanzelf gebruikt wordt. Muziek heeft `playerctl` nodig (het installatieprogramma voegt die toe, nog zonder hoesje; het soundboard gebruikt `paplay`). Nog niet op Linux: equalizer, spelstarter, werkomgeving.

Let op: de Linux-versie is nog niet getest op een echte Ubuntu-pc. Gaat er iets mis, open dan een issue met de uitvoer van `journalctl --user -u hakimos-agent`.

Weghalen: `systemctl --user disable --now hakimos-agent` en verwijder `~/.local/share/hakimos`.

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

## Hé Hakim (spraak)
Zeg "hé Hakim, open Spotify", "volume op 30", "volgende nummer" of de naam van een knop. De tablet luistert (`shell/micd.c`), de pc verstaat het met [Vosk](https://alphacephei.com/vosk/) (Nederlands, zonder internet, geen videokaart) en voert het uit (`agent/src/hakim.rs`).
- Eenmalig: `tools/get-vosk.ps1` (97 MB: een Nederlands en een Engels spraakmodel) en daarna `install.ps1`. Aanzetten in Studio bij "Hé Hakim (spraak)", of maak een knop "Hakim laten luisteren".
- De herkenner start pas als de tablet geluid hoort en sluit na 15 seconden stilte; in rust kost het geen extra geheugen.
- Grijze microfoon bovenin = hij wacht op "hé Hakim". Blauwe rand en het boekje Hakim = hij luistert naar je opdracht.
- Hij geeft antwoord in een tekstballon en met de Nederlandse stem van Windows, op de tablet of de pc (kies in Studio). Hij kent ook "hoe laat is het", "welke dag is het", "wie ben je" en "wat kan je".
- "open ..." werkt voor elk programma en elke game op de pc (startmenu, Store, bureaublad, Steam, Epic, GOG, geinstalleerde programma's). Kent hij de naam nog niet, dan zoekt hij pas op dat moment en onthoudt hij het (`hakim-apps.json`). De eerste keer leert hij in ongeveer anderhalve minuut hoe alle namen klinken.
- Hij wordt alleen wakker van "(hé) Hakim" aan het begin van een zin; andere spraak wordt niet uitgewerkt.
- Rekenen (zonder internet): "hoeveel is 25 keer 4", "20 procent van 150", "de wortel van 144", en daarna "keer twee".
- Opzoeken: "hoe hoog is de Eiffeltoren", "wie is ...", "wat voor weer wordt het morgen", "zoek op internet naar ...". Alleen de woorden van je vraag gaan dan naar Wikipedia, Wikidata of Open-Meteo; zonder kort antwoord opent hij een zoekopdracht in je browser. Uit te zetten in Studio.
- Geluid en tekst worden niet bewaard. Knoppen met een eigen commando (cmd/PowerShell) draaien alleen als hun naam vrijwel precies is verstaan.
- Nu alleen Windows, en getest op de Tab E.
