#include "FangornCadLink.hpp"

#include <chrono>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

extern char** environ;
#endif

using json = nlohmann::json;

namespace Slic3r { namespace GUI {

void FangornCadLink::send(const json& message)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(message.dump(-1, ' ', false, json::error_handler_t::replace));
    }
    m_wake.notify_all();
}

void FangornCadLink::read_messages(const Receive& received)
{
    for (;;) {
        uint32_t size = 0;
        if (!read(&size, 4))
            return;
        std::string text(size, '\0');
        if (size > 0 && !read(text.data(), size))
            return;
        json message = json::parse(text, nullptr, false);
        if (message.is_object())
            received(std::move(message));
    }
}

void FangornCadLink::write_messages()
{
    for (;;) {
        std::string text;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stop || (m_connected && !m_queue.empty()); });
            // What was queued before stopping, the request to end among it, still goes.
            if (!m_connected || m_queue.empty())
                return;
            text = std::move(m_queue.front());
            m_queue.pop_front();
        }
        const uint32_t size = uint32_t(text.size());
        if (!write(&size, 4) || !write(text.data(), size))
            return;
    }
}

#ifdef _WIN32

static std::wstring wide(const std::string& utf8)
{
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), int(out.size()));
    return out;
}

bool FangornCadLink::start(const std::string& program, void* parent, Receive received, std::function<void()> ended)
{
    static std::atomic<int> serial{ 0 };
    const std::wstring      name = L"orca-fangorn-cad-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++serial);
    auto pipe = [](const std::wstring& path, DWORD direction) -> void* {
        const HANDLE h = CreateNamedPipeW(path.c_str(), direction | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                          PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr);
        return h == INVALID_HANDLE_VALUE ? nullptr : h;
    };
    m_to   = pipe(L"\\\\.\\pipe\\" + name + L"-to-cad", PIPE_ACCESS_OUTBOUND);
    m_from = pipe(L"\\\\.\\pipe\\" + name + L"-from-cad", PIPE_ACCESS_INBOUND);
    std::wstring        command = L"\"" + wide(program) + L"\" --host " + name + L" --parent " + std::to_wstring(uintptr_t(parent));
    STARTUPINFOW        startup{ sizeof(startup) };
    PROCESS_INFORMATION process{};
    if (m_to == nullptr || m_from == nullptr ||
        !CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        stop();
        return false;
    }
    CloseHandle(process.hThread);
    m_process = process.hProcess;
    m_reader  = std::thread([this, received = std::move(received), ended = std::move(ended)] {
        struct Done { std::atomic<bool>& done; ~Done() { done = true; } } done{ m_reader_done };
        if (accept_program())
            read_messages(received);
        ended();
    });
    m_writer = std::thread([this] { write_messages(); });
    // A program that ends, before connecting or after, leaves the reader waiting on its pipe: it is woken.
    m_watch = std::thread([this] {
        WaitForSingleObject(m_process, INFINITE);
        while (!m_reader_done) {
            CancelSynchronousIo(m_reader.native_handle());
            Sleep(50);
        }
    });
    return true;
}

// The program connects both pipes as it starts; ending first leaves the waits.
bool FangornCadLink::accept_program()
{
    if (!ConnectNamedPipe(m_to, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED)
        return false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connected = true;
    }
    m_wake.notify_all();
    return ConnectNamedPipe(m_from, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
}

void FangornCadLink::stop()
{
    if (m_process != nullptr) {
        send({ { "command", "quit" } });
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_writer.joinable())
            m_writer.join();
        if (WaitForSingleObject(m_process, 3000) != WAIT_OBJECT_0)
            TerminateProcess(m_process, 0);
        if (m_watch.joinable())
            m_watch.join();
        if (m_reader.joinable())
            m_reader.join();
    }
    for (void** handle : { &m_to, &m_from, &m_process })
        if (void* h = std::exchange(*handle, nullptr))
            CloseHandle(h);
}

bool FangornCadLink::read(void* data, size_t size)
{
    for (auto* p = static_cast<char*>(data); size > 0;) {
        DWORD got = 0;
        if (!ReadFile(m_from, p, DWORD(size), &got, nullptr) || got == 0)
            return false;
        p += got;
        size -= got;
    }
    return true;
}

bool FangornCadLink::write(const void* data, size_t size)
{
    for (auto* p = static_cast<const char*>(data); size > 0;) {
        DWORD put = 0;
        if (!WriteFile(m_to, p, DWORD(size), &put, nullptr))
            return false;
        p += put;
        size -= put;
    }
    return true;
}

#else

// The environment of the program: not what the AppImage FangornSlicer may run from set for itself.
static std::vector<char*> environment_for_program()
{
    std::vector<char*> out;
    for (char** e = environ; *e != nullptr; ++e) {
        const std::string_view name = std::string_view(*e).substr(0, std::string_view(*e).find('='));
        if (name != "APPDIR" && name != "APPIMAGE" && name != "ARGV0" && name != "OWD")
            out.push_back(*e);
    }
    out.push_back(nullptr);
    return out;
}

bool FangornCadLink::start(const std::string& program, void*, Receive received, std::function<void()> ended)
{
    // The socket lives in a folder only this user can enter.
    const char* temporary = std::getenv("TMPDIR");
    std::string folder    = std::string(temporary != nullptr && *temporary != '\0' ? temporary : "/tmp") + "/fangorn-cad-XXXXXX";
    sockaddr_un address{};
    if (folder.size() + 6 >= sizeof(address.sun_path)) // "/link" and its end
        folder = "/tmp/fangorn-cad-XXXXXX";
    if (mkdtemp(folder.data()) == nullptr)
        return false;
    m_folder                = folder;
    const std::string path  = folder + "/link";
    address.sun_family      = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    m_listen = socket(AF_UNIX, SOCK_STREAM, 0);
    if (m_listen < 0 || fcntl(m_listen, F_SETFD, FD_CLOEXEC) != 0 || bind(m_listen, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(m_listen, 1) != 0) {
        stop();
        return false;
    }

    std::string        arguments[] = { program, "--host", path };
    char*              argv[]      = { arguments[0].data(), arguments[1].data(), arguments[2].data(), nullptr };
    std::vector<char*> environment = environment_for_program();
    pid_t              pid         = 0;
    if (posix_spawn(&pid, program.c_str(), nullptr, nullptr, argv, environment.data()) != 0) {
        stop();
        return false;
    }
    m_process = pid;
    m_reader  = std::thread([this, received = std::move(received), ended = std::move(ended)] {
        if (accept_program())
            read_messages(received);
        m_reader_done = true;
        ended();
    });
    m_writer = std::thread([this] { write_messages(); });
    m_watch  = std::thread([this] {
        // Only seen to be over at first, so that its number stays its own until m_exited says so.
        siginfo_t info{};
        while (waitid(P_PID, id_t(m_process), &info, WEXITED | WNOWAIT) != 0 && errno == EINTR) {}
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            while (waitpid(m_process, nullptr, 0) < 0 && errno == EINTR) {}
            m_exited = true;
        }
        m_wake.notify_all();
    });
    return true;
}

bool FangornCadLink::accept_program()
{
    for (;;) {
        pollfd    waiting{ m_listen, POLLIN, 0 };
        const int ready = poll(&waiting, 1, 100);
        if (ready > 0)
            break;
        std::lock_guard<std::mutex> lock(m_mutex);
        if ((ready < 0 && errno != EINTR) || m_exited)
            return false;
    }
    const int connection = accept(m_listen, nullptr, nullptr);
    if (connection < 0)
        return false;
    fcntl(connection, F_SETFD, FD_CLOEXEC);
#ifdef __APPLE__
    const int on = 1;
    setsockopt(connection, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    m_socket = connection;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_connected = true;
    }
    m_wake.notify_all();
    return true;
}

void FangornCadLink::stop()
{
    if (m_process != 0) {
        send({ { "command", "quit" } });
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_stop = true;
            m_wake.notify_all();
            for (int signal : { SIGTERM, SIGKILL }) {
                if (m_wake.wait_for(lock, std::chrono::seconds(3), [this] { return m_exited; }))
                    break;
                kill(m_process, signal);
            }
        }
        m_watch.join();
        // A process the program left behind could keep its end open.
        if (m_socket >= 0)
            shutdown(m_socket, SHUT_RDWR);
        m_writer.join();
        m_reader.join();
        m_process = 0;
    }
    if (const int connection = m_socket.exchange(-1); connection >= 0)
        close(connection);
    if (const int listening = std::exchange(m_listen, -1); listening >= 0)
        close(listening);
    if (!m_folder.empty()) {
        unlink((m_folder + "/link").c_str());
        rmdir(m_folder.c_str());
        m_folder.clear();
    }
}

bool FangornCadLink::read(void* data, size_t size)
{
    for (auto* p = static_cast<char*>(data); size > 0;) {
        const ssize_t got = recv(m_socket, p, size, 0);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            return false;
        p += got;
        size -= size_t(got);
    }
    return true;
}

bool FangornCadLink::write(const void* data, size_t size)
{
#ifdef __APPLE__
    constexpr int flags = 0; // SO_NOSIGPIPE is set on the socket
#else
    constexpr int flags = MSG_NOSIGNAL;
#endif
    for (auto* p = static_cast<const char*>(data); size > 0;) {
        const ssize_t put = ::send(m_socket, p, size, flags);
        if (put < 0 && errno == EINTR)
            continue;
        if (put <= 0)
            return false;
        p += put;
        size -= size_t(put);
    }
    return true;
}

#endif

}} // namespace Slic3r::GUI
