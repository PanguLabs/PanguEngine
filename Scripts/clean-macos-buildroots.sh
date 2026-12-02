#!/usr/bin/env bash
set -eu

if [[ $# -gt 1 || ( $# -eq 1 && $1 != --execute ) ]]; then
    printf 'Usage: bash %s [--execute]\n' "$0" >&2
    exit 2
fi
if [[ $(uname -s) != Darwin ]]; then
    printf 'Run this script on the Mac build host.\n' >&2
    exit 1
fi

if [[ ${HOME:-} != /* ]]; then
    printf 'Expected an absolute HOME directory.\n' >&2
    exit 1
fi
home_dir=$(cd -P -- "$HOME" && pwd -P)
base="$home_dir/PanguEngineBuild"
if [[ $home_dir == / || -L $base || ( -e $base && ! -d $base ) ]]; then
    printf 'Unexpected build directory: %s\n' "$base" >&2
    exit 1
fi

roots=("$base/macOS" "$base/iOS")
for path in "${roots[@]}"; do
    if [[ -L $path || ( -e $path && ! -d $path ) ]]; then
        printf 'Unexpected BuildRoot: %s\n' "$path" >&2
        exit 1
    fi
    if [[ -d $path && $(cd -P -- "$path" && pwd -P) != "$path" ]]; then
        printf 'Unexpected resolved BuildRoot: %s\n' "$path" >&2
        exit 1
    fi
done

for path in "${roots[@]}"; do
    if [[ ! -d $path ]]; then
        printf 'Missing: %s\n' "$path"
    elif [[ $# -eq 1 ]]; then
        rm -rf -- "$path"
        printf 'Removed: %s\n' "$path"
    else
        printf 'Preview: %s\n' "$path"
    fi
done
