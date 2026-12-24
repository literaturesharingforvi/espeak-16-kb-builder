cmake_minimum_required(VERSION 3.22)
project(ttsespeak LANGUAGES C CXX)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(USE_ASYNC OFF CACHE BOOL "" FORCE)
set(USE_MBROLA OFF CACHE BOOL "" FORCE)
set(USE_LIBSONIC OFF CACHE BOOL "" FORCE)
set(USE_LIBPCAUDIO OFF CACHE BOOL "" FORCE)
set(USE_KLATT ON CACHE BOOL "" FORCE)
set(USE_SPEECHPLAYER OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory(espeak-ng)

add_library(ttsespeak SHARED ttsespeak_jni.c)

target_include_directories(ttsespeak PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/espeak-ng/src/include
    ${CMAKE_CURRENT_SOURCE_DIR}/espeak-ng/src/ucd-tools/src/include
)

target_link_libraries(ttsespeak PRIVATE
    espeak-ng
    log
    m
)

target_link_options(ttsespeak PRIVATE
    "-Wl,-z,max-page-size=16384"
    "-Wl,-z,common-page-size=16384"
)
