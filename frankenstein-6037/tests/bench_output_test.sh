#!/bin/sh
set -eu

client=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

bench() {
  "$client" --bench cube --renderer software --seconds 1 --size 64x64 --shot-dir "$1"
}

expect_failure() {
  status=0
  bench "$1" >"$tmp/output.log" 2>&1 || status=$?
  test "$status" -eq 1
  grep -Fq "$2" "$tmp/output.log"
}

printf 'sentinel\n' >"$tmp/file"
expect_failure "$tmp/file" 'could not create screenshot directory'
test "$(cat "$tmp/file")" = sentinel

bench "$tmp/good"
test -s "$tmp/good/cube-software.png"

mkdir -p "$tmp/write-blocked/cube-software.png"
printf 'sentinel\n' >"$tmp/write-blocked/cube-software.png/marker"
expect_failure "$tmp/write-blocked" 'cannot write'
test "$(cat "$tmp/write-blocked/cube-software.png/marker")" = sentinel
