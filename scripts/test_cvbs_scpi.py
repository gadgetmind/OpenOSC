"""Run the optional CVBS trace parser integration under ASan/UBSan.

Requires g++ and the Unity dependency installed by PlatformIO's native tests.
This builds a host test only; it does not enable diagnostics in firmware.
"""
from pathlib import Path
import subprocess,os
tree=Path(__file__).resolve().parents[1]
root=tree/'build/tests/cvbs_scpi'
root.mkdir(parents=True,exist_ok=True)
unity=tree/'.pio/libdeps/native/Unity/src'
if not (unity/'unity.c').is_file():
    raise SystemExit('Install native test dependencies with PlatformIO before running this test.')
sources=['test/test_cvbs_scpi/test_cvbs_scpi.cpp','src/scpi/engine.cpp','src/scpi/system.cpp','src/scpi/parser.cpp','src/scpi/header.cpp','src/scpi/errors.cpp','src/measurement/dmm/function.cpp']
flags=['g++','-std=c++17','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-fno-access-control','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-fsanitize=address,undefined','-fno-sanitize-recover=all','-DOPENOSC_BOARD=703','-DOPENOSC_CVBS_PROFILE=1','-DOPENOSC_CVBS_FLOW_TRACE=1','-I'+str(tree/'include'),'-I'+str(tree/'vendor/cmsis_dsp/Include'),'-I'+str(tree/'vendor/cmsis'),'-I'+str(unity)]
subprocess.run(flags+[str(tree/s) for s in sources]+[str(unity/'unity.c'),'-o',str(root/'cvbs_scpi')],check=True)
subprocess.run([str(root/'cvbs_scpi')],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},check=True)
