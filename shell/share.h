#pragma once
/* Sends the tablet's own screen to the PC (port 8794 through adb reverse) while the PC asks for it. */
void share_tick(int want);
