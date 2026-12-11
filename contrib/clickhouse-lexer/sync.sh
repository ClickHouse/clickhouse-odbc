#!/usr/bin/env bash
# Copy the lexer sources of a ClickHouse release into Parsers/, and record the release in VERSION.txt.
#
# Usage: contrib/clickhouse-lexer/sync.sh <release tag>   (for example v26.8.61.11-lts)
#
# Parsers/LexerStandalone.h is not copied: it is the local replacement of the upstream file (see
# README.md). The script prints the upstream changes of that file since the last sync, so that a
# change of the helpers can be made in the local file too.
#
# All files are downloaded first. Nothing here changes unless every download succeeds.

set -euo pipefail
cd "$(dirname "$0")"

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <release tag>" >&2
    exit 1
fi

FILES=(Lexer.cpp Lexer.h clickhouse_lexer.h)

tag="$1"
previous="$(cat VERSION.txt)"
raw="https://raw.githubusercontent.com/ClickHouse/ClickHouse"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

for f in "${FILES[@]}"; do
    curl -sSf "$raw/$tag/src/Parsers/$f" -o "$tmp/$f"
done
curl -sSf "$raw/$tag/LICENSE" -o "$tmp/LICENSE"
curl -sSf "$raw/$previous/src/Parsers/LexerStandalone.h" -o "$tmp/old-LexerStandalone.h"
curl -sSf "$raw/$tag/src/Parsers/LexerStandalone.h" -o "$tmp/new-LexerStandalone.h"

for f in "${FILES[@]}"; do
    cp "$tmp/$f" "Parsers/$f"
done
cp "$tmp/LICENSE" LICENSE
echo "$tag" > VERSION.txt

if ! diff -u "$tmp/old-LexerStandalone.h" "$tmp/new-LexerStandalone.h"; then
    echo "The upstream LexerStandalone.h changed (diff above): check Parsers/LexerStandalone.h." >&2
fi

echo "Synced from ClickHouse $tag."
