/**
 * @file TestFiberWake.cpp
 * @brief 协程“提前唤醒”导致的重复执行的回归测试
 * @author Christins
 * @date 2026-12-05
 * @copyright GPL-3.0
 * @note 背景：Scheduler::schedule() 原来无条件把协程塞进任务队列，而 Fiber::YieldToHold()
 *       是先发布 HOLD 状态、再 swapOut。两者之间被别的线程抢到一次唤醒时，
 *       同一条协程栈会被两条执行流同时使用（压测时表现为 worker 随机 SIGSEGV，
 *       栈上没有符号、$pc 落在协程栈内部）。
 *       本用例验证修复后的不变量：协程只有真正停在 swapOut 里之后才会被放进任务队列。
 */
#include "../TestHarness.hpp"

#include "src/Fiber/Fiber.hpp"
#include "src/IOManager/IOManager.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using chen::Fiber;
using chen::IOManager;

namespace {

void waitFor(const std::atomic<bool>& flag)
{
    for (int i = 0; i < 400 && !flag.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} // namespace

/**
 * @brief 确定性的对照组：协程执行期间唤醒自己，任务队列必须保持为空
 * @details 修复前这里会入队一份，等于把还在执行的协程交给别的线程；
 *          修复后唤醒被挂起，等 YieldToHold 真正让出之后才兑现
 */
CHEN_TEST(fiber, self_wake_is_deferred)
{
    IOManager iom(1, false, "fiber_wake");

    std::atomic<long> queued_while_running{-1};
    std::atomic<int> resumed{0};
    std::atomic<int> overlap{0};
    std::atomic<int> in_critical{0};
    std::atomic<bool> done{false};

    iom.schedule([&]() {
        // 还在执行时唤醒自己：此时任务队列里不应该出现自己
        iom.schedule(Fiber::GetThis());
        queued_while_running.store(static_cast<long>(iom.getTaskCount()));
        Fiber::YieldToHold();
        resumed.fetch_add(1);

        // 让出之后挂起的唤醒才兑现：这里被恢复时不允许有第二份在跑
        if (in_critical.fetch_add(1) + 1 != 1) {
            overlap.fetch_add(1);
        }
        in_critical.fetch_sub(1);
        done.store(true);
    });

    waitFor(done);
    CHEN_CHECK(done.load());
    CHEN_CHECK_EQ(queued_while_running.load(), 0L);
    CHEN_CHECK_EQ(resumed.load(), 1);
    CHEN_CHECK_EQ(overlap.load(), 0);

    iom.stop();
}

/**
 * @brief 压测场景的回归：多线程下反复“执行中唤醒自己”，同一协程不得并发执行
 * @details 每个协程用自己的槽位计数，只有“同一个协程同时进入两次”才算失败
 */
CHEN_TEST(fiber, self_wake_never_runs_twice)
{
    constexpr int kFibers = 32;
    constexpr int kRounds = 1000;
    IOManager iom(4, false, "fiber_wake_stress");

    std::atomic<int> in_critical[kFibers];
    for (auto& slot : in_critical) {
        slot.store(0);
    }
    std::atomic<int> overlap{0};
    std::atomic<int> finished{0};

    for (int i = 0; i < kFibers; ++i) {
        iom.schedule([&, i]() {
            for (int round = 0; round < kRounds; ++round) {
                // 同一个协程同时进入两次 => 它的栈被两条执行流共用
                if (in_critical[i].fetch_add(1) + 1 != 1) {
                    overlap.fetch_add(1);
                }
                // 正在执行时唤醒自己：修复前会被别的线程提前接管
                iom.schedule(Fiber::GetThis());
                if ((round & 1) == 0) {
                    Fiber::YieldToHold();
                } else {
                    std::this_thread::yield();
                }
                in_critical[i].fetch_sub(1);
            }
            finished.fetch_add(1);
        });
    }

    for (int i = 0; i < 2000 && finished.load() != kFibers; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHEN_CHECK_EQ(overlap.load(), 0);
    CHEN_CHECK_EQ(finished.load(), kFibers);

    iom.stop();
}

CHEN_TEST_MAIN()
