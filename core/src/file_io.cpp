#include "snr/file_io.h"

#include <fstream>

#if !defined(_WIN32)
#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace snr {
namespace {

#if !defined(_WIN32)
// Returns the descriptor for "fd:N", or -1 for ordinary paths.
int fdOf(const std::string& path) {
    if (path.compare(0, 3, "fd:") != 0 || path.size() == 3) return -1;
    char* end = nullptr;
    long v = std::strtol(path.c_str() + 3, &end, 10);
    return (*end == '\0' && v >= 0) ? int(v) : -1;
}
#endif

}  // namespace

uint64_t fileSize(const std::string& path) {
#if !defined(_WIN32)
    int fd = fdOf(path);
    if (fd >= 0) {
        struct stat st;
        return fstat(fd, &st) == 0 && st.st_size > 0 ? uint64_t(st.st_size) : 0;
    }
#endif
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return 0;
    return uint64_t(f.tellg());
}

bool readAt(const std::string& path, uint64_t offset, void* out, size_t n) {
#if !defined(_WIN32)
    int fd = fdOf(path);
    if (fd >= 0) {
        auto* p = static_cast<char*>(out);
        while (n) {
            ssize_t got = pread(fd, p, n, off_t(offset));
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            p += got; n -= size_t(got); offset += uint64_t(got);
        }
        return true;
    }
#endif
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(std::streamoff(offset));
    f.read(static_cast<char*>(out), std::streamsize(n));
    return bool(f);
}

}  // namespace snr
