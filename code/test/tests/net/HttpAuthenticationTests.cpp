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

#include <gtest/gtest.h>
#include <sptk5/Base64.h>
#include <sptk5/net/HttpAuthentication.h>

using namespace std;
using namespace sptk;

namespace {
String makeJWT()
{
    const String key256("012345678901234567890123456789XY");

    JWT jwt;
    jwt.set_alg(JWT::Algorithm::HS256, key256);

    constexpr auto testTimestamp = 1594642696;
    jwt.set("iat", testTimestamp);
    jwt.set("iss", "https://test.com");
    jwt.set("exp", testTimestamp + 1);

    const auto& info = jwt.grants.root()->pushNode("info");
    info->set("company", "Linotex");
    info->set("city", "Melbourne");

    stringstream originalToken;
    jwt.encode(originalToken);

    return originalToken.str();
}

String makeBasicHeader(const String& username, const String& password)
{
    const String userPass = username + ":" + password;

    Buffer encoded;
    Base64::encode(encoded, Buffer(userPass));

    return "Basic " + String(encoded.c_str());
}
} // namespace
namespace sptk {

TEST(HttpAuthenticationTests,basic)
{
    HttpAuthentication test("Basic QWxhZGRpbjpPcGVuU2VzYW1l");
    const auto&        auth = test.getData();
    EXPECT_STREQ(auth->getString("username").c_str(), "Aladdin");
    EXPECT_STREQ(auth->getString("password").c_str(), "OpenSesame");
    EXPECT_TRUE(test.type() == HttpAuthentication::Type::BASIC);
}

TEST(HttpAuthenticationTests,bearer)
{
    const auto         token = makeJWT();
    HttpAuthentication test("Bearer " + token);
    const auto&        auth = test.getData();

    EXPECT_STREQ(auth->getString("iat").c_str(), "1594642696");
    EXPECT_STREQ(auth->getString("iss").c_str(), "https://test.com");
    EXPECT_STREQ(auth->getString("exp").c_str(), "1594642697");
    EXPECT_TRUE(test.type() == HttpAuthentication::Type::BEARER);
}

TEST(HttpAuthenticationTests,emptyHeaderIsTypeEmpty)
{
    HttpAuthentication test("");
    EXPECT_TRUE(test.type() == HttpAuthentication::Type::EMPTY);

    // getData() should be safe for EMPTY and return a valid node/document root
    const auto& auth = test.getData();
    EXPECT_TRUE(auth != nullptr);
}

TEST(HttpAuthenticationTests,remoteAddressIsCarriedByHeaderForms)
{
    HttpAuthentication emptyHeader("", "203.0.113.9");
    EXPECT_TRUE(emptyHeader.type() == HttpAuthentication::Type::EMPTY);
    EXPECT_STREQ(emptyHeader.remoteAddress().c_str(), "203.0.113.9");

    HttpAuthentication basic("Basic QWxhZGRpbjpPcGVuU2VzYW1l", "198.51.100.7");
    EXPECT_TRUE(basic.type() == HttpAuthentication::Type::BASIC);
    EXPECT_STREQ(basic.remoteAddress().c_str(), "198.51.100.7");

    HttpAuthentication copy(emptyHeader);
    EXPECT_STREQ(copy.remoteAddress().c_str(), "203.0.113.9");
    EXPECT_STREQ(copy.getHeader().c_str(), emptyHeader.getHeader().c_str());
    EXPECT_STREQ(HttpAuthentication("").remoteAddress().c_str(), "");
}

TEST(HttpAuthenticationTests,bearerIsCaseInsensitive)
{
    const auto         token = makeJWT();
    HttpAuthentication test("bEaReR " + token);
    EXPECT_TRUE(test.type() == HttpAuthentication::Type::BEARER);
}

TEST(HttpAuthenticationTests,bearerMissingSpaceIsUnsupported)
{
    const auto         token = makeJWT();
    HttpAuthentication test("Bearer" + token); // missing scheme/value separator
    EXPECT_THROW((void) test.getData(), Exception);
}

TEST(HttpAuthenticationTests,unsupportedSchemeThrowsOnGetData)
{
    HttpAuthentication test("Digest something");
    EXPECT_THROW((void) test.getData(), Exception);
}

TEST(HttpAuthenticationTests,basicWithoutColonInDecodedPayloadThrows)
{
    Buffer encoded;
    Base64::encode(encoded, Buffer(String("usernameOnly")));

    HttpAuthentication test("Basic " + String(encoded.c_str()));
    EXPECT_THROW((void) test.getData(), Exception);
}

TEST(HttpAuthenticationTests,basicPasswordWithColonIsSupported)
{
    // NOTE: This test encodes a password containing ':' which is allowed in Basic auth
    // (only the first ':' separates username and password).
    HttpAuthentication test(makeBasicHeader("user", "pa:ss"));
    const auto&        auth = test.getData();

    EXPECT_STREQ(auth->getString("username").c_str(), "user");
    EXPECT_STREQ(auth->getString("password").c_str(), "pa:ss");
    EXPECT_TRUE(test.type() == HttpAuthentication::Type::BASIC);
}

TEST(HttpAuthenticationTests,basicInvalidBase64Throws)
{
    HttpAuthentication test("Basic !!!not_base64!!!");
    EXPECT_ANY_THROW((void) test.getData());
}

} // namespace sptk_test
