/**
 * @file TestRedisWake.cpp
 * @brief Redis 协程重复唤醒的回归测试
 * @author Christins
 * @date 2026-11-30
 * @copyright GPL-3.0
 * @note 不监听端口，不连 Redis；只验证“同一条命令的协程只会被唤醒一次”这一底层机制：
 *       Scheduler::schedule(Fiber::ptr*) 是 swap 语义，第二次传入同一个智能指针时它已经是空指针，
 *       必须是无操作而不是把垃圾上下文重新入队。
 */
#include "../TestHarness.hpp"

#include "src/Fiber/Fiber.hpp"
#include "src/IOManager/IOManager.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using chen::Fiber;
using chen::IOManager;

CHEN_TEST(redis, wake_yielded_fiber_only_once)
{
    IOManager iom(1, false, "redis_wake");

    std::atomic<bool> started{false};
    std::atomic<int> resumed{0};
    Fiber::ptr target;

    iom.schedule([&started, &resumed, &target]() {
        target = Fiber::GetThis();
        started.store(true);
        Fiber::YieldToHold();
        resumed.fetch_add(1);
    });

    for (int i = 0; i < 400 && !started.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHEN_CHECK(started.load());
    CHEN_CHECK(target != nullptr);

    // 第一次唤醒：持有权被 swap 进调度队列，target 变成空指针
    iom.schedule(&target);
    CHEN_CHECK(target == nullptr);

    // 第二次唤醒（超时 / 迟到应答）：指针已空，必须被丢弃，协程不能被恢复两次
    iom.schedule(&target);

    for (int i = 0; i < 400 && resumed.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHEN_CHECK_EQ(resumed.load(), 1);

    iom.stop();
}

CHEN_TEST_MAIN()
