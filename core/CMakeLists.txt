add_library(snr_core STATIC
  src/disc.cpp
  src/file_io.cpp
  src/iso9660.cpp
  src/report.cpp
  src/segacd_header.cpp)
target_include_directories(snr_core PUBLIC include)
target_compile_features(snr_core PUBLIC cxx_std_17)
