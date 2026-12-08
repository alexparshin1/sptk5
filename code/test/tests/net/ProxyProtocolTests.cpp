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

#include <gtest/gtest.h>
#include <sptk5/Exception.h>
#include <sptk5/net/ProxyProtocol.h>
#include <sptk5/net/TCPSocket.h>

#include <array>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <ws2tcpip.h>
#endif

using namespace std;
using namespace sptk;

namespace {

#ifdef _WIN32
/// Windows has no socketpair(); the socket-level tests that need a connected pair skip there.
constexpr bool HasSocketPair = false;
#else
constexpr bool HasSocketPair = true;

/// A connected stream pair with no port to pick: AF_UNIX sockets have the same read/write
/// semantics as the TCP sockets a listener hands to a PROXY header read.
struct SocketPair
{
    int fds[2] {-1, -1};

    SocketPair()
    {
        EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    }

    ~SocketPair()
    {
        if (fds[0] >= 0)
        {
            ::close(fds[0]);
            ::close(fds[1]);
        }
    }

    void send(const vector<uint8_t>& bytes) const
    {
        EXPECT_EQ(::send(fds[0], bytes.data(), bytes.size(), 0), static_cast<ssize_t>(bytes.size()));
    }
};

/// The socket object owns the handle once it is attached; the pair closes it, so the object
/// has to let go on every path out of the test - an assertion that returns early included.
struct DetachOnExit
{
    TCPSocket& socket;
    ~DetachOnExit()
    {
        socket.detach();
    }
};
#endif

/// The v2 signature, as the protocol defines it.
constexpr uint8_t V2Signature[12] = {0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A,
                                     0x51, 0x55, 0x49, 0x54, 0x0A};

/// Build a v1 line, CRLF included.
vector<uint8_t> v1Line(const string& line)
{
    vector<uint8_t> bytes(line.begin(), line.end());
    bytes.push_back('\r');
    bytes.push_back('\n');
    return bytes;
}

/// Build a v2 header with an IPv4 PROXY command.
///
/// The addresses go into the wire in network byte order, the ports are big-endian, and the
/// length field at offset 2 is the number of bytes that follow the 16-byte fixed part - that
/// is, the address block plus any TLVs. The parser reads exactly that many bytes and no more,
/// so a proxy that pipelined the header with application data cannot have the data swallowed.
vector<uint8_t> v2Ipv4(uint32_t source, uint32_t destination, uint16_t sourcePort, uint16_t destinationPort,
                       const vector<uint8_t>& tlv = {})
{
    vector<uint8_t> header;
    header.insert(header.end(), V2Signature, V2Signature + 12);
    header.push_back(0x21); // Version 2, PROXY command.
    header.push_back(0x11); // TCP over IPv4.
    const uint16_t addressLength = 12;
    const uint16_t length = addressLength + static_cast<uint16_t>(tlv.size());
    header.push_back(static_cast<uint8_t>(length >> 8));
    header.push_back(static_cast<uint8_t>(length & 0xFF));
    const uint8_t addresses[8] = {
        static_cast<uint8_t>(source >> 24),
        static_cast<uint8_t>(source >> 16),
        static_cast<uint8_t>(source >> 8),
        static_cast<uint8_t>(source),
        static_cast<uint8_t>(destination >> 24),
        static_cast<uint8_t>(destination >> 16),
        static_cast<uint8_t>(destination >> 8),
        static_cast<uint8_t>(destination)};
    header.insert(header.end(), addresses, addresses + 8);
    header.push_back(static_cast<uint8_t>(sourcePort >> 8));
    header.push_back(static_cast<uint8_t>(sourcePort & 0xFF));
    header.push_back(static_cast<uint8_t>(destinationPort >> 8));
    header.push_back(static_cast<uint8_t>(destinationPort & 0xFF));
    header.insert(header.end(), tlv.begin(), tlv.end());
    return header;
}

/// A TLV: type, big-endian length, value.
vector<uint8_t> tlv(uint8_t type, const vector<uint8_t>& value)
{
    vector<uint8_t> bytes {type, static_cast<uint8_t>(value.size() >> 8),
                           static_cast<uint8_t>(value.size() & 0xFF)};
    bytes.insert(bytes.end(), value.begin(), value.end());
    return bytes;
}

/// The SSL block a TLS-fronted proxy sends: client bits, verify, and sub-TLVs.
///
/// The sub-TLVs are already complete TLV records, so the caller passes them in as they appear
/// on the wire.
vector<uint8_t> sslTlv(const vector<uint8_t>& subTlvs, uint8_t clientBits = 0x01, uint32_t verify = 0)
{
    vector<uint8_t> value {clientBits};
    value.push_back(static_cast<uint8_t>(verify >> 24));
    value.push_back(static_cast<uint8_t>(verify >> 16));
    value.push_back(static_cast<uint8_t>(verify >> 8));
    value.push_back(static_cast<uint8_t>(verify));
    value.insert(value.end(), subTlvs.begin(), subTlvs.end());
    return tlv(0x20, value);
}

/// A complete TLV whose sub-TLV declares a length that runs past the end of the block.
vector<uint8_t> sslTlvWithTruncatedSubTlv()
{
    vector<uint8_t> value {0x01}; // Client bits: TLS present.
    value.insert(value.end(), {0x00, 0x00, 0x00, 0x00}); // Verify.
    value.insert(value.end(), {0x22, 0x00, 0x03, 'a'}); // A CN of length 3, with two bytes.
    return tlv(0x20, value);
}

} // namespace

TEST(ProxyProtocolV1, ParsesAnIpv4Line)
{
    const auto buffer = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_EQ(consumed, 44); // "PROXY TCP4 192.168.1.10 10.0.0.1 55555 443\r\n".
    EXPECT_EQ(header.family(), ProxyHeader::Family::IPv4);
    EXPECT_EQ(header.protocol(), ProxyHeader::Protocol::Stream);
    EXPECT_EQ(header.command(), ProxyHeader::Command::Proxy);
    EXPECT_FALSE(header.useLocalAddresses());
    EXPECT_EQ(header.sourceAddress(), "192.168.1.10");
    EXPECT_EQ(header.destinationAddress(), "10.0.0.1");
    EXPECT_EQ(header.sourcePort(), 55555);
    EXPECT_EQ(header.destinationPort(), 443);
}

TEST(ProxyProtocolV1, ParsesAnIpv6Line)
{
    const auto buffer = v1Line("PROXY TCP6 2001:db8::1 2001:db8::2 12345 65535");
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_GT(consumed, 0);
    EXPECT_EQ(header.family(), ProxyHeader::Family::IPv6);
    EXPECT_EQ(header.sourceAddress(), "2001:db8::1");
    EXPECT_EQ(header.destinationAddress(), "2001:db8::2");
    EXPECT_EQ(header.sourcePort(), 12345);
    EXPECT_EQ(header.destinationPort(), 65535);
}

TEST(ProxyProtocolV1, AcceptsTheUnknownLine)
{
    const auto buffer = v1Line("PROXY UNKNOWN");
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_EQ(consumed, 15);
    EXPECT_TRUE(header.useLocalAddresses());
}

TEST(ProxyProtocolV1, RejectsALineWithTheWrongNumberOfFields)
{
    const auto buffer = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1");
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, RejectsAnUnknownFamily)
{
    const auto buffer = v1Line("PROXY UDP4 192.168.1.10 10.0.0.1 1 2");
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, RejectsAnAddressThatIsNotInTheAnnouncedFamily)
{
    const auto buffer = v1Line("PROXY TCP4 not-an-address 10.0.0.1 1 2");
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, RejectsAPortOutOfRange)
{
    const auto buffer = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 70000 443");
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, ReturnsZeroForAPartialLine)
{
    // No CRLF yet: the caller reads more.
    const vector<uint8_t> buffer {
        'P', 'R', 'O', 'X', 'Y', ' ', 'T', 'C', 'P', '4', ' ', '1', '9', '2', '.', '1', '6', '8', '.', '1', '.', '1', '0',
        ' ', '1', '0', '.', '0', '.', '0', '.', '1', ' ', '5', '5', '5', '5', '5', ' ', '4', '4'};
    ProxyHeader header;
    EXPECT_EQ(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), 0);
}

TEST(ProxyProtocolV1, RejectsALineLongerThanTheProtocolAllows)
{
    // A line with no CRLF within 107 bytes is not a complete header; the caller reads more.
    const auto buffer = v1Line("PROXY TCP4 " + string(200, '1') + " 10.0.0.1 1 2");
    ProxyHeader header;
    EXPECT_EQ(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), 0);
    EXPECT_THROW(ProxyProtocol::parse(v1Line(string(120, 'x')), header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, RejectsASingleTokenThatIsNotUnknown)
{
    const auto buffer = v1Line("PROXY GARBAGE");
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV2, ParsesAnIpv4ProxyHeader)
{
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_EQ(consumed, 28); // 16 + 12 address bytes.
    EXPECT_EQ(header.family(), ProxyHeader::Family::IPv4);
    EXPECT_EQ(header.protocol(), ProxyHeader::Protocol::Stream);
    EXPECT_EQ(header.command(), ProxyHeader::Command::Proxy);
    EXPECT_FALSE(header.useLocalAddresses());
    EXPECT_EQ(header.sourceAddress(), "192.168.1.10");
    EXPECT_EQ(header.destinationAddress(), "10.0.0.1");
    EXPECT_EQ(header.sourcePort(), 55555);
    EXPECT_EQ(header.destinationPort(), 443);
}

TEST(ProxyProtocolV2, ParsesAnIpv6ProxyHeader)
{
    vector<uint8_t> header;
    header.insert(header.end(), V2Signature, V2Signature + 12);
    header.push_back(0x21);
    header.push_back(0x21); // TCP over IPv6.
    header.insert(header.end(), {0x00, 0x24}); // 36 bytes follow the fixed part: addresses only.
    uint8_t addresses[32] = {0};
    addresses[0] = 0x20;
    addresses[1] = 0x01;
    addresses[2] = 0x0D;
    addresses[3] = 0xB8;
    addresses[16] = 0x20;
    addresses[17] = 0x01;
    addresses[18] = 0x0D;
    addresses[19] = 0xB8;
    header.insert(header.end(), addresses, addresses + 32);
    header.insert(header.end(), {0x30, 0x39, 0xFF, 0xFF});

    ProxyHeader headerResult;
    const auto consumed = ProxyProtocol::parse(header, headerResult, ProxyProtocol::Version::None);

    ASSERT_EQ(consumed, 52);
    EXPECT_EQ(headerResult.family(), ProxyHeader::Family::IPv6);
    EXPECT_EQ(headerResult.sourceAddress(), "2001:db8::");
    EXPECT_EQ(headerResult.sourcePort(), 12345);
    EXPECT_EQ(headerResult.destinationPort(), 65535);
}

TEST(ProxyProtocolV2, AcceptsALocalCommand)
{
    auto buffer = v2Ipv4(0, 0, 0, 0);
    buffer[12] = 0x20; // Version 2, LOCAL command.
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_GT(consumed, 0);
    EXPECT_EQ(header.command(), ProxyHeader::Command::Local);
    EXPECT_TRUE(header.useLocalAddresses());
}

TEST(ProxyProtocolV2, AcceptsAnUnspecifiedAdvertisement)
{
    auto buffer = v2Ipv4(0, 0, 0, 0);
    buffer[12] = 0x21;
    buffer[13] = 0x00; // AF_UNSPEC, UNSPEC.
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    ASSERT_GT(consumed, 0);
    EXPECT_TRUE(header.useLocalAddresses());
}

TEST(ProxyProtocolV2, RejectsAnUnassignedCommand)
{
    auto buffer = v2Ipv4(0, 0, 0, 0);
    buffer[12] = 0x22; // Command 2 is unassigned.
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV2, RejectsAnUnknownFamily)
{
    auto buffer = v2Ipv4(0, 0, 0, 0);
    buffer[13] = 0x41; // Family 4 is unspecified.
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV2, ReturnsZeroForAPartialFixedHeader)
{
    vector<uint8_t> buffer {V2Signature[0]};
    ProxyHeader header;
    EXPECT_EQ(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), 0);
}

TEST(ProxyProtocolV2, ParsesTlvsAfterTheAddressBlock)
{
    const auto ssl = sslTlv(tlv(0x22, vector<uint8_t> {'a', 'c', 'm', 'e', '.', 'c', 'o', 'm'}));
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443, ssl);
    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    // The length field counts the address block and the TLVs together, so the parser consumes
    // exactly the header and no more - a pipelined application packet after it is untouched.
    ASSERT_EQ(consumed, 16 + 12 + static_cast<size_t>(ssl.size()));
    EXPECT_EQ(header.family(), ProxyHeader::Family::IPv4);
    ASSERT_TRUE(header.commonName().has_value());
    EXPECT_EQ(*header.commonName(), "acme.com");
}

TEST(ProxyProtocolV2, ParsesTheSslVersion)
{
    const auto ssl = sslTlv(tlv(0x21, vector<uint8_t> {'T', 'L', 'S', '1', '.', '2'}));
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443, ssl);
    ProxyHeader header;

    ASSERT_GT(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), 0);
    ASSERT_TRUE(header.tlsVersion().has_value());
    EXPECT_EQ(*header.tlsVersion(), "TLS1.2");
}

TEST(ProxyProtocol, RefusesAHeaderOfAnotherVersionThanTheOneAsked)
{
    const auto v1 = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    const auto v2 = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    ProxyHeader header;

    EXPECT_THROW(ProxyProtocol::parse(v1, header, ProxyProtocol::Version::V2), Exception);
    EXPECT_THROW(ProxyProtocol::parse(v2, header, ProxyProtocol::Version::V1), Exception);
    EXPECT_GT(ProxyProtocol::parse(v1, header, ProxyProtocol::Version::V1), 0);
    EXPECT_GT(ProxyProtocol::parse(v2, header, ProxyProtocol::Version::V2), 0);
    EXPECT_GT(ProxyProtocol::parse(v1, header, ProxyProtocol::Version::None), 0); // None: either version is accepted.
}

TEST(ProxyProtocolV2, RejectsANonUtf8CommonName)
{
    const auto ssl = sslTlv(tlv(0x22, vector<uint8_t> {0xC3, 0x28})); // A broken UTF-8 sequence.
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443, ssl);
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV2, RejectsAMalformedTlv)
{
    // The SSL block declares a CN of length 3 but carries only two bytes after it.
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443, sslTlvWithTruncatedSubTlv());
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocolV1, ParsesALineWithApplicationDataAfterIt)
{
    // A proxy that pipelines the v1 line with a TLS ClientHello in one segment: the buffer is
    // longer than the 107 bytes a line may take, and that must not make the line look invalid.
    auto buffer = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    const size_t lineLength = buffer.size();
    for (size_t i = 0; i < 200; i++)
    {
        buffer.push_back(i == 100 ? '\r' : static_cast<uint8_t>(0x16)); // A CR that is not a line end.
    }

    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::V1);

    EXPECT_EQ(consumed, lineLength);
    EXPECT_EQ(header.sourceAddress(), "192.168.1.10");
    EXPECT_EQ(header.sourcePort(), 55555);
}

TEST(ProxyProtocol, RejectsBytesThatAreNotAHeader)
{
    const vector<uint8_t> buffer {'G', 'E', 'T', ' ', '/', ' ', 'H', 'T', 'T', 'P', '/', '1', '.', '1'};
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocol, ReturnsZeroForAnEmptyBuffer)
{
    const vector<uint8_t> buffer;
    ProxyHeader header;
    EXPECT_EQ(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), 0);
}

TEST(ProxyProtocol, DoesNotConsumeBytesAfterTheHeader)
{
    // A proxy that pipelined the header with the first application packet in one segment: the
    // header's length field says exactly how much of the buffer is the header, so the bytes
    // after it belong to the next protocol and must not be mistaken for TLV data.
    const auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    vector<uint8_t> pipelined {buffer};
    const uint8_t applicationBytes[11] = {'\x10', '\x09', 0x00, 0x04, 'M', 'Q', 'T', 'T', 0x04, 0xC2, 0x00};
    pipelined.insert(pipelined.end(), applicationBytes, applicationBytes + 11);

    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(pipelined, header, ProxyProtocol::Version::None);

    ASSERT_EQ(consumed, buffer.size()); // Only the header, never the application packet.
    EXPECT_EQ(header.sourceAddress(), "192.168.1.10");
    EXPECT_EQ(header.sourcePort(), 55555);
}

TEST(ProxyProtocol, RejectsAHeaderWhoseLengthFieldOvershootsTheBuffer)
{
    // The length field declares more bytes than arrived: the header is incomplete, and the
    // caller must read more rather than parse application bytes as a header.
    auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    buffer[2] = 0x01;
    buffer[3] = 0xF0; // 496: past the protocol maximum.
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}

TEST(ProxyProtocol, RejectsAHeaderWhoseLengthFieldIsShorterThanItsAddresses)
{
    auto buffer = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    buffer[2] = 0x00;
    buffer[3] = 0x04; // 4: fewer than the 12 address bytes that follow.
    ProxyHeader header;
    EXPECT_THROW(ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None), Exception);
}
TEST(ProxyHeader, ExposesTheIpv4SourceInNetworkOrder)
{
    const auto v2 = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    ProxyHeader header;
    ASSERT_GT(ProxyProtocol::parse(v2, header, ProxyProtocol::Version::None), 0);
    ASSERT_TRUE(header.sourceIPv4().has_value());

    // The value is the one a sockaddr_in's sin_addr.s_addr holds for that address: the four
    // bytes on the wire, not the host-order integer they spell.
    uint32_t expected = 0;
    ASSERT_EQ(inet_pton(AF_INET, "192.168.1.10", &expected), 1);
    EXPECT_EQ(*header.sourceIPv4(), expected);

    const auto v6 = v1Line("PROXY TCP6 2001:db8::1 2001:db8::2 1 2");
    ProxyHeader header6;
    ASSERT_GT(ProxyProtocol::parse(v6, header6, ProxyProtocol::Version::None), 0);
    EXPECT_FALSE(header6.sourceIPv4().has_value()); // Not an IPv4 header: no address in that form.
}

TEST(ProxyProtocolV2, AcceptsAnUnixAddressBlock)
{
    // AF_UNIX is the largest address block the protocol defines: 216 bytes, so the header is 232.
    // A receiver that caps the header at 215 would refuse a valid one before it could skip it.
    vector<uint8_t> buffer;
    buffer.insert(buffer.end(), V2Signature, V2Signature + 12);
    buffer.push_back(0x21); // Version 2, PROXY command.
    buffer.push_back(0x31); // UNIX stream.
    buffer.insert(buffer.end(), {0x00, 0xD8}); // 216: 2 * 108-byte names.
    buffer.insert(buffer.end(), 216, 0x00);

    ProxyHeader header;
    const auto consumed = ProxyProtocol::parse(buffer, header, ProxyProtocol::Version::None);

    EXPECT_EQ(consumed, ProxyProtocol::MaxV2HeaderLength);
    EXPECT_EQ(header.family(), ProxyHeader::Family::Unix);
    EXPECT_TRUE(header.useLocalAddresses()); // The names are opaque; the socket's own address is the answer.
}

#ifndef _WIN32

TEST(ProxyProtocol, ReadLeavesTheApplicationBytesThatFollowAV1Header)
{
    if (!HasSocketPair)
    {
        GTEST_SKIP();
    }
    const auto header = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    const vector<uint8_t> application {0x10, 0x0C, 0x00, 0x04, 'M', 'Q', 'T', 'T'};

    SocketPair pair;
    vector<uint8_t> wire {header};
    wire.insert(wire.end(), application.begin(), application.end());
    pair.send(wire);

    TCPSocket socket;
    socket.attach(pair.fds[1], false);
    DetachOnExit detachOnExit {socket};

    ProxyHeader parsed;
    ASSERT_NO_THROW(ProxyProtocol::read(socket, parsed, ProxyProtocol::Version::V1, chrono::seconds(1)));
    EXPECT_EQ(parsed.sourceAddress(), "192.168.1.10");

    uint8_t rest[32] = {0};
    const auto bytes = socket.peek(rest, sizeof(rest), chrono::milliseconds(200));
    ASSERT_EQ(bytes, application.size());
    EXPECT_TRUE(equal(application.begin(), application.end(), rest));
}

TEST(ProxyProtocol, ReadLeavesTheApplicationBytesThatFollowAV2Header)
{
    if (!HasSocketPair)
    {
        GTEST_SKIP();
    }
    const auto header = v2Ipv4(0xC0A8010A, 0x0A000001, 55555, 443);
    const vector<uint8_t> application {0x16, 0x03, 0x01, 0x00, 0x2F}; // A TLS ClientHello's first bytes.

    SocketPair pair;
    vector<uint8_t> wire {header};
    wire.insert(wire.end(), application.begin(), application.end());
    pair.send(wire);

    TCPSocket socket;
    socket.attach(pair.fds[1], false);
    DetachOnExit detachOnExit {socket};

    ProxyHeader parsed;
    ASSERT_NO_THROW(ProxyProtocol::read(socket, parsed, ProxyProtocol::Version::V2, chrono::seconds(1)));
    EXPECT_EQ(parsed.sourcePort(), 55555);

    uint8_t rest[32] = {0};
    const auto bytes = socket.peek(rest, sizeof(rest), chrono::milliseconds(200));
    ASSERT_EQ(bytes, application.size());
    EXPECT_TRUE(equal(application.begin(), application.end(), rest));
}

TEST(ProxyProtocol, ReadAcceptsAFragmentedHeader)
{
    if (!HasSocketPair)
    {
        GTEST_SKIP();
    }
    const auto header = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    const vector<uint8_t> firstPart(header.begin(), header.begin() + 5); // "PROXY".
    const vector<uint8_t> secondPart(header.begin() + 5, header.end());

    SocketPair pair;
    pair.send(firstPart);

    // The rest arrives only after the reader has peeked once: the first peek sees five bytes,
    // and the next one must see those same five again, followed by the rest.
    thread writer {[&pair, &secondPart]
                   {
                       this_thread::sleep_for(chrono::milliseconds(50));
                       ::send(pair.fds[0], secondPart.data(), secondPart.size(), 0);
                   }};

    TCPSocket socket;
    socket.attach(pair.fds[1], false);
    DetachOnExit detachOnExit {socket};

    ProxyHeader parsed;
    ASSERT_NO_THROW(ProxyProtocol::read(socket, parsed, ProxyProtocol::Version::V1, chrono::seconds(3)));
    EXPECT_EQ(parsed.sourceAddress(), "192.168.1.10");
    EXPECT_EQ(parsed.sourcePort(), 55555);
    writer.join();
}

TEST(ProxyProtocol, ReadWaitsNoLongerThanItsTimeout)
{
    if (!HasSocketPair)
    {
        GTEST_SKIP();
    }
    // A client that connects and says nothing: the read must come back, not hold the caller.
    SocketPair pair;
    TCPSocket socket;
    socket.attach(pair.fds[1], false);
    DetachOnExit detachOnExit {socket};

    ProxyHeader header;
    const auto start = chrono::steady_clock::now();
    EXPECT_THROW(ProxyProtocol::read(socket, header, ProxyProtocol::Version::V1, chrono::milliseconds(150)),
                 TimeoutException);
    const auto elapsed = chrono::steady_clock::now() - start;
    EXPECT_LT(elapsed, chrono::seconds(2)); // The waiter's own granularity, not an indefinite block.
}

TEST(ProxyProtocol, ReadRefusesWhenNoHeaderIsExpected)
{
    if (!HasSocketPair)
    {
        GTEST_SKIP();
    }
    // A listener that reads no header must not have one read for it: the bytes belong to MQTT.
    SocketPair pair;
    const auto header = v1Line("PROXY TCP4 192.168.1.10 10.0.0.1 55555 443");
    pair.send(header);

    TCPSocket socket;
    socket.attach(pair.fds[1], false);
    DetachOnExit detachOnExit {socket};

    ProxyHeader parsed;
    EXPECT_THROW(ProxyProtocol::read(socket, parsed, ProxyProtocol::Version::None, chrono::milliseconds(200)),
                 Exception);
}

#endif // _WIN32
