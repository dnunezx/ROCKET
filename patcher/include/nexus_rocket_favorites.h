/* SPDX-License-Identifier: MIT */
#ifndef NEXUS_ROCKET_FAVORITES_H
#define NEXUS_ROCKET_FAVORITES_H

#include "quick_play.h"
#include <stddef.h>

#define NEXUS_ROCKET_FAVORITES_BYTES (1024 * 1024)

/* The buffer is scratch space. The reader checks the staged completion row
 * before publishing any entries. A negative result leaves the ring empty. */
int nexusRocketReadFavorites(char *text, size_t size, int staged,
                             RocketRingFavorite *entries, unsigned capacity);

#endif
