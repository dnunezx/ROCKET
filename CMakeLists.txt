# ROCKET CMake configuration (OSDMenu-compatible targets)
cmake_minimum_required(VERSION 3.13)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" ROCKET_RELEASE_VERSION LIMIT_COUNT 1)
if(NOT ROCKET_RELEASE_VERSION)
  message(FATAL_ERROR "VERSION is missing or empty")
endif()
message(STATUS "ROCKET version: ${ROCKET_RELEASE_VERSION}")

option(RELEASE "Build release package" OFF)

include($ENV{PS2SDK}/ps2dev.cmake)
set(BIN2C "$ENV{PS2SDK}/bin/bin2c")
set(PS2_PACKER "$ENV{PS2DEV}/bin/ps2-packer" CACHE FILEPATH "PS2 ELF packer executable")

include(${CMAKE_SOURCE_DIR}/cmake/functions.cmake)

# Remove default linkfile from CMAKE_EXE_LINKER_FLAGS_INIT
# Targets will add them via target_link_options
string(REGEX REPLACE "-T[^ ]*linkfile[^ ]*" "" CLEANED_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS_INIT}")
string(REGEX REPLACE "  +" " " CLEANED_LINKER_FLAGS "${CLEANED_LINKER_FLAGS}")
string(STRIP "${CLEANED_LINKER_FLAGS}" CLEANED_LINKER_FLAGS)
set(CMAKE_EXE_LINKER_FLAGS_INIT "${CLEANED_LINKER_FLAGS}")

project(ROCKET C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Find Python 3 for KELF signing
find_program(PYTHON3 NAMES python3)
if(NOT PYTHON3)
  message(WARNING "Python 3 not found. KELF signing will not work. Install Python 3 or set PYTHON3 manually.")
endif()

# KELFs can be produced either by the hosted signing service used by CI or by
# a local kelftool installation with a user-provided PS2KEYS.dat. Keeping the
# key directory separate prevents secrets from entering the source tree.
set(KELF_SIGNING_MODE "")
if(DEFINED ENV{KELFSERVER_API_ADDRESS} AND DEFINED ENV{KELFSERVER_API_KEY})
  set(KELF_SIGNING_MODE "api")
elseif(DEFINED ENV{KELFTOOL} AND DEFINED ENV{PS2KEYS_DIR})
  set(KELF_SIGNING_MODE "local")
endif()

option(ENABLE_PRINTF "Enable printf debugging output" OFF)
# Print debug output to EE SIO
option(USE_EESIO "Use EE SIO for debugging" ON)
option(DEBUG "Disable stripping ELFs (keeps debug symbols)" OFF)

add_subdirectory(utils/ps1vn)
add_subdirectory(utils/loader)
add_subdirectory(utils/disabler)
add_subdirectory(launcher)
add_subdirectory(mbr)

# Build patcher twice: once as osdmenu and once as hosdmenu
set(PATCHER_HOSD OFF)
include(${CMAKE_SOURCE_DIR}/patcher/CMakeLists.txt)

set(PATCHER_HOSD ON)
include(${CMAKE_SOURCE_DIR}/patcher/CMakeLists.txt)

# Build release package
if(RELEASE)
  # Build installer only for release
  add_subdirectory(utils/installer)

  # Get binary directories for file paths
  get_target_property(mbr_binary_dir osdmbr BINARY_DIR)
  get_target_property(launcher_binary_dir launcher BINARY_DIR)
  get_target_property(installer_binary_dir osdmbr-installer BINARY_DIR)
  get_target_property(disabler_binary_dir osdmbr-disable BINARY_DIR)

  # Custom launcher, MBR and MBR installer paths
  add_custom_command(
        OUTPUT "${CMAKE_BINARY_DIR}/release/osdmbr/payloads/osdmbr.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/osdmbr/payloads"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:osdmbr>" "${CMAKE_BINARY_DIR}/release/osdmbr/payloads/osdmbr.elf"
        DEPENDS osdmbr
        COMMENT "Copying osdmbr.elf to release package"
    )
  add_custom_command(
        OUTPUT "${CMAKE_BINARY_DIR}/release/launcher/launcher.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/launcher"
        COMMAND ${CMAKE_COMMAND} -E copy "${launcher_binary_dir}/launcher.elf" "${CMAKE_BINARY_DIR}/release/launcher/launcher.elf"
        DEPENDS launcher
        COMMENT "Copying launcher.elf to release package"
    )
  add_custom_command(
        OUTPUT "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-installer.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/osdmbr"
        COMMAND ${CMAKE_COMMAND} -E copy "${installer_binary_dir}/osdmbr-installer.elf" "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-installer.elf"
        DEPENDS osdmbr-installer
        COMMENT "Copying osdmbr-installer.elf to release package"
    )
  add_custom_command(
        OUTPUT "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-disable.elf"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/osdmbr"
        COMMAND ${CMAKE_COMMAND} -E copy "${disabler_binary_dir}/osdmbr-disable.elf" "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-disable.elf"
        DEPENDS osdmbr-disable
        COMMENT "Copying osdmbr-disable.elf to release package"
    )

  add_custom_target(release ALL
        # Create release directory structure
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/patcher/kelfbinder"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/osdmbr/payloads"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/release/launcher"

        # Copy examples
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/examples" "${CMAKE_BINARY_DIR}/release/examples"

        # Copy osdmenu.elf and generate PSU
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/osdmenu/osdmenu.elf" "${CMAKE_BINARY_DIR}/release/osdmenu.elf"
        COMMAND ${PYTHON3} "${CMAKE_SOURCE_DIR}/utils/scripts/makepsu.py" "${CMAKE_BINARY_DIR}/release/SYS_OSDMENU.psu" "SYS_OSDMENU" "${CMAKE_SOURCE_DIR}/utils/res/psu" "${CMAKE_BINARY_DIR}/release/osdmenu.elf"

        # Copy hosdmenu.elf
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/hosdmenu/hosdmenu.elf" "${CMAKE_BINARY_DIR}/release/hosdmenu.elf"

        # Copy osdmenu KELF and related files
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/patcher/README.md" "${CMAKE_BINARY_DIR}/release/patcher/README.md"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/utils/res/kelfbinder" "${CMAKE_BINARY_DIR}/release/patcher/kelfbinder"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/osdmenu/OSDMENU.XLF" "${CMAKE_BINARY_DIR}/release/patcher/kelfbinder/KELF/SYSTEM.XLF"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/examples/OSDMENU.CNF" "${CMAKE_BINARY_DIR}/release/patcher/kelfbinder/ASSETS/SYS-CONF/OSDMENU.CNF"

        # Copy README.md
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/README.md" "${CMAKE_BINARY_DIR}/release/README.md"

        # Copy osdmbr files
        COMMAND ${CMAKE_COMMAND} -E copy "${mbr_binary_dir}/OSDMBR.XLF" "${CMAKE_BINARY_DIR}/release/osdmbr/OSDMBR.XLF"
        COMMAND ${CMAKE_COMMAND} -E copy "${mbr_binary_dir}/XOSDMBR.XLF" "${CMAKE_BINARY_DIR}/release/osdmbr/XOSDMBR.XLF"
        COMMAND ${CMAKE_COMMAND} -E copy "${mbr_binary_dir}/osdmbr.bin" "${CMAKE_BINARY_DIR}/release/osdmbr/payloads/osdmbr.bin"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/mbr/README.md" "${CMAKE_BINARY_DIR}/release/osdmbr/README.md"

        # Copy launcher files
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/launcher/README.md" "${CMAKE_BINARY_DIR}/release/launcher/README.md"

        DEPENDS
            osdmenu
            hosdmenu
            osdmbr
            launcher
            "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-installer.elf"
            "${CMAKE_BINARY_DIR}/release/osdmbr/osdmbr-disable.elf"
            "${CMAKE_BINARY_DIR}/release/osdmbr/payloads/osdmbr.elf"
            "${CMAKE_BINARY_DIR}/release/launcher/launcher.elf"
        COMMENT "Creating release package"
    )
endif()
