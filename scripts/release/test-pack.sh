#!/bin/bash
# Offline regression for scripts/release/pack.sh. Requires Bash and 7z.
set -eu
PACK="$(cd "$(dirname "$0")" && pwd)/pack.sh"
FIXTURE=$(mktemp -d)
trap 'rm -rf -- "$FIXTURE"' EXIT
cd "$FIXTURE"

BUILD=fixture-client
VERSION=v0.0.1
OS=windows
OUT="$BUILD-$VERSION-$OS"
mkdir -p "$BUILD/src" "build/$BUILD" dist
printf 'program Fixture; begin end.\n' > "$BUILD/src/Fixture.dpr"
printf 'Fixture readme\n' > "$BUILD/README.md"
printf 'Fixture release notes\n' > "$BUILD/RELEASE_NOTES.md"
printf 'fixture client\n' > "build/$BUILD/Fixture.exe"

bash "$PACK" "$BUILD" "$VERSION" "$OS" > package-path
test "$(cat package-path)" = "dist/$OUT.zip"
cmp "build/$BUILD/Fixture.exe" "dist/$OUT/Fixture.exe"
cp "dist/$OUT.zip" original.zip
cp "build/$BUILD/Fixture.exe" original.exe
7z x "dist/$OUT.zip" -oextracted > /dev/null
cmp "build/$BUILD/Fixture.exe" "extracted/$OUT/Fixture.exe"
cmp "$BUILD/README.md" "extracted/$OUT/README.md"
cmp "$BUILD/RELEASE_NOTES.md" "extracted/$OUT/RELEASE_NOTES.md"

mkdir fake-bin
cat > fake-bin/7z <<'SH'
#!/bin/sh
printf 'partial archive\n' > "$2"
exit 1
SH
chmod +x fake-bin/7z
if PATH="$FIXTURE/fake-bin:$PATH" bash "$PACK" "$BUILD" "$VERSION" "$OS"; then
  echo "packing unexpectedly succeeded with a failing archiver" >&2
  exit 1
fi
cmp original.zip "dist/$OUT.zip"
cmp original.exe "dist/$OUT/Fixture.exe"

mv "build/$BUILD/Fixture.exe" removed.exe
printf 'stale non-Windows client\n' > "build/$BUILD/Fixture"
if bash "$PACK" "$BUILD" "$VERSION" "$OS"; then
  echo "packing unexpectedly succeeded with a missing Windows build" >&2
  exit 1
fi
cmp original.zip "dist/$OUT.zip"
cmp original.exe "dist/$OUT/Fixture.exe"

printf 'replacement client\n' > "build/$BUILD/Fixture.exe"
bash "$PACK" "$BUILD" "$VERSION" "$OS" > /dev/null
7z x "dist/$OUT.zip" -oreplacement > /dev/null
cmp "build/$BUILD/Fixture.exe" "replacement/$OUT/Fixture.exe"
cmp "build/$BUILD/Fixture.exe" "dist/$OUT/Fixture.exe"
test -z "$(find dist -maxdepth 1 -type d -name '.pack.*' -print)"

# Reusing a build directory after cross-compiling must not mix executables.
printf 'non-Windows client\n' > "build/$BUILD/Fixture"
bash "$PACK" "$BUILD" "$VERSION" windows > /dev/null
7z x "dist/$OUT.zip" -owindows-mixed > /dev/null
cmp "build/$BUILD/Fixture.exe" "windows-mixed/$OUT/Fixture.exe"
test -z "$(find "windows-mixed/$OUT" -type f -name Fixture -print)"

mv "dist/$OUT.zip" valid.zip
mkdir "dist/$OUT.zip"
printf 'keep this directory\n' > "dist/$OUT.zip/marker"
if bash "$PACK" "$BUILD" "$VERSION" "$OS" > package-path; then
  echo "packing unexpectedly accepted an archive path that is a directory" >&2
  exit 1
fi
test ! -s package-path
test "$(ls -A "dist/$OUT.zip")" = marker
cmp "build/$BUILD/Fixture.exe" "dist/$OUT/Fixture.exe"
test -z "$(find dist -maxdepth 1 -type d -name '.pack.*' -print)"


# A directory left by a partial Torque app build is not a runnable bundle.
APP=graal304-torque.app
APP_PATH="build/$BUILD/$APP"
MAC_OUT="$BUILD-$VERSION-macos-aarch64"
printf '%s\n' "$APP" > "$BUILD/release-files"
mkdir -p "$APP_PATH/Contents/MacOS"
printf 'fixture plist\n' > "$APP_PATH/Contents/Info.plist"
printf 'fixture launcher\n' > "$APP_PATH/Contents/MacOS/graal304-torque"
bash "$PACK" "$BUILD" "$VERSION" macos-aarch64 > /dev/null
7z x "dist/$MAC_OUT.zip" -otorque-app > /dev/null
cmp "$APP_PATH/Contents/Info.plist" "torque-app/$MAC_OUT/$APP/Contents/Info.plist"
cmp "$APP_PATH/Contents/MacOS/graal304-torque" \
    "torque-app/$MAC_OUT/$APP/Contents/MacOS/graal304-torque"
cp "dist/$MAC_OUT.zip" valid-mac.zip

mv "$APP_PATH/Contents/MacOS/graal304-torque" valid-launcher
if bash "$PACK" "$BUILD" "$VERSION" macos-aarch64 > package-path; then
  echo "packing unexpectedly accepted a Torque bundle without its launcher" >&2
  exit 1
fi
test ! -s package-path
cmp valid-mac.zip "dist/$MAC_OUT.zip"
cmp valid-launcher "dist/$MAC_OUT/$APP/Contents/MacOS/graal304-torque"
