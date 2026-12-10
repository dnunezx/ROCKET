#ifndef ROCKET_POWER_BUTTON_H
#define ROCKET_POWER_BUTTON_H

#include <stdint.h>

// Locate the native SIF command table before entering OSDSYS. Installation
// happens on the menu thread, after OSDSYS has finished rebooting the IOP.
void rocketPowerButtonPrepare(uint8_t *osd);
void rocketPowerButtonPoll(void);
void rocketPowerButtonDisarm(void);

#endif
