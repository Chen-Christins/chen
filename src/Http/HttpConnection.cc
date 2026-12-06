#include "HttpConnection.hpp"

#include <sstream>

#include "../Config/Config.hpp"
#include "../Log/Log.hpp"
#include "../Streams/ZlibStream.hpp"
#include "../Util/TimeUtil.hpp"
#include "HttpParser.hpp"

namespace chen::http {

static Logger::ptr logger = LOG_NAME("system");

/// https 客户端是否校验服务端证书（证书链 + 主机名）
static ConfigVar<bool>::ptr g_clientSslVerify = Config::Lookup<bool>("http.client.ssl_verify", true, "https 客户端是否校验服务端证书（含主机名）");

namespace {

/**
 * @brief 解析完成的响应做一次收尾（补全 connection 状态）
 */
HttpResponse::ptr finishResponse(HttpResponse::ptr rsp)
{
    if (rsp) {
        rsp->init();
    }
    return rsp;
}

} // namespace

HttpResult::HttpResult(int _result, HttpResponse::ptr _response, const std::string& _error)
    : result(_result)
    , response(_response)
    , error(_error)
{
}

std::string HttpResult::toString() const
{
    std::stringstream ss;
    ss << "[HttpResult result=" << result << " error=" << error << " response=" << (response ? response->toString() : "nullptr") << "]";
    return ss.str();
}

HttpResult::ptr HttpConnection::DoGet(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoGet(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoGet(Uri::ptr uri, uint64_t timeout_ms, const std::map<std::string, std::string>& headers, const std::string& body)
{
    return DoRequest(HttpMethod::GET, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPost(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoPost(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPost(Uri::ptr uri, uint64_t timeout_ms, const std::map<std::string, std::string>& headers, const std::string& body)
{
    return DoRequest(HttpMethod::POST, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPut(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoPut(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPut(Uri::ptr uri, uint64_t timeout_ms, const std::map<std::string, std::string>& headers, const std::string& body)
{
    return DoRequest(HttpMethod::PUT, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPatch(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoPatch(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoPatch(Uri::ptr uri, uint64_t timeout_ms, const std::map<std::string, std::string>& headers, const std::string& body)
{
    return DoRequest(HttpMethod::PATCH, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoDelete(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoDelete(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoDelete(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return DoRequest(HttpMethod::DELETE, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoHead(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoHead(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoHead(Uri::ptr uri, uint64_t timeout_ms, const std::map<std::string, std::string>& headers, const std::string& body)
{
    return DoRequest(HttpMethod::HEAD, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoOptions(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoOptions(uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoOptions(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return DoRequest(HttpMethod::OPTIONS, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoRequest(
    HttpMethod method,
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoRequest(method, uri, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnection::DoRequest(
    HttpMethod method,
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    HttpRequest::ptr req = BuildRequest(method, uri, headers, body, true);
    return DoRequest(req, uri, timeout_ms);
}

HttpRequest::ptr HttpConnection::BuildRequest(
    HttpMethod method,
    Uri::ptr uri,
    const std::map<std::string, std::string>& headers,
    const std::string& body,
    bool close)
{
    HttpRequest::ptr req = std::make_shared<HttpRequest>();
    req->setPath(uri->getPath());
    req->setQuery(uri->getQuery());
    req->setFragment(uri->getFragment());
    req->setMethod(method);
    req->setClose(close);

    bool has_host = false;
    for (auto& i : headers) {
        if (strcasecmp(i.first.c_str(), "connection") == 0) {
            if (strcasecmp(i.second.c_str(), "keep-alive") == 0) {
                req->setClose(false);
            }
            continue;
        }

        if (!has_host && strcasecmp(i.first.c_str(), "host") == 0) {
            has_host = !i.second.empty();
        }

        req->setHeader(i.first, i.second);
    }
    if (!has_host) {
        req->setHeader("Host", uri->getHost());
    }
    req->setBody(body);
    return req;
}

HttpResult::ptr HttpConnection::DoRequest(HttpRequest::ptr req, Uri::ptr uri, uint64_t timeout_ms)
{
    Address::ptr addr = uri->createAddress();
    if (!addr) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_HOST, nullptr, "invalid host: " + uri->getHost());
    }
    Socket::ptr sock;
    if (uri->getScheme() == "https") {
        SSLSocket::ptr ssl_sock = SSLSocket::CreateTCP(addr);
        if (ssl_sock) {
            // 虚拟主机 / CDN 需要 SNI，同时用 host 校验服务端证书
            ssl_sock->setServerName(uri->getHost());
            ssl_sock->setVerifyPeer(g_clientSslVerify->getValue());
        }
        sock = ssl_sock;
    } else {
        sock = Socket::CreateTCP(addr);
    }
    if (!sock) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::CREATE_SOCKET_ERROR, nullptr,
            "create socket fail: " + addr->toString() + " errno=" + std::to_string(errno) + " errstr=" + std::string(strerror(errno)));
    }
    if (!sock->connect(addr)) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::CONNECT_FAIL, nullptr, "connect fail: " + addr->toString());
    }
    sock->setRecvTimeout(timeout_ms);
    HttpConnection::ptr conn = std::make_shared<HttpConnection>(sock);
    int rt = conn->sendRequest(req);
    if (rt == 0) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::SEND_CLOSE_BY_PEER, nullptr, "send request closed by peer: " + addr->toString());
    }
    if (rt < 0) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::SEND_SOCKET_ERROR, nullptr,
            "send request socket error errno=" + std::to_string(errno) + " errstr=" + std::string(strerror(errno)));
    }
    auto rsp = conn->recvResponse();
    if (!rsp) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::TIMEOUT, nullptr, "recv response timeout: " + addr->toString() + " timeout_ms:" + std::to_string(timeout_ms));
    }
    return std::make_shared<HttpResult>((int)HttpResult::Error::OK, rsp, "ok");
}

HttpResult::ptr HttpConnection::DoRequestStreaming(
    HttpMethod method,
    const std::string& url,
    uint64_t timeout_ms,
    HttpStreamCallback callback,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    Uri::ptr uri = Uri::Create(url);
    if (!uri) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_URL, nullptr, "invalid url: " + url);
    }
    return DoRequestStreaming(method, uri, timeout_ms, callback, headers, body);
}

HttpResult::ptr HttpConnection::DoRequestStreaming(
    HttpMethod method,
    Uri::ptr uri,
    uint64_t timeout_ms,
    HttpStreamCallback callback,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    HttpRequest::ptr req = std::make_shared<HttpRequest>();
    req->setPath(uri->getPath());
    req->setQuery(uri->getQuery());
    req->setFragment(uri->getFragment());
    req->setMethod(method);
    bool has_host = false;
    for (auto& i : headers) {
        if (strcasecmp(i.first.c_str(), "connection") == 0) {
            if (strcasecmp(i.second.c_str(), "keep-alive") == 0) {
                req->setClose(false);
            }
            continue;
        }

        if (!has_host && strcasecmp(i.first.c_str(), "host") == 0) {
            has_host = !i.second.empty();
        }

        req->setHeader(i.first, i.second);
    }
    if (!has_host) {
        req->setHeader("Host", uri->getHost());
    }
    req->setBody(body);
    return DoRequestStreaming(req, uri, timeout_ms, callback);
}

HttpResult::ptr HttpConnection::DoRequestStreaming(HttpRequest::ptr req, Uri::ptr uri, uint64_t timeout_ms, HttpStreamCallback callback)
{
    Address::ptr addr = uri->createAddress();
    if (!addr) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::INVALID_HOST, nullptr, "invalid host: " + uri->getHost());
    }
    Socket::ptr sock;
    if (uri->getScheme() == "https") {
        SSLSocket::ptr ssl_sock = SSLSocket::CreateTCP(addr);
        if (ssl_sock) {
            // 虚拟主机 / CDN 需要 SNI，同时用 host 校验服务端证书
            ssl_sock->setServerName(uri->getHost());
            ssl_sock->setVerifyPeer(g_clientSslVerify->getValue());
        }
        sock = ssl_sock;
    } else {
        sock = Socket::CreateTCP(addr);
    }
    if (!sock) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::CREATE_SOCKET_ERROR, nullptr,
            "create socket fail: " + addr->toString() + " errno=" + std::to_string(errno) + " errstr=" + std::string(strerror(errno)));
    }
    if (!sock->connect(addr)) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::CONNECT_FAIL, nullptr, "connect fail: " + addr->toString());
    }
    sock->setRecvTimeout(timeout_ms);
    HttpConnection::ptr conn = std::make_shared<HttpConnection>(sock);
    int rt = conn->sendRequest(req);
    if (rt == 0) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::SEND_CLOSE_BY_PEER, nullptr, "send request closed by peer: " + addr->toString());
    }
    if (rt < 0) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::SEND_SOCKET_ERROR, nullptr,
            "send request socket error errno=" + std::to_string(errno) + " errstr=" + std::string(strerror(errno)));
    }
    auto rsp = conn->recvResponseStreaming(callback);
    if (!rsp) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::TIMEOUT, nullptr, "recv response timeout: " + addr->toString() + " timeout_ms:" + std::to_string(timeout_ms));
    }
    return std::make_shared<HttpResult>((int)HttpResult::Error::OK, rsp, "ok");
}

HttpConnection::HttpConnection(Socket::ptr sock, bool owner)
    : SocketStream(sock, owner)
{
    create_time_ = TimeUtil::GetCurrentMs();
}

HttpConnection::~HttpConnection()
{
    DEBUG(logger) << "HttpConnection::~HttpConnection";
}

HttpResponse::ptr HttpConnection::recvResponse()
{
    HttpResponseParser::ptr parser(new HttpResponseParser);
    uint64_t buff_size = HttpRequestParser::GetHttpRequestBufferSize();

    std::shared_ptr<char> buffer(new char[buff_size + 1], [](char* ptr) {
        delete[] ptr;
    });
    char* data = buffer.get();
    int offset = 0;
    do {
        int len = read(data + offset, buff_size - offset);
        if (len <= 0) {
            close();
            return nullptr;
        }
        len += offset;
        data[len] = '\0';
        size_t nparse = parser->execute(data, len, false);
        if (parser->hasError()) {
            close();
            return nullptr;
        }
        offset = len - nparse;
        if (offset == (int)buff_size) {
            close();
            return nullptr;
        }
        if (parser->isFinished()) {
            break;
        }
    } while (true);
    auto& client_parser = parser->getParser();
    std::string body;
    if (client_parser.chunked) {
        int len = offset;
        do {
            bool begin = true;
            do {
                if (!begin || len == 0) {
                    int rt = read(data + len, buff_size - len);
                    if (rt <= 0) {
                        close();
                        return nullptr;
                    }
                    len += rt;
                }
                data[len] = '\0';
                size_t nparse = parser->execute(data, len, true);
                if (parser->hasError()) {
                    close();
                    return nullptr;
                }
                len -= nparse;
                if (len == (int)buff_size) {
                    close();
                    return nullptr;
                }
                begin = false;
            } while (!parser->isFinished());

            DEBUG(logger) << "content_len=" << client_parser.content_len;
            if (client_parser.content_len + 2 <= len) {
                body.append(data, client_parser.content_len);
                memmove(data, data + client_parser.content_len + 2, len - client_parser.content_len - 2);
                len -= client_parser.content_len + 2;
            } else {
                body.append(data, len);
                int left = client_parser.content_len - len + 2;
                while (left > 0) {
                    int rt = read(data, left > (int)buff_size ? (int)buff_size : left);
                    if (rt <= 0) {
                        close();
                        return nullptr;
                    }
                    body.append(data, rt);
                    left -= rt;
                }
                body.resize(body.size() - 2);
                len = 0;
            }
        } while (!client_parser.chunks_done);
    } else {
        int64_t length = parser->getContentLength();
        if (length > 0) {
            body.resize(length);

            int len = 0;
            if (length >= offset) {
                memcpy(&body[0], data, offset);
                len = offset;
            } else {
                memcpy(&body[0], data, length);
                len = length;
            }
            length -= offset;
            if (length > 0) {
                if (readFixSize(&body[len], length) <= 0) {
                    close();
                    return nullptr;
                }
            }
        }
    }
    if (!body.empty()) {
        auto content_encoding = parser->getData()->getHeader("content-encoding");
        DEBUG(logger) << "content_encoding: " << content_encoding << " size=" << body.size();
        if (strcasecmp(content_encoding.c_str(), "gzip") == 0) {
            auto zs = ZlibStream::CreateGzip(false);
            zs->write(body.c_str(), body.size());
            zs->flush();
            zs->getResult().swap(body);
        } else if (strcasecmp(content_encoding.c_str(), "deflate") == 0) {
            auto zs = ZlibStream::CreateDeflate(false);
            zs->write(body.c_str(), body.size());
            zs->flush();
            zs->getResult().swap(body);
        }
        parser->getData()->setBody(body);
    }
    return finishResponse(parser->getData());
}

HttpResponse::ptr HttpConnection::recvResponseStreaming(HttpStreamCallback callback)
{
    HttpResponseParser::ptr parser(new HttpResponseParser);
    uint64_t buff_size = HttpRequestParser::GetHttpRequestBufferSize();

    std::shared_ptr<char> buffer(new char[buff_size + 1], [](char* ptr) {
        delete[] ptr;
    });
    char* data = buffer.get();
    int offset = 0;
    do {
        int len = read(data + offset, buff_size - offset);
        if (len <= 0) {
            close();
            return nullptr;
        }
        len += offset;
        data[len] = '\0';
        size_t nparse = parser->execute(data, len, false);
        if (parser->hasError()) {
            close();
            return nullptr;
        }
        offset = len - nparse;
        if (offset == (int)buff_size) {
            close();
            return nullptr;
        }
        if (parser->isFinished()) {
            break;
        }
    } while (true);
    auto& client_parser = parser->getParser();

    if (client_parser.chunked) {
        int len = offset;
        do {
            bool begin = true;
            do {
                if (!begin || len == 0) {
                    int rt = read(data + len, buff_size - len);
                    if (rt <= 0) {
                        close();
                        return nullptr;
                    }
                    len += rt;
                }
                data[len] = '\0';
                size_t nparse = parser->execute(data, len, true);
                if (parser->hasError()) {
                    close();
                    return nullptr;
                }
                len -= nparse;
                if (len == (int)buff_size) {
                    close();
                    return nullptr;
                }
                begin = false;
            } while (!parser->isFinished());

            if (client_parser.chunks_done) {
                break;
            }

            DEBUG(logger) << "streaming content_len=" << client_parser.content_len;

            // Stream chunk data to callback
            int chunk_data_len = client_parser.content_len;
            int total_needed = chunk_data_len + 2; // data + trailing \r\n

            // Use leftover data in buffer first
            int use_from_buf = std::min(len, total_needed);
            int data_from_buf = std::min(use_from_buf, chunk_data_len);
            if (data_from_buf > 0 && callback) {
                if (!callback(data, data_from_buf)) {
                    return finishResponse(parser->getData());
                }
            }
            chunk_data_len -= data_from_buf;
            total_needed -= use_from_buf;
            // Preserve extra bytes in buffer (next chunk header, etc.)
            if (len > use_from_buf) {
                memmove(data, data + use_from_buf, len - use_from_buf);
                len -= use_from_buf;
            } else {
                len = 0;
            }

            // Read remaining chunk data + \r\n
            while (total_needed > 0) {
                int to_read = std::min(total_needed, (int)buff_size);
                int rt = read(data, to_read);
                if (rt <= 0) {
                    close();
                    return nullptr;
                }
                int data_bytes = std::min(rt, chunk_data_len);
                if (data_bytes > 0 && callback) {
                    if (!callback(data, data_bytes)) {
                        return finishResponse(parser->getData());
                    }
                }
                chunk_data_len -= data_bytes;
                total_needed -= rt;
            }
        } while (!client_parser.chunks_done);
    } else {
        int64_t length = parser->getContentLength();
        if (length > 0) {
            if (length >= offset) {
                if (offset > 0 && callback) {
                    if (!callback(data, offset)) {
                        return finishResponse(parser->getData());
                    }
                }
            } else {
                if (callback && !callback(data, length)) {
                    return finishResponse(parser->getData());
                }
            }
            length -= offset;
            if (length > 0) {
                while (length > 0) {
                    int to_read = std::min(length, (int64_t)buff_size);
                    int rt = read(data, to_read);
                    if (rt <= 0) {
                        close();
                        return nullptr;
                    }
                    if (callback && !callback(data, rt)) {
                        return finishResponse(parser->getData());
                    }
                    length -= rt;
                }
            }
        }
    }

    return finishResponse(parser->getData());
}

int HttpConnection::sendRequest(HttpRequest::ptr req)
{
    std::stringstream ss;
    ss << *req;
    std::string data = ss.str();
    return writeFixSize(data.c_str(), data.size());
}

HttpConnectionPool::HttpConnectionPool(const HttpConnectionPoolConf& conf)
    : HttpConnectionPool(conf.host,
          conf.vhost,
          conf.port,
          conf.max_size,
          conf.max_alive_time,
          conf.max_request,
          conf.ssl)
{
}

HttpConnectionPool::HttpConnectionPool(
    const std::string& host,
    const std::string& vhost,
    int32_t port,
    uint32_t max_size,
    uint32_t max_alive_time,
    uint32_t max_request,
    bool ssl)
    : host_(host)
    , vhost_(vhost)
    , port_(port)
    , max_size_(max_size)
    , max_alive_time_(max_alive_time)
    , max_request_(max_request)
    , ssl_(ssl)
{
}

HttpConnectionPool::~HttpConnectionPool()
{
    std::lock_guard lock(mutex_);
    for (auto conn : conns_) {
        delete conn;
    }
    conns_.clear();
    total_ = 0;
}

HttpConnection::ptr HttpConnectionPool::getConnection()
{
    uint64_t now_ms = TimeUtil::GetCurrentMs();
    std::vector<HttpConnection*> invalid_conns;
    HttpConnection* ptr = nullptr;
    std::unique_lock lock(mutex_);
    while (!conns_.empty()) {
        auto conn = *conns_.begin();
        conns_.pop_front();
        if (!conn->isConnected()) {
            invalid_conns.push_back(conn);
            continue;
        }
        if ((conn->create_time_ + max_alive_time_) <= now_ms) {
            invalid_conns.push_back(conn);
            continue;
        }
        ptr = conn;
        break;
    }
    lock.unlock();
    for (auto i : invalid_conns) {
        delete i;
    }
    total_ -= invalid_conns.size();

    if (!ptr) {
        IPAddress::ptr addr = Address::LookupAnyIPAddress(host_);
        if (!addr) {
            ERROR(logger) << "get addr fail: " << host_;
            return nullptr;
        }
        addr->setPort(port_);
        Socket::ptr sock;
        if (ssl_) {
            SSLSocket::ptr ssl_sock = SSLSocket::CreateTCP(addr);
            if (ssl_sock) {
                // 虚拟主机需要 SNI，同时用 host 校验服务端证书
                ssl_sock->setServerName(vhost_.empty() ? host_ : vhost_);
                ssl_sock->setVerifyPeer(g_clientSslVerify->getValue());
            }
            sock = ssl_sock;
        } else {
            sock = Socket::CreateTCP(addr);
        }
        if (!sock) {
            ERROR(logger) << "create sock fail: " << *addr;
            return nullptr;
        }
        if (!sock->connect(addr)) {
            ERROR(logger) << "sock connect fail: " << *addr;
            return nullptr;
        }

        ptr = new HttpConnection(sock);
        ++total_;
    }
    return HttpConnection::ptr(ptr, std::bind(&HttpConnectionPool::ReleasePtr, std::placeholders::_1, this));
}

HttpResult::ptr HttpConnectionPool::doGet(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::GET, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doGet(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doGet(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPost(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::POST, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPost(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doPost(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPut(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::PUT, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPut(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doPut(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPatch(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::PATCH, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doPatch(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doPatch(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doDelete(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::DELETE, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doDelete(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doDelete(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doHead(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::HEAD, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doHead(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doHead(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doOptions(
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    return doRequest(HttpMethod::OPTIONS, url, timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doOptions(
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doOptions(ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doRequest(
    HttpMethod method,
    const std::string& url,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    HttpRequest::ptr req = std::make_shared<HttpRequest>();
    req->setPath(url);
    req->setMethod(method);
    req->setClose(false);
    bool has_host = false;
    for (auto& i : headers) {
        if (strcasecmp(i.first.c_str(), "connection") == 0) {
            if (strcasecmp(i.second.c_str(), "keep-alive") == 0) {
                req->setClose(false);
            }
            continue;
        }

        if (!has_host && strcasecmp(i.first.c_str(), "host") == 0) {
            has_host = !i.second.empty();
        }

        req->setHeader(i.first, i.second);
    }
    if (!has_host) {
        if (vhost_.empty()) {
            req->setHeader("Host", host_);
        } else {
            req->setHeader("Host", vhost_);
        }
    }
    req->setBody(body);
    return doRequest(req, timeout_ms);
}

HttpResult::ptr HttpConnectionPool::doRequest(
    HttpMethod method,
    Uri::ptr uri,
    uint64_t timeout_ms,
    const std::map<std::string, std::string>& headers,
    const std::string& body)
{
    std::stringstream ss;
    ss << uri->getPath() << (uri->getQuery().empty() ? "" : "?") << uri->getQuery() << (uri->getFragment().empty() ? "" : "#") << uri->getFragment();
    return doRequest(method, ss.str(), timeout_ms, headers, body);
}

HttpResult::ptr HttpConnectionPool::doRequest(HttpRequest::ptr req, uint64_t timeout_ms)
{
    auto conn = getConnection();
    if (!conn) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::POOL_GET_CONNECTION, nullptr,
            "pool host:" + host_ + " port:" + std::to_string(port_));
    }
    auto sock = conn->getSocket();
    if (!sock) {
        return std::make_shared<HttpResult>((int)HttpResult::Error::POOL_INVALID_CONNECTION, nullptr,
            "pool host:" + host_ + " port:" + std::to_string(port_));
    }
    sock->setRecvTimeout(timeout_ms);
    int rt = conn->sendRequest(req);
    if (rt == 0) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::SEND_CLOSE_BY_PEER, nullptr, "send request closed by peer: " + sock->getRemoteAddress()->toString());
    }
    if (rt < 0) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::SEND_SOCKET_ERROR, nullptr,
            "send request socket error errno=" + std::to_string(errno) + " errstr=" + std::string(strerror(errno)));
    }
    auto rsp = conn->recvResponse();
    if (!rsp) {
        return std::make_shared<HttpResult>(
            (int)HttpResult::Error::TIMEOUT, nullptr,
            "recv response timeout: " + sock->getRemoteAddress()->toString() + " timeout_ms:" + std::to_string(timeout_ms));
    }
    // 服务端要求关闭连接：直接关掉，避免把半关闭的连接放回池里
    if (rsp->isClose()) {
        conn->close();
    }
    return std::make_shared<HttpResult>((int)HttpResult::Error::OK, rsp, "ok");
}

void HttpConnectionPool::ReleasePtr(HttpConnection* ptr, HttpConnectionPool* pool)
{
    ++ptr->request_;
    if (!ptr->isConnected() || ((ptr->create_time_ + pool->max_alive_time_) <= TimeUtil::GetCurrentMs())
        || (ptr->request_ >= pool->max_request_)) {
        delete ptr;
        --pool->total_;
        return;
    }
    std::unique_lock lock(pool->mutex_);
    // 池已满，直接关闭多余连接
    if (pool->conns_.size() >= pool->max_size_) {
        lock.unlock();
        delete ptr;
        --pool->total_;
        return;
    }
    pool->conns_.push_back(ptr);
}

} // namespace chen::http
