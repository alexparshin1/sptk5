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

#include "test/TestData.h"

#include <future>
#include <gtest/gtest.h>
#include <openssl/ssl.h>
#include <sptk5/cnet>
#include <sptk5/net/SSLContext.h>

using namespace std;
using namespace sptk;
using namespace chrono;
namespace sptk {

TEST(SSLContextTests,ctorCreatesContextAndHandleIsNotNull)
{
    SSLContext ctx("ALL", true);
    EXPECT_NE(nullptr, ctx.handle());
}

TEST(SSLContextTests,ctorWithInvalidCipherListThrows)
{
    EXPECT_THROW(
        {
            SSLContext ctx("THIS-CIPHER-LIST-SHOULD-NOT-EXIST", true);
            (void) ctx;
        },
        Exception);
}

TEST(SSLContextTests,tlsOnlySetsMinProtocolVersionToTls11)
{
    SSLContext ctx("ALL", true);
    SSL_CTX*   raw = ctx.handle();
    ASSERT_NE(nullptr, raw);

#if defined(SSL_CTX_get_min_proto_version) && defined(TLS1_1_VERSION)
    const auto minVer = SSL_CTX_get_min_proto_version(raw);
    EXPECT_EQ(TLS1_1_VERSION, minVer);
#else
    GTEST_SKIP() << "OpenSSL does not expose SSL_CTX_get_min_proto_version/TLS1_1_VERSION in this build.";
#endif
}

TEST(SSLContextTests,loadKeysValidFilesDoesNotThrow)
{
    const auto    keyFile = TestData::SslKeysDirectory() / "test.key";
    const auto    certFile = TestData::SslKeysDirectory() / "test.cert";
    const SSLKeys keys(keyFile, certFile);

    if (!filesystem::exists(keys.privateKeyFileName()) || !filesystem::exists(keys.certificateFileName()))
    {
        GTEST_SKIP() << "Test key/certificate files are missing in the test data directory.";
    }

    SSLContext ctx("ALL", true);
    EXPECT_NO_THROW(ctx.loadKeys(keys));
}

TEST(SSLContextTests,loadKeysMissingCertificateThrows)
{
    const auto    missingKey = TestData::SslKeysDirectory() / "missing.key";
    const auto    missingCert = TestData::SslKeysDirectory() / "missing.cert";
    const SSLKeys keys(missingKey, missingCert);

    SSLContext ctx("ALL", true);
    EXPECT_THROW(ctx.loadKeys(keys), Exception);
}

TEST(SSLContextTests,loadKeysMissingKeyThrows)
{
    const auto    missingKey = TestData::SslKeysDirectory() / "missing.key";
    const auto    certFile = TestData::SslKeysDirectory() / "test.cert";
    const SSLKeys keys(missingKey, certFile);

    SSLContext ctx("ALL", true);
    EXPECT_THROW(ctx.loadKeys(keys), Exception);
}

namespace {

/// A pre-shared key file in the Mosquitto shape: one "identity:hex-key" per line.
class PskFile
{
public:
    explicit PskFile(const String& contents)
    {
        static atomic_uint counter {0};
        m_path = filesystem::temp_directory_path() /
                 ("sptk_psk_" + to_string(getpid()) + "_" + to_string(++counter) + ".conf");
        ofstream file(m_path);
        file << contents.c_str();
    }

    ~PskFile()
    {
        error_code error;
        filesystem::remove(m_path, error);
    }

    [[nodiscard]] const filesystem::path& path() const { return m_path; }

private:
    filesystem::path m_path;
};

constexpr auto pskCipherList = "PSK:HIGH:!aNULL:!kRSA:!SRP:!MD5:!RC4";
constexpr auto pskIdentity = "sensor-01";
// 32 bytes, the usual size for a pre-shared key.
constexpr auto pskKeyHex = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";

/// How many suites in a context work with a pre-shared key.
int pskCipherCountForTest(SSL_CTX* context)
{
    int count = 0;
    auto* ciphers = SSL_CTX_get_ciphers(context);
    for (int i = 0; i < sk_SSL_CIPHER_num(ciphers); ++i)
    {
        if (SSL_CIPHER_get_kx_nid(sk_SSL_CIPHER_value(ciphers, i)) == NID_kx_psk)
        {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Runs a handshake between two memory BIOs, one side server and one client.
 *
 * A BIO pair needs no socket and no thread: each SSL object writes where the other reads. The loop
 * is what either side does on a socket, WANT_READ included.
 *
 * @return true when both sides completed the handshake.
 */
bool handshakeOverBios(SSL* server, SSL* client)
{
    SSL_set_accept_state(server);
    SSL_set_connect_state(client);

    for (int step = 0; step < 100; ++step)
    {
        const auto accepted = SSL_do_handshake(server);
        const auto connected = SSL_do_handshake(client);
        if (accepted == 1 && connected == 1)
        {
            return true;
        }

        const auto serverError = SSL_get_error(server, accepted);
        const auto clientError = SSL_get_error(client, connected);
        const auto waiting = [](const int error)
        {
            return error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE;
        };
        if (accepted != 1 && !waiting(serverError))
        {
            return false;
        }
        if (connected != 1 && !waiting(clientError))
        {
            return false;
        }
    }
    return false;
}

/// Client-side PSK callback answering with a fixed identity and key.
unsigned int clientPskCallback(SSL* /*ssl*/, const char* /*hint*/, char* identity, unsigned int maxIdentityLength,
                               unsigned char* psk, unsigned int maxPskLength)
{
    format_to_n(identity, maxIdentityLength, "{}", pskIdentity);
    identity[maxIdentityLength - 1] = '\0';

    const string hexKey(pskKeyHex);
    string       key;
    key.reserve(hexKey.size() / 2);
    for (size_t i = 0; i < hexKey.size(); i += 2)
    {
        key.push_back(static_cast<char>(stoi(hexKey.substr(i, 2), nullptr, 16)));
    }
    if (key.size() > maxPskLength)
    {
        return 0;
    }
    memcpy(psk, key.data(), key.size());
    return static_cast<unsigned int>(key.size());
}

} // namespace

TEST(SSLContextTests,pskHandshakeAcceptsAConfiguredIdentity)
{
    const PskFile pskFile(String(pskIdentity) + ":" + pskKeyHex + "\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    SSLContext context(pskCipherList, true);
    ASSERT_NO_THROW(context.loadKeys(keys));

    SSL* server = SSL_new(context.handle());
    ASSERT_NE(nullptr, server);

    SSL_CTX* clientContext = SSL_CTX_new(TLS_method());
    ASSERT_NE(nullptr, clientContext);
    ASSERT_EQ(1, SSL_CTX_set_cipher_list(clientContext, pskCipherList)) << "client cipher list";
    SSL* client = SSL_new(clientContext);
    ASSERT_NE(nullptr, client);

    BIO* serverBio = nullptr;
    BIO* clientBio = nullptr;
    ASSERT_EQ(1, BIO_new_bio_pair(&serverBio, 0, &clientBio, 0));
    SSL_set_bio(server, serverBio, serverBio);
    SSL_set_bio(client, clientBio, clientBio);

    SSL_set_psk_client_callback(client, clientPskCallback);
    ASSERT_TRUE(handshakeOverBios(server, client)) << "the pre-shared key handshake did not complete";

    // The server can tell which identity it let in: that is what XMQ turns into a username.
    const char* identity = SSL_get_psk_identity(server);
    ASSERT_NE(nullptr, identity);
    EXPECT_STREQ(pskIdentity, identity);

    SSL_free(server);
    SSL_free(client);
    SSL_CTX_free(clientContext);
}

TEST(SSLContextTests,pskFileWithAnOddKeyLengthThrows)
{
    const PskFile pskFile("identity:abc\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    SSLContext context(pskCipherList, true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

TEST(SSLContextTests,pskFileWithNonHexadecimalKeyThrows)
{
    const PskFile pskFile("identity:zz\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    SSLContext context(pskCipherList, true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

TEST(SSLContextTests,pskFileWithARepeatedIdentityThrows)
{
    const PskFile pskFile("one:aabb\none:ccdd\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    SSLContext context(pskCipherList, true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

TEST(SSLContextTests,pskFileWithoutAnyKeyThrows)
{
    const PskFile pskFile("# only a comment\n\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    SSLContext context(pskCipherList, true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

TEST(SSLContextTests,pskFileWithACipherListThatExcludesPskThrows)
{
    const PskFile pskFile("identity:0011\n");
    const SSLKeys keys("", "", "", "", 0, 0, pskFile.path());

    // The list XMQ used before PSK existed: it would take the file and then answer no client.
    SSLContext context("HIGH:!aNULL:!kRSA:!PSK:!SRP:!MD5:!RC4", true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

TEST(SSLContextTests, pskPositivesCanBeSuppliedInMemory)
{
    // No file on this path at all: the caller already has the keys, which is what a device table in
    // a database leaves it with. OpenSSL never saw either.
    SSLKeys keys("", "", "", "", 0, 0, "");
    keys.setPskIdentities({{pskIdentity, std::string {0x00, 0x11, 0x22, 0x33}}});
    ASSERT_TRUE(keys.hasPskIdentities());

    SSLContext context(pskCipherList, true);
    ASSERT_NO_THROW(context.loadKeys(keys));

    SSL* server = SSL_new(context.handle());
    ASSERT_NE(nullptr, server);

    SSL_CTX* clientContext = SSL_CTX_new(TLS_method());
    ASSERT_NE(nullptr, clientContext);
    ASSERT_EQ(1, SSL_CTX_set_cipher_list(clientContext, pskCipherList));
    SSL* client = SSL_new(clientContext);
    ASSERT_NE(nullptr, client);

    BIO* serverBio = nullptr;
    BIO* clientBio = nullptr;
    ASSERT_EQ(1, BIO_new_bio_pair(&serverBio, 0, &clientBio, 0));
    SSL_set_bio(server, serverBio, serverBio);
    SSL_set_bio(client, clientBio, clientBio);

    SSL_set_psk_client_callback(client,
        [](SSL*, const char*, char* identity, unsigned int maxIdentityLength, unsigned char* psk,
           unsigned int maxPskLength) -> unsigned int
        {
            format_to_n(identity, maxIdentityLength, "{}", pskIdentity);
            identity[maxIdentityLength - 1] = '\0';
            const unsigned char key[] = {0x00, 0x11, 0x22, 0x33};
            if (maxPskLength < sizeof key)
            {
                return 0;
            }
            memcpy(psk, key, sizeof key);
            return sizeof key;
        });

    ASSERT_TRUE(handshakeOverBios(server, client)) << "the in-memory key did not complete a handshake";
    const char* identity = SSL_get_psk_identity(server);
    ASSERT_NE(nullptr, identity);
    EXPECT_STREQ(pskIdentity, identity);

    SSL_free(server);
    SSL_free(client);
    SSL_CTX_free(clientContext);
}

TEST(SSLContextTests, pskIdentAreDistinctForDifferentKeySets)
{
    // The context cache tells sets apart by ident(); two different key sets must not share one.
    SSLKeys first("", "", "", "", 0, 0, "");
    first.setPskIdentities({{"one", "aabb"}});
    SSLKeys second("", "", "", "", 0, 0, "");
    second.setPskIdentities({{"one", "ccdd"}});

    EXPECT_NE(first.ident(), second.ident());

    SSLKeys same("", "", "", "", 0, 0, "");
    same.setPskIdentities({{"one", "aabb"}});
    EXPECT_EQ(first.ident(), same.ident()) << "the same set must reuse the context already built";
}

TEST(SSLContextTests,pskWorksAlongsideACertificate)
{
    const auto    keyFile = TestData::SslKeysDirectory() / "test.key";
    const auto    certFile = TestData::SslKeysDirectory() / "test.cert";
    const PskFile pskFile("identity:aabb\n");

    if (!filesystem::exists(keyFile) || !filesystem::exists(certFile))
    {
        GTEST_SKIP() << "Test key/certificate files are missing in the test data directory.";
    }

    // A listener that serves certificate clients and PSK clients together: one key set, both
    // credentials. Loading must accept it; which suites are used is the client's choice.
    const SSLKeys keys(keyFile, certFile, "", "", 0, 0, pskFile.path());
    SSLContext    context(pskCipherList, true);
    EXPECT_NO_THROW(context.loadKeys(keys));
    EXPECT_GT(pskCipherCountForTest(context.handle()), 0);
}

TEST(SSLContextTests,keysWithNeitherACertificateNorPskThrow)
{
    const SSLKeys keys("", "", "", "", 0, 0, "");

    SSLContext context(pskCipherList, true);
    EXPECT_THROW(context.loadKeys(keys), Exception);
}

} // namespace sptk_test
