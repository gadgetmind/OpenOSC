#include "openosc/application/controller.hpp"
#include "openosc/application/menu_rows.hpp"
#include "openosc/i18n/text.hpp"
#include "openosc/platform/input.hpp"
#include "openosc/platform/clocks.hpp"
#include "openosc/ui/scope/trace_move.hpp"
#include "openosc/ui/scope/cvbs_poc.hpp"
#include "openosc/ui/editors/cvbs_setup.hpp"
#include "openosc/acquisition/frontend.hpp"
#include "openosc/acquisition/adc_timing_test.hpp"
#if !defined(OPENOSC_LITE)
#include "openosc/application/plugin_capture.hpp"
#endif

namespace openosc {
// Crossing into or out of X-Y restarts the picture and both directions leave HOLD. Entering is one
// step with the new capture settings: if the capture cannot restart, nothing has changed.
[[gnu::noinline]] bool ApplicationController::changePlotMode(plot::Options &options, plot::Mode before, uint32_t now) {
    if (!plot::XyMode::crossed(before, options.mode)) return true;
    if (options.mode != plot::Mode::XY) return data_.runScope();
    auto request = data_.scopeRequest();
    auto planned = options;
    plot::XyMode::enter(request, planned);
    if (!applyScope(request, now, ScopeApply::Resume)) return false;
    options = planned;
    return true;
}
void ApplicationController::plotKeys(uint32_t keys, uint32_t now, bool fine) {
    const bool enabled[] = {channelShown(0), channelShown(1)};
#if !defined(OPENOSC_LITE)
    const bool sourcesChanged = plotControls_.enabled[0] != enabled[0] || plotControls_.enabled[1] != enabled[1];
#endif
    for (unsigned c = 0; c < 2; ++c) plotControls_.enabled[c] = enabled[c];
    plotControls_.view = view_.channelView(); // Swap CH1/CH2: the rows name inputs as the plot does.
#if !defined(OPENOSC_LITE)
    plotControls_.filters = view_.waveform().filters(); // Channel > Filter as in force (Show filter details).
#endif
    ui::DisplayProperties list(plotControls_, fine);
#if !defined(OPENOSC_LITE)
    if (sourcesChanged && navigator_.mode() == ui::PropertyNavigator::Mode::Choice &&
        list.row(navigator_.row()) == plot::Controls::FftSource) {
        navigator_.cancel(list); // The same index can now refer to another input.
        view_.properties(list, navigator_);
        return;
    }
    // Taking the current choice normally does nothing. CVBS also uses that explicit
    // MENU selection to reopen setup; cancelling or choosing another View still follows
    // the normal navigator path. Opening the choice list alone must not open setup.
    if ((keys & Keypad::Menu) && !navigator_.backPressed(keys) &&
        navigator_.mode() == ui::PropertyNavigator::Mode::Choice &&
        list.row(navigator_.row()) == plot::Controls::View &&
        plot::isCvbs(plotControls_.options.mode) &&
        navigator_.draft() == list.option(navigator_.row())) {
        askCvbsSetup(plot::Controls::View);
        return;
    }
#endif
    if (list.listing()) { // Display's list: fields applied at once, a page opens, F2 the cursor settings, Back goes up.
        if (scopeMenuKeys(keys, now)) return;
        const auto key = fieldKeys(keys, list, now);
        if (key == FieldKey::Committed) {
            if (askCvbsSetup(list.row(navigator_.row()))) return;
            applyDisplay(list.row(navigator_.row()), now);
            view_.properties(ui::DisplayProperties(plotControls_, fine), navigator_);
            return;
        }
        if (key != FieldKey::Open) return;
        using Entry = ui::DisplayProperties::Entry;
        const auto entry = Entry(navigator_.row());
#if !defined(OPENOSC_LITE)
        if (entry == Entry::Layout || entry == Entry::Colors) { // Their own panels; Back returns here.
            pushScopeReturn();
            openScopeLooks(entry == Entry::Colors);
            return;
        }
#endif
        plotControls_.group = ui::DisplayProperties::group(entry);
        plotControls_.listing = false;
        navigator_.reset();
        view_.properties(ui::DisplayProperties(plotControls_, fine), navigator_);
        return;
    }
    const auto key = fieldKeys(keys, list, now);
    const unsigned row = list.row(navigator_.row());
    if (key == FieldKey::Committed || key == FieldKey::Action) {
        if (askCvbsSetup(row)) return;
        applyDisplay(row, now);
        view_.properties(ui::DisplayProperties(plotControls_, fine), navigator_);
    }
}
#if !defined(OPENOSC_LITE)
bool ApplicationController::askCvbsSetup(unsigned row) {
    if (row != plot::Controls::View || !plot::isCvbs(plotControls_.options.mode)) return false;
    openPanel(Panel::CvbsSetup,ui::CvbsSetup{plotControls_.options,plot::isCvbs(view_.waveform().options().mode),
        view_.channelView(),CvbsAcquisition::forRunMode(ClockControl::activeMode())});
    return true;
}
void ApplicationController::cvbsSetupKeys(uint32_t keys,uint32_t now) {
    if (!keys) return;
    const auto acquisition=CvbsAcquisition::forRunMode(ClockControl::activeMode());
    ui::CvbsSetup setup(plotControls_.options,plot::isCvbs(view_.waveform().options().mode),view_.channelView(),acquisition);
    using Outcome=ui::PropertyNavigator::Outcome;
    const auto answer=(keys & Keypad::Mode) ? Outcome::Back : navigator_.keys(keys,setup);
    if (answer == Outcome::Back) {
        plotControls_.options=view_.waveform().options();
        panel_=Panel::Display; plotControls_.listing=true; sectionDirect_=false;
        navigator_.reset(); view_.properties(ui::DisplayProperties(plotControls_),navigator_);
        return;
    }
    if (answer != Outcome::Activate || navigator_.row()!=0) { view_.properties(setup,navigator_); return; }
    const auto before=data_.scopeRequest();
    auto request=before; unsigned range=0;
    if (scope::RecordBudget::Maximum < 524288 || !scope::AnalogFrontend::rangeForMillivolts(500,range)) {
        view_.notify(Tooltip::Unavailable,tr(TextId::CvbsRecordUnavailable),now); return;
    }
    const unsigned source=plotControls_.options.cvbsChannel;
    request.frontend.enabled[source]=true; request.frontend.enabled[source^1]=false;
    request.setProbeKind(source,scope::ProbeKind::Voltage);
    request.frontend.range[source]=range; request.probeNumerator[source]=request.probeDenominator[source]=1;
    acquisition.apply(request);
    request.trigger.channel=scope::Channel(source);
    auto memory=cvbsMemory_;
    const auto previousAdc=scope::cvbsAdcClock;
#if OPENOSC_ADC_TIMING_TEST
    const auto previousTest=scope::adcTimingTest;
#endif
    scope::recommendCvbsAdcClock(acquisition.invertedAdc);
    if (!applyScope(request,now,ScopeApply::StageIfHeld)) {
        scope::cvbsAdcClock=previousAdc;
#if OPENOSC_ADC_TIMING_TEST
        scope::adcTimingTest=previousTest;
#endif
        view_.notify(Tooltip::Unavailable,tr(TextId::MsgFinishDataTransferFirst),now); return;
    }
    plotControls_.channel=source;
    // applyScope observes manual acquisition changes. This was our own setup
    // transaction: commit its new applied values against the pre-apply undo.
    memory.remember(before,data_.scopeRequest());
    cvbsMemory_=memory;
    if (applyDisplay(plot::Controls::View,now)) { plot::cvbs_poc::position({}); closePanel(); }
}
void ApplicationController::serviceCvbsMemory(uint32_t now) {
    if (!cvbsMemory_.pending()) return;
    // A temporary plugin preset is a nested loan, not a manual edit of CVBS's
    // borrowed memory settings. Restore CVBS only after the plugin gives it back.
    if (pluginCapture_) {
        cvbsMemory_.observe(pluginCapture_->restored(data_.scopeRequest()));
        return;
    }
    cvbsMemory_.observe(data_.scopeRequest());
    // Observe the actual view: menu, remote and theme changes all leave through here. Opening a
    // panel or switching to DMM does not itself change the saved Scope view.
    if (plot::isCvbs(view_.waveform().options().mode) || autoBusy() || bodeOwns() || recorder_ ||
        shots_.busy() || recoveryPending_ || shutdown_ != Shutdown::None) return;
    cvbsMemory_.restore(data_.scopeRequest(),[&](const ScopeRequest &request) {
        return applyScope(request,now,ScopeApply::StageIfHeld); // HOLD keeps its captured record.
    });
}
#else
bool ApplicationController::askCvbsSetup(unsigned) { return false; }
void ApplicationController::cvbsSetupKeys(uint32_t,uint32_t) {}
void ApplicationController::serviceCvbsMemory(uint32_t) {}
#endif
// A committed field, a view shortcut (Count), or an action row.
// Refused, the drafts return to the view in force (the panel never shows an unapplied value).
bool ApplicationController::applyDisplay(unsigned row, uint32_t now, const MenuRequest *remote) {
    if (row == plot::Controls::CenterTrigger) {
        const bool centered = centerTrigger(now, remote);
        plotControls_.options = view_.waveform().options();
        return centered;
    }
    if (row == plot::Controls::ResetPan) { // As Analyze > Position & reset > Reset pan.
        resetPan(now);
        plotControls_.options = view_.waveform().options();
        return true;
    }
    const auto refuse = [&](const char *why) {
        view_.notify(Tooltip::Unavailable, why, now);
        plotControls_.options = view_.waveform().options();
        return false;
    };
    auto &widget = view_.waveform();
    if (row == plot::Controls::MathTrace && plotControls_.options.math == widget.options().math) {
        dataRefresh_ = true; // A plugin's curve took MATH's place or left it: the operation stays as saved.
        return true;
    }
#if defined(OPENOSC_LITE)
    if (row == plot::Controls::Clear) {
        widget.clearHistory();
        return true;
    }
#else
    if (row == plot::Controls::FilterDetails) { // Kept with the filters (Theme::filters), not the plot options.
        widget.filters(plotControls_.filters);
        queuePlotSave(now);
        return true;
    }
    if (row == plot::Controls::Clear) {
        widget.clearHistory();
        widget.clearReference();
        view_.notify(Tooltip::Done, tr(TextId::MsgHistoryAndReferenceCleared), now);
        return true;
    }
    if (row == plot::Controls::Reference) {
        const auto &options = widget.options();
        const unsigned channel = plotControls_.channel;
        const char *VisibleTrace = tr(TextId::MsgReferenceNeedsAVisibleYTChannel);
        if ((options.mode != plot::Mode::Time && options.mode != plot::Mode::SpectrumOverlay) ||
            !options.channels[channel].visible) return refuse(VisibleTrace);
        scope::FrameLease frame;
        if (!data_.acquireScopeWait(frame)) return refuse(tr(TextId::MsgReferenceNeedsACompletedFrame));
        widget.setFrame(frame.view());
        if (!widget.captureReference(channel)) return refuse(VisibleTrace);
        view_.notify(Tooltip::Done, view_.channelView().slot(channel) ? tr(TextId::MsgCh2ReferenceCaptured) : tr(TextId::MsgCh1ReferenceCaptured), now);
        return true;
    }
    if (row == plot::Controls::CvbsSource && plot::isCvbs(plotControls_.options.mode)) {
        const unsigned source=plotControls_.options.cvbsChannel;
        auto request=data_.scopeRequest();
        request.frontend.enabled[source]=true; request.frontend.enabled[source^1]=false;
        request.trigger.channel=scope::Channel(source);
        if (!applyScope(request,now,ScopeApply::StageIfHeld)) return refuse(tr(TextId::MsgFinishDataTransferFirst));
        plotControls_.channel=source;
    }
#endif
    const auto &frontend=data_.scopeRequest().frontend;
    const bool heldXy = data_.scopeHeld() && view_.waveform().options().mode == plot::Mode::XY;
    const bool ch1 = heldXy ? channelShown(0) : frontend.enabled[0];
    const bool ch2 = heldXy ? channelShown(1) : frontend.enabled[1];
    if (plotControls_.options.mode==plot::Mode::XY &&
        (!ch1 || !ch2 || !plotControls_.options.channels[0].visible || !plotControls_.options.channels[1].visible)) {
        return refuse(tr(TextId::MsgXyNeedsCh1Ch2EnabledAndVisible));
    }
#if !defined(OPENOSC_LITE)
    if (plotControls_.options.showsSpectrum() && !plotControls_.enabled[plotControls_.options.spectrum.channel] &&
        plotControls_.enabled[plotControls_.options.spectrum.channel ^ 1])
        plotControls_.options.spectrum.channel ^= 1;
    if (auto eye = plotControls_.options.eye(); plotControls_.options.mode == plot::Mode::Eye && !plotControls_.enabled[eye.channel] &&
        plotControls_.enabled[eye.channel ^ 1]) {
        eye.channel ^= 1; // The data on an input that is on (a clock mode then reports the other off).
        plotControls_.options.eye(eye);
    }
#endif
    if (remote && plot::XyMode::crossed(widget.options().mode, plotControls_.options.mode)) remote->releaseCapture();
    if (!changePlotMode(plotControls_.options,widget.options().mode,now)) return refuse(tr(TextId::MsgFinishDataTransferFirst));
#if !defined(OPENOSC_LITE)
    if (row == plot::Controls::FftSource && plotControls_.options.spectrumOnly()) {
        plotControls_.channel = plotControls_.options.spectrum.channel;
        plotControls_.options.cursors.channel = plotControls_.channel;
    }
#endif
    widget.configure(plotControls_.options);
    if (plotControls_.group == plot::Controls::Group::Cvbs && !plot::isCvbs(plotControls_.options.mode)) {
        plotControls_.listing=true; sectionDirect_=false; navigator_.reset();
    }
    if (row == plot::Controls::Pan) keepHeldPan();
    selectedChannel_ = plotControls_.channel;
    plotControls_.options = widget.options(); // As the view took it (X-Y adds its own).
    queuePlotSave(now);
    dataRefresh_ = true;
    return true;
}
} // namespace openosc
