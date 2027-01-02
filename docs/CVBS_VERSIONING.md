# CVBS versions

CVBS is versioned separately from its OpenOSC base.

- **CVBS 1.0:** the first shared preview based on OpenOSC v0.24.7,
  published as `cvbs-v0.24.7-20261228`.
- **CVBS 1.1:** expanded format support, picture quality and capture performance,
  based on OpenOSC v0.24.7.
- **CVBS 1.2:** picture positioning, sync and Fast-mode stability fixes,
  based on OpenOSC v0.24.9.

Firmware filenames identify the instrument, OpenOSC base, CVBS version and language:

`OpenOSC-ZT703S-0249-CVBS-1.2-en.OSC`

Development builds append `-WIP01`, `-WIP02`, etc.; release candidates use
`1.2rc1`, `1.2rc2`, etc. A changed test build gets a new identifier; an upload
retry keeps its identifier. Existing release tags and installers keep their names.
Updating the OpenOSC base does not, by itself, change the CVBS version.

When reporting a problem, include the complete firmware filename so both the
CVBS build and OpenOSC base are known.
