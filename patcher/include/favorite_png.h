#ifndef ROCKET_FAVORITE_PNG_H
#define ROCKET_FAVORITE_PNG_H

#include <stddef.h>
#include <stdint.h>

// Decode into a ROCKET_RING_COVER_WIDTH by ROCKET_RING_COVER_HEIGHT RGBA texture with GS alpha.
// Leaves pixels intact on failure.
int rocketDecodeFavoritePng(const void *data, size_t size, void *work, size_t workSize, uint8_t *pixels);

#endif
