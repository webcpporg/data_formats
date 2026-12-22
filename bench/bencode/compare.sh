#!/usr/bin/env bash
# Copyright (c) 2026 WebCpp.org
#
# Distributed under the Boost Software License, Version 1.0. (See
# accompanying file LICENSE_1_0.txt or copy at
# https://www.boost.org/LICENSE_1_0.txt)

# Build the native benchmark of several Bencode source trees with identical
# release flags, then run them one at a time in rotating order.
# Usage: compare.sh OUT LABEL=SOURCE [LABEL=SOURCE ...]
# SOURCE is a reference source directory with include/ and bench/.
# The first label is the baseline of compare.py.
set -euo pipefail
: "${BOOST:?Set BOOST to the extracted Boost 1.93.0 release}"
: "${WEBCPP:?Set WEBCPP to the WebCPP superproject}"
: "${WIRE:?Set WIRE to the Wire source directory with include/}"
: "${RUNS:=5}"
: "${IDLE_LOAD:=4}"
: "${IDLE_WAIT:=600}"
out=${1:?Pass a new output directory}
shift
(($# > 0)) || { echo "Pass at least one LABEL=SOURCE" >&2; exit 2; }
mkdir "$out"
out=$(cd "$out" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
if [[ -z ${CXX:-} ]]; then
    if command -v xcrun >/dev/null; then CXX="xcrun clang++"; else CXX=c++; fi
fi
grep -q '^#define BOOST_VERSION 109300$' "$BOOST/boost/version.hpp"
if [[ $(uname -s) == Darwin ]]; then strip=(-Wl,-dead_strip); else strip=(-Wl,--gc-sections); fi
flags=(-std=c++23 -O3 -DNDEBUG -ffunction-sections -fdata-sections "${strip[@]}"
       -I"$WEBCPP/libs/config/include" -I"$WEBCPP/libs/codecs/include"
       -I"$WEBCPP/libs/secure/include" -I"$WIRE/include" -isystem "$BOOST")
labels=()
arguments=()
{
    $CXX --version
    uname -srm
    if [[ $(uname -s) == Darwin ]]; then
        sysctl -n machdep.cpu.brand_string hw.ncpu hw.perflevel0.physicalcpu hw.perflevel1.physicalcpu || true
    fi
    printf 'Boost 1.93.0\nFlags'
    printf ' %q' "${flags[@]}"
    printf '\nRuns %s, idle load below %s\n' "$RUNS" "$IDLE_LOAD"
    shasum -a 256 "$here/compare.sh" "$here/compare.py"
} >"$out/environment.txt"
for spec in "$@"; do
    label=${spec%%=*}
    source=$(cd "${spec#*=}" && pwd)
    labels+=("$label")
    bench="$source/bench"
    if [[ -f "$bench/bencode/native.cpp" ]]; then
        bench="$bench/bencode"
        arguments+=("--run")
    else
        arguments+=("")
    fi
    mkdir "$out/$label"
    {
        printf '%s %s\n' "$label" "$source"
        (cd "$bench" && shasum -a 256 native.cpp cases.hpp heap.cpp)
        if [[ -f "$source/bench/samples.hpp" ]]; then
            shasum -a 256 "$source/bench/samples.hpp"
        fi
        find "$source/include" -name '*.hpp' -print0 | sort -z | xargs -0 shasum -a 256
    } >>"$out/environment.txt"
    $CXX "${flags[@]}" -I"$source/include" "$bench/native.cpp" -o "$out/$label/native"
    $CXX "${flags[@]}" -I"$source/include" -DCOUNT_HEAP "$bench/native.cpp" \
        "$bench/heap.cpp" -o "$out/$label/heap"
    "$out/$label/native" --check
    "$out/$label/heap" --check

done
load() { sysctl -n vm.loadavg 2>/dev/null | awk '{print $2}' || cut -d' ' -f1 /proc/loadavg; }
run_program() {
    local executable=$1 index=$2
    if [[ -n ${arguments[index]} ]]; then
        "$executable" "${arguments[index]}"
    else
        "$executable"
    fi
}
echo "round,label,load_before,load_after,seconds" >"$out/runs.csv"
for ((round = 1; round <= RUNS; ++round)); do
    for ((i = 0; i < ${#labels[@]}; ++i)); do
        index=$(((i + round - 1) % ${#labels[@]}))
        label=${labels[index]}
        waited=0
        while awk -v l="$(load)" -v t="$IDLE_LOAD" 'BEGIN { exit !(l >= t) }' &&
            ((waited < IDLE_WAIT)); do
            sleep 10
            waited=$((waited + 10))
        done
        before=$(load)
        awk -v l="$before" -v t="$IDLE_LOAD" 'BEGIN { exit !(l < t) }' ||
            { echo "Host remained busy" >&2; exit 1; }
        if ((round == 1)); then
            run_program "$out/$label/heap" "$index" >"$out/$label/allocations.csv"
        fi
        start=$(date +%s)
        run_program "$out/$label/native" "$index" >"$out/$label/timing-$round.csv"
        after=$(load)
        echo "$round,$label,$before,$after,$(($(date +%s) - start))" >>"$out/runs.csv"
        awk -v l="$after" -v t="$IDLE_LOAD" 'BEGIN { exit !(l < t) }' ||
            { echo "Host became busy" >&2; exit 1; }
    done
done
python3 -B "$here/compare.py" "$out" "${labels[@]}"
