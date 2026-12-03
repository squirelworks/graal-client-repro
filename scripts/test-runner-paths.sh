#!/bin/sh
# Offline fixture for the local test runner. No client or server is needed.
set -eu
SCRIPTS=$(cd "$(dirname "$0")" && pwd)
FIXTURE=$(mktemp -d)
trap 'rm -rf -- "$FIXTURE"' EXIT
ROOT="$FIXTURE/repro with spaces"
mkdir -p "$ROOT/scripts" "$ROOT/build/fixture-a" "$ROOT/build/fixture-b"
# Keep path handling in the shell on Windows; the copy utility needs no path arguments.
cat < "$SCRIPTS/test.sh" > "$ROOT/scripts/test.sh"
cat < "$SCRIPTS/v7.sh" > "$ROOT/scripts/v7.sh"

for PROGRAM in "$ROOT/build/fixture-a/Test One" "$ROOT/build/fixture-b/Test Two"; do
  cat > "$PROGRAM" <<'TEST'
#!/bin/sh
set -eu
LOG=${HEAPTRC#log=}
case $(uname -s) in
  MINGW*|MSYS*|CYGWIN*) LOG=$(cygpath -u "$LOG") ;;
esac
printf '0 unfreed memory blocks\n' > "$LOG"
printf 'ran %s\n' "${0##*/}"
if [ "${FAIL_SPACED_FIXTURE:-}" = 1 ] && [ "${0##*/}" = 'Test Two' ]; then
  printf '%s\n' 'FAIL: authored nonzero result'
  exit 7
fi
TEST
  chmod +x "$PROGRAM"
done

TEST_JOBS=2 sh "$ROOT/scripts/test.sh" > "$FIXTURE/output"
grep -Fx '== running 2 test programs, 2 at a time' "$FIXTURE/output"
for PROGRAM in "$ROOT/build/fixture-a/Test One" "$ROOT/build/fixture-b/Test Two"; do
  grep -Fx "ran ${PROGRAM##*/}" "$FIXTURE/output"
  test "$(cat "$PROGRAM.rc")" = 0
done

# The worker records its child's exit code, and the driver reports the failure.
status=0
GITHUB_ACTIONS= FAIL_SPACED_FIXTURE=1 TEST_JOBS=2 \
  sh "$ROOT/scripts/test.sh" > "$FIXTURE/failure" || status=$?
test "$status" = 1
test "$(cat "$ROOT/build/fixture-a/Test One.rc")" = 0
test "$(cat "$ROOT/build/fixture-b/Test Two.rc")" = 7
grep -Fx '  fixture-b: Test Two failed' "$FIXTURE/failure"
grep -Fx '    FAIL: authored nonzero result' "$FIXTURE/failure"
