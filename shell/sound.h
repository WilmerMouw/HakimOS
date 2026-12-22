/* Touch sounds on the tablet speaker. No-ops on other platforms. */
#pragma once
enum { SOUND_CLICK, SOUND_TICK, SOUND_TAB };
void sound_init(void);
void sound_config(int enabled, int volume);   /* volume 0..100 */
void sound_play(int kind);
void sound_say(short *pcm, int n);            /* speech, 16 kHz mono; takes over the malloc'ed buffer */
int sound_talk(void);                        /* how loud the speech is right now, 0..100 */
