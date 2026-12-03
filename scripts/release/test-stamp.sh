#!/bin/bash
# Offline release resource fixture. Run with Bash and GNU sed.
set -eu
STAMP="$(cd "$(dirname "$0")" && pwd)/stamp.sh"
FIXTURE=$(mktemp -d)
trap 'rm -rf -- "$FIXTURE"' EXIT
cd "$FIXTURE"

mkdir -p fixture-client/src common/cpp/quattro/win
cat > fixture-client/src/Fixture.rc <<'RC'
1 VERSIONINFO
FILEVERSION 0,0,0,0
PRODUCTVERSION 0,0,0,0
BEGIN
  VALUE "FileVersion", "0.0.0-dev"
  VALUE "ProductVersion", "0.0.0-dev"
  VALUE "Comments", "0.0.0-dev"
END
RC
cp fixture-client/src/Fixture.rc common/cpp/quattro/win/quattro-play.rc

for version in v1.2.3 v2.4.6; do
  case "$version" in
    v1.2.3) numeric=1,2,3,0 ;;
    v2.4.6) numeric=2,4,6,0 ;;
  esac
  bash "$STAMP" fixture-client "$version" > /dev/null
  for resource in fixture-client/src/Fixture.rc common/cpp/quattro/win/quattro-play.rc; do
    grep -Fx "FILEVERSION $numeric" "$resource"
    grep -Fx "PRODUCTVERSION $numeric" "$resource"
    grep -Fx "  VALUE \"FileVersion\", \"${version#v}\"" "$resource"
    grep -Fx "  VALUE \"ProductVersion\", \"${version#v}\"" "$resource"
  done
done
for resource in fixture-client/src/Fixture.rc common/cpp/quattro/win/quattro-play.rc; do
  grep -Fx '  VALUE "Comments", "0.0.0-dev"' "$resource"
done
