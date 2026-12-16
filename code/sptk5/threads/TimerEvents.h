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

#include <sptk5/threads/TimerEvent.h>

#include <condition_variable>
#include <map>
#include <mutex>

namespace sptk {
/**
 * @brief Thread-safe event map.
 */
class SP_EXPORT TimerEvents
{
public:
    /**
     * @brief Add event.
     * @param event         Event.
     */
    void add(const std::shared_ptr<TimerEvent>& event);

    /**
     * @brief Get the next event.
     * @return Next event.
     */
    STimerEvent next();

    /**
     * @brief Remove one event from the event map if it is still there.
     */
    void cancel(const STimerEvent& event);

    /**
     * @brief Clear the event map.
     */
    void clear();

    /**
     * @brief Check if the event map is empty.
     * @return true if the event map is empty.
     */
    bool empty() const;

    /**
     * @brief Terminate the event map processing.
     */
    void terminate();

    /**
     * @return true if the event map is terminated.
     */
    bool terminated() const;

private:
    using EventKey = std::pair<int64_t, uint64_t>;
    using EventMap = std::map<EventKey, std::shared_ptr<TimerEvent>>;

    mutable std::mutex      m_mutex;      ///< Mutex that protects access to the event collection.
    std::condition_variable m_condition;  ///< Wakes next() when an earlier event arrives or clear/terminate.
    EventMap                m_events;     ///< Events collection.
    bool                    m_terminated {false};
};

} // namespace sptk
