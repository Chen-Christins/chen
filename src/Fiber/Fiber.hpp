/**
 * @file Fiber.hpp
 * @brief 协程模块
 * @author Christins
 * @date 2024-11-08
 * @copyright GPL-3.0
 */
#pragma once

#include <atomic>
#include <functional>
#include <memory>

#include <boost/context/fiber_fcontext.hpp>

namespace chen {

class Scheduler;

/**
 * @brief 协程类封装
 */
class Fiber : public std::enable_shared_from_this<Fiber> {
public:
    typedef std::shared_ptr<Fiber> ptr;

    enum State {
        /// 初始化状态
        INIT,
        /// 暂停状态
        HOLD,
        /// 执行态
        EXEC,
        /// 结束态
        TERM,
        /// 可执行态
        READY,
        /// 异常状态
        EXCEPT
    };

private:
    /**
     * @brief 无参构造函数
     * @attention 每个线程第一个协程的构造
     */
    Fiber();

public:
    /**
     * @brief 构造函数，用于绑定当前m_ctx上下文触发时执行的函数，以及分配栈空间, 用户协程
     * @param task 协程执行的函数
     * @param stacksize 协程栈大小
     * @param use_caller 是否在主协程上调度
     */
    Fiber(std::function<void()> task, size_t stacksize = 0, bool use_caller = false);

    /**
     * @brief 析构函数
     */
    ~Fiber();

    /**
     * @brief 重置协程执行函数
     * @param task 新的执行函数
     * @pre getState == INIT, TERM, EXCEPT
     * @post getState = INIT
     */
    void reset(std::function<void()> task);

    /**
     * @brief 将当前协程切换到执行态, 保存主协程或上一个协程的上下文
     * @pre getState != EXEC
     * @post getState = EXEC
     */
    void swapIn();

    /**
     * @brief 将当前协程切换到后台, 当前协程切回主协程
     */
    void swapOut();

    /**
     * @brief 将当前线程切换到执行状态
     * @pre 执行的为当前线程的主协程
     */
    void call();

    /**
     * @brief 将当前线程切换到后台
     * @pre 执行的为该协程
     * @post 返回到线程的主协程
     */
    void back();

    /**
     * @brief 设置当前协程的状态
     */
    void setState(State v) { state_ = v; }

    /**
     * @brief 返回当前协程的状态
     */
    State getState() const { return state_; }

    /**
     * @brief 返回当前协程的id
     */
    uint64_t getId() const { return id_; }

public:
    /// 调度状态位：协程已经停在 swapOut 里，可以被别的线程接管
    /// @details 这个位为 0 时，协程要么正在执行，要么正走在 swapOut 的路上：
    ///          此时把它交给第二个线程执行，会让两条执行流跑同一段栈。
    static constexpr uint32_t kParked = 1u << 0;
    /// 协程运行期间收到过唤醒请求，等它真正停稳之后需要重新入队
    static constexpr uint32_t kPending = 1u << 1;
    /// 协程当前占着调度器任务队列里的一个位置（保证同一协程最多被排一次）
    static constexpr uint32_t kQueued = 1u << 2;

    /**
     * @brief 协程是否已经停稳（可以安全地被唤醒入队）
     */
    bool isParked() const { return (flags_.load(std::memory_order_acquire) & kParked) != 0; }

    /**
     * @brief 协程即将进入执行态，撤销“可被唤醒”标记
     * @details 由 Fiber::swapIn() 在跳进协程栈之前调用，也用于出队时抢占执行权
     */
    void clearParked() { flags_.fetch_and(~kParked, std::memory_order_acq_rel); }

    /**
     * @brief 标记协程已经停稳
     * @pre 只能在 swapIn() 返回之后调用（此时协程确实停在 swapOut 里）
     * @return 置位前的状态位
     */
    uint32_t markParked() { return flags_.fetch_or(kParked, std::memory_order_acq_rel); }

    /**
     * @brief 登记一次唤醒请求（协程还没停稳时使用，直接入队会导致双重执行）
     */
    void addPending() { flags_.fetch_or(kPending, std::memory_order_acq_rel); }

    /**
     * @brief 消费挂起的唤醒请求
     * @return true 表示确实有挂起的唤醒
     */
    bool takePending() { return (flags_.fetch_and(~kPending, std::memory_order_acq_rel) & kPending) != 0; }

    /**
     * @brief 记录挂起的唤醒希望落在哪个调度线程（-1 表示任意），供 switchTo 使用
     */
    void setPendingThread(int thread) { pending_thread_.store(thread, std::memory_order_release); }

    /**
     * @brief 取走挂起唤醒的目标线程，并复位为 -1
     */
    int takePendingThread() { return pending_thread_.exchange(-1, std::memory_order_acq_rel); }

    /**
     * @brief 标记协程已进入调度队列
     * @return true 表示本次是首次入队，false 表示队列里已经有一份
     */
    bool markQueued() { return (flags_.fetch_or(kQueued, std::memory_order_acq_rel) & kQueued) == 0; }

    /**
     * @brief 标记协程已离开调度队列
     */
    void clearQueued() { flags_.fetch_and(~kQueued, std::memory_order_acq_rel); }

public:
    /**
     * @brief 将静态局部变量t_fiber设置为f
     * @param f 一个Fiber*类型的裸指针
     */
    static void SetThis(Fiber* f);

    /**
     * @brief 返回局部变量t_fiber的智能指针
     * @details 因为开启了std::enable_shared_from_this
     *          可以从自己的作用域传智能指针, 如果它没有值，就
     *			会给他初始化一个主协程。
     * @details 每个线程第一次调用 Fiber::GetThis() 时
     * 			会自动创建一个“主协程”（主协程代表当前线程的原生栈环境）
     * 			并挂在 thread_local 指针上（t_fiber / t_threadFiber）。
     * @return Fiber::ptr Fiber的智能指针
     */
    static Fiber::ptr GetThis();

    /**
     * @brief 将当前的协程状态切到(后台)可执行态
     */
    static void YieldToReady();

    /**
     * @brief 将当前协程切到(后台)暂停状态
     */
    static void YieldToHold();

    /**
     * @brief 返回原子变量的值，当前所有协程的数量
     */
    static uint64_t TotalFibers();

    /**
     * @brief 不在主协程上调度的方法
     */
    static void MainFunc(boost::context::detail::transfer_t t);

    /**
     * @brief 不在主协程上调度的方法
     */
    static void CallMainFunc(boost::context::detail::transfer_t t);

    /**
     * @brief 返回当前协程的id
     */
    static uint64_t GetFiberId();

    /**
     * @brief 当前上下文是否可以让出执行权
     * @details 只有调度器真正派发的任务协程才能 Yield：
     *          1. 没有调度器（普通线程）返回 false
     *          2. 线程主协程（原生栈）返回 false
     *          3. 调度器 root 协程（run 循环所在协程）返回 false
     * @return bool true 表示可以安全调用 YieldToHold/YieldToReady
     */
    static bool CanYield();

    /**
     * @brief 是否为主协程（线程原生栈，不能 Yield）
     */
    bool isMain() const { return is_main_; }

    /**
     * @brief 清理当前线程的协程资源
     * @details 在 worker 线程退出前调用，重置 t_fiber 和 t_threadFiber，
     *          确保线程的主协程被正确释放，避免 ASan 报 indirect leak。
     */
    static void CleanupThread();

private:
    /// 协程id
    uint64_t id_ = 0;
    /// 协程栈大小
    uint32_t stacksize_ = 0;
    /// 协程状态
    State state_ = INIT;
    /// 协程上下文（目标/恢复点）
    boost::context::detail::fcontext_t ctx_ = nullptr;
    /// 调用者上下文
    boost::context::detail::fcontext_t caller_ = nullptr;
    /// 协程运行栈指针
    void* stack_ = nullptr;
    /// 协程运行函数
    std::function<void()> task_;
    /// 是否为主协程（线程原生栈）
    bool is_main_ = false;
    /// 调度状态位（kParked / kPending / kQueued），协程所在线程与唤醒线程会并发读写
    std::atomic<uint32_t> flags_{kParked};
    /// 挂起唤醒的目标调度线程（-1 表示任意），跨线程 switchTo 用
    std::atomic<int> pending_thread_{-1};
};

} // namespace chen
