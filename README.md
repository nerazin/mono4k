# MONO4K

A fork of [MONO2K](https://github.com/InigoHernandez/mono2k) that aims to be as close to the Monomachine as the
M-VAVE FM-1 allows. Where a machine or a stage has the Monomachine's name, MONO4K runs the Monomachine's own
arithmetic: ported by hand from OS 1.32B's DSP code to fixed-point C and proven bit for bit against that code in an
emulator (the [mono-*-clap](https://github.com/nerazin) cores). The table below lists which machines
match, which still use MONO2K's models and where the surrounding signal path differs.

[**Download the latest FM-1 release**](https://github.com/nerazin/mono4k/releases/latest)

## 0.3.8 · External MIDI clock offset on the FM-1

Set **GLO → MIDI → SYIN** to the clock input. On **GLO → PLAY**, choose
**BUF** first, then turn knob 4, **OFS**, in 1 ms steps from −40 to +40 ms.
If the FM-1 sounds late, turn left. If it sounds early, turn right. Hold
OCT− and turn the knob to return to 0 ms. Existing saves start at zero.
This global setting saves like BUF.

Use a sharp sound on the quarter notes and compare it with your external
metronome over a few bars. Negative offsets predict the next step from
the incoming clock. The first step after Start or Continue cannot come
early. Sudden tempo changes may briefly affect alignment, and a step
already rendered when Stop arrives can still sound. The offset leaves
internal tempo, live MIDI input, THRU and SYNC OUT clock pulses alone.

## 0.3.7 · Adjustable audio buffer on the FM-1

Turn **GLO → PLAY → BUF** (knob 3) clockwise to shorten the queue for
incoming clock, MIDI notes and the keyboard. Try **LOW** first. **MIN** is
for light patterns. If DROP increases or you hear gaps, turn back one
position. Hold OCT− and turn knob 3 to reset to **NORM**.

| BUF | Audio queued under light load | Reduction from NORM |
|---|---:|---:|
| NORM (default) | 17.4 ms | — |
| LOW | 11.6 ms | 5.8 ms |
| MIN | 5.8 ms | 11.6 ms |

The knob shows the base setting. After the knob readout clears, the BUF
readout on PLAY shows the current target including any extra blocks for
heavy loads. The output hardware adds its own delay. The setting is global
and works during playback. Give it three seconds, then stop and let the
save finish before turning off the FM-1. Existing saves open at NORM.

## 0.3.6 · Steadier TRS clock

For an external sequencer plugged into the FM-1's MIDI jack, set
`GLO > MIDI > SYIN` to `TRS`. The FM-1 now measures the time between
clock pulses as it reads them from the jack. This keeps the BPM readout
and tempo-synced effects steady while the sequencer still follows every
sixth pulse. After a tempo change the readout takes a moment to settle.
USB clock and the 0.3.5 save format are unchanged.

## 0.3.5 · Safer saves, MIDI and sequencer fixes

**Back up before changing firmware.** The FM-1 now alternates between two 128 KiB
slots in `0xA0000`–`0xDFFFF`. Other firmware may use this space for projects or
samples. Back those up with that firmware first. MONO4K reads a 0.3.4 save in
place. After you save on this build, 0.3.4 can see only the upper slot and may
show an older project. Export a fresh `.m2ks` in the Patch Editor before
downgrading and restore it on the older build if needed.

- A save or USB restore writes the other slot and verifies the data before
  marking it complete. After an interruption the FM-1 boots the newest
  complete copy. The project size and USB file format stay the same.
- Browser saves have room for 64 fully populated patterns per project. A
  packing error leaves the previous browser save intact.
- MIDI recording works on every mapped track. Note releases follow their
  input. CC 123 releases notes and CC 120 silences the track. Shared reverb
  can ring out. MIDI output includes ratchets and arpeggios. Arpeggio
  pitches stop at MIDI note 127.
- Swing leaves the last step of an odd-length loop straight. Turning SYIN
  off resumes the internal clock in place. Song Position restores the loop
  counts used by trig conditions.
- When a lock edit cannot fit, the screen shows **LOCKS FULL** and leaves
  the whole edit unapplied. The browser chorus preview works in MM. The
  Patch Editor follows CHAN and updates LFO speeds when MULT changes.

Run `sh tools/check.sh` from the repository root for the regression tests.
The browser tests use Node.js 18 or newer and the checked-in WebAssembly
modules. After editing the core, rebuild both modules with `sh web/build.sh`
before running the tests. The wave and bus measurements still report the
historical differences described below.

## 0.3.4 · Choose the mixer

**The default sound has changed.** On the FM-1, turn **GLO → SET → knob 4 (CLIP)**
while playing. New installations and upgrades from 0.3.3 or earlier start in **MM**.
Old patterns play through it immediately. **Choose SOFT to recover the 0.3.3 mix.**
For a clear comparison, start with GLO DRIV at 0. Keep the listening level low.

| Knob order | What changes |
|---|---|
| 1 · MM | Monomachine-style gain and stereo processing. The amp, the track including its echoes and each addition to the bus have separate 24-bit hard ceilings. |
| 2 · HARD | Same track processing and wide sum as SOFT. A hard ceiling replaces the master knee. At DRIV 0 and master 100 the final clip passes all in-range samples unchanged. |
| 3 · SOFT | The 0.3.3 track clip, wide sum and soft master. The knee starts at 75% of full scale (−2.50 dBFS). |

Hold **OCT−** and turn CLIP to reset to MM. CLIP belongs to the instrument.
Let the setting settle for three seconds and stop playback so the instrument can
write it before power-off. A tagged choice in the existing settings survives pattern
changes and updates that keep the store. A full store restore also restores its
settings. There is no pattern conversion. The browser puts CLIP on **GLO → PLAY**
knob 4 to keep the project controls available. On Move it is GLO knob 7.

### What MM does

1. Machine → EQ → resonant filters and DIST with the original machine headroom
   and gain compensation. The other modes keep that compensation too.
2. FOLD and XOR, if used, work on the mid signal. AMP applies the envelope,
   VOL and PAN with 16-sample ramps, then hard-saturates each channel.
   MOD follows AMP. SRR uses the two original interpolation passes. BITS
   precedes the SWAV-ENS chorus, which now sees the panned stereo signal.
3. The delay takes this signal. LEVL scales dry and echoes together before
   the final track clip. The main FX input takes that finished stereo neighbour.
   A source at VOL 0 can therefore silence the next FX track. RING EXT keeps
   the extra mono source from two tracks back. The separate reverb send uses
   the stereo mean and follows LEVL.
4. The main bus adds T1 through T6 in order, saturating to signed 24 bits
   after every addition. T1–3 reach the sum 32 samples later, including T3
   as T4's neighbour, as in the two original DSP groups. Workers can render
   concurrently. Only an ordered prefix can be carried forward. Move adds
   T7 and T8 last.
5. The bus hands its high 16 bits to MONO4K's existing effects. Reverb returns,
   ADPC, PERFORM and the master controls remain available. The final PCM
   ceiling in MM and HARD is −32768 to +32767. DRIV keeps its gain curve and
   smooth knob ramps in every mode. Above 96 it blends in the stronger
   saturation, reaching full fuzz at 127. There is no loudness matching
   between modes. The separate PERFORM drive gesture keeps its gain hold.

Switching changes one engine, with a 64-sample transition from the last output.
Existing echoes can outlive a change. For identical starting conditions when
comparing SOFT with 0.3.3, select SOFT before playback and start with empty tails.

MM models the main stereo bus with the original multi envelope at full level.
It does not emulate all the original routing options. The first three low
words per channel entering AMP come from shared scratch on the original DSP.
Here they are zero. The other low words survive the multiply. A single delay
can use the full 24-bit line. Two can share compact lines, and more sends can
reduce the bandwidth of the repeats. Sleep, extra machines and effects, control
timing and the final PCM output can also differ. MM takes more CPU, especially
with six modulated delays or a long chain of stereo FX. Watch **GLO → PLAY**.

### Earlier changes

**MONO4K 0.3.3** extends **AMP 2 → VOL** and **HOME → LEVL** to 159.
At 159, VOL gives **+8 dB** and LEVL gives **+3 dB**. LEVL follows the amp clip.
In MM it precedes the final track clip.
The master mix can still saturate. Start with the master down.

In HARD and SOFT positions 0–127 keep their 0.3.3 gains. MM uses the original
squared knob law through 127. All modes keep the LFO limits. Set a knob or a step
lock above 127 to let its LFO reach 159. The 32 extra positions are evenly
spaced in dB. MIDI CC 61 and 7 keep their original range of 0–127.
Use a project or store transfer for higher values. Older firmware reads those
values as 127 and can lose the boost on saving.

**MONO4K 0.3.2** puts pitch first on all three LFOs. Turn **DEST** one click
clockwise from **OFF** to reach **PTCH**. The other destinations keep their
relative order. Existing patterns, locks and MIDI assignments keep their targets.

**MONO4K 0.3.1** gives the last quarter of **GLO → BUS → DRIV** a much harder sound.
Try 112 for a gritty mix or 127 for almost square-wave fuzz. A quiet note or reverb
tail can get much louder. Start with the master down.

On one FM-1 at the stock clock all four factory
patterns and all 19 six-track dry tests played without underruns. Dense patterns can
still lose notes or drop audio. Check **GLO → PLAY** while playing.
Back up patterns and sounds before installing. The [FM-1 build instructions](firmware/fm1/README.md)
cover MONO4K. The USB port appears as **MONO4K FM-1**. The original 32-wave bank now reads **M4K**.
The rename preserves the MIDI protocol, project and store extensions, and existing save locations.
Startup now shows a still **MONO4K** logo for one second. A key, button or encoder skips it. The master
volume stays live. Pages switch immediately. The old MOTN setting is ignored and musical repeats on
PERFORM still work.
Links in the upstream documentation below refer to MONO2K.

## The machines

"Exact" means the machine's output is the reference core's, bit for bit, over 40,000 random blocks of any knob
values, pitches and trigs (`host/m2k_mm_test.c`).

| Machine | Now | What still differs from the Monomachine |
|---|---|---|
| GND-SIN | Exact | Knobs A to G (FOLD SUB NOIS PDEP PDEC CLIK HARM) are MONO2K's additions; with one on, the sound is no longer the unit's |
| GND-NOIS | Exact | |
| FM+STAT | Exact | |
| FM+PAR | Exact | |
| FM+DYN | Exact | |
| SWAV-SAW | Exact | The DRFT knob is MONO2K's addition |
| SWAV-PUL | Exact | |
| SWAV-ENS | Exact | MM applies its chorus after the amp and SRR to the panned signal. HARD and SOFT use centre pan after the filter. |
| VOX-6 | Exact, consonants and V-SW too | It rests while its track is silent and starts from cleared memory when assigned |
| FX-RING | Exact | The preceding track feeds it in 24-bit stereo in MM or through a 16-bit tap otherwise. EXT is the track before that one. |
| FX-DYNMX | Exact | MM hears the preceding track after LEVL. HARD and SOFT hear it before VOL. |
| SID-6581 | Exact except MIX | TRI, SAW, PULS, NOIS, ring, sync and PWRS match the fixed-point reference. MIX uses a formula model because its OS table was not copied |
| FX-CHORS | Exact | MM hears the preceding track after LEVL. HARD and SOFT use 16-bit mid and side before VOL. The track rests with its amp. |
| DIGI-WAV | MONO2K's wavetables | Both oscillators now interpolate between samples when STEP is off |
| GND-PERC, DRM-KICK, DRM-SNAR, DRM-HATS, DRM-CYMB | MONO2K's own | No Monomachine counterpart |

## SID-6581 and track delay

SID-6581 now runs the Monomachine-style fixed-point oscillator, including the pulse-width sweep, PWRS
reset, fixed or previous-track modulation source, sync, ring modulation and the two linked noise registers.
The MIX waveform is reconstructed from a formula fitted to the observed wire thresholds. It does not include
the OS MIXED table, so MIX and synced MIX remain approximate.

The track delay uses the Monomachine timing and feedback laws with packed stereo storage. One active delay
keeps 24-bit samples. With two active delay lines, both use 12 bits per channel. With three or more active
lines, some tracks retain every third frame and reconstruct the missing frames linearly. The guard can
shorten an old echo tail under overload, and full precision returns as other lines leave the pool.

## Playing FX-CHORS

Put a source on T1 and FX-CHORS on T2. Trigger both. In MM keep T1 audible to feed T2. In HARD and SOFT set T1 VOL to zero to hear only T2.
Any adjacent pair works. INIT gives a slow, wide sound for chords and FM keys. For a ringing, metallic sound
try short notes on FM+PAR with the second row below. Start with the volume down when raising FB.

| Sound | DEL | DEP | SPD | MIX | FB | WID | LP | INP |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| INIT | 63 | 26 | 47 | 101 | 17 | 116 | 100 | 58 |
| Metallic pluck | 46 | 8 | 35 | 115 | 122 | 112 | 117 | 43 |

Three moving taps on each side share a sweep. WID offsets the right side. LP filters the feedback, and
FB goes from nearly zero to almost full negative feedback. When first assigned, the wet voices take 2,048
samples (46.4 ms) to start. Retriggering leaves them running. When the FX track sleeps, the sweep pauses
and the delay lines advance with silence. Hold the FX track open to keep the feedback ringing.

## Playing the filters

Every track, including an FX track, goes through the Monomachine EQ, low-pass and high-pass filters and DIST.
For a short resonant bass, start with SWAV-SAW, set SYN A through D to zero and play short notes around D2.
Set filter SUS to zero. Set EQG to −1 on the display (raw 63) for a flat EQ. Turn up DIST slowly and listen
to how the edge of each note changes as the filter closes.

These are raw 0–127 values. The bipolar knobs show the raw number minus 64.

| Sound | BASE | WDTH | HPQ | LPQ | ATCK | DEC | B-OF | W-OF | DIST |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Saw bass | 0 | 13 | 0 | 43 | 0 | 38 | 64 | 105 | 64 |
| Driven saw | 0 | 13 | 0 | 43 | 0 | 38 | 64 | 105 | 87 |
| Stereo noise sweep | 17 | 18 | 58 | 65 | 64 | 81 | 100 | 64 | 60 |

For the sweep, use GND-NOIS with ST 120, STON 100 and VOL 45. Hold a note. With B-OF raised,
the envelope moves both resonances together. W-OF changes the distance between them.

- The EQ precedes the resonators. The filter runs at 88.2 kHz internally with the original saturation,
  machine-dependent headroom and 16-sample coefficient ramps. The screen sketches the response.
  Its handles follow the DSP cutoffs.
- With filter SUS at zero, ATCK and DEC follow the Monomachine envelope. Raising SUS enables
  MONO4K's sustain and release. A sleeping voice clears its ringing state to save CPU.
- This change leaves pattern and lock values intact. Earlier sounds can get louder or quieter, particularly
  with high resonance or drive. Start with the volume down. Only the factory version of S028 NOISHAT
  has a lower VOL to keep it below the track ceiling.

## Around the machines

- **The amp envelope is exact**, on the Monomachine's knob laws: ATCK a straight rise (0.15 s at 64, 29 s at 127),
  DEC and REL its times (1.7 s at 64, none at 127, 23 ms at the shortest), HOLD in beats (127 is just under 4). A
  note played over another rises from where the amp is. To hold a note for its length, DEC goes to 127. With SUS up
  it is still MONO2K's ADSR, running on the Monomachine's times.
- **Knobs** reach a machine at once; the Monomachine's main CPU slews them over a few milliseconds.
- **The pitch glide and PTCH** are MONO2K's, turned into the Monomachine's pitch index each block.
- **LFOs** retain MONO2K's processing. HARD and SOFT also keep its SRR. Their clean mono path carries eight more fractional
  bits through level and pan to preserve quiet notes. Master 100 gives exact unity gain.
  The final stereo mix is still 16-bit.

## Quiet effects

For a quick check, hold a GND-SIN note and turn **VERB** from 0 to 1 with **DCAY** above zero.
Listen behind the note and then let it ring out. To isolate the effects, use **BITS 16**, **FOLD 0**,
**XOR 0** and **SRR OFF** on the track, and **ADPC 0** on GLO → BUS. These controls can still
produce grit deliberately. Existing kits and locks keep their values.

- **Reverb.** Rounding a small send to whole samples before recirculating it could produce a
  buzz behind a quiet note. VERB and DSND now carry eight fractional bits. The reverb keeps that
  precision in its delay lines and feedback. Both effects interpolate the return from 22.05 kHz.
- **Delay.** Each track packs stereo samples into three-byte words. One active line keeps 24-bit
  samples. With two active lines, both use 12 bits per channel. From three active lines, some tracks
  also store every third frame and reconstruct the gaps linearly. DTIM is one plus the saved byte in
  1/256-note steps. At 44.1 kHz, requests longer than about 371 ms slow the line clock on either side.
- **MOD.** A touch of chorus, phaser or flanger keeps the extra precision of the clean mono
  signal. The chorus and flanger also have more headroom. The separate FX-CHORS machine and
  the Monomachine filters are unchanged.

The table gives stereo RMS above 5 kHz in dBFS for a held 440 Hz sine. Both builds ran the same
scenes on the same FM-1 with a 48 kHz USB recording at unity gain. The measurement uses a Hann
window from 0.5 to 1.8 seconds and includes harmonics and noise. The dry quiet note measured
−97.9 dBFS in this band on both builds. DSND below is the signed value on the display.

| Test | Before (59ce559) | Now |
| --- | ---: | ---: |
| Quiet note, VERB 1 | −83.8 | −97.9 |
| VERB 1, DCAY 112 | −73.1 | −95.8 |
| Delay, DSND −1 | −84.4 | −94.3 |
| Delay, DSND −21 | −62.0 | −84.8 |
| Ping-pong, DSND +21 | −60.4 | −83.9 |
| Flanger, MIX 10 | −74.6 | −89.7 |

## Patterns and sounds from earlier versions

0.3.1 keeps the 0.3.0 save format and all saved DRIV values. Settings through 96
sound the same, including the factory setting of 88. Existing settings from 97 to
127 will sound more distorted. Track DIST and the PERFORM key's boost are unchanged.

**Older MONO4K builds cannot read patterns saved with the new FX-CHORS.** Older MONO4K and MONO2K
chorus kits, locks and library sounds convert once on load. The conversion matches delay, excursion,
rate and feedback strength where the new controls allow it. It adjusts MIX and INP for the new tap gains.
WID now offsets the sweeps. Positive feedback changes polarity. Sweeps faster than about 2 Hz slow down.
LP used to filter the entire wet signal. The sound can change even when the average level stays close.
An old build may read new library sounds with the wrong knob laws. Keep an earlier backup for rollback.

The amp's ATCK HOLD DEC REL and FX-DYNMX's eight knobs also follow the Monomachine's laws.

- A pattern or a library sound made on MONO2K is **converted once, as it is read**: each time to the nearest on the
  new law, a HOLD of 127 (which held a note there) to DEC 127 (which holds it on the Monomachine), FX-DYNMX's knobs to
  the nearest of the unit's. Bank A and the library were converted the same way.
- **MONO2K cannot read what MONO4K saves.** Everything saved here carries a mark in its format.
- Not everything survives: MONO2K's nine shortest decays (under 23 ms) all become the Monomachine's shortest, and
  FX-DYNMX follows a sound's mean power where MONO2K's followed its peaks, so a raw saw is squeezed up to 12 dB less.

## When the FM-1 runs out of time

**CPU FULL** can name the track that rests and the heaviest track. Warnings are limited to one every
five seconds, with an earlier warning if a cut turns into a rest. Check the full list on the device.
Tap GLO until PLAY appears (page 6/7). A track marked **REST** skips notes until there is room again.
It returns on a new trigger. **CUT** marks a shortened release, echo or POLY voice. **DROP** counts
render-ring underruns since startup. It can stay at zero while tracks rest.

Knob 2 on PLAY chooses the first track to rest. AUTO protects the track you are editing. T1 through T6
nominate a track to sacrifice first. NONE keeps whole tracks from resting, so the audio may break up.
For a saw into FX-CHORS, keep both tracks light. Start with the other tracks silent and add one at a time.

## What it costs

### MONO4K 0.3.1

Above 96, DRIV blends in a second saturation curve. The extra path drives a tanh
up to 32 times harder and halves its output before the master level. The blend
ramps over at most 23.2 ms. Steep edges widen the curve to reduce aliasing.
Some digital grit remains on high notes.

At DRIV 127 and master 100, a 55 Hz sine peaking at −24.08 dBFS measured 41.8%
total harmonic distortion, up from 0.006% on 0.3.0. At this setting a loud
signal peaks at about −6 dBFS. The extra gain makes quiet sounds saturate too.

On one six-track pattern, a muted FM-1 test at 127 averaged 41.5% CPU and
peaked at 55.8% over three minutes. A separate 30-second test swept the
knob repeatedly. Neither run recorded underruns or guard actions. Three
of six additional tests that reinitialized the whole engine during the
diagnostic recorded one underrun each before Stop.

### MONO4K 0.3.0

The FM-1 runs the six tracks at 44,100 Hz and the stock clock. A block of 128 frames
has 2.90 ms to render. The scheduler overlaps independent tracks with the previous bus
block. When a chain of effects must run in order, the first part can start the next
16 frames while the second part finishes the current 16. The normal overload guard
still applies. A chain of five stereo effects or six tracks with heavy modulation,
resonance, distortion and delays can still overload this build.

Turning **GLO → BUS → DRIV** quickly now ramps the gain into the limiter
without applying the PERFORM key's level compensation. This prevents a loud
bass signal from wrapping to the opposite polarity as the knob moves.
0.3.1 keeps this ramp and extends the top of the knob's range.

Pressing **SAVE** during playback still queues the write for Stop. The FM-1
now refills the audio queue between flash operations. A sector erase can
still interrupt the sound briefly while the flash is unavailable.

The filter, mixer, delay and oscillator loops use pi32v2 assembly on the FM-1. The
portable core supplies an independent arithmetic reference. SID keeps the rounding and
limiting of all twelve updates per sample. Its combined waveform and the shared delay
pool retain the limitations described above.

On one FM-1 the median load across 49 matched workloads fell from 142.7% to 79.0%.
Each percentage is the mean time to render a block, including waiting for the
worker, divided by its deadline. Both versions ran for about 1.6 seconds per case.
The first 48 blocks are excluded. These measurements used muted diagnostics with
the guard off to measure all six tracks even when they missed the deadline.

| Workload | 0.2.0 | 0.3.0 |
|---|---:|---:|
| A01 CIRCUIT | 48.5% | 32.9% |
| A02 TIDE | 128.0% | 56.6% |
| A03 SUSPEND | 142.7% | 60.3% |
| A04 LANTERN | 123.2% | 59.3% |
| Six dry SID | 126.0% | 67.0% |
| Six dry FM+PAR | 150.1% | 62.8% |
| Six dry VO-6 | 145.6% | 71.3% |
| SAW into five dry FX-CHORS | 230.0% | 79.5% |
| Six wet FM+STAT | 192.2% | 95.2% |
| DENSE | 233.7% | 103.1% |
| Six wet SID | 209.5% | 114.8% |
| SAW into five wet FX-CHORS | 367.0% | 128.6% |
| SAW into five wet FX-RING | 497.6% | 142.7% |

Dry keeps the machines and filters running with sends, track modulation effects and
bit effects off. Wet uses moving resonant filters, distortion, modulation, bit and
sample-rate reduction, six track delays and reverb. INIT keeps the kit effects.
An effect on track 1 has no input, so the effects tests use a saw on track 1.

In a separate 87-scene test with the audio queue primed, 73 scenes ran without
underruns at full load. Of those, 62 averaged below 80%. All 19 dry tests and all
19 INIT tests had zero underruns. Peaks can exceed a block's budget even when
the mean stays under it. A further 36 extreme tests combined random settings,
end stops and long stereo effects chains. Only two ran without underruns.

With normal protection, 73 of the 87 standard scenes matched the audio reference
without a drop, track rest or shortened tail. That includes all four factory patterns,
all ten mixed dry and INIT kits, and 11 of the 19 wet tests. The other 14 scenes
triggered 31 track rests and 20 shortened tails. There were 41 underruns, four after
the first 48 blocks. Only two of the 36 extra extremes passed with no intervention
or drop. A rest can silence a track even if the dropout counter stays at zero.

In four protected two-minute runs, dry SID, LANTERN and three pairs of instruments
and effects averaged 67.0%, 69.1% and 72.1% respectively. The screen ran at 28.7 fps.
Six SID tracks with delays averaged 96.2% and peaked at 107%. The queue covered
451 blocks over budget, but the display slowed to 9.6 fps. All four runs finished
with no drops, rests or shortened tails. A separate control test saw 7.8 fps in
DENSE after a rest. One of 1,200 USB encoder commands timed out during dry SID.

### Earlier SID and delay measurements

On one FM-1 at the stock clock, the normal build shares chorus tap reads and one stereo filter
channel with the second core. Plain mono wet-only routing also skips a silent mixer pass. SYN machine
marks use one still pose on the FM-1. The Move keeps its twelve frame marks. SID and a full-rate delay
are substantially more expensive than a plain mono track.

The SID and delay proof scenes ran through the FM-1's USB audio path with no USB stream errors.
Single SID scenes peaked below 62% CPU. Six simultaneous SID and delay scenes reached about 97% CPU,
so the guard shortened tails and rested tracks to preserve the stream. The normal MONO4K build is
back on the unit after the proof image, and its saved data was unchanged.

### Earlier chorus measurements

The following sweep and factory tables predate the change to the shared effects.

| Playing during the sweep | Peak CPU without USB audio | Peak CPU with 48 kHz USB audio | 95th percentile command round trip with USB |
| --- | ---: | ---: | ---: |
| Saw + chorus | 64% | 65% | 10.8 ms |
| Saw + chorus, kick, hat, snare and sine | 69% | 71% | 12.1 ms |
| Saw + chorus and a short FM+PAR part | 67% | 70% | 11.1 ms |
| FM+STAT + chorus | 72% | 75% | 17.6 ms |
| SWAV-ENS + chorus | 79% | 81% | 17.6 ms |
| Stereo GND-NOIS + chorus | 78% | 80% | 17.6 ms |
| VO-6 + chorus | 89% | 92% | 24.4 ms |

Each row used 508 DEL changes in 8 seconds without USB audio and 762 changes in 12 seconds with
USB audio. Every scene reached both ends of DEL. There were no track rests, tail cuts or
post-setup render underruns in these seven scenes. The USB capture reported no underruns, overruns,
missed packets or stalls. One control request took 760 ms in a dry run because the host had to
retry a USB-MIDI response. That timeout did not interrupt audio or the screen.

A 60 second saw, band and chorus soak at 48 kHz made 5,080 DEL changes. It reached 72% peak CPU,
had no rests, no post-setup render underruns and no USB stream errors. Its 95th percentile command
round trip was 17.1 ms. The harness retry timeout explains the occasional much longer single
observation.

With BUF at NORM, the adaptive audio reserve keeps six blocks ready. After a render above 85% of
its block budget it can fill two more blocks for about one second. This adds at most 5.8 ms of
playback latency while the reserve is active. It does not alter a rendered sample. A repeated
A04 LANTERN run had two post-setup underruns and 77 shortened tails. A separate run had no
post-setup underruns and 78 shortened tails. The guard kept all tracks playing in both. Five
chorus tracks remain beyond the comfortable range. That test ended with five tracks rested and
23 setup underruns.

| Factory pattern | Tracks rested in the run | Tails shortened | Post-setup render underruns |
| --- | --- | ---: | ---: |
| A01 CIRCUIT | T2 and T3 | 3 | 0 |
| A02 TIDE | T5 and T6 | 0 | 0 |
| A03 SUSPEND | T5 | 0 | 0 |
| A04 LANTERN | None | 78 | 0 to 2 |

The factory tests used a temporary diagnostic image with saving disabled and the speaker muted.
The engine is reinitialised for each scene. The first 48 blocks, about 139 ms, are setup and are
excluded from the post-setup count. The automated DEL messages use the same encoder handler as the
panel. They measure USB and host timing, not a physical knob turn or the LCD transfer.

### 0.3.0 memory use

- The normal image uses 488,892 of 581,564 bytes of flash and 89,768 of 91,136 bytes of main RAM.
  The pool including worker stacks uses 319,200 of 319,232 bytes. The flash routines, worker loop and
  selected audio routines use 44,080 of 44,288 bytes of executable RAM. High buffers use 15,412 of
  15,696 bytes. Low buffers use all 32,256 bytes. The store sector has its own 4,096 bytes.
- The dedicated delay pool is about 96 KiB. It holds one full-rate 24-bit stereo line, two full-rate
  12-bit stereo lines or up to six sparse lines that keep every third frame. It is not shared with
  chorus storage. The chorus tap worker uses one additional 184 byte buffer shared across tracks.
  The longest direct call paths in the disassembly use an estimated 5,288 bytes on the
  main core and 2,408 on the worker. These estimates exclude indirect calls and interrupts.
- The FM-1 SYN marks use one still pose per machine. The Move keeps its twelve frame marks. SWAV-SAW's
  animated teeth remain removed.
- **One table is copied from the OS**, with the owner's OK. It is the 515 word band limited impulse
  used by the oscillators. Every other table is rebuilt from a formula in tools/gen_mm.c.

## How it was checked

- The drive test checks all 16,384 DRIV and master volume pairs, the third
  harmonic of a 55 Hz sine, the folded fifth of a 5039 Hz sine and 640,000
  channel samples through fast turns, reversals and PERFORM holds.
  The store test compares the release tail and the entire
  flash image with and without audio rendering between writes. Muted FM-1
  tests simulated erase and program delays without writing to the store.
- The 17 machine and effect hashes, including SID without MIX and the delay core, match their
  fixed-point reference implementations over 40,000 random blocks. Host ASan and UBSan runs passed.
  Earlier filter emulator comparisons matched all 5,760,000 pre-AMP channel samples and the checked state.
  FX-CHORS matched OS 1.32B for 6,400,000 channel samples and the checked delay state.
- The delay self test matched output, clocks, both packed stereo lines and state for 200,000 blocks.
  The OS emulator matched 640,000 non-MIX SID samples and 1,280,000 delay samples with state checks.
  MIX intentionally differs because it uses the formula model described above.
- The 0.3.0 FM-1 package passed compiler instruction checks and simulated updates in both
  directions. The normal image and the muted diagnostic image have identical linked code
  for all 54 hand-written DSP routines. The diagnostic ran on the FM-1. Nine groups of
  isolated checks matched portable C over 36,864 blocks. Simultaneous tests matched on
  both cores over another 131,072 blocks per core. All 24 six-SID runs matched at every
  128-frame boundary through 768 blocks, including the final audio interrupt checksum.
- In a 40-second USB capture at 48 kHz, the FM-1 matched the reference over 1,194,805
  aligned stereo frames from CIRCUIT, LANTERN, dry SID and dry pairs. All four windows
  had zero sample differences. The capture reported no timestamp gaps. Rendering stayed
  at 44,100 Hz and the check used a scalar reference for the USB resampler.
- On the host, 49 patterns rendered by 0.2.0 and 0.3.0 matched across 12,845,056 channel
  samples. The scheduler test checked all 47,045,881 machine assignments with EXT off
  and on. A separate 2,123-scene run compared audio, state and MIDI across seven schedules
  including a real worker thread. These tests run without the hardware's time limit.
- The long host test rendered every assignment with dry, INIT and wet settings. Each
  got one 16-frame update in a continuous series of kit changes. Serial and deferred
  worker execution matched on 4,516,439,232 channel samples including the last bus
  block. This checks audio across changes. Sustained tests on the FM-1 used selected kits.
- In a separate comparison against 0.2.0, randomized live edits in 2,048 scenes
  matched byte for byte across 37,748,736 stereo frames and 147,308 MIDI messages.
  The playback regression checks the resulting audio and MIDI hashes.
- Host sanitizer builds for six and eight tracks, Intel x86_64 builds, the guard bench, USB test,
  native versus WebAssembly comparisons and the 160-phase resampler test passed.
  The full track fidelity suite has 896 PASS,
  15 known XFAIL and 0 FAIL.
- The separate upstream wave bank and bus curve checks still differ from their older records. Those
  differences predate this branch and the reference files remain unchanged. USB tests cover the digital
  output. They do not establish an exact Monomachine final mix or measure the FM-1 analog output.

# MONO2K

The following is upstream documentation. For the machines, format and build status on this branch, see the MONO4K sections above.

**Six mono machines for the M-VAVE FM-1.** A Monomachine-style synthesizer firmware: six tracks, each one machine,
a 64-step sequencer with parameter locks, trig conditions and ratchets, and a lofi bus that breaks the sound
beautifully. A 1-bit screen: dithered type and machine marks, Swiss grid, PS1-era glitches.

> **Status: 1.0.** The core (sound, sequencer, screen) runs in the browser, on a computer and on the FM-1. The FM-1
> build (`firmware/fm1/`: the open FM-1 platform around this core) keeps one project of 64 patterns (bank A the
> demos, B–D blank). MONO2K 1.0 for the FM-1 installs from [The Firmware Hub](https://thefirmwarehub.com) or the
> [installer](https://inigohernandez.github.io/mono2k/installer.html).

**Try it in your browser:** <https://inigohernandez.github.io/mono2k/> (the firmware's own core, compiled to
WebAssembly, with sound).

## On the FM-1

- **What it keeps.** MONO2K saves into its own store, the last 128 KiB of the FM-1's data area (`0xC0000`–`0xE0000`):
  one project of 64 patterns and its sound library. It does not read the projects, presets or samples of other
  firmwares, and its first save overwrites whatever another firmware kept in that area. Back up with the firmware
  you are on before you switch.
- **Back up MONO2K.** The [Patch Editor](https://inigohernandez.github.io/mono2k/editor.html) reads the FM-1's store
  over USB (Chrome or Edge) and saves it as a `.m2ks` file; it writes one back the same way.
- **Leave it.** Install another firmware as usual (the FM-1 Firmware Hub, or its maker's installer): MONO2K starts the
  new package's update loader, as Felucca does, whose loader it carries.
- **USB.** It shows up as a MIDI device named "MONO2K FM-1" and answers the identity FM-1_980. While it updates, the
  update loader shows up as "Felucca Update", the loader being Felucca's.
- **Rescue.** Hold OCT− while switching on: the FM-1 starts the updater only and waits for a package over USB.
- **Every FM-1, the newer chip 0xB36014 too** (1.9.2). It saves and updates on the first units' Puya flash (`0x856014`)
  and on the UC25HQ80 (`0xB36014`) of units sold since autumn 2026. A newer unit on MONO2K 1.9.1 or older can't write
  its flash, so it takes 1.9.2 once through the chip's download mode (the Firmware Hub's rescue page). Any other chip
  is refused: MONO2K shows `FLASH ??` and its id at power-on, and keeps its saves in RAM.
- **The update on the FM-1's screen** (1.9.3). While it is installed, the FM-1 shows its firmware's 143 sectors of
  4 KB filling one by one, the percentage, and MONO2K's M at the end. Waiting for an installer (also after a power cut
  in the middle of an update) it says "UPDATE MODE / OPEN THE INSTALLER"; cut short, "STOPPED / PRESS INSTALL AGAIN".
- **Regular ADSR envelopes** (1.10). The amp is ATCK DEC SUS REL on AMP 1 (DIST VOL PAN PORT on AMP 2, HOLD on AMP 3),
  the filter's envelope ATCK DEC SUS REL on FILT 2 (B-OF W-OF on FILT 3). SUS holds a level while the note lasts, a key
  or the step's length, and REL follows its end. SUS 0 is the envelope as before, so every older sound plays bit for bit.
- **POLY, chords on one track** (1.11; the Move's 0.6). ARP's MODE on POLY (or GLO + the black key printed POLY) makes
  the track a lead and the tracks after it its voices, VOIC of them (2-6 on the FM-1, 2-8 on the Move): each a whole
  track playing the lead's machine and sound, its own kept for when POLY is off. Keys, MIDI on the lead's channel and
  the Move's pads play chords (a free voice first, past VOIC the oldest); recorded, a chord's lowest note goes on the
  lead's step and the rest on its voices', and the lead's step decides how the chord plays. A pattern with POLY packs
  as format 24 (25 eight wide); every other one as before, byte for byte.
- **A calmer CPU guard** (1.11). When the FM-1 is full it gives way a step at a time, the least heard first: the
  screen's frames further apart, a ringing tail faded, then a track rests; a drop it did not cause (a flash write)
  moves only the screen. GLO > PLAY's REST picks the track: AUTO, T1–T6 or NONE (FM-1 only). With POLY, one voice
  of a chord fades before a whole track rests (on the keys the oldest note, from the steps the quietest, never the
  lead's), its next note as ever.
- **PERFORM that stays** (1.11; the Move's 0.6). FX double-tapped stays on every page of the FM-1: the black keys stay
  its effects while the knobs and screen are the page's, FX in the header; hold FX for its own knobs, tap it to let go.
  On both, an effect's key tapped twice stays on until tapped again or PERFORM goes; a repeat stays on the beat.
- **Four effects from AFFINE** (1.12; the Move's 0.7). PERFORM's bank C on the FM-1 (OCT+ from bank B, both OCT keys
  lit; OCT- back) and page 2 of the Move's keys (Up swaps both rows): SKIP (a CD that can't read: at each sixteenth,
  nine times in ten, the last one repeats one to three times, its pitch sagging), CONSOLE (a TV speaker: 8 kHz, mono,
  a soft clip), DUCK (the mix dips 0.7 deep at each beat and swells back) and LO-FI (an 11 kHz converter whose clock
  wanders, 10 bits dithered). Each a fixed character; off, the sound is as before, sample for sample.
- **The machines' marks on the Move** (the Move's 0.6). SYN draws the track's machine as the FM-1's 3D mark, beside its
  name: it sways in time with the music and hops on the track's hits, higher for a louder one.

## Run it

```bash
sh web/build.sh
```

```bash
python3 -m http.server 8742 --directory web
```

Then open <http://localhost:8742>, press Start, click the panel and play (Z… for keys, Space PLAY, A GRID, 5 SYN).

Host build (renders the factory patterns to WAV, tours the pages and saves the screens as PBM; with `--analyze`, renders
every pattern and solos every track, flagging what is too quiet, clicky or clipping):

```bash
cc -O2 -Wall -Wno-unused-function -Ifirmware/src -Ifirmware/gen -o build/host/m2k_host host/m2k_host.c -lm && build/host/m2k_host build/host
```

## What is in it

| | |
|---|---|
| Machines | GND-SIN, GND-NOIS, GND-PERC, SID-6581, FM+STAT, FM+PAR, FM+DYN, SWAV-SAW, SWAV-PUL, SWAV-ENS, DIGI-WAV, VOX-6, FX-CHORUS, FX-RINGMOD, FX-DYNAMIX (on the track before): clean-room designs after the Monomachine's families, integer only; SID-6581 now uses the Monomachine fixed-point port except for formula-based MIX. DRM-KICK, DRM-SNAR, DRM-HATS, DRM-CYMB: drums after the LXR's voices, on its laws |
| Per track | the Monomachine's chain and pages: SYN A–H · AMP (ATK HOLD DEC REL DIST VOL PAN PORT) · FILT (HP / LP as base and width following the note, resonance, envelope) · FX (EQ, SRR, packed stereo delay with shared precision and bandwidth) · DSTR (bits, fold, xor, SPU send) · 3 LFOs (any track's parameter; GLO + LFO, then turn what it should move) · ARP |
| Projects | the modern Elektron way: 4 projects × 4 banks (A–D) × 16 patterns (on the FM-1, one project of 64), each pattern with its own sounds. SAVE keeps the pattern (its reload point), GLO + SAVE reloads it, SAVE held keeps the project; GLO + REC / PLAY / SEQ copy, paste, clear (the pattern on HOME, the track's sound on its pages); GLO > SET picks and loads a project. On the web: a project picker, export / import as `.m2kp` files. Stored packed (a typical pattern 0.5–1 KB; the DEMO project 32 KB) |
| Factory | project DEMO, bank A: four parts, CIRCUIT, TIDE, SUSPEND and LANTERN (`docs/bank-a.md`: how they were made, key and idea of each), every sound picked by the owner from sound sheets; A05–A16 and banks B–D blank. A store saved with earlier demos takes the new ones where the old still stand |
| Sequencer | 6 × 64 steps, note / accent / slide, a note's length (hold a step, tap a later one), parameter locks, the Monomachine's trig types (each step trigs the amp, the filter's envelope and the LFOs independently: step + VOL, ALL ... NONE, a trigless lock), trig conditions (chance, A:B, 1ST, PRE, FILL), ratchets, Grids' lanes (Mutable Instruments' map), each track's own length (polymeter, 1-64 steps) and speed, mutes on the bar, swing, live recording and step entry (REC while stopped), pages held to set the length, patterns queued at the bar; HOME in GRID the track's notes in cells, a beat a row; a step held a moment its card |
| Bus | GLO > BUS: a feedback-delay-network reverb at 22 kHz (DCAY, RT60 0.3–24 s; DAMP, the top's decay 1/1–1/30), a 4-bit ADPCM crunch (ADPC) and drive into the selected clip (DRIV), each on a law measured over its whole range; PERFORM's 26 effects over them in three banks (repeats, reverse, stop, stutter, crush, wow, freeze, scatter, octaves, filters, dub, shimmer, spin, skip, console, duck, lo-fi), every change crossfaded |
| MIDI | tracks 1–6 on six channels from GLO > MIDI's CHAN (1–6 at first), the others play the track in view: notes and the Monomachine's CC map (SYN 48–55, AMP 56–63, FILT 72–79, FX 80–87, LFO 1/2/3 on 88/104/112, level 7, mute 3). SYNC IN follows a MIDI clock (its tempo, a step every sixth pulse, the swing kept; start, continue, stop) from USB, the TRS jack or both, SYNC OUT sends one (24 a beat, start, stop), NOTES OUT each track's trigs on its channel. GLO > IN: where notes and CCs come from (both, USB, TRS, none), and a thru of the jack's MIDI out over USB. The emulator picks a MIDI device in (as USB) and one out |
| Screen | 240 × 240 at 1 bit (a 7.2 KB framebuffer): the owner's pixel font (Elektron Pixel Font, adapted) at whole scales (2x and 3x: crisp on the FM-1), each knob's value as a picture (dials, sliders, boxes, waves, curves) after Elektron's parameter pages, the Orbitron wordmark, Model:Cycles-style machine cards, machine marks as one family of isotypes on a 12-unit grid, each moving in its own way in time with the pattern, dissolves, glitches, live envelopes, filters, LFOs and scopes; light or dark (GLO > SET > SCRN; on the web it follows the page's theme) |

## Where things are

- `firmware/src/m2k.h`: the API the platform calls (render, keys, buttons, encoders, MIDI, frame, LEDs, store).
- `firmware/src/m2k_core.c`: the unity build; `m2k_dsp.c` machines and the track chain, `m2k_fx.c` delays and the bus,
  `m2k_seq.c` sequencer, `m2k_factory.c` the factory patterns (a step grammar), `m2k_proj.c` projects, banks and the
  store, `m2k_gfx.c` 1-bit drawing, `m2k_ui.c` pages and controls.
- `tools/gen_tables.py`, `gen_font.py`, `gen_icons.py`: the tables, fonts and marks, into `firmware/gen/` (Pillow and
  numpy in `.venv`).
- `web/`: the site: the emulator page, the manual, the installer (MONO2K for the FM-1, the same file as the latest GitHub release; it is on The Firmware Hub too) and the patch editor; `m2k_web.c` is the core plus exports, `worklet.js` runs it, `app.js` draws the panel, `manual.js` and `editor.js` read the machines and their knobs off the core.
- `host/m2k_host.c`: the host harness.

## The next steps

1. **On the FM-1** (`firmware/fm1/README.md`): MONO2K 1.0.1 is released, on the installer, as GitHub releases and on
   The Firmware Hub. Next: the CPU load read on the device with a `--diag` build (A03 SUSPEND and A04 LANTERN are over
   Felucca's yardstick on paper), and a store that survives a power cut during a save (two slots in the flash).
2. **Calibration against the Monomachine**, machine by machine: levels, spectra, the machines' own envelopes. The amp
   envelope, SWAV-SAW, SWAV-PUL, SWAV-ENS, the three FM+, SID-6581, GND-SIN, GND-NOIS, FX-RING, VO-6's voice and the
   whole track chain are done (below); VO-6's consonants and V-SW's switch came with MONO4K's port of the machine. Driven hard, all of them meet its
   ceilings.
3. More machines (DPRO-BBOX, FX-REVERB and the rest of the FX family) and songs.

## Author

MONO2K is made by Sequencist: [GitHub](https://github.com/InigoHernandez) ·
[Bandcamp](https://sequencist.bandcamp.com/) · [YouTube](https://www.youtube.com/@sequencist) ·
[Instagram](https://www.instagram.com/sequencist.fm) · [SoundCloud](https://soundcloud.com/sequencist)

## Calibration

MONO2K's machines are its own, but they are measured against the Monomachine. `tools/ref/mm_ref` boots an owner's
Monomachine OS image in [gearmulator-md-mm](https://github.com/joelanders/gearmulator-md-mm)'s emulation and plays it
over MIDI only, as the instrument is played; `host/m2k_ref.c` plays MONO2K the same way; the scripts compare them. The
OS image is read from the path given and never copied: no ROM, no ROM code and no recordings of it are in this repo.

```
cmake -S tools/ref -B build/ref -G Ninja -DGEARMULATOR=/path/to/gearmulator-md-mm && cmake --build build/ref
build/ref/mm_ref /path/to/os.bin render build/ref/mm < tools/ref/amp.spec > /dev/null
build/host/m2k_ref build/ref/m2k < tools/ref/amp.spec
.venv/bin/python tools/ref/envtimes.py build/ref/mm build/ref/m2k
```

Done so far, all measured on OS 1.32B:

- **The amp envelope.** The attack rises in a straight line in 0.90 ms × e^(0.0814·v), decay and release fall 20 dB
  in 8.3 ms × e^(0.0665·v), the hold lasts v / 32 of a beat at the tempo (32 is a beat, 8 a sixteenth: measured at 60,
  120 and 240 BPM within 0.3 %, `tools/ref/chain_hold46`, group `hold`; it was a fixed 14.6 ms a step until format 13,
  fit at one tempo); a key let go ends the hold and the decay. MONO2K followed within a few percent from 0 to 127 until
  pattern format 16, when the owner chose laws of MONO2K's own for ATK, DEC and REL (gen_tables.py): the knob spent
  where the times are useful (ATK 0.4 s at 64, 10 s at 127; DEC and REL 0.8 s at 64, 20 s at 127), the attack the
  square of its time, the time shown the one heard (ATK to full, DEC and REL to -60 dB). Older patterns convert to the
  value that sounds nearest; the kick cases measured against the Monomachine's DEC are XFAIL for it (group `kick`).
  The LFOs too: SPD a cycle in 2^((84 − SPD) / 12) beats, DPTH squared about 64.
- **SWAV-SAW** on SWAVE-SAW's page: the unison pairs' detune and levels, the square and sine subs, within 0.2 c and
  0.5 dB (`tools/ref/swave_saw*.spec`).
- **SWAV-ENS** on SWAVE-ENS's page (`tools/ref/chain_ens15..20.spec`, `ensacc`): PCH2–4 off its interval table (−12
  to +12 semitones, 61–63 OFF, the just 3/2 4/3 5/4 6/5 beside their equal-tempered neighbours: all 66 group ends
  within 0.4 c); a voice two saws an octave under its note, the second PW/128 of a period on, WAVE fading their sum
  out and their difference in at 0.63 (levels within 0.8 dB over WAVE × PW); no level shared between the voices
  (0.4 dB); TUNE ±2 semitones (0.7 c); CHRL the chorus's mix (within 1.5 dB). Bank A's chords, converted, against the
  Monomachine's voice by voice: within 0.5 c. The chorus is stereo, as the Monomachine's (`chain_ens41.spec`, group
  `ens_stereo`, 12 s held): two copies off a half-rate line, each delayed by a sine at 0.2 Hz swinging ±16.8 c, the
  second a quarter turn on; CHRW sets them apart across the stereo (the left hears (1 + w) / 2 of one, the right of the
  other, w = 0.355 (CHRW / 127)^1.15), each channel at one copy's level. L/R correlation 1.000, 0.991, 0.954, 0.887,
  0.795 at CHRW 0, 32, 64, 96, 127 against the Monomachine's 1.000, 0.990, 0.956, 0.890, 0.787; the copy's side within
  0.5 dB of its. Known gap: at CHRW 32 the Monomachine's channels already swing a quarter turn apart (±16.7 c each)
  where MONO2K's stay closer (28°, ±11.6 c). The side runs through the track's own filters, amp and SRR (linear: the
  clip's ceiling holds it; the fold and XOR, MONO2K's own, leave it).
- **FM+STAT, FM+PAR and FM+DYN** on their pages (`tools/ref/chain_fm26.spec`, group `fm`): a sine carrier on the
  note at half GND-SIN's level, phase-modulated by sine operators side by side, every phase reset at the trig, the
  carrier's half a cycle on from its modulators (as the Monomachine's harmonics' phases read: a ratio-1 modulator
  turned over, a ratio-2 one not).
  - FM+STAT (1FRQ 1FIN 1ENV 1FB | 2FRQ 2VOL TONE TUNE): each ratio on one 24-step table, 1/64 to 4 (the screen's
    labels for steps 5–9 are their neighbours'; the sidebands say which), 1FIN a factor of 0.75–1.25 on the first;
    1ENV its depth up to 64 (index 1.57), over 64 that depth falling from the trig (24 s at 72 to 6 ms at 127); 2VOL
    the second's depth on the same law to 64, then straight on to 14 at 127; 1FB feeds the first operator back on the
    mean of its last two outputs. Both modulators pass two one-poles on their way to the carrier, TONE their cutoff:
    30 Hz at 0, 1.37 kHz at 64 (where a modulator at 523 Hz goes in at 0.88 of its depth, at 2 kHz 0.30, at 4 kHz
    0.10), ×1.61 every 8 steps, open at 127. Depths within 3 % from 65 Hz to 4 kHz and over TONE, the decays within
    0.03 of the index, the feedback within 1.5 dB up to 40.
  - FM+PAR (1FRQ 1ENV 2FRQ 2ENV | 3FRQ 3ENV TONE TUNE), new: three of FM+STAT's operators on the same table, law and
    lowpass; an ENV up to 64 its depth, over 64 the depth 2VOL has at that value, falling from the trig on 1ENV's time.
    Within 0.01 of the index, two at the same ratio adding as one.
  - FM+DYN (1FRQ 1FEN 1VOL 1VEN | 2FRQ 2ENV 2FB TUNE): no lowpass, and 1.125 times FM+STAT's depth law. 1FRQ is v/64
    (2 at 127), 2FRQ (v/64)² (4 at 127). 1VEN over 64 pushes 1VOL up its law from the trig by 4 steps a step (128 at
    most), falling back on a time of its own (6 s at 72 to 4 ms at 127); under 64's depth the push adds straight, twice
    as fast, and stops there. Under 64, 1VEN cuts 1VOL by 1/32 a step, and past half the operator turns over (a cut of
    32 at 1VOL 64 goes to the whole depth inverted and back). 1FEN pushes the first operator's frequency at the trig
    by 1.35 Hz × (v − 64)², the same at every note and added before the ratio, a quarter of that downward under 64,
    falling back on 1VEN's time. 2ENV is FM+STAT's 1ENV, 2FB its 1FB. Depths within 1.5 %, 1VEN's push and cut within
    about 0.1 of the index, 1FEN within 1 %.

  Known gaps: from about 44 of feedback the Monomachine's carrier moves off the note (by 0.14 of it at 48, a quarter
  at 56–72, noise above) where MONO2K's stays harmonic until it aliases; a deep 1VEN cut (under 32) at 1VOL over 64
  recovers through the low depths up to 0.4 of the index apart for a few hundred ms.
- **SID-6581** on its page (`tools/ref/chain_sid36.spec`, group `sid`; PW PWAD PWRS WAVE | MOD MSRC MFRQ TUNE): an
  oscillator on the note, TRI SAW PULS MIX NOIS at one peak level (a square 2.3 dB under full scale), band-limited.
  The pulse's duty is |PW − 64| / 128: a square at 0 and 127, silent at 64. PWAD sweeps PW on from the trig at 2.70
  steps a second a step, round and round; PWRS ON starts it again at each trig. A second oscillator at MFRQ (C3 at 0,
  an octave every 32 steps, the same at every note) or on the previous track's note (MSRC PRCH): SYNC plays it in the
  wave, hard-synced to the note; RING multiplies the two triangles, unipolar, whatever the wave; R+S rings with the
  second synced. NOIS is the chip's 23-bit register clocked by the cycle, MIX the triangle AND the saw. Levels within
  0.3 dB (the 7 dB gap closes), duty and sweep within 0.5 dB, ring and sync partials within 1–3 dB. Known gap: MIX's
  spectrum (the Monomachine combines the two waves otherwise; its level matches).
- **FX-CHORUS, FX-RINGMOD, FX-DYNAMIX** (FX-CHORS, FX-RING, FX-DYNMX on the screen), new, on the Monomachine's pages
  but MONO2K's own designs. On the emulator an FX machine hears the track before only once its KIT > EDIT KIT TRACK
  page has been opened (`mm_ref`'s loop does it); then RINGMOD and REVERB pass it, while THRU, CHORUS and DYNAMIX stay
  at digital silence under every input and knob, so FX-CHORS and FX-DYNMX stay unmeasured, and FX-RING is rebuilt on
  RINGMOD's measurements (below). CHORUS and DYNAMIX take the previous track's output after its amp and before its VOL
  (so VOL 0 keeps a track out of the mix and in the FX), INP its level (100 as it is); every FX opens on its own trigs
  as the Monomachine's FX tracks do (HOLD 127 by default). CHORUS (DEL DEP SPD MIX | FB WID LP INP): two taps swept in
  opposite ways off one line, their mean the chorus, their difference its width added across the stereo after the pan,
  fed back through the first (FB up to +-0.9: at its top a short DEL rings as a comb, the Monomachine's metal clangs;
  it reached only +-0.11 until fixed), the wet lowpassed. RINGMOD (WAVE EXT – MIX | – – – INP), measured on the OS
  (`tools/ref/ring45.loops`, group `ring`: two-track loops, the FX panned away from its source): it hears the track
  before after its VOL, its clip and its LEV, as the Monomachine's FX do (LEV 40 is 15.9 dB down on both, LEV 0
  silent); INP a square law, unity at 45, into a clip of its own that starts near INP 82 (its odd products within
  0.5 dB of the Monomachine's); times a carrier on the note, WAVE's cycle built from the Monomachine's measured odd
  harmonics 1..15 (none even at any WAVE): a sine, a triangle by 64, a square 10.4 dB down by 127, each harmonic
  within 0.1 dB; MIX a linear crossfade; EXT fades the carrier out linearly, on the Monomachine to its audio input,
  here to the track before the input (the FM-1 has none). Levels within 0.2 dB of the Monomachine's at INP 16..127,
  VOL, LEV, MIX, EXT and DIST 48 / 64. Known gap: its carrier is peakier above WAVE 96 (4.4 dB more peak over the
  fundamental at 127): harmonics past the 15th. A ring saved at INP 100 drives its input harder than before. DYNAMIX (ATK REL THRS MIX | RAT GAIN RMS INP): a compressor on each block's peak and RMS (RMS the blend),
  followed in log2, over a threshold of −60..0 dB by a ratio of 1:1..20:1 (a limiter at 127), made up by up to 24 dB,
  MIX parallel. The self-test holds what each does.
- **VOX-6** (MONO4K: the Monomachine's own arithmetic now, consonants and all; what follows is how MONO2K had
  modelled it) on VO-6's page (`tools/ref/chain_vo47.spec`, group `vo6`; VOC1 VOC2 V-SW VOIC | CONS CLEN CVOL TUNE,
  format 14, `vox_v13`), measured on the OS as a cascade formant voice: an impulse a period (a flat spectrum) and white
  noise crossfaded by VOIC (measured every 4), a 188 Hz high-pass, four resonators in series, F1 on VOC1 (187 .. 705
  Hz), F2 on VOC2 (451 .. 2757 Hz), F3 2495 and F4 3527 Hz fixed, widths 101 63 127 246 Hz (its spectra within 1.7 dB);
  its pitch whole hertz, rounded down (TUNE +-2 semitones). Its level is a compressor's: the Monomachine's loudness
  over 117 vowels is the cascade's at a tenth of the dB (10:1), followed on the cascade's mean square (25 ms), the gain
  down at once and up at most 0.23 dB a ms from a low start at each trig, which is the voice's fade-in (since 1.6.2
  MONO2K's rises 4 x as fast, so a short note is heard, and a legato trig keeps its level). F1 and F2
  within 0.2 % of the Monomachine's peaks, level within 0.3 dB over vowels, VOIC and C1 .. C6. Still to come: the
  consonants (CONS CLEN CVOL: 20, B .. Z, the screen's) and V-SW's switch (the vowel changing during the fade, a pop).
- **SWAV-PUL**, new, on SWAVE-PULS's page (`tools/ref/chain_pul38.spec`, group `pul`; UNIL UNIW SUB1 SUB2 | PW PWAD
  PWRS TUNE): a pulse whose duty is PW / 128 (a square at 64, silent at 0 and 127), against GND-SIN's sine at 0.105,
  its voices started together at each trig; PWAD sweeps PW on at 5.38 steps a second a step, PWRS ON starting it again
  at each trig; a unison pair ∓0.211 c a step of UNIW off (SWAV-SAW's extended pair's spread), each as loud as UNIL
  says; sine subs an octave and two down, the first up to full scale. Its DIST ceiling sits 2.75 dB under GND-SIN's.
  Levels within 0.3 dB, the unison's beating and the sweep's timing as the Monomachine's.
- **The MOD effect** (MONO2K's own, every track: CHOR FLNG PHAS, its rate 0.1-10 Hz, depth and mix): the chorus (7-17
  ms) and the flanger (0.5-5 ms, fed back) are stereo, two taps swept in opposite ways, the left hearing one and the
  right the other; their difference, the side, goes through VOL, two high-passes at 160 Hz (the low end stays in the
  middle: an F1 sine 0.997 alike left and right) and the track's SRR, added after the pan. A saw through the chorus at
  full depth: L/R 0.62-0.87 by MIX, its side 3-7 dB under its mid over 250 Hz, 30 dB under 60 Hz. The phaser stays
  in the middle.
- **GND-NOIS** on the Monomachine's page (`tools/ref/chain_gnoi42.spec`, group `gnoi`): ST RED STON on A B C, TUNE
  on H, nothing between. White noise, the same at every note (the filter follows the note, and TUNE moves it +-2
  semitones). RED colours it, white at 0, pink at 64 (-3 dB an octave), red at 127 (-6 dB), 11 dB quieter there: white,
  pink and brown made from the same noise, their weights fitted at every 16th value (`tools/ref/gnoi_fit.py`). ST mixes
  in a second noise, ST / 127 of it: in the middle without STON (3 dB louder at 127), across the stereo with it, the
  left the first plus the second, the right the first less it (L/R 0.88 0.60 0.29 0.01 at ST 32 64 96 127). Octaves
  within 1 dB of the Monomachine's, its level within 0.2 dB. The machine runs 12 dB down and the chain's input takes it
  back (pink and red peak at 2.3 x full scale before the filter takes their lows).
- **GND-PERC**, MONO2K's own noise percussion, was GND-NOIS until the Monomachine's took the name: COLR S&H META MSPR
  PDEP PDEC GRIT, unchanged. It keeps the machine number, so every saved pattern and bank A play as they did (bank A
  renders byte for byte the same).
- **GND-SIN** on its page (`tools/ref/chain_kick40.spec`, group `kick`): the Monomachine's GND-SIN is a sine with
  TUNE alone, its page's eighth knob (CC 55). MONO2K's TUNE sits there too (format 12); FOLD SUB NOIS PDEP PDEC CLIK
  HARM on A..G are its own (a fold, a sine sub an octave down, noise, a pitch drop of up to 24 semitones and its time,
  a click, a second harmonic), nothing at init, so a new track is the Monomachine's sine. As a kick, through decays 40
  and 60, clean and driven, it keeps the Monomachine's level (0.5 dB), body (10 ms) and bands (1-1.5 dB). Known gap:
  the Monomachine's sine starts each note where its free-running phase is, after a ~0.5 ms burst: 14-28 dB more over
  2 kHz in a kick's first 4 ms than MONO2K's, which starts at zero (not modelled: it may be the emulator's; CLIK is
  MONO2K's kick's click), and so its shortest kicks (decay 20) differ by about 1 dB. Its beatbox kicks (DPRO-BBOX,
  samples) sweep from about 175-315 Hz to 65-100 Hz in 25 ms; MONO2K's PDEP 127 with PDEC 60 sweeps 190 to 80 Hz.
- **The legacy track chain** measured with SOFT (`tools/ref/chain.py` writes the specs, `chain_anal.py` reads them).
  - VOL and LEVL follow squared curves through 127. PAN uses cosine and sine.
    The track clips per channel after pan and before LEVL. The extra range
    in 0.3.3 is specific to MONO4K. The 16-bit input to FX-RING saturates
    at full scale while the mixer and sends keep the extra headroom.
  - DIST: below 64 headroom, 1.35 dB a step; 65–72 nothing; above, a gain into a hard clip whose ceiling falls from
    +5.8 dB to −3.2 dB of a full-scale GND-SIN between 64 and 80. Within 0.15 dB. The ceiling is the machine's own
    and nothing else moves it (`tools/ref/chain_dist21.spec`: sine, saw, saw with subs or unison, one to four
    SWAVE-ENS voices and noise, each at several input levels and DIST 64–127). Driven hard, a saw, the saw with both
    subs and the saw with unison all land within 0.8 dB of each other. One to four voices land within 0.6 dB, and a
    sine at full scale or 15 dB down within 0.9 dB. DIST retains its fixed compensation curve. Its ceiling does not follow
    the input. Between machines the ceilings differ: against GND-SIN's, SWAV-SAW's is 10.5 dB lower, DIGI-WAV's 7.0,
    SWAV-PUL's 2.75, FM+STAT's and VO-6's 1.4; SWAV-ENS's 1.7 and FM+PAR's 0.3 higher; GND-NOIS, SID and FM+DYN clip
    at GND-SIN's. A bass driven past about 80 gains harmonics and almost no level. MONO2K now follows within 1 dB on all
    of these (`regress.py`, group `dist_loud`).

    **Saved patterns with high DIST sound different.** Before this fix, every machine clipped at GND-SIN's ceiling,
    so SWAV-SAW, DIGI-WAV, SWAV-ENS, FM+STAT and VO-6 came out of a hard DIST louder than the Monomachine's (a
    SWAV-SAW bass up to 10.5 dB louder) and were clipped harder. This is a fidelity fix, so patterns are not converted:
    they play as the Monomachine would play them. To get the old sound back, lower DIST until the clip starts where it
    used to (a SWAV-SAW at 88 to 75, a DIGI-WAV at 74 to 66) and raise VOL or LEV by the level lost (here 9.1 and
    1.0 dB).
  - The power test (`tools/ref/power.loop`, `power.py`): one loop on machines both instruments have (a GND-SIN
    kick, a SWAV-SAW bass with both subs driven at DIST 100, a GND-NOIS hat), played on the Monomachine by
    `mm_ref ROM loop DIR` and on MONO2K by `m2k_ref DIR --loop [DRIVE]` with the same controls. The two now match
    within 0.3 dB in rms and in the energy under 120 Hz, and within 0.6 dB on the bass (before the fix, MONO2K's bass
    was 10.7 dB louder).
  - The filter follows the note: a cutoff of 2^((step − 16)/8) × the note, for the HP (BASE) and the LP (BASE + WDTH),
    exact from C1 to C7. The LP is a resonant two-pole (1.35 × the cutoff at LPQ 0, onto it as the Q rises, up to
    Q ≈ 1000 and +54 dB without oscillating), the clip, then two one-poles at 1.55 ×; the HP a resonant two-pole and
    a one-pole at 1.75 ×, 18 dB an octave. Within 0.1 dB (LP) and 0.4 dB (HP, to −44 dB); the resonance within 0.3 %,
    and from Q 96 up both peaks sit 0.18 % under the cutoff, as the Monomachine's do. The filter follows GND-SIN's TUNE
    too (±2 semitones, 3.125 c a step). Its coefficients are exact down to 20 Hz: a low cutoff's damping used to round
    away (at 131 Hz HPQ 127 rang on without decaying).
  - The amp envelope comes after the filter and the drive: a note that decays keeps its distortion, and the
    Monomachine's oscillator keeps feeding the filter between notes.
  - BOFS / WOFS move the cutoff 7·d·|d|/256 steps; the filter envelope runs in straight lines (decay 863 ms at 64,
    ×1.565 every 8 steps; 127 holds).
  - EQ: a band added to the signal, Q 2.2, +36 / −31 dB, its cut the inverse of a boost as deep. SRR: a rate from
    44.1 kHz to 2.8 kHz, the samples joined by straight lines (its images match within 1 dB).
  - The delay: DTIM in 256ths of a note, the send squared, negative keeping the source's side and positive
    ping-pong, feedback DFB / 64, the echoes through a one-pole HP and LP. Its stereo pool is full precision
    with one active line, compacted with two, then sparsely written with more. The CPU guard can shorten tails.

  Known gaps (`tools/ref/regress.py`, each held to its measured size): the Monomachine's HP saturates inside its
  resonance (from about −16 dBFS out at DIST 64, a square through a high-pass) where MONO2K's stays near clean, and
  falls 7–9 dB further an octave under a resonant cutoff; its Q moves with the cutoff (HPQ 96: ~230 at 8.4 kHz, ~160
  at 4.2 kHz), MONO2K takes one value per setting. Tried and set aside: a clip on the two-pole's output with a one-pole
  at the cutoff after it matches the saturated tone (`tools/ref/hpsat.py`: h1 within 0.7 dB, h3 h5 within 1 dB) but
  clips every unresonant drive (a square at the ceiling overshoots the two-pole; the Monomachine passes that); the
  pole alone, appearing from HPQ 24 (`tools/ref/hpfit.py`: four poles fit the resonant skirt on noise at C4), closes
  the passband an octave over a resonant cutoff at C3 but not at C4, where the Monomachine's is level: the shape, like
  the Q, depends on the cutoff. The next candidate: the HP's Q and its skirt pole from a table over HPQ × cutoff (two
  dimensions, an octave a column), fitted on resonant sweeps at several notes, and the saturation inside the
  resonance. Dense use shares delay storage and bandwidth, and times past about 371 ms slow its line clock; SWAV-SAW's top
  harmonics at C7 are 2–6 dB short. Each machine's own level, clean (DIST
  64, group `machine_level`): GND-SIN, SWAV-SAW (alone, with unison, with SUB1 up to 80) and SWAV-ENS within 0.8 dB;
  the three FM+, SID-6581, GND-NOIS and VO-6 within 0.2 dB; SWAV-SAW's sine sub at C1 1.1–1.2 dB under at SUB1 127. DIGI-WAV is not compared:
  it plays MONO2K's own waves, not the DigiPro's. SID's MIX is formula-based and differs from the OS combined-wave table.

Patterns saved before are moved onto each new scale as they load (version 1: the envelope; 5: the chain, each old
setting to the one giving the same Hz, dB or time, the filter placed against the note each track plays most; 6:
GND-SIN's TUNE, which moved a semitone a step, kept to the semitone within the new ±2; 7: SWAV-ENS's page, each
old interval folded into −11..+12 by octaves, one folding to 0 to +12, keeping every chord's notes; its DTUN (a fixed
spread, not the chorus's moving copy), shape, level and sub have no counterpart and reset; a trig the old level
silenced has its intervals locked OFF; an LFO aimed at the old page is cleared, intervals included, since the new axis
has OFF and an octave down in it; 8: the wave bank's choice, MONO2K's 32 for every older pattern; 9: the bus's
controls on their new laws, each old value to the new one that measures the same, HISS by its crackle; 10: FM+STAT's
and FM+DYN's pages, MONO2K's old ones carried over as near as the new pages go, not as they sounded: the old
operators ran in series, the new side by side; each ratio, depth, decay and feedback to the new page's nearest, SWEP
to 1FEN; a lock goes with its parameter where it has a place; 11: SID's page, the first oscillator's wave, duty and
PWM, MODE and the second's interval carried over, WAV2, FINE and MIX without a place).

The bus's controls are MONO2K's own, so their laws are a design choice, made by measurement (`m2k_host DIR --bus`,
`tools/bus_curves.py`: every value of each on a reference loop). Before, most of each range sat past where it was
already intense: GLCH 10 replaced the mix a tenth of the time and DRIV 10 drove it 2.9 dB into the knee; HISS's
crackle came in long before its hiss could be heard; TAPE's wow grew 0.33 c a step to ±42 c; ADPC had three sounds
over 64–127. Now GLCH, DRIV and HISS's crackle put the old 10 at 64 and grow by a ratio a step (0.3 % a sixteenth at
GLCH 1); TAPE puts the old 20 (±6.4 c) at 64; HISS's hiss has its own law (65 dB under the mix at 1, 40 at 64);
ADPC keeps 0–64 and its rate falls continuously above. The format 9 conversion still selects the same values.
MONO4K 0.3.1 adds saturation above DRIV 96 after that conversion. The older recorded bus curves remain
in the test suite for comparison and differ from the current engine.

Pattern format 17 rebuilt the bus's effects at the owner's word ("the glitch sounds intense low", "the reverb always
sounds the same", "the first third of the delay's send does nearly nothing"). The old reverb's damping left little
but a dull 0.2 s burst and a bass rumble at most settings (its octaves over 500 Hz died in 0.2 s from DAMP 64): the new
one is a four-line feedback delay network (Hadamard matrix, two lines turned into each other by a swaying angle,
every recursive product carrying its remainder, asleep once silent), RT60 0.3–24 s with the room's size, DAMP a
one-pole a line giving the top's RT60 1/1–1/30 of the bottom's. The sends (VERB, DSND) are straight in level. GLCH
went from full-level replacements (16 dB under the mix even at 1) to a law in rate, level, length, the dry's share
and the modes (44 dB under at 1). PERFORM's repeats lock to the grid, every effect crossfades in and out, DRIVE holds
its level. Old patterns convert by measurement (`tools/conv17.py`: the reverb to the pair nearest by its octaves'
RT60s and each send by the level that keeps it as loud; GLCH by its glitch's energy and events; the sends' squares to
straight levels); bank A is turned so at build (its reverb's return within 2 dB of the approved, its octaves within 3 dB at 250 Hz and
1 kHz). The delay's send leaves the Monomachine's square there (regress.py's delay_send: XFAIL).

1.5 cut the bus's GLCH (and its SIZE), TAPE and HISS, for the FM-1's time on heavy patterns (the owner: "the
important are: ADPC, reverb, drive"): GLO's GLITCH and VERB pages became one, BUS (DCAY DAMP ADPC DRIV, PERFORM's knobs
too). The pattern keeps their bytes and their conversions, unheard; the tape plays only for PERFORM's WOW, the glitch's
ring only for PERFORM's repeats. The bus costs ~46 Mac instructions a sample less on every bank A pattern, ~161 on A01
(its tape). Bank A's bytes are the same; A01 lost its tape and all four their hiss.

Pattern format 18 adds Grids (ARP's GRIDS and LANES pages: X, Y, CHAOS, its cycle, the three densities, each track's
lane, after the speeds) and the chances 90 60 40 10 % (after the other conditions, so a saved one keeps its number;
a condition past 17's read as ALWAYS, as 17 read it). Older patterns load with no lane followed. A track on a lane
plays the lane's trigs on its own clock: its K-th step since the pattern's start is Grids' step 2 (K mod 16) (RES 16:
Grids' clock at 4 ppqn, a bar) or K mod 32 (RES 32, two bars), CHAOS's byte a hash of the cycle and the part (the
same every PLAY, on every core). GLO > PLAY's MUTE (BAR, the default; NOW): a mute, a solo or an unmute made while
playing waits for the next of the pattern's bars of 16 steps (its start always one).

DIGI-WAV plays either bank, set on SYN's third page (BANK: M2K, MONO2K's 32 waves across WAVE's range as before; M64,
the owner's 64, two WAVE values a wave: an even one is that wave exactly, an odd one between two). The owner's play
without their DC (each cycle's mean, up to -29 % of the peak, taken out at playback, the files and the table kept as
they are): with it a trig stepped, 13-17 dB more under 60 Hz at the onset on OS13, OS36 and OS48; four that would
pass 16 bits so (OS29, OS37, OS48, OS58) play 0.4-1.4 dB down. MONO2K's 32 play as before. Every wave of both
at C2, C4 and C6 (`tools/wave_check.py`): the owner's in tune within 0.2 c, their levels and aliasing within the range
of MONO2K's own (the aliasing of a 256-point table read without a band limit, both banks alike), their thump at a
trig within MONO2K's worst (one of its own, 9.1 dB, kept: saved patterns play it). The
DigiPro waves and BeatBox samples are the OS's data and are not copied: DIGI-WAV plays MONO2K's own waves.

## Credits and licence

GPL-3.0-only. Built on the open FM-1 work: Felucca by Leo Kuroshita (Hügelton Instruments), CS-1, X0X, FoMni, zp12
and the others. Type: Elektron Pixel Font by savingaurora (FontStruct), CC BY-SA 3.0, adapted
(fontstruct.com/fontstructions/show/70152; `assets/fonts/mono2k-pixel`, the owner's `mono2k-font.otf` with its
`license.txt` and `readme.txt`, which travel together), the screen's type; the firmware carries 1-bit renderings of it
(`firmware/gen/m2k_fonts.h`), an adaptation licensed CC BY-SA 4.0, as the 3.0 licence's section 4(b) allows (4.0 is
one-way compatible with GPL-3.0; see `assets/fonts/mono2k-pixel/ADAPTATION.md`). Orbitron by The League of Moveable Type: SIL OFL 1.1
(`assets/fonts/orbitron/OFL.txt`), the wordmark's and the site's. The FM-1's panel geometry as measured for
CoralFlower's emulator. The machines were measured against a Monomachine running in Joe Landers' Monomachine
emulator, [gearmulator-md-mm](https://github.com/joelanders/gearmulator-md-mm) (a fork of Gearmulator by The Usual
Suspects), with the owner's own OS image: measurements only, none of the emulator's code or data is in MONO2K.
Monomachine and Machinedrum are trademarks of Elektron; M-VAVE and FM-1 are trademarks of their owners. MONO2K is not
affiliated with Elektron or M-VAVE.

The DRM- drums' voice design is after the Erica Synths LXR drum voices (lxr-desktop-app, GPL-3.0-only; originally
Julian Schmidt's Sonic Potions LXR): their laws (the sweep, its curve and time, the PM hats, the clap's repeats),
written anew in fixed point and measured against a float model of them; none of its code or transient samples is
here. LXR is Erica Synths' mark.

GRIDS (`firmware/src/m2k_grids.c`) is Émilie Gillet's Grids, Mutable Instruments' topographic drum sequencer
([pichenettes/eurorack](https://github.com/pichenettes/eurorack), `grids/`, GPL-3.0): its 25 nodes of pattern data
and its rules (ReadDrumMap, EvaluateDrums) ported, with credit, to MONO2K's integer core; `tools/ref/grids_ref.py`
holds the port to the original's rules. Grids is Mutable Instruments' name.

PERFORM's bank C (1.12, `firmware/src/m2k_fx.c` `gl_skip`, `bus_colour`): SKIP, CONSOLE and LO-FI are after AFFINE
([InigoHernandez/affine](https://github.com/InigoHernandez/affine), MPL-2.0: `app/dsp/psx.c`), DUCK after CHOPPAH's
overlay (Laurens Profittlich, `app/dsp/ovl.c`): their laws and numbers read from the float code and written again in
MONO2K's integers, none of their code copied.

On the Move alone (`M2K_SPU`), GRIT and the PS1-era reverb (`firmware/src/m2k_spu.c`) are after AFFINE's PS1-era bus
([InigoHernandez/affine](https://github.com/InigoHernandez/affine), `app/dsp/psx.c`, MPL-2.0): its laws (the codec's
CRUNCH, the colour's rates and characters) read and written again in MONO2K's integer core, none of its code. The
sound chip's numbers in them are psx-spx's documented ones ([psx-spx](https://psx-spx.consoledev.net/): the reverb's
nine register sets, its 39-tap resampler, the ADPCM filters, the 4-point gaussian table), copied from its text with
credit (`tools/gen_spu.py`); no ROM, BIOS, SDK or emulator code.

The 64-wave bank (`assets/waves/mono2k64/`) is the project owner's own waveforms, licensed with the project
(GPL-3.0-only) unless the owner says otherwise.

Bank A's parts are MONO2K's own: their sounds were drawn at random and picked by ear, their harmony and craft from
research written up in `docs/composing.md`; the Model:Cycles demos and the IDM references there were measured or read
about, never quoted.
