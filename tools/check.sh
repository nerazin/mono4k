#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The build checks, from the repo's root: sh tools/check.sh
#  1. warnings: the host (and the host of eight tracks, M2K_TRACKS=8) and the reference renderer with clang -Wall
#     -Wextra, and with GCC -Wall -Wextra when a GCC is installed (its -Wstringop-overflow and -Warray-bounds see more
#     than clang's); none allowed
#  2. the device rules: the core built for a 32-bit soft-float target (armv7m) calls no float helper and no 64-bit
#     division (__aeabi_ldivmod / __aeabi_uldivmod, __divdi3 ...); its section sizes are printed
#  3. sanitizers: the self-test, the FM-1's store and link (host/m2k_link_test.c, with the browser's store for it and
#     its store read back in the browser), the FM-1's flash driver on a simulated chip (host/fm1_flash_test.c: both
#     flash parts, slow and overrunning ones, the store through it, and updates through MONO2K to the local
#     MONO4K build when available), the FM-1's update screen (host/upd_screen_draw.c: the app's and the update loader's), every screen (and the text audit: on the tour's frames and a sweep of every
#     page, machine and knob value, no two texts touch and none is cut), every bank A track, every reference spec and
#     the power test's loop under ASan + UBSan; any report fails the run
#     Compare the unrolled FM-1 USB audio path against scalar convolution at all 160 phases.
#  3b. eight tracks: the host of eight's self-test, screens and text sweep under the sanitizers; its renders of bank A,
#     DENSE and a pattern of six (--render-hash) the same as the six-track host's
#  3c. the Move's GRIT and PS1-era reverb (M2K_SPU, host/m2k_spu_test.c): its self-test with no warning and under ASan +
#     UBSan
#  4. the pattern format's conversions mutated (tools/ref/mutate_formats.py): the self-test catches every mutant of
#     fm_v9 and sid_v10 but the equivalent one
#  5. the wave banks (tools/wave_check.py); the bus's controls, every value as recorded and every old value as it
#     sounded once converted (tools/bus_curves.py)
#  6. the FM-1's CPU guard (1.11): the guard bench (host/m2k_guard_bench.c: the FM-1's ring, interrupt and main loop
#     against load traces, 1.7's rule beside it), with no warning and under ASan + UBSan; and its mutants
#     (tools/guard_mutants.py: each caught by the bench or the self-test's GUARD, made in copies, nothing in place)
#  6b. MONO4K: the Monomachine's own machines (firmware/src/m2k_mm.c): their tables as tools/gen_mm.c writes them, each
#     machine's output the mono-*-clap core's bit for bit (host/m2k_mm_test.c), plain and under ASan + UBSan
#  7. PERFORM latched (1.11): FX's latch across pages, the effects latched, a repeat's exact lap mutated
#     (tools/perform_mutants.py: each caught by the self-test, made in copies)
set -u
B=build/check
mkdir -p "$B"
FAIL=0
W="-Wall -Wextra -Wno-unused-function -Wno-unused-parameter"
I="-Ifirmware/src -Ifirmware/gen"

echo "== warnings"
for cc in clang $(ls /opt/homebrew/bin/gcc-[0-9]* /usr/local/bin/gcc-[0-9]* 2>/dev/null) ${GCC:-}; do
    case "$($cc --version 2>/dev/null | head -1)" in *clang*) [ "$cc" = clang ] || continue ;; esac
    for src in host/m2k_host.c host/m2k_ref.c host/m2k_link_test.c host/fm1_flash_test.c host/upd_screen_draw.c; do
        if ! out=$($cc -O2 $W $I -o "$B/$(basename "$src" .c)" "$src" -lm 2>&1); then
            echo "  $cc $src: DOES NOT BUILD"; printf "%s\n" "$out" | grep "error:" | head -5; FAIL=1; continue
        fi
        n=$(printf "%s" "$out" | grep -c "warning:")
        echo "  $cc $src: $n warnings"
        [ "$n" -eq 0 ] || { printf "%s\n" "$out"; FAIL=1; }
    done
    if ! out=$($cc -O2 $W -DM2K_TRACKS=8 -DM2K_SPU $I -o "$B/m2k_host8" host/m2k_host.c -lm 2>&1); then   # (eight tracks: the Move's)
        echo "  $cc host/m2k_host.c, eight tracks: DOES NOT BUILD"; printf "%s\n" "$out" | grep "error:" | head -5; FAIL=1; continue
    fi
    n=$(printf "%s" "$out" | grep -c "warning:")
    echo "  $cc host/m2k_host.c, eight tracks: $n warnings"
    [ "$n" -eq 0 ] || { printf "%s\n" "$out"; FAIL=1; }
done
ls /opt/homebrew/bin/gcc-[0-9]* /usr/local/bin/gcc-[0-9]* >/dev/null 2>&1 || [ -n "${GCC:-}" ] ||
    echo "  GCC: SKIPPED (none installed; GCC=path to use one)"

echo "== device rules (armv7m, soft float)"
if clang --target=armv7m-none-eabi -mfloat-abi=soft -ffreestanding -O2 $W $I -c firmware/src/m2k_core.c -o "$B/core_arm.o"; then
    bad=$(nm -u "$B/core_arm.o" | grep -E "__aeabi_(l|ul)divmod|__(u)?(div|mod)di3|__aeabi_[fd](add|sub|mul|div|cmp|2|cmpeq|cmplt)|__aeabi_[iul]2[fd]|__(add|sub|mul|div)[sd]f3|__float|__fix")
    if [ -n "$bad" ]; then echo "  calls a float helper or 64-bit division:"; echo "$bad"; FAIL=1; else echo "  no float helper, no 64-bit division"; fi
    flash=0; ram=0
    for row in $(objdump -h "$B/core_arm.o" | awk '$1 ~ /^[0-9]+$/ && NF >= 3 {print $2 ":" $3}'); do
        name=${row%%:*}; sz=$((0x${row##*:}))
        case "$name" in .text|.rodata*|.data|.ARM.exidx) flash=$((flash + sz)) ;; esac
        case "$name" in .data|.bss) ram=$((ram + sz)) ;; esac
    done
    echo "  flash (code, tables, waves): $((flash / 1024)) KB; RAM (static, POOL included): $((ram / 1024)) KB"
else
    FAIL=1
fi
# MONO4K: the same with the FM-1's own settings (tools/fm1/build.py's CORE). The pool and the static RAM against
# app.ld's (including the platform's share from the JieLi map), and the code and tables against MONO2K 1.13's on this stand-in
# (659938 B here; its image is 555604 B on the FM-1, of a slot of 581564: 25960 B free). The tables' bytes are the
# device's too; the code's are another compiler's, so the flash figure is an estimate
if clang --target=armv7m-none-eabi -mfloat-abi=soft -ffreestanding -O2 -w -DM2K_FW=1 -DM2K_PATTERNS=64 -DM2K_PAT_SLOTS=2 \
    -DM2K_PROJECTS=1 -DM2K_IMG_DATA=47104 -DM2K_MUL_OUT=1 $I -c firmware/src/m2k_core.c -o "$B/core_fw.o"; then
    fl=0; pool=0; bss=0; low=0; high=0
    for row in $(objdump -h "$B/core_fw.o" | awk '$1 ~ /^[0-9]+$/ && NF >= 3 {print $2 ":" $3}'); do
        name=${row%%:*}; sz=$((0x${row##*:}))
        case "$name" in .text|.rodata*|.data) fl=$((fl + sz)) ;; esac
        case "$name" in .pool) pool=$sz ;; .bss) bss=$sz ;; .low_buf) low=$sz ;; .high_buf) high=$sz ;; esac
    done
    # LCD canvas, alignment and CPU1 stacks; platform BSS and .data; boot records. The JieLi link checks RAM code separately.
    # The NOR sector buffer has its own 4 KiB region, outside the main BSS.
    pool=$(( (pool + 8640 + 31) / 32 * 32 + 8192 )); bss=$((bss + 23056 + 128))
    high=$((high + 76))
    echo "  FM-1 estimate: pool $pool/319232, RAM $bss/91136, low $low/32256, high $high/15696 B; code and tables $((fl - 659938)) B vs MONO2K 1.13"
    [ "$pool" -le 319232 ] && [ "$bss" -le 91136 ] && [ "$low" -le 32256 ] && [ "$high" -le 15696 ] ||
        { echo "  the pool or the static RAM is over"; FAIL=1; }
    [ $((fl - 659938)) -le 25960 ] ||
        { echo "  THE IMAGE WILL NOT FIT THE FM-1'S SLOT: about $((fl - 659938 - 25960)) B over (25960 B were free)"; FAIL=1; }
else
    FAIL=1
fi

echo "== sanitizers"
SAN="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
rm -f "$B/m2k_host_san" "$B/m2k_ref_san" "$B/m2k_link_san" "$B/fm1_flash_san" "$B/upd_screen_san"   # (a build that fails runs nothing old)
clang $SAN -w $I -o "$B/m2k_host_san" host/m2k_host.c -lm && clang $SAN -w $I -o "$B/m2k_ref_san" host/m2k_ref.c -lm &&
    clang $SAN -w $I -o "$B/m2k_link_san" host/m2k_link_test.c && clang $SAN -w $I -o "$B/fm1_flash_san" host/fm1_flash_test.c &&
    clang $SAN -w $I -o "$B/upd_screen_san" host/upd_screen_draw.c ||
    FAIL=1
git show v1.9.1:web/firmware/mono2k.fwsc > "$B/old.fwsc" 2>/dev/null || rm -f "$B/old.fwsc"
mkdir -p "$B/screens" "$B/pitch" "$B/ref" "$B/link" "$B/upd"
{
    "$B/m2k_host_san" --selftest
    "$B/m2k_host_san" --web-store "$B/link/web16.bin" && "$B/m2k_link_san" "$B/link/web16.bin" "$B/link/fm1.bin" &&
        "$B/m2k_host_san" --fm1-store "$B/link/fm1.bin" || echo "LINK FAILED"
    if [ -f "$B/old.fwsc" ]; then
        "$B/fm1_flash_san" "$B/old.fwsc" web/firmware/mono2k.fwsc || echo "FLASH TEST FAILED"
    fi
    if [ -f build/fm1/mono4k.fwsc ]; then
        "$B/fm1_flash_san" web/firmware/mono2k.fwsc build/fm1/mono4k.fwsc || echo "FLASH TEST FAILED"
    elif [ ! -f "$B/old.fwsc" ]; then
        "$B/fm1_flash_san" || echo "FLASH TEST FAILED"
    fi
    "$B/upd_screen_san" "$B/upd" && echo "update screen drawn: $B/upd" || echo "UPDATE SCREEN FAILED"

    "$B/m2k_host_san" "$B/screens"
    "$B/m2k_host_san" --text-sweep
    "$B/m2k_host_san" "$B/pitch" --pitch
    for f in tools/ref/*.spec; do "$B/m2k_ref_san" "$B/ref" < "$f" > /dev/null; done
    "$B/m2k_ref_san" "$B/ref" --loop 88 < tools/ref/power.loop > /dev/null
} > "$B/san.log" 2>&1
h1=$("$B/m2k_host_san" --bank-hash 2>/dev/null); h2=$(grep "bank hash" "$B/san.log" | head -1)
[ -n "$h1" ] && [ "$h1" = "$h2" ] || echo "LINK FAILED: bank A through the cache ($h2) is not the browser's ($h1)" >> "$B/san.log"
rep=$(grep -E "runtime error|ERROR: AddressSanitizer|SELFTEST FAILED|LINK FAILED|FLASH TEST FAILED|UPDATE SCREEN FAILED|^FAIL|^TEXT " "$B/san.log" | sort | uniq -c)
if [ -n "$rep" ]; then echo "$rep"; FAIL=1; else echo "  self-test, the FM-1 link, the flash on both chips, the update screen, screens and their text, bank A, $(ls tools/ref/*.spec | wc -l | tr -d ' ') specs, the power loop: clean"; fi

echo "== MIDI, transport and lock editing"
for defs in "" "-DM2K_TRACKS=8 -DM2K_SPU"; do
    clang $SAN -fno-sanitize-recover=all $W -Werror $I $defs host/m2k_transport_test.c -o "$B/transport" &&
        "$B/transport" || FAIL=1
done

echo "== FM-1 TRS clock timing"
clang $SAN -fno-sanitize-recover=all $W -Werror $I -Ifirmware/fm1/hal host/m2k_trs_clock_test.c -o "$B/trs_clock" &&
    "$B/trs_clock" || FAIL=1

echo "== browser storage, machine audition and Patch Editor"
"$B/m2k_host" --web-dense "$B/link/dense.bin" &&
    node host/m2k_web_test.cjs "$B/link/dense.bin" || FAIL=1

echo "== measurement tools in a fresh checkout"
.venv/bin/python tools/test_clean_build.py || FAIL=1

echo "== FM-1 USB audio at 48 kHz"
# The register header assumes a 32-bit target. Only the audio ring producer runs here.
clang $SAN -fno-sanitize-recover=all $W -Werror -Wno-int-to-pointer-cast -o "$B/fm1_uac_san" host/fm1_uac_test.c &&
    "$B/fm1_uac_san" || FAIL=1

echo "== eight tracks (M2K_TRACKS=8, the Move's build)"
# its self-test (format 21 both ways: the build of six reads its bytes, FMT21; both pack a pattern of six alike), every
# screen's text and a sweep with T8 in view, under ASan + UBSan; bank A, DENSE and a pattern of six from their start
# render as the build of six's, sample for sample (T7 and T8 silent beside them)
rm -f "$B/m2k_host8_san"
clang $SAN -w -DM2K_TRACKS=8 -DM2K_SPU $I -o "$B/m2k_host8_san" host/m2k_host.c -lm || FAIL=1
mkdir -p "$B/screens8"
{
    "$B/m2k_host8_san" --selftest
    "$B/m2k_host8_san" "$B/screens8"
    "$B/m2k_host8_san" --text-sweep
} > "$B/san8.log" 2>&1
rep=$(grep -E "runtime error|ERROR: AddressSanitizer|SELFTEST FAILED|^FAIL|^TEXT " "$B/san8.log" | sort | uniq -c)
r6=$("$B/m2k_host" --render-hash 20 2>&1); r8=$("$B/m2k_host8" --render-hash 20 2>&1)
if [ -n "$rep" ]; then echo "$rep"; FAIL=1;
elif [ -z "$r6" ] || [ "$r6" != "$r8" ]; then echo "  the renders differ from six tracks':"; printf "%s\n%s\n" "$r6" "$r8"; FAIL=1;
else echo "  self-test, screens and their text: clean; bank A, DENSE, a pattern of six: 20 s each as six tracks render them"; fi

echo "== the Move's GRIT and PS1-era reverb (M2K_SPU)"
# host/m2k_spu_test.c: the codec, the reverbs, the tempo lock and the bus as wired, with no warning, then under ASan + UBSan
rm -f "$B/m2k_spu_test" "$B/m2k_spu_test_san"
if out=$(clang -O2 $W -DM2K_TRACKS=8 -DM2K_SPU $I -o "$B/m2k_spu_test" host/m2k_spu_test.c -lm 2>&1); then
    n=$(printf "%s" "$out" | grep -c "warning:")
    [ "$n" -eq 0 ] || { printf "%s\n" "$out"; FAIL=1; }
    "$B/m2k_spu_test" > "$B/spu.log" 2>&1 && tail -1 "$B/spu.log" | sed 's/^/  /' || { grep -E "^FAIL" "$B/spu.log"; FAIL=1; }
else
    echo "  host/m2k_spu_test.c: DOES NOT BUILD"; printf "%s\n" "$out" | grep "error:" | head -5; FAIL=1
fi
clang $SAN -w -DM2K_TRACKS=8 -DM2K_SPU $I -o "$B/m2k_spu_test_san" host/m2k_spu_test.c -lm &&
    "$B/m2k_spu_test_san" > "$B/spu_san.log" 2>&1 || FAIL=1
rep=$(grep -E "runtime error|ERROR: AddressSanitizer|^FAIL|SPU TEST FAILED" "$B/spu_san.log" | sort | uniq -c)
if [ -n "$rep" ]; then echo "$rep"; FAIL=1; else echo "  the same under ASan + UBSan: clean"; fi

echo "== the format's conversions, mutated"
.venv/bin/python tools/ref/mutate_formats.py > "$B/mutate.log" 2>&1 && tail -1 "$B/mutate.log" | sed 's/^/  /' || { grep -E "SURVIVED|MISSING|unmutated" "$B/mutate.log"; FAIL=1; }

echo "== the wave banks"
.venv/bin/python tools/wave_check.py > "$B/waves.log" 2>&1 && tail -1 "$B/waves.log" | sed 's/^/  /' || { cat "$B/waves.log"; FAIL=1; }

echo "== the bus's controls"
.venv/bin/python tools/bus_curves.py > "$B/bus.log" 2>&1 && tail -1 "$B/bus.log" | sed 's/^/  /' || { cat "$B/bus.log"; FAIL=1; }

echo "== the Monomachine's own machines (firmware/src/m2k_mm.c)"
# their tables are the generator's; each machine's output over a random stimulus is the mono-*-clap core's (GOLD)
clang -O2 -o "$B/gen_mm" tools/gen_mm.c -lm && "$B/gen_mm" | cmp -s - firmware/gen/m2k_mm_tables.h ||
    { echo "  firmware/gen/m2k_mm_tables.h is not what tools/gen_mm.c writes"; FAIL=1; }
if out=$(clang -O2 $W $I -o "$B/m2k_mm_test" host/m2k_mm_test.c 2>&1) && [ "$(printf "%s" "$out" | grep -c "warning:")" -eq 0 ]; then
    "$B/m2k_mm_test" || FAIL=1
else
    printf "%s\n" "$out"; FAIL=1
fi
clang $SAN -w $I -o "$B/m2k_mm_test_san" host/m2k_mm_test.c && "$B/m2k_mm_test_san" > "$B/mm_san.log" 2>&1 || FAIL=1
rep=$(grep -E "runtime error|ERROR: AddressSanitizer|DIFFERS|WRONG" "$B/mm_san.log" | sort | uniq -c)
if [ -n "$rep" ]; then echo "$rep"; FAIL=1; else echo "  the same under ASan + UBSan: clean"; fi

echo "== MONO4K filter, EQ, DIST and filter envelope"
if out=$(clang -O2 $W $I -DM2K_MUL_OUT -o "$B/filter_test" host/m2k_filter_test.c 2>&1) && [ -z "$out" ]; then
    "$B/filter_test" || FAIL=1
else
    printf "%s\n" "$out"; FAIL=1
fi
clang $SAN -fno-sanitize-recover=all $I -o "$B/filter_san" host/m2k_filter_test.c && "$B/filter_san" || FAIL=1

echo "== CLIP (legacy SOFT, signed HARD, ordered MM and the FM-1 setting)"
clang -O2 $W -Werror $I -DM2K_MUL_OUT -o "$B/m2k_amp_srr_test" host/m2k_amp_srr_test.c &&
    "$B/m2k_amp_srr_test" || FAIL=1
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_amp_srr_san" host/m2k_amp_srr_test.c &&
    "$B/m2k_amp_srr_san" || FAIL=1
clang -O2 $W -Werror $I -DM2K_MUL_OUT -DCLIP_EXHAUSTIVE -o "$B/m2k_clip_test" host/m2k_clip_test.c -lm &&
    "$B/m2k_clip_test" || FAIL=1
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_clip_san" host/m2k_clip_test.c -lm &&
    "$B/m2k_clip_san" || FAIL=1

echo "== high-polyphony arithmetic and SID quality"
clang -O2 $W -Werror $I -DM2K_MUL_OUT -o "$B/m2k_perf_test" host/m2k_perf_test.c -lm &&
    "$B/m2k_perf_test" || FAIL=1
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_perf_san" host/m2k_perf_test.c -lm &&
    "$B/m2k_perf_san" || FAIL=1

echo "== delay, MOD and WOW history against 0.2.0"
clang -O2 $W -Werror $I -DM2K_MUL_OUT -o "$B/m2k_history_test" host/m2k_history_test.c &&
    "$B/m2k_history_test" || FAIL=1
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_history_san" host/m2k_history_test.c &&
    "$B/m2k_history_san" || FAIL=1

echo "== live edits, changing render sizes and MIDI"
clang -O2 $W -Werror $I -DM2K_MUL_OUT -o "$B/m2k_playback_test" host/m2k_playback_test.c &&
    "$B/m2k_playback_test" || FAIL=1
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_playback_san" host/m2k_playback_test.c &&
    "$B/m2k_playback_san" || FAIL=1

echo "== six tracks, PCM, state and MIDI across worker completion orders"
clang -O2 $W -Werror $I -DM2K_MUL_OUT -DSIX_THREADS -DSIX_EXHAUSTIVE -pthread -o "$B/m2k_six_test" host/m2k_six_test.c &&
    "$B/m2k_six_test" || FAIL=1
for opt in SIX_SWITCH SIX_CLIP=CLIP_SOFT SIX_CLIP=CLIP_HARD; do
    clang -O2 $W -Werror $I -DM2K_MUL_OUT -DSIX_THREADS -D"$opt" -pthread -o "$B/m2k_six_mode" host/m2k_six_test.c &&
        "$B/m2k_six_mode" || FAIL=1
done
clang $SAN -fno-sanitize-recover=all $I -o "$B/m2k_six_san" host/m2k_six_test.c &&
    "$B/m2k_six_san" || FAIL=1
clang -O2 $W -Werror $I -DM2K_TRACKS=8 -DM2K_SPU -o "$B/m2k_six8" host/m2k_six_test.c &&
    "$B/m2k_six8" || FAIL=1

echo "== the CPU guard"
rm -f "$B/m2k_guard_bench" "$B/m2k_guard_bench_san"
if out=$(clang -O2 $W $I -Ifirmware/fm1 -o "$B/m2k_guard_bench" host/m2k_guard_bench.c 2>&1); then
    n=$(printf "%s" "$out" | grep -c "warning:")
    [ "$n" -eq 0 ] || { printf "%s\n" "$out"; FAIL=1; }
    "$B/m2k_guard_bench" > "$B/guard.log" 2>&1 && tail -1 "$B/guard.log" | sed 's/^/  /' || { grep -E "FAIL" "$B/guard.log"; FAIL=1; }
else
    echo "  host/m2k_guard_bench.c: DOES NOT BUILD"; printf "%s\n" "$out" | grep "error:" | head -5; FAIL=1
fi
clang $SAN -w $I -Ifirmware/fm1 -o "$B/m2k_guard_bench_san" host/m2k_guard_bench.c &&
    "$B/m2k_guard_bench_san" > "$B/guard_san.log" 2>&1 || FAIL=1
rep=$(grep -E "runtime error|ERROR: AddressSanitizer|FAIL" "$B/guard_san.log" | sort | uniq -c)
if [ -n "$rep" ]; then echo "$rep"; FAIL=1; else echo "  the bench under ASan + UBSan: clean"; fi
.venv/bin/python tools/guard_mutants.py > "$B/guard_mut.log" 2>&1 && tail -1 "$B/guard_mut.log" | sed 's/^/  /' || { grep -E "SURVIVED|MISSING|BUILD" "$B/guard_mut.log"; FAIL=1; }

echo "== PERFORM latched"
.venv/bin/python tools/perform_mutants.py > "$B/perform_mut.log" 2>&1 && tail -1 "$B/perform_mut.log" | sed 's/^/  /' || { grep -E "SURVIVED|MISSING|BUILD" "$B/perform_mut.log"; FAIL=1; }

[ "$FAIL" -eq 0 ] && echo "check: passed" || echo "check: FAILED"
exit "$FAIL"
