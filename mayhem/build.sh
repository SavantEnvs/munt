#!/usr/bin/env bash
#
# mayhem/build.sh — build munt's libmt32emu (sanitized) + 3 fuzz harnesses, and the upstream
# doctest unit-test runner (normal flags) that mayhem/test.sh runs.
# Runs in the commit image as `mayhem` in /mayhem; re-runnable and offline (deps come from apt).
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"
TEST_BUILD="$SRC/mayhem/build-test"
GLIB_CFLAGS="$(pkg-config --cflags glib-2.0)"
GLIB_LIBS="$(pkg-config --libs glib-2.0)"

# build_variant <build dir> <extra compile flags> <link driver> <binary suffix>
# Builds libmt32emu (static, only the mt32emu subproject: the top level also pulls Qt) and the
# bundled libsmf with $SANITIZER_FLAGS, then links the three harnesses. Run twice: once with
# SanCov (-fsanitize=fuzzer-no-link) + libFuzzer, once plain + the standalone run-once driver
# (so the reproducer also links with an empty SANITIZER_FLAGS). No CMAKE_BUILD_TYPE, so NDEBUG
# stays off (asserts kept).
build_variant() {
  local dir="$1" extra="$2" driver="$3" suffix="$4"
  local flags="-O1 $SANITIZER_FLAGS $extra $DEBUG_FLAGS"
  cmake -S "$SRC/mt32emu" -B "$dir" \
    -Dlibmt32emu_SHARED=OFF -DBUILD_TESTING=OFF \
    -DCMAKE_INSTALL_PREFIX="$dir/inst" \
    -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags"
  cmake --build "$dir" -j"$MAYHEM_JOBS"
  cmake --install "$dir" >/dev/null
  local inc="$dir/inst/include" lib
  lib="$(find "$dir/inst" -name libmt32emu.a | head -1)"

  # bundled libsmf (mt32emu_smf2wav/libsmf), against apt GLib
  mkdir -p "$dir/smf"
  printf '#define PACKAGE_VERSION "1.3"\n' > "$dir/smf/config.h"
  local smf_objs=() f
  for f in smf smf_decode smf_load smf_save smf_tempo; do
    $CC $flags -DG_LOG_DOMAIN='"libsmf"' -I"$dir/smf" $GLIB_CFLAGS \
      -c "$SRC/mt32emu_smf2wav/libsmf/src/$f.c" -o "$dir/smf/$f.o"
    smf_objs+=("$dir/smf/$f.o")
  done

  $CXX $flags -c "$SRC/mayhem/lsan_off.cc" -o "$dir/lsan_off.o"
  local h
  for h in fuzz_synth_stream fuzz_rom_data; do
    $CXX $flags -I"$inc" -c "$SRC/mayhem/harnesses/$h.cpp" -o "$dir/$h.o"
    $CXX $flags $driver "$dir/$h.o" "$dir/lsan_off.o" "$lib" -o "$SRC/$h$suffix"
  done
  $CC $flags -I"$SRC/mt32emu_smf2wav/libsmf/src" $GLIB_CFLAGS \
    -c "$SRC/mayhem/harnesses/fuzz_smf_load.c" -o "$dir/fuzz_smf_load.o"
  $CXX $flags $driver "$dir/fuzz_smf_load.o" "${smf_objs[@]}" "$dir/lsan_off.o" \
    $GLIB_LIBS -lm -o "$SRC/fuzz_smf_load$suffix"
}

mkdir -p "$SRC/mayhem/build-repro"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$SRC/mayhem/build-repro/standalone_main.o"
build_variant "$SRC/mayhem/build-fuzz" "-fsanitize=fuzzer-no-link" "$LIB_FUZZING_ENGINE" ""
build_variant "$SRC/mayhem/build-repro" "" "$SRC/mayhem/build-repro/standalone_main.o" "-standalone"

# 4) upstream unit tests (doctest), NORMAL flags, separate tree.
env -u CFLAGS -u CXXFLAGS -u LDFLAGS cmake -S "$SRC/mt32emu" -B "$TEST_BUILD" \
  -DCMAKE_BUILD_TYPE=Release -Dlibmt32emu_SHARED=OFF -DBUILD_TESTING=ON \
  -DCMAKE_C_FLAGS="$COVERAGE_FLAGS" -DCMAKE_CXX_FLAGS="$COVERAGE_FLAGS"
cmake --build "$TEST_BUILD" -j"$MAYHEM_JOBS" --target libmt32emu-test-runner
test -x "$TEST_BUILD/libmt32emu-test-runner"
