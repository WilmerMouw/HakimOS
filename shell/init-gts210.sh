#!/system/bin/sh
# Tab S2 (SM-T813): runs as the "recovery" service of the HakimOS boot image and starts the shell instead of TWRP.
setprop sys.usb.config adb
sleep 3
for d in /sys/class/leds/lcd-backlight /sys/class/backlight/panel; do
    [ -f $d/max_brightness ] && [ "$(cat $d/max_brightness)" -gt 1 ] && echo $(( $(cat $d/max_brightness) * 80 / 100 )) > $d/brightness
done
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
