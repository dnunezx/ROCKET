#ifndef _SETTINGS_H_
#define _SETTINGS_H_

#include "gs.h"
#include <stdint.h>

// Embedded CNF file
#ifdef EMBED_CNF
extern unsigned char embedded_cnf[] __attribute__((aligned(16))) __attribute__((aligned(16)));
extern uint32_t size_embedded_cnf;
// By default, points to embedded_cnf
// Relocated by the patcher to EXTRA_RELOC_ADDR during startup
extern uint8_t *embedded_cnf_addr;
#endif

#define CUSTOM_ITEMS 200 // Max number of items in custom menu
#define NAME_LEN 80      // Max menu item length (incl. the string terminator)

typedef enum {
  FLAG_SKIP_DISC = (1 << 0),      // Disable disc autolaunch
  FLAG_SCROLL_MENU = (1 << 1),    // Enable infinite scrolling
  FLAG_SKIP_PS2_LOGO = (1 << 2),  // Skip PS2LOGO when booting discs
  FLAG_DISABLE_GAMEID = (1 << 3), // Disable PixelFX game ID
  FLAG_USE_DKWDRV = (1 << 4),     // Use DKWDRV for PS1 discs
  FLAG_PS1DRV_FAST = (1 << 5),    // If set, will force PS1DRV fast disc speed
  FLAG_PS1DRV_SMOOTH = (1 << 6),  // If set, will force PS1DRV texture smoothing
  FLAG_PS1DRV_USE_VN = (1 << 7),  // If set, run PS1DRV via the PS1DRV Video Mode Negator
  FLAG_APP_GAMEID = (1 << 8),     // Used to show OSDMenu game ID on the splash screen
  FLAG_CUSTOM_MENU = (1 << 9),    // Apply menu patches
  FLAG_PSX = (1 << 10),           // Used to selectively apply patches on PSX
  FLAG_HIDE_MENU_ITEMS = (1 << 11), // Allow R3 to hide custom menu entries
  FLAG_ADAPTIVE_STOCK_LAYOUT = (1 << 12), // Resolve native menu geometry from the running ROM
  FLAG_QUICK_START_COVER = (1 << 13), // Draw the cached cover for the configured Quick Start entry
  FLAG_CUBE_MENU = (1 << 14), // Left-aligned main menu with LUNA-derived animated cubes
  FLAG_LUNA_STARS = (1 << 15), // Animated star wallpaper for the cube menu and Favorites
} PatcherFlags;

typedef enum {
  LAYOUT_OVERRIDE_MENU_X = (1 << 0),
  LAYOUT_OVERRIDE_MENU_Y = (1 << 1),
  LAYOUT_OVERRIDE_MENU_SPACING = (1 << 2),
  LAYOUT_OVERRIDE_ENTER_X = (1 << 3),
  LAYOUT_OVERRIDE_ENTER_Y = (1 << 4),
  LAYOUT_OVERRIDE_VERSION_X = (1 << 5),
  LAYOUT_OVERRIDE_VERSION_Y = (1 << 6),
} LayoutOverrideFlags;

typedef enum {
  OSD_LAYOUT_FAMILY_UNKNOWN,
  OSD_LAYOUT_FAMILY_PROTOKERNEL, // ROM 1.00/1.01
  OSD_LAYOUT_FAMILY_EARLY,       // ROM 1.10-1.50
  OSD_LAYOUT_FAMILY_MIDDLE,      // ROM 1.60-1.80
  OSD_LAYOUT_FAMILY_LATE,        // ROM 1.90+
} OSDLayoutFamily;

typedef enum {
  MENU_ITEM_SOURCE_MAIN,
  MENU_ITEM_SOURCE_DISCOVERED,
} MenuItemSource;

typedef enum {
  OSD_REGION_DEFAULT,
  OSD_REGION_JAP,
  OSD_REGION_USA,
  OSD_REGION_EUR,
} OSDRegion;

typedef enum {
  OSD_BOOT_DEFAULT,
  OSD_BOOT_OPENING,
  OSD_BOOT_CLOCK,
  OSD_BOOT_BROWSER,
} OSDBoot;

// Patcher settings struct, contains all configurable patch settings and menu items
typedef struct {
  uint32_t colorSelected[4];                 // The menu items color when selected
  uint32_t colorUnselected[4];               // The menu items color when not selected
  int menuX;                                 // Menu X coordinate (menu center)
  int menuY;                                 // Menu Y coordinate (menu center), only for scroll menu
  int menuSpacing;                           // Menu row spacing (adaptive native value unless overridden)
  int enterX;                                // "Enter" button X coordinate (at main OSDSYS menu)
  int enterY;                                // "Enter" button Y coordinate (at main OSDSYS menu)
  int versionX;                              // "Version" button X coordinate (at main OSDSYS menu)
  int versionY;                              // "Version" button Y coordinate (at main OSDSYS menu)
  int cursorMaxVelocity;                     // The cursors movement amplitude, only for scroll menu
  int cursorAcceleration;                    // The cursors speed, only for scroll menu
  int displayedItems;                        // The number of menu items displayed, only for scroll menu
  int quickStartItem;                        // OSDMENU.CNF item number associated with the cached cover
  int quickStartCoverX;                      // 140x200 cover left edge in native framebuffer coordinates
  int quickStartCoverY;                      // 140x200 cover top edge in native framebuffer coordinates
  int menuItemIdx[CUSTOM_ITEMS];             // Item index in the config file
  uint8_t menuItemSource[CUSTOM_ITEMS];       // Main OSDMENU.CNF or generated ROCKET-APPS.CNF
  int menuItemCount;                         // Total number of valid menu items
  uint16_t patcherFlags;                     // Patcher options
  uint16_t layoutOverrideFlags;               // Explicit layout values supplied by the configuration
  char leftCursor[20];                       // The left cursor text, only for scroll menu
  char rightCursor[20];                      // The right cursor text, only for scroll menu
  char menuDelimiterTop[NAME_LEN];           // The top menu delimiter text, only for scroll menu
  char menuDelimiterBottom[NAME_LEN];        // The bottom menu delimiter text, only for scroll menu
  char menuItemName[CUSTOM_ITEMS][NAME_LEN]; // Menu items text
  GSVideoMode videoMode;                     // OSDSYS Video mode (0 for auto)
  OSDRegion region;                          // OSD Region
  OSDBoot boot;                              // OSD boot flags
  OSDLayoutFamily layoutFamily;              // ROMVER-derived native layout family
  char romver[15];                           // ROMVER string, initialized before patching
#ifndef HOSD
  char bootPath[256];  // Path used to return to ROCKET after a scanner run
  char dkwdrvPath[50]; // Path to DKWDRV
  uint8_t mcSlot;      // Memory card slot contaning currently loaded OSDMENU.CNF
#endif
} PatcherSettings;

// Stores patcher settings and OSDSYS menu items
extern PatcherSettings settings;

int loadConfig(void);
int loadAppsConfig(void);
void initConfig(void);

#ifndef HOSD
int loadHiddenMenuState(void);
int saveHiddenMenuState(void);
int isMenuItemHidden(int itemIdx);
int setMenuItemHidden(int itemIdx, int hidden);
void clearHiddenMenuItems(void);
#endif

#endif
