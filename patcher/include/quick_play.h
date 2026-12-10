#ifndef ROCKET_QUICK_PLAY_H
#define ROCKET_QUICK_PLAY_H
#include "rocket_quick_play.h"
int rocketQuickPlayStage(const char *path,void *pixels,uint32_t capacity);
const RocketQuickPlay *rocketQuickPlayRecord(void);
int rocketQuickPlayCanLaunch(void);
#endif
