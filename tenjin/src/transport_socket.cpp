// S2S requests: HTTPS POST on a thread of its own over the engine connection pool and TLS socket, the same stack
// http.request uses. One request at a time, a new connection each, Connection: close.
//
// The point of doing it here and not through an HTTP library: the queue must know whether any byte of the request
// reached the socket. A request that never left is safe to send again; one that left may already be a row in
// Tenjin's data (SPEC.md, "S2S queue").
#include "platform.h"

#if defined(TENJIN_SUPPORTED) && !defined(TENJIN_HOST)

#undef DLIB_LOG_DOMAIN
#define DLIB_LOG_DOMAIN "Tenjin"

#include <dmsdk/sdk.h>
#include <dmsdk/dlib/condition_variable.h>
#include <dmsdk/dlib/connection_pool.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/mutex.h>
#include <dmsdk/dlib/socket.h>
#include <dmsdk/dlib/sslsocket.h>
#include <dmsdk/dlib/thread.h>
#include <dmsdk/dlib/time.h>
#include <dmsdk/dlib/uri.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>

namespace dmTenjin
{

static const int CONNECT_TIMEOUT = 10 * 1000000; // us, connection and TLS handshake
static const uint64_t IO_SLICE = 500 * 1000;     // us: blocking reads and writes wake up to check for exit
static const uint64_t IO_TIMEOUT = 15 * 1000000; // us for writing the request and for reading the answer
static const int MAX_ANSWER = 4096;

struct Job
{
    uint32_t id;
    std::string query;
};

struct Transport
{
    dmConnectionPool::HPool pool;
    dmThread::Thread thread;
    dmMutex::HMutex mutex;
    dmConditionVariable::HConditionVariable cond;
    std::deque<Job> jobs;
    std::deque<Answer> done;
    bool quit;
    int cancel;
    bool running;
    bool ssl;
    uint16_t port;
    std::string host;
    std::string path;
    std::string headers;
};

static Transport g_Transport;

static std::string HeaderValue(const std::string& value)
{
    std::string out;

    for (size_t i = 0; i < value.size(); ++i)
    {
        char c = value[i];
        out.push_back(c >= 0x20 && c < 0x7f ? c : '_');
    }

    return out;
}

static bool IsQuitting()
{
    dmMutex::Lock(g_Transport.mutex);
    bool quit = g_Transport.quit;
    dmMutex::Unlock(g_Transport.mutex);
    return quit;
}

static bool IsRetryable(dmSocket::Result result)
{
    return result == dmSocket::RESULT_WOULDBLOCK || result == dmSocket::RESULT_TRY_AGAIN ||
           result == dmSocket::RESULT_INTR;
}

// written: bytes that reached the socket, even when the write as a whole failed
static bool SendAll(dmSocket::Socket socket, dmSSLSocket::Socket ssl_socket, const std::string& data, int* written)
{
    uint64_t deadline = dmTime::GetMonotonicTime() + IO_TIMEOUT;
    const char* p = data.data();
    int left = (int)data.size();

    while (left > 0)
    {
        int sent = 0;
        dmSocket::Result result = ssl_socket ? dmSSLSocket::Send(ssl_socket, p, left, &sent)
                                             : dmSocket::Send(socket, p, left, &sent);

        if (result == dmSocket::RESULT_OK)
        {
            p += sent;
            left -= sent;
            *written += sent;
            continue;
        }

        if (!IsRetryable(result) || IsQuitting() || dmTime::GetMonotonicTime() > deadline)
            return false;

        dmTime::Sleep(1000);
    }

    return true;
}

// Reads until the server closes (Connection: close), MAX_ANSWER bytes or the timeout
static void ReadAnswer(dmSocket::Socket socket, dmSSLSocket::Socket ssl_socket, Answer* answer)
{
    uint64_t deadline = dmTime::GetMonotonicTime() + IO_TIMEOUT;
    char buffer[MAX_ANSWER + 1];
    int size = 0;

    while (size < MAX_ANSWER)
    {
        int received = 0;
        dmSocket::Result result = ssl_socket
                                      ? dmSSLSocket::Receive(ssl_socket, buffer + size, MAX_ANSWER - size, &received)
                                      : dmSocket::Receive(socket, buffer + size, MAX_ANSWER - size, &received);

        if (result == dmSocket::RESULT_OK)
        {
            if (received == 0)
                break;

            size += received;
            continue;
        }

        if (!IsRetryable(result) || IsQuitting() || dmTime::GetMonotonicTime() > deadline)
            break;
    }

    buffer[size] = 0;
    int major = 0, minor = 0, status = 0;

    if (sscanf(buffer, "HTTP/%d.%d %d", &major, &minor, &status) != 3)
        return;

    answer->status = status;
    const char* body = strstr(buffer, "\r\n\r\n");

    if (body)
        answer->body.assign(body + 4, buffer + size - (body + 4));
}

static void Post(const std::string& query, Answer* answer)
{
    dmConnectionPool::HConnection connection = 0;
    dmSocket::Result socket_result = dmSocket::RESULT_OK;
    dmConnectionPool::Result result =
        dmConnectionPool::Dial(g_Transport.pool, g_Transport.host.c_str(), g_Transport.port, g_Transport.ssl,
                               CONNECT_TIMEOUT, &g_Transport.cancel, &connection, &socket_result);

    if (result != dmConnectionPool::RESULT_OK)
        return;

    dmSocket::Socket socket = dmConnectionPool::GetSocket(g_Transport.pool, connection);
    dmSSLSocket::Socket ssl_socket = dmConnectionPool::GetSSLSocket(g_Transport.pool, connection);

    dmSocket::SetSendTimeout(socket, IO_SLICE);
    dmSocket::SetReceiveTimeout(socket, IO_SLICE);

    if (ssl_socket)
        dmSSLSocket::SetReceiveTimeout(ssl_socket, IO_SLICE);

    std::string request = "POST " + g_Transport.path + "?" + query + " HTTP/1.1\r\n" + g_Transport.headers;
    int written = 0;
    bool ok = SendAll(socket, ssl_socket, request, &written);
    answer->sent = written > 0;

    if (ok)
        ReadAnswer(socket, ssl_socket, answer);

    dmConnectionPool::Close(g_Transport.pool, connection);
}

static void Worker(void* arg)
{
    (void)arg;

    for (;;)
    {
        dmMutex::Lock(g_Transport.mutex);

        while (!g_Transport.quit && g_Transport.jobs.empty())
            dmConditionVariable::Wait(g_Transport.cond, g_Transport.mutex);

        if (g_Transport.quit)
        {
            dmMutex::Unlock(g_Transport.mutex);
            break;
        }

        Job job = g_Transport.jobs.front();
        g_Transport.jobs.pop_front();
        dmMutex::Unlock(g_Transport.mutex);

        Answer answer;
        answer.id = job.id;
        answer.status = 0;
        answer.sent = false;
        Post(job.query, &answer);

        dmMutex::Lock(g_Transport.mutex);
        g_Transport.done.push_back(answer);
        dmMutex::Unlock(g_Transport.mutex);
    }
}

bool TransportInit(const std::string& url, const std::string& user_agent)
{
    if (g_Transport.running)
        return true;

    dmURI::Parts parts;

    if (dmURI::Parse(url.c_str(), &parts) != dmURI::RESULT_OK)
    {
        dmLogError("bad S2S url %s", url.c_str());
        return false;
    }

    g_Transport.ssl = strcmp(parts.m_Scheme, "https") == 0;

    if (!g_Transport.ssl && strcmp(parts.m_Scheme, "http") != 0)
    {
        dmLogError("S2S url must be http or https: %s", url.c_str());
        return false;
    }

    g_Transport.port = (uint16_t)(parts.m_Port > 0 ? parts.m_Port : (g_Transport.ssl ? 443 : 80));
    g_Transport.host = parts.m_Hostname;
    g_Transport.path = parts.m_Path;

    if (g_Transport.path.empty() || g_Transport.path[0] != '/')
        g_Transport.path = "/" + g_Transport.path;

    g_Transport.path = HeaderValue(g_Transport.path);
    g_Transport.headers = "Host: " + HeaderValue(parts.m_Location) + "\r\n" + "User-Agent: " +
                          HeaderValue(user_agent) + "\r\n" + "Content-Length: 0\r\n" + "Connection: close\r\n\r\n";

    dmConnectionPool::Params params;
    params.m_MaxConnections = 2;

    if (dmConnectionPool::New(&params, &g_Transport.pool) != dmConnectionPool::RESULT_OK)
    {
        dmLogError("can't create a connection pool");
        return false;
    }

    g_Transport.quit = false;
    g_Transport.cancel = 0;
    g_Transport.mutex = dmMutex::New();
    g_Transport.cond = dmConditionVariable::New();
    g_Transport.thread = dmThread::New(Worker, 0x80000, 0, "tenjin_s2s");
    g_Transport.running = true;
    return true;
}

void TransportSend(uint32_t id, const std::string& query)
{
    Job job;
    job.id = id;
    job.query = query;

    dmMutex::Lock(g_Transport.mutex);
    g_Transport.jobs.push_back(job);
    dmConditionVariable::Signal(g_Transport.cond);
    dmMutex::Unlock(g_Transport.mutex);
}

bool TransportPoll(Answer* answer)
{
    if (!g_Transport.running)
        return false;

    dmMutex::Lock(g_Transport.mutex);
    bool found = !g_Transport.done.empty();

    if (found)
    {
        *answer = g_Transport.done.front();
        g_Transport.done.pop_front();
    }

    dmMutex::Unlock(g_Transport.mutex);
    return found;
}

// A request on its way is cut: the purchase is already saved as unknown
void TransportFinal()
{
    if (!g_Transport.running)
        return;

    dmMutex::Lock(g_Transport.mutex);
    g_Transport.quit = true;
    g_Transport.cancel = 1;
    dmConditionVariable::Broadcast(g_Transport.cond);
    dmMutex::Unlock(g_Transport.mutex);

    dmThread::Join(g_Transport.thread);
    dmConnectionPool::Delete(g_Transport.pool);
    dmConditionVariable::Delete(g_Transport.cond);
    dmMutex::Delete(g_Transport.mutex);
    g_Transport.jobs.clear();
    g_Transport.done.clear();
    g_Transport.running = false;
}

} // namespace dmTenjin

#endif
