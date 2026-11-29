# Chen — 高性能 C++ 协程服务器框架

基于 C++20 协程（Boost.Context）构建的异步网络服务器框架，提供 Fiber 调度、I/O 多路复用（epoll）、模块热重载、RPC、HTTP/2、WebSocket、SSE、Game 协议等完整的服务器基础设施。

## 架构概览

```
┌──────────────────────────────────────────────────────────┐
│                     Application                          │
│  ┌───────────────┐  ┌──────────────┐  ┌───────────────┐  │
│  │ TcpServer     │  │  HttpServer  │  │  RpcServer    │  │
│  │ (game/generic)│  │  (HTTP/2/WS) │  │  (template)   │  │
│  └──────┬────────┘  └──────┬───────┘  └──────┬────────┘  │
│         │                  │                 │           │
│  ┌──────┴──────────────────┴─────────────────┴────────┐  │
│  │                 IOManager (epoll)                  │  │
│  │  ┌──────────┐  ┌──────────┐  ┌──────────────┐      │  │
│  │  │ accept   │  │   io     │  │   timer      │      │  │
│  │  │ worker   │  │  worker  │  │  (onTick)    │      │  │
│  │  └──────────┘  └──────────┘  └──────────────┘      │  │
│  └────────────────────────────────────────────────────┘  │
│  ┌────────────────────────────────────────────────────┐  │
│  │              Scheduler (Fiber)                     │  │
│  │  M:N 协程调度 — Fiber::swapIn/swapOut               │  │
│  └────────────────────────────────────────────────────┘  │
│  ┌────────────────────────────────────────────────────┐  │
│  │              Module Manager                        │  │
│  │     动态加载 .so → 热重载 → 优雅关闭                   │  │
│  └────────────────────────────────────────────────────┘  │
└──────────────────────────────────────────────────────────┘
```

进程职责是分开的：`ProcessSupervisor`（master）只创建并绑定监听 socket、fork 并监督
worker；`WorkerRuntime`（worker）持有 IOManager、加载模块、跑业务；`Application` 只剩
参数解析、daemon 化和对外门面（`getServer` / `getAllServers` / 服务发现）。

## 核心特性

### 协程与调度

- **M:N 协程模型**：基于 Boost.Context 的 `jump_fcontext` 实现用户态上下文切换
- **Fiber**：每个协程独立栈空间（默认 128KB），支持 `swapIn`/`swapOut`/`yield`
- **Scheduler**：协程调度器，支持多线程 worker，任务队列 + tickle 唤醒机制
- **IOManager**：epoll 驱动的 I/O 调度器，空闲时 `epoll_wait`，有任务时通过 pipe tickle 唤醒

### 模块系统

- **动态加载**：`.so` 共享库 `dlopen` 加载，进程退出时由内核回收地址空间
- **热重载（多进程）**：`kill -HUP` 或 `-s reload` 触发。master 持有监听端口，fork 新 worker 加载新模块并接管新连接；旧 worker
  停止 accept，等待在途 HTTP/1.1 / HTTP/2 请求完成（最长 `server.drain_timeout_ms`）后退出（无 404 窗口）
- **配置热加载**：inotify 监听配置目录，`.yml` / `.xml` 变更后立即重载对应文件并触发变更回调（见 [
  `src/Watcher/README.md`](src/Watcher/README.md)）
- **生命周期回调**：
  ```
  启动:    onLoad → onServerReady → onServerUp → [onTick 周期]
  重载:    新 worker onLoad → onServerReady → onServerUp
           旧 worker onDeactivate → onUnload → 进程退出
  关机:    onDeactivate → onUnload
  ```
- **优雅关闭**：停止 accept → 关闭空闲连接、等待在途请求 → 超时强制关闭 → 停 tick → `onDeactivate` → `onUnload` → 停 Worker → 清 pid

### 网络协议支持

| 协议      | 说明                                                                                             |
|-----------|--------------------------------------------------------------------------------------------------|
| TCP       | 通用 TCP 服务器，自定义协议支持                                                                  |
| UDP       | 独立 UDP 服务器，`recvfrom` 数据报循环                                                           |
| Rock      | 私有二进制协议（magic + version + flag + length），`type: rock` 启动，模块通过 `RockModule` 扩展 |
| HTTP/1.1  | HTTP 请求解析、路由、中间件                                                                      |
| HTTP/2    | 基于 nghttp2 的 HTTP/2 服务器                                                                    |
| WebSocket | WS 协议升级与帧处理                                                                              |
| SSE       | Server-Sent Events 流式推送                                                                      |
| RPC       | 模板驱动的 RPC 框架，自动序列化/反序列化，无需 IDL；支持同步与回调式异步调用                     |
| Game      | 自定义二进制游戏协议（magic + cmd + seq + len）                                                  |

### 定时器

- **Timer**：基于时间堆的定时器，支持一次性/循环定时器、条件定时器
- **精度**：毫秒级，自动检测系统时间回拨
- **Tick**：模块可声明 `getTickIntervalMs()`，框架按周期调用 `onTick()`；定时器挂在主
  IOManager 上，与 IO/业务协程同线程，因此 `onTick()` 里不要做阻塞操作

### 数据库

- **ORM**：自研轻量 ORM，支持 SQLite/MySQL/PostgreSQL，参数化查询
- **Redis**：基于 hiredis 的异步 Redis 客户端
- **FoxThread**：独立数据库线程，避免阻塞 I/O（懒启动）

数据库/缓存的接入与生命周期由业务 module 决定，配置与用法见
[`docs/db-configuration.md`](docs/db-configuration.md)。

## 构建

### 依赖

- C++20 编译器（GCC 13+ / Clang 17+）
- CMake 3.22+
- Boost.Context
- OpenSSL
- Protobuf
- nghttp2
- yaml-cpp
- jsoncpp
- SQLite3 / MySQL / PostgreSQL（libpq）
- hiredis
- Ragel（HTTP 解析器生成）

### 编译

```bash
cmake -B build
cmake --build build -j$(nproc)

# 开启 AddressSanitizer
cmake -B build -DENABLE_ASAN=ON
cmake --build build -j$(nproc)
```

### 测试

Debug 构建默认启用测试（`CHEN_BUILD_TESTS`）：

```bash
make test                                        # 增量构建 + 单测 + 冒烟（ctest -L "unit|smoke"）
ctest --test-dir build -L unit --output-on-failure
```

测试代码在 `tests/Unit/`，约定与断言见 [`docs/testing.md`](docs/testing.md)。

### 依赖管理

第三方依赖通过 `dependencies.json` 声明、`deps.py` 管理。`cmake/dependencies.cmake` 从仓库内 `deps/`（`include` + `lib` 静态库）查找，因此只需一份**预编译 deps 包**即可构建，无需重复编译三方库。

**生产（维护者，本地 Linux，只需在有更新时执行）**

```bash
./deps.py build      # 下载 3rdparty.zip 源码 → 编译静态库到 deps/ → 打包 deps-<arch>.zip
./deps.py package    # 用现有 deps/ 重新打包 deps-<arch>.zip（不编译）
./deps.py publish    # 上传 deps-<arch>.zip 到源码所在的 release（v1.0.0）
./deps.py release    # build + publish
```

> 需分别产出 `deps-amd64.zip` 与 `deps-arm64.zip`（在对应架构机器上各跑一次）。上传需安装 GitHub CLI（`gh`）。

**消费（CI / 其他机器）**

```bash
./deps.py sync       # 下载 deps-<arch>.zip → 解压到 deps/（不编译）
make sdk
```

**其它**

```bash
./deps.py current            # 查看当前 deps/ 状态
./deps.py list               # 列出远端 release 与资产
./deps.py clean              # 清理 deps/、3rdparty/、缓存与产物
```

| 文件 | 说明 |
|------|------|
| `dependencies.json` | 依赖声明：源码包、预编译包、各库编译 recipe（入库） |
| `dependencies.local.json` | 本地临时覆盖（不入库） |
| `3rdparty/` | 源码解压目录（生产时用，不入库） |
| `deps/` | 编译/解压产物，供 cmake 使用（不入库） |
| `deps-<arch>.zip` | 预编译依赖包（生产产物） |

**部署说明**

`libchen.so` 由 chen 构建时用 `deps/` 里的静态库（`yaml-cpp` / `tinyxml2` / `jsoncpp` / `hiredis-vip` / `protobuf`
）静态链接，因此部署时无需安装这几个库，只需系统依赖：`libsqlite3`、`libevent`、`libmysqlclient`、`libpq`、`libnghttp2`、
`libboost-context`、`openssl`。三方符号随 `libchen.so`（共享库、全局作用域）导出，下游 `dlopen` 的模块可直接解析。可用
`objdump -p libchen.so | grep NEEDED` 核对。

`lib/` 下的 `libchen.so` 是 SONAME 符号链接链（`libchen.so` → `libchen.so.1` → `libchen.so.1.6.0`）：
模块的 `DT_NEEDED` 记录的是 SONAME，所以 minor 升级不需要重编模块，部署时三个文件要一起分发。
破坏 ABI 时会把 SONAME 提升到 `libchen.so.2`，届时所有模块需要用新库重编，详见
[docs/module-lifecycle.md](docs/module-lifecycle.md)。

> 三方依赖**不随 SDK 分发**。下游工程在自己的 `dependencies.json` 中声明 `deps-<arch>.zip` 并下载到本地 `deps/`（用于编译其模块/程序）。

### 目录结构

```
chen/
├── src/                    # 核心库
│   ├── Fiber/              # 协程
│   ├── Schedule/           # 调度器
│   ├── IOManager/          # I/O 管理器
│   ├── Timer/              # 定时器
│   ├── Tcp/                # TCP 服务器
│   ├── Udp/                # UDP 服务器
│   ├── Http/               # HTTP/HTTP2/WS/SSE
│   ├── Rpc/                # RPC 框架（同步 + 异步）
│   ├── Game/               # 游戏协议服务器
│   ├── Rock/               # Rock 二进制协议
│   ├── Socket/             # Socket 封装
│   ├── Module/             # 模块系统 + 动态库加载
│   ├── RateLimiter/       # 连接限流器
│   ├── Ds/                 # Dispatcher / EventBus / 缓存
│   ├── Streams/            # 流抽象 + 负载均衡
│   ├── Application.*       # 进程引导 + 对外门面（init/run/sendSignal）
│   ├── ProcessSupervisor.* # master：fork/监督 worker、热重载、停机
│   ├── WorkerRuntime.*     # worker：调度器、模块生命周期、优雅关闭
│   ├── ServerRegistry.*    # TcpServer 的创建/绑定/查找
│   ├── Log/                # 日志系统
│   ├── Config/             # 配置系统 (YAML/XML)
│   ├── DB/                 # 数据库 (Redis/MySQL/SQLite)
│   ├── Orm/                # ORM 与 QueryBuilder
│   ├── Util/               # 工具 (字符串/时间/加密/环境)
│   ├── ByteArray/          # 字节流
│   ├── Hook/               # 系统调用 Hook
│   └── Thread/             # 线程封装
├── tests/                  # 测试与示例模块
│   ├── Game/               # 游戏模块示例
│   └── ModuleTest/        # 生命周期测试模块
├── servers/                # 主程序入口
├── template/               # 模块模板
└── cmake/                  # CMake 工具函数
```

## 使用方法

### 启动服务

```bash
# 前台运行
bin/server -s -c /path/to/conf

# 后台守护进程
bin/server -d -c /path/to/conf
```

### 版本号

```bash
bin/server -v            # 输出版本号
bin/server --version     # 同上
```

### 信号命令

```bash
bin/server -s reload    # 热重载 .so 模块（SIGHUP）；配置变更由 inotify 自动加载
bin/server -s stop      # 优雅关闭（SIGTERM）
bin/server -s quit      # 优雅关闭（SIGTERM）
```

### 手动发信号

```bash
kill -HUP  $(cat blog.pid)   # 热重载 .so 模块
kill -TERM $(cat blog.pid)   # 优雅关闭
```

## 配置

配置是一个目录，其中所有 `.yml` / `.xml` 文件都会被加载（XML 元素树会被转换为 YAML 节点后复用同一套加载流程）。

```yaml
# system.yml 示例
server:
  drain_timeout_ms: 10000
  housekeeping_interval_ms: 500

module:
  path: module

fiber:
  stack_size: 131072
```

| 配置键                            | 默认值 | 说明                                               |
|-----------------------------------|--------|----------------------------------------------------|
| `server.drain_timeout_ms`         | 10000  | 停止 accept 后等待在途请求完成的超时，超时强制关闭 |
| `server.housekeeping_interval_ms` | 500    | housekeeping 轮询间隔（仅信号检测）                |
| `fiber.stack_size`                | 131072 | 协程栈大小（字节）                                 |
| `module.path`                     | module | 模块 .so 搜索路径                                  |

配置文件变更由 inotify 事件驱动自动重载（改完即生效，无轮询延迟），业务模块如何声明配置项
并响应变更见 [`src/Watcher/README.md`](src/Watcher/README.md)。

Redis / MySQL / SQLite3 / PostgreSQL 的配置字段与业务侧用法见
[`docs/db-configuration.md`](docs/db-configuration.md)。

## 编写模块

### 最小模块示例

```cpp
#include <Chen/Module/Module.hpp>
#include <Chen/Log/Log.hpp>

class MyModule : public chen::Module {
public:
    MyModule() : Module("my_module", "1.0.0", "my_module") {}

    bool onLoad() override {
        INFO(logger) << "MyModule loaded";
        return true;
    }

    bool onUnload() override {
        INFO(logger) << "MyModule unloaded";
        return true;
    }

    bool onServerReady() override {
        // 服务器准备就绪，可在此注册 handler
        return true;
    }

    bool onServerUp() override {
        // 服务器启动完成
        return true;
    }

    bool onDeactivate() override {
        // worker drain（热重载/关机）：flush 脏数据，tick 定时器已由框架取消
        return true;
    }
};

extern "C" {
chen::Module* CreateModule() {
    return new MyModule();
}
void DestroyModule(chen::Module* m) {
    delete m;
}
}
```

编译为 `.so`，放入 `bin/module/` 目录，启动时自动加载。

## 致谢

sylar

## License

GNU General Public License v3.0. See [LICENSE](LICENSE).
