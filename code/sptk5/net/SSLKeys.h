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

#include <sptk5/String.h>
#include <sptk5/sptk.h>

#include <mutex>
#include <shared_mutex>

namespace sptk {
/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief SSL keys.
 */
class SP_EXPORT SSLKeys
{
public:
    /**
     * @brief Default constructor.
     */
    SSLKeys() = default;

    /**
     * @brief Constructor.
     *
     * The private key and certificates must be encoded with PEM format.
     * A single file containing the private key and certificate can be used by supplying it for both,
     * private key and certificate parameters.
     * If the private key is protected with password, then password can be supplied to auto-answer.
     * @param privateKeyFileName    Private key file name.
     * @param certificateFileName   Certificate file name.
     * @param password              Key file password.
     * @param caFileName            Optional CA (root certificate) file name.
     * @param verifyMode            Ether SSL_VERIFY_NONE (default), or SSL_VERIFY_PEER, for server can be ored with SSL_VERIFY_FAIL_IF_NO_PEER_CERT and/or SSL_VERIFY_CLIENT_ONCE.
     * @param verifyDepth           Connection verify depth.
     * @param pskFileName           Optional file of pre-shared keys, "identity:hex-key" per line.
     */
    SSLKeys(std::filesystem::path privateKeyFileName, std::filesystem::path certificateFileName, String password = "",
            std::filesystem::path caFileName = "", int verifyMode = 0, int verifyDepth = 0,
            std::filesystem::path pskFileName = "");

    /**
     * @brief Copy constructor.
     * @param other             The other object.
     */
    SSLKeys(const SSLKeys& other);

    /**
     * @brief Copy assignment.
     * @param other             The other object.
     */
    SSLKeys& operator=(const SSLKeys& other);

    /**
     * @brief Destructor.
     */
    virtual ~SSLKeys() noexcept = default;

    /**
     * @brief Unique SSL keys identifier, for SSL keys index.
     * @return SSL keys identifier.
     */
    [[nodiscard]] String ident() const;

    /**
     * @return private key file name.
     */
    [[nodiscard]] std::filesystem::path privateKeyFileName() const;

    /**
     * @return certificate file name.
     */
    [[nodiscard]] std::filesystem::path certificateFileName() const;

    /**
     * @return private key password.
     */
    [[nodiscard]] String password() const;

    /**
     * @return certificate authority file name.
     */
    [[nodiscard]] std::filesystem::path caFileName() const;

    /**
     * @return file of pre-shared keys, "identity:hex-key" per line; empty when PSK is not offered.
     */
    [[nodiscard]] std::filesystem::path pskFileName() const;

    /**
     * @brief Set the file of pre-shared keys.
     * @param pskFileName       Identity/key file, "identity:hex-key" per line.
     */
    void setPskFileName(std::filesystem::path pskFileName);

    /**
     * @return verify mode.
     */
    [[nodiscard]] int verifyMode() const;

    /**
     * @return number of certificates to verify.
     */
    [[nodiscard]] int verifyDepth() const;

    /**
     * @brief Check if keys are empty.
     * @return true if keys are empty.
     */
    [[nodiscard]] bool empty() const;

private:
    mutable std::mutex    m_mutex;               ///< Mutex that protects access to internal data.
    std::filesystem::path m_privateKeyFileName;  ///< Private key file name.
    std::filesystem::path m_certificateFileName; ///< Certificate file name.
    String                m_password;            ///< Private key password.
    std::filesystem::path m_caFileName;          ///< Certificate authority file name.
    std::filesystem::path m_pskFileName;         ///< Pre-shared keys file name.
    int                   m_verifyMode {0};      ///< Verify mode.
    int                   m_verifyDepth {0};     ///< Verify depth.

    /**
     * @brief Assign keys from another object.
     * @param other Another SSLKeys object.
     */
    void assign(const SSLKeys& other);
};

/**
 * @}
 */

} // namespace sptk
