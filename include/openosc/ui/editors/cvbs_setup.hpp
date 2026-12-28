#pragma once
#include "openosc/ui/editors/property_list.hpp"
#include "openosc/ui/scope/options.hpp"
#include "openosc/ui/scope/channel_view.hpp"
#include <cstdio>

namespace openosc::ui {
// Drafts only. The controller applies acquisition and plot choices together on Enable/Apply.
class CvbsSetup final : public PropertyList {
public:
    explicit CvbsSetup(plot::Options &draft, bool active=false, plot::ChannelView channels={})
        : draft_(draft), active_(active), channels_(channels) {}
    const char *title() const override { return tr(TextId::CvbsSetup); }
    const char *notice() const override { return tr(TextId::CvbsSetupNotice); }
    bool noticeAfterRows() const override { return true; }
    unsigned count() const override { return 3; }
    PropertyKind kind(unsigned row) const override { return row ? PropertyKind::Choice : PropertyKind::Action; }
    TextId nameId(unsigned row) const override {
        return row==0 ? (active_ ? TextId::CvbsApply : TextId::CvbsEnable) : row==1 ? TextId::CvbsSource : TextId::CvbsSystem;
    }
    unsigned options(unsigned row) const override { return row==1 ? 2 : row==2 ? 3 : 0; }
    unsigned option(unsigned row) const override { return row==1 ? draft_.cvbsChannel : row==2 ? draft_.cvbsSystem : 0; }
    void optionName(unsigned row,unsigned index,char *out,size_t size) const override {
        if(row==1) std::snprintf(out,size,"CH%u",channels_.number(index));
        else if(row==2) std::snprintf(out,size,"%s",index==0 ? tr(TextId::Auto) : index==1 ? "PAL" : "NTSC");
        else if(size) out[0]=0;
    }
    bool choose(unsigned row,unsigned index) override {
        if(index>=options(row)) return false;
        if(row==1) draft_.cvbsChannel=index; else draft_.cvbsSystem=index;
        return true;
    }
    void value(unsigned row,char *out,size_t size) const override {
        if(row) optionName(row,option(row),out,size); else if(size) out[0]=0;
    }
private:
    plot::Options &draft_;
    bool active_;
    plot::ChannelView channels_;
};
}
