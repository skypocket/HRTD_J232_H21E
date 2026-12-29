#===============================================================================
# @brief    cmake file
# Copyright (c) CompanyNameMagicTag 2023-2023. All rights reserved.
#===============================================================================
get_filename_component(HRTD_J232_ROLE "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
get_filename_component(HRTD_J232_COMMON "${HRTD_J232_ROLE}/../../common" ABSOLUTE)
set(SOURCES_LIST
    ${HRTD_J232_ROLE}/client.c
    ${HRTD_J232_ROLE}/client_sdk.c
    ${HRTD_J232_ROLE}/client_firmware.c
    ${HRTD_J232_ROLE}/client_radio.c
    ${HRTD_J232_COMMON}/wireless/h21e_link.c
    ${HRTD_J232_COMMON}/protocol/h21e_wire.c
    ${HRTD_J232_COMMON}/wireless/h21e_sdk_phy.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_main.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_events.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_service.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_uart.c
)
set(SOURCES "${SOURCES}" ${SOURCES_LIST} PARENT_SCOPE)
set(PUBLIC_HEADER "${PUBLIC_HEADER}" ${HRTD_J232_ROLE} ${HRTD_J232_COMMON}/protocol ${HRTD_J232_COMMON}/wireless
    ${HRTD_J232_COMMON}/wireless/firmware PARENT_SCOPE)
