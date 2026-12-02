#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <optional>
#include <vector>

// Runs `work` for each item on up to `threads` worker threads and returns the results in the order of `items`.
// `progress` is called on the calling thread with the number of finished items, after each item finishes and also
// while it waits, so that a UI can process its events there. An exception from `progress` (for example, a cancel)
// stops the start of new work: the items that already run are waited for, then the exception is rethrown.
// An exception from `work` is rethrown the same way.
template <class In, class Out>
std::vector<Out> runParallel(const std::vector<In>& items, int threads, const std::function<Out(const In&)>& work,
    const std::function<void(std::size_t done)>& progress)
{
  const auto limit = static_cast<std::size_t>(std::max(1, threads));
  std::vector<std::optional<Out>> results(items.size());
  std::vector<std::pair<std::size_t, std::future<Out>>> running;
  std::size_t next = 0;
  std::size_t done = 0;
  std::exception_ptr failure;

  const auto waitForRunning = [&] {
    for (auto& [index, future] : running)
      if (future.valid())
        future.wait();
    running.clear();
  };

  try {
    while (done < items.size()) {
      while (running.size() < limit && next < items.size()) {
        const auto index = next++;
        running.emplace_back(index, std::async(std::launch::async, [&work, &items, index] { return work(items[index]); }));
      }
      bool finishedOne = false;
      for (auto it = running.begin(); it != running.end();) {
        if (it->second.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
          results[it->first] = it->second.get(); // Rethrows an exception from work.
          it                 = running.erase(it);
          ++done;
          finishedOne = true;
          if (progress)
            progress(done);
        } else {
          ++it;
        }
      }
      if (!finishedOne) {
        if (progress)
          progress(done); // Keeps the caller's UI responsive while the workers run.
        if (!running.empty())
          running.front().second.wait_for(std::chrono::milliseconds(50));
      }
    }
  } catch (...) {
    failure = std::current_exception();
  }
  if (failure) {
    waitForRunning();
    std::rethrow_exception(failure);
  }

  std::vector<Out> ordered;
  ordered.reserve(results.size());
  for (auto& result : results)
    ordered.push_back(std::move(*result));
  return ordered;
}
