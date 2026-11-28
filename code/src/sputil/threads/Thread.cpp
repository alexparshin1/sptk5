/*
╔══════════════════════════════════════════════════════════════════════════════╗
║                       SIMPLY POWERFUL TOOLKIT (SPTK)                         ║
╟──────────────────────────────────────────────────────────────────────────────╢
║  copyright            © 1999-2026 Alexey Parshin                             ║
║  email                alexeyp@gmail.com                                      ║
║  code review          2026-03-02                                             ║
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

#include "sptk5/threads/Thread.h"
#include <sptk5/cutils>
#include <sptk5/threads/ThreadManager.h>
#include <string>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif


using namespace std;
using namespace sptk;

namespace {

void setNameForCurrentThread(const String& name)
{
    if (name.empty())
    {
        return;
    }
#ifdef _WIN32
    // SetThreadDescription exists on Windows 10 / Server 2016 and later. Resolve it at runtime so
    // the library still loads on older systems; there the name simply stays unavailable.
    using SetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    auto* module = GetModuleHandleW(L"kernel32.dll");
    if (module == nullptr)
    {
        return;
    }
    auto* function = reinterpret_cast<SetThreadDescriptionFn>(
        GetProcAddress(module, "SetThreadDescription"));
    if (function == nullptr)
    {
        return;
    }
    const wstring wide(name.begin(), name.end());
    function(GetCurrentThread(), wide.c_str());
#else
    // Linux keeps only 15 characters plus the terminator in comm.
    const size_t length = name.length() < 15 ? name.length() : 15;
    const string shortName(name.c_str(), length);
    pthread_setname_np(pthread_self(), shortName.c_str());
#endif
}

} // namespace

Thread::Thread(String name, vector<int> ignoreSignals)
    : m_name(std::move(name))
    , m_ignoreSignals(std::move(ignoreSignals))
{
}

void Thread::terminate()
{
    m_terminated = true;
}

bool Thread::terminated()
{
    return m_terminated;
}

Thread::Id Thread::id() const
{
    const scoped_lock lock(m_mutex);
    if (m_thread)
    {
        return m_thread->get_id();
    }
    return {};
}

void Thread::join()
{
    if (running())
    {
        m_thread->join();
        const scoped_lock lock(m_mutex);
        m_thread.reset();
    }
}

void Thread::run()
{
    if (running())
    {
        return;
    }

    const scoped_lock lock(m_mutex);

    m_terminated = false;

    m_thread = make_shared<JoiningThread>(
        [this]()
        {
            // The name the Thread was constructed with should be visible to the OS as well:
            // /proc/<pid>/task/<tid>/comm on Linux, debuggers and Process Explorer on Windows.
            // It is set here, in the new thread, because both APIs name the calling thread.
            setNameForCurrentThread(name());
            try
            {
                threadFunction();
                onThreadExit();
                if (m_threadManager)
                {
                    m_threadManager->destroyThread(this);
                }
            }
            catch (const Exception& e)
            {
                CERR("Exception in thread '" << name() << "': " << e.what());
            }
        });
}

bool Thread::running() const
{
    const scoped_lock lock(m_mutex);
    return m_thread && m_thread->joinable();
}

void Thread::setThreadManager(ThreadManager* threadManager)
{
    const scoped_lock lock(m_mutex);
    m_threadManager = threadManager;
}
