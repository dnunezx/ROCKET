#include "defaults.h"
#include "init.h"
#include "launcher.h"
#include "osdr.h"
#include "patches_common.h"
#include "patches_osdmenu.h"
#include "psx.h"
#include "quick_start_cover.h"
#include "cube_menu.h"
#ifndef HOSD
#include "quick_play.h"
#endif
#include "settings.h"
#include "splash.h"
#include <kernel.h>
#include <libcdvd-common.h>
#include <osd_config.h>
#include <ps2sdkapi.h>
#include <sifrpc-common.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>
#define NEWLIB_PORT_AWARE
#include "fileio.h"

// Reduce binary size by disabling the unneeded functionality
void _libcglue_init() {}
void _libcglue_deinit() {}
void _libcglue_args_parse(int argc, char **argv) {}
DISABLE_PATCHED_FUNCTIONS();
PS2_DISABLE_AUTOSTART_PTHREAD();

#ifndef HOSD
// OSDMenu
int main(int argc, char *argv[]) {
  // Load needed modules
  initModules();
  // Set OSDMenu & OSDSYS default settings for configurable items
  initConfig();

  // Preserve the launch path so the app scanner can return to ROCKET.
  if (argc > 0 && argv[0]) {
    strncpy(settings.bootPath, argv[0], sizeof(settings.bootPath) - 1);
    settings.bootPath[sizeof(settings.bootPath) - 1] = '\0';
  }

  // Guess MC slot from argv[0]
  if (!strncmp(argv[0], "mc0", 3))
    settings.mcSlot = 0;
  else if (!strncmp(argv[0], "mc1", 3))
    settings.mcSlot = 1;
  else if (!strncmp(argv[0], "xfrom", 5))
    settings.mcSlot = 2;

  // Check for PSX
  int isPSX = initPSX();
  if (!isPSX) {
    // If not, read config file
    loadConfig();
#ifndef ROCKET_NEXUS_HDD
    loadAppsConfig();
    loadHiddenMenuState();
#endif
    if (settings.patcherFlags & FLAG_CUBE_MENU) {
      uintptr_t stage = (USER_MEM_END_ADDR - ROCKET_CUBE_ASSET_BYTES) & ~((uintptr_t)63);
      if (rocketCubeMenuStageAssets((void *)stage, USER_MEM_END_ADDR - stage))
        settings.patcherFlags &= ~FLAG_CUBE_MENU;
      else {
        settings.patcherFlags &= ~FLAG_QUICK_START_COVER;
#ifdef ROCKET_NEXUS_HDD
        rocketGamesResetNexus(rocketCubeMenuFavoriteEntries());
#else
        rocketGamesStage(settings.mcSlot, rocketCubeMenuCoverPixels(), rocketCubeMenuFavoriteEntries());
#endif
#ifdef ROCKET_HDD_COVERS
        rocketGamesStageHddCovers();
#endif
      }
    }
    if (settings.patcherFlags & FLAG_QUICK_START_COVER) {
      uintptr_t coverStageAddress = (USER_MEM_END_ADDR - QUICK_START_COVER_BYTES) & ~((uintptr_t)63);
      char coverPath[] = "mc0:/APP_LUNA/QUICKSTART.RCOV";
      coverPath[2] = settings.mcSlot == 1 ? '1' : '0';
      quickStartCoverStage(coverPath, (void *)coverStageAddress, USER_MEM_END_ADDR - coverStageAddress);
    }
    showSplash();
    // Try to load OSDR
    loadOSDR();
  }

  // Unpack OSDSYS resource bundle
  int unpackRes = unpackOSDR();
  if (isPSX && unpackRes)
    // Critical error for PSX
    Exit(-1);


  // MBROWS exists only on protokernel systems
  int fd = fioOpen("rom0:MBROWS", FIO_O_RDONLY);
  if (fd >= 0) {
    fioClose(fd);
    // Apply kernel patches for early kernels
    InitOsd();
    // If OSDR was not loaded, run OSDSYS from ROM
    if (unpackRes)
      launchProtokernelOSDSYS();
  }

  if (!unpackRes) {
    // Use OSDSYS from OSDR
    patchExecuteOSDSYS((void *)0x200000, NULL, argc, argv);
    Exit(-1);
  }

  // Execute OSDSYS from ROM
  launchOSDSYS(argc, argv);

  Exit(-1);
}
#else
// HOSDMenu

#include <fcntl.h>
#include <fileXio_rpc.h>

#define RECOVERY_PAYLOAD_PATH "usb:/RECOVERY.ELF"

int checkFile(char *path);

int main(int argc, char *argv[]) {
  // Clear memory while avoiding the embedded data in the OSD memory region
  memset((void *)EXTRA_SECTION_END, 0, USER_MEM_END_ADDR - EXTRA_SECTION_END);
  // Relocate the embedded launcher and the legacy ps2atad module to the memory unused by the OSD code
  memcpy((void *)EXTRA_RELOC_ADDR, (void *)launcher_elf, size_launcher_elf);
  launcher_elf_addr = (void *)EXTRA_RELOC_ADDR;
  memcpy((void *)(EXTRA_RELOC_ADDR + size_launcher_elf), (void *)legacy_ps2atad_irx, size_legacy_ps2atad_irx);
  legacy_ps2atad_irx_addr = (void *)(EXTRA_RELOC_ADDR + size_launcher_elf);

  // Set FMCB & OSDSYS default settings for configurable items
  initConfig();

  if ((argc > 1) && !strcmp(argv[argc - 1], "-mbrboot")) {
    // Skip the full init and just initialize fileXio if the last argument is -mbrboot
    shortInit();
    argc--;
  } else {
    if (initModules())
      // Launch recovery payload on fail
      launchPayload(RECOVERY_PAYLOAD_PATH);
  }

  int fd = checkFile("rom0:PSXVER");
  if (fd >= 0)
    // Assume the loader has switched PSX into PS2 mode
    settings.patcherFlags |= FLAG_PSX;

  if (fileXioMount("pfs0:", HOSD_CONF_PARTITION, 0))
    launchPayload(RECOVERY_PAYLOAD_PATH);

  // Read config file
  loadConfig();

  if (settings.patcherFlags & FLAG_QUICK_START_COVER) {
    uintptr_t coverStageAddress = (EXTRA_RELOC_ADDR + size_launcher_elf + size_legacy_ps2atad_irx + 63) & ~((uintptr_t)63);
    quickStartCoverStage("pfs0:" HOSD_QUICK_START_COVER_PATH, (void *)coverStageAddress, USER_MEM_END_ADDR - coverStageAddress);
  }

  fileXioUmount("pfs0:");

  if (fileXioMount("pfs0:", HOSD_SYS_PARTITION, 0))
    launchPayload(RECOVERY_PAYLOAD_PATH);

  showSplash();

  // Check if HDD OSD executable exists
  int haveOSD = checkFile("pfs0:/osd100/hosdsys.elf");
  if (haveOSD < 0)
    haveOSD = checkFile("pfs0:/osd100/OSDSYS_A.XLF");

  if (haveOSD >= 0)
    launchOSDSYS(argc, argv);

  // Fallback to RECOVERY_PAYLOAD_PATH
  fileXioUmount("pfs0:");
  launchPayload(RECOVERY_PAYLOAD_PATH);
}

// Returns >=0 if file exists
int checkFile(char *path) {
  int res = fioOpen(path, FIO_O_RDONLY);
  if (res < 0) {
    return -1;
  }
  fioClose(res);
  return res;
}
#endif
