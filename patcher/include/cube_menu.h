#ifndef ROCKET_CUBE_MENU_H
#define ROCKET_CUBE_MENU_H

#include <stdint.h>
#include "rocket_quick_play.h"

void rocketCubeMenuCaptureDrawEnv(const void *packet);
int rocketCubeMenuStageAssets(void *destination, uint32_t capacity);
int rocketCubeMenuRelocateAssets(void *destination, uint32_t capacity);
#define ROCKET_CUBE_MATERIAL_SIZE 128
#define ROCKET_CUBE_MATERIAL_PIXELS (ROCKET_CUBE_MATERIAL_SIZE * ROCKET_CUBE_MATERIAL_SIZE)
#define ROCKET_CUBE_BASE_ASSET_BYTES (4 * ROCKET_CUBE_MATERIAL_PIXELS * 4)
#define ROCKET_CUBE_ASSET_BYTES (ROCKET_CUBE_BASE_ASSET_BYTES + ROCKET_QUICK_PLAY_PIXELS)
#define ROCKET_CUBE_CODE_START 0x1c0000

/* Leave a guard after OSDSYS's Latin font atlas, which extends past
 * 0x300000 on the tested ROM. Keep all cube surfaces below the VRAM limit. */
#define ROCKET_CUBE_WORK_WIDTH 384
#define ROCKET_CUBE_WORK_HEIGHT 176
#define ROCKET_CUBE_WORK_BYTES (ROCKET_CUBE_WORK_WIDTH * ROCKET_CUBE_WORK_HEIGHT * 4)
#define ROCKET_CUBE_WORK_VRAM 0x310000
#define ROCKET_CUBE_MATERIAL_VRAM (ROCKET_CUBE_WORK_VRAM + 2 * ROCKET_CUBE_WORK_BYTES)
#define ROCKET_CUBE_COVER_VRAM (ROCKET_CUBE_MATERIAL_VRAM + ROCKET_CUBE_BASE_ASSET_BYTES)
_Static_assert(ROCKET_CUBE_WORK_BYTES % 8192 == 0, "GS work pages must be aligned");
_Static_assert(ROCKET_CUBE_COVER_VRAM + ((3 * 64 * ROCKET_QUICK_PLAY_HEIGHT * 4 + 8191) & ~8191) <= 0x400000,
               "Cube scratch surfaces and cover must fit in GS memory");
int rocketCubeMenuReady(void);
int rocketCubeMenuTextY(int logicalY);

/* Native OSDSYS drawing runs after the cube packets and draw-env restore.
 * Positions supplied to these callbacks are native menu coordinates. */
typedef struct {
  int (*measureText)(const char *text);
  void (*drawText)(int left, int y, const char *text, uint64_t color);
  void (*drawIcon)(int type, int x, int y, int alpha);
  int lineHeight;
} RocketCubeNativeUI;
void rocketCubeMenuSetNativeUI(const RocketCubeNativeUI *ui);
void *rocketCubeMenuCoverPixels(void);
void rocketCubeMenuSetQuickPlay(int selected);
typedef const char *(*RocketCubeLabel)(int row);
void rocketCubeMenuDraw(int selected, int count, int alpha, int popup,
                         RocketCubeLabel label,
                         int confirmIcon, int versionIcon, int menuAvailable);

#endif
