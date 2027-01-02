#include "openosc/scpi/engine.hpp"
#include "openosc/acquisition/record_depths.hpp"
#include "openosc/storage/layout.hpp"
#include "openosc/ui/scope/cvbs_profile.hpp"
#include "openosc/ui/scope/cvbs_picture_counter.hpp"
#include <cstdio>
#include <cmath>
#include <cstring>
#include <strings.h>

namespace openosc::scpi {
namespace {
#if defined(OPENOSC_LITE)
constexpr const char *Folders[] = {"SCREENSHOTS"}; // Under Layout::Root.
#else
constexpr const char *Folders[] = {"SCREENSHOTS", "LOGS", "CAPTURES", "DECODE", "FRA"}; // Under Layout::Root.
#endif
// The next field up to ',' (quotes stripped); p stops at the comma or the end.
bool field(const char *&p, char *out, size_t size) {
    const char quote = *p == '"' || *p == '\'' ? *p++ : 0;
    size_t n = 0;
    while (*p && (quote ? *p != quote : *p != ',')) { if (n + 1 >= size || uint8_t(*p) < 0x20) return false; out[n++] = *p++; }
    if (quote) { if (*p != quote) return false; ++p; }
    else while (n && out[n - 1] == ' ') --n;
    out[n] = 0;
    while (*p == ' ') ++p;
    return true;
}
// "FOLDER" (name: false) or "FOLDER/NAME" as the full path: a data folder and a finished file's plain name.
int path(const char *&p, bool name, char *out, size_t size) {
    char text[160];
    if (!field(p, text, sizeof text)) return -257;
    char *slash = std::strchr(text, '/');
    if (name != (slash != nullptr)) return -257;
    if (slash) *slash = 0;
    const char *folder = nullptr;
    for (const char *f : Folders) if (!strcasecmp(text, f)) folder = f;
    if (!folder) return -257;
    if (slash) {
        const char *file = slash + 1;
        if (!Header::plainName(file)) return -257; // FatFs drops trailing dots and spaces: "X.TMP." is X.TMP.
        const int n = std::snprintf(out, size, "%s/%s/%s", storage::Layout::Root, folder, file);
        return n > 0 && size_t(n) < size ? 0 : -257;
    }
    const int n = std::snprintf(out, size, "%s/%s", storage::Layout::Root, folder);
    return n > 0 && size_t(n) < size ? 0 : -257;
}
alignas(8) __attribute__((section(".scpi_measure"))) uint8_t stages[2][512]; // Zeroed at reset.
const void *stageOwners[2] = {};
} // namespace
uint8_t *Engine::claimStage(const void *owner) {
    static_assert(sizeof stages[0] == StageBytes);
    for (unsigned i = 0; i < 2; ++i) if (stageOwners[i] == owner || !stageOwners[i]) { stageOwners[i] = owner; return stages[i]; }
    return nullptr;
}
void Engine::releaseStage(const void *owner) { for (auto &o : stageOwners) if (o == owner) o = nullptr; }
bool Engine::systemCommand(const Command &c) {
    const auto match = [&](const char *pattern) { return Header::matches(c.header, pattern); };
#if OPENOSC_CVBS_FLOW_TRACE
    const bool flowControl=match("SYSTem:CVBS:TRACE"), flowEntry=match("SYSTem:CVBS:TEVent"), flowCount=match("SYSTem:CVBS:TCOunt");
    if(flowControl || flowEntry || flowCount) {
        using namespace plot::cvbs_flow;
        const auto at=now(); trace.poll(at.ms);
        if(flowControl && c.query) {
            if(*c.argument) { error(-108,true); return true; }
            reply("ACTIVE=%u,START=%u,END=%u,DURATION=%u,FIRST=%u,TOTAL=%u,HZ=%u,STOP=%u,EVENTS=%u,REASONS=%u",
                unsigned(trace.active()),unsigned(trace.started()),unsigned(trace.active()?at.ms:trace.stopped()),
                unsigned(trace.duration()),unsigned(trace.first()),unsigned(trace.total()),unsigned(trace.hz()),unsigned(trace.stopReason()),
                unsigned(Event::Count),unsigned(Reason::Count));
            return true;
        }
        double number;
        if(!argument(c,number)) return true;
        if(!std::isfinite(number) || number<0 || number>4294967295.0 || number!=uint32_t(number)) { error(-222,c.query); return true; }
        const uint32_t value=uint32_t(number);
        if(flowControl) {
            if(value>60) error(-222);
            else if(value) trace.start(at.ms,value*1000);
            else trace.stop(at.ms);
        } else if(!c.query) error(-108);
        else if(trace.active()) error(-221,true); // Freeze before export; queries never copy live slots.
        else if(flowCount) {
            if(value>=unsigned(Event::Count)+unsigned(Reason::Count)) error(-222,true);
            else reply("%u,%u",unsigned(value),unsigned(value<unsigned(Event::Count)?trace.count(Event(value)):trace.count(Reason(value-unsigned(Event::Count)))));
        } else {
            Trace::Entry a,b;
            if(!trace.entry(value,a)) error(-222,true);
            else if(trace.entry(value+1,b))
                reply("%u,%u,%u,%u,%u,%u,%u,%u;%u,%u,%u,%u,%u,%u,%u,%u",
                    unsigned(value),unsigned(a.ms),unsigned(a.tick),unsigned(a.sequence),unsigned(a.event),unsigned(a.detail),unsigned(a.a),unsigned(a.b),
                    unsigned(value+1),unsigned(b.ms),unsigned(b.tick),unsigned(b.sequence),unsigned(b.event),unsigned(b.detail),unsigned(b.a),unsigned(b.b));
            else reply("%u,%u,%u,%u,%u,%u,%u,%u",unsigned(value),unsigned(a.ms),unsigned(a.tick),unsigned(a.sequence),unsigned(a.event),unsigned(a.detail),unsigned(a.a),unsigned(a.b));
        }
        return true;
    }
#endif
#if OPENOSC_CVBS_PROFILE
    const bool cadence=match("SYSTem:CVBS:CADence"), last=match("SYSTem:CVBS:LAST");
    const bool pipeline=match("SYSTem:CVBS:PIPEline");
    if (cadence || last || pipeline) {
        if (!c.query) { error(-109); return true; }
        if (*c.argument) { error(-108,true); return true; }
        // Read accounting only: no frame lease, redraw, capture, or reset.
        const auto &trace=plot::cvbs_profile::cadence;
        const auto &w=trace.window(); const auto &n=w.counts;
        if (cadence) reply("RUN=%u,WIN=%u,MS=%u,FPS=%u/%u,A=%u,P=%u,D=%u,G=%u,F=%u,R=%u,S=%u,O=%u,V=%u/%u/%u,I=%u/%u",
            unsigned(trace.collecting()),unsigned(w.number),unsigned(w.milliseconds),unsigned(trace.fpsFrames()),unsigned(trace.fpsMs()),
            unsigned(n.armed),unsigned(n.ready),unsigned(n.decoded),unsigned(n.good),unsigned(n.deferred),unsigned(n.rejected),
            unsigned(n.shown),unsigned(n.overlap),unsigned(w.scheduled),unsigned(w.checked),unsigned(w.matched),
            unsigned(w.gapMinMs),unsigned(w.gapMaxMs));
        else if(pipeline) {
            const auto &p=plot::cvbsPictures;
            reply("READY=%u,DRAWN=%u,SUBMITTED=%u,COMPLETED=%u,PICTURES=%u",
                unsigned(p.readyToken()),unsigned(p.drawnToken()),unsigned(p.submittedToken()),
                unsigned(p.completedToken()),unsigned(p.pictures()));
        } else {
            const auto &r=trace.latest();
            const bool timed=r.flags&plot::CvbsCadence::Timed;
            reply("SEQ=%u,FLAGS=%u,TIMED=%u,ACQ=%u,QUEUE=%u,DECODE=%u,LCD=%u,TOTAL=%u,HZ=%u",
                unsigned(r.sequence),unsigned(r.flags),unsigned(timed),unsigned(r.acquisitionMs),unsigned(r.queueMs),
                unsigned(r.decodeMs),unsigned(r.lcdMs),unsigned(r.totalMs),unsigned(trace.hz()));
        }
        return true;
    }
#endif
    if (match("SYSTem:CAPabilities")) {
        if (!c.query) { error(-109); return true; }
        const auto instrument = backend_.instrumentFeatures();
        const auto &b = instrument.board;
        reply("MODEL=%s,FW=%s,CHAN=2,REC=%lu,GEN=%s,DMM=%u,INTL=%s,PAR=1,UPL=1,INST=1,"
#if defined(OPENOSC_LITE)
              "DATA=WAVE;ENV;VIEW;MEAS;CONT;MENU;PROF,CAL=ZERO;GAIN%s",
#else
              "DATA=WAVE;ENV;VIEW;MEAS;SPEC;BODE;DEC;CONT;MENU;LOOKS;BODECTL;TONE;PROF,CAL=ZERO;GAIN%s",
#endif
              instrument.model, backend_.version(), static_cast<unsigned long>(scope::RecordDepth::Maximum),
              b.generator == board::GeneratorDriver::Dac ? "DAC" : "SERIAL",
              b.dmmCounts == board::DmmCounts::Counts25000 ? 25000U : 66000U,
              b.selectableInterleave ? "SEL" : b.adcInterleave ? "AUTO" : "NONE",
              b.interleaveControl() ? ";INT" : "");
        return true;
    }
    const bool power = match("SYSTem:POWer:TIMeout"), timeout = match("SYSTem:DISPlay:TIMeout"), dim = match("SYSTem:DISPlay:DIM");
    if (power || timeout || dim) { // Minutes, seconds and percent respectively.
        IdleSettings s;
        if (!backend_.idleSettings(s)) { error(-241, c.query); return true; }
        auto &value = power ? s.powerOffMinutes : timeout ? s.backlightSeconds : s.dimPercent;
        if (c.query) { reply("%lu", (unsigned long)value); return true; }
        double number;
        if (!argument(c, number)) return true;
        const bool offered = power ? IdleSettings::offered(number, IdleSettings::OffChoices)
                           : dim ? IdleSettings::offered(number, IdleSettings::DimLevels)
                                 : IdleSettings::offered(number, IdleSettings::BacklightChoices);
        if (!offered) { error(-222); return true; }
        value = uint32_t(number);
        if (const int e = backend_.setIdle(s)) error(int16_t(e));
    } else if (match("MMEMory:CATalog")) { // "FOLDER"[,start]: total,count then count of "name",bytes.
        const char *p = c.argument;
        char folder[64], list[ReplyBytes - 32];
        double start = 0;
        if (!c.query) { error(-109); return true; }
        if (const int e = path(p, false, folder, sizeof folder)) { error(int16_t(e), true); return true; }
        if (*p && (*p++ != ',' || std::strspn(p, " 0123456789") != std::strlen(p) || !Header::number(p, start) || start < 0 || start > 4294967295.0 || start != uint32_t(start))) { error(-222, true); return true; }
        uint32_t count = 0, total = 0;
        const int e = backend_.fileList(folder, uint32_t(start), list, sizeof list, count, total);
        if (e) error(int16_t(e), true);
        else {
            if (!count && start < total) errors_.push(-223); // One name longer than a reply: skip it with start + 1.
            reply("%lu,%lu%s%s", (unsigned long)total, (unsigned long)count, *list ? "," : "", list);
        }
    } else if (match("MMEMory:DATA")) { // "FOLDER/NAME": the file as a definite block.
        const char *p = c.argument;
        char file[200];
        uint32_t bytes = 0;
        if (!c.query) { error(-109); return true; }
        if (const int e = path(p, true, file, sizeof file)) { error(int16_t(e), true); return true; }
        if (*p) { error(-108, true); return true; }
        endFile();
        closeFile();
        if (const int e = backend_.fileOpen(file, bytes)) { error(int16_t(e), true); return true; }
        if (!(stage_ = claimStage(this))) { backend_.fileClose(); error(-200, true); return true; } // Both stages in use (output streams, an upload block).
        char count[16]; std::snprintf(count, sizeof count, "%lu", (unsigned long)bytes);
        reply("#%u%s", unsigned(std::strlen(count)), count);
        fileBinary_ = true; fileRead_ = 0; fileBytes_ = bytes;
        if (!bytes) { endFile(); closeFile(); } else fillStage();
    } else if (match("MMEMory:DELete")) {
        const char *p = c.argument;
        char file[200];
        if (c.query) { error(-108, true); return true; }
        if (const int e = path(p, true, file, sizeof file)) { error(int16_t(e)); return true; }
        if (*p) { error(-108); return true; }
        if (const int e = backend_.fileDelete(file)) error(int16_t(e));
    } else return false;
    return true;
}
} // namespace openosc::scpi
