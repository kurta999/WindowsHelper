#pragma once

#include "interface/ICommandRunner.hpp"
#include "interface/IFileSystem.hpp"

#include <filesystem>

enum class ScriptLaunchResult
{
    Started,
    FileNotFound,
    UnsupportedType,
    StartFailed
};

class ScriptLaunchService
{
public:
    ScriptLaunchService(ICommandRunner& command_runner, const IFileSystem& file_system)
        : m_commandRunner(command_runner), m_fileSystem(file_system)
    {
    }

    [[nodiscard]] ScriptLaunchResult Launch(const std::filesystem::path& script_path);

private:
    ICommandRunner& m_commandRunner;
    const IFileSystem& m_fileSystem;
};
