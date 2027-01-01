#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Independent line-domain fixtures inspired by Nikonist's Video UI tests:
// 63.8-us H timing, one V train, a sharp bar, white->black and stripe placement.
// Unlike a relabelled sample-rate test, every edge is sampled at the requested Fs.
namespace video_fixture {
enum class Picture { Bar, White, Black, Stripe };
inline std::vector<uint16_t> make(uint32_t rate, uint32_t count, double lineSeconds,
                                unsigned frameLines, double start, Picture picture,
                                bool jitter=false, double horizontalPhase=0) {
    std::vector<uint16_t> data(count);
    for (uint32_t i=0;i<count;++i) {
        const double t=start+double(i)/rate;
        double frame=t;
        if (frameLines) {
            frame=std::fmod(t,frameLines*lineSeconds);
            if (frame<0) frame+=frameLines*lineSeconds;
        }
        const int line=int(std::floor(frame/lineSeconds));
        double x=frame-line*lineSeconds;
        if(horizontalPhase) x=std::fmod(x+(1-horizontalPhase)*lineSeconds,lineSeconds);
        if (jitter && line>=3) x-=.1e-6*std::sin(line*1.7);
        const bool vertical=frame>=0 && frame<3*lineSeconds;
        int code=-30;
        if (vertical ? std::fmod(frame,lineSeconds/2)<lineSeconds/2-4.7e-6 : x>=0 && x<4.7e-6)
            code=-60;
        else if (!vertical && x>=12e-6 && x<60e-6) {
            const bool bright=picture==Picture::White ||
                (picture==Picture::Bar && x>=30e-6 && x<33e-6) ||
                (picture==Picture::Stripe && line>=120 && line<130);
            if (bright) code=65;
        }
        data[i]=uint8_t(int8_t(code));
    }
    return data;
}
} // namespace video_fixture
