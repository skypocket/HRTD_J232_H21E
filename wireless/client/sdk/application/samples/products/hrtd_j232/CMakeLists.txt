# HRTD-J232 H21E 透传固件样例构建
# 角色源码和公共协议位于 SDK 之外，链接时直接引用项目根目录。
get_filename_component(HRTD_J232_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
get_filename_component(HRTD_J232_COMMON "${HRTD_J232_ROOT}/../../common" ABSOLUTE)

if(DEFINED CONFIG_HRTD_J232_ROLE_CLIENT)
    set(SOURCES_LIST
        ${HRTD_J232_ROOT}/client.c
        ${HRTD_J232_ROOT}/hd21e_client.c
        ${HRTD_J232_ROOT}/hd21e_pps.c
        ${HRTD_J232_ROOT}/client_firmware.c
        ${HRTD_J232_ROOT}/client_pps_board.c
        ${HRTD_J232_ROOT}/client_radio.c
        ${HRTD_J232_ROOT}/client_sdk.c
    )
elseif(DEFINED CONFIG_HRTD_J232_ROLE_SERVER)
    set(SOURCES_LIST
        ${HRTD_J232_ROOT}/server.c
        ${HRTD_J232_ROOT}/hd21e_server.c
        ${HRTD_J232_ROOT}/server_firmware.c
        ${HRTD_J232_ROOT}/server_radio.c
        ${HRTD_J232_ROOT}/server_sdk.c
    )
else()
    message(FATAL_ERROR "HRTD-J232 role is not selected")
endif()

list(APPEND SOURCES_LIST
    ${HRTD_J232_COMMON}/protocol/h21e_wire.c
    ${HRTD_J232_COMMON}/wireless/h21e_link.c
    ${HRTD_J232_COMMON}/wireless/h21e_sdk_phy.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_events.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_main.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_service.c
    ${HRTD_J232_COMMON}/wireless/firmware/h21e_fw_uart.c
)

set(HEADER_LIST
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${HRTD_J232_ROOT}
    ${HRTD_J232_COMMON}/protocol ${HRTD_J232_COMMON}/wireless
    ${HRTD_J232_COMMON}/wireless/firmware
)

set(SOURCES "${SOURCES}" ${SOURCES_LIST} PARENT_SCOPE)
set(PUBLIC_HEADER "${PUBLIC_HEADER}" ${HEADER_LIST} PARENT_SCOPE)
