#include "settings.h"
#include "defaults.h"
#include "gs.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NEWLIB_PORT_AWARE
#include <fileio.h>

PatcherSettings settings;

#ifndef HOSD
#define HIDDEN_STATE_HEADER "ROCKET-HIDDEN-1\n"
#define HIDDEN_STATE_BUFFER_SIZE 4096

static int hiddenMenuItems[CUSTOM_ITEMS];
static int hiddenMenuItemCount = 0;
static char hiddenStateDir[] = "mc0:/SYS-CONF";
static char hiddenStatePath[] = "mc0:/SYS-CONF/ROCKET.HID";

static void updateHiddenStatePath(void) {
  hiddenStateDir[2] = settings.mcSlot == 1 ? '1' : '0';
  hiddenStatePath[2] = settings.mcSlot == 1 ? '1' : '0';
}

int isMenuItemHidden(int itemIdx) {
  if (itemIdx < 1)
    return 0;

  for (int i = 0; i < hiddenMenuItemCount; i++) {
    if (hiddenMenuItems[i] == itemIdx)
      return 1;
  }
  return 0;
}

int setMenuItemHidden(int itemIdx, int hidden) {
  if (itemIdx < 1)
    return -1;

  for (int i = 0; i < hiddenMenuItemCount; i++) {
    if (hiddenMenuItems[i] != itemIdx)
      continue;

    if (!hidden) {
      for (int j = i; j + 1 < hiddenMenuItemCount; j++)
        hiddenMenuItems[j] = hiddenMenuItems[j + 1];
      hiddenMenuItemCount--;
    }
    return 0;
  }

  if (hidden) {
    if (hiddenMenuItemCount >= CUSTOM_ITEMS)
      return -1;
    hiddenMenuItems[hiddenMenuItemCount++] = itemIdx;
  }
  return 0;
}

void clearHiddenMenuItems(void) {
  memset(hiddenMenuItems, 0, sizeof(hiddenMenuItems));
  hiddenMenuItemCount = 0;
}

int loadHiddenMenuState(void) {
  clearHiddenMenuItems();
  if (!(settings.patcherFlags & FLAG_HIDE_MENU_ITEMS))
    return 0;

  updateHiddenStatePath();
  int fd = fioOpen(hiddenStatePath, FIO_O_RDONLY);
  if (fd < 0)
    return 0;

  char buffer[HIDDEN_STATE_BUFFER_SIZE];
  int stateSize = fioLseek(fd, 0, FIO_SEEK_END);
  fioLseek(fd, 0, FIO_SEEK_SET);
  if (stateSize <= 0 || stateSize >= (int)sizeof(buffer)) {
    fioClose(fd);
    return -1;
  }

  int bytesRead = fioRead(fd, buffer, stateSize);
  fioClose(fd);
  if (bytesRead != stateSize)
    return -1;

  buffer[stateSize] = '\0';
  if (strncmp(buffer, HIDDEN_STATE_HEADER, strlen(HIDDEN_STATE_HEADER)))
    return -1;

  char *line = buffer + strlen(HIDDEN_STATE_HEADER);
  while (*line) {
    char *end;
    long itemIdx = strtol(line, &end, 10);
    if (end == line)
      break;
    if (itemIdx >= 1 && itemIdx <= INT_MAX)
      setMenuItemHidden((int)itemIdx, 1);

    line = end;
    while (*line == '\r' || *line == '\n' || *line == ' ' || *line == '\t')
      line++;
  }

  return 0;
}

int saveHiddenMenuState(void) {
  updateHiddenStatePath();

  char buffer[HIDDEN_STATE_BUFFER_SIZE];
  int stateSize = snprintf(buffer, sizeof(buffer), HIDDEN_STATE_HEADER);
  for (int i = 0; i < hiddenMenuItemCount; i++) {
    int written = snprintf(buffer + stateSize, sizeof(buffer) - stateSize, "%d\n", hiddenMenuItems[i]);
    if (written < 0 || written >= (int)sizeof(buffer) - stateSize)
      return -1;
    stateSize += written;
  }

  // Embedded configurations can boot without an existing SYS-CONF folder.
  // Creating it is harmless when it already exists and makes first-run saves
  // work on a newly formatted memory card.
  fioMkdir(hiddenStateDir);
  int fd = fioOpen(hiddenStatePath, FIO_O_WRONLY | FIO_O_CREAT | FIO_O_TRUNC);
  if (fd < 0)
    return -1;

  int bytesWritten = fioWrite(fd, buffer, stateSize);
  fioClose(fd);
  return bytesWritten == stateSize ? 0 : -1;
}
#endif

// Defined in common/defaults.h
char xfromConfigPath[] = "xfrom:" HOSD_CONF_PATH;
#ifndef HOSD
char cnfPath[] = CONF_PATH;
#else
char cnfPath[] = "pfs0:" HOSD_CONF_PATH;
#endif

#ifdef EMBED_CNF
uint8_t *embedded_cnf_addr = embedded_cnf;
#endif

// getCNFString is the main CNF parser called for each CNF variable in a CNF file.
// Input and output data is handled via its pointer parameters.
// The return value flags 'false' when no variable is found. (normal at EOF)
int getCNFString(char **cnfPos, char **name, char **value) {
  char *pName, *pValue, *pToken = *cnfPos;

nextLine:
  while ((*pToken <= ' ') && (*pToken > '\0'))
    pToken += 1; // Skip leading whitespace, if any
  if (*pToken == '\0')
    return 0; // Exit at EOF

  pName = pToken;      // Current pos is potential name
  if (*pToken < 'A') { // If line is a comment line
    while ((*pToken != '\r') && (*pToken != '\n') && (*pToken > '\0'))
      pToken += 1; // Seek line end
    goto nextLine; // Go back to try next line
  }

  while ((*pToken >= 'A') || ((*pToken >= '0') && (*pToken <= '9')))
    pToken += 1; // Seek name end
  if (*pToken == '\0')
    return 0; // Exit at EOF

  while ((*pToken <= ' ') && (*pToken > '\0'))
    *pToken++ = '\0'; // Zero and skip post-name whitespace
  if (*pToken != '=')
    return 0;       // Exit (syntax error) if '=' missing
  *pToken++ = '\0'; // Zero '=' (possibly terminating name)

  while ((*pToken <= ' ') && (*pToken > '\0')      // Skip pre-value whitespace, if any
         && (*pToken != '\r') && (*pToken != '\n') // but do not pass the end of the line
         && (*pToken != '\7')                      // allow ctrl-G (BEL) in value
  )
    pToken += 1;
  if (*pToken == '\0')
    return 0;      // Exit at EOF
  pValue = pToken; // Current pos is potential value

  while ((*pToken != '\r') && (*pToken != '\n') && (*pToken != '\0'))
    pToken += 1; // Seek line end
  if (*pToken != '\0')
    *pToken++ = '\0'; // Terminate value (passing if not EOF)
  while ((*pToken <= ' ') && (*pToken > '\0'))
    pToken += 1; // Skip following whitespace, if any

  *cnfPos = pToken; // Set new CNF file position
  *name = pName;    // Set found variable name
  *value = pValue;  // Set found variable value
  return 1;
}

// Loads config file from the memory card
int loadConfig(void) {
  // Load CNF at a fixed address, guaranteed not to be used by OSDMenu
  // because the memory range is limited to <0x100000 in the linker script
  char *cnfPos = (void *)0x1000000;

#ifdef EMBED_CNF
  // Embedded config file.
  // Copy it to cnfPos to avoid the parser mangling the config
  memcpy(cnfPos, embedded_cnf_addr, size_embedded_cnf);
  size_t cnfSize = size_embedded_cnf;
#else
// Read config from the HDD or one of the memory cards
#ifndef HOSD
  if (settings.mcSlot == 1)
    cnfPath[2] = '1';
  else
    cnfPath[2] = '0';

  // Try XFROM first
  int fd = fioOpen(xfromConfigPath, FIO_O_RDONLY);
  if (fd >= 0)
    // XFROM device number is 2
    settings.mcSlot = 2;
  else
    // Try to open config from MC
    fd = fioOpen(cnfPath, FIO_O_RDONLY);
  if (fd < 0) {
    // If CNF doesn't exist on boot MC, try the other slot
    if (settings.mcSlot == 1)
      cnfPath[2] = '0';
    else
      cnfPath[2] = '1';
    if ((fd = fioOpen(cnfPath, FIO_O_RDONLY)) < 0)
      return -1;

    // Change mcSlot to point to the device contaning the config file
    settings.mcSlot = cnfPath[2] - '0';
  }

#else
  int fd = fioOpen(cnfPath, FIO_O_RDONLY);
  if (fd < 0)
    return -1;
#endif

  // Read the CNF as one long string
  size_t cnfSize = fioLseek(fd, 0, FIO_SEEK_END);
  fioLseek(fd, 0, FIO_SEEK_SET);
  fioRead(fd, cnfPos, cnfSize);
  fioClose(fd);
#endif
  cnfPos[cnfSize] = '\0'; // Terminate the CNF string

  char *name, *value;
  char valueBuf[4];
  int i, j;
  while (getCNFString(&cnfPos, &name, &value)) {
    if (!strcmp(name, "OSDSYS_menu_x")) {
      settings.menuX = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_MENU_X;
      continue;
    }
    if (!strcmp(name, "OSDSYS_menu_y")) {
      settings.menuY = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_MENU_Y;
      continue;
    }
    if (!strcmp(name, "OSDSYS_menu_spacing")) {
      settings.menuSpacing = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_MENU_SPACING;
      continue;
    }
    if (!strcmp(name, "OSDSYS_enter_x")) {
      settings.enterX = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_ENTER_X;
      continue;
    }
    if (!strcmp(name, "OSDSYS_enter_y")) {
      settings.enterY = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_ENTER_Y;
      continue;
    }
    if (!strcmp(name, "OSDSYS_version_x")) {
      settings.versionX = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_VERSION_X;
      continue;
    }
    if (!strcmp(name, "OSDSYS_version_y")) {
      settings.versionY = atoi(value);
      settings.layoutOverrideFlags |= LAYOUT_OVERRIDE_VERSION_Y;
      continue;
    }
    if (!strcmp(name, "OSDSYS_cursor_max_velocity")) {
      settings.cursorMaxVelocity = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_cursor_acceleration")) {
      settings.cursorAcceleration = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_left_cursor")) {
      strncpy(settings.leftCursor, value, (sizeof(settings.leftCursor) / sizeof(char)) - 1);
      continue;
    }
    if (!strcmp(name, "OSDSYS_right_cursor")) {
      strncpy(settings.rightCursor, value, (sizeof(settings.rightCursor) / sizeof(char)) - 1);
      continue;
    }
    if (!strcmp(name, "OSDSYS_menu_top_delimiter")) {
      strncpy(settings.menuDelimiterTop, value, (sizeof(settings.menuDelimiterTop) / sizeof(char)) - 1);
      continue;
    }
    if (!strcmp(name, "OSDSYS_menu_bottom_delimiter")) {
      strncpy(settings.menuDelimiterBottom, value, (sizeof(settings.menuDelimiterBottom) / sizeof(char)) - 1);
      continue;
    }
    if (!strcmp(name, "OSDSYS_num_displayed_items")) {
      settings.displayedItems = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_quick_start_item")) {
      settings.quickStartItem = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_quick_start_cover_x")) {
      settings.quickStartCoverX = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_quick_start_cover_y")) {
      settings.quickStartCoverY = atoi(value);
      continue;
    }
    if (!strcmp(name, "OSDSYS_selected_color")) {
      for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
          valueBuf[j] = value[j];
        }
        settings.colorSelected[i] = strtol(valueBuf, NULL, 16);
        value += 5;
      }
      continue;
    }
    if (!strcmp(name, "OSDSYS_unselected_color")) {
      for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
          valueBuf[j] = value[j];
        }
        settings.colorUnselected[i] = strtol(valueBuf, NULL, 16);
        value += 5;
      }
      continue;
    }
    if (!strncmp(name, "name_OSDSYS_ITEM_", 17) && (strlen(value) > 0)) {
      // Ignore all subsequent entries if the number of items has been maxed out
      if (settings.menuItemCount == CUSTOM_ITEMS)
        continue;

      // Process only non-empty values
      j = atoi(&name[17]);
      strncpy(settings.menuItemName[settings.menuItemCount], value, NAME_LEN - 1);
      settings.menuItemIdx[settings.menuItemCount] = j;
      settings.menuItemCount++;
      continue;
    }
#ifndef HOSD
    if (!strcmp(name, "path_DKWDRV_ELF")) {
      if (strlen(value) < 4 || strncmp(value, "mc", 2))
        continue; // Accept only memory card paths

      strncpy(settings.dkwdrvPath, value, (sizeof(settings.dkwdrvPath) / sizeof(char)) - 1);
      continue;
    }
#endif
    if (!strcmp(name, "OSDSYS_video_mode")) {
      if (!strcmp(value, "AUTO"))
        settings.videoMode = 0;
      else if (!strcmp(value, "NTSC"))
        settings.videoMode = GS_MODE_NTSC;
      else if (!strcmp(value, "PAL"))
        settings.videoMode = GS_MODE_PAL;
      else if (!strcmp(value, "480p"))
        settings.videoMode = GS_MODE_DTV_480P;
      else if (!strcmp(value, "1080i"))
        settings.videoMode = GS_MODE_DTV_1080I;

      continue;
    }
    if (!strcmp(name, "OSDSYS_region")) {
      if (!strcmp(value, "AUTO"))
        settings.region = OSD_REGION_DEFAULT;
      else if (!strcmp(value, "jap"))
        settings.region = OSD_REGION_JAP;
      else if (!strcmp(value, "usa"))
        settings.region = OSD_REGION_USA;
      else if (!strcmp(value, "eur"))
        settings.region = OSD_REGION_EUR;

      continue;
    }
    if (!strcmp(name, "OSDSYS_boot")) {
      if (!strcmp(value, "opening"))
        settings.boot = OSD_BOOT_OPENING;
      else if (!strcmp(value, "clock"))
        settings.boot = OSD_BOOT_CLOCK;
      else if (!strcmp(value, "browser"))
        settings.boot = OSD_BOOT_BROWSER;
    }
    if (!strcmp(name, "OSDSYS_custom_menu")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_CUSTOM_MENU;
      else
        settings.patcherFlags &= ~(FLAG_CUSTOM_MENU);
      continue;
    }
    if (!strcmp(name, "OSDSYS_scroll_menu")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_SCROLL_MENU;
      else
        settings.patcherFlags &= ~(FLAG_SCROLL_MENU);
      continue;
    }
    if (!strcmp(name, "OSDSYS_adaptive_stock_layout")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_ADAPTIVE_STOCK_LAYOUT;
      else
        settings.patcherFlags &= ~(FLAG_ADAPTIVE_STOCK_LAYOUT);
      continue;
    }
#ifndef HOSD
    if (!strcmp(name, "OSDSYS_cube_menu")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_CUBE_MENU;
      else
        settings.patcherFlags &= ~FLAG_CUBE_MENU;
      continue;
    }
    if (!strcmp(name, "OSDSYS_luna_stars")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_LUNA_STARS;
      else
        settings.patcherFlags &= ~FLAG_LUNA_STARS;
      continue;
    }
#endif
    if (!strcmp(name, "OSDSYS_hide_menu_entries")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_HIDE_MENU_ITEMS;
      else
        settings.patcherFlags &= ~(FLAG_HIDE_MENU_ITEMS);
      continue;
    }
    if (!strcmp(name, "OSDSYS_quick_start_cover")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_QUICK_START_COVER;
      else
        settings.patcherFlags &= ~(FLAG_QUICK_START_COVER);
      continue;
    }
    if (!strcmp(name, "OSDSYS_Skip_Disc")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_SKIP_DISC;
      else
        settings.patcherFlags &= ~(FLAG_SKIP_DISC);
      continue;
    }
    if (!strcmp(name, "cdrom_skip_ps2logo")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_SKIP_PS2_LOGO;
      else
        settings.patcherFlags &= ~(FLAG_SKIP_PS2_LOGO);
      continue;
    }
    if (!strcmp(name, "cdrom_disable_gameid")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_DISABLE_GAMEID;
      else
        settings.patcherFlags &= ~(FLAG_DISABLE_GAMEID);
      continue;
    }
    if (!strcmp(name, "cdrom_use_dkwdrv")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_USE_DKWDRV;
      else
        settings.patcherFlags &= ~(FLAG_USE_DKWDRV);
      continue;
    }
    if (!strcmp(name, "ps1drv_enable_fast")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_PS1DRV_FAST;
      else
        settings.patcherFlags &= ~(FLAG_PS1DRV_FAST);
      continue;
    }
    if (!strcmp(name, "ps1drv_enable_smooth")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_PS1DRV_SMOOTH;
      else
        settings.patcherFlags &= ~(FLAG_PS1DRV_SMOOTH);
      continue;
    }
    if (!strcmp(name, "ps1drv_use_ps1vn")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_PS1DRV_USE_VN;
      else
        settings.patcherFlags &= ~(FLAG_PS1DRV_USE_VN);
      continue;
    }
    if (!strcmp(name, "app_gameid")) {
      if (atoi(value))
        settings.patcherFlags |= FLAG_APP_GAMEID;
      else
        settings.patcherFlags &= ~(FLAG_APP_GAMEID);
      continue;
    }
  }

  // Clean up
  memset(cnfPos, 0, cnfSize);
  return 0;
}

// Initializes static variables
void initVariables() {
  // Init ROMVER
  int fdn = 0;
  if ((fdn = fioOpen("rom0:ROMVER", FIO_O_RDONLY)) > 0) {
    fioRead(fdn, settings.romver, 14);
    settings.romver[14] = '\0';
    fioClose(fdn);
  }

  int version = 0;
  for (int i = 0; i < 4; i++) {
    if (settings.romver[i] < '0' || settings.romver[i] > '9') {
      version = 0;
      break;
    }
    version = version * 10 + settings.romver[i] - '0';
  }

  if (version >= 100 && version <= 101)
    settings.layoutFamily = OSD_LAYOUT_FAMILY_PROTOKERNEL;
  else if (version >= 110 && version <= 150)
    settings.layoutFamily = OSD_LAYOUT_FAMILY_EARLY;
  else if (version >= 160 && version < 190)
    settings.layoutFamily = OSD_LAYOUT_FAMILY_MIDDLE;
  else if (version >= 190)
    settings.layoutFamily = OSD_LAYOUT_FAMILY_LATE;
}

// Loads generated application names after the main configuration. Only menu
// names are accepted here, so a generated file cannot change global ROCKET
// behavior. Manual entries win when an item ID conflicts.
int loadAppsConfig(void) {
#ifdef HOSD
  return 0;
#else
  static char appsCnfPath[] = ROCKET_APPS_CONF_PATH;
  appsCnfPath[2] = settings.mcSlot == 1 ? '1' : '0';

  int fd = fioOpen(appsCnfPath, FIO_O_RDONLY);
  if (fd < 0)
    return 0;

  int cnfSize = fioLseek(fd, 0, FIO_SEEK_END);
  if (cnfSize <= 0 || cnfSize >= 0x40000) {
    fioClose(fd);
    return -1;
  }

  char *cnfPos = (void *)0x1000000;
  fioLseek(fd, 0, FIO_SEEK_SET);
  if (fioRead(fd, cnfPos, cnfSize) != cnfSize) {
    fioClose(fd);
    return -1;
  }
  fioClose(fd);
  cnfPos[cnfSize] = '\0';

  char *cursor = cnfPos;
  char *name;
  char *value;
  while (settings.menuItemCount < CUSTOM_ITEMS && getCNFString(&cursor, &name, &value)) {
    if (strncmp(name, "name_OSDSYS_ITEM_", 17) || !value[0])
      continue;

    int itemIdx = atoi(&name[17]);
    if (itemIdx < 1)
      continue;

    int duplicate = 0;
    for (int i = 0; i < settings.menuItemCount; i++) {
      if (settings.menuItemIdx[i] == itemIdx || !strcmp(settings.menuItemName[i], value)) {
        duplicate = 1;
        break;
      }
    }
    if (duplicate)
      continue;

    int menuIdx = settings.menuItemCount++;
    strncpy(settings.menuItemName[menuIdx], value, NAME_LEN - 1);
    settings.menuItemName[menuIdx][NAME_LEN - 1] = '\0';
    settings.menuItemIdx[menuIdx] = itemIdx;
    settings.menuItemSource[menuIdx] = MENU_ITEM_SOURCE_DISCOVERED;
  }

  memset(cnfPos, 0, cnfSize);
  return 0;
#endif
}

// Loads defaults
void initConfig(void) {
  settings.patcherFlags = FLAG_CUSTOM_MENU | FLAG_SCROLL_MENU | FLAG_SKIP_DISC;
  settings.videoMode = 0;
  settings.region = OSD_REGION_DEFAULT;
  settings.boot = OSD_BOOT_DEFAULT;
  settings.menuX = 320;
  settings.menuY = 110;
  settings.menuSpacing = 20;
  settings.enterX = 30;
  settings.enterY = -1;
  settings.versionX = -1;
  settings.versionY = -1;
  settings.cursorMaxVelocity = 1000;
  settings.cursorAcceleration = 100;
  settings.leftCursor[0] = '\0';
  settings.rightCursor[0] = '\0';
  settings.menuDelimiterTop[0] = '\0';
  settings.menuDelimiterBottom[0] = '\0';
  settings.colorSelected[0] = 0x10;
  settings.colorSelected[1] = 0x80;
  settings.colorSelected[2] = 0xe0;
  settings.colorSelected[3] = 0x80;
  settings.colorUnselected[0] = 0x33;
  settings.colorUnselected[1] = 0x33;
  settings.colorUnselected[2] = 0x33;
  settings.colorUnselected[3] = 0x80;
  settings.displayedItems = 7;
  settings.quickStartItem = 1;
  settings.quickStartCoverX = 52;
  settings.quickStartCoverY = 124;
  for (int i = 0; i < CUSTOM_ITEMS; i++) {
    settings.menuItemName[i][0] = '\0';
    settings.menuItemIdx[i] = 0;
    settings.menuItemSource[i] = MENU_ITEM_SOURCE_MAIN;
  }
  settings.menuItemCount = 0;
  settings.layoutOverrideFlags = 0;
  settings.layoutFamily = OSD_LAYOUT_FAMILY_UNKNOWN;
  settings.romver[0] = '\0';
#ifndef HOSD
  clearHiddenMenuItems();
  settings.bootPath[0] = '\0';
  settings.dkwdrvPath[0] = '\0'; // Can be null
  settings.mcSlot = 0;
#endif

  initVariables();
}
