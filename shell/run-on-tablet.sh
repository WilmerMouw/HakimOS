#!/system/bin/sh
# Starts the shell from TWRP. Reboots back into TWRP after 120 s unless /tmp/ok exists.
setprop sys.usb.config adb
sleep 3
rm -f /tmp/ok
( sleep 120; [ -f /tmp/ok ] || reboot recovery ) &
setprop ctl.stop recovery
sleep 2
echo 200 > /sys/class/backlight/backlight/brightness
exec /tmp/tabdeck /tmp/profile.json > /tmp/tabdeck.log 2>&1
