#include "gpu_meter.h"
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <string>
#include <vector>
#include <chrono>

GpuMeter::GpuMeter()
    : reader([this](std::stop_token stop) {
          PDH_HQUERY query{};
          if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
              return;
          const auto path = L"\\GPU Engine(pid_" + std::to_wstring(GetCurrentProcessId()) +
                            L"_*engtype_VideoDecode)\\Utilization Percentage";
          PDH_HCOUNTER counter{};
          if (PdhAddEnglishCounterW(query, path.c_str(), 0, &counter) == ERROR_SUCCESS) {
              std::vector<BYTE> buffer;
              while (!stop.stop_requested()) {
                  {
                      std::unique_lock lock(mutex);
                      wake.wait(lock, stop, [this] { return enabled.load(); });
                      if (stop.stop_requested())
                          break;
                  }
                  if (PdhCollectQueryData(query) == ERROR_SUCCESS) {
                      DWORD bytes = 0, count = 0;
                      if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr) ==
                          PDH_MORE_DATA) {
                          buffer.resize(bytes);
                          auto items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buffer.data());
                          if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bytes, &count, items) ==
                              ERROR_SUCCESS) {
                              double sum = 0;
                              for (DWORD i = 0; i < count; ++i) {
                                  const auto &value = items[i].FmtValue;
                                  if (value.CStatus == PDH_CSTATUS_VALID_DATA ||
                                      value.CStatus == PDH_CSTATUS_NEW_DATA)
                                      sum += value.doubleValue;
                              }
                              decode.store(sum, std::memory_order_relaxed);
                          }
                      }
                  }
                  std::unique_lock lock(mutex);
                  wake.wait_for(lock, stop, std::chrono::seconds(1), [this] { return !enabled.load(); });
              }
          }
          PdhCloseQuery(query);
      }) {}
void GpuMeter::setEnabled(bool on) {
    if (enabled.load() != on) {
        std::lock_guard lock(mutex);
        enabled.store(on);
        decode.store(-1, std::memory_order_relaxed);
        wake.notify_all();
    }
}
