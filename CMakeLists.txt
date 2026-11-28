cmake_minimum_required(VERSION 3.20)
project(snatchrunner LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(snr_core STATIC
  core/src/disc.cpp
  core/src/iso9660.cpp
  core/src/segacd_header.cpp)
target_include_directories(snr_core PUBLIC core/include)

option(SNR_BUILD_TOOLS "Build desktop tools" ON)
if(SNR_BUILD_TOOLS)
  add_executable(snr-disc tools/snr_disc.cpp)
  target_link_libraries(snr-disc PRIVATE snr_core)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(snr_tests tests/test_main.cpp tests/test_disc.cpp)
  target_link_libraries(snr_tests PRIVATE snr_core)
  add_test(NAME snr_tests COMMAND snr_tests)
endif()
