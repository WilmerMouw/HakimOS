#ifndef MCKEYS_H
#define MCKEYS_H
#include "cJSON.h"
/* The Minecraft keyboard: a full-screen overlay with every key of the modpack. binds: the "binds" list the PC put in the widget. */
void mc_open(const char *title, cJSON *binds);
#endif
