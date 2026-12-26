#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace Slic3r { namespace GUI {

// Fangorn CAD Design, running for its tab: the process and the way to it, two named pipes on Windows and a Unix
// socket elsewhere, each message a 4-byte length and that much JSON. Messages come in on a thread, on which
// `received` and `ended` are called; sending is queued, so the caller never waits for the program.
class FangornCadLink
{
public:
    using Receive = std::function<void(nlohmann::json)>;

    FangornCadLink() = default;
    ~FangornCadLink() { stop(); }
    FangornCadLink(const FangornCadLink&)            = delete;
    FangornCadLink& operator=(const FangornCadLink&) = delete;

    // Starts `program`, a path in UTF-8. On Windows its window becomes a child of the window `parent`; the other
    // systems do not let a window live in that of another program, and `parent` is not used.
    bool start(const std::string& program, void* parent, Receive received, std::function<void()> ended);
    void send(const nlohmann::json& message);
    // Asks the program to end, and ends it if it does not.
    void stop();

private:
    bool accept_program(); // waits for the program to connect; false when it ended first
    bool read(void* data, size_t size);
    bool write(const void* data, size_t size);
    void read_messages(const Receive& received);
    void write_messages();

#ifdef _WIN32
    void* m_to{ nullptr };
    void* m_from{ nullptr };
    void* m_process{ nullptr };
#else
    int              m_listen{ -1 };
    std::atomic<int> m_socket{ -1 };
    std::string      m_folder; // private, with the socket in it
    int              m_process{ 0 };
    bool             m_exited{ false }; // under m_mutex: the process is gone and its number may be another's
#endif
    bool                    m_stop{ false };
    std::thread             m_reader, m_writer, m_watch;
    std::mutex              m_mutex;
    std::condition_variable m_wake;
    std::deque<std::string> m_queue;
    std::atomic<bool>       m_connected{ false }, m_reader_done{ false };
};

}} // namespace Slic3r::GUI
