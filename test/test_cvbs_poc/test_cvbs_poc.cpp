#include "openosc/ui/scope/cvbs_config.hpp"
// Host-side CVBS decoder checks. Pulse positions and widths follow the PAL
// synthetic video-trigger fixture; picture content is an added test pattern.
#include "openosc/ui/scope/cvbs_poc.hpp"
#include "openosc/ui/scope/cvbs_field_lock.hpp"
#include "openosc/ui/scope/cvbs_levels.hpp"
#include "openosc/ui/scope/cvbs_mono.hpp"
#include "openosc/ui/scope/cvbs_secam_math.hpp"
#include "openosc/acquisition/cvbs_capture_sync.hpp"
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
#include <cstdlib>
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
FrameView view(const std::vector<uint16_t> &data, bool channel=true, uint32_t rate=Rate, uint32_t sequence=0,
               uint64_t timestampUs=0) {
    FrameMetadata m;
    m.sequence=sequence;
    m.timestampUs=timestampUs;
    m.samples=m.ring=data.size(); m.layout=Layout::Linear;
    m.samplesPerSecond={rate,1}; m.channels[0].enabled=channel;
    m.channels[1].enabled=false;
    const uint16_t *banks[4]{data.data()};
    return FrameView(m,banks,data.size());
}
std::vector<uint8_t> image(cvbs::Width*cvbs::Height);
}
void setUp() {
#if OPENOSC_CVBS_CAPTURE_SYNC
    cvbsCaptureSync.configure(false,Channel::Ch1,0);
#endif
#if OPENOSC_CVBS_FIELD_LOCK
    cvbs::preferredField(0);
#endif
 cvbs::position({}); cvbs::fullPicture(false); cvbs::system(openosc::plot::cvbs_colour::System::Unknown); cvbs::source(scope::Channel::Ch1); cvbs::colourMode(cvbs::ColourMode::Off); cvbs::reset(); }
void tearDown() {}

#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_FIELD_LOCK
void test_acquisition_closed_loop() {
    const auto stamp=[](uint64_t ns,uint32_t hz) {
        return VideoPhaseLock::Stamp{uint32_t(ns/1000000000*hz+ns%1000000000*hz/1000000000),uint32_t(ns/1000000),hz};
    };
    unsigned verified=0;
    for (auto standard : {Pal,Ntsc,Standard{Pal.line,312},Standard{Pal.line,313},
                         Standard{Ntsc.line,262},Standard{Ntsc.line,263}})
    for (uint32_t hz : {200000000u,250000000u,280000000u,360000000u})
    for (unsigned ch : {0u,1u})
    for (auto mode : {cvbs::ColourMode::Off,cvbs::ColourMode::Fast,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::High})
    for (unsigned wanted : {0u,1u,2u}) {
        if (!cvbs::isHigh(mode) && wanted) continue; // Fast accepts either field.
        const uint32_t rate=hz==360000000 ? 22500000 : 12500000;
        constexpr uint32_t count=523264;
        cvbs::source(Channel(ch)); cvbs::colourMode(mode);
        cvbs::preferredField(wanted); cvbs::reset();
        cvbsCaptureSync.configure(true,Channel(ch),wanted);
        uint64_t begin=15123456789ULL+ch*11000000+wanted*3700000;
        for (unsigned i=0;i<8;++i) {
            FrameMetadata m; m.sequence=i+1; m.layout=Layout::Linear;
            m.samples=m.ring=count; m.samplesPerSecond={rate,1}; m.timebaseNs=2000000;
            m.channels[ch].enabled=true; m.channels[ch^1].enabled=false;
            TEST_ASSERT_TRUE(cvbsCaptureSync.accepts(m));
            uint64_t event=begin+1000000,wait=0;
            const bool predicted=cvbsCaptureSync.phase().next(stamp(event,hz),wanted,wait);
            if (predicted) event+=wait;
            // Ring freeze latency changes its final window by a few samples;
            // the hardware anchor is mapped into that exact published window.
            const uint64_t first=event-1000000+(i%3)*300;
            const double phase=std::fmod(first*1e-9,standard.lines*standard.line);
            const bool progressive=standard.lines<400;
            auto samples=progressive ? video_fixture::make(rate,count,standard.line,standard.lines,phase,
                    video_fixture::Picture::Bar,false,ch ? .5 : 0) : capture(phase,count,standard,rate);
            if (ch) for (auto &s:samples) s=uint16_t(s<<8);
            m.timestampUs=first/1000;
            const uint16_t *banks[4]{samples.data()};
            FrameView frame(m,banks,samples.size());
            cvbsCaptureSync.anchor(m,stamp(event,hz),int64_t((event-first)*rate/1000000000),predicted);
            TEST_ASSERT_TRUE(cvbs::decode(frame,image.data(),image.size()));
            if (i>=3) {
                TEST_ASSERT_TRUE(predicted);
                TEST_ASSERT_FALSE(cvbs::signalInfo().partial);
                TEST_ASSERT_EQUAL(standard.lines,cvbs::signalInfo().rasterLines);
                if (wanted && !progressive) TEST_ASSERT_EQUAL(wanted,cvbs::signalInfo().field);
                ++verified;
            }
            // Irregular processing times deliberately skip different numbers
            // of fields. They must not change selected phase or truncate data.
            begin=first+uint64_t(count)*1000000000/rate+(i%3==0 ? 37000000 : i%3==1 ? 121000000 : 283000000);
        }
        cvbsCaptureSync.configure(false,Channel(ch),wanted);
    }
    TEST_ASSERT_EQUAL(1920,verified);
}
#endif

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
void test_single_sample_sync_spikes_do_not_make_hq_black_rows() {
    // Flat active video makes a missing resampling row unambiguous. Sweep
    // coarse-scan alignment, sample rates and both timing families; change
    // only one sample within an otherwise valid H pulse.
    for(uint32_t rate : {6000000u,8000000u,12500000u,12727273u,12857143u,22500000u,28000000u})
    for(unsigned lines : {312u,262u}) {
        const double period=lines==312 ? Pal.line : Ntsc.line;
        const unsigned count=std::min(Count,unsigned(rate*.042));
        const auto clean=video_fixture::make(rate,count,period,lines,-.001,video_fixture::Picture::White);
        cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::reset();
        char context[64];std::snprintf(context,sizeof context,"rate=%u lines=%u",rate,lines);
        TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(view(clean,true,rate),image.data(),image.size()),context);
        const auto expected=image;
        unsigned start=unsigned(rate*(120*period+.001))+2;
        while(start && clean[start-1]==uint8_t(-60))--start;
        const unsigned stride=rate>=8000000 ? 8 : rate>=4000000 ? 2 : 1;
        for(unsigned phase=0;phase<stride;++phase) {
            auto damaged=clean;
            const unsigned spike=((start+unsigned(rate*1.7e-6))/stride+1)*stride+phase;
            TEST_ASSERT_EQUAL_UINT8(uint8_t(-60),damaged[spike]);
            damaged[spike]=uint8_t(-45); // Above sync threshold, below porch.
            cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(damaged,true,rate),image.data(),image.size()));
            TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(),image.data(),image.size());
        }
    }
}
void test_sync_confirmation_is_bounded_and_does_not_fill_real_holes() {
    constexpr uint32_t rate=12500000;
    auto clean=video_fixture::make(rate,Count,Pal.line,312,-.001,video_fixture::Picture::White);
    cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,rate),image.data(),image.size()));
    const auto expected=image;
    const unsigned start=unsigned(rate*(120*Pal.line+.001));
    const unsigned spike=((start+unsigned(rate*1.7e-6))/8+1)*8;
    auto damaged=clean;
    // Two high samples confirm a real edge: do not conceal arbitrarily damaged
    // sync or replace missing lines. Keep the normal HQ coverage guard.
    damaged[spike]=damaged[spike+1]=uint8_t(-45);
    cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(view(damaged,true,rate),image.data(),image.size()));
    TEST_ASSERT_TRUE(expected!=image);
    bool black=false;
    for(unsigned y=0;y<cvbs::Height;++y)
        black|=std::all_of(image.begin()+y*cvbs::Width,image.begin()+(y+1)*cvbs::Width,[](uint8_t v){return v==0;});
    TEST_ASSERT_TRUE(black);
    // A high last sample on a coarse position has no confirming neighbour.
    // End before the second V train, so the scanner cannot stop early after
    // finding two fields. ASan checks the read while the partial preview works.
    clean.resize(200001);
    for(unsigned i=clean.size()-100;i+1<clean.size();++i)clean[i]=uint8_t(-60);
    clean.back()=uint8_t(-45);
    cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,rate),image.data(),image.size()));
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
                                  double amplitude=10,Standard standard=Pal,double setup=0,double whitePerSync=7.0/3) {
    constexpr double tau=6.283185307179586;
    const auto count=std::min<uint32_t>(520192,uint32_t(rate*.04161536));
    auto data=progressive ? video_fixture::make(rate,count,Pal.line,progressive,start,video_fixture::Picture::Black) :
        capture(start,count,standard,rate);
    unsigned row=0;
    for(unsigned i=1;i+uint32_t(rate*standard.line)<data.size();++i) {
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
                code+=50*whitePerSync*(setup+(1-setup)*(y+u*std::cos(angle)+sign*v*std::sin(angle)));
            }
            data[i+j]=uint8_t(int8_t(std::clamp(int(std::lround(code)),-128,127)));
        }
        i=end;
    }
    return data;
}
// Thin stationary horizontal stripes expose nearest-line tie flips without
// requiring private captures. Move only ordinary sync pulses by one ADC sample;
// the active picture, broad V, burst and field order stay unchanged.
void test_fast_horizontal_stripes_ignore_small_sync_jitter() {
    for(unsigned rate:{12500000u,12727273u,12857143u})
    for(double start:{.0198,.0398}) {
        auto original=colourCapture(true,rate,start);
        std::vector<unsigned> sync;
        for(unsigned i=2;i+unsigned(rate*64e-6)<original.size();++i) {
            if(int8_t(original[i])!=-60 || int8_t(original[i-1])==-60)continue;
            unsigned end=i;while(end<original.size() && int8_t(original[end])==-60)++end;
            if(end-i>=rate*3.5e-6 && end-i<=rate*6.5e-6) {
                sync.push_back(i);
                for(unsigned j=unsigned(rate*12e-6);j<unsigned(rate*61e-6);++j)
                    original[i+j]=uint8_t(sync.size()%2 ? 60 : -10);
            }
            i=end;
        }
        for(bool full:{false,true}) for(int v:{-1,0,1})
        for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::Fast}) {
            std::vector<unsigned> reference;
            for(int jitter:{-1,1}) {
                auto data=original;
                for(auto at:sync) {
                    unsigned end=at;while(int8_t(original[end])==-60)++end;
                    std::fill(data.begin()+at,data.begin()+end,uint8_t(-10));
                    std::fill(data.begin()+int(at)+jitter,data.begin()+int(end)+jitter,uint8_t(-60));
                }
                cvbs::fullPicture(full);cvbs::position({0,int8_t(v)});
                cvbs::colourMode(mode);cvbs::reset();
                std::vector<uint16_t> pixels(cvbs::Width*cvbs::Height);
                TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2));
                TEST_ASSERT_EQUAL(mode==cvbs::ColourMode::Fast,cvbs::colourActive());
                std::vector<unsigned> bright;
                for(unsigned y=0;y<cvbs::Height;++y) {
                    const unsigned at=y*cvbs::Width+120;
                    const unsigned value=cvbs::colourActive() ? ((pixels[at]>>5)&63)*4 : reinterpret_cast<uint8_t*>(pixels.data())[at];
                    if(value>120)bright.push_back(y);
                }
                if(!full)TEST_ASSERT_GREATER_THAN(20,bright.size());
                if(jitter<0)reference=bright;
                else {
                    TEST_ASSERT_EQUAL(reference.size(),bright.size());
                    if(!reference.empty())TEST_ASSERT_EQUAL_UINT32_ARRAY(reference.data(),bright.data(),reference.size());
                }
            }
        }
    }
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
            for(auto &v:scratch.weights)v=7.25f;
            scratch.windowCount=scope::SpectrumStorage::Capacity;
            scratch.beginVideo();
            TEST_ASSERT_EQUAL_UINT(0,scratch.windowCount);
            std::memset(&scratch.videoArea,0xA5,sizeof scratch.videoArea);
            cvbs::colourMode(mode);cvbs::reset();
            char context[64];std::snprintf(context,sizeof context,"colour rate %u mode %u",rate,unsigned(mode));
            TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(output.data()),output.size()*2,&scratch.videoLine,&scratch.videoMix,true,&scratch.videoArea),context);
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
            const auto expected=kind==0 ? ColourSystem::Pal : kind==1 ? ColourSystem::Ntsc : kind==2 ? ColourSystem::Ntsc443 : ColourSystem::Unknown;
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==expected);
            TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off && kind<3,cvbs::colourActive());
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
            const double expected=(124.5-(length<300 ? 19 : 23))*cvbs::Height/(length<300 ? 223 : 272);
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
        // Blank=-30, sync=-60: physical PAL white is +40, so code 0 is 109/255.
        TEST_ASSERT_INT_WITHIN(3,prefix ? 0 : 109,image[130*cvbs::Width+128]);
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
// Compare a short record with the same samples inside a full-field reference.
// Horizontal stripes expose half-line mistakes which broad vertical bars hide.
void test_hq_partial_join_preserves_measured_field_geometry() {
    cvbs::colourMode(cvbs::ColourMode::MonoHigh);
    for (auto standard : {Pal,Ntsc}) for (unsigned progressive : {0u,1u,2u})
    for (unsigned parity=0;parity<(progressive ? 1u : 2u);++parity)
    for (unsigned hphase=0;hphase<(progressive ? 2u : 1u);++hphase) {
        const unsigned whole=standard.lines/2+(progressive==2);
        const double period=standard.line*(progressive ? whole : standard.lines/2.0);
        const double start=.001+parity*period;
        auto data=progressive ? video_fixture::make(Rate,Count,standard.line,whole,start,video_fixture::Picture::White,false,hphase*.5) :
            capture(start,Count,standard);
        for(unsigned i=0;i<data.size();++i) if(int8_t(data[i])>=0) {
            const unsigned row=unsigned((start+double(i)/Rate)/standard.line);
            data[i]=uint8_t((row/3)%3*30);
        }
        // Deliberately retain state across scan/phase changes: a newly measured
        // interval must replace the preceding source's geometry immediately.
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,Rate,1),image.data(),image.size()));
        const auto reference=image;
        TEST_ASSERT_FALSE(cvbs::signalInfo().partial);
        const double first=progressive || standard.lines==625 ? 0 : 3*standard.line;
        const unsigned cut=unsigned((first+(parity+1)*period-start+.002)*Rate);
        const unsigned length=233000;
        TEST_ASSERT_LESS_THAN(data.size(),cut+length);
        std::vector<uint16_t> part(data.begin()+cut,data.begin()+cut+length);
        TEST_ASSERT_TRUE(cvbs::decode(view(part,true,Rate,2),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::signalInfo().partial);
        TEST_ASSERT_EQUAL(0,cvbs::signalInfo().fieldMilliHz);
        TEST_ASSERT_FALSE(cvbs::signalInfo().interlaced);
        TEST_ASSERT_FALSE(cvbs::signalInfo().progressive);
        // These bottom rows are all from the reference field, before the short
        // record's V boundary. Allow sampling/rounding, not a half-line shift.
        unsigned difference=0;
        for(unsigned y=105;y<138;++y) for(unsigned x=40;x<220;++x)
            difference+=unsigned(std::abs(int(image[y*cvbs::Width+x])-reference[y*cvbs::Width+x]));
        TEST_ASSERT_LESS_THAN_UINT32(33*180*2,difference);
        // Repainting a held record must not keep changing the geometry.
        const auto joined=image;
        TEST_ASSERT_TRUE(cvbs::decode(view(part,true,Rate,2),image.data(),image.size()));
        TEST_ASSERT_TRUE(image==joined);
    }
}

void test_hq_partial_geometry_is_cleared_on_reset_and_lost_sync() {
    cvbs::colourMode(cvbs::ColourMode::MonoHigh);
    auto full=capture(.001);
    for(unsigned i=0;i<full.size();++i) if(int8_t(full[i])>=0)
        full[i]=uint8_t(((i/640)/3)%3*30);
    const unsigned cut=210000;
    std::vector<uint16_t> part(full.begin()+cut,full.begin()+cut+233000);
    TEST_ASSERT_TRUE(cvbs::decode(view(part,true,Rate,1),image.data(),image.size()));
    const auto unknown=image;
    for(bool lose:{false,true}) {
        TEST_ASSERT_TRUE(cvbs::decode(view(full,true,Rate,2),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::decode(view(part,true,Rate,3),image.data(),image.size()));
        TEST_ASSERT_FALSE(image==unknown); // The measured interlace fixed the join.
        if(lose) {
            const std::vector<uint16_t> silence(Count,0);
            TEST_ASSERT_FALSE(cvbs::decode(view(silence,true,Rate,4),image.data(),image.size()));
        } else cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(view(part,true,Rate,5),image.data(),image.size()));
        TEST_ASSERT_TRUE(image==unknown); // No stale scan assumption on reacquisition.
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
void test_colour_level_drift_is_slow_and_hold_does_not_advance_it() {
    using openosc::plot::cvbs_colour::LevelTracker;
    LevelTracker levels;
    TEST_ASSERT_TRUE(levels.due(1,1,1000000,true));
    levels.observe(-57,42,1,1,1000000);
    TEST_ASSERT_FALSE(levels.due(1,2,1100000,true));
    TEST_ASSERT_FALSE(levels.due(1,1,2000000,true));
    TEST_ASSERT_FALSE(levels.due(1,2,2000000,false));
    TEST_ASSERT_FALSE(levels.due(1,2,900000,true));
    TEST_ASSERT_TRUE(levels.due(1,2,1250000,true));
    levels.observe(-58,39.666667f,1,2,1250000);
    // One-code pedestal wobble must not become a whole-picture gain jump.
    TEST_ASSERT_FLOAT_WITHIN(.05f,-57,levels.black);
    TEST_ASSERT_FLOAT_WITHIN(.1f,42,levels.span);
    uint64_t now=1250000;
    for(unsigned seq=3;seq<203;++seq) {
        now+=250000;
        TEST_ASSERT_TRUE(levels.due(1,seq,now,true));
        levels.observe(-58,39.666667f,1,seq,now);
    }
    TEST_ASSERT_FLOAT_WITHIN(.02f,-58,levels.black);
    TEST_ASSERT_FLOAT_WITHIN(.02f,39.666667f,levels.span);
    const auto before=levels;
    levels.observe(-30,80,1,203,now+60000000);
    TEST_ASSERT_FLOAT_WITHIN(.17f,before.black,levels.black);
    TEST_ASSERT_FLOAT_WITHIN(.4f,before.span,levels.span);
    TEST_ASSERT_TRUE(levels.due(2,204,now+61000000,true));
    levels.observe(-20,100,2,204,now+61000000);
    TEST_ASSERT_EQUAL_FLOAT(-20,levels.black); TEST_ASSERT_EQUAL_FLOAT(100,levels.span);
}
void test_colour_pedestal_wobble_does_not_pump_picture_or_held_record() {
    constexpr unsigned rate=12500000;
    const auto clean=colourCapture(true,rate);
    auto wobble=clean,bright=clean;
    for(unsigned i=1;i+800<clean.size();++i) {
        if(int8_t(clean[i])!=-60 || int8_t(clean[i-1])==-60)continue;
        unsigned end=i;while(end<clean.size() && int8_t(clean[end])==-60)++end;
        if(end-i>=rate*3.5e-6 && end-i<=rate*6.5e-6) {
            for(unsigned j=unsigned(rate*9.2e-6);j<unsigned(rate*10.6e-6);++j)
                wobble[i+j]=uint8_t(int8_t(clean[i+j])-1);
            for(unsigned j=unsigned(rate*12e-6);j<unsigned(rate*62e-6);++j)
                bright[i+j]=uint8_t(std::min(120,int(int8_t(clean[i+j]))+20));
        }
        i=end;
    }
    std::vector<uint16_t> pixels(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
        cvbs::colourMode(mode); cvbs::reset();
        auto decode=[&](const auto &samples,unsigned seq,uint64_t now,bool live=true) {
            TEST_ASSERT_TRUE(cvbs::decode(view(samples,true,rate,seq,now),
                reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2,nullptr,nullptr,live));
            TEST_ASSERT_TRUE(cvbs::colourActive());
        };
        decode(clean,1,1000000); const auto reference=pixels;
        decode(wobble,2,1100000); TEST_ASSERT_TRUE(pixels==reference);
        decode(wobble,3,2000000,false); TEST_ASSERT_TRUE(pixels==reference);
        decode(wobble,4,1400000); const auto corrected=pixels;
        for(unsigned i=0;i<20;++i) {
            decode(wobble,4,1400000); TEST_ASSERT_TRUE(pixels==corrected);
        }
        int original[3];meanRgb(reference,42,original);
        decode(bright,5,1500000);
        int changed[3];meanRgb(pixels,42,changed);
        TEST_ASSERT_GREATER_THAN(original[0]+20,changed[0]); // Real video changes remain immediate.
        cvbs::reset(); decode(wobble,6,1600000);
        TEST_ASSERT_FALSE(pixels==reference); // An explicit reset calibrates from the new reference.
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
// A narrow off-carrier spur may dominate energy without destroying PAL phase
// coherence. This models the captured M5 DAC-image failure, independently of
// its picture content. Pure interference and a wrong phase signature still fail.
void test_pal_identification_with_coherent_burst_and_spur() {
    namespace colour=openosc::plot::cvbs_colour;
    for(uint32_t rate:{12500000u,12857143u,22500000u}) {
        std::vector<uint32_t> lines(36);
        scope::VideoLineScratch scratchLine; scope::VideoMixScratch scratchMix;
        colour::bind(&scratchLine,&scratchMix);
        for(unsigned scenario=0;scenario<3;++scenario) {
            std::vector<uint16_t> data(unsigned(rate*Pal.line*38),uint8_t(-10));
            for(unsigned i=0;i<lines.size();++i) {
                lines[i]=100+unsigned(i*rate*Pal.line);
                for(unsigned j=unsigned(rate*5.2e-6);j<unsigned(rate*8.1e-6);++j) {
                    const double t=double(lines[i]+j)/rate;
                    const double swing=scenario==2 ? 0 : (i&1 ? .7853981633974483 : -.7853981633974483);
                    const double carrier=scenario==1 ? 0 : 20*std::cos(6.283185307179586*4433618.75*t+swing);
                    const double spur=22*std::cos(6.283185307179586*2700000*t+.23);
                    data[lines[i]+j]=uint8_t(int8_t(std::lround(20+carrier+spur)));
                }
            }
            cvbs::reset(); colour::system(ColourSystem::Pal);
            const auto found=colour::prepare(view(data,true,rate),lines.data(),lines.size(),625,false);
            TEST_ASSERT_TRUE(found==(scenario==0 ? ColourSystem::Pal : ColourSystem::Unknown));
        }
        colour::bind(nullptr,nullptr);
    }
    colour::system(ColourSystem::Unknown);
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
            // At the final active line only, two agreeing preceding bursts
            // replace the unavailable following burst. A damaged predecessor
            // still refuses colour; no evidence is carried from another frame.
            TEST_ASSERT_TRUE(colour::row(view(data,true,rate),lines[40],output,256,fast,0,true));
            lock(); blank(40); blank(41); blank(39);
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[40],output,256,fast,0,true));
            lock(); blank(0);
            TEST_ASSERT_FALSE(colour::row(view(data,true,rate),lines[0],output,256,fast,0,true));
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
void test_colour_variants_share_kernels_and_manual_selection() {
    struct Variant { ColourSystem system; Standard scan; double carrier,setup,ratio; bool pal; };
    const Variant variants[]={
        {ColourSystem::NtscJ,Ntsc,3579545.454545,0,2.5,false},
        {ColourSystem::Pal60,Ntsc,4433618.75,0,7.0/3,true},
        {ColourSystem::Ntsc443,Ntsc,4433618.75,.075,2.5,false},
        {ColourSystem::PalM,Ntsc,3575611.49,.075,2.5,true},
        {ColourSystem::PalN,Pal,3582056.25,0,7.0/3,true}
    };
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(auto v:variants) {
        const auto data=v.pal ? colourCapture(true,12500000,.025,v.carrier,.37,0,15,v.scan,v.setup,v.ratio) :
            ntscCapture(12500000,.025,v.carrier,25,false,v.setup);
        for(auto preference:{ColourSystem::Unknown,v.system}) {
            cvbs::system(preference);
            for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
                cvbs::colourMode(mode);cvbs::reset();
                TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
                const auto expected=v.system==ColourSystem::NtscJ && preference==ColourSystem::Unknown ? ColourSystem::Ntsc : v.system;
                TEST_ASSERT_EQUAL(expected,cvbs::signalInfo().system);
                TEST_ASSERT_EQUAL(v.scan.lines,cvbs::signalInfo().rasterLines);
                TEST_ASSERT_EQUAL(mode!=cvbs::ColourMode::Off,cvbs::colourActive());
                if(mode==cvbs::ColourMode::Off) continue;
                if(v.pal) {
                    for(unsigned primary=0;primary<3;++primary) {
                        int rgb[3];meanRgb(output,42+primary*85,rgb);
                        TEST_ASSERT_INT_WITHIN(25,153,rgb[primary]);
                        TEST_ASSERT_LESS_THAN(25,rgb[(primary+1)%3]);
                        TEST_ASSERT_LESS_THAN(25,rgb[(primary+2)%3]);
                    }
                } else if(preference!=ColourSystem::Unknown || v.system!=ColourSystem::NtscJ) ntscBars(output,25,153,true);
            }
        }
    }
}

void test_ntsc_dark_mono_uses_sync_not_picture_white() {
    constexpr uint32_t rate=12500000;
    auto data=ntscCapture();
    for(unsigned i=1;i+unsigned(rate*Ntsc.line)<data.size();++i) {
        if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
        unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
        if(end-i<rate*3.5e-6 || end-i>rate*6.5e-6)continue;
        std::fill(data.begin()+i+unsigned(rate*9.2e-6),data.begin()+i+unsigned(rate*62e-6),uint8_t(-1));
        i=end;
    }
    cvbs::colourMode(cvbs::ColourMode::Off);
    TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size()));
    TEST_ASSERT_LESS_THAN(10,*std::max_element(image.begin(),image.end()));
}
void test_colour_tail_needs_active_pixels_not_whole_line() {
    namespace colour=openosc::plot::cvbs_colour;
    constexpr uint32_t rate=20000000;
    auto data=colourCapture(true,rate);
    std::vector<uint32_t> rows;
    for(unsigned i=1;i+unsigned(rate*64e-6)<data.size();++i) {
        if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
        unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
        if(end-i>=rate*3.5e-6 && end-i<=rate*6.5e-6)rows.push_back(i);
        i=end;
    }
    TEST_ASSERT_GREATER_THAN(100,rows.size());
    const auto start=rows[100];data.resize(start+unsigned(rate*62.2e-6));
    colour::bind(nullptr,nullptr);colour::invalidate();
    TEST_ASSERT_EQUAL(ColourSystem::Pal,colour::prepare(view(data,true,rate),rows.data(),36,625,true));
    uint16_t output[256];
    for(bool fast:{false,true}) TEST_ASSERT_TRUE(colour::row(view(data,true,rate),start,output,256,fast));
    TEST_ASSERT_FALSE(colour::row(view(data,true,rate),start,output,257,true));
    data.resize(start+unsigned(rate*61.4e-6));
    TEST_ASSERT_FALSE(colour::row(view(data,true,rate),start,output,256,true));
}
// A burst over flat grey must not turn into a visible colour pattern. Include
// Fs=3*fsc (coincident sampled notches), and live PAL/NTSC cache changes.
void test_colour_flat_grey_and_coincident_notches() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    cvbs::reset();
    for(uint32_t rate:{12500000u,13300856u,22500000u,12500000u}) {
        for(bool ntsc:{false,true,false}) {
            auto data=ntsc ? ntscCapture(rate) : colourCapture(true,rate,.025,4433618.75);
            const auto line=ntsc ? Ntsc.line : Pal.line;
            for(unsigned i=1;i+unsigned(rate*line)<data.size();++i) {
                if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
                unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
                if(end-i<rate*3.5e-6 || end-i>rate*6.5e-6)continue;
                for(unsigned j=unsigned(rate*12e-6);j<unsigned(rate*62e-6);++j)data[i+j]=40;
                i=end;
            }
            for(auto mode:{cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
                cvbs::colourMode(mode);
                TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
                TEST_ASSERT_TRUE(cvbs::colourActive());
                int lo[3]={255,255,255},hi[3]={};
                for(unsigned y=12;y<132;++y)for(unsigned x=12;x<244;++x) {
                    const unsigned p=output[y*256+x];
                    const int rgb[]={int(p>>11)*255/31,int((p>>5)&63)*255/63,int(p&31)*255/31};
                    for(unsigned c=0;c<3;++c){lo[c]=std::min(lo[c],rgb[c]);hi[c]=std::max(hi[c],rgb[c]);}
                    TEST_ASSERT_INT_WITHIN(9,rgb[0],rgb[2]);
                }
                TEST_ASSERT_LESS_OR_EQUAL(9,hi[0]-lo[0]);
                TEST_ASSERT_LESS_OR_EQUAL(5,hi[1]-lo[1]);
                TEST_ASSERT_LESS_OR_EQUAL(9,hi[2]-lo[2]);
            }
        }
    }
}
void test_pal_vbi_is_outside_preview_crop() {
    const auto clean=capture(.001);
    auto vbi=clean;
    for(unsigned i=0;i<vbi.size();++i) {
        const double line=(.001+double(i)/Rate)/Pal.line;
        const double field=std::fmod(line,312.5),x=line-std::floor(line);
        if(field>=19 && field<22 && x>.19 && x<.96) vbi[i]=uint8_t(i&4 ? 65 : -10);
    }
    cvbs::reset();TEST_ASSERT_TRUE(cvbs::decode(view(clean),image.data(),image.size()));
    const auto expected=image;
    cvbs::reset();TEST_ASSERT_TRUE(cvbs::decode(view(vbi),image.data(),image.size()));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(),image.data(),image.size());
}

void test_ntsc_caption_and_xds_are_outside_preview_crop() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    // Independent line numbering: captions on 21, field-2 data on 284;
    // picture begins on 22 / 285. Exercise both selected fields, NTSC-M/J,
    // and shorter 22.5 MS/s records as well as complete field intervals.
    for(unsigned rate:{12500000u,22500000u}) for(double start:{.001,.020})
    for(double setup:{.075,0.0}) {
        const auto clean=ntscCapture(rate,start,3579545.454545,25,false,setup);
        auto vbi=clean;
        unsigned changed=0;
        for(unsigned i=0;i<vbi.size();++i) {
            const double t=start+double(i)/rate;
            const double line=std::fmod(t/Ntsc.line,525.0);
            const unsigned number=unsigned(line)+1;
            const double x=(line-std::floor(line))*Ntsc.line;
            if((number==21 || number==284) && x>10.5e-6 && x<61e-6) {
                vbi[i]=uint8_t(i&8 ? 65 : -10); ++changed;
            }
        }
        TEST_ASSERT_GREATER_THAN(0,changed);
        for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,
                      cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            cvbs::colourMode(mode);
            cvbs::system(setup==0 ? ColourSystem::NtscJ : ColourSystem::Ntsc);
            cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(clean,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_EQUAL(!cvbs::isMono(mode),cvbs::colourActive());
            const auto expected=output;
            cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(view(vbi,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
            TEST_ASSERT_EQUAL(!cvbs::isMono(mode),cvbs::colourActive());
            TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(),output.data(),
                output.size()*(cvbs::isMono(mode) ? 1 : 2));
        }
    }
}

void test_four_picture_modes_switch_and_hold() {
    const auto samples=colourCapture();
    auto frame=view(samples,true,12500000,7);
    const size_t count=cvbs::Width*cvbs::Height;
    std::vector<uint16_t> output(count+8,0xa55a);
    cvbs::colourMode(cvbs::ColourMode::Off);
    for(unsigned round=0;round<2;++round) {
        for(auto expected:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,
                           cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            TEST_ASSERT_TRUE(cvbs::colourMode()==expected);
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(output.data()),count*2));
            TEST_ASSERT_EQUAL(!cvbs::isMono(expected),cvbs::colourActive());
            TEST_ASSERT_TRUE(cvbs::signalInfo().system==ColourSystem::Pal);
            for(unsigned i=0;i<8;++i)TEST_ASSERT_EQUAL_HEX16(0xa55a,output[count+i]);
            const auto held=output;
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(output.data()),count*2));
            TEST_ASSERT_TRUE(held==output);
            cvbs::colourMode(cvbs::nextMode(expected));
            TEST_ASSERT_FALSE(cvbs::valid());
        }
    }
    TEST_ASSERT_TRUE(cvbs::nextMode(cvbs::ColourMode::High)==cvbs::ColourMode::Off);
    // Mono HQ must also work with only the one-byte picture buffer.
    cvbs::colourMode(cvbs::ColourMode::MonoHigh);
    TEST_ASSERT_TRUE(cvbs::decode(frame,image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::colourActive());
}
#if OPENOSC_CVBS_FIELD_LOCK
void test_field_preference_retains_picture_and_bounds_retries() {
    cvbs::colourMode(cvbs::ColourMode::MonoHigh); cvbs::preferredField(2);
    const auto selected=capture(.001), other=capture(.021);
    TEST_ASSERT_TRUE(cvbs::decode(view(selected,true,Rate,1),image.data(),image.size()));
    TEST_ASSERT_EQUAL(2,cvbs::signalInfo().field);
    const auto original=image;
    for(unsigned seq=2;seq<=3;++seq) {
        TEST_ASSERT_FALSE(cvbs::decode(view(other,true,Rate,seq),image.data(),image.size()));
        TEST_ASSERT_TRUE(cvbs::valid()); TEST_ASSERT_TRUE(cvbs::fieldDeferred());
        TEST_ASSERT_TRUE(image==original); TEST_ASSERT_EQUAL(2,cvbs::signalInfo().field);
    }
    TEST_ASSERT_TRUE(cvbs::decode(view(other,true,Rate,4),image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::fieldDeferred()); TEST_ASSERT_EQUAL(1,cvbs::signalInfo().field);
    TEST_ASSERT_FALSE(cvbs::decode(view(other,true,Rate,5),image.data(),image.size()));
    TEST_ASSERT_TRUE(cvbs::fieldDeferred());
    TEST_ASSERT_TRUE(cvbs::decode(view(other,true,Rate,5),image.data(),image.size(),nullptr,nullptr,false));
    TEST_ASSERT_FALSE(cvbs::fieldDeferred()); TEST_ASSERT_EQUAL(1,cvbs::signalInfo().field);
    const auto blank=std::vector<uint16_t>(Count,uint8_t(0));
    TEST_ASSERT_FALSE(cvbs::decode(view(blank,true,Rate,6),image.data(),image.size()));
    TEST_ASSERT_FALSE(cvbs::valid()); TEST_ASSERT_FALSE(cvbs::displayInfo().measured);
}
void test_field_preference_leaves_fast_unchanged() {
    const auto data=colourCapture();
    std::vector<uint16_t> pixels(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::Fast}) {
        cvbs::preferredField(0); cvbs::colourMode(mode);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000,1),reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2));
        const auto reference=pixels;
        for(unsigned field:{1u,2u}) {
            cvbs::preferredField(field);
            for(unsigned seq=2;seq<6;++seq) {
                TEST_ASSERT_TRUE(cvbs::decode(view(data,true,12500000,seq),reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2));
                TEST_ASSERT_FALSE(cvbs::fieldDeferred()); TEST_ASSERT_TRUE(pixels==reference);
            }
        }
    }
}
#endif
#if OPENOSC_CVBS_OVERLAP
void test_decode_checkpoints_preserve_pixels_and_hold() {
    for(bool ntsc : {false,true}) {
        const auto samples=ntsc ? ntscCapture() : colourCapture();
        const auto frame=view(samples,true,12500000,9);
        std::vector<uint16_t> pixels(cvbs::Width*cvbs::Height);
        for(auto mode : {cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,
                         cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            cvbs::colourMode(mode);cvbs::reset();
            cvbsCaptureSync.prefetch(nullptr,nullptr);
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2));
            const auto expected=pixels;
            cvbs::reset();
            unsigned calls=0;
            cvbsCaptureSync.prefetch([](void *p) { ++*static_cast<unsigned*>(p); },&calls);
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2));
            TEST_ASSERT_TRUE(pixels==expected);
            TEST_ASSERT_GREATER_THAN(1,calls); // Every live mode services capture; HOLD never does.
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(1+(cvbs::Height+7)/8,calls);
            calls=0;
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(pixels.data()),pixels.size()*2,nullptr,nullptr,false));
            TEST_ASSERT_EQUAL_UINT32(0,calls); // HOLD must not arm acquisition.
            cvbsCaptureSync.prefetch(nullptr,nullptr);
        }
    }
}
#endif
// Independent flat-patch FM fixture. No generator tables or decoder filter
// coefficients are used. Transient pre-emphasis is covered by host fixtures.
std::vector<uint16_t> secamCapture(uint32_t rate,bool ident=true) {
    auto data=capture(.0031,Count,Pal,rate);
    double phase=.731;int previous=-1;
    for(unsigned i=0;i<data.size();++i) {
        const double t=.0031+double(i)/rate;
        const int whole=int(t/64e-6),line=whole%625;
        const double x=t-whole*64e-6;
        if(line<5 || (line>=310 && line<318) || line>=623)continue;
        if(previous!=whole){phase=.731;previous=whole;}
        const bool blue=(whole&1)!=0,active=x>=12e-6 && x<62e-6;
        const unsigned bar=unsigned(std::clamp((x-12e-6)/50e-6*3,0.,2.));
        const double y=.75*(bar==0 ? .299 : bar==1 ? .587 : .114);
        const double component=active ? (blue ? 1.505*((bar==2 ? .75 : 0)-y) : -1.902*((bar==0 ? .75 : 0)-y)) : 0;
        phase+=6.283185307179586*( (blue ? 4250000 : 4406250)+component*(blue ? 230000 : 280000))/rate;
        if(x<4.7e-6)continue;
        const bool carrier=x>=(ident ? 5.6e-6 : 12e-6) && x<63e-6;
        data[i]=uint8_t(int8_t(std::lround(-10+(active ? (350./3)*y : 0)+(carrier ? 14*std::cos(phase) : 0))));
    }
    return data;
}
void test_secam_line_ident_and_primary_colours() {
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(unsigned rate:{12500000u,22500000u}) for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast}) {
        cvbs::reset();cvbs::colourMode(mode);
        auto data=secamCapture(rate);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_EQUAL(ColourSystem::Secam,cvbs::signalInfo().system);
        TEST_ASSERT_TRUE(cvbs::colourActive());
        for(unsigned primary=0;primary<3;++primary) {
            int rgb[3];meanRgb(output,42+85*primary,rgb);
            for(unsigned c=0;c<3;++c)TEST_ASSERT_INT_WITHIN(12,c==primary ? 191 : 0,rgb[c]);
        }
        cvbs::reset();data=secamCapture(rate,false);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_FALSE(cvbs::colourActive());
        TEST_ASSERT_EQUAL(ColourSystem::Unknown,cvbs::signalInfo().system);
    }
}
void test_secam_pal_transition_rebuilds_borrowed_columns() {
    constexpr unsigned rate=12500000;
    auto fm=secamCapture(rate),pal=colourCapture(true,rate);
    std::vector<uint16_t> baseline(cvbs::Width*cvbs::Height),output(baseline.size());
    cvbs::colourMode(cvbs::ColourMode::High);cvbs::reset();
    TEST_ASSERT_TRUE(cvbs::decode(view(pal,true,rate),reinterpret_cast<uint8_t*>(baseline.data()),baseline.size()*2));
    for(unsigned repeat=0;repeat<3;++repeat) {
        TEST_ASSERT_TRUE(cvbs::decode(view(fm,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_EQUAL(ColourSystem::Secam,cvbs::signalInfo().system);
        TEST_ASSERT_TRUE(cvbs::decode(view(pal,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2));
        TEST_ASSERT_EQUAL(ColourSystem::Pal,cvbs::signalInfo().system);
        TEST_ASSERT_EQUAL_UINT16_ARRAY(baseline.data(),output.data(),output.size());
    }
}
// Independent legacy pulse timing; absolute phase, including half-line fields.
std::vector<uint16_t> legacyCapture(unsigned raster,double phase,unsigned rate=12500000,unsigned ePulses=6) {
    std::vector<uint16_t> data(Count);
    const double h=1./(25*raster),start=raster==405 ? 16e-6 : 8.9e-6,span=raster==405 ? 80e-6 : 38e-6;
    const double broad=raster==405 ? 40e-6 : 20e-6;
    const unsigned pulses=raster==405 ? 8 : ePulses;
    for(unsigned i=0;i<data.size();++i) {
        const double t=phase+double(i)/rate,x=std::fmod(t,h),v=std::fmod(t,.02);
        const bool sync=v<pulses*h/2 ? std::fmod(v,h/2)<broad : x<(raster==405 ? 9.3e-6 : 2.5e-6);
        const bool active=x>=start && x<start+span;
        data[i]=uint8_t(int8_t(sync ? -60 : -10+(active ? int((350./3)*(x-start)/span) : 0)));
    }
    return data;
}
void test_819_single_pulse_and_compatibility() {
    for(unsigned pulses:{1u,6u})for(unsigned rate:{12500000u,12727273u,12857143u})
    for(double phase:{.0031,.0231})for(bool full:{false,true}) {
        const auto data=legacyCapture(819,phase,rate,pulses);
        for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            cvbs::reset();cvbs::fullPicture(full);cvbs::colourMode(mode);
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size(),nullptr,nullptr,false));
            TEST_ASSERT_EQUAL(819,cvbs::signalInfo().rasterLines);
            TEST_ASSERT_EQUAL(ColourSystem::SystemE,cvbs::signalInfo().system);
            TEST_ASSERT_UINT_WITHIN(10,50000,cvbs::signalInfo().fieldMilliHz);
            TEST_ASSERT_EQUAL(phase<.02 ? 2 : 1,cvbs::signalInfo().field);
        }
    }
}
void test_819_rejects_isolated_wrong_width_and_wrong_period_pulses() {
    // Preserve the earlier six-pulse short-record behaviour. Single-pulse
    // qualification deliberately waits for two boundaries instead.
    for(unsigned pulses:{6u,1u}) {
        const auto shortData=legacyCapture(819,.0031,22500000,pulses);
        cvbs::reset();
        TEST_ASSERT_EQUAL(pulses==6,cvbs::decode(view(shortData,true,22500000),image.data(),image.size()));
    }
    const unsigned rate=12500000;
    for(unsigned fault:{0u,1u,2u}) {
        auto data=legacyCapture(819,.0031,rate,1);
        // Remove the second V, shorten all V pulses, or move the second V.
        for(unsigned i=1;i<data.size();++i) {
            if(int8_t(data[i])!=-60 || int8_t(data[i-1])==-60)continue;
            unsigned end=i;while(end<data.size() && int8_t(data[end])==-60)++end;
            if(end-i>rate*18e-6) {
                if(fault==0 && i>rate*.03)std::fill(data.begin()+i,data.begin()+end,uint8_t(-10));
                if(fault==1)std::fill(data.begin()+i+unsigned(rate*15e-6),data.begin()+end,uint8_t(-10));
                if(fault==2 && i>rate*.03) {
                    std::fill(data.begin()+i,data.begin()+end,uint8_t(-10));
                    const unsigned moved=i+unsigned(rate*.0004);
                    std::fill(data.begin()+moved,data.begin()+moved+end-i,uint8_t(-60));
                    break;
                }
            }
            i=end;
        }
        cvbs::reset();TEST_ASSERT_FALSE(cvbs::decode(view(data,true,rate),image.data(),image.size()));
    }
    // Ordinary PAL H pulses plus an isolated broad pulse never become System E.
    auto data=capture(.0031,Count,Pal,rate);
    for(unsigned i=0;i<data.size();++i)if(int8_t(data[i])==-60)data[i]=uint8_t(-10);
    for(unsigned i=0;i+unsigned(rate*64e-6)<data.size();i+=unsigned(rate*64e-6))
        std::fill(data.begin()+i,data.begin()+i+unsigned(rate*4.7e-6),uint8_t(-60));
    std::fill(data.begin()+10000,data.begin()+10250,uint8_t(-60));
    cvbs::reset();TEST_ASSERT_FALSE(cvbs::decode(view(data,true,rate),image.data(),image.size()));
}
// Independent reference markers use published aperture midpoints, not the
// decoder's crop constants. Sync is supplied by the existing pulse fixtures.
void test_reference_horizontal_centres_and_position() {
    for(unsigned raster:{625u,525u,405u,819u}) {
        constexpr unsigned rate=12500000;
        const double period=raster==625 ? 64e-6 : raster==525 ? 1001./15750000 : 1./(25*raster);
        const double centre=raster==625 ? 36.5e-6 : raster==525 ? 35.628e-6 : raster==405 ? 56.7575e-6 : 28.07e-6;
        const double start=.0031;
        auto data=raster==405 || raster==819 ? legacyCapture(raster,start,rate,1) : capture(start,Count,raster==625 ? Pal : Ntsc,rate);
        for(unsigned i=0;i<data.size();++i) {
            const double x=std::fmod(start+double(i)/rate,period);
            if(x>8e-6 && int8_t(data[i])!=-60)data[i]=uint8_t(int8_t(std::abs(x-centre)<period*.025 ? 85 : -10));
        }
        for(bool full:{false,true})for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            cvbs::position({});cvbs::reset();cvbs::fullPicture(full);cvbs::colourMode(mode);
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size(),nullptr,nullptr,false));
            const auto centreOf=[&]() {
                unsigned sum=0,weight=0;
                for(unsigned x=0;x<cvbs::Width;++x) {const unsigned v=image[70*cvbs::Width+x];sum+=x*v;weight+=v;}
                TEST_ASSERT_GREATER_THAN(0,weight);return double(sum)/weight;
            };
            const auto centred=centreOf();TEST_ASSERT_TRUE(std::abs(centred-128)<1.2);
            const auto revision=cvbs::revision();cvbs::position({5,0});
            TEST_ASSERT_NOT_EQUAL(revision,cvbs::revision());
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size(),nullptr,nullptr,false));
            TEST_ASSERT_TRUE(centreOf()>centred+.5);
            cvbs::position({-5,0});
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size(),nullptr,nullptr,false));
            TEST_ASSERT_TRUE(centreOf()<centred-.5);
        }
    }
}
void test_position_keys_chords_and_limits() {
    cvbs::Position p;cvbs::PositionKeys keys;
    keys.apply(p,Keypad::Right,Keypad::Right,0);TEST_ASSERT_EQUAL(1,p.horizontal);
    keys.apply(p,Keypad::Right,Keypad::Right,Keypad::Right);TEST_ASSERT_EQUAL(2,p.horizontal);
    keys.apply(p,Keypad::Left,Keypad::Right|Keypad::Left,0);TEST_ASSERT_EQUAL(0,p.horizontal);
    keys.apply(p,Keypad::Right,Keypad::Right,Keypad::Right);TEST_ASSERT_EQUAL(0,p.horizontal);
    keys.apply(p,Keypad::Left,Keypad::Left,0);TEST_ASSERT_EQUAL(-1,p.horizontal);
    keys.apply(p,Keypad::Down,Keypad::Down,0);TEST_ASSERT_EQUAL(1,p.vertical);
    keys.apply(p,Keypad::Up,Keypad::Up|Keypad::Down,0);TEST_ASSERT_EQUAL(0,p.vertical);
    TEST_ASSERT_EQUAL(-1,p.horizontal);
    cvbs::position({1000,-1000});TEST_ASSERT_EQUAL(10,cvbs::position().horizontal);TEST_ASSERT_EQUAL(-32,cvbs::position().vertical);
    cvbs::reset();TEST_ASSERT_EQUAL(-32,cvbs::position().vertical); // Signal loss is not Enable/Apply.
    cvbs::position({});TEST_ASSERT_EQUAL(0,cvbs::position().vertical);
}
void test_position_blanks_vertical_margins_without_wrapping() {
    constexpr unsigned rate=12500000;
    for(auto standard:{Pal,Ntsc})for(double phase:{.0031,.0231})for(bool full:{false,true})
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
        auto data=capture(phase,Count,standard,rate);
        cvbs::position({});cvbs::reset();cvbs::fullPicture(full);cvbs::colourMode(mode);
        for(int vertical:{32,-32}) {
            cvbs::position({0,vertical});
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size(),nullptr,nullptr,false));
            const unsigned blankRow=vertical>0 ? 0 : cvbs::Height-1;
            for(unsigned x=0;x<cvbs::Width;++x)TEST_ASSERT_EQUAL(0,image[blankRow*cvbs::Width+x]);
            TEST_ASSERT_GREATER_THAN(40,image[70*cvbs::Width+190]);
        }
    }
}
// The final active PAL line may lack burst. Moving it upward must retain
// boundary phase recovery even when black margin rows follow on the display.
void test_vertical_position_preserves_pal_boundary_colour() {
    for(unsigned rate:{12500000u,12727273u,12857143u}) {
    constexpr double start=.025;
    auto data=colourCapture(true,rate,start);
    const auto blankBurst=[&](unsigned line) {
        const double at=.04+line*Pal.line-start;
        std::fill(data.begin()+unsigned(std::ceil((at+5.2e-6)*rate)),
                  data.begin()+unsigned(std::ceil((at+8.1e-6)*rate)),uint8_t(-10));
    };
    blankBurst(309);
    std::vector<uint16_t> output(cvbs::Width*cvbs::Height);
    for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast})
    for(int vertical:{0,-1,-2,-3,-4,-5,-7,-8,-15,-16,-31,-32}) {
        cvbs::position({0,vertical});cvbs::reset();cvbs::fullPicture(true);cvbs::colourMode(mode);
        char label[64];std::snprintf(label,sizeof label,"mode %u V%d",unsigned(mode),vertical);
        TEST_ASSERT_TRUE_MESSAGE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(output.data()),output.size()*2),label);
        TEST_ASSERT_TRUE_MESSAGE(cvbs::colourActive(),label);
    }
    }
}

void test_colour_position_rebuilds_columns_and_preserves_lock() {
    constexpr unsigned rate=12500000;
    for(unsigned family:{0u,1u,2u})for(auto mode:{cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
        const auto data=family==0 ? colourCapture() : family==1 ? ntscCapture() : secamCapture(rate);
        cvbs::position({});cvbs::reset();cvbs::colourMode(mode);
        std::vector<uint16_t> result(cvbs::Width*cvbs::Height),baseline;
        for(int h:{0,5,-5,32,-32,0}) {
            cvbs::position({h,0});
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(result.data()),result.size()*2,nullptr,nullptr,false));
            TEST_ASSERT_TRUE(cvbs::colourActive());
            if(baseline.empty())baseline=result;
            else if(!h)TEST_ASSERT_TRUE(baseline==result);
            else TEST_ASSERT_FALSE(baseline==result);
        }
    }
}

void test_legacy_timing_and_monochrome() {
    constexpr unsigned rate=12500000;
    for(unsigned raster:{405u,819u}) {
        const auto data=legacyCapture(raster,.0031,rate);
        for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Off}) {
            cvbs::reset();cvbs::colourMode(mode);
            TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),image.data(),image.size()));
            TEST_ASSERT_FALSE(cvbs::colourActive());
            TEST_ASSERT_EQUAL(raster,cvbs::signalInfo().rasterLines);
            TEST_ASSERT_UINT_WITHIN(3,raster*25,cvbs::signalInfo().lineHz);
            TEST_ASSERT_UINT_WITHIN(10,50000,cvbs::signalInfo().fieldMilliHz);
            TEST_ASSERT_EQUAL(raster==405 ? ColourSystem::SystemA : ColourSystem::SystemE,cvbs::signalInfo().system);
        }
    }
}
void test_secam_phase_table_error_and_symmetry() {
    int previous=-10000;
    for(int ratio=-1024;ratio<=1024;++ratio) {
        const int square=ratio*ratio/1024;
        const int polynomial=32768+square*(-10835+square*(5898+square*(-2788+square*682/1024)/1024)/1024)/1024;
        const int angle=openosc::plot::cvbs_secam::phaseAngle(ratio);
        TEST_ASSERT_INT_WITHIN(2,ratio*polynomial/32768,angle);
        TEST_ASSERT_INT_WITHIN(2,int(std::lround(std::atan(ratio/1024.0)*1024)),angle);
        TEST_ASSERT_EQUAL(-angle,openosc::plot::cvbs_secam::phaseAngle(-ratio));
        TEST_ASSERT_GREATER_OR_EQUAL(previous,angle);previous=angle;
    }
}
#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_FIELD_LOCK
void test_legacy_preferred_field_with_acquisition_enabled() {
    for(unsigned raster:{405u,819u}) {
        const auto a=legacyCapture(raster,.0031),b=legacyCapture(raster,.0231);
        cvbs::reset();cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::preferredField(0);
        TEST_ASSERT_TRUE(cvbs::decode(view(a,true,12500000,1),image.data(),image.size()));
        const unsigned wanted=cvbs::signalInfo().field;TEST_ASSERT_TRUE(wanted==1 || wanted==2);
        cvbs::preferredField(wanted);cvbsCaptureSync.configure(true,Channel::Ch1,wanted);
        TEST_ASSERT_TRUE(cvbs::decode(view(a,true,12500000,2),image.data(),image.size()));
        const auto reference=image;
        for(unsigned seq=3;seq<5;++seq) {
            TEST_ASSERT_FALSE(cvbs::decode(view(b,true,12500000,seq),image.data(),image.size()));
            TEST_ASSERT_TRUE(cvbs::fieldDeferred());TEST_ASSERT_TRUE(cvbs::valid());TEST_ASSERT_TRUE(image==reference);
        }
        // Recovery remains bounded; HOLD always decodes the held record itself.
        TEST_ASSERT_TRUE(cvbs::decode(view(b,true,12500000,5),image.data(),image.size()));
        TEST_ASSERT_NOT_EQUAL(wanted,cvbs::signalInfo().field);
        TEST_ASSERT_TRUE(cvbs::decode(view(b,true,12500000,6),image.data(),image.size(),nullptr,nullptr,false));
        cvbsCaptureSync.configure(false,Channel::Ch1,0);
    }
}
void test_legacy_serial_field_schedule() {
    const auto stamp=[](uint64_t ns,uint32_t hz) {
        return VideoPhaseLock::Stamp{uint32_t(ns/1000000000*hz+ns%1000000000*hz/1000000000),uint32_t(ns/1000000),hz};
    };
    for(unsigned raster:{405u,819u})
    for(unsigned hz:{200000000u,250000000u,280000000u,360000000u})
    for(unsigned wanted:{1u,2u}) {
        const unsigned rate=hz==360000000 ? 12857143 : 12500000;
        cvbs::reset();cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::preferredField(wanted);
        cvbsCaptureSync.configure(true,Channel::Ch1,wanted);
        cvbsCaptureSync.forget();
        uint64_t begin=15123456789ULL;unsigned selected=0;
        for(unsigned i=0;i<12;++i) {
            FrameMetadata m;m.samples=m.ring=Count;m.layout=Layout::Linear;m.samplesPerSecond={rate,1};
            m.sequence=i+1;m.channels[0].enabled=true;m.channels[1].enabled=false;
            TEST_ASSERT_TRUE(cvbsCaptureSync.accepts(m));
            uint64_t event=begin+1000000,wait=0;
            const bool predicted=cvbsCaptureSync.phase().next(stamp(event,hz),wanted,wait);
            if(predicted)event+=wait;
            const uint64_t first=event-1000000+(i%3)*300;
            auto data=legacyCapture(raster,std::fmod(first*1e-9,.04),rate);m.timestampUs=first/1000;
            const uint16_t *banks[4]{data.data()};FrameView frame(m,banks,data.size());
            cvbsCaptureSync.anchor(m,stamp(event,hz),int64_t((event-first)*rate/1000000000),predicted);
            const bool decoded=cvbs::decode(frame,image.data(),image.size());
            if(i>=3) {
                TEST_ASSERT_TRUE(predicted);TEST_ASSERT_TRUE(decoded);
                TEST_ASSERT_EQUAL(wanted,cvbs::signalInfo().field);
                TEST_ASSERT_EQUAL(raster,cvbs::signalInfo().rasterLines);++selected;
            }
            auto banked=m;banked.layout=Layout::FourByteBanks;
            TEST_ASSERT_EQUAL(Count,cvbsCaptureSync.windowPoints(banked,stamp(event+50000000,hz)));
#if OPENOSC_CVBS_OVERLAP
            TEST_ASSERT_EQUAL(0,cvbsCaptureSync.overlapPoints(m,stamp(event+50000000,hz)));
#endif
            begin=first+uint64_t(Count)*1000000000/rate+(i%3==0 ? 37000000 : i%3==1 ? 121000000 : 283000000);
        }
        TEST_ASSERT_EQUAL(9,selected);
        // A change of raster must discard the old phase before requalification.
        cvbsCaptureSync.legacyRaster(0);uint64_t wait=0;
        TEST_ASSERT_FALSE(cvbsCaptureSync.phase().next(stamp(begin,hz),wanted,wait));
        cvbsCaptureSync.configure(false,Channel::Ch1,0);
    }
}
#endif
void test_video_sync_scratch_does_not_grow_fft_or_keep_stale_mean() {
    static SpectrumStorage storage;
    storage.result.valid=true;storage.result.averaged=64;
    storage.beginVideo();
    TEST_ASSERT_FALSE(storage.result.valid);TEST_ASSERT_EQUAL(0,storage.result.averaged);
    TEST_ASSERT_LESS_OR_EQUAL(sizeof(storage.amplitude),sizeof(storage.videoSync));
    for(auto &v:storage.videoSync.words)v=0x55555555;
    auto data=capture(.0031);
    TEST_ASSERT_TRUE(cvbs::decode(view(data),image.data(),image.size(),&storage.videoLine,&storage.videoMix,false,&storage.videoArea,&storage.videoSync));
}

void test_hq_comb_borrows_only_unused_scratch_and_falls_back_at_long_lines() {
    static SpectrumStorage storage;
    std::vector<uint16_t> result(cvbs::Width*cvbs::Height);
    // HQ -> Fast -> HQ -> SECAM -> oversized-line HQ: no stale overlay state.
    for(unsigned rate:{12500000u,22500000u,30000000u}) {
        const auto data=colourCapture(true,rate,.0398);auto frame=view(data,true,rate);
        std::vector<uint16_t> high;
        for(auto mode:{cvbs::ColourMode::High,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
            storage.beginVideo();
            std::fill(std::begin(storage.videoMix.u),std::end(storage.videoMix.u),int16_t(0x5a5a));
            std::fill(std::begin(storage.videoMix.v),std::end(storage.videoMix.v),int16_t(0x5a5a));
            cvbs::colourMode(mode);cvbs::reset();
            TEST_ASSERT_TRUE(cvbs::decode(frame,reinterpret_cast<uint8_t*>(result.data()),result.size()*2,
                &storage.videoLine,&storage.videoMix,false,&storage.videoArea,&storage.videoSync));
            TEST_ASSERT_TRUE(cvbs::colourActive());
            TEST_ASSERT_EQUAL(rate<30000000,openosc::plot::cvbs_colour::combAvailable());
            if(high.empty())high=result;
            if(mode==cvbs::ColourMode::High) TEST_ASSERT_TRUE(high==result);
            if(mode==cvbs::ColourMode::Fast && rate<30000000) {
                for(unsigned x=1536;x<2048;++x) {
                    TEST_ASSERT_EQUAL_HEX16(0x5a5a,uint16_t(storage.videoMix.u[x]));
                    TEST_ASSERT_EQUAL_HEX16(0x5a5a,uint16_t(storage.videoMix.v[x]));
                }
            }
        }
        const auto secam=secamCapture(12500000);
        cvbs::colourMode(cvbs::ColourMode::High);cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(view(secam,true,12500000),reinterpret_cast<uint8_t*>(result.data()),result.size()*2));
        const auto expected=result;
        cvbs::colourMode(cvbs::ColourMode::High);cvbs::reset();
        TEST_ASSERT_TRUE(cvbs::decode(view(secam,true,12500000),reinterpret_cast<uint8_t*>(result.data()),result.size()*2));
        TEST_ASSERT_TRUE(expected==result);
        TEST_ASSERT_FALSE(openosc::plot::cvbs_colour::combAvailable());
    }
}

void test_bottom_active_lines_are_visible() {
    cvbs::fullPicture(true);
    for(auto standard:{Pal,Ntsc})for(unsigned field:{1u,2u})
    for(unsigned rate:{12500000u,12727273u,12857143u})
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Fast,cvbs::ColourMode::High}) {
        const double period=standard.line*standard.lines/2;
        const double broad=(standard.lines==525 ? 3*standard.line : 0)+2*period+(field-1)*period;
        // Covers the same short-slot budget at 280 and 360, starting in the
        // pre-V equalising train. NTSC retains its original 1 ms prefix.
        const double prefix=standard.lines==625 ? .0001 : .001;
        const double first=broad-prefix;
        const double duration=period+(standard.lines==525 ? .002 : rate==12857143 ? 0 : .0002);
        const unsigned count=unsigned(std::ceil(rate*duration));
        auto data=capture(first,count,standard,rate);
        for(unsigned i=0;i<count;++i) {
            const double time=first+double(i)/rate,x=std::fmod(time,standard.line);
            double after=(time-broad)/standard.line;
            if(after<0)after+=standard.lines/2.0;
            if(x>=12e-6 && x<62e-6 && after>=19 && after<(standard.lines==525 ? 259 : 310))
                data[i]=uint8_t(after>=(standard.lines==525 ? 252 : 304) ? 65 : -10);
        }
        cvbs::colourMode(mode);cvbs::reset();
        std::vector<uint16_t> out(cvbs::Width*cvbs::Height);
        TEST_ASSERT_TRUE(cvbs::decode(view(data,true,rate),reinterpret_cast<uint8_t*>(out.data()),out.size()*2));
        TEST_ASSERT_FALSE(cvbs::colourActive());
        char message[96];std::snprintf(message,sizeof message,"raster %u field %u rate %u mode %u",standard.lines,field,rate,unsigned(mode));
        (void)message; // A short record alone cannot establish field-rate metadata.
        const auto *p=reinterpret_cast<const uint8_t*>(out.data());
        for(unsigned x=80;x<180;++x) {
            TEST_ASSERT_GREATER_THAN_MESSAGE(120,p[(cvbs::Height-1)*cvbs::Width+x],message);
            TEST_ASSERT_LESS_THAN(40,p[(cvbs::Height/2)*cvbs::Width+x]);
        }
    }
}
#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_OVERLAP
void test_full_picture_short_slots_remain_phase_verified() {
    for(auto standard:{Pal,Ntsc})for(unsigned wanted:{1u,2u})
    for(unsigned clock:{280000000u,360000000u}) {
        cvbs::fullPicture(true);cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::reset();
        cvbsCaptureSync.configure(true,Channel::Ch1,wanted);
        const Rational rate=clock==360000000 ? Rational{90000000,7} : Rational{140000000,11};
        const auto stamp=[&](uint64_t ns) {return VideoPhaseLock::Stamp{uint32_t(ns/1000000000*clock+ns%1000000000*clock/1000000000),uint32_t(ns/1000000),clock};};
        uint64_t now=100000000;
        for(unsigned iteration=0;iteration<8;++iteration) {
            FrameMetadata m;m.samples=m.ring=524288;m.layout=Layout::FourByteBanks;
            m.samplesPerSecond=rate;m.channels[0].enabled=true;m.channels[1].enabled=false;m.sequence=iteration+1;
            TEST_ASSERT_TRUE(cvbsCaptureSync.accepts(m));
            const unsigned shortCount=cvbsCaptureSync.overlapPoints(m,stamp(now));
            if(shortCount){m.samples=shortCount;m.ring=CvbsCaptureSync::SlotPoints;}
            TEST_ASSERT_TRUE(cvbsCaptureSync.accepts(m));
            const unsigned pos=cvbsCaptureSync.triggerPosition(m,clock);
            const uint32_t pre=uint64_t(m.samples-1)*pos/1000;
            uint64_t event=now+1000000,wait=0;
            const bool predicted=cvbsCaptureSync.phase().next(stamp(event),wanted,wait);
            if(predicted)event+=wait;
            const uint64_t first=event-uint64_t(pre*1e9/rate.value());
            auto raw=capture(std::fmod(first*1e-9,standard.lines*standard.line),m.samples,standard,uint32_t(rate.value()+.5));
            std::vector<uint16_t> storage[4]; const uint16_t *banks[4];
            for(unsigned b=0;b<4;++b){storage[b].resize((m.ring+7)/8);banks[b]=storage[b].data();}
            for(unsigned i=0;i<m.samples;++i)reinterpret_cast<uint8_t*>(storage[i&3].data())[i>>2]=uint8_t(raw[i]);
            m.timestampUs=first/1000;
            cvbsCaptureSync.anchor(m,stamp(event),pre,predicted);
            TEST_ASSERT_TRUE(cvbs::decode(FrameView(m,banks,storage[0].size()),image.data(),image.size()));
            if(iteration>=3) {
                TEST_ASSERT_TRUE(shortCount>0);
                if(standard.lines==625)TEST_ASSERT_TRUE(cvbsCaptureSync.tracked(m));
                TEST_ASSERT_FALSE(cvbs::signalInfo().partial);
                TEST_ASSERT_EQUAL(wanted,cvbs::signalInfo().field);
            }
            now=event+uint64_t(m.samples*1e9/rate.value())+47000000;
        }
    }
}
#endif
void test_full_picture_uses_only_selected_field() {
    cvbs::fullPicture(true);
    for(auto standard:{Pal,Ntsc}) for(unsigned field:{1u,2u})
    for(unsigned rate:{12500000u,12727273u,12857143u})
    for(double prefix:{.00004,.00006,.00008,.00010,.00012,.00014})
    for(auto mode:{cvbs::ColourMode::Off,cvbs::ColourMode::MonoHigh}) {
        const double period=standard.line*standard.lines/2;
        const double broad=(standard.lines==525 ? 3*standard.line : 0)+2*period+(field-1)*period;
        const double first=broad-prefix;
        const double duration=period+(standard.lines==525 ? .002 : rate==12857143 ? 0 : .0002);
        const unsigned count=unsigned(std::ceil(rate*duration));
        auto data=capture(first,count,standard,rate);
        for(unsigned i=0;i<count;++i) {
            const double time=first+double(i)/rate,x=std::fmod(time,standard.line);
            double after=(time-broad)/standard.line;
            if(after<0)after+=standard.lines/2.0;
            if(x>=10e-6 && x<63e-6 && after>=19 && after<(standard.lines==525 ? 260 : 310))data[i]=uint8_t(time<broad ? 65 : 25);
        }
        cvbs::colourMode(mode);cvbs::reset();
        const bool decoded=cvbs::decode(view(data,true,rate),image.data(),image.size());
        char message[128];std::snprintf(message,sizeof message,"raster %u field %u rate %u prefix %g mode %u",standard.lines,field,rate,prefix,unsigned(mode));
        TEST_ASSERT_TRUE_MESSAGE(decoded,message);
        for(unsigned y=0;y<cvbs::Height;++y) {
            const unsigned value=image[y*cvbs::Width+120];
            TEST_ASSERT_GREATER_THAN_MESSAGE(50,value,message);
            TEST_ASSERT_LESS_THAN_MESSAGE(190,value,message);
        }
    }
}
void test_truncated_broad_train_does_not_guess_field() {
    constexpr unsigned rate=12500000;
    for(double offset:{.00001,.00005,.0001}) {
        auto data=capture(.04+offset,240000,Pal,rate);
        cvbs::colourMode(cvbs::ColourMode::MonoHigh);cvbs::reset();
        // A cut inside broad V has no proven start. It must not obtain a
        // selected field just from post-V horizontal phase.
        if(cvbs::decode(view(data,true,rate),image.data(),image.size()))
            TEST_ASSERT_EQUAL(0,cvbs::signalInfo().field);
    }
}
void test_mono_kernel_dc_rounding_and_bounds() {
    std::mt19937 random(703);
    uint8_t levels[256];for(unsigned i=0;i<256;++i)levels[i]=uint8_t(i*71);
    for(unsigned span:{256u,625u,642u,1018u,2038u})
    for(unsigned width:{1u,127u,256u})for(int fraction:{-256,-128,0,127,256}) {
        std::vector<int16_t> samples(span+10);
        for(auto &s:samples)s=int(random()%256)-128;
        std::vector<uint8_t> out(width+2,0xa5);
        openosc::plot::cvbs_mono::resample(samples.data(),out.data()+1,levels,span,width,fraction);
        for(unsigned x=0;x<width;++x) {
            const unsigned pos=1280+fraction+x*span*256/width,i=pos>>8,f=pos&255;
            const int a=samples[i-1]*85+samples[i]*86+samples[i+1]*85;
            const int b=samples[i]*85+samples[i+1]*86+samples[i+2]*85;
            const int value=(a*(256-int(f))+b*int(f)+32768)>>16;
            TEST_ASSERT_EQUAL(levels[value+128],out[x+1]);
        }
        TEST_ASSERT_EQUAL_HEX8(0xa5,out.front());TEST_ASSERT_EQUAL_HEX8(0xa5,out.back());
    }
}
int main(int,char **) {
    UNITY_BEGIN();
    if(std::getenv("CVBS_FAST_ONLY")) {
        RUN_TEST(test_fast_horizontal_stripes_ignore_small_sync_jitter);
        return UNITY_END();
    }
    RUN_TEST(test_fast_horizontal_stripes_ignore_small_sync_jitter);
    if(std::getenv("CVBS_POSITION_ONLY")) {
        RUN_TEST(test_819_single_pulse_and_compatibility);
        RUN_TEST(test_819_rejects_isolated_wrong_width_and_wrong_period_pulses);
        RUN_TEST(test_reference_horizontal_centres_and_position);
        RUN_TEST(test_position_keys_chords_and_limits);
        RUN_TEST(test_position_blanks_vertical_margins_without_wrapping);
        RUN_TEST(test_colour_position_rebuilds_columns_and_preserves_lock);
    RUN_TEST(test_vertical_position_preserves_pal_boundary_colour);
        return UNITY_END();
    }
#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_OVERLAP
 RUN_TEST(test_full_picture_short_slots_remain_phase_verified);
#endif
 RUN_TEST(test_full_picture_uses_only_selected_field);
 RUN_TEST(test_bottom_active_lines_are_visible);
 RUN_TEST(test_truncated_broad_train_does_not_guess_field);
 RUN_TEST(test_mono_kernel_dc_rounding_and_bounds);
    RUN_TEST(test_hq_comb_borrows_only_unused_scratch_and_falls_back_at_long_lines);
    RUN_TEST(test_secam_line_ident_and_primary_colours);
    RUN_TEST(test_819_single_pulse_and_compatibility);
    RUN_TEST(test_819_rejects_isolated_wrong_width_and_wrong_period_pulses);
    RUN_TEST(test_reference_horizontal_centres_and_position);
    RUN_TEST(test_position_keys_chords_and_limits);
    RUN_TEST(test_position_blanks_vertical_margins_without_wrapping);
    RUN_TEST(test_colour_position_rebuilds_columns_and_preserves_lock);
    RUN_TEST(test_vertical_position_preserves_pal_boundary_colour);
    RUN_TEST(test_legacy_timing_and_monochrome);
    RUN_TEST(test_secam_phase_table_error_and_symmetry);
#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_FIELD_LOCK
    RUN_TEST(test_legacy_preferred_field_with_acquisition_enabled);
    RUN_TEST(test_legacy_serial_field_schedule);
#endif
    RUN_TEST(test_secam_pal_transition_rebuilds_borrowed_columns);
    RUN_TEST(test_video_sync_scratch_does_not_grow_fft_or_keep_stale_mean);
#if OPENOSC_CVBS_OVERLAP
    RUN_TEST(test_decode_checkpoints_preserve_pixels_and_hold);
#endif
#if OPENOSC_CVBS_FIELD_LOCK
    RUN_TEST(test_field_preference_retains_picture_and_bounds_retries);
    RUN_TEST(test_field_preference_leaves_fast_unchanged);
#endif
    RUN_TEST(test_four_picture_modes_switch_and_hold);
    RUN_TEST(test_colour_flat_grey_and_coincident_notches);
    RUN_TEST(test_ntsc_dark_mono_uses_sync_not_picture_white);
    RUN_TEST(test_colour_tail_needs_active_pixels_not_whole_line);
    RUN_TEST(test_pal_vbi_is_outside_preview_crop);
    RUN_TEST(test_ntsc_caption_and_xds_are_outside_preview_crop);
    RUN_TEST(test_colour_variants_share_kernels_and_manual_selection);
    RUN_TEST(test_forced_colour_system_keeps_validation_and_resets_lock);
    RUN_TEST(test_selected_input_colour_and_wrapped_byte_banks);
    RUN_TEST(test_isolated_row_recovery_bounds_and_phase);
    RUN_TEST(test_pal_picture_and_measured_rates);
    RUN_TEST(test_loss_and_recovery);
    RUN_TEST(test_input_guards);
    RUN_TEST(test_single_sample_sync_spikes_do_not_make_hq_black_rows);
    RUN_TEST(test_sync_confirmation_is_bounded_and_does_not_fill_real_holes);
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
    RUN_TEST(test_hq_partial_join_preserves_measured_field_geometry);
    RUN_TEST(test_hq_partial_geometry_is_cleared_on_reset_and_lost_sync);
    RUN_TEST(test_missing_vertical_evidence_does_not_invent_progressive);
    RUN_TEST(test_progressive_colour_and_live_source_changes);
    RUN_TEST(test_colour_phase_frequency_gain_noise_and_hum);
    RUN_TEST(test_colour_level_drift_is_slow_and_hold_does_not_advance_it);
    RUN_TEST(test_colour_pedestal_wobble_does_not_pump_picture_or_held_record);
    RUN_TEST(test_ntsc_zero_setup_is_decoded_with_documented_fixed_pedestal);
    RUN_TEST(test_burst_loss_and_rate_change_do_not_keep_stale_colour);
    RUN_TEST(test_pal_identification_with_coherent_burst_and_spur);
    RUN_TEST(test_burst_identification_retry_is_bounded_and_preserves_fast_path);
#if OPENOSC_CVBS_CAPTURE_SYNC && OPENOSC_CVBS_FIELD_LOCK
    RUN_TEST(test_acquisition_closed_loop);
#endif
    return UNITY_END();
}
