// snr-disc: inspect a user's own Sega CD disc image without extracting anything.
//   snr-disc <disc.cue | disc.chd>
#include "snr/disc.h"
#include "snr/report.h"

#include <cstdio>

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: %s <disc.cue | disc.chd>\n", argv[0]); return 2; }
    std::string err, report;
    auto disc = snr::Disc::open(argv[1], err);
    if (!disc) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    bool ok = snr::describeDisc(*disc, report, err);
    std::fputs(report.c_str(), stdout);
    if (!ok) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    return 0;
}
