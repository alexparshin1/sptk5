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

#include "sptk5/net/SSLKeys.h"
#include <sptk5/Buffer.h>
#include <cctype>
#include <fstream>
#include <sstream> // libc++

using namespace std;
using namespace sptk;

SSLKeys::SSLKeys(filesystem::path privateKeyFileName, filesystem::path certificateFileName,
                 String password, filesystem::path caFileName, const int verifyMode,
                 const int verifyDepth, filesystem::path pskFileName)
    : m_privateKeyFileName(std::move(privateKeyFileName))
    , m_certificateFileName(std::move(certificateFileName))
    , m_password(std::move(password))
    , m_caFileName(std::move(caFileName))
    , m_pskFileName(std::move(pskFileName))
    , m_verifyMode(verifyMode)
    , m_verifyDepth(verifyDepth)
{
}

SSLKeys::SSLKeys(const SSLKeys& other)
{
    const scoped_lock lock(m_mutex);
    assign(other);
}

SSLKeys& SSLKeys::operator=(const SSLKeys& other)
{
    const scoped_lock lock(m_mutex, other.m_mutex);
    if (&other == this)
    {
        return *this;
    }
    assign(other);
    return *this;
}

void SSLKeys::assign(const SSLKeys& other)
{
    m_privateKeyFileName = other.m_privateKeyFileName;
    m_certificateFileName = other.m_certificateFileName;
    m_password = other.m_password;
    m_caFileName = other.m_caFileName;
    m_pskFileName = other.m_pskFileName;
    m_pskIdentities = other.m_pskIdentities;
    m_verifyMode = other.m_verifyMode;
    m_verifyDepth = other.m_verifyDepth;
}

filesystem::path SSLKeys::privateKeyFileName() const
{
    const scoped_lock lock(m_mutex);
    return m_privateKeyFileName;
}

filesystem::path SSLKeys::certificateFileName() const
{
    const scoped_lock lock(m_mutex);
    return m_certificateFileName;
}

String SSLKeys::password() const
{
    const scoped_lock lock(m_mutex);
    return m_password;
}

filesystem::path SSLKeys::caFileName() const
{
    const scoped_lock lock(m_mutex);
    return m_caFileName;
}

filesystem::path SSLKeys::pskFileName() const
{
    const scoped_lock lock(m_mutex);
    return m_pskFileName;
}

void SSLKeys::setPskFileName(filesystem::path pskFileName)
{
    const scoped_lock lock(m_mutex);
    m_pskFileName = std::move(pskFileName);
}

void SSLKeys::setPskIdentities(std::map<std::string, std::string> identities)
{
    const scoped_lock lock(m_mutex);
    m_pskIdentities = std::move(identities);
}

std::map<std::string, std::string> SSLKeys::pskIdentities() const
{
    const scoped_lock lock(m_mutex);
    return m_pskIdentities;
}

bool SSLKeys::hasPskIdentities() const
{
    const scoped_lock lock(m_mutex);
    return !m_pskIdentities.empty();
}

int SSLKeys::verifyMode() const
{
    const scoped_lock lock(m_mutex);
    return m_verifyMode;
}

int SSLKeys::verifyDepth() const
{
    const scoped_lock lock(m_mutex);
    return m_verifyDepth;
}

namespace {
/// Value of one hexadecimal digit, or -1 when it is not one.
int pskHexDigit(const char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
} // namespace

std::map<std::string, std::string> SSLKeys::readPskIdentities(const filesystem::path& pskFileName)
{
    std::ifstream file(pskFileName);
    if (!file)
    {
        throw Exception("Can't read the pre-shared key file " + pskFileName.string());
    }

    std::map<std::string, std::string> keys;

    std::string line;
    size_t      lineNumber = 0;
    while (std::getline(file, line))
    {
        ++lineNumber;

        if (const auto start = line.find_first_not_of(" \t\r"); start == std::string::npos)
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
        if (separator == std::string::npos || separator == 0 || separator + 1 >= line.size())
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " +
                            std::to_string(lineNumber) + ": expected identity:hex-key");
        }

        const std::string identity = line.substr(0, separator);
        std::string       hexKey = line.substr(separator + 1);
        while (!hexKey.empty() && std::isspace(static_cast<unsigned char>(hexKey.back())))
        {
            hexKey.pop_back();
        }

        if (hexKey.empty() || hexKey.size() % 2 != 0)
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " +
                            std::to_string(lineNumber) +
                            ": the key must be an even number of hexadecimal digits");
        }

        std::string key;
        key.reserve(hexKey.size() / 2);
        for (size_t i = 0; i < hexKey.size(); i += 2)
        {
            const auto high = pskHexDigit(hexKey[i]);
            const auto low = pskHexDigit(hexKey[i + 1]);
            if (high < 0 || low < 0)
            {
                throw Exception("Pre-shared key file " + pskFileName.string() + ", line " +
                                std::to_string(lineNumber) + ": the key is not hexadecimal");
            }
            key.push_back(static_cast<char>((high << 4) | low));
        }

        if (!keys.emplace(identity, std::move(key)).second)
        {
            throw Exception("Pre-shared key file " + pskFileName.string() + ", line " +
                            std::to_string(lineNumber) + ": identity '" + identity + "' appears twice");
        }
    }

    if (keys.empty())
    {
        throw Exception("Pre-shared key file " + pskFileName.string() + " holds no keys");
    }

    return keys;
}

String SSLKeys::ident() const
{
    const scoped_lock lock(m_mutex);
    stringstream      buffer;
    buffer << m_privateKeyFileName << "~"
           << m_certificateFileName << "~"
           << m_caFileName << "~"
           << m_pskFileName << "~"
           << m_verifyMode << "~"
           << m_verifyDepth;

    // The identifiers, not the keys: what the cache has to tell apart is one set of keys from
    // another, and a hash is enough for that. Two objects holding the same set agree, so a reload
    // that changed nothing reuses the context it already built.
    if (!m_pskIdentities.empty())
    {
        uint64_t hash = 1469598103934665603ULL;
        for (const auto& [identity, key]: m_pskIdentities)
        {
            for (const auto c: identity + ":" + key + ";")
            {
                hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ULL;
            }
        }
        buffer << "~psk:" << m_pskIdentities.size() << ":" << hash;
    }
    return buffer.str();
}

bool SSLKeys::empty() const
{
    return m_certificateFileName.empty();
}
