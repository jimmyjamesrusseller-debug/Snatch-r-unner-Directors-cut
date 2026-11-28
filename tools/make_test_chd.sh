#!/bin/sh
# Regenerates tests/fixtures/synthetic.chd from the made-up test disc (no game data).
# Needs chdman (MAME tools) and a built snr_tests:  tools/make_test_chd.sh build/snr_tests
set -eu
TESTS=${1:?usage: make_test_chd.sh path/to/snr_tests}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
"$TESTS" --write-synthetic-disc "$TMP"
chdman createcd -i "$TMP/disc.cue" -o "$TMP/synthetic.chd" >/dev/null
cp "$TMP/synthetic.chd" "$(dirname "$0")/../tests/fixtures/synthetic.chd"
echo "wrote tests/fixtures/synthetic.chd"
