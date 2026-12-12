#include "quick_play.h"
#include "cube_menu.h"
#ifdef ROCKET_NEXUS_HDD
#include "nexus_rocket_favorites.h"
#endif
#include <string.h>
#define NEWLIB_PORT_AWARE
#include <fileio.h>

static RocketQuickPlay record;
static char lunaExecutable[] = "mc0:/APP_LUNA/luna.elf";
static int lunaInstalled;
static RocketRingFavorite *favorites;
static int favoriteCount;

/* The 200-row cover is reduced to about 93/107 framebuffer rows by the
 * native interlaced menu. Bilinear sampling alone cannot remove fine
 * horizontal detail before that reduction. Apply a vertical [1 4 6 4 1]/16
 * low-pass once, after validation, keeping horizontal detail and the saved
 * record intact. A rolling column preserves original samples in place. */
static void filterCoverForInterlace(uint8_t *pixels) {
  const unsigned stride=ROCKET_QUICK_PLAY_WIDTH*4;
  for(unsigned x=0;x<stride;x++) {
    unsigned a=pixels[x],b=a,c=a,d=pixels[stride+x],e=pixels[2*stride+x];
    for(unsigned y=0;y<ROCKET_QUICK_PLAY_HEIGHT;y++) {
      pixels[y*stride+x]=(a+4*b+6*c+4*d+e+8)/16;
      if(y+1==ROCKET_QUICK_PLAY_HEIGHT)break;
      a=b;b=c;c=d;d=e;
      unsigned next=y+3;
      if(next>=ROCKET_QUICK_PLAY_HEIGHT)next=ROCKET_QUICK_PLAY_HEIGHT-1;
      e=pixels[next*stride+x];
    }
  }
}
static int commit(const RocketQuickPlay *candidate,void *pixels) {
  if(candidate->payloadBytes && rocketQuickPlayHash(pixels,candidate->payloadBytes)!=candidate->coverHash)return -1;
  if(candidate->payloadBytes)filterCoverForInterlace(pixels);
  for(uint32_t i=3;i<candidate->payloadBytes;i+=4) ((uint8_t *)pixels)[i]=((uint8_t *)pixels)[i]*128u/255u;
  record=*candidate;return 0;
}
static int readAll(int fd,void *data,int size) {
  char *p=data;
  while(size) {int n=fioRead(fd,p,size);if(n<=0)return -1;p+=n;size-=n;}
  return 0;
}
static int rocketQuickPlayStage(const char *path,void *pixels,uint32_t capacity) {
  RocketQuickPlay candidate;int result=-1;
  memset(&record,0,sizeof(record));
  if(!pixels||capacity<ROCKET_QUICK_PLAY_PIXELS)return -1;
  memset(pixels,0,ROCKET_QUICK_PLAY_PIXELS);
  int fd=fioOpen(path,FIO_O_RDONLY);if(fd<0)return -1;
  int size=fioLseek(fd,0,FIO_SEEK_END);fioLseek(fd,0,FIO_SEEK_SET);
  if(readAll(fd,&candidate,sizeof(candidate))||!rocketQuickPlayValid(&candidate)||
     size!=(int)(sizeof(candidate)+candidate.payloadBytes))goto done;
  if(candidate.payloadBytes && readAll(fd,pixels,candidate.payloadBytes))goto done;
  result=commit(&candidate,pixels);
done:
  fioClose(fd);return result;
}
const RocketQuickPlay *rocketQuickPlayRecord(void) {return &record;}
int rocketQuickPlayCanLaunch(void) {
  return (record.flags&(ROCKET_QUICK_PLAY_GAME|ROCKET_QUICK_PLAY_SAMPLE_RECORD))==ROCKET_QUICK_PLAY_GAME;
}

static int executableAvailable(const char *path) {
  int fd = fioOpen(path, FIO_O_RDONLY);
  if (fd < 0)
    return 0;
  fioClose(fd);
  return 1;
}

static int readFavorites(const char *path) {
  int fd = fioOpen(path, FIO_O_RDONLY);
  if (fd < 0)
    return -1;

  RocketFavoritesHeader header;
  int result = -1;
  if (readAll(fd, &header, sizeof(header)) || !rocketFavoritesHeaderValid(&header))
    goto done;

  uint32_t entriesHash = 2166136261u;
  for (unsigned i = 0; i < header.count; i++) {
    RocketFavorite entry;
    if (readAll(fd, &entry, sizeof(entry)) || !rocketFavoriteEntryValid(&entry, header.version))
      goto done;
    const uint8_t *bytes = (const uint8_t *)&entry;
    for (unsigned j = 0; j < sizeof(entry); j++)
      entriesHash = (entriesHash ^ bytes[j]) * 16777619u;
    RocketRingFavorite *favorite = &favorites[i];
    memset(favorite, 0, sizeof(*favorite));
    memcpy(favorite->title, entry.title, sizeof(favorite->title));
    memcpy(favorite->titleId, entry.titleId, sizeof(favorite->titleId));
    favorite->launchHash = rocketQuickPlayHash(&entry, sizeof(entry));
    favorite->preferredDrive = !strncmp(entry.path, "ata1:", 5);
  }
  if (entriesHash != header.entriesHash)
    goto done;
  favoriteCount = header.count;
  result = 0;
done:
  fioClose(fd);
  return result;
}

void rocketGamesStage(int mcSlot, void *quickPlayPixels, void *favoriteEntries) {
  char quickPlayPath[] = "mc0:/APP_LUNA/QUICKPLAY.DAT";
  char favoritePath[] = "mc0:/APP_LUNA/" ROCKET_FAVORITES_FILE;
  char backupPath[] = "mc0:/APP_LUNA/" ROCKET_FAVORITES_BACKUP;
  char slot = mcSlot == 1 ? '1' : '0';
  quickPlayPath[2] = slot;
  lunaExecutable[2] = slot;
  favoritePath[2] = slot;
  backupPath[2] = slot;

  rocketQuickPlayStage(quickPlayPath, quickPlayPixels, ROCKET_QUICK_PLAY_PIXELS);
  lunaInstalled = executableAvailable(lunaExecutable);
  favoriteCount = 0;
  favorites = favoriteEntries;
  if (readFavorites(favoritePath))
    readFavorites(backupPath);
}

char *rocketGamesLunaPath(void) {
  return lunaInstalled ? lunaExecutable : NULL;
}

#ifdef ROCKET_NEXUS_HDD
void rocketGamesResetNexus(void *favoriteEntries) {
  favoriteCount = 0;
  favorites = favoriteEntries;
}

int rocketGamesLoadNexus(char *text, size_t size, int staged) {
  int count = nexusRocketReadFavorites(text, size, staged, favorites, ROCKET_FAVORITES_MAX);
  if (count >= 0)
    favoriteCount = count;
  return count;
}
#endif

int rocketGamesFavoriteCount(void) {
  return favoriteCount;
}

void rocketGamesRelocateFavorites(void *favoriteEntries) {
  favorites = favoriteEntries;
}

const RocketRingFavorite *rocketGamesFavorite(int index) {
  return index >= 0 && index < favoriteCount ? &favorites[index] : NULL;
}

const void *rocketGamesFavoritePixels(int index) {
  const RocketRingFavorite *favorite = rocketGamesFavorite(index);
  if (!favorite || favorite->coverAddress < ROCKET_RING_ART_START || (favorite->coverAddress & 63))
    return NULL;
  unsigned width = favorite->coverWidth, height = favorite->coverHeight;
  if ((width != ROCKET_RING_COVER_WIDTH || height != ROCKET_RING_COVER_HEIGHT) &&
      (width != ROCKET_RING_LEGACY_WIDTH || height != ROCKET_RING_LEGACY_HEIGHT))
    return NULL;
  size_t bytes = width * height * 4;
  if (favorite->coverAddress > ROCKET_RING_ART_END - bytes)
    return NULL;
  const void *pixels = (const void *)(uintptr_t)favorite->coverAddress;
  return rocketQuickPlayHash(pixels, bytes) == favorite->coverHash ? pixels : NULL;
}

#ifdef ROCKET_HDD_COVERS
void rocketGamesSetFavoriteCover(int index, const void *pixels, unsigned width, unsigned height) {
  RocketRingFavorite *favorite = &favorites[index];
  favorite->coverAddress = (uintptr_t)pixels;
  favorite->coverWidth = width;
  favorite->coverHeight = height;
  favorite->coverHash = rocketQuickPlayHash(pixels, width * height * 4);
}
#endif
