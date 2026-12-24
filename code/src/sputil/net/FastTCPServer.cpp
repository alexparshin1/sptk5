/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
╚══════════════════════════════════════════════════════════════════════════════╝
┌──────────────────────────────────────────────────────────────────────────────┐
│   This library is free software; you can redistribute it and/or modify it    │
│   under the terms of the GNU Library General Public License as published by  │
│   the Free Software Foundation; either version 2 of the License, or (at your │
│   option) any later version.                                                 │
│                                                                              │
│   This library is distributed in the hope that it will be useful, but        │
│   WITHOUT ANY WARRANTY; without even the implied warranty of                 │
│   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Library   │
│   General Public License for more details.                                   │
│                                                                              │
│   You should have received a copy of the GNU Library General Public License  │
│   along with this library; if not, write to the Free Software Foundation,    │
│   Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA.               │
│                                                                              │
│                                                                              │
│   As a special exception, the copyright holder gives permission to link      │
│   this library with independent modules, whether statically or               │
│   dynamically, and to distribute the resulting work under terms of your      │
│   choice, without any of the additional requirements of section 6 of the     │
│   GNU Library General Public License. An independent module is a module      │
│   which is not derived from or based on this library. If you modify this     │
│   library, you must extend this exception to your version, but you are       │
│   not obliged to do so; if you do not wish to, delete this exception         │
│   statement from your version.                                               │
│                                                                              │
│   Please report all bugs and problems to alexeyp@gmail.com.                  │
└──────────────────────────────────────────────────────────────────────────────┘
*/

#include <sptk5/net/FastTCPServer.h>
#include <sptk5/net/CachedSSLContext.h>
#include <sptk5/net/SSLSocket.h>

#include <filesystem>
#include <ranges>
#include <thread>

#ifndef _WIN32
#include <netinet/tcp.h>
#include <poll.h>
#endif

using namespace std;
using namespace sptk;

namespace {

/**
 * @brief How long a connection may stay open without saying anything.
 *
 * Generous: a browser opens connections before it knows whether it will use them, and closing
 * one it still means to use turns into a failed request.
 */
constexpr auto silentConnectionTimeout = std::chrono::seconds(60);

/**
 * @brief Hard-close a raw socket handle for a connection that is rejected or fails to initialize.
 */
void closeSocketHandle(SocketType connectionFD)
{
    if (connectionFD == INVALID_SOCKET)
    {
        return;
    }
#ifndef _WIN32
    shutdown(connectionFD, SHUT_RDWR);
    ::close(connectionFD);
#else
    closesocket(connectionFD);
#endif
}

} // namespace

// ─────────────────────────────────────────── FastTcpServerListener ───────────────────────────────────────────

FastTcpServerListener::FastTcpServerListener(FastTCPServer& server, const Host& listenerHost, const ServerConnection::Type connectionType,
                                             const int backlog)
    : Thread("FastTcpServer::Listener")
    , m_server(server)
    , m_listenerSocket(std::make_unique<TCPSocket>())
    , m_connectionType(connectionType)
    , m_backlog(backlog)
{
    m_listenerSocket->host(listenerHost);
}

FastTcpServerListener::FastTcpServerListener(FastTCPServer& server, std::string unixPath, const ServerConnection::Type connectionType,
                                             const int backlog)
    : Thread("FastTCPServer::UnixListener")
    , m_server(server)
    , m_listenerSocket(std::make_unique<TCPSocket>(AF_UNIX))
    , m_connectionType(connectionType)
    , m_backlog(backlog)
    , m_unixPath(std::move(unixPath))
{
}

void FastTcpServerListener::listen()
{
    if (!running())
    {
        if (m_unixPath.empty())
        {
            m_listenerSocket->listen(0, true, m_backlog);
        }
        else
        {
            m_listenerSocket->listenUnix(m_unixPath, m_backlog);
        }
        run();
    }
}

Host FastTcpServerListener::host() const
{
    // A Unix-domain listener has no host: its socket was never given one, and asking it for one
    // would throw "Host is not set" on the first accepted connection. The empty Host is the
    // answer the accept path is written for - it tells TCP apart from Unix by the path it is
    // handed alongside, not by the host.
    return m_unixPath.empty() ? m_listenerSocket->host() : Host {};
}

void FastTcpServerListener::requestStop()
{
    // The flag only. The socket is not touched here: its lock is held by the listener thread for
    // the whole of its poll, so asking the socket anything waited that poll out - listener after
    // listener, which is the very wait this is meant to run side by side.
    terminate();
}

void FastTcpServerListener::stop()
{
    requestStop();
    if (m_listenerSocket->active())
    {
        m_listenerSocket->close();
    }
    join();
}

bool FastTcpServerListener::acceptConnection(const chrono::milliseconds& timeout)
{
    try
    {
        // Wait for at least one pending connection (or terminate timeout).
        if (!m_listenerSocket->readyToRead(timeout))
        {
            return false;
        }

        // Drain the accepting backlog with consecutive accept() calls, without
        // re-polling between connections. This minimizes the number of syscalls per
        // accepted connection when connections arrive in bursts.
        const auto listenerFd = m_listenerSocket->fd();
        auto       acceptedAny = false;
        while (!terminated())
        {
            // sockaddr_storage, not sockaddr_in: an IPv6 (or dual-stack) peer's sockaddr_in6
            // is 28 bytes. A sockaddr_in-sized (16-byte) buffer would let the kernel truncate
            // the address, and downstream code that reinterprets it as sockaddr_in6 (e.g.
            // ServerConnection::parseAddress) would read past the end of the buffer, producing
            // garbled peer addresses in logs.
            sockaddr_storage connectionStorage = {};
            socklen_t        addressLength = sizeof(connectionStorage);
#if defined(__linux__)
            // accept4 sets O_NONBLOCK in the kernel: the accepted socket is non-blocking from the
            // first call, so tuneSocket() need not spend two fcntl() syscalls setting it.
            const auto acceptFlags = ServerConnection::isEncrypted(m_connectionType) ? SOCK_CLOEXEC
                                                                                    : (SOCK_NONBLOCK | SOCK_CLOEXEC);
            const auto connectionFD = ::accept4(listenerFd, bit_cast<sockaddr*>(&connectionStorage), &addressLength, acceptFlags);
#else
            const auto connectionFD = ::accept(listenerFd, bit_cast<sockaddr*>(&connectionStorage), &addressLength);
#endif
            if (connectionFD == INVALID_SOCKET)
            {
                // Backlog drained (EWOULDBLOCK/EAGAIN) or transient error: stop draining.
                break;
            }
            m_server.acceptIncoming(m_connectionType, connectionFD, *bit_cast<const sockaddr_in*>(&connectionStorage),
                                    host(), m_unixPath);
            acceptedAny = true;
        }
        return acceptedAny;
    }
    catch (const Exception& e)
    {
        // stop() shuts the listener down to unblock this poll, which surfaces here as
        // "Connection closed". That is the expected way the thread wakes up on shutdown,
        // not a failure worth logging.
        if (!terminated())
        {
            m_server.log(LogPriority::Error, e.what());
        }
    }
    return false;
}

FastTCPServer::FastTCPServer(const std::string& serverName, std::shared_ptr<LogEngine> logEngine, SocketPoolTriggerMode triggerMode, const size_t maxEvents,
                             const int backlog, const size_t reserveConnections)
    : m_logEngine(std::move(logEngine))
    , m_socketEvents(
          serverName,
          [this](const std::weak_ptr<ServerConnection>& weakConnection, SocketEventType type)
          {
              // The reactor delivers a weak_ptr; lock it here and keep the downstream
              // socketEventCallback(shared_ptr) interface unchanged.
              if (const auto connection = weakConnection.lock())
              {
                  socketEventCallback(connection, type);
              }
          },
          std::chrono::milliseconds(100), triggerMode, maxEvents, reserveConnections)
    , m_backlog(backlog)
{
    if (reserveConnections > 0)
    {
        // The same reason as the pool's, and the same map growing at the same moments: one entry
        // per connection, inserted under a write lock that every accept needs.
        m_connections.reserve(reserveConnections);
    }

    if (m_logEngine)
    {
        m_logger = std::make_shared<Logger>(*m_logEngine);
    }

    // One non-blocking handshake reactor per CPU, capped at eight: TLS handshakes used to be
    // serialized by a single waiter thread, which held every developer stand to ~500 connects/s
    // no matter how many listener threads were configured.
    const auto hardwareThreads = std::thread::hardware_concurrency();
    const auto handshakeThreads = std::max(1u, std::min(8u, hardwareThreads == 0 ? 1u : hardwareThreads));
    m_handshakeReactors.reserve(handshakeThreads);
    for (unsigned i = 0; i < handshakeThreads; ++i)
    {
        m_handshakeReactors.push_back(std::make_shared<HandshakeReactor>(*this));
    }
}

void FastTcpServerListener::threadFunction()
{
    try
    {
        // Indicate that the listener thread has started:
        m_hasStarted = true;

        // Short poll timeout so the listener reacts quickly to terminate() on shutdown.
        // Incoming connections still wake the poll immediately; the timeout only bounds
        // how often the terminated() flag is re-checked.
        constexpr auto acceptTimeout = chrono::milliseconds(100);

        m_listenerSocket->blockingMode(false);

        while (!terminated() && m_listenerSocket->active())
        {
            if (!acceptConnection(acceptTimeout) && !m_listenerSocket->active())
            {
                break;
            }
        }

        if (m_listenerSocket->active())
        {
            m_listenerSocket->close();
        }
    }
    catch (const Exception& e)
    {
        m_server.log(LogPriority::Error, e.what());
    }
}

// ───────────────────────────────────────────────── FastTcpServer ─────────────────────────────────────────────

FastTCPServer::~FastTCPServer()
{
    FastTCPServer::stop();
}

namespace sptk {

struct FastTCPServer::HandshakeReactor
{
    struct Active
    {
        PendingConnection                         pending;
        STCPSocket                                socket;
        std::shared_ptr<SSLSocket>                tls;
        bool                                      wantWrite {false};
    };

    explicit HandshakeReactor(FastTCPServer& server)
        : m_server(server)
        , m_thread([this] { run(); })
    {
    }

    ~HandshakeReactor()
    {
        stop();
    }

    void enqueue(PendingConnection pending)
    {
        {
            const std::scoped_lock lock(m_mutex);
            m_incoming.push_back(std::move(pending));
        }
        m_wake.notify_one();
    }

    void stop()
    {
        if (m_stopping.exchange(true))
        {
            return;
        }
        m_wake.notify_all();
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        std::vector<PendingConnection> left;
        {
            const std::scoped_lock lock(m_mutex);
            left.swap(m_incoming);
        }
        for (const auto& pending: left)
        {
            closeSocketHandle(pending.socket);
        }
    }

private:
    enum class Step
    {
        Pending,
        Finished
    };

    void run()
    {
        std::vector<std::shared_ptr<Active>> active;
        while (!m_stopping.load())
        {
            drain(active);

            if (active.empty())
            {
                std::unique_lock lock(m_mutex);
                if (!m_stopping.load() && m_incoming.empty())
                {
                    m_wake.wait_for(lock, std::chrono::milliseconds(2), [this]
                    {
                        return m_stopping.load() || !m_incoming.empty();
                    });
                }
                continue;
            }

            std::vector<pollfd>                 descriptors;
            descriptors.reserve(active.size());
            for (const auto& state: active)
            {
                const auto fd = state->tls ? state->tls->fd() : state->pending.socket;
                descriptors.push_back(pollfd {fd, static_cast<short>(state->wantWrite ? POLLOUT : POLLIN), 0});
            }

#ifdef _WIN32
            const auto ready = WSAPoll(descriptors.data(), static_cast<ULONG>(descriptors.size()), 2);
#else
            const auto ready = ::poll(descriptors.data(), descriptors.size(), 2);
#endif
            if (ready < 0)
            {
                continue;
            }

            const auto                 now = std::chrono::steady_clock::now();
            std::vector<std::shared_ptr<Active>> kept;
            kept.reserve(active.size());
            for (size_t i = 0; i < active.size(); ++i)
            {
                auto& state = active[i];
                const auto revents = descriptors[i].revents;
                if (now >= state->pending.deadline)
                {
                    closeState(*state);
                    continue;
                }
                if (ready > 0 && revents != 0)
                {
                    const auto result = progress(*state);
                    if (result == Step::Finished)
                    {
                        continue;
                    }
                    if (revents & (POLLERR | POLLHUP | POLLNVAL))
                    {
                        // A pending TLS handshake on a dead socket will never progress; one more
                        // attempt above was enough to let it report its real error.
                        closeState(*state);
                        continue;
                    }
                }
                kept.push_back(std::move(state));
            }
            active.swap(kept);
        }

        // The thread is stopping: close remaining handshakes and queued raw sockets.
        for (auto& state: active)
        {
            closeState(*state);
        }
        active.clear();
    }

    void drain(std::vector<std::shared_ptr<Active>>& active)
    {
        std::vector<PendingConnection> incoming;
        {
            const std::scoped_lock lock(m_mutex);
            incoming.swap(m_incoming);
        }
        for (auto& pending: incoming)
        {
            auto state = std::make_shared<Active>();
            state->pending = std::move(pending);
            active.push_back(std::move(state));
        }
    }

    static void closeState(Active& state)
    {
        if (state.pending.socket != INVALID_SOCKET)
        {
            if (!state.socket || state.socket->fd() != state.pending.socket)
            {
                closeSocketHandle(state.pending.socket);
            }
            state.pending.socket = INVALID_SOCKET;
        }
        state.socket.reset();
        state.tls.reset();
    }

    Step progress(Active& state)
    {
        if (!state.tls)
        {
            try
            {
                if (m_server.handlePreTlsConnection(state.pending.type, state.pending.socket, &state.pending.peer,
                                                    *state.pending.listenerHost, state.pending.listenerPath))
                {
                    // The override owns the socket now: it either closed it or wrapped it in a
                    // connection of its own. Never close this descriptor again.
                    state.pending.socket = INVALID_SOCKET;
                    return Step::Finished;
                }

                const auto keys = m_server.sslKeysForListener(*state.pending.listenerHost, state.pending.listenerPath);
                if (!keys)
                {
                    throw Exception("SSL connection can't be created as no SSL keys are given");
                }
                const auto tlsSocket = std::make_shared<SSLSocket>();
                state.socket = tlsSocket;
                tlsSocket->loadKeys(*keys);
                tlsSocket->attachForAccept(state.pending.socket);
                state.pending.socket = INVALID_SOCKET;
                state.tls = tlsSocket;
            }
            catch (const std::exception& error)
            {
                if (state.pending.socket != INVALID_SOCKET)
                {
                    if (!state.socket || state.socket->fd() != state.pending.socket)
                    {
                        closeSocketHandle(state.pending.socket);
                    }
                    state.pending.socket = INVALID_SOCKET;
                }
                m_server.log(LogPriority::Error, String(error.what()));
                closeState(state);
                return Step::Finished;
            }
        }

        String errorMessage;
        switch (state.tls->continueServerHandshake(errorMessage))
        {
            using enum SSLSocket::HandshakeStatus;
            case Complete:
            {
                const auto fd = state.socket->fd();
                {
                    const std::scoped_lock lock(m_server.m_handshakenMutex);
                    m_server.m_handshakenSockets[fd] = state.socket;
                }
                state.socket.reset();
                state.tls.reset();
                state.pending.socket = INVALID_SOCKET;
                try
                {
                    m_server.buildConnection(state.pending.type, fd, state.pending.peer,
                                             *state.pending.listenerHost, state.pending.listenerPath);
                }
                catch (...)
                {
                    const std::scoped_lock lock(m_server.m_handshakenMutex);
                    m_server.m_handshakenSockets.erase(fd);
                    throw;
                }
                // If createConnection() did not call createConnectionSocket(), the handshaken
                // socket is still here and is closed when the map entry is erased.
                const std::scoped_lock lock(m_server.m_handshakenMutex);
                m_server.m_handshakenSockets.erase(fd);
                return Step::Finished;
            }
            case WantRead:
                state.wantWrite = false;
                return Step::Pending;
            case WantWrite:
                state.wantWrite = true;
                return Step::Pending;
            case Failed:
                m_server.log(LogPriority::Error, errorMessage);
                closeState(state);
                return Step::Finished;
        }
        return Step::Finished;
    }

    FastTCPServer&                 m_server;
    std::mutex                     m_mutex;
    std::condition_variable        m_wake;
    std::vector<PendingConnection> m_incoming;
    std::atomic_bool               m_stopping {false};
    std::thread                    m_thread;
};

} // namespace sptk

void FastTCPServer::start()
{
    const scoped_lock lock(m_mutex);
    for (const auto& listeners: m_listeners | views::values)
    {
        for (const auto& listener: listeners)
        {
            listener->listen();
        }
    }
    for (const auto& listeners: m_unixListeners | views::values)
    {
        for (const auto& listener: listeners)
        {
            listener->listen();
        }
    }
}

void FastTCPServer::stop()
{
    {
        const scoped_lock lock(m_mutex);
        // All asked first, then all waited for, so the listeners' threads wind down together.
        for (const auto& listeners: m_listeners | views::values)
        {
            for (const auto& listener: listeners)
            {
                listener->requestStop();
            }
        }
        for (const auto& listeners: m_unixListeners | views::values)
        {
            for (const auto& listener: listeners)
            {
                listener->requestStop();
            }
        }
        for (const auto& listeners: m_listeners | views::values)
        {
            for (const auto& listener: listeners)
            {
                listener->stop();
            }
        }
        for (const auto& listeners: m_unixListeners | views::values)
        {
            for (const auto& listener: listeners)
            {
                listener->stop();
            }
        }
        m_listeners.clear();
        m_unixListeners.clear();
    }

    for (const auto& reactor: m_handshakeReactors)
    {
        if (reactor)
        {
            reactor->stop();
        }
    }
    m_handshakeReactors.clear();

    closeAllConnections();
}

void FastTCPServer::addListener(const ServerConnection::Type connectionType, const Host& listenerHost, uint16_t listenerCount)
{
    const scoped_lock lock(m_mutex);

    if (ServerConnection::isEncrypted(connectionType) && !m_keys)
    {
        throw Exception("Cannot add SSL listener: server SSL keys are not set");
    }

    auto& listeners = m_listeners[listenerHost];
    if (!listeners.empty())
    {
        throw Exception("Port is already used");
    }

    if (listenerCount == 0)
    {
        listenerCount = 1;
    }

    for (uint16_t i = 0; i < listenerCount; ++i)
    {
        auto listener = make_shared<FastTcpServerListener>(*this, listenerHost, connectionType, m_backlog);
        listeners.push_back(listener);
        listener->listen();
    }

    for (const auto& listener: listeners)
    {
        listener->waitUntilStarted(100ms);
    }
}

void FastTCPServer::addUnixListener(const ServerConnection::Type connectionType, const std::string& unixPath)
{
    const scoped_lock lock(m_mutex);

    if (ServerConnection::isEncrypted(connectionType))
    {
        throw Exception("Cannot add an encrypted Unix-domain listener: TLS is not available on "
                        "a Unix-domain socket (" + unixPath + ")");
    }

    auto& listeners = m_unixListeners[unixPath];
    if (!listeners.empty())
    {
        throw Exception("Unix-domain socket path is already used: " + unixPath);
    }

    // One listener thread, whatever the caller wants: a path can be bound by one socket at a time,
    // so a second thread's bind() would fail with EADDRINUSE and the listener would never start.
    auto listener = make_shared<FastTcpServerListener>(*this, unixPath, connectionType, m_backlog);
    listeners.push_back(listener);
    try
    {
        listener->listen();
    }
    catch (...)
    {
        // The entry holds a listener that never bound: drop it, so the path can be tried again and
        // unixListenerPaths() does not claim a listener the server does not have.
        m_unixListeners.erase(unixPath);
        throw;
    }
    listener->waitUntilStarted(100ms);
}

[[maybe_unused]] void FastTCPServer::removeUnixListener(const std::string& unixPath)
{
    const scoped_lock lock(m_mutex);

    const auto itor = m_unixListeners.find(unixPath);
    if (itor == m_unixListeners.end())
    {
        return;
    }

    for (const auto& listener: itor->second)
    {
        listener->stop();
    }

    m_unixListeners.erase(itor);
}

vector<string> FastTCPServer::unixListenerPaths() const
{
    vector<string> paths;

    const scoped_lock lock(m_mutex);
    for (const auto& path: m_unixListeners | views::keys)
    {
        paths.push_back(path);
    }

    return paths;
}

[[maybe_unused]] void FastTCPServer::removeListener(const Host& listenerHost)
{
    const scoped_lock lock(m_mutex);

    const auto itor = m_listeners.find(listenerHost);
    if (itor == m_listeners.end())
    {
        return;
    }

    for (const auto& listener: itor->second)
    {
        listener->stop();
    }

    m_listeners.erase(itor);
}

vector<Host> FastTCPServer::listenerHosts() const
{
    vector<Host> hosts;

    const scoped_lock lock(m_mutex);
    for (const auto& host: m_listeners | views::keys)
    {
        hosts.push_back(host);
    }

    return hosts;
}

void FastTCPServer::setSSLKeys(shared_ptr<SSLKeys> sslKeys)
{
    const scoped_lock lock(m_mutex);
    // A certificate is required of a listener whose clients prove themselves with one; a listener
    // that admits pre-shared key clients only has no certificate to name, and no file to find.
    if (sslKeys && !sslKeys->certificateFileName().empty() &&
        !filesystem::exists(sslKeys->certificateFileName()))
    {
        throw Exception("Can't find certificate file: " + sslKeys->certificateFileName().string());
    }
    if (sslKeys && sslKeys->certificateFileName().empty() && sslKeys->pskFileName().empty() &&
        !sslKeys->hasPskIdentities())
    {
        throw Exception("SSL keys name neither a certificate nor a pre-shared key");
    }
    if (sslKeys)
    {
        // The context the accepted sockets will use, built now: the keys read, the certificate and
        // the key checked against each other, the authorities loaded. A key that does not fit is
        // found here, before a listener opens, rather than by the first client to connect - and
        // that client's handshake does not pay for building it.
        (void) CachedSSLContext::get(*sslKeys, SSLSocket::DefaultCipherList, false);
    }
    m_keys = std::move(sslKeys);
}

shared_ptr<SSLKeys> FastTCPServer::getSSLKeys() const
{
    const scoped_lock lock(m_mutex);
    return m_keys;
}

STCPSocket FastTCPServer::takeHandshakenSocket(const SocketType connectionSocket) const
{
    const std::scoped_lock lock(m_handshakenMutex);
    const auto             iterator = m_handshakenSockets.find(connectionSocket);
    if (iterator == m_handshakenSockets.end())
    {
        return {};
    }
    auto socket = std::move(iterator->second);
    m_handshakenSockets.erase(iterator);
    return socket;
}

STCPSocket FastTCPServer::createConnectionSocket(const ServerConnection::Type connectionType, const SocketType connectionSocket) const
{
    return createConnectionSocket(connectionType, connectionSocket, getSSLKeys());
}

STCPSocket FastTCPServer::createConnectionSocket(const ServerConnection::Type connectionType, const SocketType connectionSocket,
                                                 const std::shared_ptr<SSLKeys>& keys) const
{
    STCPSocket socket;

    try
    {
        if (ServerConnection::isEncrypted(connectionType))
        {
            if (auto handshaken = takeHandshakenSocket(connectionSocket))
            {
                return handshaken;
            }
            const auto sslSocket = make_shared<SSLSocket>();
            socket = sslSocket;
            if (!keys)
            {
                throw Exception("SSL connection can't be created as no SSL keys are given");
            }
            sslSocket->loadKeys(*keys);
            // Performs the server-side TLS handshake (blocking) on the accepted socket.
            sslSocket->attach(connectionSocket, true);
        }
        else
        {
            socket = make_shared<TCPSocket>();
#if defined(__linux__)
            socket->attachAccepted(connectionSocket, true);
#else
            socket->attach(connectionSocket, false);
#endif
        }
    }
    catch (...)
    {
        // The handle is closed exactly once, here or by the socket object that took it - a failed
        // TLS handshake is the common case, and by then the socket object owns it. Callers used to
        // close it again: on Linux a second close() of a number another thread may have been given
        // in between, on Windows a CRT _close() of a socket, which ends the process outright.
        if (!socket || socket->fd() != connectionSocket)
        {
            closeSocketHandle(connectionSocket);
        }
        throw;
    }
    return socket;
}

void FastTCPServer::acceptIncoming(const ServerConnection::Type connectionType, const SocketType connectionFD,
                                   sockaddr_in peer, const Host& listenerHost, const std::string& listenerPath)
{
    // peer is this function's own copy: an override of allowConnection() that reads a PROXY
    // protocol header rewrites it, and what it writes is what every step below - the pending
    // queue, the connection object, its log lines - carries from here on. For a Unix-domain
    // connection the address family is AF_UNIX and the rest of it is meaningless: there is no
    // peer address on that socket, only the credentials SO_PEERCRED reports.
    if (!allowConnection(&peer, listenerHost, connectionFD, listenerPath))
    {
        closeSocketHandle(connectionFD);
        return;
    }

    // An encrypted connection is handed to a non-blocking handshake reactor. Running the TLS
    // handshake on the listener thread would let one silent client hold every accept on that
    // listener; running all of them on one waiter thread serialized the handshakes themselves.
    if (ServerConnection::isEncrypted(connectionType))
    {
        if (m_handshakeReactors.empty())
        {
            closeSocketHandle(connectionFD);
            return;
        }
        const auto index = m_nextHandshakeReactor.fetch_add(1, std::memory_order_relaxed) % m_handshakeReactors.size();
        m_handshakeReactors[index]->enqueue(PendingConnection{connectionType, connectionFD, peer,
                                                              std::make_shared<Host>(listenerHost), listenerPath,
                                                              chrono::steady_clock::now() + silentConnectionTimeout});
        return;
    }

    buildConnection(connectionType, connectionFD, peer, listenerHost, listenerPath);
}

void FastTCPServer::buildConnection(const ServerConnection::Type connectionType, const SocketType connectionFD,
                                    const sockaddr_in& peer, const Host& listenerHost, const std::string& listenerPath)
{
    shared_ptr<ServerConnection> connection;
    try
    {
        connection = createConnection(connectionType, connectionFD, &peer, listenerHost, listenerPath);
    }
    catch (const Exception& e)
    {
        // Not closed here: createConnection() has the handle, and closes it when it fails (see
        // createConnectionSocket()). Closing it again could close a socket accepted since.
        log(LogPriority::Error, e.what());
        return;
    }

    if (!connection)
    {
        // createConnection() returned no connection: it has taken ownership of the
        // socket (attached it to its own object) or rejected it. Do not close the FD;
        // otherwise we would close a descriptor now owned elsewhere.
        return;
    }

    const auto socket = connection->getSocket();
    if (!socket)
    {
        return;
    }

    tuneSocket(socket);
    watchConnection(connection);
}

void FastTCPServer::tuneSocket(const STCPSocket& socket)
{
    // Tune the connection for low-latency, event-driven I/O.
    try
    {
        socket->setOption(IPPROTO_TCP, TCP_NODELAY, 1);
    }
    catch (const Exception&)
    {
        // TCP_NODELAY is best-effort; ignore failures.
    }
    socket->blockingMode(false);
}

void FastTCPServer::watchConnection(const shared_ptr<ServerConnection>& connection, const bool rearm)
{
    const auto socket = connection->getSocket();
    if (!socket)
    {
        return;
    }

    {
        // Track the connection before arming the reactor: once it is armed, an event may fire on
        // another thread and look the connection up by raw pointer, so it must already be here.
        const WriteLock lock(m_connectionsMutex);
        m_connections[connection.get()] = connection;
    }

    try
    {
        m_socketEvents.add(socket, connection, rearm);
    }
    catch (const Exception& e)
    {
        log(LogPriority::Error, e.what());
        closeConnection(connection);
    }
}

void FastTCPServer::unwatchConnection(const shared_ptr<ServerConnection>& connection)
{
    const auto socket = connection->getSocket();
    if (!socket)
    {
        return;
    }

    try
    {
        m_socketEvents.remove(socket);
    }
    catch (const Exception&)
    {
        // Already removed or never added.
    }

    // Drop the server's strong reference. The connection stays alive through whoever asked to
    // unwatch it (e.g., the worker thread now processing it) and is re-tracked if it is re-watched.
    const WriteLock lock(m_connectionsMutex);
    m_connections.erase(connection.get());
}

void FastTCPServer::closeConnection(const shared_ptr<ServerConnection>& connection)
{
    if (!connection)
    {
        return;
    }

    const auto socket = connection->getSocket();
    if (!socket)
    {
        return;
    }

    try
    {
        m_socketEvents.remove(socket);
    }
    catch (const Exception&)
    {
        // Already removed or never added.
    }

    socket->close();

    const WriteLock lock(m_connectionsMutex);
    m_connections.erase(connection.get());
}

void FastTCPServer::closeAllConnections()
{
    // Move the registry out under the lock, then tear the connections down without holding it:
    // closeConnection()/the reactor acquire the pool lock and then this one, so holding this lock
    // across a pool call would invert that order and risk a deadlock.
    std::unordered_map<ServerConnection*, std::shared_ptr<ServerConnection>> connections;
    {
        const WriteLock lock(m_connectionsMutex);
        connections.swap(m_connections);
    }

    for (const auto& connection: connections | views::values)
    {
        const auto socket = connection->getSocket();
        if (!socket)
        {
            continue;
        }
        try
        {
            m_socketEvents.remove(socket);
        }
        catch (const Exception&)
        {
            // Already removed or never added.
        }
        socket->close();
    }
}

size_t FastTCPServer::connectionCount() const
{
    const ReadLock lock(m_connectionsMutex);
    return m_connections.size();
}
