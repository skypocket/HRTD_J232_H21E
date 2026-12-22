#===============================================================================
# @brief    cmake file
# Copyright (c) CompanyNameMagicTag 2023-2023. All rights reserved.
#===============================================================================
get_filename_component(HRTD_J232_ROLE "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
get_filename_component(HRTD_J232_COMMON "${HRTD_J232_ROLE}/../HRTD_J232_Common" ABSOLUTE)
set(SOURCES_LIST
    ${HRTD_J232_ROLE}/client.c
    ${HRTD_J232_ROLE}/client_sdk.c
    ${HRTD_J232_ROLE}/client_firmware.c
    ${HRTD_J232_ROLE}/client_radio.c
    ${HRTD_J232_COMMON}/h21e_link.c
    ${HRTD_J232_COMMON}/h21e_wire.c
    ${HRTD_J232_COMMON}/h21e_sdk_phy.c
    ${HRTD_J232_COMMON}/firmware/h21e_fw_main.c
    ${HRTD_J232_COMMON}/firmware/h21e_fw_events.c
    ${HRTD_J232_COMMON}/firmware/h21e_fw_service.c
    ${HRTD_J232_COMMON}/firmware/h21e_fw_uart.c
)
set(SOURCES "${SOURCES}" ${SOURCES_LIST} PARENT_SCOPE)
set(PUBLIC_HEADER "${PUBLIC_HEADER}" ${HRTD_J232_ROLE} ${HRTD_J232_COMMON}
    ${HRTD_J232_COMMON}/firmware PARENT_SCOPE)
