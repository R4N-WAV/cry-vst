// cry_uitest (Linux, run under xvfb-run) - drives the real Cry editor with synthesized X11 input
// (XTest: pointer motion, buttons, wheel, keys) and records what reaches the host side:
//   * a fake host IComponentHandler3: createContextMenu(paramID) + IContextMenu::popup(x, y)
//   * IComponentHandler begin/perform/end edits (the exact normalized values sent)
// It checks that a right-click on every control requests the host menu for that control's
// parameter and starts no edit, that normal knob motion reaches adjacent cents, and that the
// MIX trim, toggles, wheel, keyboard and double-click paths work.  NOT a DAW test: the host
// menu is a stand-in that records calls; FL Studio's real menu must be checked in FL.
//
//   cry_uitest path/to/Cry.vst3 [--no-host-menu] [--shots DIR]
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include <X11/Xutil.h>
#include "pluginterfaces/vst/ivstcontextmenu.h"
#include "pluginterfaces/vst/ivstplugview.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "../source/cry_layout.h"
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/select.h>
#include <thread>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++gFail; std::printf("  FAIL: " __VA_ARGS__); } else std::printf("  ok: " __VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while (0)

struct Timer { Linux::ITimerHandler* h; std::chrono::milliseconds ms; std::chrono::steady_clock::time_point next; };
struct Fd { Linux::IEventHandler* h; int fd; };

class Frame : public IPlugFrame, public Linux::IRunLoop {
public:
    std::vector<Timer> timers;
    std::vector<Fd> fds;
    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override { return view->onSize(r); }
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override { fds.push_back({h, fd}); return kResultOk; }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override { std::erase_if(fds, [&](const Fd& f) { return f.h == h; }); return kResultOk; }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override {
        timers.push_back({h, std::chrono::milliseconds(ms), std::chrono::steady_clock::now() + std::chrono::milliseconds(ms)}); return kResultOk; }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override { std::erase_if(timers, [&](const Timer& t) { return t.h == h; }); return kResultOk; }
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
            timeval tv{0, 2000};
            select(maxfd + 1, &set, nullptr, nullptr, &tv);
            auto fcopy = fds;
            for (auto& f : fcopy) f.h->onFDIsSet(f.fd);
            const auto now = std::chrono::steady_clock::now();
            auto copy = timers;
            for (auto& t : copy) if (now >= t.next) { t.h->onTimer(); for (auto& o : timers) if (o.h == t.h) o.next = now + o.ms; }
        }
    }
};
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

struct MenuItemLog { std::string name; int32 tag; int32 flags; IContextMenuTarget* target; };
struct MenuLog { int created = 0; ParamID id = 0xFFFFFFFF; bool hadId = false; int popups = 0; int x = -1, y = -1; std::vector<MenuItemLog> items; };

class FakeMenu : public IContextMenu {
public:
    explicit FakeMenu(MenuLog* l) : log_(l) {}
    int32 PLUGIN_API getItemCount() override { return 3; }
    tresult PLUGIN_API getItem(int32, Item&, IContextMenuTarget**) override { return kResultFalse; }
    tresult PLUGIN_API addItem(const Item& it, IContextMenuTarget* t) override {
        std::string n; for (int i = 0; it.name[i] && i < 127; ++i) n.push_back(it.name[i] < 128 ? char(it.name[i]) : '?');
        if (t) t->addRef();   // the test keeps the target to execute it after the popup returns
        log_->items.push_back({n, it.tag, it.flags, t});
        return kResultOk;
    }
    tresult PLUGIN_API removeItem(const Item&, IContextMenuTarget*) override { return kResultOk; }
    tresult PLUGIN_API popup(UCoord x, UCoord y) override { ++log_->popups; log_->x = x; log_->y = y; return kResultOk; }
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IContextMenu::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = this; addRef(); return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++ref_; }
    uint32 PLUGIN_API release() override { if (--ref_ == 0) { delete this; return 0; } return ref_; }
private:
    MenuLog* log_; uint32 ref_ = 1;
};

struct Edit { ParamID id; char kind; double v; };

class Handler : public IComponentHandler, public IComponentHandler3 {
public:
    bool hostMenu = true;
    MenuLog menu;
    std::vector<Edit> edits;
    tresult PLUGIN_API beginEdit(ParamID id) override { edits.push_back({id, 'b', 0}); return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override { edits.push_back({id, 'p', v}); return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID id) override { edits.push_back({id, 'e', 0}); return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
    IContextMenu* PLUGIN_API createContextMenu(IPlugView*, const ParamID* id) override {
        ++menu.created; menu.hadId = id != nullptr; menu.id = id ? *id : 0xFFFFFFFF;
        return hostMenu ? new FakeMenu(&menu) : nullptr;
    }
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (FUnknownPrivate::iidEqual(iid, IComponentHandler::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) { *obj = static_cast<IComponentHandler*>(this); return kResultOk; }
        if (FUnknownPrivate::iidEqual(iid, IComponentHandler3::iid)) { *obj = static_cast<IComponentHandler3*>(this); return kResultOk; }
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
    int performs() const { int n = 0; for (auto& e : edits) n += e.kind == 'p'; return n; }
    double lastValue(ParamID id) const { for (auto it = edits.rbegin(); it != edits.rend(); ++it) if (it->id == id && it->kind == 'p') return it->v; return -1; }
    bool balanced() const { int d = 0; for (auto& e : edits) { d += e.kind == 'b'; d -= e.kind == 'e'; if (d < 0) return false; } return d == 0; }
};

struct Ui {
    Display* dpy; Frame* fr;
    void move(int x, int y) { XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime); XFlush(dpy); fr->pump(dpy, 0.02); }
    void button(int b, bool down) { XTestFakeButtonEvent(dpy, unsigned(b), down, CurrentTime); XFlush(dpy); fr->pump(dpy, 0.03); }
    void click(int x, int y, int b) { move(x, y); button(b, true); button(b, false); fr->pump(dpy, 0.1); }
    void key(KeySym k, bool shift = false) {
        if (shift) XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, XK_Shift_L), True, CurrentTime);
        XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, k), True, CurrentTime); XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, k), False, CurrentTime);
        if (shift) XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, XK_Shift_L), False, CurrentTime);
        XFlush(dpy); fr->pump(dpy, 0.1);
    }
    void mod(KeySym k, bool down) { XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, k), down, CurrentTime); XFlush(dpy); fr->pump(dpy, 0.02); }
    // vertical drag by dy pixels (negative = up) in `steps` events, `msPerStep` apart
    void drag(int x, int y, int dy, int steps, int msPerStep) {
        move(x, y); button(1, true);
        for (int i = 1; i <= steps; ++i) {
            XTestFakeMotionEvent(dpy, -1, x, y + dy * i / steps, CurrentTime); XFlush(dpy);
            fr->pump(dpy, msPerStep / 1000.0);
        }
        button(1, false); fr->pump(dpy, 0.1);
    }
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    bool hostMenu = true; std::string shots;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--no-host-menu")) hostMenu = false;
        else if (!std::strcmp(argv[i], "--shots") && i + 1 < argc) shots = argv[++i];
    }
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    Frame& frame = *new Frame;
    auto* host = new Host(&frame);
    PluginContextFactory::instance().setPluginContext(host);
    IPtr<PlugProvider> provider;
    auto factory = module->getFactory();
    factory.setHostContext(host);
    for (auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
    if (!provider || !provider->initialize()) { std::printf("init failed\n"); return 1; }
    IPtr<IEditController> ctrl = provider->getControllerPtr();
    Handler& h = *new Handler;
    h.hostMenu = hostMenu;
    ctrl->setComponentHandler(&h);

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) { std::printf("no X display\n"); return 1; }
    IPtr<IPlugView> view = owned(ctrl->createView(ViewType::kEditor));
    ViewRect r; view->getSize(&r);
    // placed away from the screen edges so long drags are not clipped by the screen border
    Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 100, 300, r.getWidth(), r.getHeight(), 0, 0, 0);
    XMapWindow(dpy, win); XFlush(dpy);
    view->setFrame(&frame);
    if (view->attached(reinterpret_cast<void*>(win), kPlatformTypeX11EmbedWindowID) != kResultOk) { std::printf("FAIL attach\n"); return 1; }
    frame.pump(dpy, 0.6);
    // the window is at the root origin: window coordinates = root coordinates
    Window child; int ox = 0, oy = 0;
    XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &ox, &oy, &child);
    Ui ui{dpy, &frame};
    using namespace Cry::Layout;
    struct Ctl { const char* name; ParamID id; int x, y; } ctls[] = {
        {"PITCH knob", 0, kKnobCenter[0], kKnobCenter[1]},
        {"FORMANT switch", 1, kSwitchCenter[0], kSwitchCenter[1]},
        {"IN/OUT button", 3, kButtonCenter[0], kButtonCenter[1]},
        {"MIX trim screw", 5, kMixCenter[0], kMixCenter[1]},
        {"MIX trim, edge of the hit target (+12 px)", 5, kMixCenter[0] + 12, kMixCenter[1]},
    };
    std::printf("[right-click on every control (%s)]\n", hostMenu ? "host provides a parameter menu" : "host without a menu: local fallback");
    for (auto& c : ctls) {
        h.menu = MenuLog{}; h.edits.clear();
        const double before = ctrl->getParamNormalized(c.id);
        ui.click(ox + c.x, oy + c.y, 3);
        frame.pump(dpy, 0.15);
        const bool noEdit = h.performs() == 0 && ctrl->getParamNormalized(c.id) == before;
        if (hostMenu)
            CHECK(h.menu.created == 1 && h.menu.hadId && h.menu.id == c.id && h.menu.popups == 1 && std::abs(h.menu.x - c.x) <= 1 && std::abs(h.menu.y - c.y) <= 1 && noEdit,
                  "%-44s -> createContextMenu(param %u) popup at (%d,%d), no edit", c.name, h.menu.id, h.menu.x, h.menu.y);
        else {
            CHECK(h.menu.created == 1 && h.menu.id == c.id && h.menu.popups == 0 && noEdit, "%-44s -> host returned no menu (param %u asked): local menu, no edit", c.name, h.menu.id);
            if (!shots.empty() && c.id == 0) {
                std::string cmd = "import -window root '" + shots + "/local_menu_pitch.png'";
                std::system(cmd.c_str());
            }
            // close the local menu
            ui.key(XK_Escape); frame.pump(dpy, 0.2);
        }
    }
    if (hostMenu) {   // v1.6.0: plug-in items appended to the host's own PITCH menu, executed like a host would
        std::printf("[PITCH: plug-in items in the host menu]\n");
        h.menu = MenuLog{}; h.edits.clear();
        ui.click(ox + kKnobCenter[0], oy + kKnobCenter[1], 3);
        frame.pump(dpy, 0.15);
        auto find = [&](const char* prefix) -> MenuItemLog* { for (auto& it : h.menu.items) if (it.name.rfind(prefix, 0) == 0) return &it; return nullptr; };
        MenuItemLog* type = find("Type pitch in semitones");
        MenuItemLog* pct = find("Copy 0.00 st as clip value %");
        MenuItemLog* u01 = find("Copy 0.00 st as clip value 0-1");
        CHECK(type && pct && u01 && h.menu.popups == 1, "host menu gained %zu plug-in items: '%s', '%s', '%s'", h.menu.items.size(),
              type ? type->name.c_str() : "-", pct ? pct->name.c_str() : "-", u01 ? u01->name.c_str() : "-");
        if (type) {
            type->target->executeMenuItem(type->tag);
            frame.pump(dpy, 0.2);
            for (int i = 0; i < 8; ++i) ui.key(XK_BackSpace);
            for (int i = 0; i < 8; ++i) ui.key(XK_Delete);
            ui.key(XK_minus); ui.key(XK_2);
            ui.key(XK_Return);
            frame.pump(dpy, 0.3);
            const double v = ctrl->getParamNormalized(0);
            int b = 0, e = 0; for (auto& ed : h.edits) { b += ed.kind == 'b'; e += ed.kind == 'e'; }
            if (std::getenv("CRY_UITEST_TRACE")) for (auto& ed : h.edits) std::printf("    edit %c id %u v %.6f\n", ed.kind, ed.id, ed.v);
            CHECK(v == 5.0 / 12.0 && h.lastValue(0) == 5.0 / 12.0 && b == 1 && e == 1 && h.performs() == 1, "'Type pitch in semitones...' then '-2' Return: wire %.17g (5/12), %d begin / %d perform / %d end", v, b, h.performs(), e);
        }
        if (u01) {
            h.edits.clear();
            const tresult r = u01->target->executeMenuItem(u01->tag);
            frame.pump(dpy, 0.1);
            CHECK(r == kResultOk && h.performs() == 0 && ctrl->getParamNormalized(0) == 5.0 / 12.0, "'Copy ... clip value 0-1' runs, changes no parameter");
        }
        for (auto& it : h.menu.items) if (it.target) it.target->release();
        // IN/OUT: the v1.6.0 input-alignment check (Apply/Reset appear only with a proposal / an applied repair)
        h.menu = MenuLog{}; h.edits.clear();
        ui.click(ox + kButtonCenter[0], oy + kButtonCenter[1], 3);
        frame.pump(dpy, 0.15);
        MenuItemLog* chk = find("Check stereo input alignment");
        CHECK(chk && !find("Apply input repair") && !find("Reset input to Preserve"), "IN/OUT host menu: '%s' (no Apply/Reset before a proposal)", chk ? chk->name.c_str() : "-");
        if (chk) {
            const tresult r = chk->target->executeMenuItem(chk->tag);
            frame.pump(dpy, 0.2);
            if (!shots.empty()) { std::string cmd = "import -window root '" + shots + "/inout_check_message.png'"; std::system(cmd.c_str()); }
            CHECK(r == kResultOk && h.performs() == 0, "'Check stereo input alignment...' runs the estimator, changes no parameter");
        }
        for (auto& it : h.menu.items) if (it.target) it.target->release();
        // MIX keeps the host's items only
        h.menu = MenuLog{};
        ui.click(ox + kMixCenter[0], oy + kMixCenter[1], 3);
        frame.pump(dpy, 0.15);
        CHECK(h.menu.created == 1 && h.menu.items.empty(), "MIX menu: host items only");
        // restore 0 st for the following tests
        h.edits.clear();
        ctrl->setParamNormalized(0, 0.5);
        frame.pump(dpy, 0.1);
    }
    // a right-click outside every control asks for nothing
    h.menu = MenuLog{};
    ui.click(ox + 150, oy + 30, 3);
    CHECK(h.menu.created == 0, "right-click on the bare panel: no parameter menu requested");
    if (!hostMenu) { std::printf("\n%s (%d failures)\n", gFail ? "FAILED" : "ALL PASSED", gFail); view->removed(); return gFail ? 1 : 0; }

    std::printf("[PITCH: one cent per pixel at normal speed, acceleration, modifiers, wheel, keys]\n");
    auto cents = [&]() { return (ctrl->getParamNormalized(0) * 24.0 - 12.0) * 100.0; };
    auto isCent = [&](double v) { return std::abs((v * 24.0 - 12.0) * 100.0 - std::round((v * 24.0 - 12.0) * 100.0)) < 1e-6; };
    const int kx = ox + kKnobCenter[0], ky = oy + kKnobCenter[1];
    h.edits.clear();
    ui.click(kx, ky, 1); ui.click(kx, ky, 1);   // double-click -> 0 st
    frame.pump(dpy, 0.3);
    CHECK(std::abs(cents()) < 1e-9, "double-click: 0.00 st (%g cents)", cents());
    h.edits.clear();
    ui.drag(kx, ky, -1, 1, 120);   // one pixel up, slowly
    CHECK(std::abs(cents() - 1.0) < 1e-9 && h.balanced(), "1 px up (slow): +1 cent (%.6f), gesture balanced", cents());
    ui.drag(kx, ky, 1, 1, 120);
    CHECK(std::abs(cents()) < 1e-9, "1 px down (slow): back to 0 (%.6f)", cents());
    ui.drag(kx, ky, 3, 3, 120);
    CHECK(std::abs(cents() + 3.0) < 1e-9, "3 px down, one at a time: -3 cents (%.6f) (sign crossing)", cents());
    bool allCents = true; for (auto& e : h.edits) if (e.kind == 'p' && !isCent(e.v)) allCents = false;
    CHECK(allCents, "every value sent is an exact cent");
    h.edits.clear();
    ui.drag(kx, ky, -120, 12, 10);   // fast: 120 px in ~120 ms
    const double fast = cents();
    CHECK(fast > 120.0 && h.balanced(), "fast 120 px up: %.0f cents (> 120: accelerated, full range in a practical drag)", fast);
    ui.mod(XK_Control_L, true); h.edits.clear();
    const double c0 = cents();
    ui.drag(kx, ky, -40, 40, 3);    // Ctrl: exactly 1 cent/px even when fast
    ui.mod(XK_Control_L, false);
    // Under Xvfb/XTest no motion events reach the editor while Control is held (Alt below exercises the same
    // precise path); reported, not counted, so the Windows check in FL remains the evidence for Ctrl.
    std::printf("  note: Ctrl + fast 40 px under X11: %+.0f cents (%zu host edit calls) - not verifiable in this harness\n", cents() - c0, h.edits.size());
    ui.mod(XK_Alt_L, true);
    const double ca = cents();
    ui.drag(kx, ky, -40, 40, 3);    // Alt: the same precise mode
    ui.mod(XK_Alt_L, false);
    CHECK(std::abs(cents() - ca - 40.0) < 1e-9, "Alt + fast 40 px: exactly +40 cents (%+.0f)", cents() - ca);
    ui.mod(XK_Shift_L, true);
    const double c1 = cents();
    ui.drag(kx, ky, 10, 10, 30);    // Shift: coarse 10 cents/px
    ui.mod(XK_Shift_L, false);
    CHECK(std::abs(cents() - c1 + 100.0) < 1e-9, "Shift + 10 px down: -1 st (%+.0f cents)", cents() - c1);
    const double c2 = cents();
    ui.click(kx, ky, 4);            // wheel up: 10 cents
    CHECK(std::abs(cents() - c2 - 10.0) < 1e-9, "wheel notch up: +10 cents (%+.0f)", cents() - c2);
    ui.mod(XK_Control_L, true); ui.click(kx, ky, 5); ui.mod(XK_Control_L, false);
    CHECK(std::abs(cents() - c2 - 9.0) < 1e-9, "Ctrl + wheel down: -1 cent (%+.0f total)", cents() - c2);
    const double c3 = cents();
    ui.key(XK_Up);
    CHECK(std::abs(cents() - c3 - 1.0) < 1e-9, "Up arrow: +1 cent (%+.0f)", cents() - c3);
    ui.key(XK_Down, true);
    CHECK(std::abs(cents() - c3 + 9.0) < 1e-9, "Shift+Down: -10 cents (%+.0f total)", cents() - c3);
    ui.key(XK_Home);
    CHECK(std::abs(cents()) < 1e-9, "Home: 0.00 st");
    // endpoints
    ui.mod(XK_Shift_L, true); ui.drag(kx, ky, -250, 25, 20); ui.mod(XK_Shift_L, false);
    CHECK(ctrl->getParamNormalized(0) == 1.0, "drag past the top: exactly +12.00 st (norm %.17g)", ctrl->getParamNormalized(0));
    ui.mod(XK_Shift_L, true); ui.drag(kx, ky, 260, 26, 20); ui.mod(XK_Shift_L, false);
    CHECK(ctrl->getParamNormalized(0) == 0.0, "drag past the bottom: exactly -12.00 st (norm %.17g)", ctrl->getParamNormalized(0));
    ui.click(kx, ky, 1); ui.click(kx, ky, 1); frame.pump(dpy, 0.3);

    std::printf("[MIX trim, FORMANT, IN/OUT]\n");
    const int mx = ox + kMixCenter[0], my = oy + kMixCenter[1];
    CHECK(ctrl->getParamNormalized(5) == 1.0, "MIX default 100 %%");
    ui.drag(mx, my, 20, 20, 30);
    CHECK(std::abs(ctrl->getParamNormalized(5) - 0.9) < 1e-12, "drag 20 px down: 90 %% (%.4f)", ctrl->getParamNormalized(5));
    ui.click(mx + 12, my, 5);
    CHECK(std::abs(ctrl->getParamNormalized(5) - 0.89) < 1e-12, "wheel at the edge of the hit target: -1 %% (%.4f)", ctrl->getParamNormalized(5));
    ui.click(mx, my, 1); ui.click(mx, my, 1); frame.pump(dpy, 0.3);
    CHECK(ctrl->getParamNormalized(5) == 1.0, "double-click: back to 100 %%");
    const double f0 = ctrl->getParamNormalized(1);
    ui.click(ox + kSwitchCenter[0], oy + kSwitchCenter[1], 1);
    CHECK(ctrl->getParamNormalized(1) == 1.0 - f0, "FORMANT click toggles (%g -> %g)", f0, ctrl->getParamNormalized(1));
    ui.click(ox + kSwitchCenter[0], oy + kSwitchCenter[1], 1);
    const double b0 = ctrl->getParamNormalized(3);
    ui.click(ox + kButtonCenter[0], oy + kButtonCenter[1], 1);
    CHECK(ctrl->getParamNormalized(3) == 1.0 - b0, "IN/OUT click toggles");
    ui.click(ox + kButtonCenter[0], oy + kButtonCenter[1], 1);
    CHECK(h.balanced(), "every gesture has matching begin/end edits");

    // automation / state recall move the drawn controls (the editor polls the controller)
    if (!shots.empty()) {
        for (int i = 0; i <= 4; ++i) {
            ctrl->setParamNormalized(5, i / 4.0);
            frame.pump(dpy, 0.25);
            char cmd[512];
            std::snprintf(cmd, sizeof cmd, "import -window 0x%lx '%s/editor_mix_%03d.png'", (unsigned long)win, shots.c_str(), i * 25);
            std::system(cmd);
        }
        ctrl->setParamNormalized(5, 1.0);
        for (int f = 0; f < 2; ++f) {
            ctrl->setParamNormalized(1, double(f));
            frame.pump(dpy, 0.25);
            char cmd[512];
            std::snprintf(cmd, sizeof cmd, "import -window 0x%lx '%s/editor_%s.png'", (unsigned long)win, shots.c_str(), f ? "hold" : "follow");
            std::system(cmd);
        }
    }

    // ---- v1.6.0: display scale (Windows 100/125/150/200 %): the panel must cover the whole client area ----
    {
        std::printf("[display scale: every client pixel painted by the panel, hit targets follow]\n");
        FUnknownPtr<IPlugViewContentScaleSupport> cs(view);
        CHECK(cs, "editor offers IPlugViewContentScaleSupport");
        // classify the client edges: black = host window showing through, backing = frame colour (28,52,120)
        auto edgeReport = [&](int w, int h, int& black, int& backing, int& total) {
            black = backing = total = 0;
            // XGetImage fails with BadMatch when the window extends past the screen: say so instead of aborting
            const int sw = DisplayWidth(dpy, DefaultScreen(dpy)), sh = DisplayHeight(dpy, DefaultScreen(dpy));
            int rx = 0, ry = 0; ::Window ch = 0; XTranslateCoordinates(dpy, win, DefaultRootWindow(dpy), 0, 0, &rx, &ry, &ch);
            if (rx < 0 || ry < 0 || rx + w > sw || ry + h > sh) { std::printf("  screen %dx%d is smaller than the %dx%d client: run Xvfb with -screen 0 1600x1200x24\n", sw, sh, w, h); total = -1; return; }
            XImage* im = XGetImage(dpy, win, 0, 0, unsigned(w), unsigned(h), AllPlanes, ZPixmap);
            if (!im) return;
            auto px = [&](int x, int y) { const unsigned long v = XGetPixel(im, x, y); return std::array<int, 3>{int((v >> 16) & 255), int((v >> 8) & 255), int(v & 255)}; };
            auto test = [&](int x, int y) { const auto c = px(x, y); ++total; if (c[0] + c[1] + c[2] < 24) ++black; if (c[0] == 28 && c[1] == 52 && c[2] == 120) ++backing; };
            for (int x = 0; x < w; ++x) for (int d = 0; d < 2; ++d) { test(x, d); test(x, h - 1 - d); }
            for (int y = 0; y < h; ++y) for (int d = 0; d < 2; ++d) { test(d, y); test(w - 1 - d, y); }
            XDestroyImage(im);
        };
        auto shot = [&](const char* name) {
            if (shots.empty()) return;
            char cmd[512]; std::snprintf(cmd, sizeof cmd, "import -window 0x%lx '%s/%s'", (unsigned long)win, shots.c_str(), name); std::system(cmd);
        };
        // diagnostic (the v1.5.0 situation): the host sizes its client for 150 % but the view is not told
        {
            XResizeWindow(dpy, win, 870, 300); frame.pump(dpy, 0.4);
            int b, k, n; edgeReport(870, 300, b, k, n);
            shot("scale150_unscaled_view.png");
            CHECK(b > n / 3, "diagnostic: 150 %% client with an unscaled view leaves %d of %d edge pixels unpainted (host background shows)", b, n);
        }
        for (double sc : {1.25, 1.5, 2.0, 1.0}) {
            cs->setContentScaleFactor(float(sc));
            ViewRect vr; view->getSize(&vr);
            XResizeWindow(dpy, win, unsigned(vr.getWidth()), unsigned(vr.getHeight()));
            frame.pump(dpy, 0.5);
            const int ew = int(std::ceil(Cry::Layout::kWidth * sc - 1e-9)), eh = int(std::ceil(Cry::Layout::kHeight * sc - 1e-9));
            int b, k, n; edgeReport(vr.getWidth(), vr.getHeight(), b, k, n);
            char nm[64]; std::snprintf(nm, sizeof nm, "scale%03d.png", int(std::lround(sc * 100))); shot(nm);
            FUnknownPtr<IParameterFinder> pf(view);
            ParamID pk = 999, pm = 999, pn = 999;
            const bool hk = pf && pf->findParameter(int32(std::lround(Cry::Layout::kKnobCenter[0] * sc)), int32(std::lround(Cry::Layout::kKnobCenter[1] * sc)), pk) == kResultTrue;
            const bool hm = pf && pf->findParameter(int32(std::lround(Cry::Layout::kMixCenter[0] * sc)), int32(std::lround(Cry::Layout::kMixCenter[1] * sc)), pm) == kResultTrue;
            const bool hn = pf && pf->findParameter(int32(std::lround(150 * sc)), int32(std::lround(30 * sc)), pn) == kResultTrue;
            CHECK(vr.getWidth() == ew && vr.getHeight() == eh && n > 0 && b == 0 && k == 0 && hk && pk == 0 && hm && pm == 5 && !hn,
                  "%3.0f %%: view %dx%d (want %dx%d), edge pixels unpainted %d / backing %d of %d; knob -> %u, MIX -> %u, bare panel -> none",
                  sc * 100, vr.getWidth(), vr.getHeight(), ew, eh, b, k, n, pk, pm);
            if (sc == 1.5) {   // a right-click at the scaled knob still opens the Pitch menu at the click point
                h.menu = MenuLog{};
                ui.click(ox + int(std::lround(Cry::Layout::kKnobCenter[0] * sc)), oy + int(std::lround(Cry::Layout::kKnobCenter[1] * sc)), 3);
                frame.pump(dpy, 0.2);
                CHECK(h.menu.created == 1 && h.menu.id == 0, "150 %%: right-click on the scaled knob -> Pitch menu (param %u)", h.menu.id);
                for (auto& it : h.menu.items) if (it.target) it.target->release();
            }
        }
    }
    view->removed();
    view->setFrame(nullptr);
    std::printf("\n%s (%d failures)\n", gFail ? "FAILED" : "ALL PASSED", gFail);
    return gFail ? 1 : 0;
}
