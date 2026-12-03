#!/bin/bash
# Pack one built client into its release zip.
#   scripts/release/pack.sh graal-2.05r2-GNW03081 v0.0.3 windows
# Makes dist/<build>-<version>-<os>.zip from build/<build>/ (scripts/build.sh
# first). Only the programs in src/ ship. The test programs stay out:
# players do not run them, and every extra unsigned exe in the zip is one
# more file for SmartScreen and antivirus to judge.
set -eu
BUILD=$1 VERSION=$2 OS=$3
OUT="$BUILD-$VERSION-$OS"
ZIP="dist/$OUT.zip"
if [ -d "$ZIP" ]; then
  echo "$ZIP is a directory" >&2
  exit 1
fi
mkdir -p dist
STAGE=$(mktemp -d dist/.pack.XXXXXXXX)
trap 'rm -rf -- "$STAGE"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$STAGE/$OUT"
for P in "$BUILD"/src/*.dpr; do
  N=$(basename "$P" .dpr)
  # A local build directory can retain executables for another platform.
  case "$OS" in
    windows) PROGRAMS=("build/$BUILD/$N.exe") ;;
    *) PROGRAMS=("build/$BUILD/$N" "build/$BUILD/$N.exe") ;;
  esac
  for F in "${PROGRAMS[@]}"; do
    [ -f "$F" ] && cp "$F" "$STAGE/$OUT/"
  done
done
# Programs built outside src/*.dpr (the 3.04 Torque program and its game
# library) are named in <build>/release-files, one per line.
if [ -f "$BUILD/release-files" ]; then
  while IFS= read -r F || [ -n "$F" ]; do
    # Windows checkouts can give release-files CRLF line endings. The CR
    # is a separator, not part of the file name (also keep a final bare line).
    F=${F%$'\r'}
    SRC="build/$BUILD/$F"
    [ -n "$F" ] && [ -e "$SRC" ] || continue
    # The Torque host's app target can leave a partial directory behind.
    if [ "${F##*/}" = graal304-torque.app ]; then
      if [ ! -f "$SRC/Contents/Info.plist" ] ||
         [ ! -f "$SRC/Contents/MacOS/graal304-torque" ]; then
        echo "$SRC: incomplete Torque application bundle" >&2
        exit 1
      fi
    fi
    cp -R "$SRC" "$STAGE/$OUT/"
  done < "$BUILD/release-files"
fi
if [ -z "$(ls "$STAGE/$OUT")" ]; then echo "$BUILD: no program was built" >&2; exit 1; fi
cp "$BUILD/README.md" "$BUILD/RELEASE_NOTES.md" "$STAGE/$OUT/"
(cd "$STAGE" && 7z a "$OUT.zip" "$OUT" > /dev/null)
# release-all validates Windows executable metadata in this directory.
rm -rf -- "dist/$OUT"
mv -- "$STAGE/$OUT" dist/
# The temporary ZIP and destination share a filesystem.
mv -f -- "$STAGE/$OUT.zip" dist/
echo "$ZIP"
