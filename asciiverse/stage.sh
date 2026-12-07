#!/bin/sh
# Lays out the av archive in stage/: calm (calm.exe on Windows) at the top,
# with the licences, README.md and PATCHES.md beside it. The places and
# the help are compiled in, so there is nothing else to carry.
set -eu
rm -rf stage && mkdir -p stage
if [ -f calm.exe ]; then
  cp calm.exe stage/
else
  cp calm stage/
fi
cp COPYING README.md PATCHES.md stage/
# notcurses has only its COPYRIGHT notice; Apache-2.0 wants the licence too
cat av-build/notcurses/COPYRIGHT - asciiverse/Apache-2.0.txt > stage/COPYING.notcurses <<'EOT'

The Apache License, Version 2.0, follows.

EOT
if [ -f calm.exe ]; then
  # MSYS2's ncurses, as linked in; its licence as MSYS2 ships it
  for f in "$MINGW_PREFIX"/share/licenses/ncurses/*; do
    [ -f "$f" ] && cp "$f" stage/COPYING.ncurses && break
  done
else
  cp av-build/ncurses-*/COPYING stage/COPYING.ncurses
fi
