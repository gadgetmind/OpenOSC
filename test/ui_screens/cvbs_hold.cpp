#include "openosc/ui/scope/cvbs_config.hpp"
// Regression for a disconnected input held on “waiting for field”: screen
// refreshes must neither scan the same failed record nor invalidate its plot.
#include "cvbs_hold.hpp"
#include "openosc/ui/scope/model.hpp"
#include "openosc/ui/scope/cvbs_field_lock.hpp"
#include "../test_cvbs_poc/timing_fixture.hpp"
#include <cstdio>
#include <vector>

using namespace openosc;
namespace cvbs=plot::cvbs_poc;
namespace {
plot::Storage storage;
scope::SpectrumStorage spectrum;
}
#define CHECK(x) do { if(!(x)) { std::printf("CVBS HOLD FAILED line %d: %s\n",__LINE__,#x); return false; } } while(false)
bool cvbsHeldFailure() {
    plot::Model model(storage,spectrum);
    model.reset();
    cvbs::colourMode(cvbs::ColourMode::Off);
    cvbs::fullPicture(false);
    plot::Options options; options.mode=plot::Mode::Cvbs;
    CHECK(model.configure(options));
    model.hold(true,0);
    constexpr uint32_t Rate=10000000,Count=512*1024;
    std::vector<uint16_t> samples(Count,0);
    scope::FrameMetadata m;
    m.samples=m.ring=Count; m.samplesPerSecond={Rate,1};
    m.layout=scope::Layout::Linear; m.timebaseNs=500000;
    m.channels[0].enabled=m.channels[0].calibrated=true;
    m.channels[0].voltsPerCode=.01; m.channels[0].millivoltsPerDivision=500;
    m.channels[1]=m.channels[0]; m.channels[1].enabled=false;
    auto project=[&](unsigned width=300) {
        const uint16_t *banks[]{samples.data(),nullptr,nullptr,nullptr};
        return model.project(scope::FrameView(m,banks,Count),width,150,100);
    };
    auto idle=[&](unsigned width=300) {
        const unsigned before=model.statistics().projections;
        for(unsigned n=0;n<64;++n) {
            if(model.needsFrame() || !project(width) || model.statistics().projections!=before) return false;
        }
        return true;
    };
    auto attempted=[&](unsigned width=300) {
        const unsigned before=model.statistics().projections;
        return project(width) && model.statistics().projections==before+1;
    };
    CHECK(attempted()); CHECK(!cvbs::valid()); CHECK(idle());
    ++m.sequence; CHECK(attempted()); CHECK(idle()); // SINGLE/new held record.
    ++m.timestampUs; CHECK(attempted()); CHECK(idle());
    m.channels[0].millivoltsPerDivision=1000;
    CHECK(attempted()); CHECK(idle()); // Same record, new metadata.
    CHECK(attempted(290)); CHECK(idle(290)); // Viewport invalidation.
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(idle());
    cvbs::reset(); CHECK(model.needsFrame()); CHECK(attempted()); CHECK(idle());
    for(auto mode : {cvbs::ColourMode::MonoHigh,cvbs::ColourMode::Fast,cvbs::ColourMode::High,cvbs::ColourMode::Off}) {
        cvbs::colourMode(mode); CHECK(model.needsFrame()); CHECK(attempted()); CHECK(idle());
    }
    cvbs::fullPicture(true); CHECK(model.needsFrame()); CHECK(attempted()); CHECK(idle());
    cvbs::fullPicture(false); CHECK(model.needsFrame()); CHECK(attempted()); CHECK(idle());
    options.cvbsSystem=uint8_t(plot::cvbs_colour::System::Pal);
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(idle());
    options.cvbsChannel=1;
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(idle());
    options.cvbsChannel=0; options.cvbsSystem=0;
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(idle());
#if OPENOSC_CVBS_FIELD_LOCK
    cvbs::preferredField(2); CHECK(model.needsFrame()); CHECK(attempted()); CHECK(idle());
    cvbs::preferredField(1); CHECK(attempted()); CHECK(idle());
#endif
    // RUN retains recovery, then a new valid signal replaces the waiting result.
    model.hold(false,101); CHECK(model.needsFrame()); CHECK(attempted());
    samples=video_fixture::make(Rate,Count,64e-6,312,0,video_fixture::Picture::Bar);
    ++m.sequence; CHECK(attempted()); CHECK(cvbs::valid());
    model.hold(true,102); CHECK(idle());
    // A plugin borrows and overwrites the picture storage. On return even a
    // held record must decode again, rather than reuse the plugin's pixels.
    const auto loanBytes=model.storage().persistence.byteCount();
    auto *loan=model.lendHistory(true);
    CHECK(loan); CHECK(!cvbs::valid());
    std::fill(loan,loan+loanBytes,uint8_t(0xa5));
    model.lendHistory(false);
    CHECK(model.needsFrame()); CHECK(attempted()); CHECK(cvbs::valid()); CHECK(idle());
    // A held source/quality change must still redraw a successfully decoded image.
    cvbs::colourMode(cvbs::ColourMode::MonoHigh);
    CHECK(attempted()); CHECK(cvbs::valid()); CHECK(idle());
    options.mode=plot::Mode::Time;
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(idle());
    options.mode=plot::Mode::Cvbs;
    CHECK(model.configure(options)); CHECK(attempted()); CHECK(cvbs::valid()); CHECK(idle());
    cvbs::colourMode(cvbs::ColourMode::High); cvbs::fullPicture(false); cvbs::reset();
    std::puts("CVBS HOLD: failed record idle; fresh input, settings, full screen, RUN recovery and view switching pass");
    return true;
}
#undef CHECK
