#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// A small pool of worker threads for blocking work (HTTP, disk), and a
// queue of callbacks the UI thread drains once per frame. Only the UI thread
// may touch the app state.
class Tasks {
public:
	void start(int workers);
	// As many as there is work for, up to `most`, each ending when it has had nothing to do for a moment. The console
	// refuses threads somewhere above forty, and a playing video needs about twenty of them.
	void start_on_demand(int most);
	void stop();

	// Runs `work` on a worker thread.
	void run(std::function<void()> work);

	// Queues `fn` for the UI thread (callable from any thread).
	void post(std::function<void()> fn);

	// Convenience: compute a value on a worker, deliver it on the UI thread.
	template <typename T>
	void run(std::function<T()> work, std::function<void(T&)> done) {
		run([this, work, done]() {
			// `done` is always called: something on the screen is waiting for it.
			auto value = std::make_shared<T>();
			try {
				*value = work();
			} catch (const std::exception& e) {
				failed(e.what());
			}
			post([value, done]() { done(*value); });
		});
	}

	// Called by the UI thread every frame.
	void drain();

	size_t pending() const;

private:
	void worker_loop();
	void demand_loop();
	static void failed(const char* what);

	mutable std::mutex mutex_;
	std::condition_variable cv_;
	std::deque<std::function<void()>> work_;
	std::vector<std::thread> threads_;
	bool stopping_ = false;
	int most_ = 0, alive_ = 0, idle_ = 0;  // on demand

	std::mutex ui_mutex_;
	std::vector<std::function<void()>> ui_;
};

extern Tasks g_tasks;
// For what somebody is waiting for on the screen (a title's details and streams, playing): these never queue behind
// the Board's catalogs, where one addon that does not answer holds a worker for 20 s at a time.
extern Tasks g_tasks_now;
