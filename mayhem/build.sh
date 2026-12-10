#!/usr/bin/env bash
#
# mayhem/build.sh — build distributed-llama's fuzz harnesses and its own test suite.
#
# Runs inside the commit image as `mayhem` in /mayhem. Upstream builds with a plain Makefile
# whose object rules are reused here, with CXX/CXXFLAGS overridden on the command line (the
# Makefile's own CXXFLAGS add -march=native, which would make the image host-specific).
#   1) test suite (tokenizer-test, nn-cpu-ops-test) with normal flags -> mayhem/out/tests/
#   2) the project objects again with $SANITIZER_FLAGS + $DEBUG_FLAGS + SanCov -> mayhem/out/libdllama.a
#   3) every harness in mayhem/harnesses/ twice: libFuzzer binary + -standalone reproducer
# Objects land in the repo root as *.o (gitignored upstream); outputs in mayhem/out/ (gitignored).
set -euo pipefail

[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"
OUT="$SRC/mayhem/out"
mkdir -p "$OUT/tests"

# src/http.hpp uses std::mutex without including <mutex> (and relies on other transitive
# includes); force-include the headers instead of editing upstream.
FORCE_INCLUDES="-include mutex -include atomic -include memory -include unordered_map"
# src/nn/llamafile/sgemm.cpp uses SSE intrinsics on any x86 target but includes <immintrin.h>
# only under __AVX2__; the image builds for baseline x86-64 (no -march=native), so add it.
case "$(uname -m)" in x86_64|i?86) FORCE_INCLUDES="$FORCE_INCLUDES -include immintrin.h" ;; esac

OBJS="nn-quants.o nn-core.o nn-executor.o nn-network.o llamafile-sgemm.o nn-cpu-ops.o nn-cpu.o tokenizer.o graph.o llama-graph.o qwen35-graph.o app.o http.o"

# Every phase starts from no objects: the two phases use different flags, and make only
# compares timestamps.
clean_objs() { rm -f -- *.o; }

# 1) Upstream's test suite with the project's normal flags (as upstream CI: make <test>).
#    Upstream CI builds with -march=native, and nn-cpu-ops-test asserts that llamafile_sgemm
#    takes its SIMD path, which needs AVX2+FMA+F16C on x86; pin that level (x86-64-v3) for
#    the test build instead of the host's own.
TEST_ARCH=""
case "$(uname -m)" in x86_64) TEST_ARCH="-march=x86-64-v3" ;; esac
clean_objs
make -j"$MAYHEM_JOBS" CXX="$CXX" \
    CXXFLAGS="-std=c++11 -O2 $TEST_ARCH $FORCE_INCLUDES $COVERAGE_FLAGS" LIBS="-lpthread $COVERAGE_FLAGS" \
    tokenizer-test nn-cpu-ops-test
mv -f tokenizer-test nn-cpu-ops-test "$OUT/tests/"

# 2) The project, instrumented (sanitizers + SanCov + DWARF 3).
clean_objs
# SanCov comes with -fsanitize=fuzzer-no-link; its callbacks are provided by libFuzzer or the
# sanitizer runtime. With an explicitly empty SANITIZER_FLAGS (no runtime) the standalone
# reproducers would not link, so the project is then built without SanCov.
SANCOV_FLAGS=""
[ -n "$SANITIZER_FLAGS" ] && SANCOV_FLAGS="-fsanitize=fuzzer-no-link"
FUZZ_CXXFLAGS="-std=c++11 -O1 $SANITIZER_FLAGS $DEBUG_FLAGS $SANCOV_FLAGS $FORCE_INCLUDES"
make -j"$MAYHEM_JOBS" CXX="$CXX" CXXFLAGS="$FUZZ_CXXFLAGS" $OBJS
rm -f "$OUT/libdllama.a"
ar rcs "$OUT/libdllama.a" $OBJS
clean_objs

# 3) Harnesses: libFuzzer binary and standalone reproducer each.
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"
for h in "$SRC"/mayhem/harnesses/fuzz_*.cpp; do
    name=$(basename "$h" .cpp)
    $CXX $FUZZ_CXXFLAGS -I"$SRC/src" -I"$SRC/mayhem/harnesses" -c "$h" -o "$OUT/$name.o"
    $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE \
        "$OUT/$name.o" "$OUT/libdllama.a" "$OUT/lsan_off.o" -lpthread -o "$OUT/$name"
    $CXX $SANITIZER_FLAGS $DEBUG_FLAGS \
        "$OUT/standalone_main.o" "$OUT/$name.o" "$OUT/libdllama.a" "$OUT/lsan_off.o" -lpthread \
        -o "$OUT/$name-standalone"
done
ls -l "$OUT"
