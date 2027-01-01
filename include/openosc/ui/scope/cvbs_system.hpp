#pragma once
#include <cstdint>
namespace openosc::plot::cvbs_colour {
// Scan timing, burst encoding and black setup are independent. Values 0..2
// preserve existing saved settings. NTSC-J is explicit: setup is not detectable
// from burst, so Auto reports NTSC and uses its legacy 7.5-IRE setup.
enum class System : uint8_t { Unknown, Pal, Ntsc, NtscJ, Pal60, Ntsc443, PalM, PalN, Secam, SystemA, SystemE };
// Legacy monochrome systems are timing identifications, not colour overrides.
constexpr unsigned SystemCount=9;
inline const char *name(System value) {
    constexpr const char *names[]={"CVBS","PAL","NTSC","NTSC-J","PAL-60","NTSC4.43","PAL-M","PAL-N","SECAM","405-A","819-E"};
    return names[unsigned(value)<sizeof(names)/sizeof(names[0]) ? unsigned(value) : 0];
}
}
