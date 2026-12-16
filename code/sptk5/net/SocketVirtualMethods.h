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

#include <atomic>
#include <mutex>
#include <chrono>
#include <optional>
#include <sptk5/DateTime.h>
#include <sptk5/Exception.h>
#include <sptk5/net/Host.h>

#ifndef _WIN32

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/**
 * @brief A socket handle is an integer.
 */
using SocketType = int;
using SOCKET_ADDRESS_FAMILY = sa_family_t;

#ifdef __APPLE__
using socklen_t = int;
#endif

/**
 * @brief A value to indicate an invalid handle.
 */
#define INVALID_SOCKET (-1)

#else
#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
using socklen_t = int;
using SOCKET_ADDRESS_FAMILY = unsigned short;
using SocketType = SOCKET;
#endif

namespace sptk {
/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief Default listen() backlog: the depth of the kernel's completed-connection queue.
 *
 * Connections that finish their TCP handshake wait here until the application calls
 * accept(). If the queue is full, the kernel drops the connection (visible as
 * TcpExtListenOverflows in `nstat`) and the client sees a connect timeout, so the
 * backlog needs to cover the burst a server can receive between accept() calls -
 * not its steady-state connection count.
 *
 * 4096 matches the value of SOMAXCONN on current Linux, which is what this code passed
 * before the backlog became configurable, so the default is a no-op there. Note that
 * Windows defines SOMAXCONN as 0x7FFFFFFF ("pick a reasonable maximum"), so on Windows
 * this default is a change to a smaller, but explicit and predictable, queue.
 *
 * The kernel silently caps the effective backlog at net.core.somaxconn, so raising this
 * above that sysctl has no effect. Servers accepting at high connection rates should
 * raise both.
 */
static constexpr int DEFAULT_LISTEN_BACKLOG = 4096;

/**
 * @brief Virtual methods for the Socket class.
 *
 * All methods are not locking a mutex.
 */
class SP_EXPORT SocketVirtualMethods
{
public:

    /**
     * @brief Returned when a read should be retried (EAGAIN/EINTR): no data was read, and the
     * socket wasn't closed.
     *
     * Public because it is part of the contract of Socket::readAvailable(), which a caller that
     * must not wait uses instead of read().
     */
    static constexpr size_t RECV_RETRY = static_cast<size_t>(-1);

    /**
     * @brief Bytes already decrypted and waiting inside the socket, invisible to the kernel.
     *
     * Zero for a plain socket: everything it has is in the kernel's receive queue, and a reactor
     * that is told there is nothing left can trust that. An SSL socket can hold a decrypted record
     * of its own after a read, and a caller that stops there would wait for a readiness event that
     * never comes - the bytes are past the file descriptor already.
     */
    [[nodiscard]] virtual size_t pendingBytes() const
    {
        return 0;
    }

    /**
     * @brief Whether a short read leaves it unknown whether the socket still holds data.
     *
     * False for a plain socket: recv() returns everything the kernel has, so a read shorter than
     * the buffer means the socket is drained. True for a TLS one, which returns at most a single
     * record however large the buffer is - the rest stays in the kernel, where an edge-triggered
     * readiness mechanism will not announce it again because it never arrived twice. A reader of
     * such a socket has to go on until recvAvailableUnlocked() answers RECV_RETRY.
     */
    [[nodiscard]] virtual bool readsInRecords() const
    {
        return false;
    }

    /**
    * @brief A mode to open a socket, one of.
    */
    enum class OpenMode : uint8_t
    {
        CREATE,  ///< Only create (Typical UDP connectionless socket).
        CONNECT, ///< Connect (Typical TCP connection socket).
        BIND     ///< Bind (TCP listener).
    };

    /**
     * @brief Constructor.
     * @param domain            Socket domain type.
     * @param type              Socket type.
     * @param protocol          Protocol type.
     */
    explicit SocketVirtualMethods(SOCKET_ADDRESS_FAMILY domain = AF_INET, int32_t type = SOCK_STREAM, int32_t protocol = 0);

    /**
     * @brief Destructor.
     */
    virtual ~SocketVirtualMethods() = default;

protected:
    /**
     * @brief Opens the socket connection by address.
     * @param addr              Defines socket address/port information.
     * @param openMode          SOM_CREATE for the UDP socket, SOM_BIND for the server socket, and SOM_CONNECT for the client socket.
     * @param timeout           Connection timeout. If 0, then wait forever.
     * @param reusePort         If true, reuse port.
     * @param clientBindAddress Client binding IP address.
     * @param backlog           listen() backlog, used for OpenMode::BIND only.
     */
    void openAddressUnlocked(const sockaddr_in& addr, OpenMode openMode = OpenMode::CREATE,
                             const std::chrono::milliseconds& timeout = std::chrono::milliseconds(0),
                             bool reusePort = true, const char* clientBindAddress = nullptr,
                             int backlog = DEFAULT_LISTEN_BACKLOG);

    /**
     * @brief Opens the client socket connection by host and port.
     * @param host              The host.
     * @param openMode          Socket open mode.
     * @param blockingMode      Socket blocking (true) on non-blocking (false) mode.
     * @param timeoutMS         Connection timeout. The default is 0 (wait forever).
     * @param clientBindAddress Client binding IP address.
     */
    virtual void openUnlocked(const Host& host, OpenMode openMode, bool blockingMode,
                              const std::chrono::milliseconds& timeoutMS, const char* clientBindAddress);

    /**
     * @brief Opens the client socket connection by host and port.
     * @param address           Address and port.
     * @param openMode          Socket open mode.
     * @param blockMode         Socket blocking (true) on non-blocking (false) mode.
     * @param timeoutMS         Connection timeout, std::chrono::milliseconds. The default is 0 (wait forever).
     * @param clientBindAddress Client binding IP address.
     */
    virtual void openUnlocked(const struct sockaddr_in& address, OpenMode openMode, bool blockMode,
                              const std::chrono::milliseconds& timeoutMS, const char* clientBindAddress);

    /**
     * @brief Returns the current socket state.
     * @returns true if the socket is opened.
     */
    [[nodiscard]] virtual bool activeUnlocked() const;

    /**
     * @brief Binds the socket to port.
     * @param address           Local IP address, or NULL if any.
     * @param portNumber        The port number, or 0 if any.
     * @param reusePort         If true then set SO_REUSEPORT.
     */
    void bindUnlocked(const char* address, uint32_t portNumber, bool reusePort = false);

    /**
     * @brief Opens the server socket connection on port (binds/listens).
     * @param portNumber        The port number.
     * @param reusePort         True if the port is reused.
     * @param backlog           listen() backlog. See DEFAULT_LISTEN_BACKLOG.
     */
    void listenUnlocked(uint16_t portNumber, bool reusePort, int backlog = DEFAULT_LISTEN_BACKLOG);

    /**
     * @brief Opens the server socket on a Unix-domain socket path (binds/listens).
     *
     * A Unix-domain listener has no port and no address: the path is its whole identity, and the
     * filesystem permissions on it decide who may connect. The file is created by bind() and
     * removed again when this socket is closed, so a listener that stops does not leave a path
     * that the next start refuses as already in use. A path that exists already is not removed
     * here: bind() answers EADDRINUSE, which the caller reports together with the path.
     * @param path              Absolute path of the socket file.
     * @param backlog           listen() backlog. See DEFAULT_LISTEN_BACKLOG.
     */
    void listenUnixUnlocked(const std::string& path, int backlog = DEFAULT_LISTEN_BACKLOG);

    /**
     * @brief Close socket.
     */
    virtual void closeUnlocked();

    /**
     * @brief Shuts both directions of the connection down, without closing the descriptor.
     *
     * Unlike the rest of the *Unlocked() family, this one is meant to be called with the
     * socket's own lock not held: its whole purpose is to run before close() contends for the
     * exclusive lock. A thread parked in a blocking recv() or send() holds that lock until its
     * syscall returns, and shutdown() is what makes that happen - so taking it first would wait
     * for a wake-up that only this call can deliver.
     *
     * It does take m_descriptorMutex, which no reader ever holds. Reading the descriptor
     * atomically is not enough on its own: between the read and the syscall the number can be
     * closed by another thread and handed by the kernel to a connection accepted since, and the
     * shutdown would then land on that one.
     *
     * Errors are ignored: the descriptor may already be closed, or never have been connected
     * (a listener), and neither case is worth reporting from a teardown path.
     */
    void shutdownUnlocked() const noexcept;

    /**
     * @brief Get the socket OS handle.
     */
    SocketType getSocketFdUnlocked() const;

    /**
     * @brief Set the socket OS handle.
     */
    void setSocketFdUnlocked(SocketType socket);

    /**
     * @brief Set the host.
     * @param host              The host.
     */
    void setHostUnlocked(const Host& host);

    /**
     * @brief Return the host.
     */
    [[nodiscard]] const Host& getHostUnlocked() const;

    /**
     * @brief Return the current blocking mode state.
     * @return Current blocking mode state.
     */
    [[nodiscard]] bool getBlockingModeUnlocked() const;

    /**
     * @brief Set blockingMode mode.
     * @param blockingMode      Socket blockingMode mode flag.
     */
    void setBlockingModeUnlocked(bool blockingMode);

    /**
     * @brief Sets socket option value.
     * Throws an error if not succeeded.
     */
    void setOptionUnlocked(int level, int option, int value) const;

    /**
     * @brief Gets socket option value.
     *
     * Throws an error if not succeeded.
     */
    void getOptionUnlocked(int level, int option, int& value) const;

    /**
     * @brief Returns the number of bytes available in the socket.
     */
    [[nodiscard]] virtual size_t getSocketBytesUnlocked() const;

    /**
     * @brief Attaches the socket handle.
     * @param socketHandle      Existing socket handle.
     * @param accept            True if the socket is attached for accepting connection.
     */
    virtual void attachUnlocked(SocketType socketHandle, bool accept);

    /**
     * @brief Attach an accepted socket handle whose non-blocking mode is already set by accept4().
     */
    void attachAcceptedUnlocked(const SocketType socketHandle, const bool nonBlocking)
    {
        if (activeUnlocked())
        {
            closeUnlocked();
        }
        m_socketFd = socketHandle;
        m_blockingMode = !nonBlocking;
    }

    /**
     * @brief Detaches the socket handle, setting it to INVALID_SOCKET.
     * Closes the socket without affecting the returned socket handle.
     * @return Detached socket handle.
     */
    virtual SocketType detachUnlocked();

    /**
     * @brief Reports true if the socket is ready for reading from it.
     * @param timeout           Read timeout.
     */
    [[nodiscard]] virtual bool readyToReadUnlocked(const std::chrono::milliseconds& timeout);

    /**
     * @brief Reports true if the socket is ready for writing to it.
     * @param timeout           Write timeout.
     */
    [[nodiscard]] virtual bool readyToWriteUnlocked(const std::chrono::milliseconds& timeout);

    /**
     * @brief Reads data from the socket in regular or SSL mode.
     * @param buffer            The destination buffer.
     * @param len              The destination buffer size.
     * @returns the number of bytes read from the socket, 0 if the peer closed the
     * connection, or RECV_RETRY if the operation should be retried (EAGAIN/EINTR).
     */
    [[nodiscard]] virtual size_t recvUnlocked(uint8_t* buffer, size_t len);

    /**
     * @brief Reads data without removing it from the stream.
     *
     * Implemented with MSG_PEEK on the platforms that have it; where they do not, it throws -
     * a caller that needs peek must not get a silent destructive read instead.
     * @param buffer            The memory buffer.
     * @param size              The number of bytes to read.
     * @returns                 The number of bytes read.
     */
    [[nodiscard]] virtual size_t peekUnlocked(uint8_t* buffer, size_t len);

    /**
     * @brief Reads what is there and returns RECV_RETRY rather than waiting for more.
     *
     * recvUnlocked() is allowed to wait - the SSL one waits up to thirty seconds and then throws -
     * because its callers want their bytes. A reactor's receive pass wants the opposite, and
     * Socket::readAvailable() goes through here to get it.
     */
    [[nodiscard]] virtual size_t recvAvailableUnlocked(uint8_t* buffer, const size_t len)
    {
        return recvUnlocked(buffer, len);
    }


    /**
     * @brief Reads data from the socket.
     * @param buffer            The memory buffer.
     * @param size              The number of bytes to read.
     * @param from              The source address.
     * @returns the number of bytes read from the socket.
     */
    [[nodiscard]] virtual size_t readUnlocked(uint8_t* buffer, size_t size, sockaddr* from);

    /**
     * @brief Reads data from the socket in regular or TLS mode.
     * @param buffer            The send buffer.
     * @param len              The data length.
     * @returns the number of bytes sent to the socket.
     */
    [[nodiscard]] virtual size_t sendUnlocked(const uint8_t* buffer, size_t len);

    /**
     * @brief Writes data to the socket.
     *
     * If size is omitted, then the buffer is treated as a zero-terminated string.
     * @param buffer            The memory buffer.
     * @param size              The memory buffer size.
     * @param peer              The peer information.
     * @returns the number of bytes written to the socket.
     */
    virtual size_t writeUnlocked(const uint8_t* buffer, size_t size, const sockaddr* peer);

    /** Bound internal waits by the current absolute I/O deadline; throws when expired. */
    std::chrono::milliseconds ioWaitTimeout(const std::chrono::milliseconds& timeout) const;
    std::optional<std::chrono::steady_clock::time_point> m_ioDeadline;
    bool m_deadlineSavedBlockingMode {false};

    /**
     * @brief Bound the wait inside sendUnlocked() by an absolute deadline.
     *
     * sendUnlocked() otherwise waits up to ten seconds per attempt and loops until the peer
     * drains, so a client that stops reading parks the calling thread for as long as it likes.
     * With a deadline set, every wait inside the write is capped by the time left, and once it
     * passes the write throws TimeoutException instead. The caller owns the lock, as for the
     * rest of the *Unlocked() family.
     */
    void setWriteDeadlineUnlocked(const std::optional<std::chrono::steady_clock::time_point>& deadline)
    {
        m_writeDeadline = deadline;
    }

    /** The remaining time until the write deadline, or the whole timeout when none is set. */
    [[nodiscard]] std::chrono::milliseconds writeWaitTimeout(const std::chrono::milliseconds& timeout) const
    {
        if (!m_writeDeadline)
            return timeout;
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            *m_writeDeadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0)
            throw TimeoutException("Socket write deadline exceeded");
        return std::min(timeout, remaining);
    }

    std::optional<std::chrono::steady_clock::time_point> m_writeDeadline;

    /**
     * @brief Get socket domain type.
     */
    [[nodiscard]] int32_t getDomainUnlocked() const;

    /**
     * @brief Get socket type.
     */
    [[nodiscard]] int32_t getTypeUnlocked() const;

    /**
     * @brief Get socket protocol.
     */
    [[nodiscard]] int32_t getProtocolUnlocked() const;

private:
    std::atomic<SocketType> m_socketFd {INVALID_SOCKET}; ///< Socket OS handle. Atomic: fd() reads it
                                                         ///< locklessly while close()/attach() write it under the owner's lock.

    /**
     * @brief Serialises the two operations that read the descriptor and then hand it to the kernel.
     *
     * Reading m_socketFd atomically is not enough for shutdown() and close(): between the read and
     * the syscall another thread can close the descriptor, and the kernel can hand that number
     * straight back out to a connection accepted since. The syscall then tears down a stranger's
     * connection. Only these two hold it, for the length of one syscall each, so the thread parked
     * in recv() - which holds the socket's own lock and is what shutdown() has to wake - never
     * waits on it.
     */
    mutable std::mutex m_descriptorMutex;
    int32_t               m_domain;                      ///< Socket domain type.
    int32_t               m_type;                        ///< Socket type.
    int32_t               m_protocol;                    ///< Socket protocol.
    std::unique_ptr<Host> m_host;                        ///< Host.
    bool                  m_blockingMode {false};        ///< Blocking mode flag.
    /// Path of a Unix-domain listener this socket bound, removed by closeUnlocked(). Empty for
    /// every other socket, which owns no path in the filesystem.
    std::string           m_unixPath;
    /// Device and inode of the socket file bind() created for m_unixPath, recorded so that
    /// closeUnlocked() removes that file and not whatever now carries the same name: a path
    /// re-created by another server in the meantime must survive this socket's close. Both zero
    /// when the identity could not be read, which falls back to removing by name.
    std::uint64_t         m_unixDevice {0};
    std::uint64_t         m_unixInode {0};
};

/**
 * @brief Translates Windows socket error to corresponding errno.
 * For Linux, simply returns errno value.
 * @return errno equivalent.
 */
[[nodiscard]] SP_EXPORT int getSocketError(int nativeErrorCode = -1);

/**
 * @brief Throws socket exception with the error description retrieved from the socket state.
 * @param message           Error message.
 * @param location          Source location.
 */
[[noreturn]] SP_EXPORT void throwSocketError(const String& message, const std::source_location& location = std::source_location::current());

/**
 * @}
 */

} // namespace sptk
