// glide_uishot (Linux only) - opens the Cry editor inside a bare X11 window
// through the SDK hosting classes, pumps a minimal IRunLoop for a while so the
// editor can draw, then exits. Run under xvfb-run and capture the screen with
// ImageMagick `import` to get a screenshot. This is a smoke test of the editor,
// NOT a DAW test.
//
//   glide_uishot path/to/Cry.vst3 seconds [out]
//
// Screenshots (v1.1.0 evidence): CRY_SHOT_PNG=file.png captures the editor window with ImageMagick
// `import` at the end of the second cycle; CRY_SHOT_PITCH (semitones), CRY_SHOT_FORMANT (0 follow,
// 1 hold) and CRY_SHOT_INOUT (1 in = LED lit, 0 out) set the state shown.
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"

#include "public.sdk/source/common/memorystream.h"
#include "../source/glide_state.h"
#include <X11/Xlib.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/select.h>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
struct Timer { Linux::ITimerHandler* h; std::chrono::milliseconds ms; std::chrono::steady_clock::time_point next; };
struct Fd { Linux::IEventHandler* h; int fd; };

class Frame : public IPlugFrame, public Linux::IRunLoop {
public:
    std::vector<Timer> timers;
    std::vector<Fd> fds;
    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override { return view->onSize(r); }
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override { fds.push_back({h, fd}); return kResultOk; }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
        std::erase_if(fds, [&](const Fd& f) { return f.h == h; }); return kResultOk; }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override {
        timers.push_back({h, std::chrono::milliseconds(ms), std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)}); return kResultOk; }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
        std::erase_if(timers, [&](const Timer& t) { return t.h == h; }); return kResultOk; }
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IPlugFrame::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = static_cast<IPlugFrame*>(this); return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid)) { *obj = static_cast<Linux::IRunLoop*>(this); return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }

    void pump(Display* dpy, double seconds) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(int(seconds * 1000));
        while (std::chrono::steady_clock::now() < end) {
            while (XPending(dpy)) { XEvent e; XNextEvent(dpy, &e); }
            fd_set set; FD_ZERO(&set); int maxfd = -1;
            for (auto& f : fds) { FD_SET(f.fd, &set); maxfd = std::max(maxfd, f.fd); }
            timeval tv{0, 5000};
            select(maxfd + 1, &set, nullptr, nullptr, &tv);
            // Poll every handler each pass: xcb may already have queued events that
            // no longer show up as a readable fd.
            auto fcopy = fds;
            for (auto& f : fcopy) f.h->onFDIsSet(f.fd);
            const auto now = std::chrono::steady_clock::now();
            auto copy = timers;
            for (auto& t : copy) if (now >= t.next) {
                t.h->onTimer();
                for (auto& o : timers) if (o.h == t.h) o.next = now + o.ms;
            }
        }
    }
};
// Linux VSTGUI takes its run loop from the host context (IPluginFactory3::setHostContext).
class Host : public HostApplication {
public:
    explicit Host(Frame* f) : frame_(f) {}
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, Linux::IRunLoop::iid)) { *obj = static_cast<Linux::IRunLoop*>(frame_); return kResultOk; }
        return HostApplication::queryInterface(iid, obj);
    }
private:
    Frame* frame_;
};
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: glide_uishot Cry.vst3 seconds [out]\n"); return 2; }
    const double seconds = std::atof(argv[2]);
    const bool draw = argc > 3 && std::strcmp(argv[3], "out") == 0;
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    // Hosts keep their run loop alive for the module's lifetime; the plug-in's static
    // VSTGUI run-loop holder references it until exit, so it must not live on main's stack.
    Frame& frame = *new Frame;
    auto* host = new Host(&frame);
    PluginContextFactory::instance().setPluginContext(host);
    IPtr<PlugProvider> provider;
    auto factory = module->getFactory();
    factory.setHostContext(host);   // Linux VSTGUI picks up IRunLoop here
    for (auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
    if (!provider || !provider->initialize()) { std::printf("init failed\n"); return 1; }
    IPtr<IEditController> ctrl = provider->getControllerPtr();
    // show some non-default state: +5 st, FORMANT HOLD, IN/OUT out ("out" argument)
    ctrl->setParamNormalized(0, 0.5 + 5.0 / 24.0);
    ctrl->setParamNormalized(1, 1.0);
    if (draw) ctrl->setParamNormalized(3, 1.0);
    if (const char* v = std::getenv("CRY_SHOT_PITCH")) ctrl->setParamNormalized(0, 0.5 + std::atof(v) / 24.0);
    if (const char* v = std::getenv("CRY_SHOT_FORMANT")) ctrl->setParamNormalized(1, std::atof(v));
    if (const char* v = std::getenv("CRY_SHOT_INOUT")) ctrl->setParamNormalized(3, std::atof(v) > 0.5 ? 0.0 : 1.0);
    const char* shot = std::getenv("CRY_SHOT_PNG");

    if (std::getenv("GLIDE_NOVIEW")) return 0;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) { std::printf("no X display\n"); return 1; }
    int fails = 0;
    // Hosts open and close the editor repeatedly: do it twice; the first cycle closes quickly.
    for (int cycle = 0; cycle < 2; ++cycle) {
        IPtr<IPlugView> view = owned(ctrl->createView(ViewType::kEditor));
        if (!view) { std::printf("FAIL: createView returned null\n"); return 1; }
        if (view->isPlatformTypeSupported(kPlatformTypeX11EmbedWindowID) != kResultTrue) { std::printf("FAIL: X11 not supported\n"); return 1; }
        ViewRect r; view->getSize(&r);
        Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, r.getWidth(), r.getHeight(), 0, 0, 0);
        XMapWindow(dpy, win);
        XFlush(dpy);
        view->setFrame(&frame);
        if (view->attached(reinterpret_cast<void*>(win), kPlatformTypeX11EmbedWindowID) != kResultOk) { std::printf("FAIL: attached\n"); return 1; }
        std::printf("ok: cycle %d editor attached %dx%d, %zu timers, %zu fds\n", cycle + 1, r.getWidth(), r.getHeight(), frame.timers.size(), frame.fds.size());
        std::fflush(stdout);
        frame.pump(dpy, cycle == 0 ? 0.3 : seconds);
        if (shot && cycle == 1) {
            char cmd[1024];
            std::snprintf(cmd, sizeof cmd, "import -window 0x%lx '%s'", (unsigned long)win, shot);
            std::printf("%s: screenshot %s\n", std::system(cmd) == 0 ? "ok" : "FAIL", shot);
        }
        view->removed();
        view->setFrame(nullptr);
        view = nullptr;
        const bool clean = frame.timers.empty() && frame.fds.empty();
        fails += !clean;
        std::printf("%s: cycle %d editor removed, %zu timers and %zu fds still registered\n", clean ? "ok" : "FAIL", cycle + 1, frame.timers.size(), frame.fds.size());
        std::fflush(stdout);
        XDestroyWindow(dpy, win);
        XFlush(dpy);
    }
    XCloseDisplay(dpy);
    return fails ? 1 : 0;
}
