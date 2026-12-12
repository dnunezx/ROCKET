#ifndef ROCKET_CUBE_MENU_H
#define ROCKET_CUBE_MENU_H

#include <stdint.h>
#include "quick_play.h"

void rocketCubeMenuCaptureDrawEnv(const void *packet);
int rocketCubeMenuStageAssets(void *destination, uint32_t capacity);
int rocketCubeMenuRelocateAssets(void *destination, uint32_t capacity);
#define ROCKET_CUBE_MATERIAL_SIZE 128
#define ROCKET_CUBE_MATERIAL_PIXELS (ROCKET_CUBE_MATERIAL_SIZE * ROCKET_CUBE_MATERIAL_SIZE)
#define ROCKET_CUBE_BASE_ASSET_BYTES (4 * ROCKET_CUBE_MATERIAL_PIXELS * 4)
#define ROCKET_RING_COVER_WIDTH 128
#define ROCKET_RING_COVER_HEIGHT 160
#define ROCKET_RING_COVER_BYTES (ROCKET_RING_COVER_WIDTH * ROCKET_RING_COVER_HEIGHT * 4)
#define ROCKET_RING_COVER_STRIDE ((ROCKET_RING_COVER_BYTES + 63) & ~63)
#define ROCKET_RING_LEGACY_WIDTH 88
#define ROCKET_RING_LEGACY_HEIGHT 121
#define ROCKET_RING_LEGACY_BYTES (ROCKET_RING_LEGACY_WIDTH * ROCKET_RING_LEGACY_HEIGHT * 4)
#define ROCKET_RING_LEGACY_STRIDE ((ROCKET_RING_LEGACY_BYTES + 63) & ~63)
#define ROCKET_STAR_ATLAS_BYTES (64 * 32 * 4)
#define ROCKET_STAR_ATLAS_OFFSET ((ROCKET_CUBE_BASE_ASSET_BYTES + ROCKET_QUICK_PLAY_PIXELS + \
                                  ROCKET_FAVORITES_MAX * sizeof(RocketRingFavorite) + 63) & ~63)
#define ROCKET_CUBE_ASSET_BYTES (ROCKET_STAR_ATLAS_OFFSET + ROCKET_STAR_ATLAS_BYTES)
/* Boot-staged cover pixels. The retained catalog verifies a cover before drawing it. */
#define ROCKET_RING_ART_START 0x800000
#define ROCKET_RING_ART_END 0x1000000

/* Leave a guard after OSDSYS's Latin font atlas, which extends past
 * 0x300000 on the tested ROM. Keep all cube surfaces below the VRAM limit. */
#define ROCKET_CUBE_WORK_WIDTH 384
#define ROCKET_CUBE_WORK_HEIGHT 176
#define ROCKET_CUBE_WORK_BYTES (ROCKET_CUBE_WORK_WIDTH * ROCKET_CUBE_WORK_HEIGHT * 4)
#define ROCKET_CUBE_WORK_VRAM 0x310000
#define ROCKET_CUBE_MATERIAL_VRAM (ROCKET_CUBE_WORK_VRAM + 2 * ROCKET_CUBE_WORK_BYTES)
#define ROCKET_CUBE_COVER_VRAM (ROCKET_CUBE_MATERIAL_VRAM + ROCKET_CUBE_BASE_ASSET_BYTES)
#define ROCKET_STAR_ATLAS_VRAM (0x400000 - ROCKET_STAR_ATLAS_BYTES)
#define ROCKET_QUICK_PLAY_TBW ((ROCKET_QUICK_PLAY_WIDTH + 63) / 64)
#define ROCKET_RING_COVER_TBW ((ROCKET_RING_COVER_WIDTH + 63) / 64)
/* CT32 uses 64 x 32 texel pages. Each Favorites work surface leaves room
 * for two covers. The final two use Quick Play's area on the Favorites page. */
#define ROCKET_RING_CUBE_WORK_WIDTH 192
#define ROCKET_RING_CUBE_WORK_HEIGHT 96
#define ROCKET_RING_CUBE_WORK_BYTES (ROCKET_RING_CUBE_WORK_WIDTH * ROCKET_RING_CUBE_WORK_HEIGHT * 4)
#define ROCKET_RING_COVERS_PER_WORK_SURFACE 2
#define ROCKET_RING_COVER_VRAM_BYTES (ROCKET_RING_COVER_TBW * ((ROCKET_RING_COVER_HEIGHT + 31) / 32) * 8192)
_Static_assert(ROCKET_CUBE_WORK_BYTES % 8192 == 0, "GS work pages must be aligned");
_Static_assert(ROCKET_CUBE_COVER_VRAM + ROCKET_QUICK_PLAY_TBW * ((ROCKET_QUICK_PLAY_HEIGHT + 31) / 32) * 8192 <=
                   ROCKET_STAR_ATLAS_VRAM,
               "Quick Play cover pages must not overlap the star atlas");
_Static_assert(ROCKET_RING_CUBE_WORK_WIDTH % 64 == 0 && ROCKET_RING_CUBE_WORK_HEIGHT % 32 == 0,
               "Favorites work surfaces must end on whole GS pages");
_Static_assert(ROCKET_RING_CUBE_WORK_BYTES +
               ROCKET_RING_COVERS_PER_WORK_SURFACE * ROCKET_RING_COVER_VRAM_BYTES <= ROCKET_CUBE_WORK_BYTES,
               "Ring art must fit after each Favorites work surface");
_Static_assert(ROCKET_CUBE_COVER_VRAM +
               (ROCKET_FAVORITE_SLOTS - 2 * ROCKET_RING_COVERS_PER_WORK_SURFACE) * ROCKET_RING_COVER_VRAM_BYTES <=
                   ROCKET_STAR_ATLAS_VRAM,
               "Favorites cover pages must not overlap the star atlas");
_Static_assert(ROCKET_RING_COVER_BYTES % 16 == 0 && ROCKET_QUICK_PLAY_PIXELS % 64 == 0,
               "Cover transfer sizes and DMA addresses must be aligned");
int rocketCubeMenuReady(void);
int rocketCubeMenuTextY(int logicalY);

/* Native OSDSYS drawing runs after the cube packets and draw-env restore.
 * Positions supplied to these callbacks are native menu coordinates. */
typedef struct {
  int (*measureText)(const char *text);
  void (*drawText)(int left, int y, const char *text, uint64_t color);
  int lineHeight;
} RocketCubeNativeUI;
void rocketCubeMenuSetNativeUI(const RocketCubeNativeUI *ui);
void *rocketCubeMenuCoverPixels(void);
void *rocketCubeMenuFavoriteEntries(void);
void rocketCubeMenuOpenFavorites(void);
void rocketCubeMenuMoveFavorite(int direction);
int rocketCubeMenuSelectedFavorite(void);
int rocketCubeMenuFavoriteCanPlay(void);
void rocketCubeMenuSetQuickPlay(int selected);
typedef const char *(*RocketCubeLabel)(int row);

typedef enum {
  ROCKET_CUBE_MENU_OSDSYS,
  ROCKET_CUBE_MENU_GAMES,
  ROCKET_CUBE_MENU_GAMES_EXIT,
} RocketCubeMenuPage;

/* Returns zero if no page was drawn, including when the Favorites exit ends. */
int rocketCubeMenuDraw(int selected, int count, int alpha, int popup,
                        RocketCubeLabel label, RocketCubeMenuPage page, int lunaStars);

#endif
