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

#include <sptk5/sptk.h>

#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <openssl/ssl.h>
#include <sptk5/String.h>
#include <sptk5/net/SSLKeys.h>

namespace sptk {
/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief SSL connection context.
 */
class SP_EXPORT SSLContext
{
public:
    /**
     * @brief Constructor.
	 * @param cipherList		Cipher list. Use "ALL" if not known.
     * @param tlsOnly           If true, then use TLS only.
     */
    explicit SSLContext(const String& cipherList, bool tlsOnly = false);

    /**
     * @brief Loads private key and certificate(s).
     *
     * The private key and certificates must be encoded with PEM format.
     * A single file containing the private key and certificate can be used by supplying it for both,
     * private key and certificate parameters.
     * If the private key is protected with password, then password can be supplied to auto-answer.
     * @param keys                  Keys and certificates.
     */
    void loadKeys(const SSLKeys& keys);

    /**
     * Configure a private client context to verify the peer against a custom CA file, or the
     * system trust store when caFile is empty. Requires TLS 1.2 or newer.
     * Call before creating SSL sessions; never apply to a shared cached context.
     * Hostname/IP verification must additionally be configured on each SSL session.
     */
    void configureClientTrust(const String& caFile = "");

    /**
     * @brief Returns the SSL context handle.
     */
    [[nodiscard]] SSL_CTX* handle() const;

private:
    /// Pre-shared keys the server answers with, by the identity the client presents.
    using PskKeys = std::map<std::string, std::string>;

    mutable std::mutex       m_mutex;                     ///< Mutex that protects internal data.
    std::shared_ptr<SSL_CTX> m_ctx;                       ///< SSL connection context.
    String                   m_password;                  ///< Password for auto-answer in the callback function.
    static int               s_server_session_id_context; ///< Server session ID.

    /**
     * @brief Reads an "identity:hex-key" file and installs it as the context's PSK answer set.
     *
     * The set is owned by the context through OpenSSL's ex_data, so it lives exactly as long as the
     * context does and the callback needs no lock: it is filled once, here, and only read after.
     *
     * @param pskFileName       File to read.
     */
    void loadPskFile(const std::filesystem::path& pskFileName);

    /// Hands a set of keys to the context: what both the file reader and a caller with keys in
    /// memory end up doing. Takes ownership, and says what to name in a refusal.
    void installPskKeys(std::unique_ptr<std::map<std::string, std::string>> keys, const std::string& source);

    /**
     * @brief OpenSSL's server-side PSK callback.
     */
    static unsigned int pskServerCallback(SSL* ssl, const char* identity, unsigned char* psk, unsigned int maxPskLength);

    /**
     * @brief Password auto-reply callback function.
     */
    static int passwordReplyCallback(char* replyBuffer, int replySize, int rwflag, void* userdata);

    /**
     * @brief Throw SSL error.
     * @param humanDescription  Human-readable error description.
     */
    [[noreturn]] static void throwError(const String& humanDescription);
};

using SharedSSLContext = std::shared_ptr<SSLContext>;

/**
 * @}
 */
} // namespace sptk
