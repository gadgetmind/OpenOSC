# CVBS view: settings and limits

See the [README](../README.md) for installation, supported formats and controls.
CVBS 1.2 is a diagnostic preview; its update rate is independent of the source's
field rate. EYE, waveform views and Video Trigger remain separate features.

## Acquisition

Enable/Apply selects one input, 1X, 500 mV/div, 500 µs/div, 512K points and
**Analyze → Acquisition → Deep memory → Longer record**. Coupling and vertical
offset are retained; match the probe factor to the actual connection.
Cancel leaves the applied settings unchanged. Enable/Apply preserves HOLD, so
resume acquisition to obtain samples using the new settings.

| CPU/ADC mode | Approximate rate with the recommended settings |
|---|---:|
| 200/100 MHz | 12.5 MS/s |
| 250/125 MHz | 12.5 MS/s |
| 280/140 MHz | 12.727 MS/s |
| 360/90 MHz | 12.857 MS/s |

CVBS never changes the CPU clock. At 360/90 it uses the tested inverted ADC
clock edge for this acquisition plan; at other supported modes it uses Normal.
This follows clock changes at a safe capture start and applies on startup into
a saved CVBS view. Ordinary acquisition's clock policy returns on exit.

The initial long record establishes video timing. Qualified PAL/NTSC-family and
SECAM captures can then overlap acquisition and decoding in two guarded slots.
Both Fast and HQ benefit. Unsupported capture plans and uncertain timing use
serial acquisition; 405/819-line acquisition remains serial.

Ordinary scope trigger searching/waiting is bypassed in CVBS. There is no need
to configure Video Trigger or find a particular trigger voltage. Saved trigger
settings remain available when returning to the ordinary scope view.

Only the selected input should be enabled. Enabling both changes the capture
plan and can reduce the per-channel rate below that needed for colour. Arbitrary
timebases and record depths are not guaranteed to work. If settings have changed,
reopen CVBS setup and Apply; if changing source on HOLD, resume to capture it.

On exit, Record memory and Deep memory return to their values before Enable/Apply,
except for either setting subsequently edited by the user. This undo lasts for
the powered session; it does not restore values from before a restart.

## Picture and readouts

Colour HQ is the startup default; quality selection lasts for the session.
Fast favours responsiveness. HQ uses more filtering and combines the source
lines covered by a preview row, preserving thin detail and reducing flicker.
PAL/NTSC Colour HQ also uses selective line-to-line chroma filtering to reduce
false colour. Fast selects lines consistently despite small sync-timing changes,
but accepts either interlaced field; thin horizontal detail may still shimmer
or change between fields. SECAM uses its own FM colour decoder. Mono modes still identify
colour encoding when evidence is available.

HQ prefers Field 1 on interlaced input. Its `/1` suffix is a preference, not a
claim that every accepted capture is that field; `?` indicates fallback. The
wait is bounded, and unknown/progressive inputs do not wait for a preferred
field. Confirmed progressive signals omit the suffix. `*` means colour was
requested but the current picture was decoded as monochrome.

Full screen hides the status bar, information and soft-key labels; F1 returns
to the normal view. It includes additional bottom picture rows, so it can cost
more processing. For PAL/NTSC-family full-screen pictures, incomplete records
are rejected rather than joining the bottom from a neighbouring field. Switching
to full screen on an older held short capture may require a fresh RUN capture.
Vertical blanking and caption lines are excluded. This is not full-frame
interlace reconstruction.

Use the arrows to trim picture position. Hold L+R to reset horizontal position
and U+D to reset vertical position. Enable/Apply also resets both axes; Cancel
does not. See [picture position](CVBS_POSITION.md) for details.

REL cycles video information rather than the ordinary Measurements selection:
colour identity/lock, line frequency, vertical timing, raster family and scan
type. Interlaced/progressive identification needs consistent observations from
multiple distinct records. HOLD redraws do not add evidence. `525/60` includes
nominal 59.94 Hz sources. Scan timing alone does not establish colour encoding.

A usable short capture can show **Partial** without proving vertical timing.
Brief partial captures may retain recently established timing; sustained partial
captures clear it. Source/context changes and loss of usable sync clear stale
information. “Waiting for field” means decoding found no usable field; it does
not establish whether an electrical signal is absent.

The status bar shows RUN/STOP and the displayed record's input/sample rate.
The FPS counter counts fresh pictures presented, averaged over about one second;
UI redraws and repeated processing of a held capture do not count. HOLD or signal
loss settles to zero. Wi-Fi activity and other work can affect update rate.
Auto Range is disabled for both tap and hold in CVBS.

## Limits and testing

- NTSC-J requires manual selection to choose zero black setup; Auto cannot
  reliably distinguish it from NTSC-M. PAL-N denotes combination-N at 3.582056 MHz.
- SECAM-625 colour requires line identification. Field-identification-only
  sources are not supported.
- Complete interlaced-frame reconstruction, brightness/contrast/hue controls
  and calibrated video-level measurements are not implemented.
- Tested on the author’s ZT703S. Development testing includes a PAL
  camera and generated PAL/NTSC variants, SECAM and legacy monochrome. Independent
  sources and other hardware still need wider testing.

Public host regressions synthesize signals; no camera RAWs or personal recordings
are required or included. They exercise sync, colour, scan evidence, source
changes, partial/wrapped captures, buffer guards and settings restoration. Host
performance is not a measurement of hardware FPS.

## Building and host checks

The normal source configuration enables field synchronization and guarded
capture overlap. Profiling, flow trace and ADC experiment controls default off.
The user FPS display is retained. No private configuration is required.

English-only ZT703S firmware:

```sh
OPENOSC_RELEASE_LANGUAGE=en pio run -e firmware
```

Selected host checks (with the normal PlatformIO native dependencies installed):

```sh
OPENOSC_RELEASE_LANGUAGE=en pio test -e native -f test_cvbs_poc -f test_cvbs_memory -f test_video_phase_lock -f test_footer_pages
OPENOSC_RELEASE_LANGUAGE=en pio test -e native_ui -f test_ui_plot_scale
python3 scripts/i18n.py check
python3 scripts/test_ui_screens.py
python3 scripts/test_cvbs_scpi.py
```

The last command builds a diagnostic parser test on the host; it does not enable
trace commands in the released firmware. The published installer is English-only;
UI layout checks cover the repository's supported locales separately.
