cmake_minimum_required(VERSION 3.20)
project(riserbotd VERSION 0.6.2 LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)

# mbedTLS 3.6 LTS (Apache-2.0 OR GPL-2.0-or-later), used for the weather HTTPS. Downloaded and SHA256-verified on the first configure,
# built from source as a static library; the PC and aarch64 cross builds share the same path.
include(FetchContent)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(mbedtls
  URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.4/mbedtls-3.6.4.tar.bz2
  URL_HASH SHA256=ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(mbedtls)

add_library(mongoose STATIC third_party/mongoose/mongoose.c)
target_include_directories(mongoose PUBLIC third_party/mongoose)
target_compile_definitions(mongoose PUBLIC MG_TLS=MG_TLS_MBED)
target_link_libraries(mongoose PUBLIC MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
target_compile_options(mongoose PRIVATE -w)

add_library(rbcore STATIC src/pomodoro.c src/config.c src/net_parse.c src/net_ops.c src/net.c src/backlight.c src/pc.c src/pc_ctl.c src/json_util.c src/ota_parse.c src/rblog.c)
target_link_libraries(rbcore PUBLIC mongoose)

add_executable(riserbotd src/main.c src/ipc_frontend.c src/ws_agent.c src/rest_api.c
               src/calendar.c src/todo.c src/media.c src/weather.c src/weather_parse.c src/weather_code.c src/ota.c)
target_link_libraries(riserbotd PRIVATE rbcore)

# Version string vX.Y.Z-<commit, 7 characters>: change X.Y.Z in project(VERSION) above; the commit is re-read on every build
set(RISERBOT_COMMIT "" CACHE STRING "Commit id to embed; empty = ask git")
set(RB_VERSION_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_target(riserbot_version
    COMMAND ${CMAKE_COMMAND} "-DRB_SRC=${CMAKE_CURRENT_SOURCE_DIR}" "-DRB_OUT=${RB_VERSION_DIR}/riserbot_version.h"
            "-DRB_VERSION=${PROJECT_VERSION}" "-DRB_COMMIT=${RISERBOT_COMMIT}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.cmake
    BYPRODUCTS ${RB_VERSION_DIR}/riserbot_version.h
    VERBATIM)
add_dependencies(riserbotd riserbot_version)
target_include_directories(riserbotd PRIVATE ${RB_VERSION_DIR})

enable_testing()
add_executable(test_pomodoro tests/test_pomodoro.c)
target_link_libraries(test_pomodoro PRIVATE rbcore)
add_executable(test_config tests/test_config.c)
target_link_libraries(test_config PRIVATE rbcore)
add_executable(test_net tests/test_net.c)
target_link_libraries(test_net PRIVATE rbcore)
target_include_directories(test_net PRIVATE src)
add_executable(test_backlight tests/test_backlight.c)
target_link_libraries(test_backlight PRIVATE rbcore)
target_include_directories(test_backlight PRIVATE src)
add_executable(test_pc tests/test_pc.c)
target_link_libraries(test_pc PRIVATE rbcore)
target_include_directories(test_pc PRIVATE src)
add_test(NAME pc COMMAND test_pc)

add_executable(test_rblog tests/test_rblog.c)
target_link_libraries(test_rblog PRIVATE rbcore)
target_compile_options(test_rblog PRIVATE -UNDEBUG)
add_test(NAME rblog COMMAND test_rblog)

add_executable(test_pc_ctl tests/test_pc_ctl.c)
target_link_libraries(test_pc_ctl PRIVATE rbcore)
target_include_directories(test_pc_ctl PRIVATE src)
add_test(NAME pc_ctl COMMAND test_pc_ctl)
add_test(NAME backlight COMMAND test_backlight)
add_test(NAME pomodoro COMMAND test_pomodoro)
add_test(NAME config COMMAND test_config)
add_test(NAME net COMMAND test_net ${CMAKE_SOURCE_DIR}/tests/fake_nmcli.sh)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME ipc COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_ipc.py $<TARGET_FILE:riserbotd>)
  add_test(NAME agent COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_agent.py $<TARGET_FILE:riserbotd>)
  add_test(NAME weather COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_weather.py $<TARGET_FILE:riserbotd>)
  add_test(NAME weather_tls COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_weather_tls.py $<TARGET_FILE:riserbotd>)
  add_test(NAME calendar COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_calendar.py $<TARGET_FILE:riserbotd>)
  add_test(NAME todo COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_todo.py $<TARGET_FILE:riserbotd>)
  add_test(NAME media COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_media.py $<TARGET_FILE:riserbotd>)
  add_test(NAME ota COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_ota.py $<TARGET_FILE:riserbotd>)
endif()

add_executable(test_weather_parse tests/test_weather_parse.c src/weather_parse.c src/weather_code.c)
target_link_libraries(test_weather_parse PRIVATE mongoose)
target_include_directories(test_weather_parse PRIVATE src)
target_compile_options(test_weather_parse PRIVATE -UNDEBUG)
add_test(NAME weather_parse COMMAND test_weather_parse)

add_executable(test_weather_code tests/test_weather_code.c src/weather_code.c)
target_include_directories(test_weather_code PRIVATE src)
target_compile_options(test_weather_code PRIVATE -UNDEBUG)
add_test(NAME weather_code COMMAND test_weather_code)

add_executable(test_ota_parse tests/test_ota_parse.c)
target_link_libraries(test_ota_parse PRIVATE rbcore)
target_include_directories(test_ota_parse PRIVATE src)
target_compile_options(test_ota_parse PRIVATE -UNDEBUG)
add_test(NAME ota_parse COMMAND test_ota_parse)
