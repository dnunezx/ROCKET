#include "power_button.h"
#include "launcher.h"
#include "patches_common.h"
#include <stddef.h>

#define POWER_COMMAND_INDEX 0x12
#define EE_RAM_END 0x02000000u

// Sony's SIF system-command entries contain two words, unlike the newer
// PS2SDK structure. Require its exact accessor before using this layout.
static uint32_t addCommandPattern[] = {
    0x04810004, 0x000418c0, 0x3c020000, 0x10000003, 0x8c440000,
    0x3c020000, 0x8c440000, 0x00641821, 0xac660004, 0x03e00008, 0xac650000,
};
static uint32_t addCommandMask[] = {
    0xffffffff, 0xffffffff, 0xffff0000, 0xffffffff, 0xffff0000,
    0xffff0000, 0xffff0000, 0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff,
};

typedef struct {
  uint32_t handler;
  uint32_t argument;
} NativeCommandEntry;

static uint32_t *nativeSystemTableSlot;
static NativeCommandEntry *installedPowerEntry;
static volatile uint32_t powerButtonPending;
// Also retained for hardware/emulator diagnostics: -1 unsupported, 0 waiting,
// 1 installed, 2 native handler preserved, 3 shutdown dispatched.
static int powerButtonState = -1;

static int validRam(uint32_t address, uint32_t size) {
  return !(address & 3) && address >= 0x00200000u && address <= EE_RAM_END - size;
}

static void powerButtonCommand(void *packet, void *argument) {
  (void)packet;
  (void)argument;
  // This runs in a DMA interrupt. Defer all cleanup, RPC and ELF execution to
  // the menu thread, exactly as for the on-screen Shutdown selection.
  powerButtonPending = 1;
}

void rocketPowerButtonPrepare(uint8_t *osd) {
  nativeSystemTableSlot = NULL;
  installedPowerEntry = NULL;
  powerButtonPending = 0;
  powerButtonState = -1;
  uint32_t *code = (void *)findPatternWithMask(osd, 0x100000,
      (uint8_t *)addCommandPattern, (uint8_t *)addCommandMask, sizeof(addCommandPattern));
  if (!code)
    return;

  uint32_t slot = ((code[2] & 0xffff) << 16) + (int16_t)(code[4] & 0xffff);
  uint32_t userSlot = ((code[5] & 0xffff) << 16) + (int16_t)(code[6] & 0xffff);
  if (!validRam(slot, 16) || userSlot != slot + 8)
    return;
  nativeSystemTableSlot = (void *)(uintptr_t)slot;
  powerButtonState = 0;
}

void rocketPowerButtonPoll(void) {
  if (powerButtonState == 0) {
    uint32_t table = nativeSystemTableSlot[0];
    uint32_t count = nativeSystemTableSlot[1];
    if (count <= POWER_COMMAND_INDEX || count > 64 || !validRam(table, count * 8)) {
      powerButtonState = -1;
      return;
    }
    NativeCommandEntry *entry = (void *)(uintptr_t)(table + POWER_COMMAND_INDEX * 8);
    // Leave ROMs with their own power handler in control. Do not reinitialize
    // SIF/RPC here: OSDSYS owns those services and its other command handlers.
    if (entry->handler) {
      powerButtonState = 2;
      return;
    }
    entry->argument = 0;
    entry->handler = (uint32_t)(uintptr_t)powerButtonCommand;
    installedPowerEntry = entry;
    powerButtonState = 1;
  }

  if (powerButtonState == 1 && powerButtonPending) {
    powerButtonPending = 0;
    powerButtonState = 3;
    launchItem("POWEROFF");
  }
}

void rocketPowerButtonDisarm(void) {
  if (installedPowerEntry && installedPowerEntry->handler == (uint32_t)(uintptr_t)powerButtonCommand)
    installedPowerEntry->handler = 0;
  installedPowerEntry = NULL;
  powerButtonPending = 0;
  powerButtonState = -1;
}
