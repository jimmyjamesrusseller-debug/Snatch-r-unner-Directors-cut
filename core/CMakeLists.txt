# libchdr (BSD-3-Clause) reads CHD disc images. Built static, without its tests.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_STATIC_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../third_party/libchdr ${CMAKE_CURRENT_BINARY_DIR}/libchdr EXCLUDE_FROM_ALL)

# Moira (MIT), a 68000 core. Pinned to the v3.0 release.
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../third_party/moira/Moira ${CMAKE_CURRENT_BINARY_DIR}/moira EXCLUDE_FROM_ALL)
target_compile_features(moira PUBLIC cxx_std_20)
target_include_directories(moira PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../third_party/moira/Moira)

# ymfm (BSD-3-Clause), Yamaha FM chip emulation: the YM2612. Pinned to a commit.
set(YMFM_DIR ${CMAKE_CURRENT_LIST_DIR}/../third_party/ymfm/src)
add_library(ymfm STATIC ${YMFM_DIR}/ymfm_opn.cpp ${YMFM_DIR}/ymfm_adpcm.cpp ${YMFM_DIR}/ymfm_ssg.cpp)
target_include_directories(ymfm SYSTEM PUBLIC ${YMFM_DIR})
target_compile_options(ymfm PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)
target_compile_features(ymfm PUBLIC cxx_std_14)
set_target_properties(ymfm PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(snr_core STATIC
  src/chd_image.cpp
  src/disc.cpp
  src/file_io.cpp
  src/iso9660.cpp
  src/machine/fm.cpp
  src/machine/pcm.cpp
  src/machine/segacd.cpp
  src/machine/vdp.cpp
  src/report.cpp
  src/segacd_header.cpp)
target_include_directories(snr_core PUBLIC include)
target_compile_features(snr_core PUBLIC cxx_std_17)
target_link_libraries(snr_core PRIVATE chdr-static moira ymfm)
