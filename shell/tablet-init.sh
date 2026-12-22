#!/system/bin/sh
# Runs as the "recovery" service in the tabdeck boot image: starts the shell instead of TWRP.
setprop sys.usb.config adb
sleep 3
echo 200 > /sys/class/backlight/backlight/brightness
# "Off": with a cable in the tablet cannot really power down (it boots again), so after Uitzetten it stays dark and idle until the power key.
mkdir -p /mnt/tabdata; mount -t ext4 -o ro /dev/block/mmcblk0p26 /mnt/tabdata 2>/dev/null
if [ -f /mnt/tabdata/off ]; then
    plugged=0; n=0
    while [ $plugged = 0 ] && [ $n -lt 16 ]; do
        [ "$(cat /sys/class/power_supply/smb347-usb/online 2>/dev/null)" = 1 ] && plugged=1
        [ $plugged = 0 ] && sleep 0.5; n=$((n+1))
    done
    if [ $plugged = 1 ]; then
        echo 0 > /sys/class/backlight/backlight/brightness
        dd if=/dev/input/event0 bs=24 count=1 of=/dev/null 2>/dev/null   # sc8830-keypad: blocks until the power key
        echo 200 > /sys/class/backlight/backlight/brightness
    fi
    mount -o remount,rw /mnt/tabdata 2>/dev/null; rm -f /mnt/tabdata/off; sync; mount -o remount,ro /mnt/tabdata 2>/dev/null
fi
# Bluetooth: the kernel modules and the chip firmware live on the data partition (there is no room for them in the image)
(
    mkdir -p /mnt/tabdata
    if { grep -q /mnt/tabdata /proc/mounts || mount -t ext4 -o ro /dev/block/mmcblk0p26 /mnt/tabdata 2>/dev/null; } && [ -f /mnt/tabdata/bt/bluetooth.ko ]; then
        echo /mnt/tabdata/bt/fw > /sys/module/firmware_class/parameters/path
        for m in kpp ecc ecdh_generic bluetooth btbcm hci_uart; do insmod /mnt/tabdata/bt/$m.ko; done
        for m in hidp rfcomm bnep; do insmod /mnt/tabdata/bt/$m.ko; done
        # Wi-Fi (same chip): vendor modules must be in place right after brcmfmac, before its firmware callback runs
        if [ -f /mnt/tabdata/bt/wifi/brcmfmac.ko ]; then
            W=/mnt/tabdata/bt/wifi
            insmod $W/cfg80211.ko; insmod $W/brcmutil.ko; insmod $W/brcmfmac.ko
            insmod $W/brcmfmac-cyw.ko; insmod $W/brcmfmac-wcc.ko; insmod $W/brcmfmac-bca.ko
        fi
        # Thermal camera viewer (Wi-Fi + RTSP + H264 decoder, ~1.5 MB: lives on the data partition too)
        if [ -f /mnt/tabdata/bt/camd ]; then
            ( while true; do /mnt/tabdata/bt/camd > /tmp/camd.log 2>&1; sleep 3; done ) &
        fi
        # The tablet's own camera (front/rear) as a stream for the camera widget and the PC
        if [ -f /mnt/tabdata/bt/tabcamd ]; then
            ( while true; do /mnt/tabdata/bt/tabcamd > /tmp/tabcamd.log 2>&1; sleep 3; done ) &
        fi
        # The tablet's microphone for the voice helper; only open while the PC asks for it
        if [ -f /mnt/tabdata/bt/micd ]; then
            ( while true; do /mnt/tabdata/bt/micd > /tmp/micd.log 2>&1; sleep 3; done ) &
        fi
        sleep 1
        while true; do /tabdeck/btaudiod > /tmp/btaudiod.log 2>&1; sleep 3; done
    fi
) > /tmp/bt-init.log 2>&1 &
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
