#include "tasks.h"

#include "small_thread.h"
#include "util.h"

#include <chrono>
#include <system_error>

Tasks g_tasks;
Tasks g_tasks_now;

void Tasks::start(int workers) {
	for (int i = 0; i < workers; i++) threads_.emplace_back([this] { worker_loop(); });
}

void Tasks::start_on_demand(int most) { most_ = most; }

void Tasks::failed(const char* what) { dlog("task threw: %s", what); }

void Tasks::stop() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stopping_ = true;
		work_.clear();
	}
	cv_.notify_all();
	for (auto& t : threads_) t.join();
	threads_.clear();
	std::unique_lock<std::mutex> lock(mutex_);
	cv_.wait(lock, [this] { return alive_ == 0; });
}

void Tasks::run(std::function<void()> work) {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (stopping_) return;
		work_.push_back(std::move(work));
		if (most_ > 0 && int(work_.size()) > idle_ && alive_ < most_) {
			try {
				SmallThread([this] { demand_loop(); }).detach();
				alive_++;
			} catch (const std::system_error& e) {
				dlog("tasks: no thread beyond %d (%d in the app): %s", alive_, threads_running(), e.what());
				if (alive_ == 0) {  // nobody here to do it: the others will
					work = std::move(work_.back());
					work_.pop_back();
					g_tasks.run(std::move(work));
					return;
				}
			}
		}
	}
	cv_.notify_one();
}

void Tasks::demand_loop() {
	std::unique_lock<std::mutex> lock(mutex_);
	for (;;) {
		idle_++;
		const bool some = cv_.wait_for(lock, std::chrono::seconds(2), [this] { return stopping_ || !work_.empty(); });
		idle_--;
		if (!some || stopping_) break;
		std::function<void()> job = std::move(work_.front());
		work_.pop_front();
		lock.unlock();
		try {
			job();
		} catch (const std::exception& e) {
			failed(e.what());
		}
		job = nullptr;
		lock.lock();
	}
	alive_--;
	cv_.notify_all();  // with the lock held: stop() may be waiting to let this object go
}

void Tasks::post(std::function<void()> fn) {
	std::lock_guard<std::mutex> lock(ui_mutex_);
	ui_.push_back(std::move(fn));
}

void Tasks::drain() {
	std::vector<std::function<void()>> batch;
	{
		std::lock_guard<std::mutex> lock(ui_mutex_);
		batch.swap(ui_);
	}
	for (auto& fn : batch) fn();
}

size_t Tasks::pending() const {
	std::lock_guard<std::mutex> lock(mutex_);
	return work_.size();
}

void Tasks::worker_loop() {
	while (true) {
		std::function<void()> job;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			cv_.wait(lock, [this] { return stopping_ || !work_.empty(); });
			if (stopping_) return;
			job = std::move(work_.front());
			work_.pop_front();
		}
		try {
			job();
		} catch (const std::exception& e) {
			dlog("task threw: %s", e.what());
		} catch (...) {
			dlog("task threw an unknown exception");
		}
	}
}
