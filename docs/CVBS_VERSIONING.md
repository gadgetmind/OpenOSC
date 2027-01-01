# CVBS versions

CVBS is versioned separately from its OpenOSC base.

- **CVBS-1.0:** the first shared preview based on OpenOSC v0.24.7,
  published as `cvbs-v0.24.7-20261228`.
- **CVBS-1.1:** validated on the author’s ZT703S; final package prepared from
  the tested CVBS-1.1rc1 firmware on 1 January 2027.
- **CVBS-1.1-WIP01**, `WIP02`, etc.: successive test builds.
- **CVBS-1.1rc1**, `rc2`, etc.: release candidates once features are settled.
- **CVBS-1.1:** the final release after validation.

Firmware filenames identify both versions, the instrument and the language:

`OpenOSC-ZT703S-0247-CVBS-1.1-WIP01-en.OSC`

The WIP number increases for each new packaged test build; an upload retry keeps
the same number. Changed firmware gets a new identifier. Release-candidate
numbering starts at rc1. Updating the OpenOSC base does not, by itself, change
the CVBS version.

Existing release tags and historical installers retain their original names.
When reporting a problem, include the complete firmware filename so both the
CVBS build and OpenOSC base are known.
