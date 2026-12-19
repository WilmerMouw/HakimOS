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
        sleep 1
        while true; do /tabdeck/btaudiod > /tmp/btaudiod.log 2>&1; sleep 3; done
    fi
) > /tmp/bt-init.log 2>&1 &
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
