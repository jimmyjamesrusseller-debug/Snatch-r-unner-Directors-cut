# libchdr (BSD-3-Clause) reads CHD disc images. Built static, without its tests.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../third_party/libchdr ${CMAKE_CURRENT_BINARY_DIR}/libchdr EXCLUDE_FROM_ALL)

add_library(snr_core STATIC
  src/chd_image.cpp
  src/disc.cpp
  src/file_io.cpp
  src/iso9660.cpp
  src/report.cpp
  src/segacd_header.cpp)
target_include_directories(snr_core PUBLIC include)
target_compile_features(snr_core PUBLIC cxx_std_17)
target_link_libraries(snr_core PRIVATE chdr-static)
