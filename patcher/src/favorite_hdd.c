#include "cube_menu.h"
#include "favorite_png.h"
#include "init.h"
#include "quick_play.h"
#ifdef ROCKET_NEXUS_HDD
#include "nexus_rocket_favorites.h"
#endif
#define NEWLIB_PORT_AWARE
#include <fileio.h>
#include <fileXio_rpc.h>
#include <iopheap.h>
#include <loadfile.h>
#include <sifrpc.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

// The boot path reuses this area for OSD resources after cover loading finishes.
#define COVER_SCRATCH_ADDR 0x1000000
#define COVER_SCRATCH_BYTES 0x800000
#define COVER_MAX_FILE_BYTES (3 * 1024 * 1024)
#define COVER_CACHE_MAGIC 0x564f4352u /* RCOV */
#define COVER_CACHE_LEGACY_VERSION 1
#define COVER_CACHE_VERSION 2
#define COVER_CACHE_RGBA8888_GS 1

// LUNA writes a little-endian 48-byte header followed by the packed GS pixels.
typedef struct {
  uint32_t magic;
  uint16_t version, headerBytes;
  char titleId[16];
  uint16_t width, height;
  uint32_t pixelFormat, payloadBytes, payloadCrc, sourceBytes, sourceCrc;
} RocketCoverCacheHeader;

_Static_assert(sizeof(RocketCoverCacheHeader) == 48, "LUNA cover cache header size");

#define COVER_IRX(mod) extern unsigned char mod##_irx[]; extern unsigned int size_##mod##_irx
COVER_IRX(iomanX);
COVER_IRX(fileXio);
COVER_IRX(ps2dev9);
COVER_IRX(bdm);
COVER_IRX(bdmfs_fatfs);
COVER_IRX(ata_bd);
#undef COVER_IRX

static int startCoverHdd(void) {
  static const struct {
    unsigned char *data;
    unsigned int *size;
  } modules[] = {
    {iomanX_irx, &size_iomanX_irx},
    {fileXio_irx, &size_fileXio_irx},
    {ps2dev9_irx, &size_ps2dev9_irx},
    {bdm_irx, &size_bdm_irx},
    {bdmfs_fatfs_irx, &size_bdmfs_fatfs_irx},
    {ata_bd_irx, &size_ata_bd_irx},
  };
  for (unsigned i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
    int status = 0;
    if (SifExecModuleBuffer(modules[i].data, *modules[i].size, 0, NULL, &status) < 0 || status == 1)
      return -1;
  }
  return fileXioInit();
}

static unsigned findArtDrives(void) {
  char art[] = "ata0:/";
  unsigned found = 0;
  for (int attempt = 0; attempt < 12 && !found; attempt++) {
    // Give the IOP mount worker time to publish its filesystem. A bounded
    // spin avoids taking over an EE hardware timer during boot.
    for (unsigned delay = 0; delay < 6000000; delay++)
      asm volatile("nop");
    for (unsigned drive = 0; drive < 2; drive++) {
      art[3] = '0' + drive;
      int directory = fileXioDopen(art);
      if (directory >= 0) {
        fileXioDclose(directory);
        found |= 1u << drive;
      }
    }
  }
  return found;
}

static unsigned drivesWithDirectory(unsigned drives, const char *directory) {
  unsigned found = 0;
  for (unsigned drive = 0; drive < 2; drive++) {
    if (!(drives & (1u << drive)))
      continue;
    char path[32];
    snprintf(path, sizeof(path), "ata%u:/%s", drive, directory);
    int fd = fileXioDopen(path);
    if (fd >= 0) {
      fileXioDclose(fd);
      found |= 1u << drive;
    }
  }
  return found;
}

static int validTitleId(const char *titleId) {
  if (!*titleId)
    return 0;
  for (const char *c = titleId; *c; c++) {
    if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') ||
          (*c >= '0' && *c <= '9') || *c == '_' || *c == '-' || *c == '.'))
      return 0;
  }
  return 1;
}

static int readExact(int fd, void *data, int left) {
  uint8_t *out = data;
  while (left) {
    int amount = fileXioRead(fd, out, left);
    if (amount <= 0 || amount > left)
      return -1;
    out += amount;
    left -= amount;
  }
  return 0;
}

static int readCoverCache(unsigned drive, const char *titleId, const char *extension, uint8_t *pixels,
                          int legacy) {
  char path[56];
  snprintf(path, sizeof(path), "ata%u:/ROCKET/CACHE/%s.%s", drive, titleId, extension);
  int fd = fileXioOpen(path, FIO_O_RDONLY, 0);
  if (fd < 0)
    return -1;

  RocketCoverCacheHeader header;
  uint8_t extra;
  unsigned width = legacy ? ROCKET_RING_LEGACY_WIDTH : ROCKET_RING_COVER_WIDTH;
  unsigned height = legacy ? ROCKET_RING_LEGACY_HEIGHT : ROCKET_RING_COVER_HEIGHT;
  unsigned bytes = width * height * 4;
  unsigned version = legacy ? COVER_CACHE_LEGACY_VERSION : COVER_CACHE_VERSION;
  int valid = !readExact(fd, &header, sizeof(header)) &&
      header.magic == COVER_CACHE_MAGIC && header.version == version &&
      header.headerBytes == sizeof(header) && !memcmp(header.titleId, titleId, sizeof(header.titleId)) &&
      header.width == width && header.height == height &&
      header.pixelFormat == COVER_CACHE_RGBA8888_GS && header.payloadBytes == bytes &&
      !readExact(fd, pixels, bytes) && fileXioRead(fd, &extra, 1) == 0 &&
      crc32(0, pixels, bytes) == header.payloadCrc;
  return fileXioClose(fd) >= 0 && valid ? 0 : -1;
}

static int readCoverPng(unsigned drive, const char *titleId, uint8_t *pixels) {
  char path[48];
  snprintf(path, sizeof(path), "ata%u:/ART/%s_COV.png", drive, titleId);
  int fd = fileXioOpen(path, FIO_O_RDONLY, 0);
  if (fd < 0)
    return -1;

  uint8_t *data = (uint8_t *)COVER_SCRATCH_ADDR;
  int size = fileXioLseek(fd, 0, SEEK_END);
  int valid = size > 0 && size <= COVER_MAX_FILE_BYTES && fileXioLseek(fd, 0, SEEK_SET) == 0 &&
      !readExact(fd, data, size);
  if (fileXioClose(fd) < 0 || !valid)
    return -1;

  size_t offset = ((size_t)size + 63) & ~(size_t)63;
  int result = rocketDecodeFavoritePng(data, size, data + offset, COVER_SCRATCH_BYTES - offset, pixels);
#ifdef ENABLE_PRINTF
  if (!result) {
    char log[80];
    int bytes = snprintf(log, sizeof(log), "ROCKET: loaded cover %s\n", path);
    fioWrite(1, log, bytes);
  }
#endif
  return result;
}

static int readCachedFavorite(unsigned cacheDrives, const RocketRingFavorite *favorite, uint8_t *pixels, int legacy) {
  if (!cacheDrives)
    return -1;
  static const char *const extensions[] = {"RCT", "BAK"};
  for (unsigned i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
    for (unsigned attempt = 0; attempt < 2; attempt++) {
      unsigned drive = favorite->preferredDrive ^ attempt;
      if ((cacheDrives & (1u << drive)) && !readCoverCache(drive, favorite->titleId, extensions[i], pixels, legacy))
        return 0;
    }
  }
  return -1;
}

static int readStockCover(unsigned cacheDrives, unsigned pngDrives, const RocketRingFavorite *favorite,
                          uint8_t *pixels) {
  if (!readCachedFavorite(cacheDrives, favorite, pixels, 0))
    return 0;
  for (unsigned attempt = 0; attempt < 2; attempt++) {
    unsigned drive = favorite->preferredDrive ^ attempt;
    if ((pngDrives & (1u << drive)) && !readCoverPng(drive, favorite->titleId, pixels))
      return 0;
  }
  return -1;
}

#ifdef ROCKET_NEXUS_HDD
static int readNexusFavorites(const char *path, int staged) {
  int fd = fileXioOpen(path, FIO_O_RDONLY, 0);
  if (fd < 0)
    return -1;
  int size = fileXioLseek(fd, 0, FIO_SEEK_END);
  char *text = (char *)COVER_SCRATCH_ADDR;
  int valid = size >= 0 && size <= NEXUS_ROCKET_FAVORITES_BYTES &&
      fileXioLseek(fd, 0, FIO_SEEK_SET) == 0 && !readExact(fd, (uint8_t *)text, size);
  if (fileXioClose(fd) < 0 || !valid)
    return -1;
  return rocketGamesLoadNexus(text, size, staged);
}
#endif

void rocketGamesStageHddCovers(void) {
  int count = rocketGamesFavoriteCount();
#ifndef ROCKET_NEXUS_HDD
  if (!count)
    return;
#endif

  if (!startCoverHdd()) {
    unsigned drives = findArtDrives();
#ifdef ROCKET_NEXUS_HDD
    drives &= 1u;
    if (drives && readNexusFavorites("ata0:/LUNA/favorites.txt.tmp", 1) < 0)
      readNexusFavorites("ata0:/LUNA/favorites.txt", 0);
    count = rocketGamesFavoriteCount();
#endif
    unsigned cacheDrives = drivesWithDirectory(drives, "ROCKET/CACHE");
    unsigned pngDrives = drivesWithDirectory(drives, "ART");
    uintptr_t nextCover = ROCKET_RING_ART_START;
    for (int i = 0; i < count && (cacheDrives || pngDrives) &&
         nextCover <= ROCKET_RING_ART_END - ROCKET_RING_LEGACY_STRIDE; i++) {
      // Load the starting window first, including the games reached by wrapping left.
      int index = i < 3 ? i : i < 5 && count > ROCKET_FAVORITE_SLOTS ? count - (i - 2) :
          i >= 5 && count > ROCKET_FAVORITE_SLOTS ? i - 2 : i;
      const RocketRingFavorite *favorite = rocketGamesFavorite(index);
      if (!validTitleId(favorite->titleId))
        continue;
      uint8_t *cover = (uint8_t *)nextCover;
      if (nextCover <= ROCKET_RING_ART_END - ROCKET_RING_COVER_STRIDE &&
          !readStockCover(cacheDrives, pngDrives, favorite, cover)) {
        rocketGamesSetFavoriteCover(index, cover, ROCKET_RING_COVER_WIDTH, ROCKET_RING_COVER_HEIGHT);
        nextCover += ROCKET_RING_COVER_STRIDE;
      } else if (!readCachedFavorite(cacheDrives, favorite, cover, 1)) {
        rocketGamesSetFavoriteCover(index, cover, ROCKET_RING_LEGACY_WIDTH, ROCKET_RING_LEGACY_HEIGHT);
        nextCover += ROCKET_RING_LEGACY_STRIDE;
      }
    }
    fileXioExit();
  }

  // Drop the EE clients tied to this IOP session before rebuilding the
  // regular ROM/memory-card services used to load OSDSYS.
  fioExit();
  SifLoadFileExit();
  SifExitIopHeap();
  initModules();
}
