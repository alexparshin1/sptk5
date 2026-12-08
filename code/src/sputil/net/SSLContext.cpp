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

#include <cstring>
#include <cctype>
#include <fstream>
#include <sptk5/Exception.h>
#include <sptk5/net/SSLContext.h>

// This #include statement must be after SSLContext.h, or it breaks Windows compilation
#include <format>
#include <openssl/err.h>

using namespace std;
using namespace sptk;

int SSLContext::s_server_session_id_context = 1;

namespace {

/// Identity/key pairs the context answers handshakes with, held in the context's ex_data.
using PskKeys = std::map<std::string, std::string>;

/**
 * @brief The ex_data slot this class uses for its PSK set.
 *
 * Registered once. The free function is what lets the set be owned by the context rather than by a
 * static registry that would have to be cleaned up by hand: OpenSSL calls it when the context is
 * freed, whichever thread that happens on.
 */
int pskKeysIndex()
{
    static const int index = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr,
        [](void*, void* value, CRYPTO_EX_DATA*, int, long, void*)
        {
            delete static_cast<PskKeys*>(value);
        });
    return index;
}

/**
 * @brief Number of cipher suites in the context that work with a pre-shared key.
 */
int pskCipherCount(SSL_CTX* context)
{
    int count = 0;
    for (int i = 0; i < sk_SSL_CIPHER_num(SSL_CTX_get_ciphers(context)); ++i)
    {
        if (SSL_CIPHER_get_kx_nid(sk_SSL_CIPHER_value(SSL_CTX_get_ciphers(context), i)) == NID_kx_psk)
        {
            ++count;
        }
    }
    return count;
}

/**
 * @brief Value of one hexadecimal digit, or -1 when it is not one.
 */
int hexDigit(const char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

void SSLContext::throwError(const String& humanDescription)
{
    const auto  error = ERR_get_error();
    const auto* reason = ERR_reason_error_string(error);
    string      errorStr = ERR_error_string(error, nullptr);
    if (reason != nullptr)
    {
        errorStr += string("(): ") + reason;
    }
    throw Exception(humanDescription + "\n" + errorStr);
}

SSLContext::SSLContext(const String& cipherList, const bool tlsOnly)
{
    m_ctx = shared_ptr<SSL_CTX>(SSL_CTX_new(TLS_method()),
                                [](SSL_CTX* context)
                                {
                                    SSL_CTX_free(context);
                                });

    if (m_ctx == nullptr)
    {
        throwError("Can't create SSL context");
    }

    if (!cipherList.empty() && SSL_CTX_set_cipher_list(m_ctx.get(), cipherList.c_str()) == 0)
    {
        throwError("Can't set cipher list");
    }

    // SSL_MODE_RELEASE_BUFFERS: a connection holds its read and write buffers - some 34 KB between
    // them - only while it has a record in them, and gives them back when it is idle. A broker
    // with many connections that each carry a message now and then holds mostly idle ones.
    SSL_CTX_set_mode(m_ctx.get(), SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_RELEASE_BUFFERS);
    if (SSL_CTX_set_session_id_context(m_ctx.get(), bit_cast<const unsigned char*>(&s_server_session_id_context),
                                       sizeof s_server_session_id_context) == 0)
    {
        throwError("Can't set session id context");
    }

    if (tlsOnly)
    {
        SSL_CTX_set_min_proto_version(m_ctx.get(), TLS1_1_VERSION);
    }

    (void) SSL_CTX_set_ecdh_auto(m_ctx.get(), 1);
}

SSL_CTX* SSLContext::handle() const
{
    const scoped_lock lock(m_mutex);
    return m_ctx.get();
}

void SSLContext::configureClientTrust(const String& caFile)
{
    const scoped_lock lock(m_mutex);
    // Replace, rather than augment, trust that may have been loaded with client credentials.
    // A custom CA must not silently keep trusting every CA in the system store.
    auto* store = X509_STORE_new();
    if (!store)
        throwError("Can't create client CA store");
    SSL_CTX_set_cert_store(m_ctx.get(), store); // context takes ownership
    if (SSL_CTX_set_min_proto_version(m_ctx.get(), TLS1_2_VERSION) != 1)
        throwError("Can't set minimum client TLS version");
    if (caFile.empty())
    {
        if (SSL_CTX_set_default_verify_paths(m_ctx.get()) != 1)
            throwError("Can't load system CA store");
    }
    else if (SSL_CTX_load_verify_locations(m_ctx.get(), caFile.c_str(), nullptr) != 1)
    {
        throwError("Can't load client CA file " + caFile);
    }
    SSL_CTX_set_verify(m_ctx.get(), SSL_VERIFY_PEER, nullptr);
}

int SSLContext::passwordReplyCallback(char* replyBuffer, const int replySize, int /*rwflag*/, void* userdata)
{
    if (replySize <= 0 || replyBuffer == nullptr || userdata == nullptr)
    {
        return 0;
    }

    format_to_n(replyBuffer, replySize, "{}", static_cast<const char*>(userdata));
    replyBuffer[replySize - 1] = '\0';
    return static_cast<int>(strlen(replyBuffer));
}

unsigned int SSLContext::pskServerCallback(SSL* ssl, const char* identity, unsigned char* psk, const unsigned int maxPskLength)
{
    if (ssl == nullptr || identity == nullptr || psk == nullptr)
    {
        return 0;
    }

    const auto* keys = static_cast<const PskKeys*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), pskKeysIndex()));
    if (keys == nullptr)
    {
        return 0;
    }

    // An identity the file does not name is refused by answering nothing, which is what OpenSSL
    // reads as "no such key": the handshake fails and the connection is not admitted. Said at the
    // TLS layer rather than guessed at above it, because any other answer would authenticate
    // somebody the administrator never wrote down.
    const auto found = keys->find(identity);
    if (found == keys->end())
    {
        return 0;
    }

    const auto& key = found->second;
    // Not truncated to fit: a shorter key is a different secret, and answering with it would
    // authenticate a client that never held the configured one.
    if (key.size() > maxPskLength)
    {
        return 0;
    }

    memcpy(psk, key.data(), key.size());
    return static_cast<unsigned int>(key.size());
}

void SSLContext::loadPskFile(const filesystem::path& pskFileName)
{
    ifstream file(pskFileName);
    if (!file)
    {
        throw Exception("Can't read the pre-shared key file " + pskFileName.string());
    }

    auto keys = make_unique<PskKeys>();

    string line;
    size_t lineNumber = 0;
    while (getline(file, line))
    {
        ++lineNumber;

        // The file is "identity:hex-key" per line, as Mosquitto's psk_file is, so an installation
        // moving from Mosquitto keeps the file it already has. Comments and blank lines are allowed.
        if (const auto start = line.find_first_not_of(" \t\r"); start == string::npos)
        {
            continue;
        }
        else
        {
            line.erase(0, start);
        }
        if (line.front() == '#')
        {
            continue;
        }

        const auto separator = line.find(':');
        if (separator == string::npos || separator == 0 || separator + 1 >= line.size())
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " + to_string(lineNumber) +
                            ": expected identity:hex-key");
        }

        const string identity = line.substr(0, separator);
        string       hexKey = line.substr(separator + 1);
        while (!hexKey.empty() && isspace(static_cast<unsigned char>(hexKey.back())))
        {
            hexKey.pop_back();
        }

        if (hexKey.empty() || hexKey.size() % 2 != 0)
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " + to_string(lineNumber) +
                            ": the key must be an even number of hexadecimal digits");
        }

        string key;
        key.reserve(hexKey.size() / 2);
        for (size_t i = 0; i < hexKey.size(); i += 2)
        {
            const auto high = hexDigit(hexKey[i]);
            const auto low = hexDigit(hexKey[i + 1]);
            if (high < 0 || low < 0)
            {
                throw Exception("Pre-shared key file " + pskFileName.string() + ", line " + to_string(lineNumber) +
                                ": the key is not hexadecimal");
            }
            key.push_back(static_cast<char>((high << 4) | low));
        }

        if (!keys->emplace(identity, std::move(key)).second)
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " + to_string(lineNumber) +
                            ": identity '" + identity + "' appears twice");
        }
    }

    if (keys->empty())
    {
        throw Exception("Pre-shared key file " + pskFileName.string() + " holds no keys");
    }

    SSL_CTX_set_ex_data(m_ctx.get(), pskKeysIndex(), keys.release());
    SSL_CTX_set_psk_server_callback(m_ctx.get(), pskServerCallback);

    // A PSK handshake needs a PSK suite to land on, and the caller's cipher list decides whether one
    // is offered. Said here rather than left to fail on the first client: a listener that names a
    // key file and answers nobody looks like a firewall problem from the outside.
    if (pskCipherCount(m_ctx.get()) == 0)
    {
        throw Exception("Pre-shared keys are configured in " + pskFileName.string() +
                        ", but the cipher list allows no PSK cipher suite");
    }
}

void SSLContext::loadKeys(const SSLKeys& keys)
{
    const scoped_lock lock(m_mutex);

    m_password = keys.password();

    // A context can be certificate-based, pre-shared-key-based, or both. A PSK-only listener has no
    // certificate to load, and asking OpenSSL for an empty one is an error rather than a no-op.
    const auto& certificateFile = keys.certificateFileName();
    if (!certificateFile.empty())
    {
        if (SSL_CTX_use_certificate_chain_file(m_ctx.get(), certificateFile.string().c_str()) <= 0)
        {
            throwError("Can't use certificate file " + certificateFile.string());
        }

        // Define password for auto-answer in the callback function
        SSL_CTX_set_default_passwd_cb(m_ctx.get(), passwordReplyCallback);
        SSL_CTX_set_default_passwd_cb_userdata(m_ctx.get(), bit_cast<void*>(m_password.c_str()));
        if (SSL_CTX_use_PrivateKey_file(m_ctx.get(), keys.privateKeyFileName().string().c_str(), SSL_FILETYPE_PEM) <= 0)
        {
            throwError("Can't use private key file " + keys.privateKeyFileName().string());
        }

        if (SSL_CTX_check_private_key(m_ctx.get()) == 0)
        {
            throwError("Can't check private key file " + keys.privateKeyFileName().string());
        }

        // Load the CAs we trust
        if (!keys.caFileName().empty() && SSL_CTX_load_verify_locations(m_ctx.get(), keys.caFileName().string().c_str(), nullptr) <= 0)
        {
            throwError("Can't load or verify CA file " + keys.caFileName().string());
        }

        if (SSL_CTX_set_default_verify_paths(m_ctx.get()) <= 0)
        {
            throwError("Can't set default verify paths");
        }

        SSL_CTX_set_verify(m_ctx.get(), keys.verifyMode(), nullptr);
        SSL_CTX_set_verify_depth(m_ctx.get(), keys.verifyDepth());
    }
    else if (keys.pskFileName().empty())
    {
        throw Exception("Can't load SSL keys: neither a certificate nor a pre-shared key file is configured");
    }
    else
    {
        // A pre-shared key context speaks TLS 1.2: TLS 1.3 carries external PSK through a different
        // callback, and without it a 1.3 handshake on a certificate-less context simply fails. A
        // listener that also has a certificate keeps 1.3 for its certificate clients and serves its
        // PSK clients over 1.2, which is what every PSK client does today.
        SSL_CTX_set_max_proto_version(m_ctx.get(), TLS1_2_VERSION);
    }

    if (!keys.pskFileName().empty())
    {
        loadPskFile(keys.pskFileName());
    }
}
