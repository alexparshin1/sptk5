/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
║  code review          2026-04-10                                             ║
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

#include <iomanip>
#include <sptk5/Buffer.h>
#include <sptk5/SystemException.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace std;
using namespace sptk;

Buffer::Buffer(const string_view str)
    : BufferStorage(str.data(), str.length())
{
}

void Buffer::loadFromFile(const std::filesystem::path& fileName)
{
#ifndef _WIN32
    const int file = ::open(fileName.string().c_str(), O_RDONLY);
    if (file == -1)
    {
        throw SystemException("Can't open file " + fileName.string() + " for reading");
    }

    struct stat fileStat = {};
    if (::fstat(file, &fileStat) != 0)
    {
        ::close(file);
        throw Exception("Can't get file size for '" + fileName.string() + "'");
    }

    const auto size = static_cast<size_t>(fileStat.st_size);
    reset(size + 1);
    size_t total = 0;
    while (total < size)
    {
        const auto bytesRead = ::read(file, data() + total, size - total);
        if (bytesRead < 0)
        {
            if (errno == EINTR) continue;
            ::close(file);
            throw SystemException("Can't read from file " + fileName.string());
        }
        if (bytesRead == 0) break;
        total += static_cast<size_t>(bytesRead);
    }
    if (::close(file) != 0)
    {
        throw SystemException("Can't close file " + fileName.string());
    }
    if (total != size)
    {
        throw SystemException("Can't read from file " + fileName.string());
    }
    bytes(total);
#else
    FILE* file = fopen(fileName.string().c_str(), "rb");

    if (file == nullptr)
    {
        throw SystemException("Can't open file " + fileName.string() + " for reading");
    }

    struct stat fileStat = {};
    if (fstat(fileno(file), &fileStat) != 0)
    {
        fclose(file);
        throw Exception("Can't get file size for '" + fileName.string() + "'");
    }

    const auto size = static_cast<size_t>(fileStat.st_size);

    reset(size + 1);
    const auto bytesRead = fread(data(), 1, size, file);
    if (bytesRead != size)
    {
        fclose(file);
        throw SystemException("Can't read from file " + fileName.string());
    }
    bytes(bytesRead);
    if (const auto result = fclose(file);
        result != 0)
    {
        throw SystemException("Can't close file " + fileName.string());
    }
#endif
}

void Buffer::saveToFile(const std::filesystem::path& fileName) const
{
#ifndef _WIN32
    const int file = ::open(fileName.string().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file == -1)
    {
        throw SystemException("Can't open file " + fileName.string() + " for writing");
    }

    size_t written = 0;
    while (written < bytes())
    {
        const auto result = ::write(file, data() + written, bytes() - written);
        if (result < 0)
        {
            if (errno == EINTR) continue;
            ::close(file);
            throw SystemException("Can't write to file " + fileName.string());
        }
        written += static_cast<size_t>(result);
    }
    if (::close(file) != 0)
    {
        throw SystemException("Can't close file " + fileName.string());
    }
#else
    FILE* file = fopen(fileName.string().c_str(), "wb");

    if (file == nullptr)
    {
        throw SystemException("Can't open file " + fileName.string() + " for writing");
    }

    const auto rc1 = fwrite(data(), bytes(), 1, file);
    if (const auto rc2 = fclose(file);
        rc1 != 1 || rc2 != 0)
    {
        throw SystemException("Can't close file " + fileName.string());
    }
#endif
}

Buffer& Buffer::operator=(const String& str)
{
    if (str.empty())
    {
        reset();
    }
    else
    {
        set(bit_cast<const uint8_t*>(str.c_str()), str.length());
    }
    return *this;
}

bool Buffer::operator==(const Buffer& other) const
{
    if (this == &other)
    {
        return true;
    }

    if (bytes() != other.bytes())
    {
        return false;
    }

    return memcmp(data(), other.data(), bytes()) == 0;
}

ostream& sptk::operator<<(ostream& stream, const Buffer& buffer)
{
    if ((stream.flags() & ios::hex) == 0)
    {
        stream << buffer.c_str();
        return stream;
    }

    const auto fillChar = stream.fill('0');
    const auto old_settings = stream.flags();

    size_t offset = 0;

    while (offset < buffer.bytes())
    {
        constexpr auto bytesInRow {16};
        constexpr auto bytesInHalfRow {8};
        stream << format("{:08X}  ", offset);

        size_t printed = 0;
        auto   rowOffset = offset;
        for (; rowOffset < buffer.bytes() && printed < bytesInRow; ++rowOffset, ++printed)
        {
            if (printed == bytesInHalfRow)
            {
                stream << " ";
            }
            const unsigned printChar = buffer[rowOffset];
            stream << format("{:02X} ", printChar);
        }

        while (printed < bytesInRow)
        {
            stream << "   ";
            ++printed;
        }

        stream << " ";

        printed = 0;
        rowOffset = offset;
        for (; rowOffset < buffer.bytes() && printed < bytesInRow; ++rowOffset, ++printed)
        {
            if (printed == bytesInHalfRow)
            {
                stream << " ";
            }
            if (const auto testChar = buffer[rowOffset];
                testChar >= ' ')
            {
                stream << buffer[rowOffset];
            }
            else
            {
                stream << ".";
            }
        }

        stream << '\n';
        offset += bytesInRow;
    }

    stream.fill(fillChar);
    stream.flags(old_settings);

    return stream;
}
