#!/system/bin/sh
# Runs as the "recovery" service in the tabdeck boot image: starts the shell instead of TWRP.
setprop sys.usb.config adb
sleep 3
echo 200 > /sys/class/backlight/backlight/brightness
# Bluetooth: the kernel modules and the chip firmware live on the data partition (there is no room for them in the image)
(
    mkdir -p /mnt/tabdata
    if mount -t ext4 -o ro /dev/block/mmcblk0p26 /mnt/tabdata 2>/dev/null && [ -f /mnt/tabdata/bt/bluetooth.ko ]; then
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
        sleep 1
        while true; do /tabdeck/btaudiod > /tmp/btaudiod.log 2>&1; sleep 3; done
    fi
) > /tmp/bt-init.log 2>&1 &
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
