# CVBS picture position

CVBS 1.2 adds horizontal and vertical picture-position controls.

During CVBS viewing, Left/Right moves the picture horizontally in 0.1 µs
steps, and Up/Down moves it by one source field line. Hold an arrow to repeat.
L+R centres horizontally; U+D centres vertically. Releasing one key of a reset
chord does not immediately move that axis again. Menu navigation is unchanged.
The temporary notice shows both offsets, positive to the right/down.

Offsets last for this powered session. Enable/Apply in CVBS setup resets both;
Cancel and signal loss leave them alone. They also work on a held record and in
full-screen view. They do not change acquisition, trigger or scope pan settings.

## Defaults and limits

The horizontal windows below are **centred crops**, retaining the previous
widths and filters. These nominal reference values are not a claim that every
analogue source has the same aperture. Vertical defaults remain unchanged.

| Timing family | Start after H leading edge | Width | Manual H trim |
|---|---:|---:|---:|
| 625 (PAL, PAL-N, SECAM) | 11.50 µs | 50 µs | ±1.0 µs |
| 525 (NTSC/J/4.43, PAL-60/M) | 10.63 µs | 50 µs | ±1.4 µs |
| 405, System A | 16.76 µs | 80 µs | ±0.5 µs |
| 819, System E | 9.07 µs | 38 µs | ±0.6 µs |

The small horizontal ranges use the spare active aperture around the existing
crop. They deliberately stop before sync/burst or the next line; this is a
centering trim, not unrestricted horizontal panning. The source raster, rather
than the colour carrier, selects the window. PAL/NTSC, SECAM and mono receive
the same sample window.

Vertical trim is ±32 field lines. Normal view may reveal the additional bottom
lines already available in full-screen view. Unavailable top/bottom margins
are black. An adjusted window never wraps into another field or exposes VBI,
teletext or caption rows. It does not increase the capture budget. A short held
record may therefore show more blank margin when adjusted than when centred.

References: [ITU-R BT.1700](https://www.itu.int/rec/R-REC-BT.1700-0-200502-I/en)
(and its accompanying SMPTE 170M-2004, NTSC timing tables), and
[CCIR 1982 Volume XI Part 1, Report 624-2](https://search.itu.int/history/HistoryDigitalCollectionDocLibrary/4.281.43.en.1013.pdf),
Tables 1-1/1-2 and Figure 2-2 for Systems A/E. The 625 representative aperture
is 10.5–62.5 µs; 525 is 9.2–62.056 µs; 405 uses the permitted range's midpoint;
819 uses the later CCIR 8.4 µs nominal start.

## System E vertical sync

819-line video uses a single broad 20 µs V pulse per field, without an
equalising-pulse train. The decoder accepts this with 819 H-sync widths and
frequency and two V boundaries 409.5 lines apart. It still accepts the earlier
six-pulse generator waveform during the transition. PAL/NTSC/405 multi-pulse
requirements remain in force. An isolated broad pulse, wrong width or wrong
field spacing does not establish System E lock.

The single-pulse and earlier generator waveforms are covered by host tests.
Feedback from independent 819-line sources is especially welcome.
