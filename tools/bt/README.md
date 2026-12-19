# Bluetooth on the tablet

The tablet's kernel ships Bluetooth as modules, but the image has no room for them. So:

1. `.github/workflows/bt-modules.yml` builds the modules for the tablet's own kernel (Linux 7.3.1 + the gtelwifi patches,
   compiler feature checks pinned to clang 22.0.2, otherwise the symbol checksums do not match). Run it on GitHub and
   download the `bt-modules` artifact.
2. Copy `kpp ecc ecdh_generic bluetooth btbcm hci_uart hidp rfcomm bnep .ko` into `/bt/` on the tablet's data partition
   (`/dev/block/mmcblk0p26`, ext4) and `BCM43430A1.hcd` (from linux-firmware / RPi-Distro bluez-firmware) into `/bt/fw/brcm/`.
3. `shell/tablet-init.sh` mounts that partition at boot, loads the modules and starts `btaudiod`.

`btaudiod` (shell/btaudiod.c) is a small A2DP source: scan, pair and stream PC sound (captured by the agent, port 8791)
to Bluetooth earbuds. It uses libsbc (LGPL, shell/third_party/sbc).
