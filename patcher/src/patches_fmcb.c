// FMCB 1.8 OSDSYS patches by Neme
// FMCB 1.9 patches by sp193
#include "patches_fmcb.h"
#include "init.h"
#include "launcher.h"
#include "patches_common.h"
#include "patches_osdmenu.h"
#include "patterns_fmcb.h"
#include "rocket_scan.h"
#include "quick_start_cover.h"
#include "cube_menu.h"
#ifndef HOSD
#include "quick_play.h"
#include "power_button.h"
#endif
#include "settings.h"
#include <kernel.h>
#include <loadfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t osdMenu[4 + CUSTOM_ITEMS * 2];

struct OSDMenuInfo {
  uint32_t unknown1;
  uint32_t *menuPtr;
  uint32_t entryCount;
  uint32_t unknown2;
  uint32_t currentEntry;
};

static struct OSDMenuInfo *menuInfo = NULL;
#define OSD_MAGIC 0x39390000 // arbitrary number to identify added menu items

static int visibleMenuItemIdx[CUSTOM_ITEMS];
static int visibleMenuItemCount = 0;
static int menuUsesStringIndices = 1;

struct NativeStockLayout {
  OSDLayoutFamily family;
  int menuX;
  int centerY;
  int rowSpacing;
  int rowY[2];
  uint8_t observedRows;
  uint8_t initialized;
};

static struct NativeStockLayout nativeStockLayout;

static int adaptiveStockLayoutEnabled(void) { return (settings.patcherFlags & FLAG_ADAPTIVE_STOCK_LAYOUT) != 0; }

static void resetNativeStockLayout(void) {
  memset(&nativeStockLayout, 0, sizeof(nativeStockLayout));
  nativeStockLayout.family = settings.layoutFamily;

  // Every supported native OSDSYS family uses the right-side 430 anchor. ROM
  // 1.00/1.01 expose it through MBROWS; later families embed it in OSDSYS.
  nativeStockLayout.menuX = 430;
  nativeStockLayout.centerY = 110;

  // Native menu draw code uses 16-unit NTSC rows and 18-unit PAL rows. Runtime
  // observation below replaces this family/region fallback with the exact
  // spacing and center supplied by the active ROM and video path.
  nativeStockLayout.rowSpacing = (settings.videoMode == GS_MODE_PAL || (!settings.videoMode && settings.romver[4] == 'E')) ? 18 : 16;
  nativeStockLayout.initialized = 1;
}

static void observeNativeStockLayout(int X, int Y, int num) {
  if (!adaptiveStockLayoutEnabled())
    return;
  if (!nativeStockLayout.initialized)
    resetNativeStockLayout();

  if (X > 0)
    nativeStockLayout.menuX = X;

  int item = num / 8;
  if (item < 0 || item > 1)
    return;

  nativeStockLayout.rowY[item] = Y;
  nativeStockLayout.observedRows |= 1 << item;
  if (nativeStockLayout.observedRows == 0x03) {
    int spacing = nativeStockLayout.rowY[1] - nativeStockLayout.rowY[0];
    if (spacing < 0)
      spacing = -spacing;
    if (spacing >= 8 && spacing <= 32) {
      nativeStockLayout.rowSpacing = spacing;
      nativeStockLayout.centerY = (nativeStockLayout.rowY[0] + nativeStockLayout.rowY[1]) / 2;
    }
  }
}

static int resolvedMenuX(void) {
  if (!adaptiveStockLayoutEnabled() || (settings.layoutOverrideFlags & LAYOUT_OVERRIDE_MENU_X))
    return settings.menuX;
  return nativeStockLayout.menuX;
}

static int resolvedMenuCenterY(void) {
  if (!adaptiveStockLayoutEnabled() || (settings.layoutOverrideFlags & LAYOUT_OVERRIDE_MENU_Y))
    return settings.menuY;
  return nativeStockLayout.centerY;
}

static int resolvedMenuSpacing(void) {
  if (!adaptiveStockLayoutEnabled() || (settings.layoutOverrideFlags & LAYOUT_OVERRIDE_MENU_SPACING))
    return settings.menuSpacing;
  return nativeStockLayout.rowSpacing;
}

#ifndef HOSD
static int16_t menuPadOffset = 0;
static int menuPadAvailable = 0;
static uint32_t lastMenuButtons = 0;
static uint32_t menuInputTrampoline[6] __attribute__((aligned(16)));
static void (*runOriginalMenuInput)(void) = NULL;
static int hidePopupOpen = 0;
static int hidePopupSelection = 0;
static uint8_t hidePopupOriginalState[CUSTOM_ITEMS];
static int scanPopupOpen = 0;
static int scanPopupSelection = 0;
static unsigned int scanDeviceMask = ROCKET_SCAN_DEFAULT_DEVICES;
static enum {
  GAMES_PAGE_CLOSED,
  GAMES_PAGE_OPEN,
  GAMES_PAGE_CLOSING,
} gamesPage;
#ifdef ROCKET_NEXUS_HDD
static char nexusBootPath[] = "hdd0:__system:pfs:/p2lboot/osdboot.elf";
static int bootConfirmReleased;
#endif

static int cubeMenuActive(void);

static int canOpenGamesPage(void) {
  return menuPadAvailable && runOriginalMenuInput && menuInfo && cubeMenuActive();
}

// OSDSYS stores the two pad-button bytes in display/input order rather than
// libpad's native uint16_t order. For example, libpad Start 0x0008 is 0x0800 here.
#define MENU_BUTTON_START 0x0800
#define MENU_BUTTON_UP 0x1000
#define MENU_BUTTON_RIGHT 0x2000
#define MENU_BUTTON_DOWN 0x4000
#define MENU_BUTTON_LEFT 0x8000
#define MENU_BUTTON_CONFIRM 0x0060 // Accept either regional confirm button.
#define MENU_BUTTON_TRIANGLE 0x0010
#define MENU_BUTTON_SQUARE 0x0080
#endif

static int menuItemShouldBeHidden(int settingsIdx) {
#ifndef HOSD
  return (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS) && isMenuItemHidden(settings.menuItemIdx[settingsIdx]);
#else
  return 0;
#endif
}

static void rebuildOSDMenu(void) {
  visibleMenuItemCount = 0;

  for (int i = 0; i < settings.menuItemCount; i++) {
    char *name = settings.menuItemName[i];
    if (settings.quickStartItem > 0 && settings.menuItemIdx[i] == settings.quickStartItem &&
        settings.menuItemSource[i] == MENU_ITEM_SOURCE_MAIN) {
      // Apply the new label to existing CNFs while preserving the item ID.
      char *label = name[0] == '$' && name[1] == '!' ? name + 2 : name;
      if (!strcmp(label, "Quick Play") || !strcmp(label, "Replay"))
        strcpy(label, "RePlay");
    }

    if (menuItemShouldBeHidden(i))
      continue;

    visibleMenuItemIdx[visibleMenuItemCount] = i;
    uint32_t itemName = menuUsesStringIndices ? OSD_MAGIC + i : (uint32_t)name;
    osdMenu[4 + visibleMenuItemCount * 2] = itemName;
    osdMenu[5 + visibleMenuItemCount * 2] = menuUsesStringIndices ? 0 : itemName;
    visibleMenuItemCount++;
  }

  menuInfo->menuPtr = osdMenu;
  menuInfo->entryCount = 2 + visibleMenuItemCount;
  if (menuInfo->currentEntry >= menuInfo->entryCount)
    menuInfo->currentEntry = menuInfo->entryCount - 1;
}

// Handles custom menu entries
int handleMenuEntry(int selected) {
  if (selected == 1)
    return 1;

  if (selected >= 2 + visibleMenuItemCount)
    return 0;

  if (selected - 2 < 0)
    return 0;

  int settingsIdx = visibleMenuItemIdx[selected - 2];
  if (settingsIdx < 0)
    return 0;

  const char *name = settings.menuItemName[settingsIdx];
  if (name[0] == '$' && name[1] == '!')
    return 0;

  int idx = settings.menuItemIdx[settingsIdx];

#if !defined(HOSD) && !defined(ROCKET_NEXUS_HDD)
  if (settings.menuItemSource[settingsIdx] == MENU_ITEM_SOURCE_MAIN &&
      idx == settings.quickStartItem && !strcmp(name, "RePlay")) {
    char path[] = ROCKET_LUNA_ELF;
    path[2] = settings.mcSlot == 1 ? '1' : '0';
    launchItemWithArgument(path, ROCKET_REPLAY_ARG);
    return 0;
  }
#endif

  // Build the item string for the launcher
  char item[48] = {0};
#ifndef HOSD
  if (settings.menuItemSource[settingsIdx] == MENU_ITEM_SOURCE_DISCOVERED) {
    int slot = settings.mcSlot == 1 ? 1 : 0;
    sprintf(item, "osdm:r%d:%d", slot, idx);
  } else
#endif
  {
#ifdef EMBED_CNF
    // osdm:a<8-char address>:<8-char CNF size>:<3-char idx>
    // Relocate the CNF file to the memory unused by the launcher code
    memcpy((void *)(EXTRA_RELOC_ADDR + size_launcher_elf), (void *)embedded_cnf, size_embedded_cnf);
    sprintf(item, "osdm:a%08lX:%08lX:%d", (uint32_t)(EXTRA_RELOC_ADDR + size_launcher_elf), (uint32_t)size_embedded_cnf, idx);
#else
    // osdm:d<1-char slot>:<item idx>
#ifndef HOSD
    int slot = settings.mcSlot == 1 ? 1 : 0;
#else
    int slot = 9;
#endif
    sprintf(item, "osdm:d%d:%d", slot, idx);
#endif
  }

  launchItem(item);
  return 0;
}

// Returns the pointer to OSD string
const char *getStringPointer(const char **strings, uint32_t index) {
  if ((index & 0xffff0000) == OSD_MAGIC) {
    uint32_t settingsIdx = index & 0xffff;
    if (settingsIdx >= CUSTOM_ITEMS)
      return "";

    char *str = settings.menuItemName[settingsIdx];
    if (str[0] == '$' && str[1] == '!')
      return str + 2;
    return str;
  }

  return strings[index];
}

// Patches OSD menu to include custom menu entries
void patchMenu(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, menuAddr, osdstrAddr, entryAddr;

  // Try to find the menu info struct
  for (tmp = 0; tmp < 0x100000; tmp = (uint32_t)(ptr - osd + 4)) {
    ptr = findPatternWithMask(osd + tmp, 0x100000 - tmp, (uint8_t *)patternMenuInfo, (uint8_t *)patternMenuInfo_mask, sizeof(patternMenuInfo));
    if (!ptr)
      return;

// Found if the current address points to the pointer to "Browser" string
#ifndef HOSD
    if (_lw((uint32_t)ptr + 4) == (uint32_t)ptr - 4 * 4)
#else
    if (_lw((uint32_t)ptr + 4) == (uint32_t)ptr - 8 * 4)
#endif
      break;
  }
  menuAddr = (uint32_t)ptr;

  menuInfo = (struct OSDMenuInfo *)menuAddr;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternOSDString, (uint8_t *)patternOSDString_mask, sizeof(patternOSDString));
  if (!ptr)
    return;
  osdstrAddr = (uint32_t)ptr;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternUserInputHandler, (uint8_t *)patternUserInputHandler_mask,
                            sizeof(patternUserInputHandler));
  if (!ptr)
    return;
  entryAddr = (uint32_t)ptr;

  // Patch the OSD string function
  tmp = 0x0c000000;
  tmp |= ((uint32_t)getStringPointer >> 2);
  _sw(0x0200282d, osdstrAddr + 2 * 4); // daddu  a1, s0, zero
                                       // lw     a0, $xxxx(v0)
  _sw(tmp, osdstrAddr + 4 * 4);        // jal    getStringPointer
  _sw(0x00000000, osdstrAddr + 5 * 4); // nop

  // Patch the user input handling function
  tmp = 0x0c000000;
  tmp |= ((uint32_t)handleMenuEntry >> 2);
  _sw(tmp, entryAddr + 2 * 4);           // jal    handleMenuEntry
  tmp = _lw(entryAddr + 3 * 4) & 0xffff; //
  tmp |= 0x8c440000;                     //
  _sw(tmp, entryAddr + 3 * 4);           // lw     a0, $xxxx(v0)
  _sw(0x1040000a, entryAddr + 4 * 4);    // beq    v0, zero, exit

// Build the OSD menu
#ifndef HOSD
  osdMenu[0] = _lw(menuAddr - 4 * 4); // "Browser"
  osdMenu[1] = _lw(menuAddr - 3 * 4);
  osdMenu[2] = _lw(menuAddr - 2 * 4); // "System Configuration"
  osdMenu[3] = _lw(menuAddr - 1 * 4);
#else
  // HDD-OSD uses four values per entry, but
  // patchDrawMenu fixes this to two values per entry
  osdMenu[0] = _lw(menuAddr - 8 * 4); // "Browser" string index
  osdMenu[1] = _lw(menuAddr - 7 * 4);
  osdMenu[2] = _lw(menuAddr - 4 * 4); // "System Configuration" string index
  osdMenu[3] = _lw(menuAddr - 3 * 4);
#endif

  menuUsesStringIndices = 1;
  rebuildOSDMenu();
}

#ifndef HOSD
static uint32_t readMenuButtons(int16_t offset) {
  uint32_t osdGp;
  asm volatile("move %0, $gp" : "=r"(osdGp)::);
  return _lw(osdGp + offset);
}

static void openHideMenuPopup(void) {
  if (!menuInfo)
    return;

  for (int i = 0; i < settings.menuItemCount; i++)
    hidePopupOriginalState[i] = isMenuItemHidden(settings.menuItemIdx[i]);

  hidePopupSelection = 0;
  if (menuInfo->currentEntry >= 2) {
    int visibleIdx = menuInfo->currentEntry - 2;
    if (visibleIdx >= 0 && visibleIdx < visibleMenuItemCount)
      hidePopupSelection = visibleMenuItemIdx[visibleIdx];
  }

  hidePopupOpen = 1;
}

static void cancelHideMenuPopup(void) {
  for (int i = 0; i < settings.menuItemCount; i++)
    setMenuItemHidden(settings.menuItemIdx[i], hidePopupOriginalState[i]);

  hidePopupOpen = 0;
  scanPopupOpen = 0;
}

static void saveAndCloseHideMenuPopup(void) {
  hidePopupOpen = 0;
  reloadOSDSYSAfterMenuChange();
}

static void handleHidePopupInput(uint32_t pressedButtons, uint32_t repeatButtons) {
  if (!hidePopupOpen) {
    if (pressedButtons & MENU_BUTTON_START)
      openHideMenuPopup();
    return;
  }

  if (scanPopupOpen) {
    if ((repeatButtons & MENU_BUTTON_UP) && scanPopupSelection > 0)
      scanPopupSelection--;
    else if ((repeatButtons & MENU_BUTTON_DOWN) && scanPopupSelection < 4)
      scanPopupSelection++;

    if (pressedButtons & MENU_BUTTON_CONFIRM) {
      if (scanPopupSelection < 4)
        scanDeviceMask ^= 1u << scanPopupSelection;
      else if (scanDeviceMask)
        launchAppScanner(scanDeviceMask);
    }

    if (pressedButtons & MENU_BUTTON_TRIANGLE)
      scanPopupOpen = 0;
    else if ((pressedButtons & MENU_BUTTON_START) && scanDeviceMask)
      launchAppScanner(scanDeviceMask);
    return;
  }

  if ((repeatButtons & MENU_BUTTON_UP) && hidePopupSelection > 0)
    hidePopupSelection--;
  else if ((repeatButtons & MENU_BUTTON_DOWN) && hidePopupSelection + 1 < settings.menuItemCount)
    hidePopupSelection++;

  if ((pressedButtons & MENU_BUTTON_CONFIRM) && settings.menuItemCount > 0) {
    int itemIdx = settings.menuItemIdx[hidePopupSelection];
    setMenuItemHidden(itemIdx, !isMenuItemHidden(itemIdx));
  }

  if (pressedButtons & MENU_BUTTON_SQUARE) {
    scanPopupOpen = 1;
    scanPopupSelection = 0;
    return;
  }

  if (pressedButtons & MENU_BUTTON_TRIANGLE)
    cancelHideMenuPopup();
  else if (pressedButtons & MENU_BUTTON_START)
    saveAndCloseHideMenuPopup();
}

static void handleGamesPageInput(uint32_t pressedButtons) {
  if (pressedButtons & MENU_BUTTON_SQUARE) {
    gamesPage = GAMES_PAGE_CLOSING;
    return;
  }

  int direction = 0;
  if (pressedButtons & (MENU_BUTTON_LEFT | MENU_BUTTON_UP))
    direction = -1;
  else if (pressedButtons & (MENU_BUTTON_RIGHT | MENU_BUTTON_DOWN))
    direction = 1;
  if (direction) {
    rocketCubeMenuMoveFavorite(direction);
    return;
  }

#ifdef ROCKET_NEXUS_HDD
  if (pressedButtons & MENU_BUTTON_TRIANGLE)
    launchItem(nexusBootPath);
#else
  char *path = rocketGamesLunaPath();
  if (!path)
    return;
  if (pressedButtons & MENU_BUTTON_TRIANGLE) {
    launchItem(path);
    return;
  }
  if ((pressedButtons & MENU_BUTTON_CONFIRM) && rocketCubeMenuFavoriteCanPlay()) {
    int selected = rocketCubeMenuSelectedFavorite();
    const RocketRingFavorite *favorite = rocketGamesFavorite(selected);
    char argument[sizeof(ROCKET_FAVORITE_ARG) + 16];
    snprintf(argument, sizeof(argument), ROCKET_FAVORITE_ARG "%d,%08lX", selected,
             (unsigned long)favorite->launchHash);
    launchItemWithArgument(path, argument);
  }
#endif
}

// Overlays own input while open so that the native selection stays in place.
static void handleRocketMenuInput(void) {
  uint32_t normalButtons = readMenuButtons(menuPadOffset);
  uint32_t repeatButtons = readMenuButtons(menuPadOffset + 8);
  uint32_t pressedButtons = normalButtons & ~lastMenuButtons;
  lastMenuButtons = normalButtons;
#ifdef ROCKET_NEXUS_HDD
  if (!bootConfirmReleased) {
    if (normalButtons & MENU_BUTTON_CONFIRM)
      return;
    bootConfirmReleased = 1;
  }
#endif

  if (hidePopupOpen) {
    handleHidePopupInput(pressedButtons, repeatButtons);
    return;
  }

  if (gamesPage != GAMES_PAGE_CLOSED) {
    if (!cubeMenuActive())
      gamesPage = GAMES_PAGE_CLOSED;
    else if (gamesPage == GAMES_PAGE_OPEN)
      handleGamesPageInput(pressedButtons);
    return;
  }

  if ((pressedButtons & MENU_BUTTON_SQUARE) && canOpenGamesPage()) {
    rocketCubeMenuOpenFavorites();
    gamesPage = GAMES_PAGE_OPEN;
    return;
  }

  if (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS) {
    handleHidePopupInput(pressedButtons, repeatButtons);
    if (hidePopupOpen)
      return;
  }

  runOriginalMenuInput();
}
#endif

static uint32_t colorSelected[4] __attribute__((aligned(16)));
static uint32_t colorUnselected[4] __attribute__((aligned(16)));

static void (*DrawMenuItem)(int X, int Y, uint32_t *color, int alpha, const char *string);
// Protokernel DrawMenuItem expects a pointer to string address, not the string address
// For later consoles, this function is set to DrawMenuItem
static void (*DrawMenuItemStringPtr)(int X, int Y, uint32_t *color, int alpha, const char *string);

static int quickStartEntryIsSelected(int num) {
  int visibleIndex = num / 8 - 2;
  if (visibleIndex < 0 || visibleIndex >= visibleMenuItemCount)
    return 0;

  int settingsIndex = visibleMenuItemIdx[visibleIndex];
  return settings.menuItemSource[settingsIndex] == MENU_ITEM_SOURCE_MAIN && settings.menuItemIdx[settingsIndex] == settings.quickStartItem;
}
static void (*DrawIcon)(int type, int X, int Y, int alpha);
#ifndef HOSD
static int (*MeasureMenuItemString)(const char *string);
static void (*SetNativeFontScale)(float scale);
static volatile float *nativeFontScale;
#define ROCKET_NATIVE_FONT_SCALE 1.0f
#endif
static int dx = 0;
static int vel, acc;
static int offsY = 0;
static int fontHeight = 16;

#ifndef HOSD
#define HIDE_POPUP_ROWS 6
#define MANAGEMENT_POPUP_CENTER_X 320
// Native OSDSYS icon types (Select, Start, Square, Triangle, Cross, Circle).
#define OSDSYS_ICON_START 1
#define OSDSYS_ICON_TRIANGLE 3
#define OSDSYS_ICON_SQUARE 2
#define OSDSYS_FACE_ICON_TEXT_OFFSET 28
#define OSDSYS_POPUP_ACTION_GAP 24

static int mainMenuVersionIconX = -1;
static int mainMenuEnterTextWidth = -1;

static int mainMenuActionWidth(void) {
  return OSDSYS_FACE_ICON_TEXT_OFFSET + (MeasureMenuItemString ? MeasureMenuItemString("Menu") : 40);
}

static int mainMenuFavoritesPromptWidth(void) {
  return OSDSYS_FACE_ICON_TEXT_OFFSET + MeasureMenuItemString("Favorites");
}

static int mainMenuPromptGap(int enterRight, int menuWidth) {
  int gaps = menuWidth ? 3 : 2;
  int space = mainMenuVersionIconX - enterRight - menuWidth - mainMenuFavoritesPromptWidth();
  return space >= 6 * gaps ? space / gaps : -1;
}

static int resolvedMainMenuActionIconX(int enterIconX) {
  int enterTextWidth = mainMenuEnterTextWidth >= 0 ? mainMenuEnterTextWidth :
                       (MeasureMenuItemString ? MeasureMenuItemString("Enter") : 40);
  int enterRight = enterIconX + OSDSYS_FACE_ICON_TEXT_OFFSET + enterTextWidth;
  int menuWidth = mainMenuActionWidth();
  if (canOpenGamesPage()) {
    int gap = mainMenuPromptGap(enterRight, menuWidth);
    if (gap >= 0)
      return enterRight + gap;
  }
  int centerX = mainMenuVersionIconX >= 0 ? (enterRight + mainMenuVersionIconX) / 2 : MANAGEMENT_POPUP_CENTER_X;
  return centerX - menuWidth / 2;
}

static void drawPopupIconLabel(int icon, int centerX, int Y, uint32_t *color, int alpha, const char *label,
                               const char *fallbackLabel) {
  if (!DrawIcon || !MeasureMenuItemString) {
    DrawMenuItemStringPtr(centerX, Y, color, alpha, fallbackLabel);
    return;
  }

  int textWidth = MeasureMenuItemString(label);
  int iconX = centerX - (textWidth + OSDSYS_FACE_ICON_TEXT_OFFSET) / 2;
  DrawIcon(icon, iconX, Y, alpha);
  DrawMenuItemStringPtr(centerX + OSDSYS_FACE_ICON_TEXT_OFFSET / 2, Y, color, alpha, label);
}

static void drawPopupIconLabelAt(int icon, int leftX, int Y, uint32_t *color, int alpha, const char *label,
                                 int textWidth) {
  DrawIcon(icon, leftX, Y, alpha);
  DrawMenuItemStringPtr(leftX + OSDSYS_FACE_ICON_TEXT_OFFSET + textWidth / 2, Y, color, alpha, label);
}

static void drawHidePopupActionBar(int centerX, int Y, uint32_t *color, int alpha) {
  if (!DrawIcon || !MeasureMenuItemString) {
    DrawMenuItemStringPtr(centerX, Y, color, alpha, "Square: Scan  START: Save  Triangle: Cancel");
    return;
  }

  const int scanTextWidth = MeasureMenuItemString("Scan");
  const int saveTextWidth = MeasureMenuItemString("Save");
  const int cancelTextWidth = MeasureMenuItemString("Cancel");
  const int scanWidth = OSDSYS_FACE_ICON_TEXT_OFFSET + scanTextWidth;
  const int saveWidth = OSDSYS_FACE_ICON_TEXT_OFFSET + saveTextWidth;
  const int cancelWidth = OSDSYS_FACE_ICON_TEXT_OFFSET + cancelTextWidth;
  const int totalWidth = scanWidth + saveWidth + cancelWidth + 2 * OSDSYS_POPUP_ACTION_GAP;
  int leftX = centerX - totalWidth / 2;

  drawPopupIconLabelAt(OSDSYS_ICON_SQUARE, leftX, Y, color, alpha, "Scan", scanTextWidth);
  leftX += scanWidth + OSDSYS_POPUP_ACTION_GAP;
  drawPopupIconLabelAt(OSDSYS_ICON_START, leftX, Y, color, alpha, "Save", saveTextWidth);
  leftX += saveWidth + OSDSYS_POPUP_ACTION_GAP;
  drawPopupIconLabelAt(OSDSYS_ICON_TRIANGLE, leftX, Y, color, alpha, "Cancel", cancelTextWidth);
}

static void drawScanPopup(int alpha) {
  static const char *deviceNames[] = {"Memory Cards", "USB Storage", "MX4SIO", "Internal HDD"};
  static char popupRow[96];
  const int rowSpacing = resolvedMenuSpacing();
  const int popupX = MANAGEMENT_POPUP_CENTER_X;
  const int lineCount = 9;
  const int popupTopY = adaptiveStockLayoutEnabled() ? resolvedMenuCenterY() - ((lineCount - 1) * rowSpacing) / 2
                                                     : settings.menuY - lineCount * (rowSpacing / 2);

  DrawMenuItemStringPtr(popupX, popupTopY, colorSelected, alpha, "Scan for Apps");
  DrawMenuItemStringPtr(popupX, popupTopY + rowSpacing, colorUnselected, alpha, "X/O: Toggle Sources");

  for (int i = 0; i < 4; i++) {
    snprintf(popupRow, sizeof(popupRow), "%c [%s] %s", scanPopupSelection == i ? '>' : ' ',
             (scanDeviceMask & (1u << i)) ? "ON " : "OFF", deviceNames[i]);
    DrawMenuItemStringPtr(popupX, popupTopY + (i + 2) * rowSpacing,
                          scanPopupSelection == i ? colorSelected : colorUnselected, alpha, popupRow);
  }

  snprintf(popupRow, sizeof(popupRow), "%c Start Scan", scanPopupSelection == 4 ? '>' : ' ');
  DrawMenuItemStringPtr(popupX, popupTopY + 6 * rowSpacing,
                        scanPopupSelection == 4 ? colorSelected : colorUnselected, alpha, popupRow);
  const int footerY = popupTopY + 7 * rowSpacing;
  drawPopupIconLabel(OSDSYS_ICON_START, popupX, footerY, colorUnselected, alpha, "Scan", "START: Scan");
  drawPopupIconLabel(OSDSYS_ICON_TRIANGLE, popupX, footerY + rowSpacing, colorUnselected, alpha, "Back", "Triangle: Back");
}

static void drawHideMenuPopup(int alpha) {
  static char popupRow[128];
  if (!nativeStockLayout.initialized)
    resetNativeStockLayout();

  if (scanPopupOpen) {
    drawScanPopup(alpha);
    return;
  }

  const int rowSpacing = resolvedMenuSpacing();
  int displayedRows = settings.menuItemCount;
  if (displayedRows > HIDE_POPUP_ROWS)
    displayedRows = HIDE_POPUP_ROWS;

  // Match ROCKET's adaptive stock layout: use the configured stock anchor and
  // center the complete visible block around it in 20-unit OSDSYS rows.
  // The stock menu anchor can sit as far right as X=430. Keep the wider
  // controls centered on the 640-unit OSDSYS canvas so they cannot be clipped.
  const int popupX = MANAGEMENT_POPUP_CENTER_X;
  const int popupLineCount = displayedRows + 3; // title, controls, rows, action bar
  const int popupTopY = adaptiveStockLayoutEnabled()
                            ? resolvedMenuCenterY() - ((popupLineCount - 1) * rowSpacing) / 2
                            : settings.menuY - popupLineCount * (rowSpacing / 2);
  const int controlsY = popupTopY + rowSpacing;
  const int firstRowY = controlsY + rowSpacing;
  const int footerY = firstRowY + displayedRows * rowSpacing;

  int firstItem = hidePopupSelection - HIDE_POPUP_ROWS / 2;
  if (firstItem < 0)
    firstItem = 0;
  if (firstItem + HIDE_POPUP_ROWS > settings.menuItemCount)
    firstItem = settings.menuItemCount - HIDE_POPUP_ROWS;
  if (firstItem < 0)
    firstItem = 0;

  DrawMenuItemStringPtr(popupX, popupTopY, colorSelected, alpha, "Hide Menu Entries");
  DrawMenuItemStringPtr(popupX, controlsY, colorUnselected, alpha, "Up/Down: Select  X/O: Toggle");

  int lastItem = firstItem + HIDE_POPUP_ROWS;
  if (lastItem > settings.menuItemCount)
    lastItem = settings.menuItemCount;

  for (int i = firstItem; i < lastItem; i++) {
    const char *name = settings.menuItemName[i];
    if (name[0] == '$' && name[1] == '!')
      name += 2;

    snprintf(popupRow, sizeof(popupRow), "%c [%s] %.72s", i == hidePopupSelection ? '>' : ' ',
             isMenuItemHidden(settings.menuItemIdx[i]) ? "HIDDEN " : "VISIBLE", name);
    DrawMenuItemStringPtr(popupX, firstRowY + (i - firstItem) * rowSpacing,
                          i == hidePopupSelection ? colorSelected : colorUnselected, alpha, popupRow);
  }

  drawHidePopupActionBar(popupX, footerY, colorUnselected, alpha);
}
#endif

#ifndef HOSD
static int cubeConfirmIcon = 4;

static int cubeNativeFontReady(void) {
  return DrawMenuItemStringPtr && DrawIcon && MeasureMenuItemString;
}

static int cubeMenuActive(void) {
  int spacing = nativeStockLayout.initialized ? nativeStockLayout.rowSpacing : fontHeight;
  // Keep the existing OSDSYS menu and button panel when the native renderer
  // cannot be located. The cube layout has no replacement bitmap font.
  return (settings.patcherFlags & FLAG_CUBE_MENU) && rocketCubeMenuReady() &&
         cubeNativeFontReady() && spacing >= 8 && spacing <= 32;
}

static int measureCubeNativeText(const char *text) {
  return MeasureMenuItemString(text);
}

static void drawCubeNativeText(int left, int Y, const char *text, uint64_t rgba) {
  uint32_t color[4] __attribute__((aligned(16))) = {
    rgba & 255, (rgba >> 8) & 255, (rgba >> 16) & 255, 128
  };
  // The native draw routine already uses the current OSDSYS font size. Do not
  // require or call a ROM-specific scale setter when no resizing is requested.
  DrawMenuItemStringPtr(left + MeasureMenuItemString(text) / 2, Y, color, (rgba >> 24) & 255, text);
}

static const char *cubeMenuLabel(int row) {
  if (row == 0) return "Browser";
  if (row == 1) return "System Configuration";
  int index = row-2;
  if (index < 0 || index >= visibleMenuItemCount) return "";
  const char *name = settings.menuItemName[visibleMenuItemIdx[index]];
  return name[0] == '$' && name[1] == '!' ? name+2 : name;
}

static int drawCubeMenuItem(int num, int selected, int alpha) {
  (void)selected;
  if (!cubeMenuActive() || !menuInfo) return 0;
  int count = 2 + visibleMenuItemCount, current = menuInfo->currentEntry;
  if (current < 0 || current >= count) current = 0;
  if (num == 0) {
    int spacing = nativeStockLayout.initialized ? nativeStockLayout.rowSpacing : fontHeight;
    int lunaStars = settings.patcherFlags & FLAG_LUNA_STARS;
    RocketCubeNativeUI ui = {measureCubeNativeText, drawCubeNativeText, spacing};
    rocketCubeMenuSetNativeUI(&ui);
    if (gamesPage != GAMES_PAGE_CLOSED) {
      RocketCubeMenuPage page = gamesPage == GAMES_PAGE_CLOSING ? ROCKET_CUBE_MENU_GAMES_EXIT : ROCKET_CUBE_MENU_GAMES;
      rocketCubeMenuSetQuickPlay(0);
      if (rocketCubeMenuDraw(rocketCubeMenuSelectedFavorite(), ROCKET_FAVORITE_SLOTS, alpha, 0, NULL,
                             page, lunaStars))
        return 1;
      gamesPage = GAMES_PAGE_CLOSED;
    }
    int item=current-2;
    rocketCubeMenuSetQuickPlay(item>=0 && item<visibleMenuItemCount &&
                              settings.menuItemSource[visibleMenuItemIdx[item]]==MENU_ITEM_SOURCE_MAIN &&
                              settings.menuItemIdx[visibleMenuItemIdx[item]]==settings.quickStartItem);
    rocketCubeMenuDraw(current, count, alpha, hidePopupOpen, cubeMenuLabel, ROCKET_CUBE_MENU_OSDSYS, lunaStars);
  }
  // The original popup retains its input and native text rendering.
  return !hidePopupOpen;
}

#endif

// Draws selected items
void drawMenuItemSelected(int X, int Y, uint32_t *color, int alpha, const char *string, int num) {
#ifndef HOSD
  rocketPowerButtonPoll();
#endif
#ifdef HOSD
  asm volatile("move %0, $s1" : "=r"(num)::); // For HDD-OSD, get menu index from s1 register
  num *= 8;                                   // Multiply by 8 to align with OSDSYS behavior
#endif
  int i;

  observeNativeStockLayout(X, Y, num);

  for (i = 0; i < 4; i++)
    colorSelected[i] = settings.colorSelected[i];
  for (i = 0; i < 4; i++)
    colorUnselected[i] = settings.colorUnselected[i];

  if (alpha > 0x80)
    alpha = 0x80;

#ifndef HOSD
  if (drawCubeMenuItem(num, 1, alpha)) return;
  if (hidePopupOpen) {
    drawHideMenuPopup(alpha);
    return;
  }
#endif

  if (!(settings.patcherFlags & FLAG_SCROLL_MENU)) { // Old style menu
    int rowSpacing = adaptiveStockLayoutEnabled() ? resolvedMenuSpacing() : 20;
    DrawMenuItem(resolvedMenuX(), Y - visibleMenuItemCount * (rowSpacing / 2), colorSelected, alpha, string);
  } else { // New style menu
    if (num == 0) {
      int amount;
      if (offsY < 0) {
        amount = -offsY >> 2;
        offsY += (amount > 0 ? amount : 1);
      } else if (offsY > 0) {
        amount = offsY >> 2;
        offsY -= (amount > 0 ? amount : 1);
      }
    }
    Y = (num << 1) - offsY;
    if ((Y < ((settings.displayedItems + 1) * (fontHeight / 2))) && (Y > -((settings.displayedItems + 1) * (fontHeight / 2)))) {
      vel -= acc;
      if (vel < -settings.cursorMaxVelocity || vel > settings.cursorMaxVelocity)
        acc = -acc;
      dx += vel;
      DrawMenuItem(settings.menuX, settings.menuY + Y, colorSelected, alpha, string);
      DrawMenuItemStringPtr(settings.menuX - 220 + (dx >> 8), settings.menuY + Y, colorSelected, alpha, settings.leftCursor);
      DrawMenuItemStringPtr(settings.menuX + 220 - (dx >> 8), settings.menuY + Y, colorSelected, alpha, settings.rightCursor);
    }
    DrawMenuItemStringPtr(settings.menuX, settings.menuY - (settings.displayedItems * (fontHeight / 2) + (fontHeight / 2)), colorSelected, alpha,
                          settings.menuDelimiterTop);
    DrawMenuItemStringPtr(settings.menuX, settings.menuY + (settings.displayedItems * (fontHeight / 2) + (fontHeight / 2)), colorSelected, alpha,
                          settings.menuDelimiterBottom);
  }

  if ((settings.patcherFlags & FLAG_QUICK_START_COVER) && quickStartEntryIsSelected(num))
    quickStartCoverDraw(settings.quickStartCoverX, settings.quickStartCoverY);
}

// Draws unselected items
void drawMenuItemUnselected(int X, int Y, uint32_t *color, int alpha, const char *string, int num) {
#ifndef HOSD
  rocketPowerButtonPoll();
#endif
#ifdef HOSD
  asm volatile("move %0, $s1" : "=r"(num)::); // For HDD-OSD, get menu index from s1 register
  num *= 8;                                   // Multiply by 8 to align with OSDSYS behavior
#endif
  int i;

  observeNativeStockLayout(X, Y, num);

#ifndef HOSD
  if (cubeMenuActive()) {
    for (i = 0; i < 4; i++) {
      colorSelected[i] = settings.colorSelected[i];
      colorUnselected[i] = settings.colorUnselected[i];
    }
    if (drawCubeMenuItem(num, 0, alpha)) return;
  }
  if (hidePopupOpen)
    return;
#endif

  for (i = 0; i < 4; i++)
    colorUnselected[i] = settings.colorUnselected[i];

  if (!(settings.patcherFlags & FLAG_SCROLL_MENU)) { // Old style menu
    int rowSpacing = adaptiveStockLayoutEnabled() ? resolvedMenuSpacing() : 20;
    DrawMenuItem(resolvedMenuX(), Y - visibleMenuItemCount * (rowSpacing / 2), colorUnselected, alpha, string);
  } else { // New style menu
    if (num == 0) {
      int amount, destY = menuInfo->currentEntry << 4;
      if (offsY < destY) {
        amount = (destY - offsY) >> 2;
        offsY += (amount > 0 ? amount : 1);
      } else if (offsY > destY) {
        amount = (offsY - destY) >> 2;
        offsY -= (amount > 0 ? amount : 1);
      }
    }
    Y = (num << 1) - offsY;
    if ((Y < ((settings.displayedItems + 1) * (fontHeight / 2))) && (Y > -((settings.displayedItems + 1) * (fontHeight / 2)))) {
      if (Y < 0)
        alpha = 128 + (Y * (128 / ((settings.displayedItems + 1) * (fontHeight / 2))));
      else
        alpha = 128 - (Y * (128 / ((settings.displayedItems + 1) * (fontHeight / 2))));
      if (alpha < 0)
        alpha = 0;

      DrawMenuItem(settings.menuX, settings.menuY + Y, colorUnselected, alpha, string);
    }
  }
}

#ifndef HOSD
static void patchStockOrbSize(uint8_t *osd) {
  uint8_t *draw = findPatternWithMask(osd, 0x100000, (uint8_t *)patternStockOrbDraw,
                                     (uint8_t *)patternStockOrbDraw_mask, sizeof(patternStockOrbDraw));
  if (!draw || ((uintptr_t)draw & 3))
    return;

  // The halo and core use the same radii in the screen and effects passes.
  static const uint16_t stockRadius[] = {0x41f0, 0x4090, 0x41f0, 0x4090}; // 30, 4.5
  static const uint16_t largerRadius[] = {0x4216, 0x40b4, 0x4216, 0x40b4}; // 37.5, 5.625
  uint32_t sites[4];
  uint8_t *end = osd + 0x100000;
  if (end - draw > 0xf00)
    end = draw + 0xf00;

  for (int i = 0; i < 4; i++) {
    if ((size_t)(end - draw) <= sizeof(patternStockOrbRadius))
      return;
    draw = findPatternWithMask(draw, end - draw, (uint8_t *)patternStockOrbRadius,
                               (uint8_t *)patternStockOrbRadius_mask, sizeof(patternStockOrbRadius));
    if (!draw || ((uintptr_t)draw & 3) || (uint16_t)_lw((uint32_t)draw) != stockRadius[i])
      return;
    sites[i] = (uint32_t)draw;
    draw += sizeof(patternStockOrbRadius);
  }
  for (int i = 0; i < 4; i++)
    _sw(0x3c010000 | largerRadius[i], sites[i]);
}
#endif

// Patches menu drawing functions
// You can change menu items' color and position for selected and unselected
// items separately in
// drawMenuItemSelected()
// drawMenuItemUnselected()
//
// Be careful what you write in these functions as they get called every
// frame for every menu item!  For positioning the menu, update both
// functions with the same calculations, using the X/Y variables.
//
// Default values of the variables in V12 OSDSYS:
// X = 430 (this is the center of the menu)
// Y = 110 (this is the Y of the first item)
// alpha = 128 (smaller value is more transparency)
void patchMenuDraw(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, pSelItem, pUnselItem;

  resetNativeStockLayout();
  vel = settings.cursorMaxVelocity;
  acc = settings.cursorAcceleration;

  settings.displayedItems |= 1; // must be odd value
  if (settings.displayedItems < 1)
    settings.displayedItems = 1;
  if (settings.displayedItems > 15)
    settings.displayedItems = 15;

  if (!menuInfo)
    return;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternDrawMenuItem, (uint8_t *)patternDrawMenuItem_mask, sizeof(patternDrawMenuItem));
  if (!ptr)
    return;
  pSelItem = (uint32_t)ptr; // code for selected menu item

  ptr = findPatternWithMask(ptr + 4, 256, (uint8_t *)patternDrawMenuItem, (uint8_t *)patternDrawMenuItem_mask, sizeof(patternDrawMenuItem));
#ifndef HOSD
  if (ptr != (uint8_t *)(pSelItem + 48))
#else
  if (ptr != (uint8_t *)(pSelItem + 44))
#endif
    return;
  pUnselItem = (uint32_t)ptr; // code for unselected menu item

  tmp = _lw(pSelItem + 32); // get the OSD's DrawMenuItem function pointer
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawMenuItem = (void *)tmp;
  DrawMenuItemStringPtr = DrawMenuItem;

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawMenuItemSelected >> 2);
  _sw(tmp, pSelItem + 32); // overwrite the function call for selected item

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawMenuItemUnselected >> 2);
  _sw(tmp, pUnselItem + 32); // overwrite the function call for unselected item

#ifndef HOSD
  _sw(0x001048c0, pSelItem);       // make menu item's number the sixth param
  _sw(0x01231021, pSelItem + 4);   // by loading it into t1 (multiplied by 8):
  _sw(0x001048c0, pUnselItem);     // sll   t1, s0, 3
  _sw(0x01231021, pUnselItem + 4); // addu  v0, t1, v1
  if (settings.patcherFlags & FLAG_CUBE_MENU)
    patchStockOrbSize(osd);
#else
  // HDD-OSD uses four values per menu entry
  // Adjust this behavior to match OSDSYS (two values per entry)
  // by changing the instruction that increments the string index.
  tmp = _lw(pUnselItem + 48); // Must be addiu ??,??,0x10
  if ((tmp & 0xff0000ff) == 0x26000010)
    _sw((tmp & 0xffffff00) | 0x08, pUnselItem + 48); // Modify to addiu ??,??,0x08
#endif
}

static void (*DrawNonSelectableItem)(int X, int Y, uint32_t *color, int alpha, const char *string);
static void (*DrawButtonPanelGetOSDLang)(void);

int ButtonsPanel_Type = 0;

#define MAINMENU_PANEL 1
#define SYSCONF_PANEL 8

static int useNativePromptCoordinate(LayoutOverrideFlags overrideFlag) {
  return adaptiveStockLayoutEnabled() && !(settings.layoutOverrideFlags & overrideFlag);
}

#ifndef HOSD
static void drawFooterPrompt(int x, int y, int icon, const char *label, uint32_t *color, int alpha) {
  DrawIcon(icon, x, y, alpha);
  DrawNonSelectableItem(x + OSDSYS_FACE_ICON_TEXT_OFFSET, y, color, alpha, label);
}

static void drawMainMenuFavoritesPrompt(int enterX, int y, uint32_t *color, int alpha) {
  int enterRight = enterX + OSDSYS_FACE_ICON_TEXT_OFFSET + mainMenuEnterTextWidth;
  int menuWidth = (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS) ? mainMenuActionWidth() : 0;
  int gap = mainMenuPromptGap(enterRight, menuWidth);
  int width = mainMenuFavoritesPromptWidth();
  int x;
  if (gap >= 0) {
    x = enterRight + gap + (menuWidth ? menuWidth + gap : 0);
  } else if (enterX - width - 18 >= 32) {
    x = enterX - width - 18;
  } else {
    // A custom footer layout may leave too little room on this line.
    int spacing = resolvedMenuSpacing();
    x = 608 - width;
    y = y >= spacing ? y - spacing : y + spacing;
  }
  drawFooterPrompt(x, y, OSDSYS_ICON_SQUARE, "Favorites", color, alpha);
}

static void drawFavoritesButtonPanel(int y, uint32_t *color, int alpha) {
#ifdef ROCKET_NEXUS_HDD
  drawFooterPrompt(270, y, OSDSYS_ICON_TRIANGLE, "Open Nexus", color, alpha);
#else
  if (rocketGamesLunaPath()) {
    if (rocketCubeMenuFavoriteCanPlay())
      drawFooterPrompt(92, y, cubeConfirmIcon, "Play", color, alpha);
    drawFooterPrompt(270, y, OSDSYS_ICON_TRIANGLE, "Open LUNA", color, alpha);
  } else {
    const char *label = "LUNA unavailable";
    DrawNonSelectableItem(320 - MeasureMenuItemString(label) / 2, y, color, alpha, label);
  }
#endif
  drawFooterPrompt(480, y, OSDSYS_ICON_SQUARE, "Back", color, alpha);
}
#endif

// getButtonsPanelType() is called prior to functions above and determine panel type :
// 	- Main menu type : 1
// 	- Sys conf screen type : 8
void getButtonsPanelType(int type) {
  // Get Buttons Panel type (catch it in a0)
  ButtonsPanel_Type = type;

  // Call original function that was overridden
  DrawButtonPanelGetOSDLang();
}

// drawNonselectableEntryLeft() is called for all items less the last
void drawNonselectableEntryLeft(int X, int Y, uint32_t *color, int alpha, const char *string) {
  if (ButtonsPanel_Type == MAINMENU_PANEL) {
#ifndef HOSD
    if (hidePopupOpen)
      return;
#endif

    int enterX = settings.enterX;
    int enterY = settings.enterY;
    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_ENTER_X))
      enterX = X - 28;
    else if (enterX == -1)
      enterX = settings.enterX = X - 28;

    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_ENTER_Y))
      enterY = Y;
    else if (enterY == -1)
      enterY = settings.enterY = Y;

#ifndef HOSD
    if (gamesPage != GAMES_PAGE_CLOSED) {
      drawFavoritesButtonPanel(enterY, color, alpha);
      return;
    }
    const int gamesAvailable = canOpenGamesPage();
    if (menuInfo && quickStartEntryIsSelected(menuInfo->currentEntry * 8) && cubeMenuActive())
      string = rocketQuickPlayCanLaunch() ? "Play" : "Open LUNA";
    DrawNonSelectableItem(enterX + 28, enterY, color, alpha, string);
    if (MeasureMenuItemString)
      mainMenuEnterTextWidth = MeasureMenuItemString(string);
    if (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS) {
      const int menuIconX = resolvedMainMenuActionIconX(enterX);
      DrawNonSelectableItem(menuIconX + OSDSYS_FACE_ICON_TEXT_OFFSET, enterY, color, alpha, "Menu");
    }
    if (gamesAvailable)
      drawMainMenuFavoritesPrompt(enterX, enterY, color, alpha);
#else
    // Adding 1 to Y offset to align text with the icon
    DrawNonSelectableItem(enterX + 28, enterY + 1, color, alpha, string);
#endif
  } else
    DrawNonSelectableItem(X, Y, color, alpha, string);
}

// drawNonselectableEntryRight() is called only for last item (Options or Version)
void drawNonselectableEntryRight(int X, int Y, uint32_t *color, int alpha, const char *string) {
  if (ButtonsPanel_Type == MAINMENU_PANEL) {
#ifndef HOSD
    if (gamesPage != GAMES_PAGE_CLOSED || hidePopupOpen)
      return;
#endif

    int versionX = settings.versionX;
    int versionY = settings.versionY;
    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_VERSION_X))
      versionX = X - 28;
    else if (versionX == -1)
      versionX = settings.versionX = X - 28;

    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_VERSION_Y))
      versionY = Y;
    else if (versionY == -1)
      versionY = settings.versionY = Y;

#ifndef HOSD
    mainMenuVersionIconX = versionX;
    DrawNonSelectableItem(versionX + 28, versionY, color, alpha, string);
#else
    // Adding 1 to Y offset to align text with the icon
    DrawNonSelectableItem(versionX + 28, versionY + 1, color, alpha, string);
#endif
  } else
    DrawNonSelectableItem(X, Y, color, alpha, string);
}

// drawIconLeft() is called for all button icons less the last
void drawIconLeft(int type, int X, int Y, int alpha) {
  if (ButtonsPanel_Type == MAINMENU_PANEL) {
#ifndef HOSD
    cubeConfirmIcon = type;
    if (gamesPage != GAMES_PAGE_CLOSED || hidePopupOpen)
      return;
#endif

    int enterX = settings.enterX;
    int enterY = settings.enterY;
    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_ENTER_X))
      enterX = X;
    else if (enterX == -1)
      enterX = settings.enterX = X;

    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_ENTER_Y))
      enterY = Y;
    else if (enterY == -1)
      enterY = settings.enterY = Y;

    DrawIcon(type, enterX, enterY, alpha);
#ifndef HOSD
    if (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS)
      DrawIcon(OSDSYS_ICON_START, resolvedMainMenuActionIconX(enterX), enterY, alpha);
#endif
  } else
    DrawIcon(type, X, Y, alpha);
}

// drawIconRight() is called for only for last button icon (Options or Version)
void drawIconRight(int type, int X, int Y, int alpha) {
  if (ButtonsPanel_Type == MAINMENU_PANEL) {
#ifndef HOSD
    if (gamesPage != GAMES_PAGE_CLOSED || hidePopupOpen)
      return;
#endif

    int versionX = settings.versionX;
    int versionY = settings.versionY;
    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_VERSION_X))
      versionX = X;
    else if (versionX == -1)
      versionX = settings.versionX = X;

    if (useNativePromptCoordinate(LAYOUT_OVERRIDE_VERSION_Y))
      versionY = Y;
    else if (versionY == -1)
      versionY = settings.versionY = Y;

#ifndef HOSD
    mainMenuVersionIconX = versionX;
#endif
    DrawIcon(type, versionX, versionY, alpha);
  } else
    DrawIcon(type, X, Y, alpha);
}

// Patches OSDSYS button prompts
//
// OSDSYS defaults are
// 	- Enter icon X : 188
// 	- Enter icon Y : 230 on PAL
// 	- Enter text X : 216
// 	- Enter text Y : 230 on PAL
// 	- Version icon X : 501
// 	- Version icon Y : 230 on PAL
// 	- Version text X : 529
// 	- Version text Y : 230 on PAL
void patchMenuButtonPanel(uint8_t *osd) {
  uint8_t *ptr;
  uint8_t *firstPtr;
  uint32_t tmp;
  uint32_t addr, pButtonsPanelType, pBottomRightIcon, pBottomLeftIcon, pBottomRightItem, pBottomLeftItem;
  uint32_t pattern[1];
  uint32_t mask[1];

  // Search and overwrite 1st function call in DrawButtonPanel function
  firstPtr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternDrawButtonPanel_1, (uint8_t *)patternDrawButtonPanel_1_mask,
                                 sizeof(patternDrawButtonPanel_1));
  if (!firstPtr)
    return;
  pButtonsPanelType = (uint32_t)firstPtr;

  tmp = _lw(pButtonsPanelType + 32);
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawButtonPanelGetOSDLang = (void *)tmp; // get original function call

  tmp = 0x0c000000;
  tmp |= ((uint32_t)getButtonsPanelType >> 2);
  _sw(tmp, pButtonsPanelType + 32); // overwrite the function call

  // Search and overwrite 1st DrawIcon function call in DrawButtonPanel function
  ptr = findPatternWithMask(firstPtr, 0x1000, (uint8_t *)patternDrawButtonPanel_2, (uint8_t *)patternDrawButtonPanel_2_mask,
                            sizeof(patternDrawButtonPanel_2));
  if (!ptr)
    return;
  pBottomRightIcon = (uint32_t)ptr; // code for bottom right icon

  tmp = _lw(pBottomRightIcon + 24);
  addr = tmp; // save function call code
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawIcon = (void *)tmp;

#ifndef HOSD
  // The native panel measures the right-hand label immediately before the
  // DrawIcon sequence. Reuse that routine so icon/label groups stay centered
  // with the active ROM's font metrics.
  tmp = _lw(pBottomRightIcon - 20);
  if ((tmp & 0xfc000000) == 0x0c000000) {
    tmp &= 0x03ffffff;
    tmp <<= 2;
    MeasureMenuItemString = (void *)tmp;
  }

  uint8_t *scale = findPatternWithMask(osd, 0x100000, (uint8_t *)patternNativeFontScale,
                                      (uint8_t *)patternNativeFontScale_mask, sizeof(patternNativeFontScale));
  if (scale) {
    // The first swc1 saves the requested scale; the second is adjusted for
    // glyph spacing. Reading the latter would compound that adjustment.
    uintptr_t address = (_lw((uint32_t)scale + 4) & 0xffff) << 16;
    address += (int16_t)(_lw((uint32_t)scale + 28) & 0xffff);
    if (!(address & 3) && address >= (uintptr_t)osd && address < USER_MEM_END_ADDR - sizeof(float)) {
      SetNativeFontScale = (void *)scale;
      nativeFontScale = (volatile float *)address;
    }
  }
#endif

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawIconRight >> 2);
  _sw(tmp, pBottomRightIcon + 24); // overwrite the function call for bottom right icon

  // Make pattern with function call code saved above
  pattern[0] = addr;
  mask[0] = 0xffffffff;

  // Search and overwrite 2nd DrawIcon function call in DrawButtonPanel function
  ptr = findPatternWithMask(ptr + 28, 0x1000, (uint8_t *)pattern, (uint8_t *)mask, sizeof(pattern));
  if (!ptr)
    return;
  pBottomLeftIcon = (uint32_t)ptr; // code for bottom left icons

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawIconLeft >> 2);
  _sw(tmp, pBottomLeftIcon); // overwrite the function call for bottom left icons

  // Search and overwrite 1st DrawNonSelectableItem function call in DrawButtonPanel function
  ptr = findPatternWithMask(firstPtr, 0x1000, (uint8_t *)patternDrawButtonPanel_3, (uint8_t *)patternDrawButtonPanel_3_mask,
                            sizeof(patternDrawButtonPanel_3));
  if (!ptr)
    return;
  pBottomRightItem = (uint32_t)ptr; // code for bottom right item

  tmp = _lw(pBottomRightItem + 20); // get the OSD's DrawNonSelectableItem function pointer
  addr = tmp;                       // save function call code
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawNonSelectableItem = (void *)tmp;

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawNonselectableEntryRight >> 2);
  _sw(tmp, pBottomRightItem + 20); // overwrite the function call for bottom right item

  // Make pattern with function call code saved above
  pattern[0] = addr;
  mask[0] = 0xffffffff;

  // Search and overwrite 2nd DrawNonSelectableItem function call in DrawButtonPanel function
  ptr = findPatternWithMask(ptr + 24, 0x1000, (uint8_t *)pattern, (uint8_t *)mask, sizeof(pattern));
  if (!ptr)
    return;
  pBottomLeftItem = (uint32_t)ptr; // code for bottom left item

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawNonselectableEntryLeft >> 2);
  _sw(tmp, pBottomLeftItem); // overwrite the function call for bottom left item
}

// An array that stores what function to call for each disc type.
// Later PS2 ROMs:
// uint32_t *discLaunchHandlers[7] = {
//    exec_ps2_game_disc,		// PS2 game DVD
//    exec_ps2_game_disc,		// PS2 game CD
//    exec_ps1_game_disc,		// PS1 game CD
//    exec_dvdv_disc,			  // DVD Video
//    do_nothing,				    // none (return 1)
//    do_nothing,				    // none (return 1)
//    exec_hdd_stuff			  // HDDLOAD
//}
// HDD-OSD:
// uint32_t *discLaunchHandlers[8] = {
//    exec_ps2_game_disc,		// PS2 game DVD
//    exec_ps2_game_disc,		// PS2 game CD
//    exec_ps1_game_disc,		// PS1 game CD
//    exec_dvdv_disc,			  // DVD Video
//    do_nothing,				    // none (return 1)
//    do_nothing,				    // none (return 1)
//    exec_hdd_stuff			  // HDDLOAD
//    exec_hdd_app          // Execute HDD application
//}
// Patches the disc launch handlers to load discs with the launcher
void patchDiscLaunch(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, pFn;
  static uint32_t *discLaunchHandlers = NULL;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternExecuteDisc, (uint8_t *)patternExecuteDisc_mask, sizeof(patternExecuteDisc));
  if (!ptr)
    return;

  pFn = (uint32_t)ptr; // address of the ExecuteDisc function

  tmp = _lw(pFn + 40) << 16;
  tmp += (int16_t)(_lw(pFn + 44) & 0xffff);
  discLaunchHandlers = (uint32_t *)tmp;

  discLaunchHandlers[0] = (uint32_t)launchDisc; // Overwrite PS2 DVD function pointer
  discLaunchHandlers[1] = (uint32_t)launchDisc; // Overwrite PS2 CD function pointer
  discLaunchHandlers[2] = (uint32_t)launchDisc; // Overwrite PS1 function pointer
#ifdef HOSD
  discLaunchHandlers[7] = (uint32_t)launchHDDApplication; // Overwrite HDD application function pointer
#endif

  // Patch DVD key check on ROM 1.60+
  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternCheckDVDKey, (uint8_t *)patternCheckDVDKey_mask, sizeof(patternCheckDVDKey));
  if (!ptr)
    return;
  _sw(0x24020000, (uint32_t)ptr + 4); // patch the function call to return 0 instead
}

static uint32_t menuLoopPatch_1[7] = {0x8e04fff8, 0x8e05fff0, 0x0004102a, 0x0082280b, 0x20a3ffff, 0x1000000c, 0xae03fff8};
static uint32_t menuLoopPatch_2[9] = {
    0x1040000e, 0x30620020, 0x8e05fff8, 0x8e02fff0, 0x24a30001, 0x0062102a, 0x0002180a, 0x00000000, 0xae03fff8,
};

#ifndef HOSD
static void installRocketMenuInputHook(uint32_t *menuLoop) {
  uint32_t *inputStart = NULL;

  // The menu-loop pattern is inside the input function. Locate the nearest
  // conventional stack-frame prologue and require a saved return address so a
  // pattern mismatch fails closed instead of patching an arbitrary function.
  for (int back = 1; back <= 32; back++) {
    uint32_t *candidate = menuLoop - back;
    if ((candidate[0] & 0xffff0000) != 0x27bd0000 || (int16_t)(candidate[0] & 0xffff) >= 0)
      continue;

    for (int ahead = 1; ahead < 8; ahead++) {
      if ((candidate[ahead] & 0xffff0000) == 0xffbf0000) {
        inputStart = candidate;
        break;
      }
    }
    if (inputStart)
      break;
  }

  if (!inputStart)
    return;

  // Preserve four branch-free prologue instructions, then jump back into the
  // original input function. The wrapper consumes input for ROCKET overlays.
  for (int i = 0; i < 4; i++) {
    uint32_t opcode = inputStart[i] >> 26;
    if (opcode == 1 || (opcode >= 2 && opcode <= 7))
      return;
    menuInputTrampoline[i] = inputStart[i];
  }
  menuInputTrampoline[4] = 0x08000000 | (((uint32_t)(inputStart + 4) >> 2) & 0x03ffffff);
  menuInputTrampoline[5] = 0x00000000;
  runOriginalMenuInput = (void (*)(void))menuInputTrampoline;

  inputStart[0] = 0x08000000 | (((uint32_t)handleRocketMenuInput >> 2) & 0x03ffffff);
  inputStart[1] = 0x00000000;
}
#endif

// Patches menu scrolling
void patchMenuInfiniteScrolling(uint8_t *osd, int isProtokernel) {
  int i;
  uint8_t *ptr;
  uint32_t *addr, *src, *dst;

#ifndef HOSD
  gamesPage = GAMES_PAGE_CLOSED;
  menuPadAvailable = 0;
  runOriginalMenuInput = NULL;
  if (isProtokernel)
    ptr = findPatternWithMask(osd + PROTOKERNEL_MENU_OFFSET, 0x100000, (uint8_t *)patternMenuLoop_Proto, (uint8_t *)patternMenuLoop_mask,
                              sizeof(patternMenuLoop_Proto));
  else
#endif
    ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternMenuLoop, (uint8_t *)patternMenuLoop_mask, sizeof(patternMenuLoop));

  if (!ptr)
    return;

  addr = (uint32_t *)ptr;

#ifndef HOSD
  // The instruction before the loop loads OSDSYS's pad state from a gp-relative
  // address. Use it for the management popup and Games page.
  uint32_t padLoad = addr[-1];
  int wantsMenuInput = (settings.patcherFlags & FLAG_HIDE_MENU_ITEMS) ||
                       (!isProtokernel && (settings.patcherFlags & FLAG_CUBE_MENU));
  if (wantsMenuInput && (padLoad & 0xffff0000) == 0x8f830000) { // lw v1, offset(gp)
    menuPadOffset = (int16_t)(padLoad & 0xffff);
    menuPadAvailable = 1;
    lastMenuButtons = 0;
    installRocketMenuInputHook(addr);
  }
#endif

#ifndef HOSD
  if (addr[9] == 0x30624000 && addr[20] == 0x24045200)
#else
  if (addr[9] == 0x30624000 && addr[20] == 0x24046300)
#endif
  {
    src = menuLoopPatch_1;
    dst = addr + 2;
    for (i = 0; i < 7; i++)
      *(dst++) = *(src++);

    src = menuLoopPatch_2;
    dst = addr + 11;
    for (i = 0; i < 9; i++)
      *(dst++) = *(src++);

    addr[10] = addr[-1]; // reload normal pad variable
    addr[-1] += 8;       // get key repeat variable
  }
}

// Forces the video mode
void patchVideoMode(uint8_t *osd, GSVideoMode mode) {
  uint8_t *ptr;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternVideoMode, (uint8_t *)patternVideoMode_mask, sizeof(patternVideoMode));
  if (!ptr)
    return;

  if (mode == GS_MODE_PAL)
    _sw(0x24020001, (uint32_t)ptr + 20); // set return value to 1
  else
    _sw(0x0000102d, (uint32_t)ptr + 20); // set return value to 0 to force NTSC
}

#ifndef HOSD
// Patches HDD update code for ROMs not supporting "SkipHdd" arg
void patchSkipHDD(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t addr;

  // Search code near MC Update & HDD load
  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternHDDLoad, (uint8_t *)patternHDDLoad_mask, sizeof(patternHDDLoad));
  if (!ptr)
    return;
  addr = (uint32_t)ptr;

  // Place "beq zero, zero, Exit_HddLoad" just after CheckMcUpdate() call
  _sw(0x10000000 + ((signed short)(_lw(addr + 28) & 0xffff) + 5), addr + 8);
}

//
// Protokernel patches reverse engineered from FMCB1.9
// All menu code seems to be located starting from 0x600000
//

// Patches OSD menu to include custom menu entries
void patchMenuProtokernel(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, menuAddr, entryAddr;

  // Try to find the menu info struct
  for (tmp = 0; tmp < 0x100000; tmp = (uint32_t)(ptr - osd + 4)) {
    ptr = findPatternWithMask(osd + PROTOKERNEL_MENU_OFFSET + tmp, 0x100000 - tmp, (uint8_t *)patternMenuInfo_Proto,
                              (uint8_t *)patternMenuInfo_Proto_mask, sizeof(patternMenuInfo_Proto));
    if (!ptr)
      return;

    // Found if the current address points to the pointer to "Browser" string
    if (_lw((uint32_t)ptr) == (uint32_t)ptr - 4 * 8)
      break;
  }
  menuAddr = (uint32_t)ptr - 4;
  menuInfo = (struct OSDMenuInfo *)menuAddr;

  ptr = findPatternWithMask(osd + PROTOKERNEL_MENU_OFFSET, 0x100000, (uint8_t *)patternUserInputHandler, (uint8_t *)patternUserInputHandler_mask,
                            sizeof(patternUserInputHandler));
  if (!ptr)
    return;
  entryAddr = (uint32_t)ptr;

  // Patch the user input handling function
  tmp = 0x0c000000;
  tmp |= ((uint32_t)handleMenuEntry >> 2);
  _sw(tmp, entryAddr + 2 * 4);           // jal    handleMenuEntry
  tmp = _lw(entryAddr + 3 * 4) & 0xffff; //
  tmp |= 0x8c440000;                     //
  _sw(tmp, entryAddr + 3 * 4);           // lw     a0, $xxxx(v0)
  _sw(0x1040000a, entryAddr + 4 * 4);    // beq    v0, zero, exit

  // Build the OSD menu
  osdMenu[0] = _lw(menuAddr - 4 * 7); // "Browser"
  osdMenu[1] = _lw(menuAddr - 4 * 6);
  osdMenu[2] = _lw(menuAddr - 4 * 4); // "System Configuration"
  osdMenu[3] = _lw(menuAddr - 4 * 3);

  menuUsesStringIndices = 0;
  rebuildOSDMenu();
}

// Protokernel drawing functions don't pass anything indicating the entry index.
// However, s0 register contains menu index
void drawMenuItemSelectedProtokernel(int X, int Y, uint32_t *color, int alpha, const char *string) {
  int num = 0;
  asm volatile("move %0, $s0" : "=r"(num)::); // Get menu index from s0 register
  num *= 8;                                   // Multiply by 8 to align with later OSDSYS behavior
  drawMenuItemSelected(X, Y, color, alpha, string, num);
}
void drawMenuItemUnselectedProtokernel(int X, int Y, uint32_t *color, int alpha, const char *string) {
  int num = 0;
  asm volatile("move %0, $s0" : "=r"(num)::); // Get menu index from s0 register
  num *= 8;                                   // Multiply by 8 to align with later OSDSYS behavior
  drawMenuItemUnselected(X, Y, color, alpha, string, num);
}

// Protokernel DrawMenuItem expects a pointer to string address, not the string address
// ROMs 1.00 and 1.01 differ in how they handle menu item strings.
// ROM 1.00 seems to use whatever's at the next address for our custom header and footer
// ROM 1.01 uses the passed address.
// Support both by passing array address that has both entries pointing to the same string.
const char *drawMenuItemLanding[2] = {};
void drawMenuItemProtokernel(int X, int Y, uint32_t *color, int alpha, const char *string) {
  drawMenuItemLanding[0] = string;
  drawMenuItemLanding[1] = string;
  DrawMenuItem(X, Y, color, alpha, (char *)&drawMenuItemLanding);
}

// Patches menu drawing functions
void patchMenuDrawProtokernel(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, pSelItem, pUnselItem;

  resetNativeStockLayout();
  vel = settings.cursorMaxVelocity;
  acc = settings.cursorAcceleration;

  settings.displayedItems |= 1; // must be odd value
  if (settings.displayedItems < 1)
    settings.displayedItems = 1;
  if (settings.displayedItems > 15)
    settings.displayedItems = 15;

  if (!menuInfo)
    return;

  ptr = findPatternWithMask(osd + PROTOKERNEL_MENU_OFFSET, 0x100000, (uint8_t *)patternDrawMenuItem_Proto, (uint8_t *)patternDrawMenuItem_Proto_mask,
                            sizeof(patternDrawMenuItem_Proto));
  if (!ptr)
    return;
  pSelItem = (uint32_t)ptr;

  ptr = findPatternWithMask(ptr + 0x18, 0x100, (uint8_t *)patternDrawMenuItem_Proto, (uint8_t *)patternDrawMenuItem_Proto_mask,
                            sizeof(patternDrawMenuItem_Proto));
  if (!ptr)
    return;
  pUnselItem = (uint32_t)ptr;

  tmp = _lw(pSelItem + 0x10); // get the OSD's DrawMenuItem function pointer
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawMenuItem = (void *)tmp;
  DrawMenuItemStringPtr = &drawMenuItemProtokernel;

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawMenuItemSelectedProtokernel >> 2);
  _sw(tmp, pSelItem + 0x10); // overwrite the function call for selected item

  tmp = 0x0c000000;
  tmp |= ((uint32_t)drawMenuItemUnselectedProtokernel >> 2);
  _sw(tmp, pUnselItem + 0x10); // overwrite the function call for unselected item

  // Protokernels use three values per menu entry
  // Adjust this behavior to match later OSDSYS (two values per entry)
  // by changing the instruction that increments the string index.
  tmp = _lw(pUnselItem + 32); // Must be addiu ??,??,0xc
  if ((tmp & 0xff0000ff) == 0x2600000c)
    _sw((tmp & 0xffffff00) | 0x08, pUnselItem + 32); // Modify to addiu ??,??,0x08
}

// An array that stores what function to call for each disc type.
// Protokernels:
// uint32_t *discLaunchHandlers[6] = {
//    reboot,					      // perform LoadExecPS2(NULL, 0, NULL)
//    do_nothing,				    // none (return 1)
//    exec_ps2_game_disc,		// PS2 game DVD
//    exec_ps2_game_disc,		// PS2 game CD
//    exec_ps1_game_disc,		// PS1 game CD
//    exec_dvdv_disc			  // DVD Video
//}
// Patches the disc launch handlers to load discs with the launcher
void patchDiscLaunchProtokernel(uint8_t *osd) {
  uint8_t *ptr;
  uint32_t tmp, pFn;
  static uint32_t *discLaunchHandlers = NULL;

  ptr = findPatternWithMask(osd, 0x100000, (uint8_t *)patternExecuteDiscProto, (uint8_t *)patternExecuteDiscProto_mask,
                            sizeof(patternExecuteDiscProto));
  if (!ptr)
    return;

  pFn = (uint32_t)ptr;

  tmp = _lw(pFn + 28) << 16;
  tmp += (signed short)(_lw(pFn + 36) & 0xffff);
  discLaunchHandlers = (uint32_t *)tmp;

  discLaunchHandlers[2] = (uint32_t)launchDisc; // Overwrite protokernel PS2 DVD function pointer
  discLaunchHandlers[3] = (uint32_t)launchDisc; // Overwrite protokernel PS2 CD function pointer
  discLaunchHandlers[4] = (uint32_t)launchDisc; // Overwrite protokernel PS1 function pointer
}

// Finds some drawing functions. Unused.
void patchMenuButtonPanelProtokernel(uint8_t *osd) {
  uint8_t *ptr = findPatternWithMask(osd + PROTOKERNEL_MENU_OFFSET, 0x100000, (uint8_t *)patternDrawButtonPanel_2_Proto,
                                     (uint8_t *)patternDrawButtonPanel_2_Proto_mask, sizeof(patternDrawButtonPanel_2_Proto));
  if (!ptr)
    return;

  uint8_t *ptr2 = findPatternWithMask(ptr, 0x100, (uint8_t *)patternDrawButtonPanel_3_Proto, (uint8_t *)patternDrawButtonPanel_3_Proto_mask,
                                      sizeof(patternDrawButtonPanel_3_Proto));
  if (!ptr2)
    return;

  uint32_t tmp = _lw((uint32_t)ptr + 0x30);
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawIcon = (void *)tmp;

  tmp = _lw((uint32_t)ptr2 + 0x50);
  tmp &= 0x03ffffff;
  tmp <<= 2;
  DrawNonSelectableItem = (void *)tmp;
}
#endif
