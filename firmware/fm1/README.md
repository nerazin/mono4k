# MONO4K on the M-VAVE FM-1

The FM-1 build: MONO4K's core (`firmware/src`, the same code the browser and the host run) on the open FM-1
platform. `m2k_fm1.c` is MONO2K's own glue (its pacing of the sound and the screen, the CPU guard's side, in
`m2k_pace.h`, which the host's guard bench runs too); everything else here is the platform, taken from CS-1 (which stands on
Dinghy, SLOOP and Felucca) with the few changes listed below.

## Build

```bash
.venv/bin/python tools/fm1/build.py            # build/fm1/mono4k.fwsc, identity FM-1_980
.venv/bin/python tools/fm1/build.py --diag     # build/fm1/mono4k-test.fwsc: a load meter along the screen's top
.venv/bin/python tools/fm1/build.py --release 0.3.8 # build/fm1/mono4k-0.3.8.fwsc, identity FM-1_980
```

It needs JieLi's Linux toolchain (clang 4.0.1 for pi32v2) in `~/.jieli/toolchain` (`JIELI_TOOLCHAIN`), the JieLi
AC79 SDK (`AC79NN_SDK_V1.2.1_2023-12-13`) in `~/fw-AC79_AIoT_SDK` (`AC79_SDK`; three of its files go into the
package) and, on a Mac, a container runtime that runs linux/amd64 (colima with Rosetta: `colima start --vm-type vz
--vz-rosetta`; `DOCKER_CONFIG` defaults to `~/.jieli/docker`). The development build reports MONO4K 0.0. Install a package with the site's installer
(`web/installer.html`: Connect, then a package from this computer). `tools/fm1/gen_sense.py` makes
`gen/sense_tables.h`.

Pushing a version tag such as `v0.1.0` runs the FM-1 release workflow. It fetches the pinned JieLi
toolchain and SDK, checks their hashes, builds the package, and attaches the firmware and SHA-256
file to the GitHub release. The workflow can also be run manually with an existing version tag.

The linker checks the 581,564-byte application slot, 96 KiB of static RAM, the large buffer pool and
the two scratch areas. The firmware uses one contiguous region of executable RAM. Before
`_dsp_start` the flash routines and the parked worker must run with flash unavailable. The build
rejects direct calls from this range to any other code. From `_dsp_start` onward the audio routines
run with flash readable. The entry point, ROM references, stack allocation, forbidden helpers and
long multiplies near loads are checked on the linked program, including the assembly.

## How it runs

- The stock-clock build places the filters, many oscillators, track mixer, delay and
  reverb loop in RAM. The EQ and delay compare their controls there. Changing a
  coefficient or a delay time calls the less frequent calculations in cached flash.
  `m2k_dsp.S` includes the voice, effect and mixer assembly. The portable references live in
  `firmware/src`. Check the output and the history passed to the next block on both cores.
  The SID decimator and ring generators run from 16-byte aligned cached flash. In paired
  tests the RAM versions sometimes returned incorrect samples or state. The linker checks
  and the multiply checks serve different purposes. Passing either check alone is insufficient.
- The application unrolls the stereo 48 kHz USB audio filter in both coefficient directions.
  Keep all 12 terms in order. The update loader only uses MIDI. The host test
  `host/fm1_uac_test.c` checks the real ring producer against a scalar convolution.
- The second core processes the previous block's bus output alongside a set of tracks from the
  current block. The split balances measured render times and preserves effect dependencies.
  For a chain of effects, an independent prefix can start the next 16 frames while the
  suffix finishes the current 16. The renderer copies the required neighbour signals before
  advancing the prefix and joins the worker before returning. Control events, pending gates
  and delay ownership changes limit when this overlap is safe.
  `DUAL=0` builds the single-core variant.
- The core runs in the main loop alone, as it runs in the browser's worklet. The loop renders the sound ahead into a
  ring. The interrupt takes two 128-frame blocks at a time. GLO > PLAY knob 3 sets BUF to NORM, LOW
  or MIN (six, four or two blocks). Only the fill target changes. All eight slots stay in rotation.
  Above 60% of a render deadline MIN keeps at least four blocks. Above 85% LOW and MIN both target
  six blocks, NORM eight. The reserves last for 345 lighter renders. Flash saves use the normal margin.
  The base setting uses bytes 12 and 13 of the existing settings record. Only tagged LOW and MIN
  values shorten the queue. The PLAY readout reports the target, excluding the separate I2S output
  buffers. The host guard simulation checks thresholds and the link test checks save and recall.
  A short queue can underrun under load. Watch DROP on PLAY.
- The screen: the core's 1-bit frame, ink and paper as RGB565, sent in 8-line strips where it changed, one strip a
  pass while the audio renders (a whole screen is 77 ms of SPI at 12 MHz).
- The panel: the platform's buttons, encoders and 27 keys mapped onto the core's (`m2k.h`); the LEDs on from a
  quarter of the core's brightness (the FM-1's are on or off). MASTER is the platform's output level.
- MIDI in: USB-MIDI and the TRS jack, into `m2k_midi_from`: one ring, the jack's messages on cable 1 (`MIDI_TRS`,
  usb.c; USB's forced to cable 0), so GLO > MIDI's SYIN and GLO > IN's NOTE take each from either or both, and THRU
  sends the jack's out over USB.
  For TRS clock, the UART parser records TIMER4 at the 0.5 ms poll. The unused two data bytes
  of each internal F8 packet carry this 16-bit timestamp. THRU and SYNC OUT still send a
  single F8. Two short averages of the pulse interval feed the tempo display and the engine's
  tempo-dependent parameters. The step counter still follows every sixth pulse. The render
  queue still affects the timing of steps and forwarded messages.
  A muted FM-1 test with a 150 BPM source held 150 on all 1,516 playing screen frames.
  In a host test the integer estimate settled in about 0.62 s after a change from 120 to 150.
  This test did not measure audio latency or the electrical quality of a MIDI cable.
- GLO > PLAY knob 4, OFS, shifts external sequencer steps from −40 to +40 ms. Settings
  bytes 14 and 15 hold the position and its tag. Zero keeps the original pulse timing.
  At nonzero offsets the TRS and USB F8 poll timestamps are related to the last output
  interrupt and the ring depth. The reference is the middle of a DMA interval at the
  selected base queue depth. Rendering resolves to a 16-frame block. Only one future
  step can be predicted. A second deadline lets a delayed swung step overlap the
  following grid pulse. A trigger already in the audio queue cannot be withdrawn.
  The original TRS period estimator and clock forwarding are independent of OFS.
- The store uses two 128 KiB slots starting at `0xA0000` and `0xC0000`, ending just below the OTA area
  at `0xE0000`. The latter slot also accepts the 0.3.4 header. On boot the newer slot is checked first,
  with the previous one as fallback. A save writes the inactive slot in 4 KiB sectors, reads it back
  and checks its CRC-32. The final 16-byte header contains the magic, length, CRC-32 and a 16-bit
  generation with its complement. An unchanged save skips the write. SAVE queues the write until
  the sequencer stops. The main loop can refill the audio queue at each 4 KiB
  boundary during the CRC pass and between sector comparisons, erases and 256-byte programs.
  Each refill runs after the flash driver has restored memory access and interrupts. Panel and MIDI
  input wait until the save finishes so the image stays consistent. The flash chip can still interrupt
  sound for the duration of a sector erase (about 50 ms). Back up other firmware's data first.
  Both slots overlap space Felucca can use for projects and samples. Before downgrading, export
  a current store. Older builds see only the slot at `0xC0000`.
- The link (`m2k_link.c`, with the store): the site's Patch Editor reads the store and writes one back over USB-MIDI
  SysEx, `F0 7D 'M' '2' 'K' cmd pack7(body) F7`, a request at a time, each answered with a status first: HELLO (the
  link's version, the counts, the name), INFO (saved first: the store's length and CRC-32), READ (128 bytes a reply),
  BEGIN / WRITE (256 bytes a request, into the inactive slot) / END (check the length, CRC and store layout,
  write the header, then load). Repeating a successful END within 20 seconds, with no intervening command,
  returns the same success. An unfinished write times out after four seconds. Transfers require stopped
  playback. `host/m2k_link_test.c` simulates power loss during erases, page writes and header writes.
  It runs the link on a flash in memory, with the browser's store for the FM-1
  and the FM-1's read back in the browser (`tools/check.sh`).
- The update entry, the USB rescue (hold OCT− at power-on) and the boot guard (two failed boots: the rescue) are the
  platform's: an installer reaches the FM-1 whatever the app does.

## Checking every machine assignment on the host

The regular checks cover the scheduler with EXT both off and on. For a longer
audio comparison, run the following from the repository root.

~~~sh
mkdir -p build/check
for kit in SIX_DRY SIX_INIT SIX_WET
do
    clang -O3 -DM2K_MUL_OUT -DSIX_AUDIO="$kit" -Ifirmware/src -Ifirmware/gen \
        host/m2k_six_test.c -o "build/check/audio-$kit" || exit 1
    "build/check/audio-$kit" 0 361 || exit 1
done
~~~

The arguments select a half-open range of track pairs. One pair stays fixed
while the remaining four tracks cycle through all 130,321 assignments. Each
assignment runs for 16 frames. DRY changes track 1 fastest. INIT and WET
change track 6 fastest. INIT takes each machine's kit and holds the notes.
DRY and WET retain the common controls of their six-track FM+PAR test and
replace the eight SYN settings. The test compares serial and scheduled PCM,
including the last block through the bus, then state and buffer checksums at
the end of each run. A sounding track can be silent, such as an effect on
track 1 with no source. Test sustained load and deadlines on the FM-1.

The playback regression changes machines, tempo, delay sends, polyphony and
other controls during playback. It checks audio and MIDI against 0.2.0.
The regular check runs 64 scenes. Run all 2,048 scenes with the following.

~~~sh
mkdir -p build/check
clang -O2 -DM2K_MUL_OUT -Ifirmware/src -Ifirmware/gen host/m2k_playback_test.c -o build/check/m2k_playback_test
build/check/m2k_playback_test --long
~~~

To reproduce the reference, use the same test source with the two include
paths pointing at the 0.2.0 tree and add `-DPLAYBACK_REF`. Each call then
renders 16 frames. The current build takes calls of 16 to 128 frames.

## What the build leaves out

- One project of 64 patterns in place of four: the core keeps two patterns unpacked (3.5 KB each) and the rest packed
  in a 46 KB working image beside a 46 KB saved one, a blank pattern taking no bytes, so bank A's demos and some 20
  to 30 patterns of one's own fit; a pattern that would not leave room opens no more, and says so. The counts are
  build settings (`M2K_PATTERNS`, `M2K_PAT_SLOTS`, `M2K_PROJECTS`, `M2K_IMG_DATA` in `tools/fm1/build.py`).
- Key velocity (MONO2K plays every note alike).
- MASTER is the FM-1's level pot, not an encoder: a held step's trig type (GRID, a step held, MASTER on the web) is
  set in the browser for now.
- A save cut short by the power (the header is written last, but the sectors before it are erased as it goes) leaves
  no store: the FM-1 starts on the factory's bank.

## Changed from the platform

- `hal/fm1_lcd_hw.h` `fm1_lcd_done`, `src/lcd.c` `lcd_idle`: a transfer's end without waiting for it.
- `src/platform.c`: `BANK_AT` / `BANK_LEN` and `CV_MAX` can be set by the app; an app's SysEx hook (`APP_SYSEX`)
  sees each frame before the update entry does.
- `src/sense.c`: its tables from `gen/sense_tables.h` (generated here) in place of CS-1's.
- The flash chip (1.9.2): `hal/fm1_flash.h` `FL_JEDEC_OK` takes the Puya (`0x856014`) and the UC25HQ80 (`0xB36014`)
  in one place for `src/platform.c`, `src/recovery.c` and `loader/loader.c`. Any other id writes nothing and is shown
  ("FLASH ?? B36014": at power-on, and in the USB rescue). A chip may stay busy 2 s an erase and 50 ms a page (it was
  0.5 s and 10 ms), and past that it is reset (66h 99h) and the operation tried once more. XIP never comes back while it
  is busy, and late operations and resets are counted (`fl_stat`, on the `--diag` overlay as S and R). The
  boot's staging cleanup runs only on a known chip. `src/ota.c` feeds the watchdog between the staging's erases and
  reads from the host after each (the web installer gives up after 8 s without a request). `loader/loader.c` feeds the
  watchdog before each erase and page. The FL_SIM seam lets `host/fm1_flash_test.c` run the driver on a simulated
  chip.
- The update's screen (1.9.3): `src/upd_screen.c`, in MONO2K's type, drawn through `src/lcd.c` alone. The app's
  `ota_show` (`src/platform.c`) draws the grid of the app area's 143 sectors and the staging's step; the glue then
  sends its whole frame again (`app_screen_lost`). The update loader (`loader/loader.c`) now sets up the panel itself,
  after one command that must not time out (else it draws nothing), and shows the sectors as `ldr_core.c` reports
  them (`ldr_progress`), a cursor blinking from `ldr_poll`, a box while it waits for an installer or after a stop, the
  chip's id on `LDR_EFLASH` for 3 s, and MONO2K's isotype for 0.9 s once it is written. `build.py` gives the loader the
  version (`APP_VER`). `host/upd_screen_draw.c` draws every state on a computer.

## Whose is what

GPL-3.0-only, as MONO2K. The platform: Leo Kuroshita, Hügelton Instruments
([Felucca](https://github.com/hugelton/Felucca)), with [SLOOP](https://github.com/isod89/sloop-fm1)'s changes (isod89);
the wiring `src/platform.c`: zvenson ([Dinghy](https://github.com/zvenson/dinghy)); the second core as an audio worker
(`hal/fm1_multicore.h`, `src/audio_worker.h`): PatttF ([FM-106](https://github.com/patttf/fm-106)); MIDI IN on TRS
(`src/midi_uart.c`): Felucca, as FM-106 adapted it; the keys' sensing (`src/sense.c`, the analog rows in
`hal/fm1_input.h`, `fm1_adc.h`): Charles Vestal ([fm1-velocity](https://github.com/charlesvestal/fm1-velocity)); as
gathered in [CS-1](https://github.com/twochannels/CS-1) (twochannels), whose licensing notes are kept in
`LICENSES/CS-1-LICENSING.md`. The package builder `tools/fm1/fm1pkg_make.py` and `lz4blk.py`: Felucca's, unchanged;
`tools/fm1/build.py` follows CS-1's. Third party: the Terminus font (`gen/felucca_font.h`, SIL OFL 1.1,
`LICENSES/Terminus-OFL-1.1.txt`); the JieLi AC79 SDK's `uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin`, read from the
SDK at build time into the package (Apache-2.0, `LICENSES/Apache-2.0.txt`; none of them are in this tree).

M-VAVE and FM-1 are their owners' marks; MONO2K is not made or endorsed by M-VAVE, nor by Elektron.
