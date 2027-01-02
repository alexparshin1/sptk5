/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
║  code review          2026-03-03                                             ║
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

#include <sptk5/Printer.h>
#include <sptk5/SystemException.h>
#include <sptk5/net/SocketVirtualMethods.h>

#ifndef _WIN32
#include <sys/ioctl.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include <fcntl.h>
#include <fstream>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <thread>
#include <sstream> // libc++

using namespace std;

namespace sptk {
SocketVirtualMethods::SocketVirtualMethods(const SOCKET_ADDRESS_FAMILY domain, const int32_t type, const int32_t protocol)
    : m_domain(domain)
    , m_type(type)
    , m_protocol(protocol)
{
}

void SocketVirtualMethods::openUnlocked(const Host&, OpenMode, bool, const chrono::milliseconds&, const char*)
{
    // Implement in derived class
}

void SocketVirtualMethods::openUnlocked(const sockaddr_in& address, const OpenMode openMode, const bool blockMode, const std::chrono::milliseconds& timeoutMS, const char* clientBindAddress)
{
    openAddressUnlocked(address, openMode, timeoutMS, true, clientBindAddress);
    setBlockingModeUnlocked(blockMode);
}

bool SocketVirtualMethods::activeUnlocked() const
{
    return m_socketFd != INVALID_SOCKET;
}

void SocketVirtualMethods::openAddressUnlocked(const sockaddr_in& addr, const OpenMode openMode,
                                               const chrono::milliseconds& timeout, const bool reusePort,
                                               const char* clientBindAddress, const int backlog)
{
    const auto timeoutMS = static_cast<int>(timeout.count());

    if (m_socketFd != INVALID_SOCKET)
    {
        closeUnlocked();
    }

    // Create a new socket
    m_socketFd = socket(m_domain, m_type, m_protocol);
    if (m_socketFd == INVALID_SOCKET)
    {
        throwSocketError("Can't create socket");
    }

    // A newly created socket is blocking. Reset the cached mode so the first
    // setBlockingModeUnlocked(false) is not skipped as an apparent no-op.
    m_blockingMode = true;

    auto result = 0;
    auto currentOperation = "connect";

#ifdef _WIN32
    struct ConnectEvent
    {
        WSAEVENT handle {WSA_INVALID_EVENT};
        ~ConnectEvent()
        {
            if (handle != WSA_INVALID_EVENT)
            {
                WSACloseEvent(handle);
            }
        }
    } connectEvent;
#endif

    switch (openMode)
    {
        case OpenMode::CONNECT:
#ifdef _WIN32
            for (int bindAttempt = 0; ; ++bindAttempt)
            {
                if (bindAttempt > 0)
                {
                    closeUnlocked();
                    m_socketFd = socket(m_domain, m_type, m_protocol);
                    if (m_socketFd == INVALID_SOCKET)
                    {
                        throwSocketError("Can't create socket");
                    }
                    m_blockingMode = true;
                }
#endif
            if (clientBindAddress != nullptr && clientBindAddress[0] != 0)
            {
                // Client sockets must not set SO_REUSEPORT: on FreeBSD it lets bind(0) hand out
                // a port already used for the same destination, and connect() then fails with
                // EADDRINUSE. The caller treats only EINPROGRESS as in progress, so that error
                // was left waiting for the connect timeout on a socket that never connected.
                bindUnlocked(clientBindAddress, 0, false);
            }

            if (timeoutMS != 0)
            {
                setBlockingModeUnlocked(false);
#ifdef _WIN32
                bool retryBind = false;
#endif
#ifdef _WIN32
                // WSAPoll can report POLLWRNORM before a non-blocking connect has actually
                // completed, and SO_CONNECT_TIME can already be 0 at that point; a setsockopt()
                // on the still-connecting socket then fails with WSAEINVAL. WSAEventSelect's
                // FD_CONNECT is the documented completion signal (success or error).
                connectEvent.handle = WSACreateEvent();
                if (connectEvent.handle == WSA_INVALID_EVENT)
                {
                    closeUnlocked();
                    throwSocketError("Can't create socket event");
                }
                if (WSAEventSelect(m_socketFd, connectEvent.handle, FD_CONNECT) != 0)
                {
                    const auto error = static_cast<int>(WSAGetLastError());
                    WSACloseEvent(connectEvent.handle);
                    connectEvent.handle = WSA_INVALID_EVENT;
                    closeUnlocked();
                    WSASetLastError(error);
                    throwSocketError("Can't select socket events");
                }
                WSAResetEvent(connectEvent.handle);
#endif
                result = connect(m_socketFd, bit_cast<const sockaddr*>(&addr), sizeof(sockaddr_in));
                if (result == -1)
                {
                    switch (getSocketError())
                    {
                        case ENETUNREACH:
                            closeUnlocked();
                            throw Exception("Network unreachable");
                        case ECONNREFUSED:
                            closeUnlocked();
                            throw Exception("Connection refused");
#ifdef _WIN32
                        case EADDRINUSE:
                            if (clientBindAddress != nullptr && clientBindAddress[0] != 0 && bindAttempt < 65535)
                            {
                                // A client source port left in TIME_WAIT on this address: take the
                                // next port from the per-address allocator instead of failing.
                                retryBind = true;
                            }
                            break;
#endif
                        default:
                            break;
                    }
                }
#ifdef _WIN32
                if (retryBind)
                {
                    WSAEventSelect(m_socketFd, nullptr, 0);
                    WSACloseEvent(connectEvent.handle);
                    connectEvent.handle = WSA_INVALID_EVENT;
                    closeUnlocked();
                    continue;
                }
#endif
                try
                {
#ifdef _WIN32
                    if (result != 0)
                    {
                        const auto deadline = chrono::steady_clock::now() + timeout;
                        for (;;)
                        {
                            const auto remaining = duration_cast<chrono::milliseconds>(
                                deadline - chrono::steady_clock::now()).count();
                            const DWORD waitMs = remaining <= 0 ? 0 :
                                remaining > static_cast<long long>(numeric_limits<DWORD>::max()) ?
                                    INFINITE : static_cast<DWORD>(remaining);
                            const DWORD wait = WSAWaitForMultipleEvents(
                                1, &connectEvent.handle, TRUE, waitMs, FALSE);
                            if (wait == WSA_WAIT_TIMEOUT)
                            {
                                throw Exception("Connection timeout");
                            }
                            if (wait == WSA_WAIT_FAILED || wait == WSA_WAIT_IO_COMPLETION)
                            {
                                throwSocketError("Can't wait for connection");
                            }
                            WSANETWORKEVENTS networkEvents {};
                            if (WSAEnumNetworkEvents(m_socketFd, connectEvent.handle, &networkEvents) != 0)
                            {
                                throwSocketError("Can't read socket events");
                            }
                            if ((networkEvents.lNetworkEvents & FD_CONNECT) == 0)
                            {
                                continue;
                            }
                            if (networkEvents.iErrorCode[FD_CONNECT_BIT] != 0)
                            {
                                const auto connectError = networkEvents.iErrorCode[FD_CONNECT_BIT];
                                if (connectError == WSAEADDRINUSE && clientBindAddress != nullptr &&
                                    clientBindAddress[0] != 0 && bindAttempt < 65535)
                                {
                                    retryBind = true;
                                    break;
                                }
                                WSASetLastError(connectError);
                                throwSocketError("Can't connect");
                            }
                            break;
                        }
                    }
                    WSAEventSelect(m_socketFd, nullptr, 0);
                    WSACloseEvent(connectEvent.handle);
                    connectEvent.handle = WSA_INVALID_EVENT;
#else
                    if (!readyToWriteUnlocked(timeout))
                    {
                        throw Exception("Connection timeout");
                    }
                    getOptionUnlocked(SOL_SOCKET, SO_ERROR, result);
                    if (result != 0)
                    {
                        throwSocketError("Can't connect");
                    }
#endif
                }
                catch (const Exception&)
                {
                    closeUnlocked();
                    throw;
                }
#ifdef _WIN32
                if (retryBind)
                {
                    closeUnlocked();
                    continue;
                }
#endif
                result = 0;
                setBlockingModeUnlocked(true);
            }
            else
            {
                // A blocking connect() can be interrupted by a signal (EINTR) well before any
                // real connection failure - observed under FastTcpServerTests.acceptRate, where
                // 8 threads opening 1000 connections concurrently hit this often enough to abort
                // the test with an uncaught exception. Retry rather than treating it as a failure.
                do
                {
                    result = connect(m_socketFd, bit_cast<const sockaddr*>(&addr), sizeof(sockaddr_in));
                } while (result == -1 && getSocketError() == EINTR);
            }
#ifdef _WIN32
                break;
            }
#endif
            break;

        case OpenMode::BIND:
            if (reusePort)
            {
                // SO_REUSEADDR lets the listener bind over a socket lingering in TIME_WAIT - for
                // example, an ephemeral client port from an earlier connection that happens to fall
                // on this well-known port - which would otherwise fail with EADDRINUSE.
                setOptionUnlocked(SOL_SOCKET, SO_REUSEADDR, 1);
#ifndef _WIN32
                // SO_REUSEPORT additionally lets several listener threads share the same port for
                // kernel-side load balancing of incoming connections. Windows has no SO_REUSEPORT;
                // there SO_REUSEADDR already covers shared binding.
                setOptionUnlocked(SOL_SOCKET, SO_REUSEPORT, 1);
#endif
            }
            currentOperation = "bind";
            result = ::bind(m_socketFd, bit_cast<const sockaddr*>(&addr), sizeof(sockaddr_in));
            if (result == 0 && m_type != SOCK_DGRAM)
            {
                result = listen(m_socketFd, backlog);
                currentOperation = "listen";
            }
            break;

        case OpenMode::CREATE:
            break;
    }

    if (result != 0)
    {
        stringstream error;
        error << "Can't " << currentOperation;
        // open(sockaddr_in) never sets m_host, so the failure path must not assume one:
        // dereferencing it here would replace the real error with a crash.
        if (m_host)
        {
            error << " to " << m_host->toString(false);
        }
        error << ". " << SystemException::osError() << ".";
        closeUnlocked();
        throw Exception(error.str());
    }
}

void SocketVirtualMethods::closeUnlocked()
{
    // The descriptor is taken out of the field rather than tested and cleared afterwards, and the
    // whole of it happens under m_descriptorMutex. Two threads closing the same socket is routine
    // - the reactor sees a hangup while a worker's write fails - and without both of those, the
    // first close frees the number while the second is still about to use it. The number is then
    // whatever the kernel has handed it to since, which on a busy listener is a connection
    // accepted microseconds ago.
    //
    // Written as hardening while hunting a defect that turned out to be elsewhere (OpenSSL's
    // per-thread error queue, see SSLSocket::sslRead); this race was never caught firing. It is
    // closed by construction rather than by evidence.
    const std::scoped_lock lock(m_descriptorMutex);
    if (const auto socketFd = m_socketFd.exchange(INVALID_SOCKET); socketFd != INVALID_SOCKET)
    {
#ifndef _WIN32
        // Socket::close() already woke any thread parked in a blocking call with shutdown()
        // before taking the socket lock; a second shutdown here was a syscall per close that
        // changed nothing. The direct closeUnlocked() callers are error paths with no waiter.
        close(socketFd);
#else
        closesocket(socketFd);
#endif
    }

#ifndef _WIN32
    // A Unix-domain listener owns its path in the filesystem: the file exists for as long as the
    // socket is bound, and a later start refuses an existing one rather than removing a file it
    // did not create. Removing it here is what makes stop-then-start work without an operator
    // deleting the file by hand - and what keeps a stale file from a crashed run visible, because
    // a crash never reaches this code.
    if (!m_unixPath.empty())
    {
        // Only the file this socket created. A path that another process has since re-created -
        // a server that came up over this one's crash - is a live listener, and unlinking it by
        // name would take that server off the air. The identity is the device and inode read
        // when bind() made the file; a stat that no longer matches that pair is not ours.
        struct stat status = {};
        const bool  identified = m_unixInode != 0;
        const bool  ours = !identified ||
                          (::stat(m_unixPath.c_str(), &status) == 0 &&
                           static_cast<std::uint64_t>(status.st_dev) == m_unixDevice &&
                           static_cast<std::uint64_t>(status.st_ino) == m_unixInode);
        if (ours)
        {
            (void) ::unlink(m_unixPath.c_str());
        }
        m_unixPath.clear();
        m_unixDevice = 0;
        m_unixInode = 0;
    }
#endif
}

void SocketVirtualMethods::shutdownUnlocked() const noexcept
{
    // Under m_descriptorMutex, so the number cannot be closed and recycled between the read below
    // and the syscall that uses it - which would send FIN down a connection this socket has
    // nothing to do with. Not the socket's own lock: the thread this call exists to wake is
    // holding that one, parked in recv().
    const std::scoped_lock lock(m_descriptorMutex);
    const SocketType       socketFd = m_socketFd.load();
    if (socketFd == INVALID_SOCKET)
    {
        return;
    }
#ifndef _WIN32
    (void) shutdown(socketFd, SHUT_RDWR);
#else
    (void) shutdown(socketFd, SD_BOTH);
#endif
}

SocketType SocketVirtualMethods::getSocketFdUnlocked() const
{
    return m_socketFd;
}

void SocketVirtualMethods::setSocketFdUnlocked(const SocketType socket)
{
    m_socketFd = socket;
}

void SocketVirtualMethods::setHostUnlocked(const Host& host)
{
    m_host = make_unique<Host>(host);
}

const Host& SocketVirtualMethods::getHostUnlocked() const
{
    if (!m_host)
    {
        throw Exception("Host is not set");
    }
    return *m_host;
}

bool SocketVirtualMethods::getBlockingModeUnlocked() const
{
    return m_blockingMode;
}

void SocketVirtualMethods::setBlockingModeUnlocked(const bool blockingMode)
{
    static const String errorMessage("Can't set socket blockingMode mode");

    if (m_blockingMode == blockingMode)
    {
        return;
    }
#ifdef _WIN32
    u_long arg = blockingMode ? 0 : 1;
    if (const int result = ioctlsocket(m_socketFd, FIONBIO, &arg);
        result != 0)
    {
        throwSocketError(errorMessage);
    }
#else
    auto flags = fcntl(m_socketFd, F_GETFL);
    if ((flags & O_NONBLOCK) == O_NONBLOCK)
    {
        flags -= O_NONBLOCK;
    }

    if (!blockingMode)
    {
        flags |= O_NONBLOCK;
    }

    if (const auto result = fcntl(m_socketFd, F_SETFL, flags);
        result != 0)
    {
        throwSocketError(errorMessage);
    }
#endif

    m_blockingMode = blockingMode;
}

#ifdef _WIN32
#define VALUE_TYPE(val) bit_cast<char*>((val))
#else
#define VALUE_TYPE(val) bit_cast<void*>((val))
#endif

void SocketVirtualMethods::setOptionUnlocked(const int level, const int option, int value) const
{
    constexpr socklen_t optionLen = sizeof(int);
    if (setsockopt(m_socketFd, level, option, VALUE_TYPE(&value), optionLen) != 0)
    {
        throwSocketError("Can't set socket option");
    }
}

void SocketVirtualMethods::getOptionUnlocked(const int level, const int option, int& value) const
{
    socklen_t len = sizeof(int);
    if (getsockopt(m_socketFd, level, option, VALUE_TYPE(&value), &len) != 0)
    {
        throwSocketError("Can't get socket option");
    }
}

size_t SocketVirtualMethods::getSocketBytesUnlocked() const
{
    uint32_t bytes = 0;
    if (
#ifdef _WIN32
        const int32_t result = ioctlsocket(m_socketFd, FIONREAD, bit_cast<u_long*>(&bytes));
#else
        const auto result = ioctl(m_socketFd, FIONREAD, &bytes);
#endif
        result < 0)
    {
        return 0;
    }
    return bytes;
}

void SocketVirtualMethods::attachUnlocked(const SocketType socketHandle, bool)
{
    if (activeUnlocked())
    {
        closeUnlocked();
    }
    m_socketFd = socketHandle;

    // A descriptor returned by accept(), or handed over by a proxy, is blocking: neither
    // Linux nor Windows propagates O_NONBLOCK to it. Reset the cached mode to match, or the
    // first setBlockingModeUnlocked(false) is skipped as an apparent no-op and the socket
    // silently stays blocking - which then parks a reader in recv() while it holds the lock.
    m_blockingMode = true;
}

SocketType SocketVirtualMethods::detachUnlocked()
{
    const SocketType socketFd = m_socketFd.load();
    m_socketFd = INVALID_SOCKET;
    closeUnlocked();
    return socketFd;
}

// Guarded exactly as its only caller in bindUnlocked() is: IP_BIND_ADDRESS_NO_PORT is Linux-only,
// and without it this helper is dead code that -Wall reports as an unused function on FreeBSD.
#if !defined(_WIN32) && defined(IP_BIND_ADDRESS_NO_PORT)
namespace {

// IP_LOCAL_PORT_RANGE arrived in Linux 6.3. Define it when the build host's headers are
// older: the option number is ABI, and an older kernel just answers ENOPROTOOPT.
#ifndef IP_LOCAL_PORT_RANGE
constexpr int IP_LOCAL_PORT_RANGE = 51;
#endif

/// @brief Reads net.ipv4.ip_local_port_range, packed the way IP_LOCAL_PORT_RANGE wants it:
/// low port in the low 16 bits, high port in the high 16 bits.
/// @returns Packed range, or 0 if it could not be read or made no sense.
uint32_t localPortRange()
{
    static const uint32_t range = []() -> uint32_t
    {
        unsigned low = 0;
        unsigned high = 0;
        if (ifstream file("/proc/sys/net/ipv4/ip_local_port_range"); file >> low >> high)
        {
            if (low > 0 && high >= low && high <= 65535)
            {
                return static_cast<uint32_t>(high) << 16U | static_cast<uint32_t>(low);
            }
        }
        return 0;
    }();
    return range;
}

} // namespace
#endif

void SocketVirtualMethods::bindUnlocked(const char* address, const uint32_t portNumber, const bool reusePort)
{
    if (m_socketFd == INVALID_SOCKET)
    {
        // Create a new socket
        m_socketFd = socket(m_domain, m_type, m_protocol);
        if (m_socketFd == INVALID_SOCKET)
        {
            throwSocketError("Can't create socket");
        }

        // A newly created socket is blocking; keep the cached mode in step, as
        // openAddressUnlocked() does.
        m_blockingMode = true;
    }

    sockaddr_in addr = {};
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = static_cast<SOCKET_ADDRESS_FAMILY>(m_domain);

    if (address == nullptr)
    {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    else
    {
        addr.sin_addr.s_addr = inet_addr(address);
    }

    addr.sin_port = htons(static_cast<uint16_t>(portNumber));

#ifdef _WIN32
    if (portNumber == 0 && address != nullptr && m_type == SOCK_STREAM)
    {
        // Windows lets bind(port 0) pick only a globally unique port across all local addresses,
        // so 29 source addresses still share one dynamic range and a 100K/500K run runs out of
        // ports - and TIME_WAIT ports are handed out again and then fail asynchronously at
        // connect(). Binding an explicit port to a specific source address is independent per
        // address on Windows. Cycle through the range per address and let the caller retry when
        // the chosen port is still in TIME_WAIT.
        static std::mutex                                 portMutex;
        static std::unordered_map<std::string, uint32_t> nextPorts;
        constexpr uint32_t firstClientPort = 10000;
        constexpr uint32_t lastClientPort = 65535;
        constexpr uint32_t clientPortCount = lastClientPort - firstClientPort + 1;
        uint32_t candidate = firstClientPort;
        int      lastError = 0;
        {
            const std::lock_guard lock(portMutex);
            auto [it, inserted] = nextPorts.try_emplace(address, 0);
            if (inserted)
            {
                // Start away from the range a previous process likely left in TIME_WAIT.
                const uint32_t seed = static_cast<uint32_t>(
                    GetTickCount64() ^ (static_cast<uint64_t>(GetCurrentProcessId()) * 2654435761ULL));
                it->second = firstClientPort + seed % clientPortCount;
            }
            for (uint32_t attempt = 0; attempt < clientPortCount; ++attempt)
            {
                candidate = it->second;
                it->second = candidate >= lastClientPort ? firstClientPort : candidate + 1;
                addr.sin_port = htons(static_cast<uint16_t>(candidate));
                if (::bind(m_socketFd, bit_cast<sockaddr*>(&addr), sizeof(addr)) == 0)
                {
                    return;
                }
                lastError = static_cast<int>(WSAGetLastError());
                if (lastError != WSAEADDRINUSE && lastError != WSAEACCES && lastError != WSAEINVAL)
                {
                    break;
                }
            }
        }
        if (lastError != 0)
        {
            WSASetLastError(lastError);
        }
        throwSocketError("Can't bind socket to port " + to_string(candidate));
    }
#endif

    if (reusePort)
    {
#ifdef _WIN32
        setOptionUnlocked(SOL_SOCKET, SO_REUSEADDR, 1);
#else
        setOptionUnlocked(SOL_SOCKET, SO_REUSEPORT, 1);
#endif
    }

#if !defined(_WIN32) && defined(IP_BIND_ADDRESS_NO_PORT)
    if (portNumber == 0)
    {
        // Binding a source address with port 0 - "this address, any port" - is the client
        // case: pick the local interface, don't care which port. Left alone, the kernel
        // must choose the port during bind(), before it knows the destination, so it has
        // to prove (address, port) is free against every other binding by walking the
        // bhash2 conflict chains. Those chains grow with the number of bound sockets, so
        // each connect costs O(chain length) - quadratic overall.
        //
        // Measured on a 1M-connection run: inet_bind2_bucket_match_addr_any and its
        // callers went from ~8% of client CPU at 500K connections to ~95% at 950K, and
        // the connect rate collapsed from 5000/s to ~70/s.
        //
        // IP_BIND_ADDRESS_NO_PORT defers port selection to connect(), where the full
        // 4-tuple is known and the cheap __inet_check_established path applies - and it
        // lets the same port be reused toward different destinations.
        //
        // Deliberately not setOptionUnlocked(): that throws on failure, which would turn a
        // kernel that does not support the option into a failed bind. This is an
        // optimisation, not a requirement - ignore the result and carry on.
        constexpr int enable = 1;
        (void) ::setsockopt(m_socketFd, IPPROTO_IP, IP_BIND_ADDRESS_NO_PORT, &enable, sizeof(enable));

        // Second half of the same problem. __inet_hash_connect() walks candidate ports
        // with a step of 2, taking only one parity - the other half is left to
        // bind()-time allocation - so IP_BIND_ADDRESS_NO_PORT on its own can reach only
        // 32256 of the 64512 ports per source address. Setting IP_LOCAL_PORT_RANGE, to
        // whatever the netns range already is, flips that step to 1 and makes the whole
        // range reachable.
        //
        // Measured from a single source address: without this the connect rate holds
        // ~135000/s up to 32245 connections and then collapses to ~740/s, because every
        // later connect scans the whole exhausted parity before trying the other one.
        // With it, 60000 connections from one address stay at ~126000/s.
        //
        // The parity split exists to stop connect() and bind(0) competing for the same
        // ports. Taking the full range is the right trade for a socket that only ever
        // allocates at connect() time - exactly the portNumber == 0 case here.
        if (const uint32_t range = localPortRange(); range != 0)
        {
            (void) ::setsockopt(m_socketFd, IPPROTO_IP, IP_LOCAL_PORT_RANGE, &range, sizeof(range));
        }
    }
#endif

    if (::bind(m_socketFd, bit_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
    {
        throwSocketError("Can't bind socket to port " + to_string(portNumber));
    }
}

void SocketVirtualMethods::listenUnixUnlocked(const std::string& path, const int backlog)
{
#ifdef _WIN32
    throw Exception("Unix-domain sockets are not available on Windows");
#else
    if (path.empty())
    {
        throw Exception("Unix-domain socket path is empty");
    }

    if (m_socketFd != INVALID_SOCKET)
    {
        closeUnlocked();
    }

    // AF_UNIX whatever m_domain says: this socket is a Unix-domain listener, and the domain it
    // was constructed with belongs to the TCP side of the API. The descriptor is the only thing
    // the rest of the class uses, and accept()/recv()/poll() on it do not care about the domain.
    m_socketFd = socket(AF_UNIX, m_type, 0);
    if (m_socketFd == INVALID_SOCKET)
    {
        throwSocketError("Can't create Unix-domain socket");
    }

    m_blockingMode = true;

    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path))
    {
        closeUnlocked();
        throw Exception("Unix-domain socket path is too long (at most " +
                        to_string(sizeof(address.sun_path) - 1) + " bytes): " + path);
    }
    memcpy(address.sun_path, path.c_str(), path.size());

    if (::bind(m_socketFd, bit_cast<sockaddr*>(&address), sizeof(address)) != 0)
    {
        const auto error = getSocketError();
        closeUnlocked();
        if (error == EADDRINUSE)
        {
            throw Exception("Unix-domain socket path already exists: " + path);
        }
        throw Exception("Can't bind Unix-domain socket to " + path + "; " + strerror(error));
    }

    // From here the file exists and is this socket's: recorded before listen(), so that a listen()
    // that fails removes it in closeUnlocked() instead of leaving a path the next start refuses as
    // already in use. The identity is read now, while nothing else can have replaced the file.
    m_unixPath = path;
    struct stat status = {};
    if (::stat(path.c_str(), &status) == 0)
    {
        m_unixDevice = static_cast<std::uint64_t>(status.st_dev);
        m_unixInode = static_cast<std::uint64_t>(status.st_ino);
    }

    if (::listen(m_socketFd, backlog) != 0)
    {
        const auto error = getSocketError();
        closeUnlocked();
        throw Exception("Can't listen on Unix-domain socket " + path + "; " + strerror(error));
    }
#endif
}

void SocketVirtualMethods::listenUnlocked(const uint16_t portNumber, const bool reusePort, const int backlog)
{
    if (portNumber != 0)
    {
        m_host = make_unique<Host>(getHostUnlocked().hostname(), portNumber);
    }

    sockaddr_in address = {};

    memset(&address, 0, sizeof(address));
    address.sin_family = static_cast<SOCKET_ADDRESS_FAMILY>(m_domain);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(getHostUnlocked().port());

    // The address the host names, and not every address on the machine. This used to bind
    // INADDR_ANY whatever the host said, which made "listen on 127.0.0.1" mean "listen
    // everywhere" - the one mistake in that direction that cannot be noticed by testing, because
    // everything a wider binding was meant to exclude still works. A host that names no address
    // of its own - "0.0.0.0", or one that resolved to nothing - still means every address, and
    // still gets INADDR_ANY.
    if (const auto& host = getHostUnlocked();
        m_domain == AF_INET && host.family() == AF_INET)
    {
        sockaddr_in hostAddress = {};
        host.getAddress(hostAddress);
        address.sin_addr = hostAddress.sin_addr;
    }

    openAddressUnlocked(address, OpenMode::BIND, chrono::milliseconds(0), reusePort, nullptr, backlog);
}

#if (__FreeBSD__ | __OpenBSD__)
constexpr int CONNECTION_CLOSED = POLLHUP;
#else
#ifdef _WIN32
constexpr int CONNECTION_CLOSED = POLLHUP;
#else
constexpr auto CONNECTION_CLOSED = POLLRDHUP | POLLHUP;
#endif
#endif

chrono::milliseconds SocketVirtualMethods::ioWaitTimeout(const chrono::milliseconds& timeout) const
{
    if (!m_ioDeadline)
        return timeout;
    const auto remaining = chrono::duration_cast<chrono::milliseconds>(
        *m_ioDeadline - chrono::steady_clock::now());
    if (remaining.count() <= 0)
        throw TimeoutException("Socket I/O deadline exceeded");
    return timeout.count() < 0 ? remaining : min(timeout, remaining);
}

bool SocketVirtualMethods::readyToReadUnlocked(const chrono::milliseconds& timeout)
{
    const auto timeoutMS = static_cast<int>(ioWaitTimeout(timeout).count());

    if (m_socketFd == INVALID_SOCKET)
    {
        return false;
    }

#ifdef _WIN32
    WSAPOLLFD fdArray {};
    fdArray.fd = m_socketFd;
    fdArray.events = POLLRDNORM;
    switch (WSAPoll(&fdArray, 1, timeoutMS))
    {
        case 0:
            return false;
        case 1:
            if (fdArray.revents & POLLRDNORM)
            {
                return true;
            }
            if (fdArray.revents & CONNECTION_CLOSED)
            {
                throw ConnectionException("Connection closed");
            }
            break;
        default:
            throw ConnectionException("Connection closed");
    }
    return false;
#else
    pollfd pfd = {};

    pfd.fd = m_socketFd;
    pfd.events = POLLIN;
    const auto result = poll(&pfd, 1, timeoutMS);

    if (result < 0)
    {
        throwSocketError("Can't read from socket");
    }

    if (result == 1 && (pfd.revents & (CONNECTION_CLOSED | POLLERR | POLLNVAL)) != 0)
    {
        throw ConnectionException("Connection closed");
    }

    return result != 0;
#endif
}

bool SocketVirtualMethods::readyToWriteUnlocked(const chrono::milliseconds& timeout)
{
    const auto timeoutMS = static_cast<int>(ioWaitTimeout(timeout).count());

    // A closed socket is never ready, and asking the OS about it is worse than useless:
    // WSAPoll() on INVALID_SOCKET falls into the error branch below and reports an unrelated
    // error code. readyToReadUnlocked() guards the same way.
    if (m_socketFd == INVALID_SOCKET)
    {
        return false;
    }

#ifdef _WIN32
    WSAPOLLFD fdArray {};
    fdArray.fd = m_socketFd;
    fdArray.events = POLLWRNORM;
    switch (WSAPoll(&fdArray, 1, timeoutMS))
    {
        case 0:
            return false;
        case 1:
            if (fdArray.revents & POLLWRNORM)
            {
                return true;
            }
            if (fdArray.revents & POLLHUP)
            {
                throw ConnectionException("Connection closed");
            }
            break;
        default:
            throwSocketError("WSAPoll error");
    }
    return false;
#else
    pollfd pfd = {};
    pfd.fd = m_socketFd;
    pfd.events = POLLOUT;
    const auto result = poll(&pfd, 1, timeoutMS);
    if (result < 0)
    {
        throwSocketError("Can't read from socket");
    }

    if (result == 1 && (pfd.revents & CONNECTION_CLOSED) != 0)
    {
        throw Exception("Connection closed");
    }

    return result != 0;
#endif
}

size_t SocketVirtualMethods::recvUnlocked(uint8_t* buffer, const size_t len)
{
    const int result = recv(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(len), 0);
    if (result == -1)
    {
        if (const auto error = getSocketError();
            error == EAGAIN || error == EINTR || error == EINPROGRESS)
        {
            return RECV_RETRY;
        }
        throwSocketError("Can't read from socket");
    }
    return static_cast<size_t>(result);
}

size_t SocketVirtualMethods::peekUnlocked(uint8_t* buffer, const size_t len)
{
#if defined(MSG_PEEK)
    // A peek never removes bytes from the stream, so the caller can decide how much of it is
    // its own protocol's before it consumes any. EAGAIN/EINTR retry through the same loop as
    // recvUnlocked(): a peek is a readiness question dressed as a read.
    const int result = recv(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(len), MSG_PEEK);
    if (result == -1)
    {
        if (const auto error = getSocketError();
            error == EAGAIN || error == EINTR)
        {
            return RECV_RETRY;
        }
        throwSocketError("Can't peek from socket");
    }
    return static_cast<size_t>(result);
#else
    throwSocketError("This platform does not support peeking from a socket");
#endif
}

size_t SocketVirtualMethods::readUnlocked(uint8_t* buffer, const size_t size, sockaddr* from)
{
    if (size == 0)
    {
        return 0;
    }

#ifndef _WIN32
    ssize_t bytes;
#else
    int bytes;
#endif

    if (from != nullptr)
    {
        socklen_t fromLength = sizeof(sockaddr_in);
        bytes = recvfrom(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(size), 0,
                         bit_cast<sockaddr*>(from), &fromLength);
    }
    else
    {
        bytes = recv(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(size), 0);
    }

    if (bytes == -1)
    {
        throwSocketError("Can't read from socket");
    }

    return static_cast<size_t>(bytes);
}

size_t SocketVirtualMethods::sendUnlocked(const uint8_t* buffer, const size_t len)
{
    while (true)
    {
        (void) ioWaitTimeout(0ms);
#ifdef _WIN32
        auto res = send(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(len), 0);
#else
        auto res = send(m_socketFd, bit_cast<char*>(buffer), static_cast<int32_t>(len), MSG_NOSIGNAL);
#endif
        if (res == -1)
        {
            if (m_socketFd == INVALID_SOCKET)
            {
                throwSocketError("Socket is closed");
            }
            if (auto error = getSocketError();
                error == EAGAIN || error == EINTR || error == EINPROGRESS)
            {
                // The wait is capped by the write deadline when one is set, so a peer that stops
                // reading cannot park this thread forever; without one the wait is the old ten
                // seconds per attempt.
                if (!readyToWriteUnlocked(writeWaitTimeout(10s)))
                {
                    throw ConnectionException("Can't write to socket: timeout");
                }
                continue;
            }
            throwSocketError("Can't write to socket");
        }
        return res;
    }
}

size_t SocketVirtualMethods::writeUnlocked(const uint8_t* buffer, size_t size, const sockaddr* peer)
{
    const auto* ptr = buffer;

    if (static_cast<int>(size) == -1)
    {
        size = strlen(bit_cast<const char*>(buffer));
    }

    const auto total = size;
    auto       remaining = static_cast<ssize_t>(size);
    while (remaining > 0)
    {
        ssize_t bytes;
        if (peer != nullptr)
        {
            // UDP socket
#ifdef _WIN32
            bytes = sendto(m_socketFd, bit_cast<const char*>(ptr), remaining, 0,
                           bit_cast<const sockaddr*>(peer),
                           sizeof(sockaddr_in));
#else
            bytes = sendto(m_socketFd, bit_cast<const char*>(ptr), remaining, MSG_NOSIGNAL,
                           bit_cast<const sockaddr*>(peer),
                           sizeof(sockaddr_in));
#endif
            if (bytes == -1)
            {
                throwSocketError("Can't write to socket");
            }
        }
        else
        {
            bytes = static_cast<int>(sendUnlocked(ptr, remaining));
        }

        remaining -= bytes;
        ptr += bytes;
    }
    return total;
}

int32_t SocketVirtualMethods::getDomainUnlocked() const
{
    return m_domain;
}

int32_t SocketVirtualMethods::getTypeUnlocked() const
{
    return m_type;
}

int32_t SocketVirtualMethods::getProtocolUnlocked() const
{
    return m_protocol;
}

int getSocketError(int nativeErrorCode)
{
#ifdef _WIN32
    switch (nativeErrorCode == -1 ? WSAGetLastError() : nativeErrorCode)
    {
        case 0:
            return 0;
        case WSA_INVALID_HANDLE:
        case WSAEBADF:
            return EBADF;
        case WSAENOTSOCK:
            return ENOTSOCK;
        case WSAENOTCONN:
            return ENOTCONN;
        case WSAENETUNREACH:
            return ENETUNREACH;
        case WSAECONNABORTED:
            return ECONNABORTED;
        case WSAECONNRESET:
            return ECONNRESET;
        case WSAECONNREFUSED:
            return ECONNREFUSED;
        case WSAEWOULDBLOCK:
        case EINPROGRESS:
            return EAGAIN;
        case WSAEADDRINUSE:
            return EADDRINUSE;
        case WSAEACCES:
            return EACCES;
        case WSAEADDRNOTAVAIL:
            return EADDRNOTAVAIL;
        case WSAETIMEDOUT:
            return ETIMEDOUT;
        case WSAENOBUFS:
            return ENOBUFS;
        case WSAEHOSTUNREACH:
            return EHOSTUNREACH;
        case WSAENETDOWN:
            return ENETDOWN;
        default:
            break;
    }
    return EBADF;
#else
    return errno;
#endif
}

void throwSocketError(const String& message, const std::source_location& location)
{
    string errorStr;

#ifdef _WIN32
    constexpr int               maxMessageSize {256};
    array<char, maxMessageSize> buffer {};

    const auto windowsSocketError = static_cast<int>(WSAGetLastError());
    if (windowsSocketError != 0)
    {
        FormatMessage(
            FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, windowsSocketError, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buffer.data(), maxMessageSize, nullptr);
        errorStr = buffer.data();
    }

    int error = getSocketError(windowsSocketError);
#else
    auto error = errno;
    // strerror_r() doesn't work here
    errorStr = strerror(errno);
#endif
    switch (error)
    {
        case ENOTCONN:
            throw ConnectionException(message + ": Connection is not open", location);
        case EPIPE:
        case EBADF:
            throw ConnectionException(message + ": Connection is closed", location);
        case ECONNABORTED:
        case ECONNRESET:
            throw ConnectionException(message + ": Connection is terminated", location);
        case ECONNREFUSED:
            throw ConnectionException(message + ": Connection is refused", location);
        case EAGAIN:
        case EINPROGRESS:
            throw RepeatOperationException(message + ": " + errorStr, location);
        case EMFILE:
            throw ConnectionException(message + ": Too many open files", location);
        default:
            break;
    }

    // Nothing is written to stderr here. A diagnostic that only reaches the terminal - no engine,
    // no level, no prefix - turns a caller's handled failure into noise on its own output: it
    // surfaced as "ERRNO is 95" on every non-TCP socket asking for a TCP option, from a failure
    // the caller had already decided to ignore. The exception below, when there is one, says it.

    if (!errorStr.empty())
    {
        throw ConnectionException(message + ": " + errorStr, location);
    }
    throw ConnectionException(message + ": Unknown error", location);
}

} // namespace sptk
