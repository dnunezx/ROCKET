#include "gs.h"
#include "dprintf.h"
#include "patches_common.h"
#include "patterns_gs.h"
#include "quick_start_cover.h"
#include "cube_menu.h"
#include "settings.h"
#include <debug.h>

//
// 480p/1080i patch.
// Partially based on Neutrino GSM
//

// Defined and initialized in patches_version.c
extern sceGsGParam *(*sceGsGetGParam)(void);

// Struct passed to sceGsPutDispEnv
typedef struct {
  uint64_t pmode;
  uint64_t smode2;
  uint64_t dispfb;
  uint64_t display;
  uint64_t bgcolor;
} sceGsDispEnv;

static void (*origSetGsCrt)(short int interlace, short int mode, short int ffmd) = NULL;
static GSVideoMode selectedMode = 0;

static void (*originalGsPutDrawEnv)(void *drawEnvPacket) = NULL;

static void rocketGsPutDrawEnv(void *drawEnvPacket) {
  if (settings.patcherFlags & FLAG_QUICK_START_COVER)
    quickStartCoverCaptureDrawEnv(drawEnvPacket);
#ifndef HOSD
  if (settings.patcherFlags & FLAG_CUBE_MENU)
    rocketCubeMenuCaptureDrawEnv(drawEnvPacket);
#endif
  originalGsPutDrawEnv(drawEnvPacket);
}

void patchGSFramebufferTracking(uint8_t *osd) {
  uint8_t *ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternGsPutDispEnv, (uint8_t *)patternGsPutDispEnv_mask,
                                     sizeof(patternGsPutDispEnv));
  if (!ptr) {
    DPRINTF("[ROCKET cover] sceGsSwapDBuff pattern not found\n");
    return;
  }

  // sceGsSwapDBuff has one sceGsPutDrawEnv call in each buffer branch.
  // The original pattern covered only the first branch, leaving buffer 0
  // untracked on ROMs that spend their menu frames on that path.
  uint32_t drawInstruction1 = _lw((uint32_t)(ptr + 16));
  uint32_t drawInstruction0 = _lw((uint32_t)(ptr + 32));
  if ((drawInstruction1 & 0xfc000000) != 0x0c000000 || (drawInstruction0 & 0xfc000000) != 0x0c000000) {
    DPRINTF("[ROCKET cover] drawenv calls invalid at %08x: %08x/%08x\n", (uint32_t)ptr, drawInstruction1, drawInstruction0);
    return;
  }

  void (*drawTarget1)(void *drawEnvPacket) = (void *)((drawInstruction1 & 0x03ffffff) << 2);
  void (*drawTarget0)(void *drawEnvPacket) = (void *)((drawInstruction0 & 0x03ffffff) << 2);
  if (drawTarget1 == rocketGsPutDrawEnv || drawTarget0 == rocketGsPutDrawEnv)
    return;
  if (drawTarget1 != drawTarget0) {
    DPRINTF("[ROCKET cover] drawenv targets differ: %08x/%08x\n", (uint32_t)drawTarget1, (uint32_t)drawTarget0);
    return;
  }
  originalGsPutDrawEnv = drawTarget1;
  DPRINTF("[ROCKET cover] drawenv hooks %08x/%08x -> %08x\n", (uint32_t)(ptr + 16), (uint32_t)(ptr + 32),
          (uint32_t)drawTarget1);

  uint32_t drawReplacement = 0x0c000000 | (((uint32_t)rocketGsPutDrawEnv >> 2) & 0x03ffffff);
  _sw(drawReplacement, (uint32_t)(ptr + 16));
  _sw(drawReplacement, (uint32_t)(ptr + 32));
}

// Using dedicated functions instead of switching on selectedMode because SetGsCrt is executed in kernel mode
static void setGsCrt480p(short int interlace, short int mode, short int ffmd) {
  // Override out mode
  origSetGsCrt(0, GS_MODE_DTV_480P, ffmd);
  return;
}
static void setGsCrt1080i(short int interlace, short int mode, short int ffmd) {
  // Override out mode
  origSetGsCrt(1, GS_MODE_DTV_1080I, ffmd);
  return;
}

// sceGsPutDispEnv function replacement
void gsPutDispEnv(sceGsDispEnv *disp) {
  if (sceGsGetGParam) {
    // Modify gsGsGParam (needed to show the proper mode in the Version submenu, completely cosmetical)
    sceGsGParam *gParam = sceGsGetGParam();
    switch (selectedMode) {
    case GS_MODE_DTV_480P:
      gParam->sceGsInterMode = 0;
    case GS_MODE_DTV_1080I:
      gParam->sceGsOutMode = selectedMode;
    default:
    }
  }
  // Override writes to SMODE2/DISPLAY2 registers
  switch (selectedMode) {
  case GS_MODE_DTV_480P:
    GS_SET_SMODE2(0, 1, 0);
    GS_SET_DISPLAY2(318, 50, 1, 1, 1279, 447);
    break;
  case GS_MODE_DTV_1080I:
    *GS_REG_SMODE2 = disp->smode2;
    GS_SET_DISPLAY2(558, 130, 1, 1, 1279, 895);
    break;
  default:
    *GS_REG_SMODE2 = disp->smode2;
    *GS_REG_DISPLAY2 = disp->display;
  }

  *GS_REG_PMODE = disp->pmode;
  *GS_REG_DISPFB2 = disp->dispfb;
  *GS_REG_BGCOLOR = disp->bgcolor;
}

// Overrides SetGsCrt and sceGsPutDispEnv functions to support 480p and 1080i output modes
// ALWAYS call restoreGSVideoMode before launching apps
void patchGSVideoMode(uint8_t *osd, GSVideoMode outputMode) {
  if (outputMode < GS_MODE_DTV_480P)
    return; // Do not apply patch for PAL/NTSC modes

  // Find sceGsPutDispEnv address
  uint8_t *ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternGsPutDispEnv, (uint8_t *)patternGsPutDispEnv_mask, sizeof(patternGsPutDispEnv));
  if (!ptr)
    return;

  // Get the address of the original SetGsCrt handler and translate it to kernel mode address range used by syscalls (kseg0)
  origSetGsCrt = (void *)(((uint32_t)GetSyscallHandler(0x2) & 0x0fffffff) | 0x80000000);
  if (!origSetGsCrt)
    return;

  // Replace call to sceGsPutDispEnv with the custom function
  uint32_t tmp = 0x0c000000;
  tmp |= ((uint32_t)gsPutDispEnv >> 2);
  _sw(tmp, (uint32_t)ptr); // jal gsPutDispEnv

  // Replace SetGsCrt with custom handler
  switch (outputMode) {
  case GS_MODE_DTV_480P:
    selectedMode = outputMode;
    SetSyscall(0x2, (void *)(((uint32_t)(setGsCrt480p) & ~0xE0000000) | 0x80000000));
    break;
  case GS_MODE_DTV_1080I:
    selectedMode = outputMode;
    SetSyscall(0x2, (void *)(((uint32_t)(setGsCrt1080i) & ~0xE0000000) | 0x80000000));
    break;
  default:
  }
}

// Restores SetGsCrt.
// Can be safely called even if GS video mode patch wasn't applied
void restoreGSVideoMode() {
  if (!origSetGsCrt)
    return;

  // Restore the original syscall handler
  SetSyscall(0x2, origSetGsCrt);
}

#ifndef HOSD
// Overrides SetGsCrt and sceGsPutDispEnv functions to support 480p and 1080i output modes
// ALWAYS call restoreGSVideoMode before launching apps
uint32_t osdOffset = 0x300000;
void patchGSVideoModeProtokernel(uint8_t *osd, GSVideoMode outputMode) {
  if (outputMode < GS_MODE_DTV_480P)
    return; // Do not apply patch for PAL/NTSC modes

  // Get the address of the original SetGsCrt handler and translate it to kernel mode address range used by syscalls (kseg0)
  origSetGsCrt = (void *)(((uint32_t)GetSyscallHandler(0x2) & 0x0fffffff) | 0x80000000);
  if (!origSetGsCrt)
    return;

  // Find sceGsPutDispEnv address
  // There are three occurrences of sceGsPutDispEnv at base addresses
  // 0x500000, 0x600000 and 0x700000. OSDSYS is loaded at 0x200000
  while (osdOffset < 0x600000) {
    uint8_t *ptr = findPatternWithMask(osd + osdOffset, 0x100000, (uint8_t *)patternGsPutDispEnv, (uint8_t *)patternGsPutDispEnv_mask,
                                       sizeof(patternGsPutDispEnv));
    if (!ptr) {
      origSetGsCrt = NULL;
      return;
    }

    // Replace call to sceGsPutDispEnv with the custom function
    uint32_t tmp = 0x0c000000;
    tmp |= ((uint32_t)gsPutDispEnv >> 2);
    _sw(tmp, (uint32_t)ptr); // jal gsPutDispEnv

    osdOffset += 0x100000;
  }

  // Replace SetGsCrt with custom handler
  switch (outputMode) {
  case GS_MODE_DTV_480P:
    selectedMode = outputMode;
    SetSyscall(0x2, (void *)(((uint32_t)(setGsCrt480p) & ~0xE0000000) | 0x80000000));
    break;
  case GS_MODE_DTV_1080I:
    selectedMode = outputMode;
    SetSyscall(0x2, (void *)(((uint32_t)(setGsCrt1080i) & ~0xE0000000) | 0x80000000));
    break;
  default:
  }
}
#endif
