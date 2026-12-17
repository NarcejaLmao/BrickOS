#!/bin/sh
# Build the harnesses against the SDL stand-in, check the launcher and render all screens.
# usage: tests/run.sh <outdir>      (needs gcc; PNGs need python3 + Pillow)
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/out}
mkdir -p "$out"
CF="-std=gnu11 -O1 -DROMS_ROOT=\"/tmp/brickos-test-roms\" -I$here/mock -I$here/../src"
LIBS="-lm -lpthread"
# every screen -> PPM, plus scanning / navigation / launch-file checks
gcc $CF -Wall -Wextra -Wno-unused-parameter -o "$out/snapshot" "$here/snapshot.c" "$here/mock/sdl_mock.c" $LIBS
"$out/snapshot" "$out"
# the /dev/fb0 path (changed-rows-only upscale) must always equal a full upscale of the canvas
gcc $CF -w -o "$out/fbtest" "$here/fbtest.c" "$here/mock/sdl_mock.c" $LIBS
"$out/fbtest"
# covers decode on a worker thread: the draw path must not wait for them
gcc $CF -w -o "$out/cover_async_test" "$here/cover_async_test.c" "$here/mock/sdl_mock.c" $LIBS
"$out/cover_async_test"
# the real main loop: queued presses start a game, the launch file is written, the loop fades out and exits
gcc $CF -w -o "$out/main_smoke_test" "$here/main_smoke_test.c" "$here/mock/sdl_mock.c" $LIBS
"$out/main_smoke_test"
if python3 -c 'import PIL' 2>/dev/null; then
	python3 - "$out" <<'PY'
import sys, glob
from PIL import Image
for f in glob.glob(sys.argv[1] + "/*.ppm"):
    Image.open(f).save(f[:-4] + ".png")
PY
fi
