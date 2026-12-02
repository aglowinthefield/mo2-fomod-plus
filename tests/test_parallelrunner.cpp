#include "FOMODData/ParallelRunner.h"

#include <algorithm>
#include <atomic>
#include <gtest/gtest.h>
#include <stdexcept>
#include <thread>

TEST(ParallelRunner, KeepsTheInputOrderAndReportsEachItemOnTheCallingThread)
{
  std::vector<int> items(20);
  for (int i = 0; i < 20; ++i)
    items[i] = i;
  const auto caller = std::this_thread::get_id();
  std::vector<std::size_t> progress;
  bool otherThread = false;
  const auto results = runParallel<int, int>(
      items, 3, [](const int& item) { return item * 2; },
      [&](std::size_t done) {
        progress.push_back(done);
        otherThread = otherThread || std::this_thread::get_id() != caller;
      });
  ASSERT_EQ(results.size(), 20);
  for (int i = 0; i < 20; ++i)
    EXPECT_EQ(results[i], i * 2);
  // Progress is also called while the workers run, so a count can repeat. It never goes down.
  ASSERT_FALSE(progress.empty());
  EXPECT_TRUE(std::ranges::is_sorted(progress));
  EXPECT_EQ(progress.back(), 20);
  for (std::size_t count = 1; count <= 20; ++count)
    EXPECT_NE(std::ranges::find(progress, count), progress.end());
  EXPECT_FALSE(otherThread);
}

TEST(ParallelRunner, OneThreadWorks)
{
  const auto results = runParallel<int, int>({ 1, 2, 3 }, 1, [](const int& item) { return item + 1; }, {});
  EXPECT_EQ(results, (std::vector<int> { 2, 3, 4 }));
}

TEST(ParallelRunner, AnExceptionFromProgressStopsNewWorkAndIsRethrown)
{
  std::vector<int> items(50, 0);
  std::atomic<int> started { 0 };
  EXPECT_THROW((runParallel<int, int>(
                   items, 2,
                   [&](const int&) {
                     ++started;
                     return 0;
                   },
                   [](std::size_t done) {
                     if (done == 3)
                       throw std::runtime_error("cancel");
                   })),
      std::runtime_error);
  EXPECT_LT(started.load(), 50);
}

TEST(ParallelRunner, AnExceptionFromWorkIsRethrown)
{
  EXPECT_THROW((runParallel<int, int>(
                   { 1, 2 }, 2, [](const int&) -> int { throw std::logic_error("bad"); }, {})),
      std::logic_error);
}
