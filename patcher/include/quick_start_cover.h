#ifndef _QUICK_START_COVER_H_
#define _QUICK_START_COVER_H_

#include <stdint.h>

#define QUICK_START_COVER_WIDTH 140
#define QUICK_START_COVER_HEIGHT 200
#define QUICK_START_COVER_BYTES (QUICK_START_COVER_WIDTH * QUICK_START_COVER_HEIGHT * 4)
#define QUICK_START_COVER_FIELD_HEIGHT (QUICK_START_COVER_HEIGHT / 2)
#define QUICK_START_COVER_FIELD_BYTES (QUICK_START_COVER_WIDTH * QUICK_START_COVER_FIELD_HEIGHT * 4)

// Loads and validates QUICKSTART.RCOV into temporary memory.
int quickStartCoverStage(const char *path, void *destination, uint32_t capacity);

// Moves a staged cover into the memory retained beside the embedded launcher.
int quickStartCoverRelocate(void *destination, uint32_t capacity);

int quickStartCoverIsReady(void);
// Sony's sceGsPutDrawEnv receives a DMA/GIF packet. Capture its FRAME_1 and
// SCISSOR_1 register payloads to identify the active draw buffer.
void quickStartCoverCaptureDrawEnv(const void *drawEnvPacket);
void quickStartCoverDraw(int x, int y);

#endif
