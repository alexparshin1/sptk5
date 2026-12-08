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

#include <sptk5/net/Proxy.h>
#include <sptk5/net/Socket.h>

#ifndef _WIN32

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

/**
 * @brief A socket handle is an integer.
 */
using SocketType = int;
using SOCKET_ADDRESS_FAMILY = sa_family_t;

/**
 * @brief A value to indicate an invalid handle.
 */
#define INVALID_SOCKET (-1)

#else
#include <winsock2.h>

#include <windows.h>

using socklen_t = int;
using SOCKET_ADDRESS_FAMILY = unsigned short;
#endif

namespace sptk {
/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief Generic TCP socket.
 *
 * Allows establishing a network connection
 * to the host by name and port address.
 */
class SP_EXPORT TCPSocket
    : public Socket
{
public:
    /**
    * @brief Constructor.
    * @param domain            Socket domain type.
    * @param type              Socket type.
    * @param protocol          Protocol type.
    */
    explicit TCPSocket(SOCKET_ADDRESS_FAMILY domain = AF_INET, int32_t type = SOCK_STREAM, int32_t protocol = 0);

    /**
    * @brief Destructor.
    */
    ~TCPSocket() override;

    /**
     * @brief Set proxy.
     * @param proxy             Proxy.
     */
    void setProxy(std::shared_ptr<Proxy> proxy);

    /**
     * @brief In server mode, waits for the incoming connection.
     *
     * When the incoming connection is made, it exits and returns the connection info.
     * Switches the listener socket to non-blocking mode, so a connection aborted by
     * the peer between the readiness poll and accept() returns false instead of blocking.
     * @param clientSocketFD    Connected client socket FD, or INVALID_SOCKET if not accepted.
     * @param clientInfo        Connected client address (sized for any address family).
     * @param clientInfoLength  Actual length of the returned client address.
     * @param timeout           Accept operation timeout.
     * @returns                 True if accepted a connection.
     */
    [[nodiscard]] virtual bool accept(SocketType& clientSocketFD, struct sockaddr_storage& clientInfo,
                                      socklen_t& clientInfoLength, const std::chrono::milliseconds& timeout);

protected:
    /**
     * @brief Opens the client socket connection by host and port.
     * @param host              The host.
     * @param openMode          Socket open mode.
     * @param blockingMode      Socket blocking (true) on non-blocking (false) mode.
     * @param timeout           Connection timeout. The default is 0 (wait forever).
     * @param clientBindAddress The client bind IP address.
     */
    void openUnlocked(const Host& host, OpenMode openMode, bool blockingMode,
                      const std::chrono::milliseconds& timeout, const char* clientBindAddress) override;

    /**
     * @brief Opens the client socket connection by host and port.
     * @param address           Address and port.
     * @param openMode          Socket open mode.
     * @param blockingMode      Socket blocking (true) on non-blocking (false) mode.
     * @param timeout           Connection timeout. The default is 0 (wait forever).
     * @param clientBindAddress The client bind IP address.
     */
    void openUnlocked(const struct sockaddr_in& address, OpenMode openMode, bool blockingMode,
                      const std::chrono::milliseconds& timeout, const char* clientBindAddress) override;

    /**
     * @brief Reads data from the socket.
     * @param buffer            The memory buffer.
     * @param size              The number of bytes to read.
     * @param from              An optional structure for the source address.
     * @returns the number of bytes read from the socket.
     */
    [[nodiscard]] size_t readUnlocked(uint8_t* buffer, size_t size, sockaddr* from) override;

    /**
     * @brief Reads data from the socket without removing it from the stream.
     * @param buffer            The memory buffer.
     * @param size              The number of bytes to read.
     * @returns                 The number of bytes read.
     */
    [[nodiscard]] size_t peekUnlocked(uint8_t* buffer, size_t size) override;

    /**
     * @brief Get proxy information.
     * @return.
     */
    Proxy* proxy() const
    {
        return m_proxy.get();
    }

private:
    std::shared_ptr<Proxy> m_proxy; ///< Optional proxy.
};

using STCPSocket = std::shared_ptr<TCPSocket>;

/**
 * @}
 */
} // namespace sptk
