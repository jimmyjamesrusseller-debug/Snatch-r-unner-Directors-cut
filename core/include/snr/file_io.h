// Positional file reads. A path of the form "fd:N" reads from an already-open file
// descriptor (Android's Storage Access Framework hands out descriptors that may not be
// reopened by path); any other string is an ordinary file system path.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace snr {
// Size in bytes, or 0 if the file can't be opened.
uint64_t fileSize(const std::string& path);
// Reads exactly n bytes at offset; false on error or short read.
bool readAt(const std::string& path, uint64_t offset, void* out, size_t n);
}
