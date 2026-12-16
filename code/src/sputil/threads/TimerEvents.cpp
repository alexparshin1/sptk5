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

#include <sptk5/threads/TimerEvents.h>

using namespace std;

namespace sptk {
void TimerEvents::add(const std::shared_ptr<TimerEvent>& event)
{
    if (!event)
    {
        return;
    }
    const auto key = std::make_pair(event->mcs_since_epoch(), event->sequence());

    std::unique_lock lock(m_mutex);
    const bool wasEmpty = m_events.empty();
    const bool earlier = !wasEmpty && key < m_events.begin()->first;
    if (const auto [iterator, inserted] = m_events.emplace(key, event);
        inserted && (wasEmpty || earlier))
    {
        m_condition.notify_one();
    }
}

void TimerEvents::cancel(const STimerEvent& event)
{
    if (!event)
    {
        return;
    }
    const auto key = std::make_pair(event->mcs_since_epoch(), event->sequence());
    std::unique_lock lock(m_mutex);
    if (const auto iterator = m_events.find(key);
        iterator != m_events.end() && iterator->second == event)
    {
        // No notification: the timer thread already waits until no later than this event's
        // deadline, and the next event is not earlier than the one removed. Waking it here would
        // turn every short-lived event into a timer-thread wakeup.
        m_events.erase(iterator);
    }
}

STimerEvent TimerEvents::next()
{
    std::unique_lock lock(m_mutex);
    while (true)
    {
        if (m_terminated)
        {
            return {};
        }

        while (!m_events.empty() && m_events.begin()->second->cancelled())
        {
            m_events.erase(m_events.begin());
        }

        if (m_events.empty())
        {
            m_condition.wait(lock, [this]
            {
                return m_terminated || !m_events.empty();
            });
            continue;
        }

        const auto event = m_events.begin()->second;
        const auto when = event->when();
        if (when <= std::chrono::system_clock::now())
        {
            m_events.erase(m_events.begin());
            return event;
        }

        m_condition.wait_until(lock, when);
    }
}

void TimerEvents::clear()
{
    std::unique_lock lock(m_mutex);
    m_events.clear();
    m_condition.notify_all();
}

bool TimerEvents::empty() const
{
    std::unique_lock lock(m_mutex);
    return m_events.empty();
}

void TimerEvents::terminate()
{
    std::unique_lock lock(m_mutex);
    m_terminated = true;
    m_condition.notify_all();
}

bool TimerEvents::terminated() const
{
    std::unique_lock lock(m_mutex);
    return m_terminated;
}

} // namespace sptk
