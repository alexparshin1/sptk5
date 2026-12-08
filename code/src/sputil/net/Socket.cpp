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

#include <sptk5/net/Socket.h>

using namespace std;
using namespace sptk;

#ifdef _WIN32
namespace {
atomic_bool winsockInitialized(false);
}
#endif

#ifdef _WIN32
void Socket::init() noexcept
{
    if (winsockInitialized)
        return;
    winsockInitialized = true;
    WSADATA        wsaData = {};
    constexpr WORD wVersionRequested = MAKEWORD(2, 0);
    WSAStartup(wVersionRequested, &wsaData);
}

void Socket::cleanup() noexcept
{
    winsockInitialized = false;
    WSACleanup();
}
#endif

// Constructor
Socket::Socket(const SOCKET_ADDRESS_FAMILY domain, const int32_t type, const int32_t protocol)
    : SocketVirtualMethods(domain, type, protocol)
{
#ifdef _WIN32
    init();
#endif
}

Socket::~Socket()
{
    close();
}

size_t Socket::peek(uint8_t* buffer, const size_t size, const chrono::milliseconds& timeout)
{
    if (size == 0)
    {
        return 0;
    }

    // A timeout of 0 means "wait forever", as it does for the timeouts of open(). readyToRead()
    // reads 0 as "do not wait", so the wait is spelled out as an infinite poll here.
    const auto wait = timeout.count() > 0 ? timeout : chrono::milliseconds(-1);
    const auto peekWhileReady = [&]
    {
        if (!activeUnlocked())
        {
            throw ConnectionException("Socket is not active");
        }
        for (;;)
        {
            if (!readyToReadUnlocked(wait))
            {
                throw TimeoutException("Can't peek from socket: timeout");
            }
            const auto peeked = peekUnlocked(buffer, size);
            if (peeked != RECV_RETRY)
            {
                return peeked;
            }
        }
    };

    if (!fullDuplexIO())
    {
        const std::unique_lock lock(m_mutex);
        return peekWhileReady();
    }
    // Locked exactly as read() is: shared on the state, so a close() or open() cannot pull the
    // descriptor out from under the recv(), and exclusive on this direction, so this peek and a
    // reader cannot interleave and see different parts of the stream.
    const std::shared_lock stateLock(m_mutex);
    const std::lock_guard directionLock(m_readMutex);
    return peekWhileReady();
}

size_t Socket::read(Buffer& buffer, const size_t size, sockaddr* from)
{
    // Allocate before locking - it touches the buffer, not the socket.
    buffer.reserve(size);
    const auto bytes = read(buffer.data(), size, from);
    buffer.bytes(bytes);

    return bytes;
}

size_t Socket::read(String& buffer, const size_t size, sockaddr* from)
{
    // Allocate before locking - it touches the buffer, not the socket.
    buffer.resize(size);
    const auto bytes = read(bit_cast<uint8_t*>(buffer.data()), size, from);
    buffer.resize(bytes);

    return bytes;
}

size_t Socket::write(const Buffer& buffer, const sockaddr* peer)
{
    return write(buffer.data(), buffer.bytes(), peer);
}

size_t Socket::write(const String& buffer, const sockaddr* peer)
{
    return write(bit_cast<const uint8_t*>(buffer.c_str()), buffer.length(), peer);
}
