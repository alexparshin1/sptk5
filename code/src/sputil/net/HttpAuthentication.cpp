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

#include <sptk5/Base64.h>
#include <sptk5/net/HttpAuthentication.h>

using namespace std;
using namespace sptk;

HttpAuthentication::HttpAuthentication(String authenticationHeader)
    : HttpAuthentication(std::move(authenticationHeader), {})
{
}

HttpAuthentication::HttpAuthentication(String authenticationHeader, String remoteAddress)
    : m_authenticationHeader(std::move(authenticationHeader))
    , m_remoteAddress(std::move(remoteAddress))
{
}

xdoc::SNode HttpAuthentication::getData()
{
    parse();

    switch (m_type)
    {
        using enum Type;
        case EMPTY:
        case BASIC:
            return m_userData->root();
        case BEARER:
            return m_jwtData->grants.root();
        default:
            throw Exception("Invalid or unsupported 'Authentication' header format");
    }
}

String HttpAuthentication::getHeader() const
{
    return m_authenticationHeader;
}

String HttpAuthentication::remoteAddress() const
{
    return m_remoteAddress;
}

void HttpAuthentication::parse()
{
    if (m_type == Type::UNDEFINED)
    {
        String authenticationHeader = trim(m_authenticationHeader);
        if (authenticationHeader.empty())
        {
            m_userData = make_shared<xdoc::Document>();
            m_type = Type::EMPTY;
            return;
        }

        if (authenticationHeader.toLowerCase().starts_with("basic "))
        {
            constexpr auto basicLength = 6;
            const Buffer   encoded(m_authenticationHeader.substr(basicLength));
            Buffer         decoded;
            Base64::decode(decoded, encoded);

            auto pos = String(decoded).find(":");
            if (pos == string::npos)
            {
                throw Exception("Invalid or unsupported 'Authentication' header format");
            }
            auto       username = String(decoded).substr(0, pos);
            auto       password = String(decoded).substr(pos + 1);
            const auto aUserData = make_shared<xdoc::Document>();
            aUserData->root()->set("username", username);
            aUserData->root()->set("password", password);
            m_userData = aUserData;
            m_type = Type::BASIC;
            return;
        }

        if (authenticationHeader.toLowerCase().starts_with("bearer "))
        {
            constexpr auto bearerLength = 6;
            const auto     aJwtData = make_shared<JWT>();
            aJwtData->decode(m_authenticationHeader.substr(bearerLength + 1).c_str());
            m_jwtData = aJwtData;
            m_type = Type::BEARER;
            return;
        }

        throw Exception("Invalid or unsupported 'Authentication' header format");
    }
}

HttpAuthentication::Type HttpAuthentication::type()
{
    parse();
    return m_type;
}
