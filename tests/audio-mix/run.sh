#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if command -v javac >/dev/null 2>&1; then
  compiler=(javac)
else
  compiler=(java -m jdk.compiler/com.sun.tools.javac.Main)
fi
"${compiler[@]}" -d "$work" app/src/main/java/io/github/zensu357/camswap/utils/PcmMixer.java tests/audio-mix/PcmMixerTest.java
java -cp "$work" io.github.zensu357.camswap.utils.PcmMixerTest
c++ -std=c++17 -Wall -Wextra -Werror -Iapp/src/main/cpp tests/audio-mix/audio_mix_test.cpp -o "$work/mix-test"
"$work/mix-test"
