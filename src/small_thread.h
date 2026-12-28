// A thread for work that only waits for the network. Every other thread gets an 8 MB stack on the console
// (native/posix_fixes.c), which decoders need and these do not. What it has for stacks is about 170 MB, and it never gets
// one back: a stack is only used again by a thread of the same size. When none is left, no video starts any more.
#pragma once

#include <pthread.h>

#include <functional>
#include <memory>
#include <system_error>
#include <utility>

// posix_fixes.c leaves a stack of exactly this size as it is.
constexpr size_t kSmallStack = (1u << 20) + (64u << 10);

class SmallThread {
public:
	SmallThread() = default;
	// Throws std::system_error, like std::thread, when there is none to be had.
	explicit SmallThread(std::function<void()> fn) {
		auto f = std::make_unique<std::function<void()>>(std::move(fn));
		pthread_attr_t a;
		pthread_attr_init(&a);
		pthread_attr_setstacksize(&a, kSmallStack);
		const int r = pthread_create(&t_, &a, &SmallThread::main, f.get());
		pthread_attr_destroy(&a);
		if (r) throw std::system_error(r, std::generic_category(), "thread");
		f.release();
		joinable_ = true;
	}
	SmallThread(SmallThread&& o) noexcept : t_(o.t_), joinable_(std::exchange(o.joinable_, false)) {}
	SmallThread& operator=(SmallThread&& o) noexcept {
		if (joinable_) std::terminate();
		t_ = o.t_;
		joinable_ = std::exchange(o.joinable_, false);
		return *this;
	}
	~SmallThread() {
		if (joinable_) std::terminate();
	}
	bool joinable() const { return joinable_; }
	void join() {
		pthread_join(t_, nullptr);
		joinable_ = false;
	}
	void detach() {
		pthread_detach(t_);
		joinable_ = false;
	}

private:
	static void* main(void* p) {
		std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(p));
		(*f)();
		return nullptr;
	}
	pthread_t t_{};
	bool joinable_ = false;
};
