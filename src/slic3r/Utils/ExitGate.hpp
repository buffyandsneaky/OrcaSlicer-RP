#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>

namespace Slic3r {

// Detached threads may still be busy when the program destroys the objects they report to. Each takes a Pass before it
// touches them. OnExit() closes the gate first: it waits for the passes in use and refuses further ones.
class ExitGate
{
public:
    class Pass
    {
    public:
        explicit Pass(ExitGate& gate) : m_gate(gate.enter() ? &gate : nullptr) {}
        ~Pass()
        {
            if (m_gate != nullptr)
                m_gate->leave();
        }
        Pass(const Pass&)            = delete;
        Pass& operator=(const Pass&) = delete;

        explicit operator bool() const { return m_gate != nullptr; }

    private:
        ExitGate* m_gate;
    };

    // Returns false if a pass was still in use after the given time. The gate stays closed.
    bool close(std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_closed = true;
        return m_left.wait_for(lock, timeout, [this] { return m_inside == 0; });
    }

    // The program's gate. Never destroyed, because a detached thread may outlive the static objects.
    static ExitGate& program()
    {
        static ExitGate* gate = new ExitGate;
        return *gate;
    }

private:
    bool enter()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_closed)
            return false;
        ++m_inside;
        return true;
    }
    void leave()
    {
        // Notified under the lock, so that the gate is still there when close() returns.
        std::lock_guard<std::mutex> lock(m_mutex);
        --m_inside;
        m_left.notify_all();
    }

    std::mutex              m_mutex;
    std::condition_variable m_left;
    std::size_t             m_inside = 0;
    bool                    m_closed = false;
};

} // namespace Slic3r
