cmake_minimum_required(VERSION 3.20)
project(h21e_client LANGUAGES C)

add_library(h21e_client STATIC client.c hd21e_client.c hd21e_pps.c
    ../../common/wireless/h21e_link.c
    ../../common/protocol/h21e_wire.c)
target_include_directories(h21e_client PUBLIC . ../../common/protocol ../../common/wireless)
target_compile_features(h21e_client PUBLIC c_std_11)
target_compile_options(h21e_client PRIVATE -Wall -Wextra -Wpedantic -Werror)

set(H2821E_SDK "" CACHE PATH "H2821E SDK root for the board-side SSAP adapter")
if(H2821E_SDK)
    target_sources(h21e_client PRIVATE client_sdk.c ../../common/wireless/h21e_sdk_phy.c)
    target_include_directories(h21e_client SYSTEM PUBLIC
        "${H2821E_SDK}/include"
        "${H2821E_SDK}/include/middleware/services/bts/sle")
endif()
