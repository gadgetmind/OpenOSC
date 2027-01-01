#include "openosc/ui/scope/painter.hpp"
#include "openosc/ui/scope/cvbs_poc.hpp"
#include "openosc/ui/scope/cvbs_picture_counter.hpp"
#include "openosc/i18n/text.hpp"
#include "src/draw/lv_draw_private.h"
#include "openosc/ui/scope/cvbs_profile.hpp"
#if OPENOSC_ADC_TIMING_TEST
#include "openosc/ui/scope/adc_timing_text.hpp"
#endif
#include <algorithm>
#include <cstdio>
namespace openosc::plot {
namespace {
#if OPENOSC_CVBS_PROFILE
uint32_t previousDrawTicks = 0;
#endif
struct Task {
    lv_draw_sw_callback_dsc_t descriptor{};
    static void render(lv_draw_task_t *task, const lv_draw_sw_callback_dsc_t *) {
        cvbs_profile::Scope timer(cvbs_profile::Draw);
        auto *layer=task->target_layer; auto *buffer=layer->draw_buf;
        if (!buffer || buffer->header.cf != LV_COLOR_FORMAT_RGB565) return;
        const auto &area=task->area; const auto &bounds=layer->buf_area; const auto &clip=task->clip_area;
        const int width=area.x2-area.x1+1, height=area.y2-area.y1+1;
        const int left=std::max<int>({area.x1,clip.x1,bounds.x1}), right=std::min<int>({area.x2,clip.x2,bounds.x2});
        const int top=std::max<int>({area.y1,clip.y1,bounds.y1}), bottom=std::min<int>({area.y2,clip.y2,bounds.y2});
        if (left>right || top>bottom || width<=0 || width>320 || height<=0) return;
#if OPENOSC_CVBS_PROFILE
        const uint32_t started=cvbs_profile::clock();
#endif
        const bool rgb=cvbs_poc::colourActive();
        uint16_t palette[256];
        if(!rgb) for (unsigned v=0;v<256;++v) palette[v]=uint16_t((v>>3)<<11 | (v>>2)<<5 | (v>>3));
        uint8_t columns[320];
        unsigned sx=unsigned(left-area.x1)*cvbs_poc::Width/unsigned(width);
        unsigned fraction=unsigned(left-area.x1)*cvbs_poc::Width%unsigned(width);
        const unsigned whole=cvbs_poc::Width/unsigned(width), step=cvbs_poc::Width%unsigned(width);
        for(int x=left;x<=right;++x) {
            columns[x-left]=uint8_t(sx);
            sx += whole; fraction += step;
            if (fraction >= unsigned(width)) { fraction -= unsigned(width); ++sx; }
        }
        const auto *image=cvbs_poc::pixels();
        for (int y=top;y<=bottom;++y) {
            auto *dest=static_cast<uint16_t *>(lv_draw_buf_goto_xy(buffer,unsigned(left-bounds.x1),unsigned(y-bounds.y1)));
            const unsigned sy=unsigned(y-area.y1)*cvbs_poc::Height/unsigned(height);
            if(rgb) {
                const auto *row=reinterpret_cast<const uint16_t*>(image)+sy*cvbs_poc::Width;
                for(int x=left;x<=right;++x)dest[x-left]=row[columns[x-left]];
            } else {
                const auto *row=image+sy*cvbs_poc::Width;
                for(int x=left;x<=right;++x)dest[x-left]=palette[row[columns[x-left]]];
            }
        }
#if OPENOSC_CVBS_PROFILE
        previousDrawTicks=cvbs_profile::clock()-started;
#endif
        cvbsPictures.drawn(); // Repeated/clipped drawing of one record counts only once.
        cvbs_profile::drawn();
    }
};
}
void Painter::cvbsPicture(lv_layer_t *layer, const lv_area_t &area) {
    if (!cvbs_poc::valid()) return;
    Task task; task.descriptor.base.dsc_size=sizeof(task); task.descriptor.render=Task::render;
    lv_draw_sw_callback(layer, &area, &task.descriptor);
}
void Painter::cvbs() {
    if (!cvbs_poc::valid()) {
        text(i18n::tr(i18n::TextId::CvbsWaiting), 5, 5, palette_.readout, 220);
#if !OPENOSC_ADC_TIMING_TEST || !OPENOSC_CVBS_PROFILE
        return;
#endif
    } else cvbsPicture(layer_, area_);
#if OPENOSC_CVBS_PROFILE
    using namespace cvbs_profile;
    if (!visible) return;
    // Test patterns can be white or highly detailed behind any of these rows.
    // Queue one opaque panel after the video callback, then contrasting text.
#if OPENOSC_ADC_TIMING_TEST
    constexpr int offset=30;
#else
    constexpr int offset=0;
#endif
    const lv_area_t panel={area_.x1,area_.y1,area_.x2,std::min(area_.y2,area_.y1+125+offset)};
    fill(panel,0x000000);
#if OPENOSC_ADC_TIMING_TEST
    char next[64],actual[64];
    adcTimingText(scope::adcTimingTest,cvbs_poc::valid(),next,actual);
    text(next,5,5,0xffffff,310);
    text(actual,5,20,0xffffff,310);
#endif
    char label[100];
    // nano printf omits %f; format tenths explicitly.
    const auto tenth=[](Stage s){return unsigned(milliseconds(s)*10+.5);};
    unsigned h=tenth(Threshold),sy=tenth(Sync),k=tenth(Carrier),l=tenth(Levels);
    std::snprintf(label,sizeof label,"H%u.%u S%u.%u K%u.%u L%u.%u",h/10,h%10,sy/10,sy%10,k/10,k%10,l/10,l%10);
    text(label,5,5+offset,0xffffff,310);
    unsigned rd=tenth(Read),b=tenth(Burst),m=tenth(Mix),f=tenth(FilterRgb);
    std::snprintf(label,sizeof label,"R%u.%u B%u.%u M%u.%u F%u.%u",rd/10,rd%10,b/10,b%10,m/10,m%10,f/10,f%10);
    text(label,5,20+offset,0xffffff,310);
    unsigned y=tenth(Mono),d=0,c=tenth(Coefficients),v=tenth(Vertical),x=tenth(Finish);
#ifdef __arm__
    // The draw callback runs after this label is queued; show the previous draw.
    d=SystemCoreClock ? unsigned(uint64_t(previousDrawTicks)*10000/SystemCoreClock) : 0;
#else
    d=previousDrawTicks/100000; // Host clock uses nanoseconds.
#endif
    std::snprintf(label,sizeof label,"V%u.%u X%u.%u Y%u.%u D%u.%u",v/10,v%10,x/10,x%10,y/10,y%10,d/10,d%10);
    text(label,5,35+offset,0xffffff,310);
    unsigned t=tenth(Decode),a=tenth(Acquisition),g=tenth(Gap);
    std::snprintf(label,sizeof label,"T%u.%u A%u.%u G%u.%u C%u.%u ms",t/10,t%10,a/10,a%10,g/10,g%10,c/10,c%10);
    text(label,5,50+offset,0xffffff,310);
    unsigned e=tenth(TriggerSearch),u=tenth(PostCapture),p=tenth(PresentGap);
    std::snprintf(label,sizeof label,"E%u.%u U%u.%u I%u.%u ms",e/10,e%10,u/10,u%10,p/10,p%10);
    text(label,5,65+offset,0xffffff,310);
    const auto &window=cadence.window();
    const auto &count=window.counts;
    std::snprintf(label,sizeof label,"FPS %u/%ums I%u-%ums",unsigned(cadence.fpsFrames()),unsigned(cadence.fpsMs()),
                  unsigned(window.gapMinMs),unsigned(window.gapMaxMs));
    text(label,5,80+offset,0xffffff,310);
    std::snprintf(label,sizeof label,"A%u P%u D%u G%u S%u X%u/%u",unsigned(count.armed),unsigned(count.ready),
                  unsigned(count.decoded),unsigned(count.good),unsigned(count.shown),unsigned(count.deferred),unsigned(count.rejected));
    text(label,5,95+offset,0xffffff,310);
    std::snprintf(label,sizeof label,"O%u V%u/%u/%u #%u",unsigned(count.overlap),unsigned(window.scheduled),
                  unsigned(window.checked),unsigned(window.matched),unsigned(window.number));
    text(label,5,110+offset,0xffffff,310);
#endif

}
}
