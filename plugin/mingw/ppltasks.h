// Minimal stand-in for MSVC's <ppltasks.h>, used only when building VSTGUI with
// mingw-w64. VSTGUI's Win32 task executor needs exactly this subset:
// concurrency::task<void> constructed from a callable (runs asynchronously) and
// task<void>::then (runs after the previous task). Each task runs on a detached
// thread; completion is signalled through a shared_future so a task may safely
// release its own handle while running (unlike a std::async future, whose
// destructor would block on itself).
#pragma once
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <utility>

namespace concurrency {

template <class T> class task;

template <> class task<void> {
public:
    task() = default;
    template <class F, class = std::enable_if_t<!std::is_same_v<std::decay_t<F>, task>>>
    explicit task(F&& f) : done_(start(std::function<void()>(std::forward<F>(f)), {})) {}

    template <class F> task then(F&& f) const {
        task t;
        t.done_ = start(std::function<void()>(std::forward<F>(f)), done_);
        return t;
    }
    void wait() const { if (done_.valid()) done_.wait(); }

private:
    static std::shared_future<void> start(std::function<void()> fn, std::shared_future<void> after) {
        auto p = std::make_shared<std::promise<void>>();
        auto fut = p->get_future().share();
        std::thread([p, fn = std::move(fn), after = std::move(after)]() mutable {
            if (after.valid()) after.wait();
            fn();
            p->set_value();
        }).detach();
        return fut;
    }
    std::shared_future<void> done_;
};

} // namespace concurrency
