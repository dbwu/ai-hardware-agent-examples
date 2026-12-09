cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(unified_ai_tests C)
    include("${CMAKE_CURRENT_LIST_DIR}/../src/platforms/goldieos/cmake/runtime.cmake")
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
enable_testing()
add_executable(test_dhcp_gateway test_dhcp_gateway.c ../src/platforms/goldieos/components/network/ws63/dhcp_gateway.c)
target_include_directories(test_dhcp_gateway PRIVATE ../src/platforms/goldieos/components/network/ws63)
add_test(NAME ws63_dhcp_gateway COMMAND test_dhcp_gateway)
add_executable(test_portal test_portal.c ../src/application/services/network/ai_portal.c)
target_include_directories(test_portal PRIVATE ../src/application/services/network/include)
add_test(NAME portal_dns_protocol COMMAND test_portal)
add_compile_options(-Wall -Wextra -Werror -UNDEBUG)
set(root "${CMAKE_CURRENT_LIST_DIR}/..")
set(UNIFIED_SOURCE_ROOT "${root}/src")
set(bsp "${GOLDIEOS_ROOT}")
add_executable(test_core test_core.c "${UNIFIED_SOURCE_ROOT}/application/core/ai_app.c")
target_include_directories(test_core PRIVATE "${UNIFIED_SOURCE_ROOT}/application/core/include")
add_test(NAME core_lifecycle COMMAND test_core)
add_executable(test_audio test_audio.c "${UNIFIED_SOURCE_ROOT}/application/services/media/ai_audio.c" "${UNIFIED_SOURCE_ROOT}/application/services/media/ai_playback.c")
target_include_directories(test_audio PRIVATE "${UNIFIED_SOURCE_ROOT}/application/services/media/include")
add_test(NAME audio_mapping_buffer COMMAND test_audio)
add_executable(test_cloud test_cloud.c "${UNIFIED_SOURCE_ROOT}/application/services/cloud/ai_cloud.c")
target_include_directories(test_cloud PRIVATE "${UNIFIED_SOURCE_ROOT}/application/core/include" "${UNIFIED_SOURCE_ROOT}/application/services/cloud/include" "${UNIFIED_SOURCE_ROOT}/application/services/media/include"
    "${root}/third_party/convai-sdk-26.8.0/include/convai")
add_test(NAME cloud_lifecycle COMMAND test_cloud)

add_executable(test_provision test_provision.c "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_provision.c")
target_include_directories(test_provision PRIVATE "${UNIFIED_SOURCE_ROOT}/application/services/network/include")
add_test(NAME provision_validation COMMAND test_provision)
add_executable(test_ws_wifi_store test_ws_wifi_store.c
    "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/network/ws63/wifi_store.c" "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_provision.c")
target_include_directories(test_ws_wifi_store PRIVATE "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/network/ws63"
    "${UNIFIED_SOURCE_ROOT}/application/services/network/include"
    "${bsp}/include/platform/ws63")
add_test(NAME ws63_nv_storage COMMAND test_ws_wifi_store)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/config_fixture")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/config_fixture/ws63_config.h" [=[
#define WS_AI_AGENT_ID "test-agent"
#define WS_AI_API_KEY ""
#define WS_AI_PRODUCT_ID "test-product"
#define WS_AI_PRODUCT_KEY "test-key"
#define WS_AI_PRODUCT_SECRET "test-secret"
#define WS_AI_SERVER_URL ""
]=])
add_executable(test_ws_config test_ws_config.c "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/config/config.c"
    "${bsp}/third_party/cjson/cJSON.c")
target_include_directories(test_ws_config PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/config_fixture"
    "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/config/include" "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/runtime/include" "${UNIFIED_SOURCE_ROOT}/application/core/include" "${UNIFIED_SOURCE_ROOT}/application/services/cloud/include" "${UNIFIED_SOURCE_ROOT}/application/services/media/include"
    "${bsp}/include/third_party/cjson")
add_test(NAME ws63_cloud_config COMMAND test_ws_config)
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME wifi_web_contract COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/test_wifi_web.cjs")
endif()

add_executable(test_controller test_controller.c "${UNIFIED_SOURCE_ROOT}/application/core/ai_app.c" "${UNIFIED_SOURCE_ROOT}/application/core/ai_controller.c")
target_include_directories(test_controller PRIVATE "${UNIFIED_SOURCE_ROOT}/application/core/include")
add_test(NAME application_coordination COMMAND test_controller)

add_executable(test_network_contract test_network_contract.c
    "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_wifi_store.c" "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_provision.c"
    "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_network_status.c")
target_include_directories(test_network_contract PRIVATE "${UNIFIED_SOURCE_ROOT}/application/services/network/include")
add_test(NAME network_contract COMMAND test_network_contract)
add_executable(test_esp_wifi_store test_esp_wifi_store.c
    "${UNIFIED_SOURCE_ROOT}/platforms/esp_idf/components/network/esp-wifi-connect/esp_wifi_store.c"
    "${UNIFIED_SOURCE_ROOT}/application/services/network/ai_provision.c")
target_include_directories(test_esp_wifi_store PRIVATE stubs "${UNIFIED_SOURCE_ROOT}/application/services/network/include"
    "${UNIFIED_SOURCE_ROOT}/platforms/esp_idf/components/network/esp-wifi-connect/include")
add_test(NAME esp_nvs_storage COMMAND test_esp_wifi_store)

add_executable(test_goldie_media test_goldie_media.c
    "${UNIFIED_SOURCE_ROOT}/application/services/media/ai_audio.c"
    "${UNIFIED_SOURCE_ROOT}/application/services/media/ai_playback.c")
target_compile_definitions(test_goldie_media PRIVATE WS_AI_PLAYBACK_BYTES=16000)
target_include_directories(test_goldie_media PRIVATE stubs/goldie_media
    "${CMAKE_CURRENT_BINARY_DIR}/config_fixture" "${bsp}/include/core"
    "${UNIFIED_SOURCE_ROOT}/application/core/include"
    "${UNIFIED_SOURCE_ROOT}/application/services/media/include"
    "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/components/media/include"
    "${UNIFIED_SOURCE_ROOT}/platforms/goldieos/include" "${UNIFIED_SOURCE_ROOT}/boards/ws63/include")
add_test(NAME goldie_media_pipeline COMMAND test_goldie_media)

add_executable(test_ws_delivery_diag test_ws_delivery_diag.c)
add_test(NAME ws63_tls_delivery_diag COMMAND test_ws_delivery_diag)

if(UNIFIED_TARGET STREQUAL "goldieos_windows")
    set(core "${UNIFIED_SOURCE_ROOT}/application/core")
    set(media "${UNIFIED_SOURCE_ROOT}/application/services/media")
    set(cloud "${UNIFIED_SOURCE_ROOT}/application/services/cloud")
    set(goldie "${UNIFIED_SOURCE_ROOT}/platforms/goldieos")
    add_executable(test_windows_controller test_windows_controller.c
        "${core}/ai_app.c" "${core}/ai_controller.c")
    target_include_directories(test_windows_controller PRIVATE
        "${core}/include" "${UNIFIED_SOURCE_ROOT}/application/ui/include")
    target_compile_definitions(test_windows_controller PRIVATE "AI_DIALOG_${UNIFIED_DIALOG_MODE}=1")
    add_test(NAME windows_dialog_first_connection COMMAND test_windows_controller first)
    add_test(NAME windows_dialog_offline_recovery COMMAND test_windows_controller offline)
    add_test(NAME windows_dialog_stale_session COMMAND test_windows_controller stale)
    add_test(NAME windows_dialog_failure_timeout COMMAND test_windows_controller failure)
    add_test(NAME windows_dialog_cloud_retry COMMAND test_windows_controller retry)

    function(add_windows_dialogue_test_target target mode)
        add_executable(${target} test_windows_dialogue.c
            "${core}/ai_app.c" "${core}/ai_controller.c"
            "${media}/ai_audio.c" "${media}/ai_playback.c" "${cloud}/ai_cloud_windows.c"
            "${goldie}/components/media/windows/media.c")
        target_include_directories(${target} PRIVATE
            "${core}/include" "${media}/include" "${cloud}/include" "${goldie}/include"
            "${UNIFIED_SOURCE_ROOT}/application/ui/include" "${goldie}/components/ui/include"
            "${goldie}/components/media/include" "${CMAKE_CURRENT_BINARY_DIR}/config_fixture"
            "${root}/third_party/convai-sdk-26.8.0/include/convai")
        target_compile_definitions(${target} PRIVATE
            "AI_DIALOG_${mode}=1" _WINMM_ WS_AI_PLAYBACK_BYTES=16000)
    endfunction()

    # Both dialogue variants run in every Windows build's acceptance suite.
    add_windows_dialogue_test_target(test_windows_dialogue_auto AUTO)
    add_windows_dialogue_test_target(test_windows_dialogue_push_to_talk PUSH_TO_TALK)
    add_windows_dialogue_test_target(test_windows_sdk_session_update PUSH_TO_TALK)
    target_compile_definitions(test_windows_sdk_session_update PRIVATE TEST_SDK_SESSION_UPDATE)
    target_sources(test_windows_sdk_session_update PRIVATE test_windows_sdk_session_update.c
        "${root}/examples/goldieos/third_party/cjson/cJSON.c")
    target_include_directories(test_windows_sdk_session_update PRIVATE
        "${root}/examples/goldieos/include/third_party/cjson")
    target_link_libraries(test_windows_sdk_session_update PRIVATE convai_sdk)
    add_test(NAME windows_dialog_sdk_session_update COMMAND test_windows_sdk_session_update session-update)
    set_tests_properties(windows_dialog_sdk_session_update PROPERTIES TIMEOUT 10)

    add_test(NAME windows_dialog_auto_drain COMMAND test_windows_dialogue_auto auto)
    add_test(NAME windows_dialog_status_auto COMMAND test_windows_dialogue_auto status)
    add_test(NAME windows_dialog_status_ptt COMMAND test_windows_dialogue_push_to_talk status)
    add_test(NAME windows_dialog_hold_boundaries COMMAND test_windows_dialogue_push_to_talk hold)
    add_test(NAME windows_dialog_barge_in COMMAND test_windows_dialogue_push_to_talk barge)
    add_test(NAME windows_dialog_release_before_owner COMMAND test_windows_dialogue_push_to_talk release)
    add_test(NAME windows_dialog_adjacent_rounds COMMAND test_windows_dialogue_push_to_talk adjacent)
    add_test(NAME windows_dialog_manual_response COMMAND test_windows_dialogue_push_to_talk manual-response)
    add_test(NAME windows_dialog_manual_commit_error COMMAND test_windows_dialogue_push_to_talk commit-error)
    add_test(NAME windows_dialog_manual_response_error COMMAND test_windows_dialogue_push_to_talk response-error)
    set_tests_properties(windows_dialog_auto_drain windows_dialog_status_auto windows_dialog_status_ptt
        windows_dialog_hold_boundaries windows_dialog_barge_in
        windows_dialog_release_before_owner windows_dialog_adjacent_rounds windows_dialog_manual_response
        windows_dialog_manual_commit_error windows_dialog_manual_response_error PROPERTIES TIMEOUT 10)
    foreach(scenario IN ITEMS draining drained barge cancel disconnect)
        add_test(NAME windows_dialog_late_audio_${scenario}
            COMMAND test_windows_dialogue_push_to_talk "late-audio-${scenario}")
        set_tests_properties(windows_dialog_late_audio_${scenario} PROPERTIES TIMEOUT 10)
    endforeach()
    foreach(scenario IN ITEMS startup_reply startup_late_finish send_queue send_stages append_timeout commit_timeout response_timeout
            turn_timeout send_disconnect send_failed send_cancel)
        string(REPLACE "_" "-" argument "${scenario}")
        add_test(NAME windows_dialog_manual_${scenario}
            COMMAND test_windows_dialogue_push_to_talk "${argument}")
        set_tests_properties(windows_dialog_manual_${scenario} PROPERTIES TIMEOUT 10)
    endforeach()
endif()