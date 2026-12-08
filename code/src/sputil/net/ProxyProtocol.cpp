/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  This library is free software; you can redistribute it and/or modify it     ║
║  under the terms of the GNU Library General Public License as published by   ║
║  the Free Software Foundation; either version 2 of the License, or (at your  ║
║  option) any later version.                                                  ║
║                                                                              ║
║  This library is distributed in the hope that it will be useful, but         ║
║  WITHOUT ANY WARRANTY; without even the implied warranty of                  ║
║  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Library    ║
║  General Public License for more details.                                    ║
║                                                                              ║
║  You should have received a copy of the GNU Library General Public License   ║
║  along with this library; if not, write to the Free Software Foundation,     ║
║  Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA.                ║
╚══════════════════════════════════════════════════════════════════════════════╝
*/

#include <sptk5/net/ProxyProtocol.h>

#include <algorithm>
#include <cstring> // memcpy: safe copy of wire-order integers into host-order values.
#include <string_view>

#include <sptk5/Exception.h>
#include <sptk5/net/TCPSocket.h>

#ifndef _WIN32
#include <arpa/inet.h>
#else
#include <ws2tcpip.h>
#endif

using std::span;

namespace sptk {

namespace {

/// The v2 signature: 12 bytes, with a null byte at position 5. Never a C string.
constexpr uint8_t V2Signature[12] = {0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A,
                                     0x51, 0x55, 0x49, 0x54, 0x0A};

/// The TLV type of the v2 SSL block.
constexpr uint8_t TypeSsl = 0x20;

constexpr uint8_t SslSubTypeVersion = 0x21;
constexpr uint8_t SslSubTypeCommonName = 0x22;

/// The client bit that marks the connection as TLS and carries the certificate fields.
constexpr uint8_t ClientSsl = 0x01;

/// A v1 line of at most this many bytes, CRLF included, is one the protocol allows.
constexpr std::size_t V1MaximumLine = ProxyProtocol::MaxV1LineLength;

/**
 * @brief Find the CRLF that ends a v1 line, within the protocol's maximum.
 *
 * Only the first V1MaximumLine bytes are examined: the buffer may hold application data the proxy
 * pipelined after the header, and a CR or an LF in that data is not a line end. A line whose CRLF
 * is not inside the limit is not a header the protocol allows.
 * @return the index of the '\r', or -1 when no complete line is present.
 */
int findLineEnd(std::span<const uint8_t> buffer) noexcept
{
    const auto limit = std::min(buffer.size(), V1MaximumLine);
    for (std::size_t i = 0; i + 1 < limit; ++i)
    {
        if (buffer[i] == '\r')
        {
            if (buffer[i + 1] == '\n')
            {
                return static_cast<int>(i);
            }
            return -1; // A lone CR is not a line end.
        }
    }
    return -1;
}

/**
 * @brief Decode one decimal number of a v1 line.
 * @param text          The token, without leading or trailing spaces.
 * @param value         The decoded value; untouched when the token is invalid.
 * @param limit         One past the largest accepted value.
 * @return true if the token is a number in range.
 */
bool parseToken(std::string_view text, unsigned& value, unsigned limit) noexcept
{
    if (text.empty() || text.size() > 10)
    {
        return false;
    }
    unsigned result = 0;
    for (const char c: text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        result = result * 10 + static_cast<unsigned>(c - '0');
        if (result >= limit)
        {
            return false;
        }
    }
    value = result;
    return true;
}

/**
 * @brief Check that a v2 TLV value is valid UTF-8.
 *
 * The protocol defines the SSL common name and the TLS version as UTF-8 strings. A value that
 * is not UTF-8 is a header this receiver must not accept: it came from a sender that either is
 * not speaking the protocol or is trying to smuggle bytes past a parser that trusts it.
 */
bool isUtf8(std::string_view value) noexcept
{
    std::size_t i = 0;
    while (i < value.size())
    {
        const uint8_t first = static_cast<uint8_t>(value[i]);
        std::size_t width;
        if (first < 0x80)
        {
            width = 1;
        }
        else if ((first & 0xE0) == 0xC0)
        {
            width = 2;
        }
        else if ((first & 0xF0) == 0xE0)
        {
            width = 3;
        }
        else if ((first & 0xF8) == 0xF0)
        {
            width = 4;
        }
        else
        {
            return false; // A continuation byte or an invalid lead byte.
        }
        if (i + width > value.size())
        {
            return false;
        }
        for (std::size_t j = 1; j < width; ++j)
        {
            const uint8_t next = static_cast<uint8_t>(value[i + j]);
            if ((next & 0xC0) != 0x80)
            {
                return false;
            }
        }
        i += width;
    }
    return true;
}

/**
 * @brief Read one TLV and return how many bytes it occupied.
 * @param buffer        The TLV area.
 * @param offset        Where this TLV starts.
 * @param value         Filled with the TLV's value.
 * @return the number of bytes consumed, or 0 on a malformed TLV.
 */
std::size_t readTlv(std::span<const uint8_t> buffer, std::size_t& offset, std::string& value) noexcept
{
    if (offset + 3 > buffer.size())
    {
        return 0;
    }
    const uint16_t length = static_cast<uint16_t>(buffer[offset + 1] << 8 | buffer[offset + 2]);
    if (length > buffer.size() - offset - 3)
    {
        return 0; // The value runs past the end of the TLV area.
    }
    value.assign(reinterpret_cast<const char*>(buffer.data() + offset + 3), length);
    return 3 + length;
}

} // namespace

void ProxyHeader::useLocal(const sockaddr_in* localSource,
                           const sockaddr_in* localDestination) noexcept
{
    m_useLocalAddresses = true;
    m_family = Family::IPv4;
    m_protocol = Protocol::Stream;
    m_sourceAddress = localSource ? ipv4Text(localSource->sin_addr.s_addr) : std::string {};
    m_destinationAddress = localDestination ? ipv4Text(localDestination->sin_addr.s_addr) : std::string {};
    m_sourceIPv4 = localSource ? std::optional {localSource->sin_addr.s_addr} : std::nullopt;
    m_sourcePort = localSource ? ntohs(localSource->sin_port) : 0;
    m_destinationPort = localDestination ? ntohs(localDestination->sin_port) : 0;
}

std::string ipv4Text(uint32_t address) noexcept
{
    char  buffer[INET_ADDRSTRLEN] = {0};
    auto* text = inet_ntop(AF_INET, &address, buffer, sizeof(buffer));
    return text ? std::string {text} : std::string {};
}

std::string ipv6Text(const uint8_t* address) noexcept
{
    char  buffer[INET6_ADDRSTRLEN] = {0};
    auto* text = inet_ntop(AF_INET6, address, buffer, sizeof(buffer));
    return text ? std::string {text} : std::string {};
}

std::size_t ProxyProtocol::parse(std::span<const uint8_t> buffer, ProxyHeader& header, const Version expect)
{
    if (buffer.empty())
    {
        return 0;
    }

    const bool v2Prefix = buffer.size() >= V2SignatureLength &&
        std::equal(V2Signature, V2Signature + V2SignatureLength, buffer.begin());
    const bool v1Prefix = buffer.size() >= 5 &&
        std::string_view {reinterpret_cast<const char*>(buffer.data()), 5} == "PROXY";

    // A header of a version the listener did not ask for is refused, not parsed: a v1 line that
    // arrived where v2 was asked for, or a v2 header where v1 was, is a configuration mismatch a
    // person has to see rather than a format the receiver should silently work around. The check
    // only fires once the buffer holds enough bytes to tell the versions apart; a buffer that is
    // still short of that is a partial header, and the caller reads more before asking again.
    const bool enoughForVersionCheck = buffer.size() >= std::max(static_cast<std::size_t>(5),
                                                                  V2SignatureLength);
    if (enoughForVersionCheck)
    {
        if (expect == Version::V2 && !v2Prefix)
        {
            throw Exception("A listener that expects PROXY protocol v2 received a v1 line or an unknown "
                            "opening sequence.");
        }
        if (expect == Version::V1 && !v1Prefix)
        {
            throw Exception("A listener that expects PROXY protocol v1 received a header that does not "
                            "start with \"PROXY\".");
        }
    }

    if (v2Prefix)
    {
        return parseV2(buffer, header);
    }

    if (v1Prefix)
    {
        return parseV1(buffer, header);
    }

    // Could still be a partial header: the first bytes match a prefix of a known format.
    if (buffer.size() < V2SignatureLength &&
        std::equal(buffer.begin(), buffer.end(), V2Signature, V2Signature + buffer.size()))
    {
        return 0; // A partial v2 signature: read more.
    }
    if (buffer.size() < 5 &&
        std::string_view {reinterpret_cast<const char*>(buffer.data()), buffer.size()} ==
            std::string_view {"PROXY", buffer.size()})
    {
        return 0; // A partial v1 header: read more.
    }

    throw Exception("The first bytes of a connection are not a PROXY protocol header.");
}

void ProxyProtocol::read(TCPSocket& socket, ProxyHeader& header, const Version expect,
                         const std::chrono::milliseconds timeout)
{
    if (expect == Version::None)
    {
        throw Exception("A listener that reads no PROXY protocol header cannot have one read for it.");
    }

    // The header is at most MaxV2HeaderLength bytes, so one peek buffer is always enough to hold
    // all of it. Peeking keeps the bytes in the socket: a proxy that pipelined the header with
    // the first application packet in one segment must not have that packet's leading bytes
    // swallowed. The bytes are then consumed exactly, and the stream starts where the header
    // ended.
    const auto deadline = timeout.count() > 0
        ? std::optional {std::chrono::steady_clock::now() + timeout}
        : std::nullopt;

    uint8_t     buffer[MaxV2HeaderLength] = {0};
    std::size_t headerLength = 0;
    for (;;)
    {
        auto wait = timeout;
        if (deadline)
        {
            // One deadline for the whole header: a client that sends a byte just before each
            // timeout must not be able to hold the caller's thread indefinitely.
            wait = std::chrono::duration_cast<std::chrono::milliseconds>(
                *deadline - std::chrono::steady_clock::now());
            if (wait.count() <= 0)
            {
                throw TimeoutException("A PROXY protocol header did not arrive within " +
                                       std::to_string(timeout.count()) + " ms.");
            }
        }

        // Peeking does not consume, so every peek starts again at the first byte of the stream
        // and has to land in the same place in the buffer.
        const auto peeked = static_cast<std::size_t>(socket.peek(buffer, sizeof(buffer), wait));
        if (peeked == 0)
        {
            throw Exception("The connection ended before a PROXY protocol header arrived.");
        }

        headerLength = parse(std::span {buffer, peeked}, header, expect);
        if (headerLength > 0)
        {
            break;
        }
        if (peeked >= sizeof(buffer))
        {
            // A complete buffer that still does not hold a header: the header is longer than
            // this receiver accepts, and another peek would return the same bytes forever.
            throw Exception("A PROXY protocol header longer than this receiver accepts arrived.");
        }
    }

    // Consume exactly the header, and no byte of whatever the proxy pipelined after it. The
    // bytes are already in the receive queue - a peek has just returned them - but a stream read
    // is allowed to return less than asked for, so the loop keeps the count exact.
    std::size_t consumed = 0;
    while (consumed < headerLength)
    {
        const auto bytes = socket.read(buffer + consumed, headerLength - consumed);
        if (bytes == 0)
        {
            throw Exception("The connection ended before the full PROXY protocol header arrived.");
        }
        consumed += bytes;
    }
}

std::size_t ProxyProtocol::parseV1(std::span<const uint8_t> buffer, ProxyHeader& header)
{
    const int lineEnd = findLineEnd(buffer);
    if (lineEnd < 0)
    {
        return 0; // A partial line: the caller reads more and tries again.
    }

    const std::string_view line {reinterpret_cast<const char*>(buffer.data()),
                                  static_cast<std::size_t>(lineEnd)};

    std::vector<std::string_view> tokens;
    std::size_t                   start = 6; // Skip "PROXY ".
    while (start < line.size())
    {
        while (start < line.size() && line[start] == ' ')
        {
            ++start;
        }
        if (start >= line.size())
        {
            break;
        }
        const auto end = line.find(' ', start);
        if (end == std::string_view::npos)
        {
            tokens.push_back(line.substr(start));
            break;
        }
        tokens.push_back(line.substr(start, end - start));
        start = end + 1;
    }

    header.m_useLocalAddresses = false;
    header.m_family = ProxyHeader::Family::Unspecified;
    header.m_protocol = ProxyHeader::Protocol::Unspecified;
    header.m_command = ProxyHeader::Command::Proxy;
    header.m_commonName.reset();
    header.m_tlsVersion.reset();
    header.m_sourceIPv4.reset();

    if (tokens.size() == 1)
    {
        // "PROXY UNKNOWN": the sender speaks the protocol but filled in nothing.
        if (tokens[0] != "UNKNOWN")
        {
            throw Exception("A PROXY protocol v1 line carries one token only when it is UNKNOWN.");
        }
        header.m_useLocalAddresses = true;
        return static_cast<std::size_t>(lineEnd) + 2; // The line, CRLF included.
    }

    if (tokens.size() != 5)
    {
        throw Exception("A PROXY protocol v1 line carries five space-separated fields.");
    }

    const std::string_view family = tokens[0];
    if (family == "TCP4")
    {
        header.m_family = ProxyHeader::Family::IPv4;
    }
    else if (family == "TCP6")
    {
        header.m_family = ProxyHeader::Family::IPv6;
    }
    else
    {
        throw Exception("A PROXY protocol v1 line names " + std::string(family) +
                        " as its family; only TCP4 and TCP6 are accepted.");
    }
    header.m_protocol = ProxyHeader::Protocol::Stream;

    uint8_t source[16] = {0};
    uint8_t destination[16] = {0};
    const auto  af = header.m_family == ProxyHeader::Family::IPv4 ? AF_INET : AF_INET6;
    const std::string sourceString(tokens[1]);
    const std::string destString(tokens[2]);
    if (inet_pton(af, sourceString.c_str(), source) <= 0 ||
        inet_pton(af, destString.c_str(), destination) <= 0)
    {
        throw Exception("A PROXY protocol v1 line carries an address that is not an "
                        "address of its announced family.");
    }
    if (header.m_family == ProxyHeader::Family::IPv4)
    {
        uint32_t sourceAddress = 0;
        memcpy(&sourceAddress, source, sizeof(sourceAddress));
        header.m_sourceAddress = ipv4Text(sourceAddress);
        header.m_sourceIPv4 = sourceAddress;

        uint32_t destinationAddress = 0;
        memcpy(&destinationAddress, destination, sizeof(destinationAddress));
        header.m_destinationAddress = ipv4Text(destinationAddress);
    }
    else
    {
        header.m_sourceAddress = ipv6Text(source);
        header.m_destinationAddress = ipv6Text(destination);
    }

    unsigned sourcePort = 0;
    unsigned destinationPort = 0;
    if (!parseToken(tokens[3], sourcePort, 65536) || !parseToken(tokens[4], destinationPort, 65536))
    {
        throw Exception("A PROXY protocol v1 line carries a port that is not a number in 0..65535.");
    }
    header.m_sourcePort = static_cast<uint16_t>(sourcePort);
    header.m_destinationPort = static_cast<uint16_t>(destinationPort);

    return static_cast<std::size_t>(lineEnd) + 2;
}

std::size_t ProxyProtocol::parseV2(std::span<const uint8_t> buffer, ProxyHeader& header)
{
    if (buffer.size() < 16)
    {
        return 0; // A partial fixed header: read more.
    }

    const uint8_t version = buffer[12] >> 4;
    const uint8_t command = buffer[12] & 0x0F;
    if (version != 2)
    {
        throw Exception("A PROXY protocol v2 header carries version " + std::to_string(version) + ".");
    }
    if (command != static_cast<uint8_t>(ProxyHeader::Command::Local) &&
        command != static_cast<uint8_t>(ProxyHeader::Command::Proxy))
    {
        throw Exception("A PROXY protocol v2 header carries an unassigned command.");
    }
    header.m_command = command == 0 ? ProxyHeader::Command::Local : ProxyHeader::Command::Proxy;
    header.m_useLocalAddresses = command == 0; // LOCAL: use the socket's own addresses.
    header.m_family = ProxyHeader::Family::Unspecified;
    header.m_protocol = ProxyHeader::Protocol::Unspecified;
    header.m_commonName.reset();
    header.m_tlsVersion.reset();
    header.m_sourceIPv4.reset();

    const uint8_t familyByte = buffer[13] >> 4;
    const uint8_t protocolByte = buffer[13] & 0x0F;

    switch (familyByte)
    {
    case 0x0: // AF_UNSPEC: the sender filled in nothing.
        header.m_family = ProxyHeader::Family::Unspecified;
        header.m_protocol = ProxyHeader::Protocol::Unspecified;
        header.m_useLocalAddresses = true;
        break;
    case 0x1:
        header.m_family = ProxyHeader::Family::IPv4;
        break;
    case 0x2:
        header.m_family = ProxyHeader::Family::IPv6;
        break;
    case 0x3:
        header.m_family = ProxyHeader::Family::Unix;
        break;
    default:
        throw Exception("A PROXY protocol v2 header carries an unknown address family.");
    }

    switch (protocolByte)
    {
    case 0x0: // UNSPEC: the sender filled in nothing.
        header.m_protocol = ProxyHeader::Protocol::Unspecified;
        header.m_useLocalAddresses = true;
        break;
    case 0x1:
        header.m_protocol = ProxyHeader::Protocol::Stream;
        break;
    case 0x2:
        header.m_protocol = ProxyHeader::Protocol::Datagram;
        break;
    default:
        throw Exception("A PROXY protocol v2 header carries an unknown transport protocol.");
    }

    // The 15th and 16th bytes are the length field in network byte order: the number of bytes
    // that follow the 16-byte fixed part, addresses and TLVs together. The protocol header is
    // always exactly 16 + this value, so a receiver consumes precisely that many bytes and the
    // application data that a proxy pipelined after the header is never touched.
    uint16_t lengthField = 0;
    memcpy(&lengthField, buffer.data() + 14, sizeof(lengthField));
    lengthField = ntohs(lengthField);
    if (lengthField > MaxV2HeaderLength - 16)
    {
        throw Exception("A PROXY protocol v2 header is longer than this receiver accepts (16 + " +
                        std::to_string(lengthField) + " bytes).");
    }
    const std::size_t headerSize = 16 + lengthField;
    if (buffer.size() < headerSize)
    {
        return 0; // A partial header: read more.
    }

    // The address block is a fixed size per family; the length field may be larger when the
    // sender adds TLVs after it.
    const uint16_t addressLength = static_cast<uint16_t>(
        header.m_family == ProxyHeader::Family::IPv6   ? 36 :
        header.m_family == ProxyHeader::Family::Unix   ? 216 :
        header.m_family == ProxyHeader::Family::IPv4   ? 12 : 0);
    if (addressLength > lengthField)
    {
        throw Exception("A PROXY protocol v2 address block is longer than the header.");
    }
    const std::span<const uint8_t> addresses {buffer.data() + 16, addressLength};

    switch (header.m_family)
    {
    case ProxyHeader::Family::IPv4:
        {
            uint32_t sourceAddress = 0;
            memcpy(&sourceAddress, addresses.data(), sizeof(sourceAddress));
            header.m_sourceAddress = ipv4Text(sourceAddress);
            header.m_sourceIPv4 = sourceAddress;

            uint32_t destinationAddress = 0;
            memcpy(&destinationAddress, addresses.data() + 4, sizeof(destinationAddress));
            header.m_destinationAddress = ipv4Text(destinationAddress);

            uint16_t sourcePort = 0;
            memcpy(&sourcePort, addresses.data() + 8, sizeof(sourcePort));
            header.m_sourcePort = ntohs(sourcePort);

            uint16_t destinationPort = 0;
            memcpy(&destinationPort, addresses.data() + 10, sizeof(destinationPort));
            header.m_destinationPort = ntohs(destinationPort);
        }
        break;
    case ProxyHeader::Family::IPv6:
        header.m_sourceAddress = ipv6Text(addresses.data());
        header.m_destinationAddress = ipv6Text(addresses.data() + 16);
        {
            uint16_t sourcePort = 0;
            memcpy(&sourcePort, addresses.data() + 32, sizeof(sourcePort));
            header.m_sourcePort = ntohs(sourcePort);
            uint16_t destinationPort = 0;
            memcpy(&destinationPort, addresses.data() + 34, sizeof(destinationPort));
            header.m_destinationPort = ntohs(destinationPort);
        }
        break;
    case ProxyHeader::Family::Unix:
        // AF_UNIX: the addresses are opaque 108-byte names, and this release does not use them.
        header.m_useLocalAddresses = true;
        break;
    case ProxyHeader::Family::Unspecified:
        break;
    }

    // The TLV area is everything the length field declares beyond the address block.
    std::span<const uint8_t> tlv {buffer.data() + 16 + addressLength,
                                  static_cast<std::size_t>(lengthField) - addressLength};
    std::size_t              offset = 0;
    while (offset < tlv.size())
    {
        const uint8_t type = tlv[offset];
        std::string   value;
        const auto    consumed = readTlv(tlv, offset, value);
        if (consumed == 0)
        {
            throw Exception("A PROXY protocol v2 header carries a malformed TLV.");
        }
        if (type == TypeSsl)
        {
            if (header.m_command == ProxyHeader::Command::Local)
            {
                throw Exception("A PROXY protocol v2 LOCAL header carries an SSL TLV.");
            }
            parseSslTlv(std::span {reinterpret_cast<const uint8_t*>(value.data()), value.size()}, header);
        }
        offset += consumed;
    }

    return headerSize; // The header is exactly 16 + len bytes, as the protocol defines it.
}

void ProxyProtocol::parseSslTlv(std::span<const uint8_t> value, ProxyHeader& header)
{
    if (value.size() < 5)
    {
        throw Exception("A PROXY protocol v2 SSL TLV is too short to carry its own fields.");
    }
    const uint8_t clientBits = value[0];
    if (!(clientBits & ClientSsl))
    {
        return; // No TLS on this side of the proxy; nothing to expose.
    }

    std::size_t offset = 5; // Skip the client bits and the verify field.
    std::span<const uint8_t> sub {value.data() + offset, value.size() - offset};
    std::size_t              subOffset = 0;
    while (subOffset < sub.size())
    {
        const uint8_t subtype = sub[subOffset];
        std::string   text;
        const auto    consumed = readTlv(sub, subOffset, text);
        if (consumed == 0)
        {
            throw Exception("A PROXY protocol v2 SSL TLV carries a malformed sub-TLV.");
        }
        if (subtype == SslSubTypeVersion || subtype == SslSubTypeCommonName)
        {
            // The protocol defines these as UTF-8; a value that is not UTF-8 is refused rather
            // than carried through to a log or an ACL that would have to guess what it means.
            if (!isUtf8(std::string_view {text}))
            {
                throw Exception("A PROXY protocol v2 SSL field is not valid UTF-8.");
            }
            if (subtype == SslSubTypeVersion)
            {
                header.m_tlsVersion = std::move(text);
            }
            else
            {
                header.m_commonName = std::move(text);
            }
        }
        subOffset += consumed;
    }
}

} // namespace sptk