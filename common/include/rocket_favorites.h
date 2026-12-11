#ifndef ROCKET_FAVORITES_H
#define ROCKET_FAVORITES_H

#include "rocket_quick_play.h"

#define ROCKET_FAVORITES_MAGIC 0x56414652u /* RFAV */
#define ROCKET_FAVORITES_VERSION_LEGACY 1
#define ROCKET_FAVORITES_VERSION_METADATA 2
#define ROCKET_FAVORITES_VERSION 3
#define ROCKET_FAVORITE_SLOTS 6
#define ROCKET_FAVORITES_MAX 2048
#define ROCKET_FAVORITES_FILE "FAVORITE.DAT"
#define ROCKET_FAVORITES_TEMP "FAVORITE.NEW"
#define ROCKET_FAVORITES_BACKUP "FAVORITE.BAK"
#define ROCKET_FAVORITE_ARG "-rocket-favorite="

/* The header is followed by count fixed-size entries. Version 1 also
 * appended cover pixels, which are ignored when reading the entries. */
typedef struct {
  uint32_t magic;
  uint16_t version;
  uint16_t count;
  uint32_t entriesHash;
} RocketFavoritesHeader;

typedef struct {
  char titleId[16];
  char title[96];
  char path[256];
  uint32_t hasCover; /* Reserved (zero) in version 2. */
  uint32_t coverHash;
} RocketFavorite;

_Static_assert(sizeof(RocketFavoritesHeader) == 12, "ROCKET favorites header size");
_Static_assert(sizeof(RocketFavorite) == 376, "ROCKET favorite entry size");

static inline int rocketFavoritesHeaderValid(const RocketFavoritesHeader *header) {
  if (header->magic != ROCKET_FAVORITES_MAGIC)
    return 0;
  if (header->version == ROCKET_FAVORITES_VERSION)
    return header->count <= ROCKET_FAVORITES_MAX;
  return (header->version == ROCKET_FAVORITES_VERSION_METADATA ||
          header->version == ROCKET_FAVORITES_VERSION_LEGACY) && header->count <= ROCKET_FAVORITE_SLOTS;
}

static inline int rocketFavoriteEntryValid(const RocketFavorite *entry, unsigned version) {
  return entry->titleId[0] && !entry->titleId[sizeof(entry->titleId) - 1] &&
         entry->title[0] && !entry->title[sizeof(entry->title) - 1] &&
         entry->path[0] && !entry->path[sizeof(entry->path) - 1] && entry->hasCover <= 1 &&
         (version == ROCKET_FAVORITES_VERSION_LEGACY || !(entry->hasCover || entry->coverHash));
}

#endif
