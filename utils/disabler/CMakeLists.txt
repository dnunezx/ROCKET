# OSDMenu native HDD boot disabler

set(DISABLER_SOURCES
    src/main.c
    src/init.c
    src/sha256.c
)

set(DISABLER_IRX_FILES
    iomanX.irx
    fileXio.irx
    ps2dev9.irx
    ps2atad.irx
    ps2hdd-osd.irx
)

set(DISABLER_IRX_SOURCES)
foreach(irx ${DISABLER_IRX_FILES})
    get_filename_component(irx_name ${irx} NAME_WE)
    string(REPLACE "-" "_" irx_name_clean ${irx_name})
    irx_to_source("$ENV{PS2SDK}/iop/irx/${irx}" irx_source "${irx_name_clean}_irx" "")
    list(APPEND DISABLER_IRX_SOURCES ${irx_source})
endforeach()

add_executable(osdmbr-disable_unc ${DISABLER_SOURCES} ${DISABLER_IRX_SOURCES})
target_include_directories(osdmbr-disable_unc PRIVATE src)

target_compile_options(osdmbr-disable_unc PRIVATE
    -O2
    -G0
    -Wall
    -Wextra
    -Werror
)

link_newlib_nano(osdmbr-disable_unc
    patches
    libdebug.a
    fileXio
    cdvd
    kernel
    cglue
    pthread
    pthreadglue
)

if(DEBUG)
    set(disabler_link_flags "")
else()
    set(disabler_link_flags "-s")
endif()

set_target_properties(osdmbr-disable_unc PROPERTIES
    LINK_FLAGS "${disabler_link_flags}"
    OUTPUT_NAME "osdmbr-disable_unc"
    RUNTIME_OUTPUT_NAME "osdmbr-disable_unc.elf"
)

add_custom_target(osdmbr-disable ALL
    DEPENDS osdmbr-disable_unc
    COMMAND ${PS2_PACKER} "$<TARGET_FILE:osdmbr-disable_unc>" "${CMAKE_CURRENT_BINARY_DIR}/osdmbr-disable.elf"
    COMMENT "Packing osdmbr-disable.elf"
)
