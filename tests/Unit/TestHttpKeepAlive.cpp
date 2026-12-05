/**
 * @file TestHttpKeepAlive.cpp
 * @brief HTTP keep-alive 判定的回归测试
 * @author Christins
 * @date 2026-12-05
 * @copyright GPL-3.0
 * @note 背景：HttpRequest 的构造默认 close=true，而 init() 只在客户端显式发送
 *       "Connection: keep-alive" 时才把它改成 false。于是所有不发该头的 HTTP/1.1
 *       客户端（wrk / curl / 浏览器）每个请求都被服务端断开重连：压测时 3.3k rps，
 *       而显式发 keep-alive 的 ab 是 25k+ rps。修复后按 RFC 7230 判定：
 *       HTTP/1.1 默认持久连接，HTTP/1.0 默认短连接，显式头优先。
 */
#include "../TestHarness.hpp"

#include "src/Http/Http.hpp"

#include <memory>

using chen::http::HttpRequest;

namespace {

/**
 * @brief 构造一个指定版本与 Connection 头的请求并执行 init()
 * @param version 0x10 / 0x11
 * @param connection Connection 头的值，空串表示不带该头
 */
HttpRequest::ptr MakeRequest(uint8_t version, const std::string& connection)
{
    HttpRequest::ptr req = std::make_shared<HttpRequest>(version, true);
    req->setVersion(version);
    if (!connection.empty()) {
        req->setHeader("connection", connection);
    }
    req->init();
    return req;
}

} // namespace

CHEN_TEST(http, http11_defaults_to_keep_alive)
{
    // HTTP/1.1 不发 Connection 头：默认持久连接（修复前这里是 true）
    CHEN_CHECK_EQ(MakeRequest(0x11, "")->isClose(), false);
}

CHEN_TEST(http, http10_defaults_to_close)
{
    CHEN_CHECK_EQ(MakeRequest(0x10, "")->isClose(), true);
}

CHEN_TEST(http, http11_explicit_close)
{
    CHEN_CHECK_EQ(MakeRequest(0x11, "close")->isClose(), true);
    CHEN_CHECK_EQ(MakeRequest(0x11, "Close")->isClose(), true);
}

CHEN_TEST(http, http10_explicit_keep_alive)
{
    // ab 走的就是这条路径，修复不能影响它
    CHEN_CHECK_EQ(MakeRequest(0x10, "Keep-Alive")->isClose(), false);
    CHEN_CHECK_EQ(MakeRequest(0x11, "keep-alive")->isClose(), false);
}

CHEN_TEST(http, upgrade_does_not_force_close)
{
    // WebSocket 握手：不应因为 Connection 是 Upgrade 就被打上 close
    CHEN_CHECK_EQ(MakeRequest(0x11, "Upgrade")->isClose(), false);
}

CHEN_TEST_MAIN()
