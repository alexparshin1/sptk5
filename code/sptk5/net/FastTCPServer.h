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

#pragma once

#include "sptk5/threads/ReadWriteMutex.h"

#include <sptk5/Logger.h>
#include <sptk5/net/Host.h>
#include <sptk5/net/SSLKeys.h>
#include <sptk5/net/ServerConnection.h>
#include <sptk5/net/SocketEvents.h>
#include <sptk5/threads/Flag.h>
#include <sptk5/threads/JoiningThread.h>
#include <sptk5/threads/Thread.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace sptk {

class FastTCPServer;

/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief Internal FastTcpServer listener thread.
 *
 * Accepts incoming connections on a single Host:port and hands each
 * accepted socket to the server for connection creation and monitoring.
 */
class SP_EXPORT FastTcpServerListener
    : public Thread
{
public:
    /**
     * @brief Constructor.
     * @param server            Fast TCP server that owns this listener.
     * @param listenerHost      Listener host and port number.
     * @param connectionType    Connection type (TCP or SSL).
     * @param backlog           listen() backlog for this listener socket.
     */
    FastTcpServerListener(FastTCPServer& server, const Host& listenerHost, ServerConnection::Type connectionType,
                          int backlog = DEFAULT_LISTEN_BACKLOG);

    /**
     * @brief Constructor for a Unix-domain socket listener.
     *
     * A Unix-domain listener has no host and no port: its identity is the socket path. Only one
     * listener thread can bind a path, so this form always creates exactly one.
     * @param server            Fast TCP server that owns this listener.
     * @param unixPath          Path of the Unix-domain socket file.
     * @param connectionType    Connection type (plain or encrypted; encryption is refused).
     * @param backlog           listen() backlog for this listener socket.
     */
    FastTcpServerListener(FastTCPServer& server, std::string unixPath, ServerConnection::Type connectionType,
                          int backlog = DEFAULT_LISTEN_BACKLOG);

    ~FastTcpServerListener() override = default;

    /**
     * @brief Start socket listening.
     */
    void listen();

    /**
     * @brief Returns the listener host.
     *
     * A Unix-domain listener has no host, so this returns a default-constructed one; use
     * unixPath() to identify it.
     */
    Host host() const;

    /**
     * @brief Path of a Unix-domain listener, empty for a TCP listener.
     */
    const std::string& unixPath() const
    {
        return m_unixPath;
    }

    /**
     * @brief Stop the running listener and join its thread.
     */
    void stop();

    /**
     * @brief Ask the listener to stop, without waiting for its thread.
     *
     * A server stops all its listeners by asking each and then joining each, so that their
     * threads wind down together: stopped one after another, every listener's poll timeout was
     * waited out in turn - half a second for five listeners, on every server stop.
     */
    void requestStop();

    /**
     * @brief Wait until the listener thread has started.
     * @param timeout           Maximum time to wait.
     */
    bool waitUntilStarted(std::chrono::milliseconds timeout)
    {
        return m_hasStarted.wait_for(true, timeout);
    }

protected:
    /**
     * @brief Listener thread function.
     */
    void threadFunction() override;

private:
    FastTCPServer&         m_server;             ///< Owning server.
    std::unique_ptr<TCPSocket> m_listenerSocket; ///< Listener socket.
    ServerConnection::Type m_connectionType;     ///< Connection type.
    int                    m_backlog;            ///< listen() backlog for this listener socket.
    std::string            m_unixPath;           ///< Unix-domain listener path; empty for TCP.
    Flag                   m_hasStarted {false}; ///< True once the listener thread has started.

    bool acceptConnection(const std::chrono::milliseconds& timeout);
};

/**
 * @brief High-performance event-driven TCP/SSL server.
 *
 * Unlike TCPServer, which runs a dedicated thread per connection, FastTcpServer
 * monitors all accepted connections with a single SocketEvents reactor
 * (epoll/kqueue/wepoll). When data arrives on a connection, the reactor invokes
 * socketEventCallback() so the application can process the incoming data without
 * the overhead of thread-per-connection scheduling.
 *
 * Usage:
 *   - Derive a server class and implement socketEventCallback().
 *   - Optionally override createConnection() and allowConnection().
 *   - Call addListener() for one or more Host:port combinations.
 *
 * @remarks Derived classes MUST call stop() from their destructor before any of
 *          their own members are destroyed, to guarantee the reactor thread is
 *          no longer delivering events into socketEventCallback().
 */
class SP_EXPORT FastTCPServer
{
    friend class FastTcpServerListener;

public:
    /**
     * @brief Constructor.
     * @param serverName        Logical name of the server (also the reactor thread name).
     * @param logEngine         Optional log engine.
     * @param triggerMode       Socket pool trigger mode.
     * @param maxEvents         Maximum number of events to process per reactor loop.
     * @param backlog           listen() backlog applied to every listener socket of this
     *                          server. See DEFAULT_LISTEN_BACKLOG for how to size it.
     */
    explicit FastTCPServer(const std::string& serverName, std::shared_ptr<LogEngine> logEngine = nullptr,
                           SocketPoolTriggerMode triggerMode = SocketPoolTriggerMode::LevelTriggered, const size_t maxEvents = 128,
                           int backlog = DEFAULT_LISTEN_BACKLOG, size_t reserveConnections = 0);
    ///< reserveConnections sizes both maps that hold one entry per connection - the reactor's
    ///< registration map and the server's own - so that neither rehashes while connections arrive.
    ///< 0 lets them grow, which is right for a server holding a handful of connections.

    /**
     * @brief Destructor.
     */
    virtual ~FastTCPServer();

    FastTCPServer(const FastTCPServer&) = delete;
    FastTCPServer& operator=(const FastTCPServer&) = delete;

    /**
     * @brief Start the server (ensure all listeners are listening).
     */
    void start();

    /**
     * @brief Stop the server: stop all listeners and close all connections.
     */
    void stop();

    /**
     * @brief Get server state.
     */
    bool active() const
    {
        const std::scoped_lock lock(m_mutex);
        // A Unix-domain listener is a listener: a server whose only listener is a socket path is
        // serving, and the accept path is the same one. Reporting it inactive would have callers
        // treat a working server as a stopped one.
        return !m_listeners.empty() || !m_unixListeners.empty();
    }

    /**
     * @brief Start a TCP or SSL listener on the selected host and port.
     * @remarks A listener may use several listener threads on the same Host:port
     *          combination (requires SO_REUSEPORT, which is enabled by default).
     * @param connectionType    Listener connection type.
     * @param listenerHost      Listener host and port number.
     * @param listenerCount     Number of listener threads.
     */
    void addListener(ServerConnection::Type connectionType, const Host& listenerHost, uint16_t listenerCount = 1);

    /**
     * @brief Start a Unix-domain socket listener.
     *
     * One listener thread, always: a path can be bound by one socket at a time, so a second
     * thread would fail to bind it. Encryption is refused - a Unix-domain socket is already
     * confined to the local machine, and there is no certificate identity behind it.
     * @param connectionType    Listener connection type; must not be encrypted.
     * @param unixPath          Absolute path of the socket file.
     */
    void addUnixListener(ServerConnection::Type connectionType, const std::string& unixPath);

    /**
     * @brief Remove the Unix-domain socket listener on the given path.
     * @param unixPath          Path of the socket file.
     */
    [[maybe_unused]] void removeUnixListener(const std::string& unixPath);

    /**
     * @brief Get the Unix-domain listener paths of the server.
     */
    std::vector<std::string> unixListenerPaths() const;

    /**
     * @brief Remove the listener on the selected host and port.
     * @param listenerHost      Listener host and port number.
     */
    [[maybe_unused]] void removeListener(const Host& listenerHost);

    /**
     * @brief Get the listener hosts of the server.
     */
    std::vector<Host> listenerHosts() const;

    /**
     * @brief Set SSL keys for SSL connections (encrypted mode only).
     * @param sslKeys           SSL keys info.
     */
    void setSSLKeys(std::shared_ptr<SSLKeys> sslKeys);

    /**
     * @brief Get SSL keys for SSL connections (encrypted mode only).
     */
    std::shared_ptr<SSLKeys> getSSLKeys() const;

    /**
     * @brief Create a ServerConnection object for an accepted client connection.
     *
     * The default implementation wraps the accepted socket in a FastServerConnection.
     * Applications may override to create a custom ServerConnection-derived object.
     *
     * The handle is this function's from the moment it is called: it either ends up owned by the
     * returned connection or is closed, also when the function throws. createConnectionSocket()
     * keeps that promise for the socket it builds.
     * @param connectionType    Incoming connection type.
     * @param connectionSocket  Already accepted incoming connection's socket handle.
     * @param peer              Incoming connection address.
     */
    virtual SServerConnection createConnection(ServerConnection::Type connectionType, const SocketType connectionSocket, const sockaddr_in* peer)
    {
        const STCPSocket socket = createConnectionSocket(connectionType, connectionSocket);

        auto connection = std::make_shared<ServerConnection>(connectionType, peer);
        connection->setSocket(socket);

        return connection;
    }

    /**
     * @brief Create a ServerConnection object, told which listener accepted it.
     *
     * The accept path knows the listener host and path; the older overload above does not. The
     * default calls it, so existing overrides keep working.
     */
    virtual SServerConnection createConnection(ServerConnection::Type connectionType, const SocketType connectionSocket,
                                               const sockaddr_in* peer, const Host& listenerHost,
                                               const std::string& listenerPath)
    {
        (void) listenerHost;
        (void) listenerPath;
        return createConnection(connectionType, connectionSocket, peer);
    }

    /**
     * @brief Allow or deny an incoming connection, without the accepted socket.
     *
     * Kept for servers written against earlier SPTK releases: the three-argument form below calls
     * it, so an override of this one still decides, and a server that has never heard of the
     * PROXY protocol keeps working. New code overrides the three-argument form, which also
     * receives the accepted socket and may replace the address.
     * @param peer              Incoming connection address.
     * @param listenerHost      Listener's own host and port.
     * @return true if the connection is allowed.
     */
    virtual bool allowConnection(const sockaddr_in* /*peer*/, const Host& /*listenerHost*/)
    {
        return true;
    }

    /**
     * @brief Allow or deny an incoming connection.
     * The peer parameter is the incoming connection address; listenerHost is the local
     * host and port of the listener the connection arrived on, so that a per-listener
     * policy (such as an IP allow list) can decide without another syscall.
     *
     * An override may replace *peer with the address a PROXY protocol header advertised. The
     * replacement is the connection's address from then on: the policy in this same override
     * judges it, and the log lines, the connection object and everything that reads the address
     * later carry it. That is the only way the advertised address reaches a connection whose
     * socket belongs to the proxy - a side table keyed by the socket handle would have to be
     * invalidated on every path that closes a descriptor before the connection is built.
     * @param peer              Incoming connection address; may be replaced by an override.
     * @param listenerHost      Listener's own host and port.
     * @param connectionSocket  The accepted socket, before anything is read from it. A server
     *                          that expects a PROXY protocol header reads it here.
     * @return true if the connection is allowed.
     */
    virtual bool allowConnection(sockaddr_in* peer, const Host& listenerHost,
                                  const SocketType /*connectionSocket*/)
    {
        // No header is read here, so the address is the socket's own and is not replaced.
        return allowConnection(static_cast<const sockaddr_in*>(peer), listenerHost);
    }

    /**
     * @brief Allow or deny an incoming connection, with the identity of the listener it arrived on.
     *
     * The three-argument form above names the listener by host and port, which a Unix-domain
     * listener does not have. This form carries its path too, so a server with both kinds of
     * listener can tell them apart. The default implementation ignores the path and calls the
     * three-argument form, so an override of that one still decides.
     * @param peer              Incoming connection address; may be replaced by an override. For a
     *                          Unix-domain connection it is zeroed but for the address family.
     * @param listenerHost      Listener's own host and port; default-constructed for a Unix socket.
     * @param connectionSocket  The accepted socket, before anything is read from it.
     * @param listenerPath      Path of the Unix-domain listener, empty for a TCP listener.
     * @return true if the connection is allowed.
     */
    virtual bool allowConnection(sockaddr_in* peer, const Host& listenerHost,
                                 const SocketType connectionSocket, const std::string& /*listenerPath*/)
    {
        return allowConnection(peer, listenerHost, connectionSocket);
    }

    /**
     * @brief Stop monitoring and close a single client connection.
     * @param connection        Connection to close.
     */
    void closeConnection(const std::shared_ptr<ServerConnection>& connection);

    /**
     * @brief Stop monitoring and close all client connections.
     */
    void closeAllConnections();

    /**
     * @brief Number of currently monitored connections.
     */
    size_t connectionCount() const;

    /**
     * @brief Log a server message.
     * @param priority          Log message priority.
     * @param message           Log message.
     */
    void log(LogPriority priority, const String& message) const
    {
        if (m_logger)
        {
            m_logger->log(priority, message);
        }
    }

    /**
     * @brief Set socket events callback.
     *
     * Called by the reactor thread for every event on a monitored connection. The
     * implementation fully owns the event, including the connection lifecycle: it
     * should process available data (eventType.m_data) and tear the connection down
     * on peer hangup or error (eventType.m_hangup / eventType.m_error) using
     * closeConnection(). Failing to release a connection on hangup/error will keep
     * the level-triggered reactor re-signaling it.
     *
     * Use watchConnection() / unwatchConnection() to pause and resume monitoring (for
     * example, while a worker thread processes the connection).
     * @param eventCallback     Socket event callback.
     */
    void onSocketEvent(const SocketEventCallback<ServerConnection>& eventCallback)
    {
        m_socketEventCallback = eventCallback;
    }

    /**
     * @brief Start monitoring a connection for input events and track it.
     * @param connection        Connection to monitor.
     * @param rearm             Rearm connection (OneShot mode only).
     */
    void watchConnection(const std::shared_ptr<ServerConnection>& connection, bool rearm = false);

    /**
     * @brief Stop monitoring a connection for input events without closing it.
     * @param connection        Connection to stop monitoring.
     */
    void unwatchConnection(const std::shared_ptr<ServerConnection>& connection);

    /**
     * @return Socket events trigger mode.
     */
    SocketPoolTriggerMode getTriggerMode() const
    {
        return m_socketEvents.getTriggerMode();
    }

protected:
    /**
     * @brief Socket events callback.
     *
     * Called by the reactor thread for every event on a monitored connection. The
     * implementation fully owns the event, including the connection lifecycle: it
     * should process available data (eventType.m_data) and tear the connection down
     * on peer hangup or error (eventType.m_hangup / eventType.m_error) using
     * closeConnection(). Failing to release a connection on hangup/error will keep
     * the level-triggered reactor re-signaling it.
     *
     * Use watchConnection() / unwatchConnection() to pause and resume monitoring (for
     * example, while a worker thread processes the connection).
     * @param connection        Connection that received the event.
     * @param eventType         Event type.
     */
    virtual void socketEventCallback(const std::shared_ptr<ServerConnection>& connection, SocketEventType eventType)
    {
        if (m_socketEventCallback)
        {
            m_socketEventCallback(connection, eventType);
        }
    }

    /**
     * @brief Tune a freshly accepted connection socket.
     *
     * The default implementation enables TCP_NODELAY and switches the socket to
     * non-blocking mode (suitable for the event reactor). Override to customize,
     * for example, to keep the socket in blocking mode.
     * @param socket            Accepted connection socket.
     */
    virtual void tuneSocket(const STCPSocket& socket);

    /**
     * @brief Create the connection socket object.
     * @param connectionType Connection type.
     * @param connectionSocket Raw connection socket.
     * @return
     */
    STCPSocket createConnectionSocket(ServerConnection::Type connectionType, SocketType connectionSocket) const;

    /**
     * @brief Create the connection socket object, answering with a key set of its own.
     *
     * As above, except that an encrypted connection is loaded with @p keys rather than the keys
     * configured on the server - the per-listener TLS material case. A plain connection ignores
     * @p keys. Ownership of @p connectionSocket passes to the returned socket: it is closed
     * exactly once, here or by that socket, never by the caller.
     *
     * @param connectionType Connection type.
     * @param connectionSocket Raw connection socket.
     * @param keys The TLS material this connection answers with.
     * @return The connection socket object.
     */
    STCPSocket createConnectionSocket(ServerConnection::Type connectionType, SocketType connectionSocket,
                                      const std::shared_ptr<SSLKeys>& keys) const;

    /**
     * @brief Resolve the TLS key set for an accepted encrypted connection.
     *
     * The default uses the server's global keys. Servers with per-listener certificates override
     * this to select the listener's material before the non-blocking handshake starts.
     */
    virtual std::shared_ptr<SSLKeys> sslKeysForListener(const Host& /*listenerHost*/, const std::string& /*listenerPath*/)
    {
        return getSSLKeys();
    }

    /**
     * @brief Inspect an encrypted connection before its TLS handshake starts.
     *
     * Called on a handshake worker once the newly accepted socket becomes readable, before any
     * bytes are consumed by TLS. An override may classify the first byte - for example to answer
     * plain HTTP sent to an HTTPS listener with a redirect.
     *
     * Return true when the override has handled the connection and taken ownership of the socket
     * (closed it or wrapped it). FastTCPServer then neither uses nor closes it again. Return false
     * to leave the unread bytes untouched and let FastTCPServer perform the TLS handshake. If the
     * override throws, the socket is still owned by FastTCPServer and is closed.
     *
     * @param connectionType Incoming connection type (encrypted).
     * @param connectionSocket Accepted socket, with its first bytes still unread.
     * @param peer Incoming connection address.
     * @param listenerHost Listener host and port.
     * @param listenerPath Unix-domain listener path, empty for TCP.
     * @return true if the socket was consumed, false to continue with the TLS handshake.
     */
    virtual bool handlePreTlsConnection(ServerConnection::Type connectionType, SocketType connectionSocket,
                                        const sockaddr_in* peer, const Host& listenerHost,
                                        const std::string& listenerPath)
    {
        (void) connectionType;
        (void) connectionSocket;
        (void) peer;
        (void) listenerHost;
        (void) listenerPath;
        return false;
    }

private:
    using SListener = std::shared_ptr<FastTcpServerListener>;
    using Listeners = std::vector<SListener>;

    mutable std::mutex                                                       m_mutex;               ///< Mutex that protects listeners and keys.
    mutable ReadWriteMutex                                                   m_connectionsMutex;    ///< Mutex that protects m_connections.
    std::unordered_map<ServerConnection*, std::shared_ptr<ServerConnection>> m_connections;         ///< Connections.
    std::shared_ptr<LogEngine>                                               m_logEngine;           ///< Optional log engine.
    std::shared_ptr<Logger>                                                  m_logger;              ///< Optional logger.
    SocketEvents<ServerConnection>                                           m_socketEvents;        ///< Socket events reactor.
    std::shared_ptr<SSLKeys>                                                 m_keys;                ///< Server SSL keys.
    std::map<Host, Listeners, HostCompare>                                   m_listeners;           ///< Server listeners.
    std::map<std::string, Listeners>                                         m_unixListeners;       ///< Unix-domain listeners, keyed by path.
    SocketEventCallback<ServerConnection>                                    m_socketEventCallback; ///< Optional socket event callback.
    int                                                                      m_backlog;             ///< listen() backlog for all listener sockets.

    /**
     * @brief Accept an incoming connection (called by the listener thread).
     * @param listenerPath      Path of the Unix-domain listener, empty for a TCP listener.
     */
    void acceptIncoming(ServerConnection::Type connectionType, SocketType connectionFD, sockaddr_in peer,
                        const Host& listenerHost, const std::string& listenerPath);

    /**
     * @brief A connection accepted but not yet built, because the client has not spoken.
     */
    struct PendingConnection
    {
        ServerConnection::Type                type;     ///< What the listener it arrived on serves.
        SocketType                            socket;   ///< Accepted socket, nothing read from it.
        sockaddr_in                           peer;     ///< Copied: the caller's pointer does not outlive the call.
        std::shared_ptr<Host>                 listenerHost; ///< The listener it arrived on (copyable).
        std::string                           listenerPath; ///< Unix path; empty for TCP.
        std::chrono::steady_clock::time_point deadline; ///< When to give up on it and close it.
    };

    struct HandshakeReactor;

    /**
     * @brief Build the connection and give it to the reactor.
     */
    void buildConnection(ServerConnection::Type connectionType, SocketType connectionFD, const sockaddr_in& peer,
                         const Host& listenerHost, const std::string& listenerPath);

    /// Handshaken sockets waiting for createConnectionSocket() to pick them up, keyed by fd.
    mutable std::mutex                  m_handshakenMutex;
    mutable std::unordered_map<SocketType, STCPSocket> m_handshakenSockets;

    STCPSocket takeHandshakenSocket(SocketType connectionSocket) const;

    /// Non-blocking TLS handshake workers. Each owns a queue and polls its sockets for readiness.
    std::vector<std::shared_ptr<HandshakeReactor>> m_handshakeReactors;
    std::atomic<size_t>                            m_nextHandshakeReactor {0};
};

/**
 * @}
 */

} // namespace sptk
