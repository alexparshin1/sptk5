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

#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <sptk5/net/Host.h>
#include <sptk5/net/TCPSocket.h>

namespace sptk {

/**
 * @addtogroup network Network Classes.
 * @{
 */

/**
 * @brief A PROXY protocol header: the addresses a proxy advertised for a connection.
 *
 * The header is prepended to a connection by the proxy that sits in front of the server, and
 * carries what the server would have learned with getsockname()/getpeername() had the client
 * connected to it directly: the family, the protocol, and the source and destination addresses
 * and ports.
 *
 * Two wire formats exist: v1 is one line of ASCII text, v2 is binary with TLV extensions. This
 * class stores the parsed result; it never owns the bytes it was parsed from.
 */
class SP_EXPORT ProxyHeader
{
public:
    /// The family the advertised addresses belong to.
    enum class Family : uint8_t
    {
        Unspecified = 0x00,
        IPv4 = 0x01,
        IPv6 = 0x02,
        Unix = 0x03,
    };

    /// The transport protocol the advertised addresses travel over.
    enum class Protocol : uint8_t
    {
        Unspecified = 0x00,
        Stream = 0x01,   // TCP
        Datagram = 0x02, // UDP
    };

    /// The v2 command: the connection was made by the proxy itself (health check) or for a client.
    enum class Command : uint8_t
    {
        Local = 0x00,
        Proxy = 0x01,
    };

    /// The v2 SSL TLV subtypes, for what this class exposes about a TLS-fronted connection.
    enum class SslSubtype : uint8_t
    {
        Version = 0x21,
        CommonName = 0x22,
        Cipher = 0x23,
    };

    ProxyHeader() noexcept = default;

    /**
     * @brief Whether this header describes the connection itself rather than a client's.
     *
     * True for a LOCAL command (a proxy health check) and for an UNKNOWN or unspecified
     * advertisement: for those the server must fall back to its own socket addresses.
     */
    [[nodiscard]] bool useLocalAddresses() const noexcept
    {
        return m_useLocalAddresses;
    }

    [[nodiscard]] Family family() const noexcept
    {
        return m_family;
    }

    [[nodiscard]] Protocol protocol() const noexcept
    {
        return m_protocol;
    }

    [[nodiscard]] Command command() const noexcept
    {
        return m_command;
    }

    [[nodiscard]] const std::string& sourceAddress() const noexcept
    {
        return m_sourceAddress;
    }

    [[nodiscard]] const std::string& destinationAddress() const noexcept
    {
        return m_destinationAddress;
    }

    [[nodiscard]] uint16_t sourcePort() const noexcept
    {
        return m_sourcePort;
    }

    [[nodiscard]] uint16_t destinationPort() const noexcept
    {
        return m_destinationPort;
    }

    /**
     * @brief The advertised source address in the form a sockaddr_in holds it.
     *
     * The text form is what a log line wants; a connection object, a sockaddr_in or an IPv4
     * allow list wants the four bytes, and converting them back from text through inet_pton is
     * a round trip that can fail on a value this class produced itself. Absent when the header
     * is not IPv4. The value is what sin_addr.s_addr holds for the address: the bytes in network
     * order, read as the host's integer.
     */
    [[nodiscard]] const std::optional<uint32_t>& sourceIPv4() const noexcept
    {
        return m_sourceIPv4;
    }

    /**
     * @brief The TLS common name from the v2 SSL TLV, if one was present.
     */
    [[nodiscard]] const std::optional<std::string>& commonName() const noexcept
    {
        return m_commonName;
    }

    /**
     * @brief The TLS version string from the v2 SSL TLV, if one was present.
     */
    [[nodiscard]] const std::optional<std::string>& tlsVersion() const noexcept
    {
        return m_tlsVersion;
    }

    /**
     * @brief Replace the advertised addresses and ports with the connection's own.
     *
     * Used when the header says the connection is local or unspecified: the server then knows
     * nothing about the client beyond its socket, and that socket is the answer.
     */
    void useLocal(const sockaddr_in* localSource, const sockaddr_in* localDestination) noexcept;

private:
    friend class ProxyProtocol;

    Family   m_family {Family::Unspecified};
    Protocol m_protocol {Protocol::Unspecified};
    Command  m_command {Command::Proxy};

    std::string m_sourceAddress;
    std::string m_destinationAddress;
    uint16_t    m_sourcePort {0};
    uint16_t    m_destinationPort {0};

    /// The advertised source address as sin_addr.s_addr holds it, when the header is IPv4.
    std::optional<uint32_t> m_sourceIPv4;

    std::optional<std::string> m_commonName;
    std::optional<std::string> m_tlsVersion;

    bool m_useLocalAddresses {false};
};

/**
 * @brief Reads and parses a PROXY protocol header from a stream or a buffer.
 *
 * The receiver must be configured to expect the protocol on a given listener - it never guesses
 * whether a header is present. A header that does not parse is an error and the connection must
 * be dropped: an untrusted party must not be able to make its connection look like it came from
 * an address it did not.
 *
 * The two wire formats are distinguished by their first bytes, exactly as the protocol defines:
 * a v2 header starts with a 12-byte signature followed by version 2, a v1 header starts with
 * the ASCII "PROXY". Anything else is not a PROXY header at all.
 *
 * Limits this class enforces:
 * - v1: at most 107 bytes of line including the CRLF, as the protocol defines.
 * - v2: at most 232 bytes for the whole header, signature, addresses and TLVs included. The
 *   protocol's length field is a 16-bit count of the bytes after the 16-byte fixed part, so
 *   65535 is the wire maximum; 232 is 16 plus the largest address block the protocol defines
 *   (AF_UNIX, 216 bytes), which covers every header that carries no TLV beyond it. A receiver
 *   that refuses a longer one rejects TLVs it does not use, and says so in the error.
 *
 * @throws Exception for a header that is malformed, truncated beyond the limits above, or
 *         announces a family, protocol or command this class does not accept.
 */
class SP_EXPORT ProxyProtocol
{
public:
    /**
     * @brief Whether a listener expects a PROXY protocol header, and of which version.
     *
     * The configuration names this per listener; the receiver never guesses. Nothing changes for
     * a listener set to none: the connection starts with the bytes of its own protocol.
     */
    enum class Version : uint8_t
    {
        None = 0, ///< No header is expected; the connection starts with MQTT/TLS bytes.
        V1,       ///< One ASCII line is expected before the protocol handshake.
        V2,       ///< The binary header is expected; a v1 line is refused.
    };

    /// The longest v1 line the protocol allows, including its CRLF.
    static constexpr std::size_t MaxV1LineLength = 107;

    /// The v2 signature: 12 bytes, with a null byte at position 5.
    static constexpr std::size_t V2SignatureLength = 12;

    /// The longest v2 header this receiver reads. The protocol defines the length field as a
    /// 16-bit count of the bytes after the 16-byte fixed part, so 65535 is the wire maximum;
    /// 232 is 16 plus the AF_UNIX address block, the largest the protocol defines. Refusing a
    /// longer header is a limit this class imposes, not the protocol's: the TLVs beyond that
    /// point are ones this class does not expose.
    static constexpr std::size_t MaxV2HeaderLength = 16 + 216;

    /**
     * @brief Read exactly one header from a socket, or throw.
     *
     * The bytes that follow the header belong to the next protocol: a proxy that pipelined a
     * header with the first application packet (a ClientHello, an MQTT CONNECT) in one segment
     * would otherwise lose them. Nothing is read beyond the header, so the caller can wrap the
     * socket in TLS or hand it to the protocol layer with the rest of the stream intact.
     * @param socket        The connected socket.
     * @param header        The parsed header; filled in on success.
     * @param expect        Which version the listener expects: V1 or V2. The class never guesses
     *                      a version; None means no header at all and is refused here.
     * @param timeout       How long to wait for the header to arrive; a silent client must not
     *                      hold the caller's thread, which for a server is the accept loop. The
     *                      wait is for the whole header, not for each byte: a client that
     *                      trickles a byte at a time cannot extend it. 0 waits forever.
     * @throws Exception    If the stream ended, the bytes that arrived are not a valid header,
     *                      or the header did not arrive within @a timeout.
     */
    static void read(TCPSocket& socket, ProxyHeader& header, Version expect,
                     std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

    /**
     * @brief Parse a header already read, from the bytes of one read.
     * @param buffer        The bytes that arrived, starting at the first byte of the header.
     * @param header        The parsed header; filled in on success.
     * @param expect        Which version the listener expects; anything but None refuses a header
     *                      of another version rather than guessing which one it was meant to be.
     * @return              How many bytes the header occupied, or 0 if the bytes are a partial
     *                      header and the caller should read more and try again.
     * @throws Exception    If the bytes are a header that cannot be valid - truncated past the
     *                      protocol's limits, a duplicate or non-UTF-8 SSL field, an unknown
     *                      command or family - or of a version the listener did not ask for.
     */
    static std::size_t parse(std::span<const uint8_t> buffer, ProxyHeader& header, Version expect);

private:
    static std::size_t parseV1(std::span<const uint8_t> buffer, ProxyHeader& header);
    static std::size_t parseV2(std::span<const uint8_t> buffer, ProxyHeader& header);

    static void parseSslTlv(std::span<const uint8_t> value, ProxyHeader& header);
};

/**
 * @brief Render an IPv4 or IPv6 address in the protocol's canonical text form.
 * @param address       The address in network byte order.
 * @return the dotted or colon-separated text.
 */
SP_EXPORT std::string ipv4Text(uint32_t address) noexcept;
SP_EXPORT std::string ipv6Text(const uint8_t* address) noexcept;

/**
 * @}
 */

} // namespace sptk
