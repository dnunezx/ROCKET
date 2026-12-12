#ifndef ROCKET_QUICK_PLAY_H
#define ROCKET_QUICK_PLAY_H
#include "rocket_favorites.h"

#define ROCKET_LUNA_ELF "mc0:/APP_LUNA/luna.elf"

typedef struct {
  char title[96];
  char titleId[16];
  uint32_t launchHash;
  uint32_t coverAddress;
  uint32_t coverHash;
  uint8_t preferredDrive, coverWidth, coverHeight;
} RocketRingFavorite;

_Static_assert(sizeof(RocketRingFavorite) == 128, "Retained favorites must fit below the renderer");

void rocketGamesStage(int mcSlot, void *quickPlayPixels, void *favoriteEntries);
#ifdef ROCKET_NEXUS_HDD
void rocketGamesResetNexus(void *favoriteEntries);
int rocketGamesLoadNexus(char *text, size_t size, int staged);
#endif
void rocketGamesRelocateFavorites(void *favoriteEntries);
char *rocketGamesLunaPath(void);
int rocketGamesFavoriteCount(void);
const RocketRingFavorite *rocketGamesFavorite(int index);
const void *rocketGamesFavoritePixels(int index);
#ifdef ROCKET_HDD_COVERS
void rocketGamesStageHddCovers(void);
void rocketGamesSetFavoriteCover(int index, const void *pixels, unsigned width, unsigned height);
#endif
const RocketQuickPlay *rocketQuickPlayRecord(void);
int rocketQuickPlayCanLaunch(void);
#endif
