cmake_minimum_required(VERSION 3.22)
project(snrjni LANGUAGES CXX)

# The same engine core the desktop tools and tests use.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core ${CMAKE_CURRENT_BINARY_DIR}/core)

add_library(snrjni SHARED jni.cpp audio_out.cpp)
target_link_libraries(snrjni PRIVATE snr_core log aaudio)
