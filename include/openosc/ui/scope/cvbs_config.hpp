#pragma once
#if defined(OPENOSC_LITE)
#define OPENOSC_CVBS_FIELD_LOCK 0
#define OPENOSC_CVBS_CAPTURE_SYNC 0
#define OPENOSC_CVBS_OVERLAP 0
#define OPENOSC_CVBS_OVERLAP_360 0
#endif
// Production CVBS acquisition: retain bounded field selection and guarded
// overlapping capture. These are functional paths, not diagnostic switches.
#ifndef OPENOSC_CVBS_FIELD_LOCK
#define OPENOSC_CVBS_FIELD_LOCK 1
#endif
#ifndef OPENOSC_CVBS_CAPTURE_SYNC
#define OPENOSC_CVBS_CAPTURE_SYNC 1
#endif
#ifndef OPENOSC_CVBS_OVERLAP
#define OPENOSC_CVBS_OVERLAP 1
#endif
#ifndef OPENOSC_CVBS_OVERLAP_360
#define OPENOSC_CVBS_OVERLAP_360 1
#endif
// Optional developer instrumentation is absent from normal firmware builds.
#ifndef OPENOSC_CVBS_PROFILE
#define OPENOSC_CVBS_PROFILE 0
#endif
#ifndef OPENOSC_CVBS_FLOW_TRACE
#define OPENOSC_CVBS_FLOW_TRACE 0
#endif
#ifndef OPENOSC_ADC_TIMING_TEST
#define OPENOSC_ADC_TIMING_TEST 0
#endif
