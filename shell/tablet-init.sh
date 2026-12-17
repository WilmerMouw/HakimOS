#!/system/bin/sh
# Runs as the "recovery" service in the tabdeck boot image: starts the shell instead of TWRP.
setprop sys.usb.config adb
sleep 3
echo 200 > /sys/class/backlight/backlight/brightness
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
