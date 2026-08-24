# Stock OSDSYS menu with native moving background

## Baseline

- Upstream: `pcm720/OSDMenu`
- Revision: `a2b847a2d1b319483fe1fa84d4dc14493b7bbc6f` (`v1.3.0`)
- Branch: `stock-osdsys-background`
- Baseline target: `osdmenu`
- Baseline result: successful host cross-build in `ghcr.io/ps2homebrew/ps2homebrew:main`

The baseline was configured with `DEBUG=ON` and `ENABLE_PRINTF=ON` and built
before this branch changed any tracked source.

## Source trace

The native OSDSYS background is already preserved by the current patch model:

1. `patcher/src/patches_common.c::patchExecuteOSDSYS()` loads and executes the
   original OSDSYS image. With a custom menu enabled it calls only the menu,
   menu-draw, scrolling, and button-panel patches before execution.
2. `patcher/src/patches_fmcb.c::patchMenu()` replaces the two-entry menu table
   with a table that retains Browser and System Configuration and appends the
   configured custom entries.
3. `patcher/src/patches_fmcb.c::patchMenuDraw()` redirects the selected and
   unselected text draw calls to `drawMenuItemSelected()` and
   `drawMenuItemUnselected()`.
4. No patch in that path replaces the clock screen's frame loop or background
   renderer. `OSDSYS_boot = clock` therefore enters the native main-menu state
   rather than a separately rendered homebrew menu.

The background should not be recreated or hooked until console testing shows a
specific ROM revision where this existing path fails.

## First implementation

`examples/OSDMENU_STOCK.CNF` is an opt-in preset. It makes the smallest safe
change toward the requested design:

- boots the native clock/main-menu state;
- leaves video mode on `AUTO` so no GS video-mode patch is requested;
- keeps the custom menu enabled;
- disables infinite scrolling for the simpler stock menu behavior;
- uses the stock V12 OSDSYS menu position (`430`, `110`);
- lets OSDSYS retain its native Enter and Version prompt positions;
- retains Browser and System Configuration and appends custom launch entries;
- keeps the Free McBoot splash enabled in accordance with the included license.

No existing default configuration or C patch logic is changed.

## Build the preset

Configure with the preset embedded:

```sh
cmake -B build-stock \
  -DDEBUG=ON \
  -DENABLE_PRINTF=ON \
  -DPATCHER_CNF_FILE=examples/OSDMENU_STOCK.CNF
cmake --build build-stock --target osdmenu
```

Alternatively, copy the preset as `mc?:/SYS-CONF/OSDMENU.CNF` and use a normal
OSDMenu build.

## Verification boundary

A successful cross-build proves the preset is accepted and embedded in a valid
PS2 ELF. It does not prove animation or placement. The next required check is
on a PS2 (or a suitable emulator with the console's own legally obtained ROM):

1. Confirm the clock/main menu appears, not Browser or a replacement GUI.
2. Confirm the native background continues moving while the custom entries are
   visible and while selection changes.
3. Confirm Browser and System Configuration still open normally.
4. Confirm each custom item launches and returns as expected.
5. Repeat on each supported ROM family before changing patch code.
