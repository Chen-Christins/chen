# Changelog

All notable changes to this project will be documented in this file.

## v1.7.0 (2026-12-06)

### 邮件（增强）

- **新增** `EMailConf` 结构体与 `EMail::Create(const EMailConf&)`：把发件人、标题、正文、收件人
  等字段收敛到一个结构体，业务侧不用再为 `Create()` 数 7 个位置参数；原 7 参数 `Create()`
  保留为兼容重载，内部转调结构体版本

### 流式压缩（增强）

- **新增** `ZlibStreamConf` 结构体与 `ZlibStream::Create(const ZlibStreamConf&)`：把 `encode` /
  `buff_size` / `type` / `level` / `window_bits` / `memlevel` / `strategy` 收敛到一个结构体，
  字段默认值与旧签名一致；原 7 参数 `Create()` 保留为兼容重载，内部转调结构体版本，
  `CreateGzip()` / `CreateZlib()` / `CreateDeflate()` 行为不变
- **测试** `TestCompressUtil.cpp` 新增两个用例：`zlibstream.create_with_conf_roundtrip`（结构体版本
  gzip 压缩后解压还原）、`zlibstream.conf_matches_legacy_create`（参数一致时结构体与旧签名产出
  完全相同的压缩数据）

### HTTP（增强）

- **新增** `HttpConnectionPoolConf` 结构体与 `HttpConnectionPool(const HttpConnectionPoolConf&)`：
  把 `host` / `vhost` / `port` / `max_size` / `max_alive_time` / `max_request` / `ssl` 收敛到
  结构体，原 7 参数构造函数保留为兼容重载；`HttpClient` 内部创建连接池改用结构体版本

### 协程调度（修复）

- **修复** `Scheduler::schedule()` 无条件把协程放进任务队列，而 `Fiber::YieldToHold()` / `YieldToReady()`
  是先发布 `HOLD` / `READY` 状态、再 `swapOut()`。两者之间没有任何屏障：唤醒方（Redis 应答线程、定时器、
  `epoll` 事件、`Future`/`Mutex` 唤醒）只要在这个窗口里调一次 `schedule()`，协程就会以“已让出”的身份被别的
  调度线程摘走并 `swapIn()`，与正在执行 `swapOut()` 的原线程同时跑同一段协程栈。
  压测现场的表现是 worker 随机 `SIGSEGV`：`$_siginfo.si_code == 2`（`SEGV_ACCERR`）、`$pc` 落在协程自己的栈
  区间内部、栈上只有可读无符号的数据，且同一段的线程栈顶还留着另一个线程 `Fiber::swapOut()` 的返回地址；
  `bt` 在 frame 0 就断掉，`x29` 是堆地址（被覆盖的 caller frame pointer），`info threads` 显示崩在 `io_*`
  调度线程里、协程栈用量只有几 KB，与栈溢出无关。线上 `116aed1` 的 `Fiber::swapIn()` 只有 `ASSERT(state_ != EXEC)`，
  拦不住“两条线程同时进入同一协程”的情况。
  现在 `Fiber` 增加一个原子状态位：只在协程确实停在 `swapOut` 里时为“已停稳”；`Scheduler::schedule()`
  只在停稳时入队，否则记录一次挂起唤醒（`kPending`），由调度线程在 `swapIn()` 返回后统一重新入队，
  并用 `kQueued` 保证同一协程在队列里最多一份。`switchTo()` 的跨调度器迁移（`SchedulerSwitcher`）
  仍走立即入队，目标调度器出队时会等协程停稳再执行。
- **性能** 停稳路径（`Scheduler::parkFiber()`）走无锁快路径：常规让出只做一个原子置位，只有执行期间收到过
  唤醒、或 `YieldToReady` 需要重新排队时才拿调度器的 `mutex_`，避免每次协程让出都产生一次全局锁争用。
- **测试** 新增 `tests/Unit/TestFiberWake.cpp`：`fiber.self_wake_is_deferred` 断言协程执行期间唤醒自己时
  任务队列保持为空（修复前会入队一份）；`fiber.self_wake_never_runs_twice` 在 4 线程调度器上反复
  “执行中自唤醒 + 让出”，断言同一协程不会并发执行。

### HTTP（修复）

- **修复** `HttpRequest::init()` / `HttpResponse::init()` 只认显式的 `Connection: keep-alive`，header 缺失时
  保留构造默认值 `close = true`。HTTP/1.1 的默认语义是持久连接，于是所有不发该头的 1.1 客户端
  （wrk、curl、浏览器、Go/Java 默认 client）都被服务端在每次响应后断开：每条请求都要重新 accept、
  新建 64KB 协程栈、在 epoll 上增删 fd，再走四次挥手。压测现场的表现是 wrk 3.3k rps / p50 11ms，
  而同一台机器、同一个二进制、同样并发用 ab（显式发 `Connection: Keep-Alive`）能到 25k~32k rps；
  服务端 access 日志里的协程号在 ab 下稳定复用（100 条连接 ≈ 100 个协程），在 wrk 下每请求 +1。
  现在按 RFC 7230 判定：header 缺失时 `close = (version < 1.1)`，`keep-alive` / `close` 大小写不敏感地
  覆盖默认值，`Upgrade` 等其它取值不改变版本默认语义（WebSocket 握手不再被误打 `close`）。
- **测试** 新增 `tests/Unit/TestHttpKeepAlive.cpp`：覆盖 1.1 默认长连接、1.0 默认短连接、显式
  `close` / `keep-alive` 覆盖，以及 `Upgrade` 不被判为关闭。

### 数据库（修复）

- **修复** `FoxRedis` / `FoxRedisCluster` 的 `cmd()` 把命令上下文 `FCtx` 放在协程栈上，只把裸指针 `&fctx` 交给
  Redis 线程。一旦协程从非 Redis 路径被提前唤醒（关闭的 socket 残留事件把 `Fiber::ptr` 重新入队，或超时与应答
  同时到达），`cmd()` 会先返回、`FCtx` 随栈帧失效，稍后真正的应答在 `CmdCb` 里继续读 `ctx->fctx->fiber`，拿到的
  已经是释放后的栈内容；`schedule` 之后再 `swapIn` 就会 `jump_fcontext` 到全零上下文，表现为
  `segfault at 0 ip 0000000000000000`（core 中 `#0 0x0`、`#1 0x0`，callee-saved 寄存器全为 0）。
  现在 `FCtx` 改为 `std::shared_ptr<FCtx>`，由 `Ctx` 与协程共同持有；唤醒统一收敛到 `WakeFiber()`，
  用 `woken` 原子量保证应答 / 超时 / 连接不可用三条路径只唤醒一次，重复唤醒只打 WARN 不再二次入队。
- **测试** 新增 `tests/Unit/TestRedisWake.cpp`：覆盖 `Scheduler::schedule(Fiber::ptr*)` 的 swap 语义——
  第二次唤醒同一个协程时必须是无操作，不能把已恢复的上下文重新入队。

### 构建（修复）

- **修复** 测试可执行文件统一输出到 `tests/bin/`，并取消 `test_basic` 的 `OUTPUT_NAME test`。此前
  `tests/CMakeLists.txt` 没有设置 `RUNTIME_OUTPUT_DIRECTORY`，产物全部落在 `build/` 根目录，其中
  `test_basic`（`OUTPUT_NAME test`）会生成 `build/test`，与 `enable_testing()` 生成的 `test` 目标重名，
  Ninja 生成阶段直接失败：

  ```text
  ninja: error: build.ninja:4320: multiple rules generate test
  ```

  Makefile 生成器不报错，所以这个问题只在换用 Ninja（CLion 等 IDE 默认）时暴露。现在在
  `tests/CMakeLists.txt` 的 `project(tests)` 之后设置
  `CMAKE_RUNTIME_OUTPUT_DIRECTORY=${ROOT_DIR}/tests/bin`，与 `CLAUDE.md` / `docs/testing.md` 中写的
  `tests/bin/test_unit_*` 路径一致；同时该历史用例的产物名从 `test` 改为 `test_basic`，构建树里不再出现
  名为 `test` 的文件。`bin/module/` 下的模块仍由各自的 `chen_set_target_output_dir()` 覆盖。
- **修复** 根 `Makefile` 不再假定 Makefile 生成器：`make` / `make <target>` / `make clean` /
  `make test` / `make test-integration` 全部改为 `cmake --build`（可用 `BUILD_DIR=` 覆盖构建目录），
  因此在 Ninja 生成的 `build/` 上也能用；`make test` / `make test-all` 会先增量构建再跑 ctest，
  避免拿旧二进制跑出假失败。
- **变更** `package_sdk.sh` 默认用 Ninja 构建 SDK（`cmake -G Ninja` + `cmake --build`），
  机器上没有 `ninja` 时自动回退到 CMake 默认生成器（Unix Makefiles）并打印提示；产物路径不变
  （`lib/`、`bin/`、`tests/bin/`）。
- **CI** 两个 workflow 的系统依赖里加 `ninja-build`；`test.yml` 的 Configure 步骤改为
  `cmake -B build -G Ninja ...`，与打包流水线保持一致（GitHub runner 上 Ninja 并行度更好）。

### 可观测性（新增）

- **新增** `chen::StallDetector`（`src/Util/StallDetector.hpp`）：调度线程 stall 检测。每个调度线程在
  `Scheduler::run()` 里打心跳（原子写，不加锁），`IOManager::idle()` 阻塞在 `epoll_wait` 时标记为空闲；worker 的
  housekeeping 定时器（默认 500ms）巡检，超过 `server.stall_detect_ms`（默认 2000ms，0 关闭）就打 WARN，包含
  线程名、tid、停留时长、当前协程 id 和最后一次会阻塞的操作
  - 同一段 stall 只报一次，恢复心跳后重新计数
  - `dump()` 返回所有线程快照，可挂到 `/debug/fibers` 这类端点
  - 这类问题（`std::mutex` 跨让出、阻塞在未 hook 的 syscall、死循环）过去只能靠线上 gdb 事后定位
- **新增** `test_unit_stalldetector`：阈值判定、空闲豁免、只报一次、`dump()`/`dumpJson()` 内容
- **新增** 诊断端点 `RegisterDiagnosticsServlets()`（`src/Http/DiagnosticsServlet.hpp`）：`GET /debug/fibers`
  返回所有调度线程的 JSON 快照（tid/name/idle/last_ping_ms/fiber/op/fd），直接复用 `StallDetector::dumpJson()`
- **新增** 慢 IO 诊断 `hook.slow_io_ms`（默认 0 关闭）：被 hook 的 read/write 等待超阈值时打 WARN，
  带 fd 与等待时长，排查慢后端/慢客户端

### 并发（新增）

- **新增** `chen::Mutex` / `chen::RWMutex`（`src/Util/Mutex.hpp`）：协程感知的互斥锁与读写锁。等待时协程让出
  执行权（不占线程），普通线程等待时走条件变量，两种等待者可以混用同一把锁；临界区内允许调用会让出的 API
  （DB / Redis / 网络 / `sleep`）
    - 动机：`std::mutex` 在协程里跨让出使用是死锁隐患——持锁协程让出后，第二个协程阻塞的是整个调度线程，
      线程卡住后持锁协程的 IO 完成事件再也无人处理（表现为整站假死、MySQL 连接全部 `Sleep`）
    - `Mutex` 不可重入：同一协程重复 `lock()` 抛 `std::logic_error`（等自己必然死锁）；`tryLock()` / `isLocked()` /
      `describeHolder()` 便于加断言与排障
    - `RWMutex` 读共享写独占、写者优先（有写者在等时新读锁排队），避免读流量把写者饿死
- **新增** `test_unit_mutex`：协程互斥、线程与协程混合等待、不可重入检测、读锁并发/写锁独斥
### 数据库（增强）

- **新增** `QueryBuilder::selectInt64(expr, alias)` / `selectDouble(expr, alias)`：追加一列并把聚合表达式收窄成
  `CAST(expr AS SIGNED)` / `CAST(expr AS DOUBLE)`，省掉业务侧每处手写 CAST（`select()` 仍是覆盖语义，
  这两个方法是追加语义，`*` 作为 SELECT 列时会被直接替换）
- **新增** `test_unit_querybuilder`：覆盖 `select()` 覆盖 / 追加列、`CAST` 收窄与无别名写法

### 数据库（修复）

- **修复** MySQL 预处理语句读错 `DECIMAL`/`NUMERIC` 列：二进制协议里 DECIMAL 以文本返回，原实现把列的
  `buffer_type` 直接设成 `MYSQL_TYPE_NEWDECIMAL`（不是合法的结果绑定类型），数值 getter 又按
  `*(int64_t*)data` 读取 ASCII 字节——`SUM()`/`AVG()` 这类聚合结果因此变成随机数（例如 `SUM(views) = 172`
  会读成 `3290929`，即 `"172"` 的字节按小端解释）
- **重构** `MySQLStmtRes::Data` 引入存储模型 `Storage{INT,FLOAT,DOUBLE,TIME,TEXT}`：列类型到「绑定类型 +
  读取方式」的映射集中在 `Create()` 的一张表里，读取统一走 `Data::readInt64/readUint64/readDouble`，
  不再给每个 getter 加特例分支
    - 整型（TINY/SHORT/LONG/INT24/LONGLONG/YEAR/BIT）统一按 `MYSQL_TYPE_LONGLONG` 绑定，宽度与符号交给
      服务端转换；`UNSIGNED_FLAG`（含 BIT）记到 `Data::is_unsigned`，读取时决定是否按无符号解释
    - `DECIMAL`/`NEWDECIMAL` 按 `MYSQL_TYPE_STRING` 绑定（缓冲取显示宽度 + 1，下限 32 字节），
      `Storage::TEXT` 下用 `TypeUtil::Atoi`/`Atof` 解析
    - `FLOAT`/`DOUBLE` 分别按自身类型绑定并直接读取，`getDouble()` 对 DOUBLE 列不再先转 `float` 丢精度
    - `TIMESTAMP`/`DATETIME`/`DATE`/`NEWDATE`/`TIME` 仍绑 `MYSQL_TIME`；`getTime()` 只对时间列做转换，
      文本列走 `TimeUtil::Str2Time`
    - 新增 `MySQLStmtRes::dataAt(idx)` 统一做列下标校验，10 个数值 getter 收敛成一行
- **修复** `getInt64()` 等数值 getter 读时间列时把 `MYSQL_TIME` 首字段当整数返回的问题（现在返回 0，取时间请用
  `getTime()`）；`getTime()` 对 `TIME` 列返回时长秒数（负时长取负），对 `DATE`/`DATETIME`/`TIMESTAMP` 返回时间戳
- 业务侧若暂时用旧 SDK，可临时在 SQL 里写 `CAST(SUM(x) AS SIGNED)` 绕过
- **修复** Redis 连接在关闭阶段被跨线程释放导致的崩溃：`RedisMgr::freeAll()` 在 worker 主线程
  `delete FoxRedis`，而 `~FoxRedis()` 直接调用 `redisAsyncFree()`，会和连接所属 `FoxThread` 里仍在派发的
  事件循环竞争，hiredis 随后命中 `redisProcessCallbacks` 的断言 abort（表现为启动后立刻 Ctrl-C 偶发 core）。
  现在释放动作派发回该 `FoxThread` 并等待完成；线程已退出时就地释放，等不到响应时只记 WARN 并跳过，
  不做并发释放

- **新增** MySQL 预处理语句补齐其余列类型绑定：VARCHAR / VAR_STRING / STRING / ENUM / SET / JSON / NULL
  按 `MYSQL_TYPE_STRING`；TINYBLOB / BLOB / MEDIUMBLOB / LONGBLOB / GEOMETRY（以及共用枚举的 TEXT 家族）
  按 `MYSQL_TYPE_BLOB` 保留原始字节；未知类型（TIMESTAMP2 等）按字符串兜底，不再走非法的原类型绑定
- **修复** MySQL 文本协议 `getUint64()` 改用 `strtoull`，`BIGINT UNSIGNED` 超过 `INT64_MAX` 时不再被 `strtoll` 截断
- **修复** PostgreSQL `boolean` 列（文本返回 `t` / `f`）经 `getInt64()` / `getUint64()` 读成 0 的问题，
  现在映射成 1 / 0
- **修复** SQLite3 `getTime()` 对 INTEGER（Unix 秒 / 毫秒）与 REAL（Unix 秒 / 儒略日）时间列一律返回 0 的问题，
  并让 `getUint64()` 不再复用有符号读取
- **新增** `test_unit_timeutil` 的 `str2time_timezone_offsets` / `str2time_fractional_and_invalid`：
  覆盖 `Z` / `+08` / `+08:00` 三种时区写法与小数秒、非法输入

### Fiber（修复）

- **修复** 同一线程上重建调度器时的空指针崩溃：`Fiber::GetThis()` 改为先替换 `t_threadFiber`、再设置
  `t_fiber`。旧线程主协程在替换 `t_threadFiber` 时析构，其析构函数会执行 `SetThis(nullptr)`；若此前已设置
  `t_fiber`，会被清成空指针并在随后的 `shared_from_this()` 崩溃（`test_unit_future` 的
  `promise_dropped_wakes_fiber_waiter` 曾因此段错误）
- **新增** `test_unit_fiber`：线程主协程复用、同一线程上反复创建/销毁 `IOManager`

### 异步执行（新增）

- **新增** `src/Util/Async.hpp`：在 `Promise`/`Future` 之上补一层执行样板
  - `chen::async::Detach(name, fn)`：分离执行，异常捕获后记 ERROR，不会打断调度线程
  - `chen::async::Run(fn, timeout_ms)`：调度 + 等待 + 超时（`TimeoutError`）+ 异常原样回传，直接拿返回值
  - `chen::async::RunAll(tasks, timeout_ms)`：并行 fan-out，等全部结束再重抛第一个异常
  - 无调度器或当前上下文不可挂起（调度器主协程 / 普通线程）时退化为同步执行，避免单线程池自锁
- **修复** `Future` 的 broken promise：最后一个 `Promise` 被丢弃且从未完成时，等待者收到
  `std::runtime_error("chen::Future: promise destroyed without a value")`，不再永久挂起
  （`FutureStateBase::addProducer/releaseProducer` 做生产端引用计数，`Promise` 补齐拷贝/移动语义）
- **新增** `test_unit_async` 单测；`test_unit_future` 补 `promise_dropped_*` 两个用例

### HTTP 指标（新增）

- **新增** `HttpServer` / `H2Session` 自动记录 HTTP 请求指标（`src/Http/HttpMetrics.hpp`），H1 与 H2 共用一套口径：
  - `http_requests_total{method,path,status}`：请求总数
  - `http_request_duration_seconds{method,path}`：从进入 dispatch 到响应写回的耗时（流式响应只统计到 servlet 返回）
  - `http_requests_in_flight`：正在处理的请求数（gauge）
- **新增** 路径基数保护：不同 `(method, path)` 组合超过 `http.metrics.max_paths`（默认 512）后，新路径统一记为
  `other`，避免 404 扫描把指标基数打爆；`http.metrics.enabled=false` 可关闭总量与耗时
- **新增** `test_unit_httpmetrics` 单测：路径归一化、总量/耗时打点、在途计数与超限归并

### 文档（核账）

- **修正** `src/Http/README.md` 的功能描述：去掉「支持中间件、静态文件」这类超前声明（代码里并不存在），
  并把服务端描述从「创建 `HttpConnection`」改为实际的「`HttpSession` / `H2Session` 分流」
- **新增** `src/Hook/README.md` 的「生效条件（契约）」「线程模型」「已知细节」：说明 `t_hook_enable`
  是 thread_local、只有调度线程开启、普通文件 IO 与 `getaddrinfo` 不在 hook 范围、`usleep` 不足 1ms 会被截断
- **回填** `docs/v1.7.0-plan.md` 的「现状与差距」表与 PR7 状态：H2 流式、SSE over H2、HTTP 指标标为已交付，
  静态文件 / Filter 链 / 压缩 / TLS 仍为待做
- **更新** `docs/roadmap.md` 的 v1.7.0 段，区分已交付（H2 流式、SSE over H2、HTTP 指标）与待做项

### 优雅停机（增强）

- **新增** WebSocket / RPC / Rock / Game 四个长连接 server 的协作式 drain：以「一条消息的处理」
  作为请求边界，`TcpServer::RequestGuard` 记录在途计数，draining 时先把当前消息处理完、
  回包之后再关闭连接，不再被 `closeAllClients()` 直接砍断
- **新增** `WSServer::onDrain()`：给空闲 WebSocket 会话回 CLOSE 帧（客户端看到的是正常关闭而不是
  TCP 重置），随后由停机轮询的 `closeIdleClients()` 关闭连接；有在途消息的会话由 `handleClient`
  在处理完当前消息后回 CLOSE 帧
- **新增** `TcpServer::isClientIdle()`（protected），供子类在 `onDrain()` 里挑出可立刻收尾的连接
- **新增** `TcpServer::addActiveClient()`（protected）作为活跃连接登记入口，`startAccept()` 也改用它，
  连接簿记因此可以在不起 IOManager 的情况下被单测直接驱动
- **新增** `RockStream::setRequestScopeFactory()` / `waitClose()`：把 Rock 的请求作用域挂到
  drain 计数上，并让 `handleClient` 与连接同生命周期（此前 `handleClient` 在 `start()` 后立刻返回，
  Rock 连接不在 `active_clients_` 中，`closeAllClients()` 管不到）
- **新增** `test_unit_tcpdrain` 单测：用未连接 socket 直接驱动簿记接口，验证在途计数、`isClientIdle()` 与
  `closeIdleClients()` 只回收空闲连接（不启 IOManager 线程，accept→drain 主链路仍由集成用例覆盖）

### SSE（增强）

- **变更** `SSESession` 不再直接写裸 socket：所有写操作统一走 `HttpSession::sendResponseHeader()` /
  `sendData()`，`SSEServlet` 因此可在 HTTP/1.1 与 HTTP/2 下工作（H2 上头走 HEADERS 帧、事件走 DATA 帧，
  结束时发 `END_STREAM`），与普通流式响应共用同一套背压
- **新增** `SSESession(HttpSession::ptr)` 构造函数复用当前请求会话；旧的 `SSESession(Socket::ptr, bool)`
  保留但仅适用于 HTTP/1.1
- **新增** `SSESession::closeStream()`：显式结束事件流（H2 发 `END_STREAM`；H1 由框架在 servlet 返回后关连接）
- **变更** SSE 响应头不再手写 `Connection: keep-alive`：改为 `Connection: close`（SSE 没有
  `Content-Length`，H1 只能靠关闭连接界定响应结束）
- **新增** `test_unit_ssesession` 单测（断言响应头与 `id:`/`event:`/`data:` 编码、多行拆分、`close()`），
  集成测试新增 `/drain/sse` 端点，H1/H2 两个用例都校验事件流内容

### 构建（ABI 版本化）

- **新增** `libchen` 的 SONAME 版本化：`CMakeLists.txt` 给 `chen` 目标设置
  `VERSION ${PROJECT_VERSION}` + `SOVERSION ${PROJECT_VERSION_MAJOR}`，产物从单个
  `libchen.so` 变为 `libchen.so` → `libchen.so.1` → `libchen.so.1.6.0` 的符号链接链
- **变更** 模块的 `DT_NEEDED` 现在记录 `libchen.so.1`（SONAME）而不是完整文件名：
  minor/patch 升级不需要重编模块；破坏 ABI 时提升 `project(VERSION)` 主版本号，
  SONAME 变为 `libchen.so.2`，强制模块重编，避免"新模块 + 旧库"的静默错配
- **新增** `libchen_soname` 冒烟用例（`tests/CheckSoname.cmake`）：校验 `$<TARGET_SONAME_FILE:chen>`
  名为 `libchen.so.<major>`，防止有人误删 `SOVERSION`
- **修复** `package_sdk.sh` / `sync_sdk.sh` 复制库时未保留符号链接（`cp` 默认解引用，
  会把 SONAME 链接复制成普通文件），改为 `cp -a` 并按 `libchen.so*` 整组同步
- **文档** `docs/module-lifecycle.md` 新增 SONAME 布局、minor/major 升级规则与
  `readelf -d` 排查命令；`README.md`、`docs/sdk-readme.md`、`docs/testing.md` 同步

### 架构（重构）

- **拆分** `Application` 上帝对象（原 1000+ 行）为三个职责单一的类：
  - `ProcessSupervisor`：master 的 fork/监督/热重载/停机（含 worker 崩溃重启 backoff）
  - `WorkerRuntime`：worker 的 IOManager、模块生命周期、配置热加载、优雅 drain
  - `ServerRegistry`：`TcpServer` 的创建/绑定/查找，替代 `Application` 里的 `servers_`
- **保持** 对外 API 不变：`Application::init/run/getServer/getAllServers/getServiceDiscovery/
  setServiceDiscovery/signalHandler/sendSignal` 全部保留，模块代码无需改动
- **删除** 独立的 tick 线程：模块 `onTick()` 定时器改为挂在 worker 的主 IOManager 上，
  每个 worker 少一个调度线程；代价是 `onTick()` 与 IO/业务协程同线程，必须保持非阻塞

### 地址解析（修复）

- **修复** `Address::LookupAny()` / `LookupAnyIPAddress()` 少传 `family` 参数：原来
  `family` 被当成 `type` 传入，导致 `AF_INET` 默认值失效、可能优先解析出 IPv6 地址

### 模块 API（不兼容变更）

- **删除** `Module::getAllHttpServer()` / `getAllWSServer()` / `getAllRpcServer()` / `getAllGameServer()`：
  它们按配置中的 `type` 字符串过滤，`type: http2` 等变体会被静默漏掉。改为
  `Application::getAllServers()` 取全部服务器后用 `dynamic_pointer_cast` 按 C++ 类型筛选
- **变更** `Module.hpp` 不再 include `Http/HttpServer.hpp`、`Http/WSServer.hpp`、`Rpc/RpcServer.hpp`、
  `Game/GameServer.hpp`，模块基类不再反向依赖各协议实现

### 优雅停机（修复）

- **修复** 优雅关闭/热重载不再「先关连接再干等」：`TcpServer::beginDrain()` 停止 accept 后保留存量连接，
  HTTP/1.1 按连接记录在途请求数，drain 期间先关闭空闲 keep-alive 连接，再等在途请求完成
  （上限 `server.drain_timeout_ms`），超时才强制关闭
- **新增** `TcpServer::beginDrain()` / `closeIdleClients()` / `getInFlightClientCount()` /
  `supportsGracefulDrain()`，以及协议侧使用的 `TcpServer::RequestGuard`（构造 `in_flight++`，
  析构 `in_flight--`，draining 且空闲时关闭连接）
- **变更** `HttpServer` 覆写 `supportsGracefulDrain()`：drain 期间新响应带 `Connection: close`，
  处理完当前请求即断开；空闲 keep-alive 连接由 `closeIdleClients()` 关闭
- **变更** WS/Rock/RPC/Game 等长连接协议没有请求边界，仍按原行为立即关闭
- **新增** HTTP/2 drain：`H2Session::startDrain()` 发送 GOAWAY，`HttpServer::onDrain()` 通知所有活跃
  会话；`run()` 在 draining 时缩短 recv 超时，等 `streams_` 清空后再关闭，整个 H2 会话计入在途单元
- **新增** `TcpServer::onDrain()` 虚回调，供子类在停止 accept 后主动收尾长连接
- **重构** `Application::doGracefulShutdown()` 拆出 `finishShutdown()`，drain 改为在协程内轮询
  （`usleep` 让出事件循环），超时打 `drain timeout` 告警后强制关闭
- **新增** `tests/ModuleTest/DrainModule.cc`：测试模块提供 `/drain/slow`、`/drain/fast`
- **新增** `tests/integration/drain_reload.sh`：真实起 server，在途慢请求 + `SIGHUP`，
  断言请求完整、reload 后仍可服务、无 drain 超时、`SIGTERM` 干净退出；同一脚本注册
  `integration_drain_reload`（HTTP/1.1）与 `integration_h2_drain_reload`（H2 + GOAWAY）两个用例，
  curl 不支持 HTTP/2 时后者 SKIP；通过 `make test-integration` 运行，CI 已接入

### HTTP/2 流式响应（新增）

- **新增** `HttpSession::sendData(buffer, length, end_stream)` 虚接口：H1 直接写 socket，H2 由
  `H2Stream` 覆写后投递 `Command::DATA`
- **新增** `H2Stream::sendResponseHeader()`：提交不带 `END_STREAM` 的 HEADERS 帧，配合 `sendData()` 分块发送
- **新增** `Command::HEADERS` / `Command::DATA` 的落地实现：每条流一个 data provider，队列空时返回
  `NGHTTP2_ERR_DEFERRED`，`sendData()` 入队后 `nghttp2_session_resume_data()` 唤醒，最后一段带 `END_STREAM`；
  provider 与响应头通过一次 `nghttp2_submit_response()` 提交（分开 `submit_headers` + `submit_data` 会撞
  `NGHTTP2_ERR_DATA_EXIST`：HEADERS 尚未发出时不允许再提交 DATA）
- **新增** 背压：每条流 1MB 待发水位，超限时 `sendData()` 让出 fiber 等待，5s 超时返回 -1；
  `H2Session` 活跃流期间 recv 轮询间隔从 250ms 收到 50ms，降低流式数据延迟
- **修复** `H2Stream` 析构时若业务忘记 `end_stream`，补发空的结束帧，避免对端一直等 `END_STREAM`
- **已知限制**：`SSEServlet` 仍按 HTTP/1.1 直接写裸 socket，SSE over HTTP/2 仍不可用
- **测试**：`tests/ModuleTest/DrainModule.cc` 新增 `/drain/stream`（头部 + 3 个分块 + 结束帧），
  `drain_reload.sh` 在 H1/H2 两种模式下都断言完整收到 chunk-1..3

### HTTP/2（修复）

- **修复** `H2Session::processStream()` 的数据竞争：原来在释放 `stream_mutex_` 后继续通过引用访问
  `streams_` 里的节点，而 `processStream()` 跑在 worker 线程池、对端 `RST_STREAM` 会在会话线程的
  `on_stream_close()` 里 erase 该节点，存在 use-after-free 风险。改为在锁内拷贝
  `HttpRequest` 与 body，处理完后再确认流仍存在才提交响应

### 测试门禁（新增）与文档修正

- **新增** `tests/TestHarness.hpp`：header-only 测试框架（`CHEN_TEST` / `CHEN_CHECK*` / `CHEN_TEST_MAIN`），
  支持 `--list` / `--filter=`，断言失败输出文件与行号，单个用例失败不影响其他用例
- **新增** `tests/Unit/`：ByteArray、StringUtil、Config、TimeUtil 纯逻辑单元测试；
  并把历史手工用例里的 Uri 解析、HTTP/1.1 报文解析、EncryptorUtil 摘要/HMAC/AES-GCM/PBKDF2
  迁成 `test_unit_uri` / `test_unit_httpparser` / `test_unit_encryptor`（不再靠肉眼看输出）；
  继续迁移 `TestHttp` / `TestConfigXml` / `TestMetrics` / `TestRateLimiter` / `TestFuture` / `TestOrmGen`
  为 `test_unit_http` / `test_unit_configxml` / `test_unit_metrics` / `test_unit_ratelimiter` /
  `test_unit_future` / `test_unit_ormgen`，`chen_add_unit_test()` 支持附加源文件（ORM 生成器需编入 `src/Orm/*.cc`）
- **新增** CMake 选项 `CHEN_BUILD_TESTS`（Debug 默认 ON）与 CTest 注册：`unit` / `smoke` 标签；
  Makefile 增加 `test`（unit+smoke）与 `test-all` 目标
- **新增** `.github/workflows/test.yml`：Ubuntu Debug 构建 + `ctest -L "unit|smoke"` 门禁，失败时上传
  `build/Testing/Temporary/LastTest.log`
- **新增** `docs/testing.md`：测试分层、断言、隔离约定与 CI 说明；`CLAUDE.md` / `AGENTS.md` 补充测试要求
- **修复** 文档与实现不一致：`URLEncode` 实际固定用 `+` 表示空格（`%20` 需 `UrlEncode(str, false)`），
  修正 `docs/framework-first.md`、`src/Util/README.md`

### PostgreSQL 支持（新增）

- **新增** `chen/db/postgresql.h` / `chen/db/postgresql.cc`：基于 libpq 的 PostgreSQL 驱动，
  提供 `PostgreSQL` / `PostgreSQLData` / `PostgreSQLStmt` / `PostgreSQLTransaction` /
  `PostgreSQLManager` / `PostgreSQLUtil`，配置键为 `postgresql.dbs.<name>`
- **新增** 生成的 DAO SQL 仍使用 `?` 占位符，驱动在词法层改写为 `$1..$n`，跳过字符串、
  双引号标识符、注释和 dollar quote；`execute/query` 使用 `PQexec`（支持多语句 DDL），
  `prepare` 使用 `PQexecParams`（不创建服务端 prepared statement）；错误语句会标记连接，
  池复用前 ping/重连，连接归还时回滚残留事务
- **新增** ORM `db="postgresql"` 方言：双引号标识符、`GENERATED BY DEFAULT AS IDENTITY`、
  独立 `COMMENT ON`、`CREATE [UNIQUE] INDEX IF NOT EXISTS`、`BEFORE UPDATE` 触发器，
  `Insert` 使用 `RETURNING` 回填自增主键，`InsertOrUpdate` 使用 `ON CONFLICT`；
  只有自增列的表使用 `INSERT ... DEFAULT VALUES`，`BatchInsert` 退化为逐行插入
- **新增** `CreateTablePostgreSQL` / `MigrateTablePostgreSQL`：通过 `pg_attribute` 读取现有列，
  使用 `ALTER COLUMN ... TYPE / SET NOT NULL / SET DEFAULT`、`ADD/DROP COLUMN` 迁移，
  并同步注释、索引和更新触发器
- **变更** 构建依赖 libpq：`find_package(PostgreSQL REQUIRED)` 并链接 `${PostgreSQL_LIBRARIES}`；
  SDK 打包与 Ubuntu CI 增加 `libpq-dev`，SDK 部署需安装 `libpq`
- **修复** `Table::m_dbType` 从未从 XML 的 `db` 属性读取，导致 MySQL 表定义执行 `Migrate()`
  时一直走 SQLite3 的建表/迁移逻辑
- **修复** `Column::TypeToString` 将 `TYPE_UINT16` 错误映射为 `int16_t`
- **新增** `tests/test_orm_gen.cc`（断言生成的 PostgreSQL SQL）与 `tests/test_postgresql.cc`
  （通过 `CHEN_TEST_PG_*` 环境变量连接真实数据库，未设置 host 时跳过）

### Rock 协议接入（新增）

- **新增** `TcpServerFactory` 注册 `rock` 类型，yml 中写 `type: rock` 即可启动 `RockServer`
- **新增** `Module::handleRequest/handleNotify` 虚函数与 `RockModule` 实现，恢复 `RockServer` 对
  `Module::ROCK` 模块的请求/通知分发（之前分发逻辑被注释，模块收不到消息）
- **新增** `Module::registerService(server_type, domain, service)`：模块可把自己监听的地址注册进服务发现，
  监听 `0.0.0.0` 时使用本机非回环 IPv4，回环地址会跳过；配套 `TcpServer::getSocks()`
- **新增** `StaticServiceDiscovery`（`chen/streams/`）：从 `service_discovery.domains` 读取静态实例，
  支持 `addServer/delServer` 运行时增量更新；`Application` 在配置非空时自动创建，并在模块
  `onServerReady` 之后 `start()`、`onUnload` 之后 `stop()`
- **新增** 静态服务发现支持 `{name, address, weight}` 实例结构、`service_discovery.domains` 配置热更新
  （`ConfigVar` 监听），权重会传递到 `LoadBalanceItem`
- **新增** `Module::onDeactivate()` 默认把 `registerService` 登记的地址从服务发现注销；
  新增 `Module::unregisterService()` 与 `IServiceDiscovery::unregisterServer()`
- **新增** `RockSDLoadBalance::request` 在未收到响应时换实例重试（`rock.request_max_retry`，默认 2，
  `timeout_ms` 为包含重试的总预算）；收到响应后不重试，语义为 at-least-once
- **新增** 被动健康检查：连续失败达到 `load_balance.fail_threshold` 后在
  `load_balance.fail_cooldown_ms` 内摘除实例，冷却后 half-open 放行一次
- **修复** `WeightLoadBalance::get` 在可用实例中按权重做前缀和选择，避免选中后再找可用项导致权重失真
- **新增** `rock.service_worker` 配置：服务发现建连使用的 worker 调度器，留空使用当前 `IOManager`；
  原写死的 `service_io` 在未配置时会直接丢任务
- **新增** `tests/test_rock.cc`：覆盖请求/响应、gzip、通知、超时、坏帧断开、handler 返回 false 关闭连接
- **修复** Rock 帧长度校验允许正好等于 `rock.protocol.max_length`，并限制 gzip 解压后大小
- **修复** `ModuleManager::add/del` 未维护 `m_type2Modules`，导致 `foreach(Module::ROCK)` 永远为空、Rock 请求被当作未处理
- **修复** `SchedulerSwitcher` 继承 `Scheduler` 后构造时隐式调用 `Scheduler(1, true)`，在协程中触发
  `ASSERT(GetThis() == nullptr)`；改为普通 RAII 类，仅在调用方和目标调度器都存在时切换
- **修复** `Address::GetInterfaceAddresses` 对没有地址/掩码的虚拟网卡解引用空指针（自动选择本机 IP 时会用到）

### 时间工具单位显式化

- **变更** `TimeUtil` 的秒/毫秒接口不再通过 `time_t`/`uint64_t` 重载区分：`Time2Str` 拆分为
  `Time2StrSec` / `Time2StrMs`，`IsExpired` → `IsExpiredMs`、`FormatDuration` → `FormatDurationMs`、
  `GetNextResetTime` → `GetNextResetTimeMs`；删除实现错误的 `IsZeroOfDay/Week/Month`
- **修复** `LoadBalance::statusString` 把毫秒时间戳先 `/1000` 再传给毫秒接口，初始化时间被显示成 1970 年
- **修复** `ProcessInfo` 启动时间字段声明为 `uint64_t` 却存秒值，`toString()` 按毫秒格式化后显示 1970 年

### 连接复用 / RPC Future（新增）

- **新增** `HttpClient` 连接池：按 `scheme://host:port` 复用 `HttpConnectionPool`，省掉每次请求的 TCP/TLS 握手；新增配置项
  `http.client.pool_enable`（默认 true）、`http.client.pool_size`（8）、`http.client.max_alive_time`（30000ms）、
  `http.client.max_request`（100），并提供 `HttpClient::clearPools()`
- **新增** `HttpConnection::BuildRequest()`：由 URL + 参数构造请求对象（不发送），`DoRequest` 与连接池共用同一套请求构造逻辑
- **变更** `HttpConnectionPool` 支持 https：构造函数新增 `bool ssl = false`，https 连接使用 `SSLSocket` 并携带 SNI；同时修正
  `max_alive_time` 比较方向（原来把未过期连接丢掉了）、`max_size` 未生效（池满时直接关闭多余连接），`HttpConnection` 记录真实的创建时间
- **新增** `SSLSocket::setServerName()`（SNI）与 `SSLSocket::sslHandshake()`：客户端 TLS 握手改为在非阻塞 socket 上多次往返（原来单次
  `SSL_connect` 在非阻塞 fd 上必然返回 WANT_READ 而失败）
- **重构** `RpcFutureState` 改为持有 `chen::Promise`，删除重复的 waiter 逻辑；`RpcFuture` 新增 `waitFor(ms)`，
  `get()/getValue()/waitFor()` 改为 const
- **修复** `HttpResponse` 没有解析 `connection` 头（`isClose()` 恒为构造默认值），导致连接池无法判断响应是否允许复用；新增
  `HttpResponse::init()` 并在客户端解析响应后调用

### 稳定性修复

- **新增** `SSLSocket::setVerifyPeer()` / `isVerifyPeer()`：TLS 客户端 **默认校验证书链与主机名**（
  `SSL_CTX_set_default_verify_paths`
  + `SSL_set1_host`），自签名/内部服务可显式关闭；`HttpConnection` 增加配置 `http.client.ssl_verify`（默认 true），
    `SmtpClient` 也会带上 SNI，避免开启校验后连虚拟主机失败
- **修复** `Scheduler::stop()` 在还有任务要跑时也打印 `scheduler stopped`，误导排查（日志挪到真正的提前返回分支里）
- **优化** `tests/test_rpc_server` 改为 `IOManager(2, false)` + main 保活，不再靠 `~IOManager` 驱动调度器，启动时序正常；
  `test_rpc_client` 增加最多 30s 的连接重试，避免客户端抢在服务端 bind 之前连接
- **修复** `IOManager::addEvent/delEvent/cancelEvent/cancelAll` 只检查 fd 上界，负 fd（socket 已关闭，`m_sock == -1`）会越界访问
  `m_fdContexts[-1]` 导致段错误；现在统一拒绝 `fd < 0`
- **修复** `Socket::cancelRead/cancelWrite/cancelAccept/cancelAll` 未判空 `IOManager::GetThis()` 且未校验 `isValid()`，
  在非调度线程或已关闭 socket 上调用会空指针/越界崩溃；`RpcClient::close()` 改为只对有效 socket 取消事件
- **新增** `tests/test_socket.cc` 回归用例：负 fd、已关闭 socket、无 IOManager 线程三种 cancel 场景
- **新增** `tests/test_http_connection.cc` 的 https 用例：TLS 握手 + 证书校验 + 连接池复用（需外网，失败只打日志）
- **修复** `IOManager::idle()` 的 `epoll_wait` 保底超时（3000ms）在进程停止期间仍生效，导致 `stop()` 最多多等 3 秒才能 join
  工作线程；现在停止期间（`Scheduler::isStopping()`）把轮询间隔压到 10ms
- **新增** `Scheduler::isStopping()`：判断是否已调用过 `stop()`，不等价于 `stopping()` 的完整停止条件

### 异步等待（新增）

- **新增** `chen/util/future.h`：`Promise`/`Future` 异步结果句柄，fiber 内挂起当前协程（不占线程）、普通线程内退化为
  `std::condition_variable` 阻塞；支持 `waitFor` 超时、异常传递、多等待者、`void` 特化
- **新增** `chen/http/http_client.h`：`HttpClient::submit/request` 及 `get/post/put/patch/del/head/options` 便捷方法，把
  `HttpConnection::DoRequest` 提交到调度器执行；无可用调度器时 `submit` 返回 `false`、Future 形式返回已完成空值
- **新增** `chen::ResolveScheduler(preferred)`：统一解析可用调度器（`IOManager` → `Scheduler`）
- **新增** `Fiber::CanYield()` 与 `Fiber::isMain()`：判断当前上下文能否安全让出执行权（线程主协程、调度器 root 协程不可
  Yield）
- **新增** `tests/test_future.cc`、`tests/test_http_client.cc`

## v1.6.0 (2026-10-18)

### 指标系统（新增）

- **新增** `chen/metrics/` 指标注册表：`Counter` / `Gauge` / `GaugeFunc` / `Histogram`，支持标签（按 key 排序）、同一 `name + labels` 复用、类型冲突返回 `nullptr`
- **新增** `Registry` 进程级单例 `RegistryMgr`，线程安全注册/查找；`Counter` / `Histogram` 采用每线程分片，热路径避免跨核 cacheline 争用
- **新增** Prometheus 文本渲染 `RenderPrometheus()`：稳定分组、非法指标名/标签名替换、标签值与 HELP 转义
- **新增** OpenMetrics / JSON 渲染：`Render(RenderFormat)`、`RenderOpenMetrics()`（追加 `# EOF`）、`RenderJson()`；补充 `Histogram::Snapshot`、`GaugeFunc::value()`
- **新增** `chen/http/metrics_servlet.h`：`RegisterMetricsServlet(server, path, format)`，自动设置 Content-Type，业务模块可在 `onServerReady()` 中挂载采集接口
- **新增** `tests/test_metrics.cc`、`tests/test_metrics_bench.cc`、`chen/metrics/README.md`

### 热重载 / 进程模型（重构）

- **重构** 热重载改为 **master/worker 多进程模型**：master 持有监听 socket 与 pidfile，fork worker 加载模块；`SIGHUP` fork 新 worker，新 worker ready 后旧 worker 停止 accept、限时 drain、`onDeactivate()` → `onUnload()` 后退出
- **变更** 进程内不再 `dlclose` 模块，每个 worker 只加载一个模块版本，避免旧 `.so` 函数指针/静态对象悬空；worker 非预期崩溃由 master 自动重启（带 backoff）
- **新增** 配置项 `server.worker_ready_timeout_ms`（默认 30000）、`server.worker_restart_interval_ms`（默认 2000）
- **新增** `TcpServer::setWorkers()`：master 以空 worker 创建/绑定 server，worker fork 后注入真实线程池再 `start()`
- **变更** 模块生命周期统一为 `onLoad → onServerReady → onServerUp → onTick → onDeactivate → onUnload`；重载时旧 worker 也会调用 `onUnload()`
- **移除** `Module::onActivate()`、`ModuleManager::retire()` / `reloadModule()`、`TcpServer::prepareDispatch()` / `commitDispatch()`，以及 daemon 内部 fork/重启循环（改由 master 监督 worker）
- **新增** `LeakySingleton`，`ModuleManager` 改为泄漏单例，避免进程退出时 `dlclose` 模块代码
- **新增** `Logger::flush()` / `LoggerManager::flushAll()`，fork 前刷新日志缓冲，避免子进程重复输出 pre-fork 日志
- **优化** 日志初始化默认 root 级别为 WARN，配置加载后覆盖；日志配置变更日志降为 DEBUG
- **优化** YAML/XML 配置文件解析统一为 `ParseFileToYaml()`，共用同一加载路径

### 稳定性修复

- **修复** accept 线程阻塞：`Socket::newSock()` 创建 fd 后立即注册到 `FdManager`，保证 worker 继承的监听 fd 走 hook 非阻塞路径
- **修复** Redis 成员未初始化：显式初始化 `IRedis` 类型/日志开关、`Redis` 端口/连接超时、`m_lastActiveTime`、`FoxRedis::Ctx::fctx` 等，并修复锁变量遮蔽
- **修复** ORM 生成代码改用 `chen::TimeUtil::Time2Str` / `Str2Time`，不再依赖旧的全局快捷函数
- **修复** ORM 工具启动时初始化 INFO 级 stdout 日志，生成过程可见

### ORM

- **新增** `datetime` 类型映射 MySQL `DATETIME`（支持 1970 前及 2038 之后），空默认值为 `'1970-01-01 00:00:00'`；`timestamp` 仍映射 `TIMESTAMP`
- **变更** MySQL DDL 默认值改用 `getMySQLDefault()`；生成迁移 SQL 时补充 `ON UPDATE` 子句
- **文档** 更新 `chen/orm/README.md` 的类型映射说明

### 代码质量 / 构建

- **重构** 头文件中的非模板函数实现迁移到源文件，新增 `chen/db/db.cc`、`chen/ds/cache_status.cc`、`chen/rpc/serializer.cc`、`chen/rpc/rpc_future.cc`；头文件仅保留模板、显式特化与简单 getter/setter
- **变更** 移除 `CHEN_LITTLE_ENDIAN` / `CHEN_BIG_ENDIAN` / `CHEN_BYTE_ORDER` 宏，改用 C++20 `std::endian`；`endian.h` 的字节读写工具保持 inline
- **变更** `JsonUtil::ToNormalString()` 合并为 `JsonUtil::ToString(json, is_styled)`，参数改为 `const Json::Value&`
- **变更** 统一补充头文件 Doxygen 头注释（`@file` / `@brief` / `@author` / `@date` / `@copyright`）
- **变更** 调整 `.clang-format` 并全量格式化；删除 `.claude/skills/cpp-code-style/SKILL.md`、`template/cmake/utils.cmake`
- **文档** 新增 `docs/v1.6.0-plan.md`，更新 `docs/roadmap.md`、`CLAUDE.md` 及模块热重载/开发文档

### 升级注意事项

- 热重载现在会重启 worker 进程，堆内状态（内存缓存、session 等）会重置；需要跨重载保留的数据请落 Redis/MySQL，或在 `onDeactivate()` 中 flush
- 替换模块 `.so` 必须使用原子替换（`mv` / `install`），不要用 `cp` 原地覆盖，否则旧 worker 在 drain 期间可能映射到半截代码页
- `onActivate()` 已移除；旧模块生命周期为 `onDeactivate() → onUnload()`
- 仍使用 `CHEN_*_ENDIAN` 宏或 `JsonUtil::ToNormalString()` 的下游代码需迁移

## v1.5.5 (2026-10-12)

### 依赖管理（新增）

- **新增** `dependencies.json` + `deps.py`：集中声明并管理框架的三方依赖（yaml-cpp / tinyxml2 / jsoncpp / hiredis-vip / protobuf / ragel）。生产端（本地 Linux）`build` 从 release 的 `3rdparty.zip` 源码编译为静态库，`package`/`publish` 产出并上传 `deps-<arch>.zip` 到 release；消费端（CI / 其他机器）`sync` 只需下载解压，**不再重复编译三方库**，显著缩短流水线耗时
- **新增** 三方依赖统一以 **PIC 静态库** 构建（cmake 加 `CMAKE_POSITION_INDEPENDENT_CODE=ON`，autotools/make 传 `-fPIC`、protobuf 加 `--with-pic`），可安全链接进共享库与 PIE 可执行文件（修复 aarch64 下 `R_AARCH64_ADR_PREL_PG_HI21 ... recompile with -fPIC`）

### 构建 / 部署

- **变更** 三方依赖（yaml-cpp / tinyxml2 / jsoncpp / hiredis-vip / protobuf）**静态链接**进 `bin/server`，部署机器无需再安装这些库，只需系统依赖（`libsqlite3` / `libevent` / `libmysqlclient` / `libnghttp2` / `libboost-context` / `openssl`）
- **变更** `cmake/dependencies.cmake` 强制从仓库内 `deps/` 静态查找依赖（`jsoncpp` / `hiredis-vip` 指定 `NO_DEFAULT_PATH`），缺失时给出明确错误并提示先 `./deps.py sync`
- **变更** 三方依赖不再随 SDK 分发；下游工程在各自 `dependencies.json` 中声明 `deps-<arch>.zip` 并下载到本地 `deps/`，用于编译（头文件），运行时符号由预编译 `bin/server` 提供

## v1.5.4 (2026-10-10)

### 模块热重载 — 稳定性修复

- **修复** 热重载「use-after-unload」崩溃：原流程在 `onDeactivate()` 后立即 `dlclose` 旧 `.so`，而在途 fiber / 回调 / 全局单例仍持有旧模块对象（servlet、EventBus listener、manager 静态单例等），触发 `SIGSEGV`（servlet / EventBus / `LruCache` 析构、`Redis` 派发等）。现在**重载期间不再 `dlclose`**：旧模块转入退休列表（`ModuleManager::retire()`），持有其 `Module::ptr`（进而持有 `dlopen` 句柄），直到进程退出 / `delAll()` 才统一释放
- **修复** WebSocket 等长连接跨重载持有旧 servlet 导致崩溃：`doHotReload()` 在退休旧模块前，先调用旧模块 `onDeactivate()`、对所有 server 执行 `closeAllClients()` 关闭存量连接，再用定时器异步 drain（`server.drain_timeout_ms`，默认 3000ms），让在途 fiber 在旧 `.so` 仍映射时反解栈、释放旧模块对象，之后才退休
- **修复** 残留临时模块文件被误当模块加载：重载临时文件后缀由 `.so` 改为 `.rmod`，并在 `ModuleManager::init()` 与 `doHotReload()` 扫描模块目录时跳过隐藏文件（`.` 开头），避免同名模块互相覆盖、旧模块被提前 `dlclose`
- **变更** 热重载会断开存量连接（HTTP 客户端重连 / WS 自动重连）；旧模块镜像及其静态资源保留到进程退出，频繁重载需注意内存 / 连接累积

### 数据库 / Redis

- **优化** `FoxThreadManager::init()` / `start()` 改为幂等：热重载不再重建 / 销毁在用线程池（此前覆盖旧线程池引用 → 旧 `FoxThread` 被析构 → 在途 Redis 请求 `send` 到已关闭 socketpair 触发 `SIGPIPE`/UAF）；`stop()` 复位状态，`m_threads` 增加 `shared_mutex` 保护
- **优化** `RedisManager::init()` 改为幂等，热重载不再重建连接池；`freeAll()` 复位初始化标志以支持重新初始化
- **修复** `FoxRedis` / `FoxRedisCluster` 改为持有 `IFoxThread::ptr` owner，保证所属线程 / 线程池生命周期不早于连接，避免裸指针悬挂

### Hook / fd 管理

- **修复** fd 复用导致的 `addEvent` 断言崩溃（`!(fd_ctx->events & event)`）：`FdManager::del()` 在删除前将旧 `FdCtx` 标记为已关闭（此前 `setClose()` 从未被调用，关闭检测形同虚设）；`hook::close()` 将 `FdMgr::del()` 提前到 `cancelAll()` 之前，消除「先唤醒 fiber 再标记关闭」的竞态；`do_io()` 在 `retry` 前检查 `isClose()`，fd 已关闭 / 复用时直接返回 `EBADF`，不再在复用后的 fd 上 `recv` / `addEvent`

## v1.5.3 (2026-10-08)

### 工具链

- **新增** 可执行程序支持 `-v` / `--version` 打印版本号（输出如 `chen/1.5.2`）；版本号由 `CMakeLists.txt` 的 `project(chen VERSION ...)` 统一定义，`configure_file` 生成 `chen/version.h`；`Env` 参数解析兼容多短横线（`--version`）

## v1.5.2 (2026-10-01)

### 许可证

- **变更** 项目许可证由 Apache 2.0 切换为 GNU GPL v3.0（强 copyleft），更新 `LICENSE`、`README.md`、文件头模板及全部源文件 `@copyright` 声明；第三方代码（Mongrel2 / BSD-3、CRoaring / Apache-2.0）保留其原始版权声明

### RPC — CmdID 与方法名接口合并

- **变更** 调用侧删除 13 个 `*ByCmd*` 接口（`callByCmd(WithTimeout)` / `callRoutedByCmd(WithTimeout)` / `callByCmdAsync(WithTimeout)` / `callRoutedByCmdAsync(WithTimeout)` / `callByCmdFuture(WithTimeout)` / `callRoutedByCmdFuture(WithTimeout)` / `notifyRoutedByCmd`），由现有 `call` / `callRouted` / `callAsync` / `callRoutedAsync` / `callFuture` / `callRoutedFuture` / `notifyRouted` 的 `uint32_t` 重载接替，与 `registerMethod` 的双重重载对称；`cmd` 必须非 0，否则抛 `std::invalid_argument`
- **重构** 组帧去重：新增私有 `buildNameRequest()` / `buildCmdRequest()`，各同步/异步/Future/Notify 接口的请求构造统一收敛
- **重构** `RpcClient` / `RpcServer` 的方法名与 CmdID 两张 handler 表合并为一张 `HandlerMap`（`chen/rpc/handler_map.h`，key 为 `std::variant<uint32_t, std::string>`，方法名 `"16"` 与 cmd `16` 不冲突），分派统一为一次 `find`；`RpcServer` 热重载的 `m_pendingCmdHandlers` 随之移除，`prepareDispatch` / `commitDispatch` 只需处理单张表
- **变更** 协议不变：`cmd=0` 按 body 方法名分派、`cmd!=0` body 直接为参数，线上帧格式与旧行为完全兼容
- **变更** `tests/test_rpc_hub.cc` 调用点迁移，更新 `chen/rpc/README.md`

## v1.5.1 (2026-09-22)

### 配置热加载 — inotify 事件驱动（新增）

- **新增** `chen/watcher/` 模块：`FileWatcher` 基于 Linux inotify，通过 `IOManager` 的 epoll 接入协程事件循环，递归监听配置目录
- **新增** `Config::LoadFromFile(filepath, force)` 单文件加载，`LoadFromConfDir()` 改为复用它
- **优化** 配置热加载从「每 2s 定时轮询全目录」改为「文件变更事件驱动」：`IN_CLOSE_WRITE` / `IN_MOVED_TO` 后立即重载对应文件，无轮询开销、无延迟
- **优化** 文件 mtime 比较改用纳秒精度（`st_mtim.tv_nsec`），修复同一秒内多次修改漏检
- **移除** `server.config_reload_interval_ms` 配置项；`housekeeping_interval_ms` 定时器只负责信号检测
- **变更** SIGHUP / `-s reload` 只重载 `.so` 模块，配置改由 inotify 自动重载
- **修复** `FileWatcher::stop()` 先 `cancelEvent` 再 `close`，归还 pending event 计数，避免 IOManager 停止阻塞
- **新增** `tests/test_file_watcher.cc`，覆盖原地修改 / 原子替换（rename）/ 递归子目录 / 非配置文件忽略 / 删除
- **文档** 新增 `chen/watcher/README.md` 使用指南，更新根 `README.md`、`chen/config/README.md`

### RPC — Future 异步调用

- **新增** `chen/rpc/rpc_future.h`：`RpcFuture<R>` 句柄，提供 `get()`（返回 `RpcResult<R>`，不抛异常）/ `getValue()`（失败抛异常）/ `ready()`（非阻塞查询）
- **新增** 8 个 future 接口，与回调式异步一一对应：`callFuture(WithTimeout)` / `callRoutedFuture(WithTimeout)` / `callByCmdFuture(WithTimeout)` / `callRoutedByCmdFuture(WithTimeout)`
- **优化** eager 发起、`get()` 挂起当前 fiber 等待结果（不阻塞线程），支持并发发起多个请求后按序取结果
- **文档** 更新 `chen/rpc/README.md`；`test_rpc_client` / `test_rpc_hub` 补充 future 用例

### Application

- **修复** 热重启时的无效模块加载：`-s reload/stop/quit` 与 `--help` 在 `ModuleMgr::init()` 前提前返回，执行 `-s` 命令不再加载 `.so` 模块

## v1.5.0 (2026-09-17)

### 模块热重载 / 优雅关闭 — 重构

- **变更** 模块生命周期 API：`onDrain()` → `onDeactivate()`，移除 `onGracefulUnload()`，新增 `onActivate()`（默认委托 `onServerReady()`）
- **重构** 热重载改为双缓冲 dispatch 原子切换：`TcpServer::prepareDispatch()` / `commitDispatch()` 取代 `clearRegistrations()`
  - `HttpServer` / `WSServer`：新增 `m_pendingDispatch`，`getServletDispatch()` 优先返回 pending
  - `RpcServer`：新增 `m_pendingHandlers` / `m_pendingCmdHandlers`
  - `GenericProtocolServer`：新增 `pendingHandlers_`
- **优化** 热重载流程：dlopen 新模块 → `onServerReady()` → `commitDispatch()` 原子切流量（无 404 窗口）→ 仅新模块 `onServerUp()` → 旧模块 `onDeactivate()` → `dlclose`，旧 `.so` 真正卸载（不再永久保留）
- **优化** 优雅关闭：先 `closeAllClients()` 关闭存量连接再 drain，随后取消 tick → `onDeactivate()` → `onUnload()`；进程退出从 `std::_Exit(0)` 改回 `std::exit(0)`
- **移除** `Socket::m_iom` 及 `setIOManager()` / `getIOManager()`，`cancelRead` / `cancelWrite` / `cancelAccept` / `cancelAll` 统一使用 `IOManager::GetThis()`
- **移除** `IOManager::cancelAllNoTrigger()`、`FdContext::last_fd_ctx`，hook `close()` 中不再调用 `FdCtx::setClose`
- **优化** `module.path` 提取为静态 `ConfigVar` 缓存，热重载时不再重复 `Lookup`
- **新增** EventBus 安全规则：listener 必须在 `.so` dlclose 前清理，统一在 `onServerReady()` 开头调用 `clearAll()`
- **新增** `tests/module_test/lifecycle_module` 生命周期测试模块，验证 `onActivate` / `onDeactivate` / `dlclose` 流程
- **文档** 更新 `docs/module-lifecycle.md`、`docs/module-development.md`、`chen/module/README.md`

### RPC — 异步调用

- **新增** `RpcStatus` 枚举（`OK` / `TIMEOUT` / `SEND_FAILED` / `CONNECTION_CLOSED` / `DECODE_ERROR`），仅表达本地传输层结果
- **新增** `RpcResult<R>` 与 `RpcResult<void>` 特化：`status`（传输层）、`code`（服务端业务码，0=成功）、`error`、`value` 及 `ok()`
- **新增** `RpcCallback<R>` 回调类型
- **新增** 8 个异步接口：`callAsync(WithTimeout)` / `callRoutedAsync(WithTimeout)` / `callByCmdAsync(WithTimeout)` / `callRoutedByCmdAsync(WithTimeout)`
- **优化** 异步回调被调度为独立协程执行，发起后立即返回，不阻塞调用方；异步路径不抛异常，错误统一经 `RpcResult` 表达
- **重构** `ResponseContext` 增加 `callback` / `timer` 字段；新增 `takePending()` / `completeRequest()` 统一超时、响应、断开三路完成，保证只完成一次
- **优化** 异步超时定时器在请求完成时取消，避免定时器堆积；新增 `MAX_PENDING_REQUESTS` 上限保护
- **修复** `recvLoop` 断开时持锁完成回调导致的死锁，改为锁外完成
- **新增** `test_rpc_client` / `test_rpc_hub` 异步调用用例

### 工具

- **新增** `EncryptorUtil::HMAC_SHA1`（原始二进制签名，提供 `std::string` 与 `void*` 两个重载）
- **新增** `StringUtil::Base32Encode` / `Base32Decode`（RFC 4648，大写字母 + `2-7` + `=` padding）

## v1.4.1 (2026-09-08)

### RPC 中心转发（Hub）— 新增模块

- **新增** `RpcHubRegistry` 服务注册表：支持 `peer_id`/`func_id`/`bind_id` 多维索引，连接断开自动注销
- **新增** `RpcServer` relay 模式：服务连接后通过 `@register` 注册，带路由字段的请求由 hub 转发到目标并中继回包
- **新增** 路由方式：`DIRECT`（按 peer_id）、`GROUPID`（按 func_id + group_id，支持固定/动态拓扑）、`BROADCAST`（全量 fan-out）、`BIND_ID`（按 func_id + bind_id）
- **新增** CmdID 模式 RPC 调用：`callByCmd`/`callByCmdWithTimeout`、`callRoutedByCmd`/`callRoutedByCmdWithTimeout`、`notifyRoutedByCmd`，body 直接为参数，无方法名字符串开销
- **新增** `RpcClient::registerMethod(name/func, cmd/func)` — 客户端侧本地方法注册，hub 转发 REQUEST 时按方法名/CmdID 分派
- **新增** `FunctionTraits` 提取为 `chen/rpc/function_traits.h`，支持 lambda 和成员函数
- **新增** `chen/util/endian.h` 大端序读写工具函数（`ReadBigEndianUint32`/`WriteBigEndianUint8` 等）
- **优化** `RpcConnection` 协议编解码：头部改用栈 buffer 定长解析，小包（≤4KB）header+body 一次 write，减少 `ByteArray` 分配
- **新增** `test_rpc_hub.cc` 单元测试

### SSL / HTTPS 修复

- **修复** `SSLSocket::init()` SSL_accept 阻塞问题：同步调用在非阻塞 socket 上无法完成握手 → 改为 fiber 友好式循环（`addEvent` + `YieldToHold` + `delEvent`），正确处理 `SSL_ERROR_WANT_READ`/`SSL_ERROR_WANT_WRITE`
- **新增** SSL 握手超时（30 秒）：`addConditionTimer` + `weak_ptr` 模式，防止 fiber 永久挂起
- **新增** `SSLSocket::recv()` MSG_PEEK 支持：`SSL_peek()` 实现不消费数据的预览读取，修复 `detectH2Preface` 导致 HTTP 请求体被截断的问题
- **修复** `loadCertificates()` 使用 `SSLv23_server_method()` 替代 `SSLv23_client_method()`，返回值判断从 `!= -1` 改为 `!= 1`（与 OpenSSL 文档一致）
- **优化** SSL 错误日志级别：`SSL_accept` 失败从 DEBUG 提升为 WARN，`SSL_ERROR_ZERO_RETURN` 使用 DEBUG
- **优化** `SSLSocket::accept()` 错误处理：EBADF（停服预期）降级为 DEBUG，EAGAIN 静默

### TcpServer

- **修复** `startAccept()` accept 返回 errno=0 时仍打 ERROR 日志：TCP accept 成功但 SSL init 失败时 errno 为 0，跳过避免误导性 "errno=0 errstr=Success" 日志
- **优化** `startAccept()` 静默 EAGAIN/EWOULDBLOCK，非阻塞 socket 上无连接是正常行为
- **优化** `TcpServer::toString()` 状态日志格式：新增 `io=` worker 显示、`ssl=` 标志、`listen=[addr:port,...]` 监听地址列表；空名/无 worker 显示 `-` 而非空白
- **新增** `WorkerName()` 辅助函数统一 IOManager 显示名格式

### 其他

- **修复** `Socket::accept()` EAGAIN 静默，非阻塞 socket 上无待处理连接时不再报 ERROR

## v1.4.0 (2026-09-01)

### 限流器 — 新增模块

- **新增** `chen/rate_limiter/` 模块：`RateLimiter` 纯令牌桶算法（`qps` 速率补充、`burst` 突发上限、`qps <= 0` 恒放行）
- **新增** `ConnLimiter` 连接准入控制器，组合令牌桶（速率）与并发计数（容量），提供 `tryAcquire`/`release` 及 `current`/`getRejectedCount` 统计
- **新增** `ConnLimiter::CreateFromArgs(args)` 从 `TcpServerConf::args` 解析 `accept_qps`/`accept_burst`/`max_conn`，未配置任何参数时返回 `nullptr`（不启用）
- **集成** `TcpServer`：`setConf` 时构建限流器，`startAccept` 中 accept 后准入校验，超限直接关闭连接并计数；连接关闭时 `release()` 归还名额
- **新增** `Application::getAllServers()` 获取所有类型 Server；`Module::statusString()` 返回各服务器状态摘要
- **新增** `chen/rate_limiter/README.md` 设计文档、`test_rate_limiter.cc` 单元测试

### 配置系统 — XML 支持

- **新增** XML 配置文件支持（tinyxml2）：`Config::LoadFromXml()` 将 XML 元素树转换为 YAML 节点后复用同一套加载流程，`LexicalCast` 与自定义类型无需改动
- **扩展** `LoadFromConfDir()` 递归加载目录下所有 `.yml` 与 `.xml`
- **映射规则**：无子元素节点 → 标量；同名子元素重复（≥2）或标签为保留标记 `item`/`entry`/`value` → 序列；否则 → map（标签名作 key，属性忽略）
- **新增** `test_config_xml.cc` 单元测试，覆盖标量/序列/map/嵌套 map/对象序列/单元素列表

### HTTP — 大文件上传 / 流式 body

- **新增** 流式请求体支持：`HttpSession::recvRequestHeader()`（只收 header，多读的 body 字节存入 `leftover`）、`readBodyInto()`（全量读入）、`readBodyStreaming()`（分块回调）、`drainBody()`（提前返回时排空兜底）、`sendResponseHeader()`（先发头再分块写 body）
- **新增** `Servlet::isStreamingBody()` 虚方法；`FunctionServlet`/`MethodServlet` 支持 `streamingBody` 标记，`addServlet`/`addHandler`/`setDefaultHandler` 增加相应参数
- **新增** `ServletDispatch::matchForRequest()` — 匹配请求对应 servlet 并抽取 path 参数，但不立即调用 handle
- **修复** `common.cmake` 中 `TEST` 标志仅在 Debug 构建启用，避免 Release 构建误编译测试

### 构建 / CI

- **新增** arm64 架构 SDK 包（`ubuntu-24.04-arm`），发布产物按架构区分 `chen-sdk-<version>-<arch>.zip`
- **新增** 独立 `release` job：打 tag 时聚合多架构产物创建 draft release
- **修复** `package_sdk.sh` 复制可执行文件名 `main` → `server`

## v1.3.6 (2026-08-25)

### ORM / QueryBuilder 增强

- **新增** `Dao::newQuery(alias)` 生成预配置表名的 `QueryBuilder`，支持表别名用于 JOIN 多表查询，无需硬编码表名
- **新增** `QueryBuilder::queryColumn<T>` 单列查询（`int32_t`/`int64_t`/`double`/`std::string`），`queryPairs<K,V>` 两列聚合查询，`queryScalarInt64/Double` 标量查询（`COUNT`/`SUM`/`AVG` 等）
- **新增** `IDB::findColumn(name)` 按列名查找列索引，及按列名取值重载 `getInt32/getInt64/getString/getTime(col)`
- **优化** `QueryByBuilder`/`QueryByBuilderPages` 支持自定义 `select()`：用户显式设置 SELECT（如 `prs.*`）时保留，否则自动覆盖为表全列，JOIN 场景映射正确

### 工具宏增强

- **重命名** `LICKLY/UNLICKLY` → `LIKELY/UNLIKELY`（修正拼写）
- **重命名** `ASSERT2` → `ASSERT_MSG`，新增 `ASSERT_RET`（断言失败直接 return）
- **新增** 终端颜色宏 `COLOR_RED`/`COLOR_GREEN`/`COLOR_BOLD_*`/`COLOR_BG_*` 等 ANSI 转义序列

### XML 转换器增强

- **新增** `xml_converter.hpp` 头文件，将 `xml_converter.cc` 拆分，增强 converter 的类型处理与错误信息输出

### 代码风格

- 全量代码格式化（clang-format），调整 `.claude/skills/cpp-code-style` 规范文档

## v1.3.5 (2026-07-13)

### UdpServer — 新增独立 UDP 服务器模块

- **新增** `chen/udp/` 模块，UDP 服务器与 `TcpServer` 独立平行，不继承关系（`UdpServer`、`UdpServerConf`、`UdpServerFactory`）
- `UdpServer` 基于 `recvfrom` 数据报循环，通过框架 hook 机制实现 fiber 友好的非阻塞 IO
- 子类重写 `handleRecv` 实现自定义协议，完成 request-response 或单向接收
- 配套 `chen/udp/README.md` 设计文档

### 分库分表路由

- **新增** `chen/db/shard.h/cc` — 分库分表路由框架
- `ShardKey` 分片键：支持 Int64 / String / Time 三种类型
- `IShardStrategy` 可插拔策略接口，内置 `HashShardStrategy`（取模）和 `DateShardStrategy`（日期）实现
- `ShardRouter` 统一路由入口，注册策略 + 数据库连接后按逻辑表名做分片路由

### 数据结构 — Dispatcher / EventBus

- **新增** `chen/ds/dispatcher.h/cc` — 通用分发器，支持消息类型注册和协程调度
- **新增** `chen/ds/event_bus.h/cc` — 事件总线，基于 Dispatcher 实现发布/订阅模式
- **新增** `chen/ds/README.md` 设计文档

### RPC 死锁修复

- **修复** RPC 客户端 `recvLoop` 断开连接时持有锁调用 `close()` 导致死锁。改为先释放锁再 `close()`

### 日志系统 — 新增 TRACE 级别

- **新增** `TRACE` 日志级别（比 DEBUG 更细粒度），`LogLevel` 枚举值从 `DEBUG=1` 改为 `TRACE=1/DEBUG=2/.../FATAL=6`
- **新增** `Logger::trace()` 方法
- **变更** 默认日志级别从 `DEBUG` 改为 `TRACE`
- **优化** `Config::Lookup` 已存在变量时从 INFO 降为 TRACE，消除高频无意义日志
- **优化** `Scheduler::run` idle fiber term 日志从 INFO 降为 TRACE

### 工具模块增强

- **新增** `EncryptorUtil` 加密工具：`AESEncrypt/AESDecrypt`、`RSAPrivateEncrypt/RSAPublicDecrypt`、`BASE64Encode/BASE64Decode`、`HexEncode/HexDecode`、`CRC32` 等
- **新增** `StringUtil`：`Split`、`Replace`、`Trim`、`UrlEncode/UrlDecode`、`ToUpper/ToLower`、`StartsWith/EndsWith` 等
- **新增** `TimeUtil`：`Time2Str`、`Str2Time`、`IsLeapYear`、`DaysInMonth`、`BeginOfDay/Month/Year`、`EndOfDay/Month/Year`、`TimeUtil::Age` 等

### ORM

- **优化** ORM 表生成：新增 `getListSQLColumns` 接口，`magic_enum` 字段映射增强
- **新增** `QueryBuilder`：`selectForUpdate`、`insertOrUpdate`（INSERT ... ON DUPLICATE KEY UPDATE）、`rawCondition`、子查询支持

### 其他

- **修复** CI 打包脚本 `package-sdk-ubuntu.yml` 路径问题
- **新增** `sync_sdk.sh` SDK 同步脚本
- **新增** 单元测试：`test_encryptor_util.cc`、`test_string_util.cc`、`test_time_util.cc`

## v1.3.4 (2026-06-28)

### RPC 框架重构

- **修复** RPC 服务端静默丢包：方法不存在或 body 反序列化失败时 `continue`，客户端挂到超时 → 改为返回 `code=400/404` 错误响应
- **修复** `m_seq` 线程安全：多协程并发 `call()` 时 `++m_seq` 不在锁保护下，可能导致 sequence 重复、响应互相覆盖 → 改为 `std::atomic<uint32_t>`
- **优化** 消除 `req->body` 重复 parse：handleClient 先反序列化拿到 method，handler lambda 内又解析一次 → handler 签名改为 `(ByteArray::ptr, uint32_t)`，一次 parse 搞定
- **移除** body 中的冗余 `sequence` 字段（Protocol 头部已有），精简 protobuf 定义
- **移除** protobuf RpcRequest/RpcResponse 中间层，body 直接编码为 `[method_vint][args_binary]`，省掉 protobuf 序列化/反序列化开销
- **新增** `MessageType` 枚举替代 `uint8_t type = 0/1/2`魔数
- **新增** `ProtocolHeader` packed 结构体，`BASE_LENGTH` 由 `sizeof(ProtocolHeader)` 自动推导
- **新增** `RpcClient::close()` 中调用 `m_sock->cancelAll()` 确保 recvLoop fiber 被唤醒，修复 close 后程序无法退出的问题
- **新增** 心跳丢失检测：连续 3 次无回包自动断开
- **新增** `FunctionTraits` 支持 lambda 和成员函数
- **新增** `Serializer::EncodeRequest/EncodeResponse/DecodeMethod/DeserializeResult` 等直接 body 编解码 API
- **新增** 序列化防护：`Serialization<T>` 默认 `write/read` 加 `static_assert`，未特化时编译报错
- **新增** `connect()` 前置 `close()` 防止重复调用泄漏旧连接
- **修复** `Protocol::Decode` 未被使用 → 改为 `recvProtocol` 直接构造，`Decode` 留作对称工具

### WebSocket 修复

- **修复** `WSSendMessage` 原地 XOR 数据：客户端发送时直接在调用者的 `WSFrameMessage` 上 mask，重发/广播会损坏数据 → 拷贝一份再 mask
- **修复** `rand()` 非线程安全 → 改为 `RandomUtil::RandUint(0, UINT32_MAX)`（thread_local mt19937_64）
- **修复** `WSServer::handleClient` 异常安全：`servlet->handle()` 抛异常时 `onClose()` 不执行 → 加 `try {} catch {}` 确保清理
- **修复** CLOSE 帧未处理：收到 opcode=8 时走到 `else` 分支继续读下一帧 → 读取 close body → 回 CLOSE 确认帧 → 关闭连接
- **修复** `Sec-WebSocket-Accept` 计算错误：`EncryptorUtil::SHA1` 返回 hex 字符串，`Base64Encode` 对 hex 做 base64，浏览器验证失败立即断开 → 加 `HexDecode` 还原为原始 20 字节再 base64
- **修复** `handleShake` 日志级别：验证失败路径使用 `INFO` → 改为 `WARN`

### 文件结构调整

- `chen/env.h/cc` → `chen/util/env.h/cc`（参数解析工具）
- `chen/worker.h/cc` → `chen/iomanager/worker.h/cc`（WorkerGroup 与 IOManager 同层）
- `chen/module.h/cc`、`chen/library.h/cc` → `chen/module/module.h/cc`、`chen/module/library.h/cc`
- `chen/mutex.h/cc` → `chen/util/mutex.h/cc`
- `chen/singleton.h` → `chen/util/singleton.h`

### 代码规范

- **全部 76 个头文件的 `#ifndef` 宏守卫替换为 `#pragma once`**
- **22 个缺少 `@file` 注释的头文件补全文件头注释**
- **标准化 include 结构**：全部 `.h/.cc` 文件按「C++ 标准库 → POSIX 系统头 → 第三方库 → 项目内头文件」四级分组排序
- **修复** `uri.rl:80` 中 `std::string(mark, fpc - mark)` 的 `-Wnonnull` 警告

### 文档

- 新增 `chen/README.md` 顶层模块索引，概述所有 24 个子模块
- 新增 `module/README.md`、`streams/README.md`、`util/README.md` 模块文档
- 重写 `rpc/README.md`（去掉已废弃的 protobuf 描述，补充完整使用示例）
- 更新 `bytearray/README.md`、`fiber/README.md`、`schedule/README.md`、`http/README.md`、`iomanager/README.md`、`socket/README.md`、`timer/README.md` — 补充代码示例
- 更新 `thread/README.md`、`fiber/README.md`、`hook/README.md`、`schedule/README.md`、`timer/README.md` — 增加使用引导警告
- `package_sdk.sh` — 打包时包含各模块 README.md

## v1.3.3 (2026-06-15)

### 优雅关闭修复

- **修复** `close()` hook 在错误 IOManager 上取消事件：WebSocket socket 的
  IO 事件注册在 io worker，但 `close()` 在 main 线程调用，`IOManager::GetThis()`
  返回 main IOManager → `cancelAll` 无操作 → io worker 的 `m_penddingEventCount`
  永远 > 0 → idle 循环卡死
- **新增** `FdCtx` 记录 fd 所属的 `IOManager*`，`close()` hook 优先使用
  `ctx->getIOManager()` 而非 `GetThis()`，确保从任意线程 close 都能找到正确
  的 IOManager
- **新增** `IOManager::cancelAllNoTrigger(fd)` — 清理 epoll 事件和计数器，
  不触发回调。`Socket::close()` 调用此方法，避免热重载时触发旧模块代码回调
  导致 heap-use-after-free
- **新增** `IOManager::idle()` 事件处理循环在 `epoll_ctl` 返回 `EBADF`/`ENOENT`
  时自动清理残留 `FdContext` 并递减 `m_penddingEventCount`，作为安全兜底
- **新增** `TcpServer` 连接追踪机制（`m_activeClients` + `closeAllClients()`），
  类似 nginx 的 `ngx_connection_t` 遍历。`startAccept` 自动注册/注销客户端连接
- **新增** `WorkerMgr::stop()` 调用 `cancelAllTimers()` 清理 `do_io` 条件超时器等
  框架内部残留定时器
- **修复** `Application::main()` 中 IOManager 和 `m_servers` 析构顺序导致的
  进程退出 crash
- **新增** `Fiber::CleanupThread()` — 工作线程退出前释放 `t_fiber` 和
  `t_threadFiber` thread_local 引用，修复 fiber 内存泄露

### 零停机热重载 — nginx 蓝绿部署模式

- **重构** `doHotReload()`: 新模块先加载 → 注册 handler 接手流量 → 旧模块排空
  连接 → 销毁。消除旧版 stop-the-world 中的请求 404 窗口和 WS 强制断开
- **新增** `Module::onDrain()` — 热重载排空阶段，关闭 WS、停定时器
- **新增** `Module::onGracefulUnload()` — 热重载完后释放非 dispatch 资源，
  默认委托 `onUnload()`
- **新增** `TcpServer::clearRegistrations()` 虚方法 — `HttpServer`/`WSServer` 清
  `ServletDispatch`，`RpcServer` 清 RPC handler，`GenericProtocolServer` 清
  Game handler。确保 dlclose 后无残留 `shared_ptr` 指向已卸载代码
- **重构** `ModuleMgr::reloadModule()` 为 load-only 语义（返回 `Module::ptr`，
  通过 `old_out` 输出旧模块），支持先加载后排空。错误路径自动恢复旧模块
- **修复** 热重载后 tick 定时器失效 — `doHotReload()` 在 `onServerUp` 后重新注册
  所有模块的 tick
- **优化** 无模块变更时跳过 dispatch 清空和 `onServerReady`，避免不必要的
  MySQL 重连和 servlet 重注册

### 新增 API

- `Module::onDrain()` — 热重载排空，关 WS / 停定时器
- `Module::onGracefulUnload()` — 热重载释放非 dispatch 资源
- `TcpServer::clearRegistrations()` — 清空 handler/servlet 注册
- `TcpServer::closeAllClients()` — 关闭所有追踪的客户端连接
- `ServletDispatch::clearServlets()` — 清空 servlet 但保留 NotFoundServlet
- `IOManager::cancelAllNoTrigger(fd)` — 清理 epoll 不触发回调
- `TimerManager::cancelAllTimers()` — 清空定时器集合（内部方法）

### 变更

- `ModuleMgr::reloadModule()` 返回类型 `bool` → `Module::ptr`，增加 `old_out` 参数
- 移除 `IOManager::cancelAllPendingEvents()` — 被连接追踪 + `closeAllClients` 替代
- `Socket` 增加 `m_iom` 字段，由 `TcpServer::startAccept` 设置
- `Socket::cancelRead/cancelWrite/cancelAll` 优先使用 `FdCtx` 记录的 IOManager
- `Application` 成员声明顺序调整，确保析构顺序正确

### 文档

- 新增 `docs/module-lifecycle.md` — 热重载和优雅关闭时序文档
- 新增 `docs/module-development.md` — Module 开发指南（方法继承决策）

## v1.3.2 (2026-06-15)

### fd 复用崩溃修复
- `Socket::close()` 调用 `FdMgr::del()` 清理 fd 上下文，防止 fd 复用时 accept 拿到旧 FdCtx
- `FdContext` 新增 `last_fd_ctx` 字段追踪关联的 FdCtx 指针
- `addEvent()` 冲突时对比 FdCtx 地址识别 fd 复用，自动重置残留的 FdContext 并修正 `m_penddingEventCount`
- `hook close()` 在 `t_hook_enable=false` 时也做 FdMgr/IOManager 清理
- `cancelEvent`/`delEvent`/`cancelAll` 对 `ENOENT`/`EBADF` 容错：fd 已不在 epoll 时清理残留内存状态而非报错返回，消除热重载后 WS 重连 ASSERT 崩溃和定时器回调反复报错

## v1.3.1 (2026-06-14)

### 热重载修复
- Tick 定时器改用 `weak_ptr<Module>`，修复热重载时定时器持有旧模块 `shared_ptr` 导致 `refcount=2` WARN，模块无法及时释放
- ASan 注入 TLS 导致 glibc 标记 `DF_1_NODELETE`，`dlclose` 返回 0 但实际不卸载。改为复制 `.so` 到临时唯一路径再 `dlopen`，彻底解决 ASan 下热重载不生效问题
- `ServletDispatch` 新增 `clear()` 方法，清空所有注册的 HTTP/WS servlet，`onUnload` 中可复用释放引用

### 数据库 / Redis 清理
- `FoxRedis::~FoxRedis()` 调用 `redisAsyncFree` 释放 `redisAsyncContext`，修复进程退出时 hiredis 内存泄漏
- `RedisManager` 新增 `freeAll()` 方法，遍历释放所有 Redis 连接
- `FoxThreadManager::stop()` 末尾 `m_threads.clear()`，触发 `~FoxThread()` 释放 pipe、event、event_base
- 优雅关闭 Phase 2 在 `FoxThreadMgr::stop()` 之前调用 `RedisMgr::freeAll()`，确保 `redisAsyncFree` 在 libevent 事件循环存活时安全执行

## v1.3.0 (2026-06-14)

### 模块热重载
- 热重载时调用 `onServerReady`/`onServerUp`，确保模块重新注册 RPC 方法和协议 handler
- 修复 `dlopen` 缓存问题：旧模块先 `dlclose` 再 `dlopen` 新模块，确保加载最新代码
- 旧模块 `onUnload` 前注销 RPC 方法，避免旧 `.so` 卸载后 lambda 内部函数指针悬垂导致 SEGV
- `RpcServer` 新增 `unregisterMethod` 方法

### 优雅关闭
- 重构为异步两阶段：Phase 1 停止 accept → drain 排空 → Phase 2 停 tick/卸载模块/停 Worker
- 移除 `usleep()` 阻塞调用，改用 IOManager timer 驱动，避免阻塞主调度线程
- `accept()` 返回 EBADF 在停服时降级为 DEBUG 日志（预期行为）
- 关闭时 skip `dlclose`，仅调 `onUnload` 做业务清理，避免 TLS 析构函数引用已卸载 `.so`
- 停 tick IOManager 优先于卸载模块，防止残留回调引用已卸载代码

### Fiber / Scheduler 稳定性
- `Fiber::~Fiber()` 析构时清空 `t_fiber`，避免日志框架通过 `GetFiberId()` 访问已释放协程
- `Scheduler::run()` while 循环退出后重置 `t_fiber` 为线程主协程，防止局部 idle fiber 析构时悬垂指针

### 构建与工具
- CMake 新增 `ENABLE_ASAN` 选项，支持 AddressSanitizer 内存错误检测
- 所有核心模块补充 README 文档
- 添加 Apache 2.0 LICENSE 文件

## v1.2.1 (2026-05-31)

- 新增 C++ 代码风格指南，统一项目编码规范 (#8)
- 实现 Rock 协议服务端，支持负载均衡与相关工具类 (#9)
- 重构数据库迁移逻辑，调整 include 顺序并改进 column 处理 (#10)
- 新增 FdCtx::setClose 方法，增强 hook 逻辑中的关闭处理 (#11)
- 新增加密哈希（MD5/SHA1/SHA256/SHA512）与 HMAC 函数 (#12)
- 新增 lexical_cast 对 bool 和 string 类型的特化转换支持 (#13)

## v1.2.0 (2026-05-24)

- 新增 HTTP/2 协议支持，包含连接管理与路由功能 (#5)
- 新增 SSE 服务端组件，完善服务端推送能力 (#4)
- 新增 Table 类的 SQLite3 和 MySQL 数据库迁移功能
- CMake 构建配置增加 MySQL、Redis 和 nghttp2 依赖项 (#6)
- 重构 SDK 打包流水线，修复三方依赖处理逻辑 (#7)

## v1.0.0 (2026-05-23)

- 首个 SDK 正式发布，支持 HTTP/2、SSE、WebSocket、RPC 协议
- 支持 MySQL、Redis、SQLite3 数据库
- 基于协程的异步 I/O 框架
