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

#include "WSServices.h"
#include "sptk5/Stopwatch.h"
#include <sptk5/net/ServerConnection.h>
#include <sptk5/threads/Runable.h>
#include <sptk5/wsdl/WSRequest.h>
#include <sptk5/wsdl/protocol/WSStaticHttpProtocol.h>
#include <sptk5/wsdl/protocol/WSWebServiceProtocol.h>
#include <sptk5/wsdl/protocol/WSWebSocketsProtocol.h>

#include <utility>

namespace sptk {
class FastTCPServer;

/**
 * @brief Web service server connection.
 *
 * A server connection whose input events are delivered by the FastTCPServer
 * reactor; each request is processed by a WSServerThread worker.
 */
class SP_EXPORT WSConnection
    : public ServerConnection
    , public Runable
{
public:
    class Paths
    {
    public:
        String htmlIndexPage;
        String wsRequestPage;
        String staticFilesDirectory;

        Paths(String htmlIndexPage, String wsRequestPage, String staticFilesDirectory)
            : htmlIndexPage(std::move(htmlIndexPage))
            , wsRequestPage(std::move(wsRequestPage))
            , staticFilesDirectory(std::move(staticFilesDirectory))
        {
        }

        Paths(const Paths& other) = default;
        Paths(Paths&& other) noexcept = default;
    };

    struct Options
    {
        Paths      paths;
        bool       encrypted {false};
        bool       allowCors {false};
        bool       keepAlive {false};
        bool       suppressHttpStatus {false};
        LogDetails logDetails;

        explicit Options(Paths paths, bool encrypted = false)
            : paths(std::move(paths))
            , encrypted(encrypted)
        {
        }
    };

    /**
     * @brief Constructor.
     * @param server            Server object.
     * @param connectionAddress Incoming connection address.
     * @param services          Web services.
     * @param logEngine         Logger engine.
     * @param options           Connection options.
     * @param workerThread      Worker thread.
     */
    WSConnection(FastTCPServer& server, const sockaddr_in* connectionAddress, WSServices& services, LogEngine& logEngine,
                 Options options, const std::shared_ptr<Thread>& workerThread);

    /**
     * @brief Destructor.
     */
    ~WSConnection() override = default;

    /**
     * @brief Thread function.
     */
    void run() override;

    /**
     * @brief Get hangup state.
     */
    [[maybe_unused]] bool isHangup() const;

    /**
     * @brief Set hangup state: read the data and close the connection.
     */
    void setHangup();

    [[nodiscard]] std::shared_ptr<Thread> getWorkerThread() const;

    static bool reviewHeaders(const String& requestType, HttpHeaders& headers);

private:
    FastTCPServer&          m_server;
    WSServices&             m_services;
    Logger                  m_logger;
    Options                 m_options;
    bool                    m_isHangup;
    std::shared_ptr<Thread> m_workerThread;

    void respondToOptions(const HttpHeaders& headers) const;

    bool handleHttpProtocol(const String& requestType, URL& url, String& protocolName, const HttpHeaders& headers) const;

    /// The accepted peer address, or the loopback proxy's Remote-Ip header value when that peer is local.
    String clientAddress(const HttpReader& httpReader) const;

    void logConnectionDetails(const Stopwatch& requestStopWatch, const HttpReader& httpReader,
                              const RequestInfo& requestInfo) const;

    void processSingleConnection() const;
};

/**
 * @brief WS server connection.
 */
class SP_EXPORT WSSSLConnection
    : public WSConnection
{
public:
    /**
     * @brief Constructor.
     * @param server            TCP server.
     * @param connectionSocket  Incoming connection socket, accepted by accept() function.
     * @param addr              Incoming connection info.
     * @param services          Registered services to process incoming connection.
     * @param logEngine         Log engine.
     * @param options           Connection options.
     * @param workerThread      Worker thread.
     */
    WSSSLConnection(FastTCPServer& server, SocketType connectionSocket, const sockaddr_in* addr, WSServices& services,
                    LogEngine& logEngine, const Options& options, const std::shared_ptr<Thread>& workerThread);

    /**
     * @brief Constructor for a socket already prepared by FastTCPServer.
     * @param server            TCP server.
     * @param connectionSocket  Accepted connection socket, including an asynchronously handshaken TLS socket.
     * @param addr              Incoming connection info.
     * @param services          Registered services to process incoming connection.
     * @param logEngine         Log engine.
     * @param options           Connection options.
     * @param workerThread      Worker thread.
     */
    WSSSLConnection(FastTCPServer& server, STCPSocket connectionSocket, const sockaddr_in* addr, WSServices& services,
                    LogEngine& logEngine, const Options& options, const std::shared_ptr<Thread>& workerThread);

    /**
     * @brief Destructor.
     */
    ~WSSSLConnection() override = default;
};

} // namespace sptk
