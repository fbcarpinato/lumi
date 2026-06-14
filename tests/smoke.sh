#!/bin/sh
set -eu

BIN=${1:-./lumi}
TMPDIR=$(mktemp -d "${TMPDIR:-/tmp}/lumi.XXXXXX")

cleanup() {
  rm -rf "$TMPDIR"
}
trap cleanup EXIT INT TERM

mkdir "$TMPDIR/src"
touch "$TMPDIR/src/main.c"
touch "$TMPDIR/data.json"
touch "$TMPDIR/README.md"
ln -s data.json "$TMPDIR/data-link"

"$BIN" --help >/dev/null
"$BIN" --version >/dev/null
"$BIN" "$TMPDIR" >/dev/null
"$BIN" -la "$TMPDIR" >/dev/null
"$BIN" --sort name "$TMPDIR" >/dev/null
"$BIN" --sort size --reverse "$TMPDIR" >/dev/null
"$BIN" --sort modified -r "$TMPDIR" >/dev/null

if "$BIN" --sort invalid "$TMPDIR" >/dev/null 2>&1; then
  printf 'expected invalid sort mode to fail\n' >&2
  exit 1
fi

"$BIN" --json "$TMPDIR" >"$TMPDIR/out.json"
python3 -m json.tool "$TMPDIR/out.json" >/dev/null

if ! "$BIN" --json "$TMPDIR" | python3 -c 'import json,sys; data=json.load(sys.stdin); entries=data["entries"]; assert any(e.get("kind") == "json" for e in entries); assert any(e.get("type") == "link" and e.get("link_target") == "data.json" for e in entries)'; then
  printf 'expected json kind and symlink metadata\n' >&2
  exit 1
fi

if ! "$BIN" -la "$TMPDIR" | grep 'data-link@ -> data.json' >/dev/null; then
  printf 'expected symlink target in long output\n' >&2
  exit 1
fi

printf 'smoke tests passed\n'
