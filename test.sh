#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"

actual="$(./lispy tests.lspy)"
expected='6
5
42
42
{1}
{2 3}
{1 2 3 4}
42
81
{1 4 9 16}
{3 4}
55
55
{1 2 3 4}
42'

if [[ "$actual" != "$expected" ]]; then
  printf '%s\n' '--- expected ---' "$expected" '--- actual ---' "$actual" >&2
  exit 1
fi
printf 'all tests passed\n'
