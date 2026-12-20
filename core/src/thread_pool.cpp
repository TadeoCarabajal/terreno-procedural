#include "tp/thread_pool.h"

#include <algorithm>

namespace tp {

ThreadPool::ThreadPool(int threads) {
	if (threads <= 0) {
		const unsigned hw = std::thread::hardware_concurrency();
		threads = std::max(1, static_cast<int>(hw) - 1);
	}
	workers_.reserve(threads);
	for (int i = 0; i < threads; ++i) {
		workers_.emplace_back([this] { worker_loop(); });
	}
}

ThreadPool::~ThreadPool() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stop_ = true;
		// Las tareas pendientes se descartan: quien las encoló ya no las espera.
		queue_ = {};
	}
	cv_.notify_all();
	for (std::thread &t : workers_) {
		t.join();
	}
}

void ThreadPool::submit(double priority, std::function<void()> task) {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		queue_.push(Task{ priority, counter_++, std::move(task) });
	}
	cv_.notify_one();
}

size_t ThreadPool::pending() const {
	std::lock_guard<std::mutex> lock(mutex_);
	return queue_.size();
}

void ThreadPool::worker_loop() {
	for (;;) {
		std::function<void()> fn;
		{
			std::unique_lock<std::mutex> lock(mutex_);
			cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
			if (stop_) {
				return;
			}
			fn = std::move(const_cast<Task &>(queue_.top()).fn);
			queue_.pop();
		}
		fn();
	}
}

} // namespace tp
