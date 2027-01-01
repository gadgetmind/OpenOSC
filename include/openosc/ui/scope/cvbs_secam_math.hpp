#pragma once
#include <cstdint>
namespace openosc::plot::cvbs_secam {
// Q10 atan over [0,1], sampled at 1/128. Linear interpolation replaces the
// WIP28 polynomial's dependent multiplies. 258 flash bytes, no FP or wide math.
// Maximum difference from that polynomial is two Q10 units (0.112 degrees).
inline int phaseAngle(int ratio) {
    static constexpr uint16_t angles[] = {
        0,8,16,24,31,39,47,55,63,71,79,87,
        95,103,111,119,127,135,143,150,158,166,174,182,
        189,197,205,212,220,228,235,243,250,258,265,273,
        280,288,295,302,310,317,324,331,339,346,353,360,
        367,374,381,388,395,402,408,415,422,429,435,442,
        448,455,461,468,474,481,487,493,500,506,512,518,
        524,530,536,542,548,554,560,566,571,577,583,589,
        594,600,605,611,616,622,627,632,638,643,648,653,
        658,663,669,674,679,684,688,693,698,703,708,712,
        717,722,726,731,735,740,744,749,753,758,762,766,
        770,775,779,783,787,791,795,799,803,
    };
    const unsigned magnitude=unsigned(ratio<0 ? -ratio : ratio);
    const unsigned index=magnitude>>3, fraction=magnitude&7;
    const int angle=angles[index]+(fraction ? (int(angles[index+1])-angles[index])*int(fraction)/8 : 0);
    return ratio<0 ? -angle : angle;
}
} // namespace openosc::plot::cvbs_secam
