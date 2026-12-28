// Host-side CVBS decoder checks. Pulse positions and widths follow the PAL
// synthetic video-trigger fixture; picture content is an added test pattern.
#include "openosc/ui/scope/cvbs_poc.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include <unity.h>
#include "openosc/acquisition/spectrum.hpp"
#include <new>
#include <cstring>
#include <cstdio>
#include <random>
#include "timing_fixture.hpp"

using namespace openosc;
using namespace openosc::scope;
namespace cvbs = openosc::plot::cvbs_poc;
using ColourSystem = openosc::plot::cvbs_colour::System;

namespace {
constexpr uint32_t Rate = 10000000, Count = 512 * 1024;
struct Standard { double line; unsigned lines; };
constexpr Standard Pal{64e-6,625}, Ntsc{1001.0/15750000,525};

// Two vertical sync groups per frame, including equalising pulses; image is
// three broad vertical grey bars. Time is absolute so captures can start at
// any phase, including halfway through a broad pulse.
std::vector<uint16_t> capture(double start, uint32_t count = Count, Standard standard=Pal,
                              uint32_t rate=Rate, bool omitLine=false) {
    const double Line=standard.line, Frame=standard.lines*Line;
    std::vector<uint16_t> data(count);
    for (uint32_t i=0; i<count; ++i) {
        const double t=start+double(i)/rate;
        const double line=std::fmod(t,Line)/Line;
        const int8_t v = line < .19 ? -10 : line < .46 ? 0 : line < .72 ? 30 : 60;
        data[i]=uint8_t(v);
    }
    auto pulse = [&](double at, double width) {
        const int64_t a=std::max<int64_t>(0, std::ceil((at-start)*rate));
        const int64_t b=std::min<int64_t>(count, std::ceil((at+width-start)*rate));
        if (a<b) std::fill(data.begin()+a,data.begin()+b,uint8_t(-60));
    };
    for (int f=-1; f<6; ++f) {
        const double origin=f*Frame;
        auto add=[&](double from,double to,double step,double width) {
            for(double l=from;l<=to+1e-9;l+=step) pulse(origin+(l-1)*Line,width);
        };
        // Pulse schedules from test_video_trigger. Broad pulses are 27.3 us;
        // equalising pulses 2.35 us, horizontal sync 4.7 us.
        if (standard.lines!=525) {
            add(1,3,.5,27.3e-6); add(3.5,5.5,.5,2.35e-6);
            if (omitLine) { add(6,99,1,4.7e-6); add(101,310,1,4.7e-6); }
            else add(6,310,1,4.7e-6);
            add(311,313,.5,2.35e-6); add(313.5,315.5,.5,27.3e-6);
            add(316,318,.5,2.35e-6); add(319,623,1,4.7e-6); add(623.5,625.5,.5,2.35e-6);
        } else {
            add(1,3.5,.5,2.35e-6); add(4,6.5,.5,27.3e-6); add(7,9.5,.5,2.35e-6);
            add(10,263,1,4.7e-6); add(263.5,266,.5,2.35e-6);
            add(266.5,269,.5,27.3e-6); add(269.5,272,.5,2.35e-6); add(273,525,1,4.7e-6);
        }
    }
    return data;
}
FrameView view(const std::vector<uint16_t> &data, bool channel=true, uint32_t rate=Rate, uint32_t sequence=0) {
    FrameMetadata m;
    m.sequence=sequence;
    m.samples=m.ring=data.size(); m.layout=Layout::Linear;
    m.samplesPerSecond={rate,1}; m.channels[0].enabled=channel;
    m.channels[1].enabled=false;
    const uint16_t *banks[4]{data.data()};
    return FrameView(m,banks,data.size());
}
std::vector<uint8_t> image(cvbs::Width*cvbs::Height);
}
void setUp() { cvbs::system(openosc::plot::cvbs_colour::System::Unknown); cvbs::source(scope::Channel::Ch1); cvbs::colourMode(cvbs::ColourMode::Off); cvbs::reset(); }
void tearDown() {}

void test_pal_picture_and_measured_rates() {
    const auto samples=capture(.001);
    TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::valid());
    const auto &info=cvbs::signalInfo();
    TEST_ASSERT_TRUE(info.measured);
    TEST_ASSERT_UINT32_WITHIN(10,15625,info.lineHz);
    TEST_ASSERT_UINT32_WITHIN(2,50000,info.fieldMilliHz);
    TEST_ASSERT_EQUAL(625,info.rasterLines);
    TEST_ASSERT_EQUAL(2,info.field);
    // Sample well inside each bar; we don't require exact renderer pixels.
    for(unsigned y : {10u,70u,130u}) {
        const auto *row=&image[y*cvbs::Width];
        TEST_ASSERT_TRUE(row[40]+30 < row[120]);
        TEST_ASSERT_TRUE(row[120]+30 < row[220]);
    }
}
void test_loss_and_recovery() {
    const auto samples=capture(.001);
    const auto blank=std::vector<uint16_t>(Count,uint8_t(0));
    TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::decode(view(blank),image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::valid());
    TEST_ASSERT_FALSE(cvbs::signalInfo().measured);
    TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::signalInfo().measured);
}
void test_input_guards() {
    const auto samples=capture(.001);
    TEST_ASSERT_FALSE(cvbs::decode(view(samples),nullptr,image.size()));
    TEST_ASSERT_FALSE(cvbs::decode(view(samples),image.data(),image.size()-1));
    TEST_ASSERT_FALSE(cvbs::decode(view(samples,false),image.data(),image.size()));
    const auto shortCapture=capture(.001,30000);
    TEST_ASSERT_FALSE(cvbs::decode(view(shortCapture),image.data(),image.size()));
}
void test_capture_phase_and_banked_wrap() {
    // Captures include ordinary line periods and cuts through vertical sync.
    for (double phase : {.001, .013, .02001, .02008, .039}) {
        cvbs::reset();
        const auto samples=capture(phase);
        TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(view(samples),image.data(),image.size()), "linear phase");
        TEST_ASSERT_UINT32_WITHIN(10,15625,cvbs::signalInfo().lineHz);
        TEST_ASSERT_TRUE(cvbs::signalInfo().measured);
        // Partial first groups must not bias the measured field period.
        TEST_ASSERT_UINT32_WITHIN(2,50000,cvbs::signalInfo().fieldMilliHz);
        const auto expected=image;
        // Model the physical four-lane capture with a non-zero origin and wrap.
        constexpr uint32_t origin=12344;
        std::vector<uint16_t> lanes[4];
        for (auto &lane:lanes) lane.resize(Count/4);
        for (uint32_t i=0;i<Count;++i) {
            const uint32_t position=(origin+i)%Count;
            lanes[position&3][position>>2]=samples[i];
        }
        FrameMetadata m; m.samples=m.ring=Count; m.origin=origin;
        m.layout=Layout::FourBanks; m.samplesPerSecond={Rate,1}; m.channels[1].enabled=false;
        const uint16_t *banks[4]{lanes[0].data(),lanes[1].data(),lanes[2].data(),lanes[3].data()};
        const FrameView frame(m,banks,Count/4);
        cvbs::reset();
        TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(frame,image.data(),image.size()), "banked phase");
        TEST_ASSERT_UINT32_WITHIN(10,15625,cvbs::signalInfo().lineHz);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(),image.data(),image.size());
    }
}
void test_both_standards_partial_sync_parity_and_rates() {
    for (auto standard : {Pal,Ntsc}) {
        const double first=standard.lines==625 ? 0 : 3*standard.line;
        const double field=standard.lines*standard.line/2;
        for(uint32_t rate : {6250000u,10000000u,12500000u}) {
            // Cut inside broad pulses and between them. A partial group is
            // ignored; the next full group is field 2 (or 1 in the other half).
            for(unsigned half=0;half<2;++half) {
                for(double into : {.2,.45,.7,1.2,1.45,1.7,2.2}) {
                    cvbs::reset();
                    const auto samples=capture(first+half*field+into*standard.line,Count,standard,rate);
                    TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,rate),image.data(),image.size()));
                    const auto &info=cvbs::signalInfo();
                    TEST_ASSERT_EQUAL(standard.lines,info.rasterLines);
                    TEST_ASSERT_EQUAL(half ? 1 : 2,info.field);
                    TEST_ASSERT_UINT32_WITHIN(2,uint32_t(1000/field+.5),info.fieldMilliHz);
                    TEST_ASSERT_UINT32_WITHIN(3,uint32_t(1/standard.line+.5),info.lineHz);
                }
            }
        }
    }
}
void test_525_picture_and_live_standard_change() {
    for (auto standard : {Pal,Ntsc,Pal}) {
        const auto samples=capture(.001,Count,standard);
        // Do not reset: verify a newly connected standard replaces old metadata.
        TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
        TEST_ASSERT_EQUAL(standard.lines,cvbs::signalInfo().rasterLines);
        for(unsigned y : {10u,70u,130u}) {
            const auto *row=&image[y*cvbs::Width];
            TEST_ASSERT_TRUE(row[40]+30 < row[120]);
            TEST_ASSERT_TRUE(row[120]+30 < row[220]);
        }
    }
}
void test_progressive_timing_is_not_labelled_interlaced() {
    const auto clean=capture(.001);
    for(unsigned seq=1;seq<=3;++seq)
        TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,Rate,seq),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::signalInfo().interlaced);
    // A regular 312-line progressive cadence must not be labelled 625 interlaced.
    std::vector<uint16_t> samples(Count,uint8_t(30));
    for(uint32_t start=0;start+640<Count;start+=640) {
        const unsigned line=(start/640)%312;
        std::fill_n(samples.begin()+start,47,uint8_t(-60));
        std::fill(samples.begin()+start+47,samples.begin()+start+120,uint8_t(-10));
        if(line<3) {
            std::fill_n(samples.begin()+start,273,uint8_t(-60));
            std::fill_n(samples.begin()+start+320,273,uint8_t(-60));
        }
    }
    for(unsigned seq=4;seq<=11;++seq)
        TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,Rate,seq),image.data(),image.size()));
    TEST_ASSERT_EQUAL(312,cvbs::signalInfo().rasterLines);
    TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
    TEST_ASSERT_TRUE(cvbs::signalInfo().progressive);
}
void test_damaged_vertical_boundary_keeps_usable_picture() {
    for (auto standard : {Pal,Ntsc}) {
        const double first=standard.lines==625 ? 0 : 3*standard.line;
        const double field=standard.lines*standard.line/2;
        for (unsigned boundary : {1u,2u}) for (bool notch : {false,true}) {
            cvbs::reset();
            auto samples=capture(.001,Count,standard);
            const uint32_t start=uint32_t(std::ceil((first+boundary*field-.001)*Rate));
            // Erase the first broad pulse or split it with a short high glitch.
            // Either makes the next broad pulse appear to start the field.
            const uint32_t offset=notch ? 120 : 0, width=notch ? 10 : 273;
            std::fill_n(samples.begin()+start+offset,width,uint8_t(-10));
            TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
            TEST_ASSERT_TRUE(cvbs::valid());
            TEST_ASSERT_EQUAL(0,cvbs::signalInfo().rasterLines);
            TEST_ASSERT_TRUE(cvbs::signalInfo().measured);
            for(unsigned y : {10u,70u,130u}) {
                const auto *row=&image[y*cvbs::Width];
                TEST_ASSERT_TRUE(row[40]+30 < row[120]);
                TEST_ASSERT_TRUE(row[120]+30 < row[220]);
            }
            // With clean sync again, the exact timing family returns immediately.
            samples=capture(.001,Count,standard);
            TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
            TEST_ASSERT_EQUAL(standard.lines,cvbs::signalInfo().rasterLines);
        }
    }
}
void test_unknown_parity_and_reset() {
    // Starts among pre-equalising pulses: full field boundary, no preceding H.
    const auto samples=capture(19.90e-3);
    TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
    TEST_ASSERT_EQUAL(625,cvbs::signalInfo().rasterLines);
    TEST_ASSERT_EQUAL(0,cvbs::signalInfo().field);
    cvbs::reset();
    TEST_ASSERT_FALSE(cvbs::signalInfo().measured);
    TEST_ASSERT_EQUAL(0,cvbs::signalInfo().rasterLines);
}
void test_interlace_requires_distinct_records_and_expires() {
    for (auto standard : {Pal,Ntsc}) {
        cvbs::reset();
        const auto clean=capture(.001,Count,standard);
        // Even if every displayed picture starts on the same field, the two
        // consecutive boundaries inside each record prove opposite phases.
        for(unsigned seq=1;seq<=3;++seq) {
            for(unsigned repeat=0;repeat<4;++repeat) {
                TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,Rate,seq),image.data(),image.size()));
                TEST_ASSERT_EQUAL(seq==3,cvbs::signalInfo().interlaced);
            }
        }
        // A cut in the pre-equalising interval leaves the first phase unknown.
        const double field=standard.line*standard.lines/2;
        const double first=standard.lines==625 ? 0 : 3*standard.line;
        const auto partial=capture(first+field-standard.line,Count,standard);
        for(unsigned seq=4;seq<=11;++seq) {
            TEST_ASSERT_TRUE(cvbs::decode(view(partial,true,Rate,seq),image.data(),image.size()));
            TEST_ASSERT_EQUAL(0,cvbs::signalInfo().field);
            TEST_ASSERT_EQUAL(seq<11,cvbs::signalInfo().interlaced);
        }
        for(unsigned seq=12;seq<=14;++seq)
            TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,Rate,seq),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::signalInfo().interlaced);
        const auto blank=std::vector<uint16_t>(Count,0);
        TEST_ASSERT_FALSE(cvbs::decode(view(blank,true,Rate,15),image.data(),image.size()));
        TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
        TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,Rate,16),image.data(),image.size()));
        TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
    }
}
void test_interlace_resets_on_timing_and_view_change() {
    unsigned seq=1;
    for (auto standard : {Pal,Ntsc,Pal}) {
        const auto samples=capture(.001,Count,standard);
        for(unsigned n=0;n<3;++n) {
            TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,Rate,seq++),image.data(),image.size()));
            TEST_ASSERT_EQUAL(n==2,cvbs::signalInfo().interlaced);
        }
    }
    cvbs::reset();
    TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
    const auto samples=capture(.001);
    TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,Rate,seq),image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
}
void test_clock_variation_missing_pulse_and_short_record() {
    for(double scale : {.99,1.01}) {
        cvbs::reset();
        const Standard standard{Pal.line*scale,625};
        const auto samples=capture(.025,Count,standard,Rate,true);
        TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
        TEST_ASSERT_EQUAL(625,cvbs::signalInfo().rasterLines);
        TEST_ASSERT_EQUAL(1,cvbs::signalInfo().field);
    }
    // Enough for most of a field but not two complete boundaries after a cut.
    const auto shortField=capture(.00008,210000);
    TEST_ASSERT_TRUE(cvbs::decode(view(shortField),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::signalInfo().partial);
    TEST_ASSERT_EQUAL(0,cvbs::signalInfo().fieldMilliHz);
}
// Independent scalar PAL encoder: RGB primaries, continuous carrier, alternating
// V and swinging burst. It operates on the existing video-trigger pulse fixture.
std::vector<uint16_t> colourCapture(bool alternate=true,uint32_t rate=12500000,double start=.025,
                                  double frequency=4432700.0,double phase=.37,unsigned progressive=0,
                                  double amplitude=10) {
    constexpr double tau=6.283185307179586;
    const auto count=std::min<uint32_t>(520192,uint32_t(rate*.04161536));
    auto data=progressive ? video_fixture::make(rate,count,Pal.line,progressive,start,video_fixture::Picture::Black) :
        capture(start,count,Pal,rate);
    unsigned row=0;
    for(unsigned i=1;i+uint32_t(rate*64e-6)<data.size();++i) {
        if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
        unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
        if(end-i<rate*3.5e-6 || end-i>rate*6.5e-6)continue;
        const double sign=alternate && (++row&1) ? -1 : 1;
        for(unsigned j=unsigned(rate*5.2e-6);j<unsigned(rate*62.8e-6);++j) {
            double t=double(j)/rate,angle=tau*frequency*(i+j)/rate+phase;
            double code=-10;
            if(t>=5.6e-6 && t<8e-6) code+=amplitude*(-std::cos(angle)+sign*std::sin(angle));
            if(t>=12e-6 && t<62e-6) {
                unsigned bar=unsigned((t-12e-6)/ (50e-6/3));
                double r=bar==0 ? .6:0,g=bar==1 ? .6:0,b=bar==2 ? .6:0;
                double y=.299*r+.587*g+.114*b,u=.493*(b-y),v=.877*(r-y);
                code+=(50*7.0/3)*(y+u*std::cos(angle)+sign*v*std::sin(angle));
            }
            data[i+j]=uint8_t(int8_t(std::clamp(int(std::lround(code)),-128,127)));
        }
        i=end;
    }
    return data;
}
void test_colour_kernels_and_toggle_fallback() {
    const auto data=colourCapture();auto frame=view(data,true,12500000);
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
        cvbs::colourMode(mode);cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_TRUE(cvbs::colourActive());
        for(unsigned bar=0;bar<3;++bar) {
            unsigned pixel=output[70*cvbs::Width+42+bar*85];
            int rgb[]={int(pixel>>11)*255/31,int((pixel>>5)&63)*255/63,int(pixel&31)*255/31};
            TEST_ASSERT_INT_WITHIN(18,153,rgb[bar]);
            TEST_ASSERT_LESS_THAN(20,rgb[(bar+1)%3]);TEST_ASSERT_LESS_THAN(20,rgb[(bar+2)%3]);
        }

    }
    for(const auto &mono:{capture(.025,520192,Pal,12500000),colourCapture(false)}) {
        cvbs::reset();TEST_ASSERT_TRUE(cvbs::decode(view(mono,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_FALSE(cvbs::colourActive());
    }
    // Output too small for RGB must remain safe and usable as mono.
    TEST_ASSERT_TRUE(cvbs::decode(frame,image.data(),image.size()));TEST_ASSERT_FALSE(cvbs::colourActive());
    cvbs::colourMode(cvbs::ColourMode::Off);
    TEST_ASSERT_FALSE(cvbs::valid());
    TEST_ASSERT_TRUE(cvbs::decode(frame,image.data(),image.size()));TEST_ASSERT_FALSE(cvbs::colourActive());
}
void test_colour_rates_and_borrowed_scratch() {
    scope::SpectrumStorage scratch{};
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(uint32_t rate:{12000000u,12500000u,20000000u,25000000u,12500000u}) {
        const auto data=colourCapture(true,rate,.0398);auto frame=view(data,true,rate);
        for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
            // Simulate FFT/Eye occupying the unions before returning to CVBS.
            for(auto &v:scratch.real)v=123.5f;
            for(auto &v:scratch.imaginary)v=-23.5f;
            new (&scratch.videoLine) scope::VideoLineScratch;
            new (&scratch.videoMix) scope::VideoMixScratch;
            cvbs::colourMode(mode);cvbs::reset();
            char context[64];std::snprintf(context,sizeof context,"colour rate %u mode %u",rate,unsigned(mode));
            TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(output.data()),output.size()*2,&scratch.videoLine,&scratch.videoMix),context);
            TEST_ASSERT_TRUE_MESSAGE(cvbs::colourActive(),context);
            for(unsigned bar=0;bar<3;++bar) {
                unsigned pixel=output[70*cvbs::Width+42+bar*85];
                int rgb[]={int(pixel>>11)*255/31,int((pixel>>5)&63)*255/63,int(pixel&31)*255/31};
                TEST_ASSERT_INT_WITHIN(30,153,rgb[bar]);
                TEST_ASSERT_LESS_THAN(35,rgb[(bar+1)%3]);TEST_ASSERT_LESS_THAN(35,rgb[(bar+2)%3]);
            }
        }
    }
    const auto shortRecord=colourCapture(true,30000000,.0398);
    cvbs::reset();TEST_ASSERT_TRUE(cvbs::decode(view(shortRecord,true,30000000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
    TEST_ASSERT_TRUE(cvbs::signalInfo().partial);
    TEST_ASSERT_EQUAL(0,cvbs::signalInfo().fieldMilliHz);
    cvbs::colourMode(cvbs::ColourMode::Off);
}
// Independent NTSC-M encoder, using the ITU-R BT.470 I/Q axes (33 degrees),
// not the decoder's U/V matrix. 7.5-IRE setup, continuous 3.579545-MHz carrier,
// fixed negative-U burst and 525/59.94 sync. The same generator also produces
// deliberate wrong-carrier, PAL-like swinging-burst and weak-burst fixtures.
std::vector<uint16_t> ntscCapture(uint32_t rate=12500000,double start=.025,
                                double frequency=3579545.454545,double amplitude=25,
                                bool swing=false,double setup=.075,double phase=.73,unsigned progressive=0) {
    constexpr double tau=6.283185307179586;
    const auto count=std::min<uint32_t>(520192,uint32_t(std::lround(rate*.04161536))) & ~3u;
    auto data=progressive ? video_fixture::make(rate,count,Ntsc.line,progressive,start,video_fixture::Picture::Black) :
        capture(start,count,Ntsc,rate);
    unsigned row=0;
    for(unsigned i=1;i+uint32_t(rate*Ntsc.line)<data.size();++i) {
        if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
        unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
        if(end-i<rate*3.5e-6 || end-i>rate*6.5e-6)continue;
        ++row;
        for(unsigned j=unsigned(rate*5.2e-6);j<unsigned(rate*62.1e-6);++j) {
            const double t=double(j)/rate,angle=tau*frequency*(start+double(i+j)/rate)+phase;
            double code=-10;
            if(t>=5.3e-6 && t<7.9e-6)
                code-=amplitude*std::cos(angle+(swing ? (row&1 ? 1 : -1)*tau/8 : 0));
            if(t>=9.2e-6 && t<62e-6) {
                // Black, red, green, blue, white: include black/white references
                // to catch setup and gain errors, not only hue/polarity errors.
                const unsigned bar=t<12e-6 ? 0 : std::min(4u,unsigned((t-12e-6)/(50e-6/5)));
                const double r=(bar==1 || bar==4) ? .6 : 0;
                const double g=(bar==2 || bar==4) ? .6 : 0;
                const double b=(bar==3 || bar==4) ? .6 : 0;
                const double y=.299*r+.587*g+.114*b;
                const double inPhase=.596*r-.274*g-.322*b;
                const double quadrature=.211*r-.523*g+.312*b;
                const double iqAngle=angle+123*tau/360;
                code+=125*(setup+(1-setup)*(y+inPhase*std::cos(iqAngle)+quadrature*std::sin(iqAngle)));
            }
            data[i+j]=uint8_t(int8_t(std::clamp(int(std::lround(code)),-128,127)));
        }
        i=end;
    }
    return data;
}
void meanRgb(const std::vector<uint16_t> &output,unsigned x,int (&rgb)[3]) {
    rgb[0]=rgb[1]=rgb[2]=0;
    for(unsigned y=68;y<=72;++y) for(int dx=-4;dx<=4;++dx) {
        const auto p=output[y*cvbs::Width+x+dx];
        rgb[0]+=(p>>11)*255/31;rgb[1]+=((p>>5)&63)*255/63;rgb[2]+=(p&31)*255/31;
    }
    for(auto &v:rgb)v/=45;
}
void ntscBars(const std::vector<uint16_t> &output,int tolerance=25,int level=153,bool average=false) {
    for(unsigned bar=0;bar<5;++bar) {
        unsigned pixel=output[70*cvbs::Width+25+bar*51];
        int rgb[]={int(pixel>>11)*255/31,int((pixel>>5)&63)*255/63,int(pixel&31)*255/31};
        if(average)meanRgb(output,25+bar*51,rgb);
        for(unsigned channel=0;channel<3;++channel)
            TEST_ASSERT_INT_WITHIN(tolerance,(bar==channel+1 || bar==4) ? level : 0,rgb[channel]);
    }
}
void test_ntsc_colour_and_identification_without_rendering() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(uint32_t rate:{12000000u,12500000u,20000000u,25000000u}) {
        // At the higher rates start immediately before V sync so two complete
        // vertical groups fit the hardware's 520192-sample record.
        const auto data=ntscCapture(rate,rate>=20000000 ? .0166 : .025);
        for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
            cvbs::colourMode(mode);cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==ColourSystem::Ntsc);
            TEST_ASSERT_EQUAL(525,cvbs::signalInfo().rasterLines);
            TEST_ASSERT_UINT32_WITHIN(3,59940,cvbs::signalInfo().fieldMilliHz);
            TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
            if(cvbs::colourActive())ntscBars(output);
        }
    }
}
void test_colour_identity_changes_and_rejects_unsupported_bursts() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
        cvbs::colourMode(mode);
        // No reset between sources: do not keep an old standard on a mono,
        // unsupported or unplugged input, including when colour is Off.
        for(unsigned kind:{0u,1u,2u,3u,4u,5u,6u,1u,0u}) {
            auto data=kind==0 ? colourCapture() : kind==1 ? ntscCapture() :
                      kind==2 ? ntscCapture(12500000,.025,4433618.75) :
                      kind==3 ? ntscCapture(12500000,.025,3579545.45,25,true) :
                      kind==4 ? ntscCapture(12500000,.025,3579545.45,1) :
                      kind==5 ? capture(.025,520192,Ntsc,12500000) : colourCapture(false);
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            const auto expected=kind==0 ? ColourSystem::Pal : kind==1 ? ColourSystem::Ntsc : ColourSystem::Unknown;
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==expected);
            TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off && kind<2,cvbs::colourActive());
        }
        std::vector<uint16_t> blank(520192,0);
        TEST_ASSERT_FALSE(cvbs::decode(view(blank,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_TRUE(cvbs::signalInfo().system==ColourSystem::Unknown);
    }
}
void test_ntsc_frequency_offset_wrap_and_short_output() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(double offset:{-1000.0,900.0}) {
        const auto data=ntscCapture(12500000,.025,3579545.454545+offset);
        cvbs::colourMode(cvbs::ColourMode::Fast);cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_TRUE(cvbs::colourActive());ntscBars(output);
        const auto expected=output;
        const uint32_t count=data.size(),origin=12344;
        std::vector<uint16_t> lanes[4];for(auto &lane:lanes)lane.resize(count/4);
        for(uint32_t i=0;i<count;++i) { const uint32_t at=(origin+i)%count;lanes[at&3][at>>2]=data[i]; }
        FrameMetadata m;m.samples=m.ring=count;m.origin=origin;m.layout=Layout::FourBanks;
        m.samplesPerSecond={12500000,1};m.channels[1].enabled=false;
        const uint16_t *banks[4]{lanes[0].data(),lanes[1].data(),lanes[2].data(),lanes[3].data()};
        cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(FrameView(m,banks,count/4),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_EQUAL_UINT16_ARRAY(expected.data(),output.data(),output.size());
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),image.data(),image.size()));
        TEST_ASSERT_FALSE(cvbs::colourActive());
        TEST_ASSERT_TRUE(cvbs::signalInfo().system==ColourSystem::Ntsc);
    }
}
void test_single_burst_impulse_keeps_usable_colour() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    struct Case { bool ntsc; unsigned after; int impulse; };
    // Bursts in the initial identification set, spread carrier probes and
    // displayed rows. One 80-ns positive impulse must not veto a whole field
    // when the recovered carrier phase is still usable. These fell back to
    // mono with the original NTSC per-burst purity check.
    for(const auto test:{Case{false,207500,30},Case{false,235000,50},
                         Case{true,122000,125},Case{true,125000,50},
                         Case{true,128000,70},Case{true,200000,70}}) {
        auto data=test.ntsc ? ntscCapture() : colourCapture();
        unsigned at=test.after;
        for(;at+800<data.size();++at) {
            if(int8_t(data[at])!=-60 || int8_t(data[at-1])==-60)continue;
            unsigned end=at;while(end<data.size() && int8_t(data[end])==-60)++end;
            if(end-at>43 && end-at<82)break; // Normal 4.7-us H sync at 12.5 MSa/s.
        }
        TEST_ASSERT_LESS_THAN(data.size(),at+800);
        data[at+82]=uint8_t(int8_t(test.impulse)); // 6.56 us after H sync.
        for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
            cvbs::colourMode(mode);cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==(test.ntsc ? ColourSystem::Ntsc : ColourSystem::Pal));
            TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
            if(test.ntsc && cvbs::colourActive())ntscBars(output);
        }
    }
}
void test_single_vertical_boundary_and_nonstandard_lines() {
    for (double line : {63.8e-6,64e-6,1001.0/15750000}) {
        cvbs::reset();
        auto samples=video_fixture::make(Rate,uint32_t(Rate*line*340),line,0,-20*line,video_fixture::Picture::Bar,true);
        TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
        const auto &info=cvbs::signalInfo();
        TEST_ASSERT_TRUE(info.partial);
        TEST_ASSERT_TRUE(info.measured);
        TEST_ASSERT_UINT32_WITHIN(5,uint32_t(1/line+.5),info.lineHz);
        TEST_ASSERT_EQUAL(0,info.fieldMilliHz);
        TEST_ASSERT_EQUAL(0,info.rasterLines);
        TEST_ASSERT_FALSE(info.interlaced);
        TEST_ASSERT_FALSE(info.progressive);
        int first=-1; unsigned brightRows=0;
        for (unsigned y=0;y<cvbs::Height;++y) {
            const auto *row=image.data()+y*cvbs::Width;
            auto found=std::find_if(row,row+cvbs::Width,[](uint8_t p){return p>200;});
            if (found==row+cvbs::Width) continue;
            const int x=found-row;
            if (first<0) first=x;
            TEST_ASSERT_INT_WITHIN(1,first,x); ++brightRows;
        }
        TEST_ASSERT_GREATER_THAN(130,brightRows);
    }
}
void test_240p_288p_phase_and_scan_evidence() {
    for (unsigned length : {262u,263u,312u,313u}) {
        const double line=length<300 ? Ntsc.line : Pal.line;
        for (double phase : {.001,.009,.015}) {
            cvbs::reset();
            auto samples=video_fixture::make(Rate,Count,line,length,phase,video_fixture::Picture::Stripe);
            for(unsigned seq=1;seq<=3;++seq) for(unsigned repeat=0;repeat<2;++repeat) {
                TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,Rate,seq),image.data(),image.size()));
                TEST_ASSERT_EQUAL(length,cvbs::signalInfo().rasterLines);
                TEST_ASSERT_FALSE(cvbs::signalInfo().partial);
                TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
                TEST_ASSERT_EQUAL(seq==3,cvbs::signalInfo().progressive);
                TEST_ASSERT_UINT32_WITHIN(3,uint32_t(1000/(line*length)+.5),cvbs::signalInfo().fieldMilliHz);
            }
            double sum=0,weight=0;
            for(unsigned y=0;y<cvbs::Height;++y) { sum+=y*image[y*cvbs::Width+128];weight+=image[y*cvbs::Width+128]; }
            TEST_ASSERT_GREATER_THAN(0,weight);
            const double expected=(124.5-(length<300 ? 17 : 20))*cvbs::Height/(length<300 ? 225 : 275);
            TEST_ASSERT_FLOAT_WITHIN(1.1,expected,sum/weight);
        }
    }
}
void test_short_record_uses_only_its_own_rows_and_keeps_holes_black() {
    cvbs::reset();
    for (auto picture : {video_fixture::Picture::White,video_fixture::Picture::Black}) {
        auto samples=video_fixture::make(Rate,130000,Pal.line,0,-80*Pal.line,picture);
        TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::signalInfo().partial);
        unsigned white=0,black=0;
        for (unsigned y=0;y<cvbs::Height;++y) {
            const auto value=image[y*cvbs::Width+128]; white+=value>200;black+=value<4;
        }
        if (picture==video_fixture::Picture::White) { TEST_ASSERT_GREATER_THAN(35,white);TEST_ASSERT_GREATER_THAN(20,black); }
        else TEST_ASSERT_EQUAL(cvbs::Height,black);
    }
    // Cold-start black also needs sync-derived black, not a picture percentile.
    cvbs::reset();
    auto samples=video_fixture::make(Rate,Count,Pal.line,312,.001,video_fixture::Picture::Black);
    TEST_ASSERT_TRUE(cvbs::decode(view(samples),image.data(),image.size()));
    TEST_ASSERT_LESS_THAN(4,*std::max_element(image.begin(),image.end()));
}
void test_partial_picture_joins_only_adjacent_capture_portions() {
    cvbs::colourMode(cvbs::ColourMode::Off);cvbs::reset();
    constexpr uint32_t rate=22500000;
    for(int prefix:{0,-30}) {
        auto samples=video_fixture::make(rate,524288,Pal.line,0,-.010,video_fixture::Picture::White);
        for(unsigned i=0;i<rate/100;++i) if(int8_t(samples[i])==65) samples[i]=uint8_t(int8_t(prefix));
        TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,rate),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::signalInfo().partial);
        // The upper picture uses samples after V, the lower picture the prefix
        // from the adjacent field in this same record. Motion can make a seam;
        // this preview must not claim that the portions are one complete field.
        TEST_ASSERT_GREATER_THAN(240,image[20*cvbs::Width+128]);
        TEST_ASSERT_INT_WITHIN(3,prefix ? 0 : 80,image[130*cvbs::Width+128]);
    }
}
void test_missing_vertical_evidence_does_not_invent_progressive() {
    cvbs::colourMode(cvbs::ColourMode::Off);cvbs::reset();
    const auto clean=video_fixture::make(Rate,Count,Pal.line,312,.001,video_fixture::Picture::Bar);
    for(unsigned seq=1;seq<=3;++seq)
        TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,Rate,seq),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::signalInfo().progressive);
    auto damaged=clean;
    const unsigned first=unsigned(std::ceil((312*Pal.line-.001)*Rate));
    std::fill_n(damaged.begin()+first,273,uint8_t(-30));
    TEST_ASSERT_TRUE(cvbs::decode(view(damaged,true,Rate,4),image.data(),image.size()));
    TEST_ASSERT_EQUAL(0,cvbs::signalInfo().rasterLines);
    TEST_ASSERT_FALSE(cvbs::signalInfo().progressive);
    // Repeated normal H pulses without V, or one isolated broad pulse, cannot
    // establish the picture's vertical origin.
    auto noV=video_fixture::make(Rate,Count,Pal.line,0,.010,video_fixture::Picture::Bar);
    for(bool pulse:{false,true}) {
        if(pulse)std::fill_n(noV.begin()+100000,273,uint8_t(-60));
        TEST_ASSERT_FALSE(cvbs::decode(view(noV,true,Rate,5),image.data(),image.size()));
        TEST_ASSERT_FALSE(cvbs::signalInfo().progressive);
    }
}
void test_progressive_colour_and_live_source_changes() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
        cvbs::colourMode(mode);cvbs::reset();unsigned seq=1;
        for(unsigned length:{312u,262u,313u,263u}) {
            const bool pal=length>=300;
            auto samples=pal ? colourCapture(true,12500000,.001,4433618.75,.37,length) :
                ntscCapture(12500000,.001,3579545.454545,25,false,.075,.73,length);
            for(unsigned i=0;i<3;++i) {
                TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,12500000,seq++),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
                TEST_ASSERT_TRUE(cvbs::signalInfo().system==(pal ? ColourSystem::Pal : ColourSystem::Ntsc));
                TEST_ASSERT_EQUAL(length,cvbs::signalInfo().rasterLines);
                TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
            }
            TEST_ASSERT_TRUE(cvbs::signalInfo().progressive);
            if (!pal && cvbs::colourActive()) ntscBars(output);
        }
    }
}
void test_colour_phase_frequency_gain_noise_and_hum() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(bool pal:{false,true}) for(unsigned scenario=0;scenario<4;++scenario) {
        const double phase=scenario*1.57;
        const double frequency=(pal ? 4433618.75 : 3579545.454545)+(scenario&1 ? 900 : -1000);
        auto samples=pal ? colourCapture(true,12500000,.025,frequency,phase) :
            ntscCapture(12500000,.025,frequency,25,false,.075,phase);
        std::mt19937 rng(123+scenario);
        // Deliberately alter actual ADC samples, not only metadata. Stay within
        // an 8-bit front end; this is modest noise/hum, not a broadcast conformance test.
        const double gain=scenario&1 ? .65 : 1.0, offset=scenario&1 ? 15 : -10;
        for(unsigned i=0;i<samples.size();++i) {
            const double hum=2*std::sin(6.283185307179586*50*i/12500000);
            const int noise=int(rng()%3)-1;
            samples[i]=uint8_t(int8_t(std::clamp(int(std::lround(int8_t(samples[i])*gain+offset+hum+noise)),-128,127)));
        }
        for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
            cvbs::colourMode(mode);cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_TRUE(cvbs::colourActive());
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==(pal ? ColourSystem::Pal : ColourSystem::Ntsc));
            // Test patch colour, not individual noisy pixels. The shared ADC
            // reader can also replace an isolated 0x3f peak near zero as a bus
            // glitch; changing that global behaviour is outside this decoder.
            if (!pal) ntscBars(output,20,153,true);
            else for(unsigned bar=0;bar<3;++bar) {
                int rgb[3];meanRgb(output,42+bar*85,rgb);
                TEST_ASSERT_INT_WITHIN(20,153,rgb[bar]);
                TEST_ASSERT_LESS_THAN(20,rgb[(bar+1)%3]);
                TEST_ASSERT_LESS_THAN(20,rgb[(bar+2)%3]);
            }
        }
    }
}
void test_ntsc_zero_setup_is_decoded_with_documented_fixed_pedestal() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(double setup:{0.0,.075}) {
        const auto samples=ntscCapture(12500000,.025,3579545.454545,25,false,setup);
        for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
            cvbs::colourMode(mode);cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_TRUE(cvbs::colourActive());
            // The decoder still subtracts 7.5 IRE: zero-setup sources are usable,
            // but their .6 reference is ~145/255, not the correct 153/255.
            // Fast's short filter leaves carrier ripple at individual pixels.
            // Patch means isolate the pedestal error from that expected ripple.
            ntscBars(output,10,setup ? 153 : 145,true);
        }
    }
}
void test_burst_loss_and_rate_change_do_not_keep_stale_colour() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    cvbs::colourMode(cvbs::ColourMode::Fast);
    for(bool pal:{true,false}) for(unsigned scenario:{0u,1u,2u,0u}) {
        const uint32_t rate=scenario==2 ? 20000000 : 12500000;
        const double amplitude=scenario==1 ? 0 : pal ? 10 : 25;
        auto samples=pal ? colourCapture(true,rate,.0199,4433618.75,.37,0,amplitude) :
            ntscCapture(rate,.0166,3579545.454545,amplitude);
        TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,rate,scenario+1),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_EQUAL(scenario!=1,cvbs::colourActive());
        TEST_ASSERT_TRUE(cvbs::signalInfo().system==(scenario==1 ? ColourSystem::Unknown : pal ? ColourSystem::Pal : ColourSystem::Ntsc));
    }
}
// Isolated burst windows exercise retry bounds independently of field finding.
// Invalid offsets after a good first group must never be read for identification.
void test_burst_identification_retry_is_bounded_and_preserves_fast_path() {
    namespace colour=openosc::plot::cvbs_colour;
    for(bool ntsc:{false,true}) for(uint32_t rate:{12500000u,12857143u,22500000u}) {
        const double period=ntsc ? Ntsc.line : Pal.line;
        const double frequency=ntsc ? 3579545.454545 : 4433618.75;
        const unsigned raster=ntsc ? 525 : 625;
        const auto expected=ntsc ? ColourSystem::Ntsc : ColourSystem::Pal;
        std::vector<uint32_t> lines(52);
        std::vector<uint16_t> clean(unsigned(rate*period*53),uint8_t(-10));
        for(unsigned i=0;i<lines.size();++i) {
            lines[i]=100+unsigned(i*rate*period);
            for(unsigned j=unsigned(rate*5.2e-6);j<unsigned(rate*8.1e-6);++j) {
                const double phase=6.283185307179586*frequency*(lines[i]+j)/rate+
                    (ntsc ? 0 : (i&1 ? .7853981633974483 : -.7853981633974483));
                clean[lines[i]+j]=uint8_t(int8_t(std::lround(20+20*std::cos(phase))));
            }
        }
        cvbs::reset();
        // Bind owned scratch explicitly for direct preparation without rendering.
        scope::VideoLineScratch scratchLine; scope::VideoMixScratch scratchMix;
        colour::bind(&scratchLine,&scratchMix);
        auto identify=[&](const std::vector<uint16_t> &data,unsigned count) {
            return colour::prepare(view(data,true,rate),lines.data(),count,raster,false);
        };
        TEST_ASSERT_TRUE(identify(clean,36)==expected);
        const auto validLines=lines;
        for(unsigned i=16;i<lines.size();++i)lines[i]=uint32_t(clean.size());
        TEST_ASSERT_TRUE(identify(clean,36)==expected); // No second-window reads on success.
        lines=validLines;
        auto damaged=clean;
        auto blank=[&](unsigned first,unsigned end) {
            for(unsigned i=first;i<end;++i)
                std::fill(damaged.begin()+lines[i]+unsigned(rate*5.2e-6),
                          damaged.begin()+lines[i]+unsigned(rate*8.1e-6),uint8_t(-10));
        };
        blank(9,12); // Three damaged consecutive bursts veto the first window.
        TEST_ASSERT_TRUE(identify(damaged,20)==ColourSystem::Unknown);
        TEST_ASSERT_TRUE(identify(damaged,35)==ColourSystem::Unknown);
        TEST_ASSERT_TRUE(identify(damaged,36)==expected);
        blank(16,32); // A good third window cannot cause an unbounded search.
        TEST_ASSERT_TRUE(identify(damaged,52)==ColourSystem::Unknown);
        blank(0,52);
        TEST_ASSERT_TRUE(identify(damaged,52)==ColourSystem::Unknown);
        // A later group still has to satisfy the selected system's phase signature.
        TEST_ASSERT_TRUE(colour::prepare(view(clean,true,rate),lines.data(),36,
                         ntsc ? 625 : 525,false)==ColourSystem::Unknown);
        colour::bind(nullptr,nullptr);
    }
}
// Exercise row recovery after a valid current-record lock. Damage only bursts;
// picture samples are unchanged, so reconstructed phase can be checked against
// the undamaged rendering without depending on field selection.
void test_isolated_row_recovery_bounds_and_phase() {
    namespace colour=openosc::plot::cvbs_colour;
    for(bool ntsc:{false,true}) for(uint32_t rate:{12500000u,12857143u,22500000u}) {
        const double period=ntsc ? Ntsc.line : Pal.line;
        const double frequency=ntsc ? 3579545.454545 : 4433618.75;
        std::vector<uint32_t> lines(96);
        std::vector<uint16_t> clean(unsigned(rate*period*97),uint8_t(-10));
        for(unsigned i=0;i<lines.size();++i) {
            lines[i]=100+unsigned(i*rate*period);
            for(unsigned j=0;j<unsigned(rate*62e-6);++j) {
                const double angle=6.283185307179586*frequency*(lines[i]+j)/rate;
                const double swing=ntsc ? 0 : (i&1 ? .7853981633974483 : -.7853981633974483);
                double value=j<rate*4.7e-6 ? -60 : -10;
                if(j>=rate*5.2e-6 && j<rate*8.1e-6)value+=20*std::cos(angle+swing);
                if(j>=rate*12e-6)value=20+12*std::cos(angle);
                clean[lines[i]+j]=uint8_t(int8_t(std::lround(value)));
            }
        }
        scope::VideoLineScratch scratchLine; scope::VideoMixScratch scratchMix;
        colour::bind(&scratchLine,&scratchMix);
        auto data=clean;
        auto lock=[&]() {
            data=clean;
            TEST_ASSERT_TRUE(colour::prepare(view(data,true,rate),lines.data(),lines.size(),
                             ntsc ? 525 : 625,true)==(ntsc ? ColourSystem::Ntsc : ColourSystem::Pal));
        };
        auto blank=[&](unsigned i) {
            std::fill(data.begin()+lines[i]+unsigned(rate*5.2e-6),
                      data.begin()+lines[i]+unsigned(rate*8.1e-6),uint8_t(-10));
        };
        uint16_t reference[256], output[256];
        for(bool fast:{false,true}) {
            lock();
            TEST_ASSERT_TRUE(colour::row(view(data,true,rate),lines[40],reference,256,fast));
            blank(40);
            TEST_ASSERT_TRUE(colour::row(view(data,true,rate),lines[40],output,256,fast));
            unsigned difference=0;
            for(unsigned i=0;i<256;++i) {
                difference+=std::abs(int(output[i]>>11)-int(reference[i]>>11));
                difference+=std::abs(int((output[i]>>5)&63)-int((reference[i]>>5)&63));
                difference+=std::abs(int(output[i]&31)-int(reference[i]&31));
            }
            TEST_ASSERT_LESS_THAN_UINT32(256*6,difference);
            blank(44); // Consecutive displayed failures are not concealed.
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[44],output,256,fast));
            lock();
            for(unsigned i:{40u,44u,48u,52u}) {
                blank(i);
                TEST_ASSERT_TRUE(colour::row(view(data,true,rate),lines[i],output,256,fast));
                TEST_ASSERT_TRUE(colour::row(view(data,true,rate),lines[i+2],output,256,fast));
            }
            blank(56);
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[56],output,256,fast));
            lock(); blank(40); blank(41); // Both neighbours must provide evidence.
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[40],output,256,fast));
            lock(); blank(0); // No underflow or use of stale previous-record phase.
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[0],output,256,fast));
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),data.size()-20,output,256,fast));
        }
        colour::bind(nullptr,nullptr);
    }
}
void test_selected_input_colour_and_wrapped_byte_banks() {
    for(bool ntsc:{false,true}) for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
    const auto samples=ntsc ? ntscCapture() : colourCapture();
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    std::vector<uint16_t> words(samples.size());
    for(unsigned i=0;i<samples.size();++i) words[i]=(samples[i]<<8)|128;
    FrameMetadata m; m.samples=m.ring=words.size(); m.layout=Layout::Linear;
    m.samplesPerSecond={12500000,1}; m.channels[0].enabled=m.channels[1].enabled=true;
    const uint16_t *banks[4]{words.data()};
    cvbs::source(scope::Channel::Ch2); cvbs::colourMode(mode); cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(FrameView(m,banks,words.size()),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
    TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
    const auto expected=output;
    cvbs::source(scope::Channel::Ch1);
    TEST_ASSERT_FALSE(cvbs::valid());
    TEST_ASSERT_FALSE(cvbs::decode(FrameView(m,banks,words.size()),image.data(),image.size()));
    cvbs::source(scope::Channel::Ch2);
    m.channels[1].enabled=false;
    TEST_ASSERT_FALSE(cvbs::decode(FrameView(m,banks,words.size()),image.data(),image.size()));
    // Single-channel CH2 hardware packs bytes across four banks, including ring wrap.
    std::vector<uint16_t> storage[4];
    for(auto &bank:storage) bank.resize((samples.size()+7)/8);
    m.layout=Layout::FourByteBanks; m.origin=12344;
    m.channels[0].enabled=false; m.channels[1].enabled=true;
    for(unsigned i=0;i<samples.size();++i) {
        const unsigned at=(i+m.origin)%samples.size();
        reinterpret_cast<uint8_t*>(storage[at&3].data())[at>>2]=samples[i];
    }
    for(unsigned i=0;i<4;++i) banks[i]=storage[i].data();
    cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(FrameView(m,banks,storage[0].size()),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
    TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
    TEST_ASSERT_EQUAL_UINT16_ARRAY(expected.data(),output.data(),output.size());
}
}
void test_forced_colour_system_keeps_validation_and_resets_lock() {
    using System=openosc::plot::cvbs_colour::System;
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(bool ntsc:{false,true}) {
        const auto data=ntsc ? ntscCapture() : colourCapture();
        const auto correct=ntsc ? System::Ntsc : System::Pal;
        cvbs::colourMode(cvbs::ColourMode::Fast);
        cvbs::system(correct);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_TRUE(cvbs::colourActive());
        TEST_ASSERT_EQUAL(correct,cvbs::signalInfo().system);
        cvbs::system(ntsc ? System::Pal : System::Ntsc);
        TEST_ASSERT_FALSE(cvbs::valid());
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_FALSE(cvbs::colourActive());
        TEST_ASSERT_EQUAL(System::Unknown,cvbs::signalInfo().system);
        cvbs::system(System::Unknown);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_TRUE(cvbs::colourActive());
        cvbs::system(correct);
        const auto mono=capture(.025,520192,ntsc ? Ntsc : Pal,12500000);
        TEST_ASSERT_TRUE(cvbs::decode(view(mono,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_FALSE(cvbs::colourActive());
        TEST_ASSERT_EQUAL(System::Unknown,cvbs::signalInfo().system);
    }
}
int main(int,char **) {
    UNITY_BEGIN();
    RUN_TEST(test_forced_colour_system_keeps_validation_and_resets_lock);
    RUN_TEST(test_selected_input_colour_and_wrapped_byte_banks);
    RUN_TEST(test_isolated_row_recovery_bounds_and_phase);
    RUN_TEST(test_pal_picture_and_measured_rates);
    RUN_TEST(test_loss_and_recovery);
    RUN_TEST(test_input_guards);
    RUN_TEST(test_capture_phase_and_banked_wrap);
    RUN_TEST(test_both_standards_partial_sync_parity_and_rates);
    RUN_TEST(test_525_picture_and_live_standard_change);
    RUN_TEST(test_progressive_timing_is_not_labelled_interlaced);
    RUN_TEST(test_damaged_vertical_boundary_keeps_usable_picture);
    RUN_TEST(test_unknown_parity_and_reset);
    RUN_TEST(test_interlace_requires_distinct_records_and_expires);
    RUN_TEST(test_interlace_resets_on_timing_and_view_change);
    RUN_TEST(test_clock_variation_missing_pulse_and_short_record);
    RUN_TEST(test_colour_kernels_and_toggle_fallback);
    RUN_TEST(test_colour_rates_and_borrowed_scratch);
    RUN_TEST(test_ntsc_colour_and_identification_without_rendering);
    RUN_TEST(test_colour_identity_changes_and_rejects_unsupported_bursts);
    RUN_TEST(test_ntsc_frequency_offset_wrap_and_short_output);
    RUN_TEST(test_single_burst_impulse_keeps_usable_colour);
    RUN_TEST(test_single_vertical_boundary_and_nonstandard_lines);
    RUN_TEST(test_240p_288p_phase_and_scan_evidence);
    RUN_TEST(test_short_record_uses_only_its_own_rows_and_keeps_holes_black);
    RUN_TEST(test_partial_picture_joins_only_adjacent_capture_portions);
    RUN_TEST(test_missing_vertical_evidence_does_not_invent_progressive);
    RUN_TEST(test_progressive_colour_and_live_source_changes);
    RUN_TEST(test_colour_phase_frequency_gain_noise_and_hum);
    RUN_TEST(test_ntsc_zero_setup_is_decoded_with_documented_fixed_pedestal);
    RUN_TEST(test_burst_loss_and_rate_change_do_not_keep_stale_colour);
    RUN_TEST(test_burst_identification_retry_is_bounded_and_preserves_fast_path);
    return UNITY_END();
}
