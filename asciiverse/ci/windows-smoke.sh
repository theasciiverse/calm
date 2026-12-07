#!/bin/sh
# Windows smoke tests for the staged build (stage/calm.exe), run in the
# MSYS2 shell of the release workflow; all of them non-interactive.
#   sh asciiverse/ci/windows-smoke.sh
set -eu
root=$(pwd)
exe="$root/stage/calm.exe"

echo "== DLLs calm.exe needs (only Windows' own may remain)"
if command -v objdump >/dev/null; then od=objdump; else od=llvm-objdump; fi
dlls=$($od -p "$exe" | sed -n 's/^[[:space:]]*DLL Name: //p')
echo "$dlls"
bad=$(echo "$dlls" | grep -viE '^(api-ms-win-[a-z0-9-]+|kernel32|kernelbase|user32|advapi32|ws2_32|wsock32|secur32|ucrtbase|msvcrt|bcrypt|ntdll|shell32|ole32|gdi32|crypt32)\.dll$' || true)
[ -z "$bad" ] || { echo "not a Windows system DLL: $bad" >&2; exit 1; }

# a folder of its own, away from the install folder, as a user would run it
mkdir -p "$root/smoke" && cd "$root/smoke"

echo "== calm.exe -help, -version, -places"
timeout 60 "$exe" -help > help.txt
grep -q "real-time 3D fractal explorer" help.txt
timeout 60 "$exe" -version
timeout 60 "$exe" -places > places.txt
cat places.txt
[ "$(wc -l < places.txt)" -ge 21 ] || { echo "too few places" >&2; exit 1; }

ispng() { # FILE
  [ -s "$1" ] || { echo "$1 is missing or empty" >&2; return 1; }
  [ "$(head -c 4 "$1" | tail -c 3)" = PNG ] || { echo "$1 is not a PNG" >&2; return 1; }
}

echo "== every built-in place, rendered to a PNG"
for p in $(cut -d' ' -f1 places.txt); do
  n=${p%.cpl}
  timeout 300 "$exe" -render "$n" -basename "$n" -size 160x90 -samples 2
  ispng "$n.png"
done
echo "ok: $(ls *.png | wc -l) places"

echo "== a place file of our own, by path"
cat > mine.cpl <<'CPL'
; a test place
(fractal 'mandelbox)
(scale -1.5)
(camera 3.6 3.0 5.4)
(lookat 0 0 0)
(fov 55)
(namedpalette 'ocean 0)
(text "Mine")
CPL
timeout 300 "$exe" -render "$(cygpath -m "$root/smoke/mine.cpl")" -basename mine -size 160x90 -samples 1
ispng mine.png
echo "ok: mine.png"

echo "== started in its own folder (as av does), it saves in the user's folder"
home=$(cygpath -u "$USERPROFILE")
rm -f "$home"/avsmoke.png
(cd "$root/stage" && timeout 300 "$exe" -render heart -basename avsmoke -size 160x90 -samples 1 > /dev/null)
ls -l "$home"/avsmoke.png
ispng "$home/avsmoke.png"
! ls "$root"/stage/avsmoke.png 2>/dev/null
rm -f "$home"/avsmoke.png
echo "ok: saved in $USERPROFILE, not in the install folder"
