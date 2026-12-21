# HakimOS op de Samsung Galaxy Tab S2 (SM-T813)

Zo is het gedaan (en zo kun je het herhalen). Alles blijft terug te draaien: Android staat nog in de systeempartitie.

1. Zet OEM-ontgrendeling aan (Ontwikkelaarsopties) en ontgrendel de bootloader in downloadmodus (wist de tablet, Knox-garantiebit gaat dicht).
2. Flash de officiële TWRP voor `gts210vewifi` met Odin (Auto Reboot uit), start direct in TWRP (Volume omhoog + Home + Aan/uit).
3. Maak vanuit TWRP een back-up van alle kleine partities (`adb exec-out dd if=/dev/block/bootdevice/by-name/<naam>`), bewaar vooral `efs`, `persist`, `modemst1/2`, `boot`.
4. Bouw: `python build_tablet.py` en `python make_bootimg.py <recovery.img uit de TWRP-tar> build/hakimos-gts210.img shell/init-gts210.sh 33554432`.
5. Schrijf het beeld naar de **boot**-partitie (`dd ... of=/dev/block/mmcblk0p18`, controleer de naam met `PARTNAME=boot`). TWRP blijft op de herstelpartitie (Volume omhoog + Home + Aan/uit).

Wat voor dit model nodig was:
- Scherm: geen DRM maar de oude framebuffer (`/dev/graphics/fb0`, 2048x1536, RGBA): `shell/device.c` valt daarop terug.
- Aanraking: de chip staat een kwartslag gedraaid; wordt automatisch herkend. Eventueel `touch_flip` in `display.conf` (1 = x spiegelen, 2 = y spiegelen).
- Het scherm wordt 2x verkleind getekend (1024x768) en geschaald.
- De kernel kent alleen het oude `lzma`-formaat voor de ramdisk (geen xz): `make_bootimg.py` houdt het formaat van het origineel aan.
- Aansluiten op de pc: de kabelstand komt uit `android_usb/state` en de stroomingang (`usb`).

- Geluid (luidspreker): werkt. De audio-DSP start pas als je de firmware van de `modem`-partitie (mmcblk0p33) laadt (`echo 1 > /sys/kernel/boot_adsp/boot`); dan verschijnt de geluidskaart. De routing naar de luidspreker komt uit Samsungs eigen `mixer_paths.xml` (pad `speaker`); belangrijk zijn ook `AD STO1 Clk Sel` / `DA STO Clk Sel` = `clk_i2s1_track`. `shell/mix.c` is een klein mixer-hulpprogramma (zonder dit werd het stil). Zie `shell/init-gts210.sh`.

Bluetooth: de kernel van dit model heeft geen `hci_uart`/`hci_smd` (geen HCI-lijndiscipline, geen `vhci`), dus er komt geen `hci0`, ook al is de chip (Qualcomm ROME aan `ttyHS0`) aan te zetten via rfkill. Hiervoor is een eigen kernel of een Bluetooth-stack in userspace nodig.

Nog niet gedaan op dit model: wifi (stock `wlan.ko`, SDIO) en de Lahoux-camera.
