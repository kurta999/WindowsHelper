#include "MqttBroker.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#include <boost/asio/ip/address.hpp>

#include <array>
#include <algorithm>
#include <cstddef>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace mqtt
{
namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

std::string PathText(const fs::path& path)
{
    const auto utf8 = path.generic_u8string();
    return {utf8.begin(), utf8.end()};
}

std::string CheckedPath(const fs::path& path, const char* name)
{
    if(path.empty())
        throw std::invalid_argument(std::string("Choose ") + name + ".");
    const auto text = PathText(fs::absolute(path));
    if(text.find_first_of("\r\n") != std::string::npos || text.find('\0') != std::string::npos)
        throw std::invalid_argument(std::string("Invalid path for ") + name + ".");
    return text;
}

std::string ExistingFile(const fs::path& path, const char* name)
{
    const auto text = CheckedPath(path, name);
    if(!fs::is_regular_file(path))
        throw std::invalid_argument(std::string("Could not find ") + name + " at " + text + ".");
    return text;
}

#ifdef _WIN32
class Handle
{
public:
    Handle() = default;
    explicit Handle(HANDLE value) : m_value(value) {}
    ~Handle() { Reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    void Reset(HANDLE value = nullptr)
    {
        if(m_value && m_value != INVALID_HANDLE_VALUE)
            CloseHandle(m_value);
        m_value = value;
    }

    HANDLE Get() const { return m_value; }

private:
    HANDLE m_value = nullptr;
};

void WindowsCheck(bool ok, const char* operation)
{
    if(!ok)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
}

class DataLock
{
public:
    explicit DataLock(const fs::path& directory)
        : m_file(CreateFileW((directory / "broker.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr))
    {
        WindowsCheck(m_file.Get() != INVALID_HANDLE_VALUE, "Cannot lock the MQTT broker data directory");
    }

private:
    Handle m_file;
};

class Child
{
public:
    Child(const fs::path& executable, const fs::path& config) : m_executable(executable)
    {
        m_job.Reset(CreateJobObjectW(nullptr, nullptr));
        WindowsCheck(m_job.Get() != nullptr, "Cannot create the MQTT broker process job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        WindowsCheck(SetInformationJobObject(m_job.Get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
            "Cannot configure the MQTT broker process job");

        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        HANDLE read = nullptr;
        HANDLE write = nullptr;
        WindowsCheck(CreatePipe(&read, &write, &security, 0), "Cannot open the MQTT broker log pipe");
        m_output.Reset(read);
        Handle output(write);
        WindowsCheck(SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0), "Cannot protect the MQTT broker log pipe");
        Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        WindowsCheck(input.Get() != INVALID_HANDLE_VALUE, "Cannot open the MQTT broker input");

        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = input.Get();
        startup.StartupInfo.hStdOutput = output.Get();
        startup.StartupInfo.hStdError = output.Get();
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<std::byte> storage(bytes);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        WindowsCheck(InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes),
            "Cannot initialize MQTT broker process attributes");
        const std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, decltype(&DeleteProcThreadAttributeList)> attributes(
            startup.lpAttributeList, &DeleteProcThreadAttributeList);
        HANDLE inherited[]{input.Get(), output.Get()};
        WindowsCheck(UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), nullptr, nullptr), "Cannot select MQTT broker process handles");

        std::wstring command = L"\"" + executable.wstring() + L"\" -c \"" + config.wstring() + L"\"";
        PROCESS_INFORMATION child{};
        WindowsCheck(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
            executable.parent_path().c_str(), &startup.StartupInfo, &child), "Cannot launch Mosquitto");
        m_process.Reset(child.hProcess);
        Handle thread(child.hThread);
        m_pid = child.dwProcessId;
        if(!AssignProcessToJobObject(m_job.Get(), m_process.Get()) || ResumeThread(thread.Get()) == DWORD(-1))
        {
            const auto error = GetLastError();
            TerminateProcess(m_process.Get(), 1);
            throw std::system_error(static_cast<int>(error), std::system_category(), "Cannot supervise Mosquitto");
        }
    }

    std::string Read()
    {
        DWORD available = 0;
        if(!PeekNamedPipe(m_output.Get(), nullptr, 0, nullptr, &available, nullptr) || available == 0)
            return {};
        std::array<char, 8192> buffer{};
        DWORD count = 0;
        if(!ReadFile(m_output.Get(), buffer.data(), (std::min)(available, static_cast<DWORD>(buffer.size())),
            &count, nullptr))
            return {};
        return {buffer.data(), count};
    }

    bool Exited()
    {
        return WaitForSingleObject(m_process.Get(), 0) == WAIT_OBJECT_0;
    }

    bool RequestStop()
    {
        const auto signal = m_executable.parent_path() / "mosquitto_signal.exe";
        std::wstring command = L"\"" + signal.wstring() + L"\" -p " + std::to_wstring(m_pid) + L" shutdown";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION helper{};
        if(CreateProcessW(signal.c_str(), command.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, m_executable.parent_path().c_str(), &startup, &helper))
        {
            Handle process(helper.hProcess);
            Handle thread(helper.hThread);
            if(WaitForSingleObject(process.Get(), 1000) == WAIT_OBJECT_0)
            {
                DWORD exit_code = 1;
                return GetExitCodeProcess(process.Get(), &exit_code) && exit_code == 0;
            }
            TerminateProcess(process.Get(), 1);
        }
        return false;
    }

    void Kill()
    {
        TerminateProcess(m_process.Get(), 1);
        WaitForSingleObject(m_process.Get(), 2000);
    }

private:
    fs::path m_executable;
    Handle m_output;
    Handle m_process;
    Handle m_job;
    DWORD m_pid = 0;
};
#else
class Descriptor
{
public:
    explicit Descriptor(int fd = -1) : m_fd(fd) {}
    ~Descriptor() { if(m_fd >= 0) close(m_fd); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int Get() const { return m_fd; }
    void Set(int fd) { m_fd = fd; }

private:
    int m_fd;
};

void PosixCheck(int error, const char* operation)
{
    if(error)
        throw std::system_error(error, std::generic_category(), operation);
}

class DataLock
{
public:
    explicit DataLock(const fs::path& directory)
        : m_file(open((directory / "broker.lock").c_str(), O_CREAT | O_CLOEXEC | O_WRONLY, 0600))
    {
        if(m_file.Get() < 0 || flock(m_file.Get(), LOCK_EX | LOCK_NB) != 0)
            PosixCheck(errno, "Cannot lock the MQTT broker data directory");
    }

private:
    Descriptor m_file;
};

class Child
{
public:
    Child(const fs::path& executable, const fs::path& config)
    {
        int pipe_end[2];
        if(pipe(pipe_end) < 0)
            PosixCheck(errno, "Cannot open the MQTT broker log pipe");
        m_output.Set(pipe_end[0]);
        const Descriptor output(pipe_end[1]);
        if(fcntl(m_output.Get(), F_SETFD, FD_CLOEXEC) < 0 || fcntl(output.Get(), F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(m_output.Get(), F_SETFL, O_NONBLOCK) < 0)
            PosixCheck(errno, "Cannot configure the MQTT broker log pipe");

        posix_spawn_file_actions_t actions;
        PosixCheck(posix_spawn_file_actions_init(&actions), "Cannot initialize Mosquitto process actions");
        const auto destroy_actions = [](posix_spawn_file_actions_t* value) { posix_spawn_file_actions_destroy(value); };
        const std::unique_ptr<posix_spawn_file_actions_t, decltype(destroy_actions)> guard(&actions, destroy_actions);
        PosixCheck(posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0),
            "Cannot set MQTT broker input");
        PosixCheck(posix_spawn_file_actions_adddup2(&actions, output.Get(), STDOUT_FILENO), "Cannot redirect Mosquitto");
        PosixCheck(posix_spawn_file_actions_adddup2(&actions, output.Get(), STDERR_FILENO), "Cannot redirect Mosquitto");
        auto name = executable.string();
        auto path = config.string();
        char flag[] = "-c";
        char* argv[] = {name.data(), flag, path.data(), nullptr};
        PosixCheck(posix_spawnp(&m_pid, name.c_str(), &actions, nullptr, argv, environ), "Cannot launch Mosquitto");
    }

    ~Child() { if(m_pid > 0) Kill(); }

    std::string Read()
    {
        std::array<char, 8192> buffer{};
        const auto count = read(m_output.Get(), buffer.data(), buffer.size());
        return count > 0 ? std::string(buffer.data(), static_cast<std::size_t>(count)) : std::string{};
    }

    bool Exited()
    {
        const auto result = waitpid(m_pid, nullptr, WNOHANG);
        if(result == m_pid || (result < 0 && errno == ECHILD))
            m_pid = -1;
        return m_pid < 0;
    }

    bool RequestStop() { return kill(m_pid, SIGINT) == 0; }

    void Kill()
    {
        kill(m_pid, SIGKILL);
        while(waitpid(m_pid, nullptr, 0) < 0 && errno == EINTR) {}
        m_pid = -1;
    }

private:
    Descriptor m_output;
    pid_t m_pid = -1;
};
#endif
}

std::string BrokerConfiguration(const BrokerOptions& options)
{
    boost::system::error_code error;
    const auto address = boost::asio::ip::make_address(options.address, error);
    if(error || options.address.find_first_of("\r\n\t ") != std::string::npos)
        throw std::invalid_argument("Enter a numeric MQTT bind address.");
    if(options.listeners.empty() || options.listeners.size() > 4)
        throw std::invalid_argument("Enable one to four MQTT listeners.");
    if(options.max_connections == 0 || options.max_connections > 65535 || options.max_packet_size < 20 ||
        options.max_packet_size > 268435455 || options.max_queued_messages == 0 || options.max_queued_messages > 100000)
        throw std::invalid_argument("Enter MQTT resource limits within the supported ranges.");
    if(options.anonymous && !address.is_loopback())
        throw std::invalid_argument("Anonymous MQTT access requires a loopback address.");
    if(!address.is_loopback() && options.acl_file.empty())
        throw std::invalid_argument("A LAN MQTT listener requires a topic ACL file.");

    const auto directory = CheckedPath(options.data_directory, "a MQTT data directory");
    std::ostringstream config;
    config << "log_dest stderr\nlog_timestamp false\nlog_type error\nlog_type warning\n"
              "log_type notice\nlog_type information\nlog_type debug\nconnection_messages true\n"
           << "persistence " << (options.persistence ? "true" : "false") << '\n'
           << "persistence_location " << directory << "/\n"
           << "max_packet_size " << options.max_packet_size << '\n'
           << "max_queued_messages " << options.max_queued_messages << '\n'
           << "max_queued_bytes 16777216\n"
           << "allow_anonymous " << (options.anonymous ? "true" : "false") << '\n';
    if(!options.anonymous || !options.password_file.empty())
        config << "password_file " << ExistingFile(options.password_file, "a Mosquitto password file") << '\n';
    if(!options.acl_file.empty())
        config << "acl_file " << ExistingFile(options.acl_file, "a topic ACL file") << '\n';

    std::set<std::uint16_t> ports;
    for(const auto& listener : options.listeners)
    {
        if(listener.port == 0 || !ports.insert(listener.port).second)
            throw std::invalid_argument("MQTT listeners need distinct nonzero ports.");
        if(!address.is_loopback() && !listener.tls)
            throw std::invalid_argument("A LAN MQTT listener requires TLS.");
        config << "listener " << listener.port << ' ' << address.to_string() << '\n'
               << "protocol " << (listener.websockets ? "websockets" : "mqtt") << '\n'
               << "max_connections " << options.max_connections << '\n';
        if(listener.tls)
        {
            config << "certfile " << ExistingFile(options.certificate, "a TLS certificate") << '\n'
                   << "keyfile " << ExistingFile(options.private_key, "a TLS private key") << '\n';
        }
    }
    return config.str();
}

Broker::~Broker()
{
    Stop();
}

void Broker::Start(BrokerOptions options)
{
    const auto state = Status().state;
    if(state == BrokerState::Starting || state == BrokerState::Running || state == BrokerState::Stopping)
        return;
    Stop();
    const auto config = BrokerConfiguration(options);
#ifdef _WIN32
    if(options.executable.empty())
        throw std::invalid_argument("Choose the Mosquitto executable.");
    options.executable = fs::absolute(options.executable);
    ExistingFile(options.executable, "the Mosquitto executable");
    ExistingFile(options.executable.parent_path() / "mosquitto_signal.exe", "the Mosquitto shutdown utility");
#else
    if(options.executable.empty())
        options.executable = "mosquitto";
    else if(options.executable.has_parent_path())
        options.executable = fs::absolute(options.executable);
#endif
    options.data_directory = fs::absolute(options.data_directory);
    {
        const std::scoped_lock lock(m_mutex);
        m_status = {};
        m_status.state = BrokerState::Starting;
    }
    try
    {
        m_worker = std::jthread([this, options = std::move(options), config](std::stop_token stop)
        {
            try
            {
                Run(stop, options, config);
            }
            catch(const std::exception& error)
            {
                const std::scoped_lock lock(m_mutex);
                m_status.state = BrokerState::Error;
                m_status.error = error.what();
            }
        });
    }
    catch(...)
    {
        const std::scoped_lock lock(m_mutex);
        m_status.state = BrokerState::Error;
        throw;
    }
}

void Broker::RequestStop()
{
    const std::scoped_lock lock(m_mutex);
    if(m_status.state == BrokerState::Running || m_status.state == BrokerState::Starting)
        m_status.state = BrokerState::Stopping;
    m_worker.request_stop();
}

void Broker::Stop()
{
    RequestStop();
    if(m_worker.joinable())
        m_worker.join();
}

BrokerStatus Broker::Status() const
{
    const std::scoped_lock lock(m_mutex);
    return m_status;
}

void Broker::Log(std::string line)
{
    const std::scoped_lock lock(m_mutex);
    if(m_status.state == BrokerState::Starting && line.starts_with("mosquitto version ") && line.ends_with(" running"))
        m_status.state = BrokerState::Running;
    if(line.starts_with("New client connected "))
        ++m_status.connections;
    if(line.starts_with("Received PUBLISH from "))
        ++m_status.publishes_received;
    if(line.starts_with("Sending PUBLISH to "))
        ++m_status.publishes_sent;
    if(m_status.log.size() == 200)
        m_status.log.pop_front();
    m_status.log.push_back(std::move(line));
}

void Broker::Run(std::stop_token stop, const BrokerOptions& options, const std::string& config)
{
    fs::create_directories(options.data_directory);
    const DataLock lock(options.data_directory);
    const auto filename = options.data_directory / "windowshelper-broker.conf";
    {
        std::ofstream file(filename, std::ios::binary | std::ios::trunc);
        file << config;
        file.close();
        if(!file)
            throw std::runtime_error("Cannot write the MQTT broker configuration.");
    }

    if(stop.stop_requested())
    {
        const std::scoped_lock guard(m_mutex);
        m_status.state = BrokerState::Stopped;
        return;
    }
    Child child(options.executable, filename);
    std::string line;
    const auto drain = [&]
    {
        for(int chunk = 0; chunk < 8; ++chunk)
        {
            const auto bytes = child.Read();
            if(bytes.empty())
                break;
            for(const auto ch : bytes)
            {
                if(ch == '\n')
                {
                    Log(std::move(line));
                    line.clear();
                }
                else if(ch != '\r' && line.size() < 4096)
                    line += ch;
            }
        }
    };

    const auto deadline = Clock::now() + 10s;
    while(!stop.stop_requested())
    {
        drain();
        if(child.Exited())
        {
            drain();
            if(!line.empty())
                Log(std::move(line));
            throw std::runtime_error("Mosquitto exited. See the broker log for details.");
        }
        if(Clock::now() > deadline)
        {
            const std::scoped_lock guard(m_mutex);
            if(m_status.state == BrokerState::Starting)
                throw std::runtime_error("Mosquitto did not report that it was ready. See the broker log.");
        }
        std::this_thread::sleep_for(20ms);
    }

    if(!child.Exited())
    {
        const auto stop_deadline = Clock::now() + 4s;
        bool signalled = false;
        while(!child.Exited())
        {
            drain();
            if(Clock::now() >= stop_deadline)
            {
                child.Kill();
                throw std::runtime_error("Mosquitto did not stop gracefully. Recent durable state may be missing.");
            }
            if(!signalled)
                signalled = child.RequestStop();
            std::this_thread::sleep_for(20ms);
        }
    }
    drain();
    const std::scoped_lock guard(m_mutex);
    m_status.state = BrokerState::Stopped;
}
}
