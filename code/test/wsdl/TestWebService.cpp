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

#include "TestWebService.h"
#include "test/TestData.h"

#include <sptk5/db/DatabaseConnectionPool.h>
#include <sptk5/db/Query.h>
#include <sptk5/wsdl/WSConnection.h>
#include <sptk5/wsdl/WSServer.h>

#ifdef USE_GTEST
#include <gtest/gtest.h>
#endif

using namespace std;
using namespace sptk;
using namespace test_service;
using namespace xdoc;

namespace {
// JWT encryption key
static const String jwtEncryptionKey256("012345678901234567890123456789XY");
} // namespace

namespace sptk {

shared_ptr<HttpConnect::Authorization> TestWebService::jwtAuthorization;
String                                  TestWebService::lastRemoteAddress;
HttpAuthentication::Type                TestWebService::lastAuthenticationType {HttpAuthentication::Type::UNDEFINED};

void TestWebService::Hello(const CHello& input, CHelloResponse& output, HttpAuthentication* authentication)
{
    lastRemoteAddress = authentication ? authentication->remoteAddress() : String();
    lastAuthenticationType = authentication ? authentication->type() : HttpAuthentication::Type::UNDEFINED;

    if (input.m_action.asString() != "view")
    {
        throw Exception("Invalid action: expecting 'view'");
    }

    if (input.m_first_name.asString() != "John" || input.m_last_name.asString() != "Doe")
    {
        throw Exception("Invalid first or last name: expecting John Doe");
    }

    output.m_date_of_birth = DateTime("1981-02-01");
    output.m_height = 6.5;
    output.m_hour_rate = 15.6;
    output.m_retired = false;
    output.m_vacation_days = 21;
    output.m_verified = DateTime("2020-01-02 10:00:00+10");
}

/**
 * WS method that takes username and password and returns Java Web Token (JWT).
 * After calling this method, we use JWT token *instead* of the username and password.
 */
void TestWebService::Login(const CLogin& input, CLoginResponse& output, sptk::HttpAuthentication*)
{
    constexpr int secondsInDay = 86400;

    // First, we verify credentials. Usually, we check the username and password against the password database
    if (input.m_username.asString() != "johnd" || input.m_password.asString() != "secret")
    {
        throw Exception("Invalid username or password");
    }

    JWT jwt;
    jwt.set_alg(JWT::Algorithm::HS256, jwtEncryptionKey256);

    jwt.set("iat", static_cast<int>(time(nullptr)));                // JWT issue time
    jwt.set("iss", "http://test.com");                              // JWT issuer
    jwt.set("exp", static_cast<int>(time(nullptr)) + secondsInDay); // JWT expiration time

    // Add some description information that we may use later
    const auto& info = jwt.grants.root()->pushNode("info");
    info->set("username", "johnd");
    info->set("company", "My Company");
    info->set("city", "My City");

    // Convert JWT token to string
    stringstream token;
    jwt.encode(token);

    // Return JWT token to client
    output.m_jwt = token.str();
}

void TestWebService::AccountBalance(const CAccountBalance& input, CAccountBalanceResponse& output,
                                    sptk::HttpAuthentication* authentication)
{
    static constexpr double testAmount = 12345.67;
    if (authentication == nullptr || authentication->type() != HttpAuthentication::Type::BEARER)
    {
        throw Exception("Not authenticated");
    }

    const auto& token = authentication->getData();
    const auto  info = token->findFirst("info");
    auto        username = info->getString("username");

    output.m_account_balance = testAmount;
}
} // namespace sptk

#ifdef USE_GTEST

namespace {

constexpr int int123 = 123;

const String soapWrapper(
    R"(<?xml version="1.0" encoding="UTF-8"?>)"
    R"(<soap:Envelope xmlns:soap="http://schemas.xmlsoap.org/soap/envelope/">)"
    "<soap:Body>"
    "{REQUEST_DATA}"
    "</soap:Body>"
    "</soap:Envelope>");


Document make_send_request(const String& methodName, DataFormat dataFormat)
{
    Document sendRequest;

    auto requestNode = sendRequest.root();

    if (dataFormat == DataFormat::XML)
    {
        const auto wrapper = soapWrapper.replace("{REQUEST_DATA}", "<ns1:" + methodName + "/>");
        sendRequest.load(wrapper);
        requestNode = sendRequest.root()->findFirst(xdoc::NodeName(methodName, "ns1"));
    }

    if (methodName == "Hello")
    {
        requestNode->set("first_name", "John");
        requestNode->set("last_name", "Doe");
        TestWebService::jwtAuthorization.reset();
    }
    else if (methodName == "Login")
    {
        requestNode->set("username", "johnd");
        requestNode->set("password", "secret");
        TestWebService::jwtAuthorization.reset();
    }
    else if (methodName == "AccountBalance")
    {
        requestNode->set("account_number", "000-123456-7890");
    }

    return sendRequest;
}

SNode get_response_node(const Document& response, DataFormat dataFormat)
{
    SNode responseNode = response.root();
    if (dataFormat == DataFormat::XML)
    {
        const auto bodyNode = responseNode->findFirst("soap:Body");
        responseNode = *bodyNode->nodes().begin();
    }
    return responseNode;
}

String exportToString(const WSComplexType& object)
{
    Buffer         buffer;
    xdoc::Document document;
    object.exportTo(document.root());
    document.root()->exportTo(xdoc::DataFormat::JSON, buffer, true);
    return String(buffer);
}
} // namespace

namespace sptk {
/**
 * Test Hello WS method input and output
 */
TEST(TestWebServiceTests, Hello)
{
    TestWebService service;

    CHello hello;
    hello.m_action = "view";
    hello.m_first_name = "John";
    hello.m_last_name = "Doe";

    CHelloResponse response;
    service.Hello(hello, response, nullptr);

    if (response.m_date_of_birth.asDate() != DateTime("1981-02-01").date())
        FAIL() << "m_date_of_birth has invalid value";
    if (response.m_verified.asDateTime() != DateTime("2020-01-02 10:00:00+10"))
        FAIL() << "m_verified has invalid value";
    EXPECT_DOUBLE_EQ(response.m_height, 6.5);
    EXPECT_DOUBLE_EQ(response.m_hour_rate, 15.6);
    EXPECT_EQ(response.m_retired.asBool(), false);
    EXPECT_EQ(response.m_vacation_days.asInteger(), 21);
}

class TestListener : public WSServer
{
public:
    // Asked for at construction rather than hard-coded: a fixed port collides with whatever
    // else holds it - another test's outgoing connection, or this binary's own listener from a
    // previous run still in TIME_WAIT - and the test then fails with EADDRINUSE.
    uint16_t            servicePort {TestData::freePort()};
    shared_ptr<SSLKeys> sslKeys;
    SysLogEngine        logEngine {"TestWebService"};

    TestListener(const WSServices& services, const WSConnection::Options& options, bool encrypted)
        : WSServer(services, logEngine, "localhost", 16, options)
    {
        if (encrypted)
        {
            const auto keysDirectory = TestData::SslKeysDirectory();
            sslKeys = make_shared<SSLKeys>(keysDirectory / "test.key", keysDirectory / "test.cert");
            setSSLKeys(sslKeys);
        }
    }
};

shared_ptr<TestListener> createTestListener(bool encrypted)
{
    auto service = make_shared<TestWebService>();

    // Define Web Service listener
    const WSConnection::Paths paths("index.html", "/test", ".");
    WSConnection::Options     options(paths);
    options.encrypted = encrypted;
    const WSServices services(service);
    auto             testListener = make_shared<TestListener>(services, options, encrypted);

    // Start Web Service listener
    auto connectionType = encrypted ? ServerConnection::Type::SSL : ServerConnection::Type::TCP;
    testListener->addListener(connectionType, {"localhost", testListener->servicePort});

    return testListener;
}

/**
 * @brief Test execution of { Hello, Login, AccountBalance } methods.
 * Calling the AccountBalance method requires calling the Login method first.
 * If gzip-encoding is allowed, it is used for messages bigger than 255 bytes.
 * @param methodNames           WS methods to be executed
 */
static void request_listener_test(const Strings& methodNames, DataFormat dataFormat, bool encrypted = false,
                                  const String& remoteIp = "")
{
    static shared_ptr<TestListener> tcpTestListener;
    static shared_ptr<TestListener> sslTestListener;

    // Created independently and lazily per flag: if creating one throws (e.g. missing SSL test
    // keys), the other must not be left permanently unset by a shared init guard - that left
    // sslTestListener null forever after tcpTestListener alone had already succeeded, and a later
    // encrypted call crashed dereferencing it instead of retrying or failing gracefully.
    auto& testListener = encrypted ? sslTestListener : tcpTestListener;
    if (!testListener)
    {
        testListener = createTestListener(encrypted);
    }

    try
    {
        const String serviceType = dataFormat == DataFormat::XML ? "xml" : "json";
        COUT("Test " << serviceType << "service");

        for (const auto& methodName: methodNames)
        {
            COUT("  service method: " << methodName);
            Buffer         sendRequestBuffer;
            const Document sendRequest = make_send_request(methodName, dataFormat);
            sendRequest.exportTo(dataFormat, sendRequestBuffer, true);

            shared_ptr<TCPSocket> client;
            if (encrypted)
            {
                auto sslClient = make_shared<SSLSocket>();
                sslClient->loadKeys(*testListener->sslKeys);
                client = sslClient;
            }
            else
            {
                client = make_shared<TCPSocket>();
            }
            client->host(Host("localhost", testListener->servicePort));
            client->open();

            HttpConnect      httpClient(client);
            const HttpParams httpParams {{"action", "view"}};
            Buffer           requestResponse;
            httpClient.requestHeaders()["Content-Type"] = "application/" + serviceType;
            if (!remoteIp.empty())
            {
                httpClient.requestHeaders()["Remote-Ip"] = remoteIp;
            }
            const int statusCode = httpClient.cmd_post("/" + methodName, httpParams, sendRequestBuffer,
                                                       requestResponse, {"gzip"},
                                                       TestWebService::jwtAuthorization.get());
            client->close();

            if (statusCode >= 400)
                FAIL() << requestResponse.c_str();
            else
            {
                Document response;
                response.load(requestResponse.c_str());

                auto responseNode = get_response_node(response, dataFormat);

                if (methodName == "Hello")
                {
                    // Just check some fields
                    EXPECT_DOUBLE_EQ(responseNode->getNumber("height"), 6.5);
                    EXPECT_DOUBLE_EQ(responseNode->getNumber("vacation_days"), 21);
                    // A request without Authorization still gets an authentication object carrying
                    // the peer address; a loopback peer's Remote-Ip header replaces it.
                    EXPECT_STREQ(TestWebService::lastRemoteAddress.c_str(),
                                 remoteIp.empty() ? "127.0.0.1" : remoteIp.c_str());
                    EXPECT_TRUE(TestWebService::lastAuthenticationType == HttpAuthentication::Type::EMPTY);
                }
                else if (methodName == "Login")
                {
                    // Set JWT authorization for future operations
                    TestWebService::jwtAuthorization = make_shared<HttpConnect::BearerAuthorization>(
                        responseNode->getString("jwt"));

                    // Decode JWT content
                    JWT jwt;
                    jwt.decode(TestWebService::jwtAuthorization->value().c_str(), jwtEncryptionKey256);

                    // Get username from "info" node
                    auto info = jwt.grants.root()->findFirst("info");
                    auto username = info->getString("username");

                    EXPECT_STREQ(username.c_str(), "johnd");
                }
                else if (methodName == "AccountBalance")
                {
                    EXPECT_DOUBLE_EQ(responseNode->getNumber("account_balance"), 12345.67);
                }
            }
        }
    }
    catch (const Exception& e)
    {
        FAIL() << e.what();
    }
}

/**
 * Test Hello method working through the service in JSON and XML modes
 */
TEST(TestWebServiceTests, Hello_HTTP)
{
    for (const auto dataType: {DataFormat::JSON, DataFormat::XML})
    {
        request_listener_test({"Hello"}, dataType, false);
    }
}

TEST(TestWebServiceTests, Hello_HTTP_RemoteIpHeaderFromLoopback)
{
    request_listener_test({"Hello"}, DataFormat::JSON, false, "203.0.113.9");
}

/**
 * Test Login method input and output
 */
TEST(TestWebServiceTests, Login)
{
    TestWebService service;

    CLogin hello;
    hello.m_username = "johnd";
    hello.m_password = "secret";

    CLoginResponse response;
    service.Login(hello, response, nullptr);

    JWT jwt;
    jwt.decode(response.m_jwt.getString(), jwtEncryptionKey256);

    auto info = jwt.grants.root()->findFirst("info");
    auto username = info->getString("username");

    EXPECT_STREQ(username.c_str(), "johnd");
}

/**
 * Test Login and AccountBalance methods working through the service
 */
TEST(TestWebServiceTests, LoginAndAccountBalance_HTTP)
{
    for (const auto dataType: {DataFormat::JSON, DataFormat::XML})
    {
        request_listener_test(Strings("Login|AccountBalance", "|"), dataType, false);
    }
}

/**
 * Test Login and AccountBalance methods working through the service
 */
TEST(TestWebServiceTests, LoginAndAccountBalance_HTTPS)
{
    for (const auto dataType: {DataFormat::JSON, DataFormat::XML})
    {
        request_listener_test(Strings("Login|AccountBalance", "|"), dataType, true);
    }
}

TEST(WSGeneratedClassesTests, CopyConstructor)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    const auto str = exportToString(login);

    const CLogin login2(login);
    EXPECT_EQ(login.m_username.asString(), login2.m_username.asString());
    EXPECT_EQ(login.m_password.asString(), login2.m_password.asString());
    const auto str2 = exportToString(login2);

    EXPECT_STREQ(str.c_str(), str2.c_str());
}

TEST(WSGeneratedClassesTests, MoveConstructor)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    const auto str = exportToString(login);

    const CLogin login2(std::move(login));
    EXPECT_STREQ("johnd", login2.m_username.asString().c_str());
    EXPECT_STREQ("secret", login2.m_password.asString().c_str());
    const auto str2 = exportToString(login2);

    EXPECT_STREQ(str.c_str(), str2.c_str());
}

TEST(WSGeneratedClassesTests, CopyAssignment)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    const auto str = exportToString(login);

    CLogin login2;
    login2 = login;
    EXPECT_EQ(login.m_username.asString(), login2.m_username.asString());
    EXPECT_EQ(login.m_password.asString(), login2.m_password.asString());
    const auto str2 = exportToString(login2);

    EXPECT_STREQ(str.c_str(), str2.c_str());
}

TEST(WSGeneratedClassesTests, MoveAssignment)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    const auto str = exportToString(login);

    CLogin login2;
    login2 = std::move(login);
    EXPECT_STREQ("johnd", login2.m_username.asString().c_str());
    EXPECT_STREQ("secret", login2.m_password.asString().c_str());
    const auto str2 = exportToString(login2);

    EXPECT_STREQ(str.c_str(), str2.c_str());
}

TEST(WSGeneratedClassesTests, Clear)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";

    login.clear();

    EXPECT_TRUE(login.m_username.isNull());
    EXPECT_TRUE(login.m_password.isNull());
    EXPECT_TRUE(login.isNull());
}

static const String testXML(
    R"(<?xml version="1.0" encoding="UTF-8"?>)"
    "<login server_count=\"2\" type=\"abstract\">"
    "<username>johnd</username>"
    "<password>secret</password>"
    "<servers><item>x1</item><item>x2</item></servers>"
    "<project><id>123</id><expiration>2020-10-01</expiration></project>"
    "</login>");
static const String testJSON(
    R"({"attributes":{"server_count":2,"type":"abstract"},"username":"johnd","password":"secret","servers":["x1","x2"],"project":{"id":123,"expiration":"2020-10-01"}})");

TEST(WSGeneratedClassesTests, LoadXML)
{
    Document input;
    input.load(testXML);
    const auto loginNode = input.root()->findFirst("login");

    CLogin login;
    login.load(loginNode);

    EXPECT_STREQ("johnd", login.m_username.asString().c_str());
    EXPECT_STREQ("secret", login.m_password.asString().c_str());
    EXPECT_STREQ("123", login.m_project.m_id.asString().c_str());
    EXPECT_STREQ("2020-10-01", login.m_project.m_expiration.asString().c_str());
}

TEST(WSGeneratedClassesTests, LoadJSON)
{
    Document input;
    input.load(testXML);
    const auto loginNode = input.root()->findFirst("login");

    CLogin login;
    login.load(loginNode);

    EXPECT_STREQ("johnd", login.m_username.asString().c_str());
    EXPECT_STREQ("secret", login.m_password.asString().c_str());
}

TEST(WSGeneratedClassesTests, LoadFields)
{
    FieldList fields(false);
    fields.push_back(make_shared<Field>("username"));
    fields.push_back(make_shared<Field>("password"));
    fields.push_back(make_shared<Field>("servers"));
    fields.push_back(make_shared<Field>("server_count"));

    fields["username"] = "johnd";
    fields["password"] = "secret";
    fields["server_count"] = 2;
    fields["servers"] = R"(["x1","x2"])";

    CLogin login;
    login.load(fields);

    EXPECT_STREQ("johnd", login.m_username.asString().c_str());
    EXPECT_STREQ("secret", login.m_password.asString().c_str());
    EXPECT_EQ(2, login.m_server_count.asInteger());
    EXPECT_STREQ("x1", login.m_servers[0].asString().c_str());
}

TEST(WSGeneratedClassesTests, UnloadXML)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    login.m_servers.push_back(WSString("x1"));
    login.m_servers.push_back(WSString("x2"));
    login.m_project.m_id = int123;
    login.m_project.m_expiration = "2020-10-01";
    login.m_server_count = 2;
    login.m_type = "abstract";

    Document   xml;
    const auto loginNode = xml.root()->findOrCreate("login");
    login.unload(loginNode);

    Buffer buffer;
    xml.root()->exportTo(DataFormat::XML, buffer, false);

    // Exclude <?xml..?> from test
    const auto pos = testXML.find("?>") + 2;
    EXPECT_STREQ(buffer.c_str(), testXML.substr(pos).c_str());
}

TEST(WSGeneratedClassesTests, UnloadJSON)
{
    CLogin login;

    EXPECT_THROW(login.throwIfNull(""), SOAPException);

    login.m_username = "johnd";
    login.m_password = "secret";
    login.m_servers.push_back(WSString("x1"));
    login.m_servers.push_back(WSString("x2"));
    login.m_project.m_id = int123;
    login.m_project.m_expiration = "2020-10-01";
    login.m_server_count = 2;
    login.m_type = "abstract";

    Document json;
    login.unload(json.root());

    Buffer buffer;
    json.exportTo(DataFormat::JSON, buffer, false);

    EXPECT_STREQ(buffer.c_str(), testJSON.c_str());

    const auto str = login.toString();
    EXPECT_STREQ(str.c_str(), testJSON.c_str());
}

TEST(WSGeneratedClassesTests, UnloadQueryParameters)
{
    CLogin login;
    login.m_username = "johnd";
    login.m_password = "secret";
    login.m_servers.push_back(WSString("x1"));
    login.m_servers.push_back(WSString("x2"));
    login.m_project.m_id = int123;
    login.m_project.m_expiration = "2020-10-01";
    login.m_server_count = 2;
    login.m_type = "abstract";

    DatabaseConnectionPool pool("postgresql://localhost/test");
    const auto             connection = pool.getConnection();
    Query                  query(connection,
                                 "SELECT * FROM test WHERE username = :username AND password = :password AND servers = :servers");

    login.unload(query.params());

    EXPECT_STREQ(query.param("username").asString().c_str(), "johnd");
    EXPECT_STREQ(query.param("password").asString().c_str(), "secret");
    EXPECT_STREQ(query.param("servers").asString().c_str(), R"(["x1","x2"])");
}
} // namespace sptk
#endif
