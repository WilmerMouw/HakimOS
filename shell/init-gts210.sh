#!/system/bin/sh
# Tab S2 (SM-T813): runs as the "recovery" service of the HakimOS boot image and starts the shell instead of TWRP.
setprop sys.usb.config adb
sleep 3
for d in /sys/class/leds/lcd-backlight /sys/class/backlight/panel; do
    [ -f $d/max_brightness ] && [ "$(cat $d/max_brightness)" -gt 1 ] && echo $(( $(cat $d/max_brightness) * 80 / 100 )) > $d/brightness
done

# "Off": with a cable in, this tablet cannot really power down (the hardware boots into charger mode again). The shell leaves a
# flag when you choose Uitzetten; then we stay dark and idle until the power key is pressed. Without a cable it is simply off.
mkdir -p /mnt/tabdata; mount -t ext4 -o rw /dev/block/mmcblk0p39 /mnt/tabdata 2>/dev/null
if [ -f /mnt/tabdata/off ]; then
    plugged=0; n=0   # the charger input needs a few seconds after boot to report the cable
    while [ $plugged = 0 ] && [ $n -lt 16 ]; do
        for f in /sys/class/power_supply/usb/online /sys/class/power_supply/ac/online; do [ "$(cat $f 2>/dev/null)" = 1 ] && plugged=1; done
        [ $plugged = 0 ] && sleep 0.5; n=$((n+1))
    done
    if [ $plugged = 1 ]; then
        for d in /sys/class/leds/lcd-backlight /sys/class/backlight/panel; do [ -f $d/brightness ] && echo 0 > $d/brightness; done
        echo 1 > /sys/class/rfkill/rfkill0/state 2>/dev/null
        dd if=/dev/input/event4 bs=24 count=1 of=/dev/null 2>/dev/null   # qpnp_pon = power key; blocks until it is pressed
        for d in /sys/class/leds/lcd-backlight /sys/class/backlight/panel; do
            [ -f $d/max_brightness ] && [ "$(cat $d/max_brightness)" -gt 1 ] && echo $(( $(cat $d/max_brightness) * 80 / 100 )) > $d/brightness
        done
    fi
    rm -f /mnt/tabdata/off; sync
fi

# Sound: the audio DSP firmware lives on the "modem" partition (mmcblk0p33); booting the DSP makes the sound card appear.
(
    mkdir -p /firmware-modem
    mount -t vfat -o ro /dev/block/mmcblk0p33 /firmware-modem 2>/dev/null
    echo /firmware-modem/image > /sys/module/firmware_class/parameters/path
    echo 1 > /sys/kernel/boot_adsp/boot
    n=0; while [ ! -e /dev/snd/pcmC0D0p ] && [ $n -lt 40 ]; do sleep 0.25; n=$((n+1)); done
    M=/tabdeck/mix
    # speaker routing, taken from the stock Samsung mixer_paths.xml ("speaker" path)
    $M "QUAT_MI2S_RX Audio Mixer MultiMedia1" 1
    $M "DAC L1 Source" "Stereo DAC Mixer"; $M "DAC R1 Source" "Stereo DAC Mixer"
    $M "DAC L2 Source" "Stereo DAC Mixer"; $M "DAC R2 Source" "Stereo DAC Mixer"
    $M "DAC L1 Mux" "IF1 DAC1"; $M "DAC R1 Mux" "IF1 DAC1"
    $M "DAC1 MIXL DAC1 Switch" 1; $M "DAC1 MIXR DAC1 Switch" 1
    $M "AD STO1 Clk Sel" clk_i2s1_track; $M "DA STO Clk Sel" clk_i2s1_track
    $M "Stereo DAC MIXL DAC L1 Switch" 1; $M "Stereo DAC MIXR DAC R1 Switch" 1
    $M "SPK MIXL DAC L2 Switch" 1; $M "SPK MIXR DAC R2 Switch" 1
    $M "SPO L MIX SPKVOL L Switch" 1; $M "SPO R MIX SPKVOL R Switch" 1
    $M "SPKVOL L Switch" 1; $M "SPKVOL R Switch" 1
    $M "SPO Playback Switch" 1; $M "SPK Switch" 1
    $M "DAC1 Playback Volume" 175; $M "Speaker Playback Volume" 30
) > /tmp/audio-init.log 2>&1
# Bluetooth: no kernel driver for this chip, so /tabdeck/btu talks to it from userspace. The data partition keeps the address and pairings.
(
    mkdir -p /mnt/tabdata
    mount -t ext4 -o rw /dev/block/mmcblk0p39 /mnt/tabdata 2>/dev/null
    mkdir -p /mnt/tabdata/bt
    [ -x /tabdeck/btu ] || exit 0
    while true; do
        echo 0 > /sys/class/rfkill/rfkill0/state
        /tabdeck/btu > /tmp/btu.log 2>&1
        sleep 3
    done
) &
export HAKIM_MIXER_SET=1
export HAKIM_SND_KEEP=1
while true; do
    /tabdeck/tabdeck /tabdeck/profile.json > /tmp/tabdeck.log 2>&1
    sleep 2
done
