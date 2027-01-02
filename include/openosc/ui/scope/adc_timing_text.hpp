#pragma once
#include "openosc/acquisition/adc_timing_test.hpp"
#include <cstdio>

namespace openosc::plot {
// Engineering-only text, compiled out of normal firmware with the trial.
inline void adcTimingText(const scope::AdcTimingTest &test,bool picture,char (&next)[64],char (&actual)[64]) {
    using Test=scope::AdcTimingTest;
    const auto selected=Test::choice(test.requested());
    std::snprintf(next,sizeof next,"ADC next %u/%u %s %+d | REL next",test.requested()+1,test.count(),
                  selected.inverted ? "Inv" : "Norm",int(selected.shift));
    const auto tag=picture ? test.picture() : test.active().tag;
    if(!tag.known) {
        std::snprintf(actual,sizeof actual,"%s timing unknown",picture ? "Image" : "Waiting;");
    } else if(!tag.eligible) {
        std::snprintf(actual,sizeof actual,"%s factory (trial inactive)",picture ? "Image" : "Waiting;");
    } else {
        const auto applied=Test::choice(tag.choice);
        if(picture) {
            const unsigned khz=test.pictureRate()/1000;
            std::snprintf(actual,sizeof actual,"Image %u/%u %s %+d %u.%03uM",unsigned(tag.choice)+1,tag.count(),
                          applied.inverted ? "Inv" : "Norm",int(applied.shift),khz/1000,khz%1000);
        } else {
            std::snprintf(actual,sizeof actual,"Waiting; setup %u/%u %s %+d",unsigned(tag.choice)+1,tag.count(),
                          applied.inverted ? "Inv" : "Norm",int(applied.shift));
        }
    }
}
}
