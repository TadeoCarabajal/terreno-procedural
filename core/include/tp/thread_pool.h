#pragma once

// Pool de hilos con prioridad, sin dependencias de Godot. Las tareas con
// prioridad más baja (por ejemplo, chunks más cercanos a la cámara) se
// ejecutan primero.

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace tp {

class ThreadPool {
public:
	// threads <= 0: núcleos disponibles menos uno (mínimo 1).
	explicit ThreadPool(int threads = 0);
	~ThreadPool();

	ThreadPool(const ThreadPool &) = delete;
	ThreadPool &operator=(const ThreadPool &) = delete;

	void submit(double priority, std::function<void()> task);
	int thread_count() const { return static_cast<int>(workers_.size()); }
	size_t pending() const;

private:
	struct Task {
		double priority;
		uint64_t order; // desempate: primero en llegar, primero en salir
		std::function<void()> fn;
		bool operator<(const Task &o) const {
			// priority_queue saca el "mayor": invertimos para sacar la menor prioridad.
			if (priority != o.priority) {
				return priority > o.priority;
			}
			return order > o.order;
		}
	};

	void worker_loop();

	std::vector<std::thread> workers_;
	std::priority_queue<Task> queue_;
	mutable std::mutex mutex_;
	std::condition_variable cv_;
	uint64_t counter_ = 0;
	bool stop_ = false;
};

} // namespace tp
