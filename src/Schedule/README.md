# Scheduler — 协程调度器

M:N 协程调度器，将协程任务分发到线程池执行。

## 使用示例

```cpp
// 单线程调度器（当前线程也参与执行）
Scheduler sc(1, true, "worker");

sc.schedule([]() {
    INFO(LOG_ROOT()) << "task 1";
});
sc.schedule([]{ INFO(LOG_ROOT()) << "task 2"; },
            []{ INFO(LOG_ROOT()) << "task 3"; });

// 通常不直接使用 Scheduler，而是使用继承它的 IOManager
```

## 注意

`IOManager`（继承 Scheduler）是生产环境推荐使用的调度器，它额外提供 epoll 事件驱动和定时器能力。
直接使用 `Scheduler` 只能执行裸任务，无法利用 Hook 的 fiber 异步 I/O 和 Timer。

## 核心类

- **Scheduler** — 调度器基类，管理任务队列和线程池
- **SchedulerSwitcher** — RAII 调度器切换器

## 设计

```
任务队列 (m_fibers) → 线程池 pick 任务 → swapIn 执行 → swapOut 归还
                                         ↓
                              idle fiber → 无任务时睡眠等待 tickle
```

- `run()` 是调度器主循环，每个工作线程执行
- `use_caller=true` 时将当前线程也作为工作线程，创建 root fiber 执行 `run()`
- `tickle()` 通知空闲线程有新任务到达
- `stopping()` 检查 `m_autoStop && m_stopping && 队列空 && 活跃线程数==0`

## 关键方法

| 方法                 | 说明                                  |
|----------------------|---------------------------------------|
| `start()`            | 创建线程池并启动                      |
| `stop()`             | 设置停止标志，唤醒线程，join 等待退出 |
| `schedule(fiber/cb)` | 将任务加入队列                        |
| `tickle()`           | 唤醒空闲线程                          |

## 退出安全

`run()` 的 while 循环退出后，调用 `Fiber::SetThis(t_schedule_fiber)` 将 `t_fiber` 重置为线程主协程，避免局部 `idle_fiber`
析构时悬垂指针。

## 唤醒与停稳（重要不变量）

**协程只有真正停在 `Fiber::swapOut()` 里之后，才允许被放进任务队列。** 这条不变量由 `Fiber` 上的原子状态位守着：

- `kParked` — 协程没有在执行（构造时置位，`Scheduler::run()` 在 `swapIn()` 返回后置位；
  `Fiber::swapIn()` 跳栈前、以及出队时清除）。
- `kPending` — 协程运行期间收到过唤醒，等它停稳后由调度线程补一次入队。
- `kQueued` — 队列里已有该协程的一份，保证 `schedule()` 重复调用只入队一次。

`sched->schedule(fiber)` 走 `Scheduler::wakeFiberNoLock()`：协程已停稳就入队，否则只 `addPending()`。
`sched->schedule(cb)` 直接入队回调。协程停稳时（`Scheduler::parkFiber()`）只有“执行期间收到过唤醒”或
“`YieldToReady` 需要重新排队”这两条路才会去抢 `mutex_`，常规让出只有一个原子置位，不产生跨线程锁争用。
`Scheduler::switchTo()` 跨调度器迁移（`SchedulerSwitcher`）仍立即入队，
目标调度器的出队循环会跳过“还没停稳”的条目，等它停稳再执行。

为什么必须这样：`Fiber::YieldToHold()` 是**先**把状态改成 `HOLD`、**再** `swapOut()`；而唤醒方（Redis 应答线程、
定时器回调、`epoll` 事件、`Future`/`Mutex` 唤醒）只看状态位。如果 `schedule()` 无条件入队，唤醒就会在
“状态已变成 HOLD、但栈还没让出”的窗口里被别的线程摘走并 `swapIn()`，两条执行流共用同一段协程栈，
表现为随机 `SIGSEGV`（`$pc` 落在协程栈内部、`bt` 只有一帧）。

回归用例：`tests/Unit/TestFiberWake.cpp`。
