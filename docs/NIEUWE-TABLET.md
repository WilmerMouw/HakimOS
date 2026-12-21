# HakimOS op een andere tablet zetten

## Wat vanzelf meeschaalt
- Het scherm: HakimOS tekent altijd op een vaste "logische" grootte (korte kant 600 tot 800 punten, de lange kant volgt de verhouding van het scherm) en schaalt dat naar het echte scherm. Dus 4:3, 16:10 en 16:9, 7 tot 12 inch: alles past. Staand gebouwde panelen worden automatisch liggend gedraaid.
- Aanraking: de aanraakchip wordt herkend aan zijn eigenschappen (niet aan de naam) en de coördinaten worden meeschaald.
- Helderheid, batterij en USB-kabel: de juiste bestanden in `/sys` worden zelf gezocht (backlight, power_supply, udc).
- De tablet meldt zich bij de pc met een eigen id, naam en schermgrootte; de pc onthoudt per tablet de indeling.

## Als het scherm net verkeerd staat
Maak op de tablet `/mnt/tabdata/display.conf` (tekst, een instelling per regel):
```
rotate 270
short 720
```
- `rotate` 0, 90, 180 of 270 als het beeld of de aanraking verkeerd om staat.
- `short` (480 tot 1000) is de logische korte kant: lager = alles groter, hoger = alles kleiner.

## Wat per tablet apart moet (kan ik niet voor je schaalbaar maken)
HakimOS draait als programma in een eigen mini-Linux dat in de opstartpartitie staat. Per model heb je daarvoor nodig:
1. Een Linux-kernel die voor dat model het scherm (DRM), de aanraking en USB-gadget (ADB) aan de praat krijgt, met bijbehorende device tree. Android-tablets van Samsung, Lenovo, enz. hebben elk andere chips; de TWRP-herstelkernel van dat model is meestal het snelste beginpunt.
2. De juiste opstartpartitie (bij de Tab E is dat `KERNEL`, mmcblk0p20) en een ontgrendelde bootloader.
3. Voor wifi, Bluetooth en de Lahoux-camera: firmware en kernelmodules van dat model (staan bij de Tab E in `/mnt/tabdata`).
4. Maak een volledige back-up van alle partities (zeker `efs`) voordat je iets schrijft.

Met `make_bootimg.py` maak je het opstartbeeld van de herstelkernel van het nieuwe model plus de HakimOS-programma's. Bouw de tablet-app voor een andere processor (bijv. arm64) door `build_tablet.py` aan te passen.

## Camera (Tab E, work in progress)

The mainline kernel on the SM-T560 exposes the cameras as V4L2 (`/dev/video0`, driver `sc7730-dcam`, NV12/NV16) with the sensors `s5k4ecgx` (rear) and `sr200pc20m` (front). Streaming fails (`STREAMON: ENOENT`) because the rear sensor needs its register table `s5k4ecgx/init.bin` in the firmware path, and that file is a Samsung blob that is not in this repository. A LineageOS gtelwifi system image does not contain it either (the blobs live in a separate vendor tree). It has to come from the stock Samsung firmware for the SM-T560. Planned afterwards: a capture service on the tablet, a Windows 11 virtual camera on the PC (for Discord) and a mirror widget on the tablet itself.
