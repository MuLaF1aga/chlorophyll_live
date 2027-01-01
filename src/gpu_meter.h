#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

class GpuMeter {
  public:
    GpuMeter();
    double percent() const {
        return decode.load(std::memory_order_relaxed);
    }
    void setEnabled(bool on);

  private:
    std::atomic<double> decode{-1};
    std::atomic_bool enabled{true};
    std::mutex mutex;
    std::condition_variable_any wake;
    std::jthread reader;
};
