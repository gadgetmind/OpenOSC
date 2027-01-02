# OpenOSC CVBS

See the picture, identify the signal, and diagnose composite-video sources directly
on your oscilloscope—from old games consoles and cameras to vintage TV equipment.

**CVBS 1.2** adds a dedicated **CVBS view** to **OpenOSC v0.24.9 (FULL)**.
It is intended as a diagnostic video monitor, with live pictures and signal
information, rather than a replacement for a television.

**[Firmware downloads](https://github.com/gadgetmind/OpenOSC/releases/tag/cvbs-1.2)** ·
**[CVBS guide](docs/CVBS_VIEW.md)** ·
**[Discussion](https://github.com/gadgetmind/OpenOSC/discussions)** ·
**[OpenOSC documentation](https://github.com/bve/OpenOSC/wiki)**

## What it supports

- **PAL and NTSC colour**, including NTSC-J, PAL-60, NTSC4.43, PAL-M and PAL-N.
- **SECAM-625 colour** using line identification.
- **405/50 System A and 819/50 System E monochrome**, plus 240p/288p signals.
- **CH1 or CH2**, automatic colour-system detection and manual selection.
- **Mono Fast, Mono HQ, Colour Fast and Colour HQ**, with Colour HQ the default.
- **Full-screen picture**, live timing/scan information and a fresh-picture FPS counter.
- **Picture-position controls** to centre sources with different timing or framing.

HQ favours fine detail and a steady picture; Fast favours responsiveness. Fast can
still show thin horizontal lines changing as it captures alternate interlaced
fields. Choose HQ when this is distracting.

## Install and start

The supplied `.OSC` is **English-only, for the ZT703S**. With OpenOSC already
installed, copy it to `/openosc/UPDATE` and install through Recovery. For initial
OpenOSC installation, follow the [upstream guide](https://github.com/bve/OpenOSC/wiki/Installation).

1. Connect the composite signal to **CH1 or CH2**.
2. Open **Analyze → Display → View → CVBS**.
3. Select the connected channel, leave **System** on **Auto**, and choose **Enable**.
4. Resume acquisition if the scope is on HOLD.

Enable sets **1X, 500 mV/div, 500 µs/div, 512K points and Longer
record**, with only the selected channel enabled. Match the probe factor to your
physical connection. Reopen the same setup menu and choose **Apply** to restore
these settings if needed. CVBS works with the supported CPU clock modes and
does not change your clock selection.

Leaving CVBS restores the previous Record memory and Deep memory settings for
that powered session, unless you subsequently edited them yourself.

## Controls

| Key | In CVBS view |
|---|---|
| **F1** | Toggle full-screen picture |
| **F2** | Cycle colour system; use this if Auto chooses incorrectly |
| **F3** | Cycle the four picture-quality modes |
| **REL / short power press** | Cycle signal information |
| **HOLD** | Freeze or resume capture |
| **Auto Range** | Disabled, including long press |
| **Arrows** | Fine picture-position trim; hold to repeat |
| **L+R / U+D** | Reset horizontal / vertical position |

Position adjustments last for the session; **Enable/Apply** resets both axes.
See the [position guide](docs/CVBS_POSITION.md) for limits and details.

A `*` beside a colour mode means fallback to monochrome. HQ's `/1` indicates a
preferred interlaced field; `?` indicates a fallback picture. Confirmed progressive
signals omit the field suffix. “Waiting for field” means no usable field was
found—not necessarily that no electrical signal is present.

## Testing and limitations

Tested on a ZT703S with a PAL camera and a multi-format test-pattern generator.
Results from other sources and hardware are welcome. This is a diagnostic
preview, not a calibrated video analyser.

NTSC-J needs manual selection because Auto cannot reliably distinguish its black
level from NTSC-M. PAL-N denotes the 3.582056 MHz combination-N variant.
SECAM field-identification-only sources and full interlaced-frame reconstruction
are not supported. Picture rate depends on format, quality, clock and other scope
activity; Fast trades some detail for speed.

## Feedback and recordings

Use [Discussions](https://github.com/gadgetmind/OpenOSC/discussions) for questions,
ideas and test results—no issue or PR is required. Include the firmware filename,
scope model, CPU/ADC mode, input format, selected channel and quality mode.

For a RAW recording, use **Enable/Apply**, resume capture, then press **HOLD** and
save the RAW while still in CVBS view. The settings above should be used; changing
settings after HOLD does not alter an existing recording. Share non-personal test
patterns wherever possible.

Thanks to the OpenOSC contributors and Nikonist, whose EYE view informed the
capture and shared-memory approach. General scope operation is covered by the
[upstream project](https://github.com/bve/OpenOSC).

[GNU GPL v3.0](LICENSE). Third-party components retain their own licences.
