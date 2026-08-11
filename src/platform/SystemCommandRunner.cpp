#include "SystemCommandRunner.hpp"

#include <cstdlib>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

bool SystemCommandRunner::Start(std::string_view command, bool hidden)
{
#ifdef _WIN32
    STARTUPINFOA startup_info{};
    startup_info.cb = sizeof(startup_info);
    startup_info.dwFlags = STARTF_USESHOWWINDOW;
    startup_info.wShowWindow = hidden ? SW_HIDE : SW_SHOW;

    PROCESS_INFORMATION process_info{};
    std::string command_line = "C:\\windows\\system32\\cmd.exe /c ";
    command_line.append(command);

    const DWORD creation_flags = hidden ? CREATE_NO_WINDOW : NORMAL_PRIORITY_CLASS;
    const BOOL started = CreateProcessA(nullptr, command_line.data(), nullptr, nullptr, TRUE,
        creation_flags, nullptr, nullptr, &startup_info, &process_info);
    if(!started)
        return false;

    CloseHandle(process_info.hProcess);
    CloseHandle(process_info.hThread);
    return true;
#else
    (void)hidden;
    return std::system(std::string(command).c_str()) == 0;
#endif
}
