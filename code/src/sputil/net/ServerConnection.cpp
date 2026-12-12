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

#include <sptk5/cutils>
#include <sptk5/net/FastTCPServer.h>
#include <sptk5/net/ServerConnection.h>

#ifdef _WIN32
#include <ws2tcpip.h>
#endif

using namespace std;
using namespace sptk;

size_t ServerConnection::nextSerial()
{
    static mutex  aMutex;
    static size_t serial = 0;

    const scoped_lock lock(aMutex);
    return ++serial;
}

STCPSocket ServerConnection::getSocket() const
{
    const scoped_lock lock(m_mutex);
    return m_socket;
}

STCPSocket ServerConnection::setSocket(const STCPSocket& socket)
{
    const scoped_lock lock(m_mutex);
    auto              priorSocket = m_socket;
    m_socket = socket;
    return priorSocket;
}

FastTCPServer& ServerConnection::server() const
{
    const scoped_lock lock(m_mutex);
    return *m_server;
}

ServerConnection::ServerConnection(FastTCPServer& server, const Type type, const sockaddr_in* connectionAddress)
    : m_server(&server)
    , m_serial(nextSerial())
    , m_type(type)
{
    tie(m_address, m_port) = parseAddress(connectionAddress);
}

ServerConnection::ServerConnection(const Type type, const sockaddr_in* connectionAddress)
    : m_serial(nextSerial())
    , m_type(type)
{
    tie(m_address, m_port) = parseAddress(connectionAddress);
}

std::tuple<std::string, uint16_t> ServerConnection::parseAddress(const sockaddr_in* connectionAddress)
{
    constexpr auto              maxAddressSize {128};
    array<char, maxAddressSize> address {"127.0.0.1"};
    uint16_t                    port = 0;
    if (connectionAddress)
    {
        if (connectionAddress->sin_family == AF_INET)
        {
            inet_ntop(AF_INET, &connectionAddress->sin_addr, address.data(), sizeof(address));
            port = ntohs(connectionAddress->sin_port);
        }
        else if (connectionAddress->sin_family == AF_INET6)
        {
            const auto* connectionAddress6 = bit_cast<const sockaddr_in6*>(connectionAddress);
            inet_ntop(AF_INET6, &connectionAddress6->sin6_addr, address.data(), sizeof(address));
            port = ntohs(connectionAddress6->sin6_port);
        }
#ifndef _WIN32
        else if (connectionAddress->sin_family == AF_UNIX)
        {
            // A Unix-domain connection has no peer address: the socket is confined to this machine
            // and its client is identified by SO_PEERCRED, not by a name. Reported as such rather
            // than as the "127.0.0.1:0" the default would leave in every log line.
            address = std::array<char, maxAddressSize> {"unix"};
        }
#endif
    }
    return {address.data(), port};
}

uint16_t ServerConnection::port() const
{
    return m_port;
}

void ServerConnection::close() const
{
    auto socket = getSocket();
    if (socket && socket->active())
    {
        socket->close();
    }
}
