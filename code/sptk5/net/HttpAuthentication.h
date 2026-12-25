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

#include <sptk5/JWT.h>

namespace sptk {
/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief HTTP authentication data that is passed through.
 * Authentication header of HTTP request.
 * Only Basic and Bearer authentication types are currently supported.
 * The data is parsed upon the first getData() call.
 *
 * A request without an Authorization header still has an instance with type EMPTY, so a service
 * handler can read the client's address (remoteAddress()) for that request as well.
 */
class SP_EXPORT HttpAuthentication
{
public:
    /**
     * @brief HTTP authentication type.
     */
    enum class Type : uint8_t
    {
        UNDEFINED,
        EMPTY,
        BASIC,
        BEARER,
        DIGEST,
        HOBA,
        MUTUAL,
        AWS4_HMAC_SHA256
    };

    /**
     * @brief Constructor.
     * @param authenticationHeader  Authentication HTTP header content.
     */
    explicit HttpAuthentication(String authenticationHeader);

    /**
     * @brief Constructor.
     * @param authenticationHeader  Authentication HTTP header content.
     * @param remoteAddress         Client network address the request arrived from; empty when unknown.
     */
    HttpAuthentication(String authenticationHeader, String remoteAddress);

    /**
     * @brief Copy constructor.
     * @param other                 Another authentication HTTP header.
     */
    HttpAuthentication(const HttpAuthentication& other) = default;

    /**
     * @brief Get decoded authentication data (username and password, or JWT).
     * @return authentication data.
     */
    [[nodiscard]] String getHeader() const;

    /**
     * @brief Get the client network address the request arrived from.
     * @return client address, or empty when the request did not carry one.
     */
    [[nodiscard]] String remoteAddress() const;

    /**
     * @brief Get decoded authentication data (username and password, or JWT).
     * @return authentication data.
     */
    [[nodiscard]] xdoc::SNode getData();

    /**
     * @brief Get authentication data type.
     */
    [[nodiscard]] Type type();

private:
    Type                 m_type {Type::UNDEFINED}; ///< Authentication data type.
    String               m_authenticationHeader;   ///< Authentication data.
    String               m_remoteAddress;          ///< Client network address, or empty when unknown.
    std::shared_ptr<JWT> m_jwtData;                ///< JWT token, if the type is BEARER.
    xdoc::SDocument      m_userData;               ///< Decoded user data.

    /**
     * @brief Decode authentication data (username and password, or JWT).
     */
    void parse();
};

using SHttpAuthentication = std::shared_ptr<HttpAuthentication>;

/**
 * @}
 */

} // namespace sptk
