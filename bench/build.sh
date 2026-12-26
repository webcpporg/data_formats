#!/usr/bin/env bash
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

# Build a single format without B2, including the optional Bencode peer.
set -euo pipefail
: "${BOOST:?Set BOOST to the extracted Boost 1.93.0 release}"
: "${WEBCPP:?Set WEBCPP to the WebCPP superproject}"
: "${WIRE:=$WEBCPP/libs/wire}"
: "${CXX:=clang++}"
name=$1
out=${2:?Pass a new output directory}
mode=${3:---check}
case "$name" in bencode|bson|cbor|csv|message_pack|ubjson) ;; *) exit 2 ;; esac
case "$mode" in run|--check) ;; *) echo "Expected run or --check" >&2; exit 2 ;; esac
read -r -a cxx <<< "$CXX"
grep -q '^#define BOOST_VERSION 109300$' "$BOOST/boost/version.hpp"
mkdir "$out"
out=$(cd "$out" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
wire_include=$WIRE/include
if [[ -d "$WIRE/webcpp" ]]; then wire_include=$WIRE; fi
export WIRE
flags=(-std=c++23 -O3 -DNDEBUG -I"$here/../include" -I"$wire_include"
       -I"$WEBCPP/libs/config/include" -I"$WEBCPP/libs/codecs/include"
       -I"$WEBCPP/libs/secure/include" -isystem "$BOOST")
# Bash 3.2 with nounset requires guarded expansion of empty arrays.
objects=()
peer=none
if [[ "$name" == bencode ]]; then
    flags+=(-ffunction-sections -fdata-sections)
    if [[ -n ${LIBTORRENT:-} ]]; then
        peer=$(git -C "$LIBTORRENT" rev-parse HEAD)
        [[ $peer == 87b77c039e98200e0e7625ddc5bdc55b44c7f2c1 ]] ||
            { echo "Expected libtorrent v2.1.3" >&2; exit 2; }
        flags+=(-DBENCH_LIBTORRENT -DTORRENT_USE_RTC=0 -I"$LIBTORRENT/include")
        for src in bdecode entry error_code; do
            "${cxx[@]}" "${flags[@]}" -c "$LIBTORRENT/src/$src.cpp" -o "$out/$src.o"
            objects+=("$out/$src.o")
        done
    fi
    if [[ $(uname -s) == Darwin ]]; then flags+=("-Wl,-dead_strip"); else flags+=("-Wl,--gc-sections"); fi
elif [[ "$name" == csv ]]; then
    for src in "$BOOST"/libs/charconv/src/*.cpp; do
        obj="$out/$(basename "$src" .cpp).o"
        "${cxx[@]}" "${flags[@]}" -DBOOST_CHARCONV_SOURCE -c "$src" -o "$obj"
        objects+=("$obj")
    done
fi
compiler=$("${cxx[@]}" --version)
{
    printf '%s\n' "$compiler"
    uname -srm
    if [[ $(uname -s) == Darwin ]]; then
        printf 'Model name: %s\n' "$(sysctl -n machdep.cpu.brand_string)"
    elif command -v lscpu >/dev/null; then
        LC_ALL=C lscpu | grep -E '^(Model name|CPU\(s\)|Architecture):'
    fi
    printf 'Boost 1.93.0\nlibtorrent %s\nFlags' "$peer"
    printf ' %q' "${flags[@]}"
    printf '\n'
} > "$out/environment.txt"
"${cxx[@]}" "${flags[@]}" "$here/$name/native.cpp" ${objects[@]+"${objects[@]}"} -o "$out/${name}_bench"
"${cxx[@]}" "${flags[@]}" -DCOUNT_HEAP "$here/$name/native.cpp" "$here/bencode/heap.cpp" \
    ${objects[@]+"${objects[@]}"} -o "$out/${name}_heap"
options=("--compiler=$compiler" "--flags=${flags[*]}")
if [[ "$mode" == run ]]; then options+=(--measure); fi
python3 -B "$here/collect.py" "$out/results" --bin "$out" --formats "$name" --webcpp "$WEBCPP" \
    "${options[@]}"
cp "$out/environment.txt" "$out/results/$name/"
if [[ "$name" == bencode && "$mode" == run ]]; then
    python3 -B "$here/bencode/tables.py" "$out/results/bencode"
fi
