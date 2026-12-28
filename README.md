# OpenOSC CVBS preview

View a composite video picture directly on your scope, with signal timing and
colour-system information. This experimental branch is based on **OpenOSC
v0.24.7** and is available for testing; it is not an official OpenOSC release.

**[Download the English-only ZT703S firmware](https://github.com/gadgetmind/OpenOSC/releases/tag/cvbs-v0.24.7-20261228)** ·
**[Detailed CVBS guide](docs/CVBS_VIEW.md)** ·
**[Upstream OpenOSC and user documentation](https://github.com/bve/OpenOSC)**

## Install and start

For a ZT703S already running OpenOSC, copy the downloaded `.OSC` to
`/openosc/UPDATE` and install through Recovery. For first-time installation, see
[the upstream installation guide](https://github.com/bve/OpenOSC/wiki/Installation).

Open **Analyze → Display → View → CVBS**, select **CH1 or CH2** and
**Auto, PAL or NTSC**, then choose **Enable**. This applies the capture settings
listed below. Resume acquisition if the scope is on HOLD.

The same menu route reopens setup with **Apply**. Leaving CVBS restores the
previous Record memory and Deep memory settings for that powered session,
unless you have subsequently changed them manually.

## Controls

- **F2:** cycle Auto / PAL / NTSC colour-system selection.
- **F3:** cycle Fast / Off / HQ colour rendering. Off displays greyscale;
  an asterisk indicates fallback to greyscale when colour cannot be decoded.
- **Short power/REL press:** cycle signal information, including colour lock,
  line frequency, timing family and detected scan type.
- **HOLD:** freeze the capture and picture.

## Supported signals and testing

**This v0.24.7 build has been tested successfully on a ZT703S with a live
625/50 interlaced PAL camera.** CH1/CH2 operation, source reconnection, view
switching and memory-setting restoration have also been tested during development.

PAL and NTSC-M colour, greyscale, short-record previews and 240p/288p timing are
supported. NTSC-M and progressive signals have been tested with synthetic data;
real-source testing is still needed. SECAM, other PAL/NTSC colour variants,
405/819-line video and deinterlacing are not currently supported.

The picture is intended for signal diagnosis, rather than use as a television.
See the [CVBS guide](docs/CVBS_VIEW.md) for detailed limitations.

## Discussion

Share test results, ask questions and suggest improvements in the
[Composite video (CVBS) analyzer discussion](https://github.com/bve/OpenOSC/discussions/754).
Please mention that you are testing the **gadgetmind built-in CVBS preview** and
include your firmware version so it can be distinguished from the plugin and
other builds.

## Feedback and RAW captures

Please report the firmware filename, scope model, CPU/ADC clock, source format,
selected input, acquisition settings and what happened. Testing with different
video sources is particularly welcome. Use non-personal test patterns for
shared screenshots or recordings.

When sending RAW captures, use:

- **500 mV/div** and **500 µs/div**, with only the capture channel enabled.
- **Record memory → 512K points**.
- **Analyze → Acquisition → Deep memory → Longer record**.

Choosing **Enable/Apply** in this branch's CVBS setup applies these settings for
you, along with a **1X probe factor**; match this to the actual connection.
Resume acquisition after applying the settings, then press **HOLD** and save
the RAW file while still in CVBS view. Applying settings to an already-held
capture does not change its recorded samples.

## Credits and licence

Thanks to the OpenOSC contributors and to Nikonist: the capture and
shared-memory approach builds on the EYE view. General OpenOSC features,
installation, safety guidance and support information are maintained in the
[upstream project](https://github.com/bve/OpenOSC) and its
[user guide](https://github.com/bve/OpenOSC/wiki).

[GNU GPL v3.0](LICENSE). Third-party components retain their own licences.
