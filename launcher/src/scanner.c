#include "common.h"
#include "defaults.h"
#include "init.h"
#include "rocket_scan.h"
#include <ctype.h>
#include <fcntl.h>
#include <kernel.h>
#include <ps2sdkapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <iox_stat.h>

#define SCAN_MAX_APPS 120
#define SCAN_MAX_PATHS 4
#define SCAN_PATH_LEN 256
#define SCAN_TITLE_LEN 80
#define SCAN_MAX_DEPTH 4

typedef struct {
  char title[SCAN_TITLE_LEN];
  char paths[SCAN_MAX_PATHS][SCAN_PATH_LEN];
  int pathCount;
  unsigned int itemId;
} DiscoveredApp;

static DiscoveredApp discoveredApps[SCAN_MAX_APPS];
static int discoveredAppCount = 0;

static int hasElfExtension(const char *filename) {
  const char *extension = strrchr(filename, '.');
  return extension && !strcasecmp(extension, ".elf");
}

static int isRocketBinary(const char *filename) {
  return !strcasecmp(filename, "OSDMENU.ELF") || !strcasecmp(filename, "ROCKET.ELF") ||
         !strcasecmp(filename, "ROCKETSCAN.ELF") || !strcasecmp(filename, "FMCB.ELF");
}

static void titleFromPath(const char *path, const char *filename, char *title, size_t titleSize) {
  const char *source = filename;
  char parent[SCAN_TITLE_LEN] = {0};

  if (!strcasecmp(filename, "BOOT.ELF")) {
    const char *fileStart = strrchr(path, '/');
    if (fileStart) {
      size_t prefixLength = fileStart - path;
      const char *parentStart = fileStart;
      while (parentStart > path && parentStart[-1] != '/')
        parentStart--;
      size_t parentLength = prefixLength - (parentStart - path);
      if (parentLength > 0 && parentLength < sizeof(parent)) {
        memcpy(parent, parentStart, parentLength);
        parent[parentLength] = '\0';
        source = parent;
      }
    }
  }

  strncpy(title, source, titleSize - 1);
  title[titleSize - 1] = '\0';
  char *extension = strrchr(title, '.');
  if (extension && !strcasecmp(extension, ".elf"))
    *extension = '\0';

  for (char *p = title; *p; p++) {
    if (*p == '_' || *p == '-')
      *p = ' ';
    else if ((unsigned char)*p < 0x20 || *p == '=')
      *p = ' ';
  }
}

static unsigned int stableItemId(const char *title) {
  unsigned int hash = 2166136261u;
  while (*title) {
    hash ^= (unsigned char)tolower((unsigned char)*title++);
    hash *= 16777619u;
  }
  return 100000000u + (hash % 800000000u);
}

static int itemIdInUse(unsigned int itemId, int exceptIndex) {
  for (int i = 0; i < discoveredAppCount; i++) {
    if (i != exceptIndex && discoveredApps[i].itemId == itemId)
      return 1;
  }
  return 0;
}

static void addDiscoveredApp(const char *path, const char *filename) {
  if (discoveredAppCount >= SCAN_MAX_APPS || isRocketBinary(filename))
    return;

  char title[SCAN_TITLE_LEN];
  titleFromPath(path, filename, title, sizeof(title));
  if (!title[0])
    return;

  int appIndex = -1;
  for (int i = 0; i < discoveredAppCount; i++) {
    if (!strcasecmp(discoveredApps[i].title, title)) {
      appIndex = i;
      break;
    }
  }

  if (appIndex < 0) {
    appIndex = discoveredAppCount++;
    memset(&discoveredApps[appIndex], 0, sizeof(discoveredApps[appIndex]));
    strncpy(discoveredApps[appIndex].title, title, sizeof(discoveredApps[appIndex].title) - 1);
    discoveredApps[appIndex].itemId = stableItemId(title);
    while (itemIdInUse(discoveredApps[appIndex].itemId, appIndex))
      discoveredApps[appIndex].itemId++;
  }

  DiscoveredApp *app = &discoveredApps[appIndex];
  for (int i = 0; i < app->pathCount; i++) {
    if (!strcasecmp(app->paths[i], path))
      return;
  }
  if (app->pathCount >= SCAN_MAX_PATHS)
    return;

  strncpy(app->paths[app->pathCount], path, SCAN_PATH_LEN - 1);
  app->paths[app->pathCount][SCAN_PATH_LEN - 1] = '\0';
  app->pathCount++;
}

static void scanDirectory(const char *directory, int depth) {
  if (depth > SCAN_MAX_DEPTH || discoveredAppCount >= SCAN_MAX_APPS)
    return;

  int directoryFd = fileXioDopen(directory);
  if (directoryFd < 0)
    return;

  iox_dirent_t entry __attribute__((aligned(64)));
  while (fileXioDread(directoryFd, &entry) > 0 && discoveredAppCount < SCAN_MAX_APPS) {
    if (!strcmp(entry.name, ".") || !strcmp(entry.name, ".."))
      continue;

    char childPath[SCAN_PATH_LEN];
    int written = snprintf(childPath, sizeof(childPath), "%s%s%s", directory,
                           directory[strlen(directory) - 1] == '/' ? "" : "/", entry.name);
    if (written < 0 || written >= (int)sizeof(childPath))
      continue;

    if (FIO_S_ISDIR(entry.stat.mode))
      scanDirectory(childPath, depth + 1);
    else if (FIO_S_ISREG(entry.stat.mode) && hasElfExtension(entry.name))
      addDiscoveredApp(childPath, entry.name);
  }
  fileXioDclose(directoryFd);
}

static int waitForDevice(const char *root) {
  for (int attempt = 0; attempt < 3; attempt++) {
    int directoryFd = fileXioDopen(root);
    if (directoryFd >= 0) {
      fileXioDclose(directoryFd);
      return 0;
    }
    sleep(1);
  }
  return -1;
}

static int compareApps(const void *left, const void *right) {
  const DiscoveredApp *a = left;
  const DiscoveredApp *b = right;
  return strcasecmp(a->title, b->title);
}

static int writeAppsConfig(int outputSlot) {
  static char outputDirectory[] = "mc0:/SYS-CONF";
  static char outputDevice[] = "mc0:";
  static char outputPath[] = ROCKET_APPS_CONF_PATH;
  static char temporaryPath[] = "mc0:/SYS-CONF/ROCKET-APPS.NEW";
  static char backupPath[] = "mc0:/SYS-CONF/ROCKET-APPS.BAK";
  char slot = outputSlot == 1 ? '1' : '0';
  outputDirectory[2] = slot;
  outputDevice[2] = slot;
  outputPath[2] = slot;
  temporaryPath[2] = slot;
  backupPath[2] = slot;

  if (initModules(Device_Basic))
    return -1;

  fileXioMkdir(outputDirectory, 0777);
  FILE *file = fopen(temporaryPath, "w");
  if (!file)
    return -1;

  fprintf(file, "# ROCKET discovered applications\n");
  fprintf(file, "# Generated by Scan for Apps. Manual entries belong in OSDMENU.CNF.\n\n");
  for (int i = 0; i < discoveredAppCount; i++) {
    DiscoveredApp *app = &discoveredApps[i];
    fprintf(file, "name_OSDSYS_ITEM_%u = %s\n", app->itemId, app->title);
    for (int pathIndex = 0; pathIndex < app->pathCount; pathIndex++)
      fprintf(file, "path%d_OSDSYS_ITEM_%u = %s\n", pathIndex + 1, app->itemId, app->paths[pathIndex]);
    fprintf(file, "\n");
  }

  if (fclose(file)) {
    fileXioRemove(temporaryPath);
    return -1;
  }
  fileXioSync(outputDevice, 0);

  fileXioRemove(backupPath);
  fileXioRename(outputPath, backupPath);
  if (fileXioRename(temporaryPath, outputPath) < 0) {
    fileXioRename(backupPath, outputPath);
    fileXioRemove(temporaryPath);
    return -1;
  }
  fileXioSync(outputDevice, 0);
  return 0;
}

static void returnToRocket(int argc, char *argv[]) {
  sleep(2);
  if (argc > 1 && argv[1] && strchr(argv[1], ':')) {
    char *returnArgv[] = {argv[1]};
    launchPath(1, returnArgv);
  }

  char *osdArgs[] = {"BootClock"};
  ExecOSD(1, osdArgs);
}

int handleRocketScan(int argc, char *argv[]) {
  unsigned int deviceMask = 0;
  int outputSlot = 0;
  if (argc < 1 || sscanf(argv[0], ROCKET_SCAN_COMMAND ":%u:%d", &deviceMask, &outputSlot) != 2)
    return -1;

  discoveredAppCount = 0;
  memset(discoveredApps, 0, sizeof(discoveredApps));
  msg("ROCKET App Discovery\n\n");

  if (deviceMask & ROCKET_SCAN_MEMORY_CARDS) {
    msg("Scanning memory cards...\n");
    if (!initModules(Device_Basic)) {
      scanDirectory("mc0:/APPS", 0);
      scanDirectory("mc0:/BOOT", 0);
      scanDirectory("mc1:/APPS", 0);
      scanDirectory("mc1:/BOOT", 0);
    }
  }

#ifdef USB
  if (deviceMask & ROCKET_SCAN_USB) {
    msg("Scanning USB storage...\n");
    if (!initModules(Device_USB)) {
      if (!waitForDevice("mass0:"))
        scanDirectory("mass0:/APPS", 0);
      scanDirectory("mass1:/APPS", 0);
    }
  }
#endif

#ifdef MX4SIO
  if (deviceMask & ROCKET_SCAN_MX4SIO) {
    msg("Scanning MX4SIO...\n");
    if (!initModules(Device_MX4SIO)) {
      if (!waitForDevice("mx4sio:"))
        scanDirectory("mx4sio:/APPS", 0);
      else
        scanDirectory("mx4sio0:/APPS", 0);
    }
  }
#endif

#ifdef ATA
  if (deviceMask & ROCKET_SCAN_INTERNAL_HDD) {
    msg("Scanning internal exFAT HDD...\n");
    if (!initModules(Device_ATA)) {
      if (!waitForDevice("ata0:"))
        scanDirectory("ata0:/APPS", 0);
      scanDirectory("ata1:/APPS", 0);
    }
  }
#endif

  qsort(discoveredApps, discoveredAppCount, sizeof(discoveredApps[0]), compareApps);
  if (writeAppsConfig(outputSlot) < 0) {
    msg("\nCould not write ROCKET-APPS.CNF.\nReturning to ROCKET...\n");
    returnToRocket(argc, argv);
    return -1;
  }

  msg("\nFound %d application%s.\nSaved ROCKET-APPS.CNF on mc%d.\nReturning to ROCKET...\n", discoveredAppCount,
      discoveredAppCount == 1 ? "" : "s", outputSlot == 1 ? 1 : 0);
  returnToRocket(argc, argv);
  return 0;
}
