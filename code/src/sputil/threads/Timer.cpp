/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
║  code review          2026-03-03                                             ║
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

#include <sptk5/cutils>
#include <sptk5/threads/Timer.h>

using namespace std;
using namespace sptk;
using namespace chrono;

Timer::Timer()
{
    m_timerThread->run();
}

Timer::~Timer()
{
    m_timerThread->terminate();
    m_timerThread->clear();
    m_timerThread->join();
}

STimerEvent Timer::fireAt(const DateTime::time_point& timestamp, const TimerEvent::Callback& eventCallback) const
{
    if (eventCallback == nullptr)
    {
        return {};
    }
    auto event = make_shared<TimerEvent>(timestamp, eventCallback, microseconds(), 0);
    m_timerThread->schedule(event);

    return event;
}

void Timer::cancel(const STimerEvent& event)
{
    m_timerThread->cancel(event);
}

STimerEvent Timer::repeat(microseconds interval, const TimerEvent::Callback& eventCallback, int repeatCount) const
{
    if (eventCallback == nullptr)
    {
        return {};
    }

    auto event = make_shared<TimerEvent>(DateTime::clock::now() + interval, eventCallback, interval, repeatCount);
    m_timerThread->schedule(event);

    return event;
}
