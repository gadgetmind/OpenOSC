# CVBS picture view

**Analyze → Display → View → CVBS** shows a 256 × 144 diagnostic picture from
the selected input (CH1 or CH2). It supports greyscale, PAL and NTSC-M colour, and reports basic signal
timing. The waveform views, Eye and Video Trigger remain separate features.

## Setup and controls

Select **Analyze → Display → View → CVBS** to open one setup screen:

- **Enable** applies the settings and closes the menu onto the CVBS picture.
- **Source** selects CH1 or CH2; only the chosen input will be enabled.
- **Colour system** selects Auto (default), PAL or NTSC. The selected system
  must still pass burst/carrier validation; forcing it does not manufacture a
  lock or permit unsupported standards. Measured scan timing remains independent.

The notice below the choices lists the applied acquisition settings: selected
input only, 1X probe, 500 mV/div, 500 µs/div, **Record memory = 512K points** and
**Deep memory = Longer record**. Trigger source follows the selected input.
Coupling, vertical offset, trigger type and trigger mode remain unchanged.
Match 1X to the actual connection. Enable preserves HOLD; resume to acquire a
fresh record if needed. Source/system choices are drafts until Enable. Back
cancels the whole setup without changing the applied settings.

**Analyze → Display** keeps its usual name and View entry. While CVBS is active,
selecting **View → CVBS** again reopens the same screen with **Apply** at the top.
Apply reapplies the listed settings,
including 500 mV/div on the selected source, avoiding an old CH2 range that clips
the video. The source and system choices are saved with the plot/theme options.

Leaving the CVBS View restores the previous **Record memory** and **Deep memory**
settings from before Enable/Apply. Later manual edits to either setting
are retained, independently. Restoration preserves HOLD and waits if a transfer
temporarily owns the capture. Cancelling setup does not arm a
restore. The previous values are kept for this powered session only; restarting
in a saved CVBS view does not recover settings from before the restart.

A higher CPU clock can give faster updates; CVBS never changes it automatically.
The latest bounded-recovery build has been tested with the same noisy PAL camera
at 200, 250, 280 and 360 MHz. The user reports stable colour at all four and more
than 10 FPS at 280/140 MHz. CH2 was confirmed working after matching its range to CH1; the combined SETUP2
setup was also confirmed working. The integrated v0.24.7 build has since been
confirmed working on the ZT703S with the live 625/50 PAL source.

Enabling both inputs splits the record budget and changes the acquisition plan.
At the recommended timebase this can lower the per-channel sample rate below the
colour decoder's 12 MS/s minimum, while greyscale remains usable. For example,
at 280 MHz and 500 µs/div the acquisition planner gives 12.727 MS/s with one
input, but 6.364 MS/s with two. Enable/Apply therefore disables the unused input. Switching while on HOLD cannot manufacture a
record for a previously disabled input: resume acquisition to see that input.

The decoder finds sync in the captured record; it does not require a hardware
Video Trigger. Auto trigger can provide records even without a trigger event.
Normal or Single mode still needs a suitable hardware trigger to acquire a
record. At the tested 12.5 MS/s, 512K points cover about 42 ms, enough for two
consecutive field boundaries and a complete field between them.

- **F2** cycles **Auto → PAL → NTSC → Auto**. It changes the same saved colour-system
  choice as setup, without reapplying acquisition settings. It also works on HOLD.
- **F3** cycles **Fast → Off → HQ → Fast**. Fast is the startup default. Off
  displays greyscale; colour identification still runs. HQ uses a longer filter.
  An asterisk means colour was requested but the picture fell back to greyscale.
- A short press of the **power/REL button** cycles the normal readout area.
  CVBS supplies its own signal readouts instead of the selected Measurements.
- **HOLD** freezes the capture and picture. F4 remains **Analyze / CVBS**.
- The view saves through the normal plot/theme settings and returns after
  normal power-off and restart. Colour quality is a session choice. Older
  firmware loads these plot settings as Y-T.

The readouts show PAL/NTSC when supported burst evidence identifies the colour
system, lock status, horizontal frequency and approximate vertical frequency
(`V~`). The other page shows the 625/50 or 525/60 timing family and **Interlaced**
when multiple records agree. Whole-line 262/263- and 312/313-line sources can
instead show **240p / 288p** and **Progressive** after three distinct agreeing
records. Reprocessing a held record does not add evidence. The 525/60 label
includes nominal 59.94 Hz signals.
Timing family alone does not identify colour encoding. Missing evidence is
reported as unknown; an absent burst does not prove the source is monochrome.
Loss of usable sync shows **CVBS: waiting for field**.

A shorter record with one usable vertical-sync train can show a **Partial**
preview. It uses the portions before and after that boundary in the same
capture, clears unavailable rows, and never fills them from an older picture.
Joining adjacent field portions can show a seam on motion; it is not
deinterlacing. H and supported burst encoding can still be identified, but V
rate, raster and scan type remain unknown without two usable boundaries.
Longer record remains the recommendation for complete timing information.

## Tested scope and current limits

PAL greyscale/colour, source loss/reconnection, Off/HQ/Fast, view switching and
saved-view restart have been exercised on a ZT703S with a live 625/50 CCTV camera.
NTSC-M, 240p/288p and the new short-record handling have host-side coverage, not
new physical-source tests. A locally held 22.5 MS/s PAL failure record also
produced a partial mono or colour preview; camera recordings are not distributed with this branch.
The picture below is a camera view of a hand-held printed Test Card F, not a
calibrated video generator. Its frame-rate reading is illustrative.

![ZT703S displaying a PAL camera view of a printed Test Card F](../.github/images/cvbs-test-card.png)

SECAM, PAL-M/N/60, NTSC 4.43, 31 kHz 480p/576p and deinterlacing are not
implemented. NTSC colour currently assumes NTSC-M's 7.5 IRE black setup;
zero-setup sources decode with a black-level error. Burst cannot establish the
source's black setup, and there is not yet a user control for it.
Brightness/contrast/hue controls and calibrated video-level measurements are
also future work. Other scope models and a wider range of real sources need
testing. The initial acquisition settings intentionally constrain sample rate
and record duration; arbitrary timebases or two-channel captures may not decode.

## Implementation and host checks

The decoder uses `FrameView` for corrected samples in linear, banked and wrapped
captures. Its bounded sync scan, line selection and PAL/NTSC colour path use
existing plot storage and two transient FFT scratch buffers; CVBS, FFT and Eye
are mutually exclusive projections. Ordinary measurement jobs are suspended in
CVBS. No full-resolution video frame is allocated separately.

The 1 KiB level-acquisition histogram resides in the plot's AXI workspace and
is cleared before use; it has no flash initializer. The steady-state sync and
picture loops are unchanged by that placement, preserving the 48 KiB DTCM stack
reserve on current main.

The normal builds disable `OPENOSC_CVBS_PROFILE`. Defining it as 1 enables the
optional stage timings. The decoder tests generate pulse schedules and picture
patterns locally, including partial vertical sync, short records, whole-line
240p/288p timing, burst phase/frequency errors, modest noise/hum, black setup,
live source changes and capture-layout cases. These need no camera recording.
The public regression suite uses generated signals only; no camera RAWs,
SCPI sample dumps or personal recordings are included. These host checks do not
run as part of a firmware build.

```sh
OPENOSC_RELEASE_LANGUAGE=en pio test -e native -f test_cvbs_poc -f test_cvbs_memory -f test_video_trigger -f test_footer_pages
OPENOSC_RELEASE_LANGUAGE=en pio test -e native_ui -f test_ui_plot_scale
python3 scripts/i18n.py check
python3 scripts/test_ui_screens.py
```

Host decoder time does not measure Cortex-M7 cycles, acquisition latency or
instrument FPS. Hardware checks and synthetic coverage are reported separately.
