/* Touch sounds on the tablet speaker. No-ops on other platforms. */
#pragma once
enum { SOUND_CLICK, SOUND_TICK, SOUND_TAB };
void sound_init(void);
void sound_config(int enabled, int volume);   /* volume 0..100 */
void sound_play(int kind);
