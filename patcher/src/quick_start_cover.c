#include "quick_start_cover.h"
#include "dprintf.h"
#include "gs.h"
#include <stdint.h>
#include <string.h>
#define NEWLIB_PORT_AWARE
#include <fileio.h>

#define ROCKET_COVER_MAGIC 0x564f4352u // "RCOV", little endian
#define ROCKET_COVER_VERSION 1
#define ROCKET_COVER_HEADER_SIZE 64
#define ROCKET_COVER_PSMCT32 0

typedef struct __attribute__((packed, aligned(16))) {
  uint32_t magic;
  uint16_t version;
  uint16_t headerSize;
  uint16_t width;
  uint16_t height;
  uint8_t psm;
  uint8_t bytesPerPixel;
  uint16_t reserved0;
  uint32_t payloadSize;
  uint32_t reserved[11];
} RocketCoverHeader;

typedef char RocketCoverHeaderMustBe64Bytes[(sizeof(RocketCoverHeader) == ROCKET_COVER_HEADER_SIZE) ? 1 : -1];

typedef struct {
  uint16_t address;
  uint8_t width;
  uint8_t psm;
  uint16_t x;
  uint16_t y;
  uint16_t clipX;
  uint16_t clipY;
  uint16_t clipWidth;
  uint16_t clipHeight;
  uint8_t valid;
} RocketFramebuffer;

static uint8_t *coverPixels;
static uint8_t *coverFieldPixels;
static RocketFramebuffer framebuffer;

static int readAll(int fd, void *destination, int size) {
  uint8_t *cursor = destination;
  int total = 0;
  while (total < size) {
    int read = fioRead(fd, cursor + total, size - total);
    if (read <= 0)
      return -1;
    total += read;
  }
  return 0;
}

int quickStartCoverStage(const char *path, void *destination, uint32_t capacity) {
  RocketCoverHeader header;
  coverPixels = NULL;
  coverFieldPixels = NULL;
  memset(&framebuffer, 0, sizeof(framebuffer));

  if (!path || !destination || capacity < QUICK_START_COVER_BYTES) {
    DPRINTF("[ROCKET cover] invalid stage args\n");
    return -1;
  }
  if (((uintptr_t)destination & 0x3f) != 0) {
    DPRINTF("[ROCKET cover] unaligned stage address %08x\n", (uint32_t)destination);
    return -1;
  }

  int fd = fioOpen(path, FIO_O_RDONLY);
  if (fd < 0) {
    DPRINTF("[ROCKET cover] open failed: %s (%d)\n", path, fd);
    return -1;
  }

  int fileSize = fioLseek(fd, 0, FIO_SEEK_END);
  fioLseek(fd, 0, FIO_SEEK_SET);
  if (fileSize != ROCKET_COVER_HEADER_SIZE + QUICK_START_COVER_BYTES || readAll(fd, &header, sizeof(header)) < 0) {
    DPRINTF("[ROCKET cover] invalid file size/read: %d\n", fileSize);
    fioClose(fd);
    return -1;
  }

  if (header.magic != ROCKET_COVER_MAGIC || header.version != ROCKET_COVER_VERSION || header.headerSize != ROCKET_COVER_HEADER_SIZE ||
      header.width != QUICK_START_COVER_WIDTH || header.height != QUICK_START_COVER_HEIGHT || header.psm != ROCKET_COVER_PSMCT32 ||
      header.bytesPerPixel != 4 || header.payloadSize != QUICK_START_COVER_BYTES) {
    DPRINTF("[ROCKET cover] invalid header\n");
    fioClose(fd);
    return -1;
  }

  if (readAll(fd, destination, QUICK_START_COVER_BYTES) < 0) {
    DPRINTF("[ROCKET cover] payload read failed\n");
    fioClose(fd);
    return -1;
  }

  fioClose(fd);
  coverPixels = destination;
  DPRINTF("[ROCKET cover] staged %s at %08x\n", path, (uint32_t)destination);
  return 0;
}

int quickStartCoverRelocate(void *destination, uint32_t capacity) {
  if (!coverPixels || !destination || capacity < QUICK_START_COVER_BYTES + QUICK_START_COVER_FIELD_BYTES)
    return -1;
  if (((uintptr_t)destination & 0x3f) != 0)
    return -1;

  memmove(destination, coverPixels, QUICK_START_COVER_BYTES);
  coverPixels = destination;
  coverFieldPixels = coverPixels + QUICK_START_COVER_BYTES;
  for (int y = 0; y < QUICK_START_COVER_FIELD_HEIGHT; y++)
    memcpy(coverFieldPixels + y * QUICK_START_COVER_WIDTH * 4, coverPixels + y * 2 * QUICK_START_COVER_WIDTH * 4,
           QUICK_START_COVER_WIDTH * 4);
  return 0;
}

int quickStartCoverIsReady(void) { return coverPixels != NULL; }

void quickStartCoverCaptureDrawEnv(const void *drawEnvPacket) {
  static int loggedCapture;
  static int loggedPacket;
  framebuffer.valid = 0;
  if (!drawEnvPacket)
    return;

  const uint8_t *packet = drawEnvPacket;
  if (!loggedPacket) {
    const uint64_t *words = drawEnvPacket;
    for (int i = 0; i < 16; i++)
      DPRINTF("[ROCKET cover] packet[%02d]=%08x:%08x\n", i, (uint32_t)(words[i] >> 32), (uint32_t)words[i]);
    loggedPacket = 1;
  }
  uint64_t frame = *(const uint64_t *)(packet + 16);
  uint64_t scissor = *(const uint64_t *)(packet + 64);
  uint16_t clipX0 = scissor & 0x7ff;
  uint16_t clipX1 = (scissor >> 16) & 0x7ff;
  uint16_t clipY0 = (scissor >> 32) & 0x7ff;
  uint16_t clipY1 = (scissor >> 48) & 0x7ff;

  // FRAME stores FBP in 8192-byte units while BITBLTBUF uses 256-byte units.
  framebuffer.address = (frame & 0x1ff) * 32;
  framebuffer.width = (frame >> 16) & 0x3f;
  framebuffer.psm = (frame >> 24) & 0x3f;
  framebuffer.x = 0;
  framebuffer.y = 0;
  framebuffer.clipX = clipX0;
  framebuffer.clipY = clipY0;
  framebuffer.clipWidth = clipX1 >= clipX0 ? clipX1 - clipX0 + 1 : 0;
  framebuffer.clipHeight = clipY1 >= clipY0 ? clipY1 - clipY0 + 1 : 0;
  if (framebuffer.width == 0 || framebuffer.clipWidth == 0 || framebuffer.clipHeight == 0)
    return;
  framebuffer.valid = 1;
  if (!loggedCapture) {
    DPRINTF("[ROCKET cover] drawenv fbp=%u fbw=%u psm=%u xy=%u,%u clip=%u,%u %ux%u\n", framebuffer.address,
            framebuffer.width, framebuffer.psm, framebuffer.x, framebuffer.y, framebuffer.clipX, framebuffer.clipY,
            framebuffer.clipWidth, framebuffer.clipHeight);
    loggedCapture = 1;
  }
}

void quickStartCoverDraw(int x, int y) {
  static int loggedDraw;
  if (!coverPixels)
    return;

  if (!loggedDraw) {
    uint64_t pmode = *GS_REG_PMODE;
    uint64_t dispfb1 = *GS_REG_DISPFB1;
    uint64_t dispfb2 = *GS_REG_DISPFB2;
    DPRINTF("[ROCKET cover] selected draw ready=%u fbp=%u fbw=%u psm=%u\n", framebuffer.valid, framebuffer.address,
            framebuffer.width, framebuffer.psm);
    DPRINTF("[ROCKET cover] pmode=%08x:%08x dispfb1=%08x:%08x dispfb2=%08x:%08x\n", (uint32_t)(pmode >> 32),
            (uint32_t)pmode, (uint32_t)(dispfb1 >> 32), (uint32_t)dispfb1, (uint32_t)(dispfb2 >> 32), (uint32_t)dispfb2);
    loggedDraw = 1;
  }

  if (!framebuffer.valid || framebuffer.psm != ROCKET_COVER_PSMCT32)
    return;

  uint8_t *pixels = coverPixels;
  int drawY = y;
  int drawHeight = QUICK_START_COVER_HEIGHT;
  if (framebuffer.clipHeight <= 224) {
    if (!coverFieldPixels)
      return;
    pixels = coverFieldPixels;
    drawY = y / 2;
    drawHeight = QUICK_START_COVER_FIELD_HEIGHT;
  }

  if (x < framebuffer.clipX || drawY < framebuffer.clipY || x + QUICK_START_COVER_WIDTH > framebuffer.clipX + framebuffer.clipWidth ||
      drawY + drawHeight > framebuffer.clipY + framebuffer.clipHeight)
    return;

  gsPrintBitmapToFrame(framebuffer.x + x, framebuffer.y + drawY, QUICK_START_COVER_WIDTH, drawHeight, (uint32_t *)pixels,
                       framebuffer.address, framebuffer.width, framebuffer.psm);
}
