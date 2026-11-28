// Human-readable summary of a disc: tracks, system area and file list.
#pragma once
#include "snr/disc.h"
#include <string>

namespace snr {
// Returns false (with the report so far in out and a reason in err) if the disc can't be read.
bool describeDisc(const Disc& disc, std::string& out, std::string& err);
}
