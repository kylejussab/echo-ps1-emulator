#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif


/// @brief A small pool of worker threads that share the rows of one job. The calling thread takes rows too, and workers that are asleep or late never hold it up: it only waits for rows that are actually being executed.
/// Idle workers spin for a short while after a job, so a burst of triangles is handed out without waking sleeping threads, then they sleep.
class RasterWorkerPool {
public:
	/// @brief The most threads a job runs on: the calling thread plus its workers. Measured on a 10-core Mac, more than 3 workers cost power and frame time and gained nothing.
	static constexpr int maximumThreadCount = 4;


	/// @brief Picks the worker count for this machine: two hardware threads stay free for the rest of the emulator, capped by maximumThreadCount.
	static int chooseWorkerCount() {
		const int hardwareThreadCount = static_cast<int>(std::thread::hardware_concurrency());
		return std::clamp(hardwareThreadCount - 2, 1, maximumThreadCount - 1);
	}


	explicit RasterWorkerPool(int workerCount) {
		for (int workerIndex = 0; workerIndex < workerCount; workerIndex++) {
			threads.emplace_back([this, workerIndex] { workerLoop(workerIndex + 1); });
		}
	}


	~RasterWorkerPool() {
		shuttingDown.store(true);
		{ std::lock_guard<std::mutex> lock(sleepMutex); }
		wakeSignal.notify_all();
		for (std::thread& thread : threads) thread.join();
	}


	RasterWorkerPool(const RasterWorkerPool&) = delete;
	RasterWorkerPool& operator=(const RasterWorkerPool&) = delete;


	/// @brief Calls task(rowIndex, threadIndex) once for every rowIndex in [0, rowCount) and returns when every call has finished.
	/// The calling thread is threadIndex 0, workers are 1 and up, always below maximumThreadCount. Only one thread may call this at a time.
	/// @param rowCount The number of rows, 1 to 65535.
	template <typename Task>
	void run(int rowCount, Task& task) {
		jobInvoke = [](void* context, int rowIndex, int threadIndex) { (*static_cast<Task*>(context))(rowIndex, threadIndex); };
		jobContext = &task;
		completedRowCount.store(0);

		generationCounter++;
		claimState.store(packClaimState(generationCounter, static_cast<uint32_t>(rowCount), 0));

		if (sleepingWorkerCount.load() > 0) {
			std::lock_guard<std::mutex> lock(sleepMutex);
			wakeSignal.notify_all();
		}

		claimAndRunRows(0);

		while (completedRowCount.load(std::memory_order_acquire) != rowCount) relaxProcessor();
	}

private:
	// One word holds the whole claim state, so a claim can never apply to a job other than the one it was read for:
	// bits 32-63 the job's generation, bits 16-31 its row count, bits 0-15 the next row to hand out
	static uint64_t packClaimState(uint32_t generation, uint32_t rowCount, uint32_t nextRow) { return (uint64_t(generation) << 32) | (uint64_t(rowCount) << 16) | nextRow; }
	static uint32_t generationOf(uint64_t state) { return static_cast<uint32_t>(state >> 32); }
	static uint32_t rowCountOf(uint64_t state) { return static_cast<uint32_t>((state >> 16) & 0xFFFF); }
	static uint32_t nextRowOf(uint64_t state) { return static_cast<uint32_t>(state & 0xFFFF); }

	// Idle workers spin this long after a job before sleeping. 1000 us burned 20% more power than 60 us for the same frame time, sleeping immediately cost 6% frame time.
	static constexpr std::chrono::microseconds spinDuration{60};

	std::vector<std::thread> threads;
	std::atomic<uint64_t> claimState{0};
	std::atomic<int> completedRowCount{0};
	std::atomic<bool> shuttingDown{false};
	std::atomic<int> sleepingWorkerCount{0};
	std::mutex sleepMutex;
	std::condition_variable wakeSignal;
	uint32_t generationCounter = 0;
	void (*jobInvoke)(void*, int, int) = nullptr;
	void* jobContext = nullptr;


	static void relaxProcessor() {
#if defined(__aarch64__)
		__asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(_M_X64)
		_mm_pause();
#endif
	}


	/// @brief Takes rows one at a time until none are left to hand out. The job's task and context are only read after a row was successfully claimed, which is what keeps them alive: the caller does not return while a claimed row is unfinished.
	void claimAndRunRows(int threadIndex) {
		uint64_t state = claimState.load(std::memory_order_acquire);
		while (true) {
			const uint32_t nextRow = nextRowOf(state);
			if (nextRow >= rowCountOf(state)) return;
			if (!claimState.compare_exchange_weak(state, state + 1)) continue;

			jobInvoke(jobContext, static_cast<int>(nextRow), threadIndex);
			completedRowCount.fetch_add(1, std::memory_order_release);
			state = claimState.load(std::memory_order_acquire);
		}
	}


	void workerLoop(int threadIndex) {
		uint32_t lastGeneration = 0;
		while (true) {
			const uint32_t currentGeneration = generationOf(claimState.load(std::memory_order_acquire));
			if (currentGeneration == lastGeneration) {
				if (shuttingDown.load()) return;
				waitForNewGeneration(lastGeneration);
				continue;
			}

			lastGeneration = currentGeneration;
			claimAndRunRows(threadIndex);
		}
	}


	void waitForNewGeneration(uint32_t lastGeneration) {
		const auto spinDeadline = std::chrono::steady_clock::now() + spinDuration;
		while (std::chrono::steady_clock::now() < spinDeadline) {
			for (int iteration = 0; iteration < 256; iteration++) {
				if (generationOf(claimState.load(std::memory_order_acquire)) != lastGeneration || shuttingDown.load(std::memory_order_relaxed)) return;
				relaxProcessor();
			}
		}

		std::unique_lock<std::mutex> lock(sleepMutex);
		sleepingWorkerCount.fetch_add(1);
		wakeSignal.wait(lock, [&] { return generationOf(claimState.load()) != lastGeneration || shuttingDown.load(); });
		sleepingWorkerCount.fetch_sub(1);
	}
};