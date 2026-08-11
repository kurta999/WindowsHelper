#include "ScriptLaunchService.hpp"

#include <string>

ScriptLaunchResult ScriptLaunchService::Launch(const std::filesystem::path& script_path)
{
    if(!m_fileSystem.Exists(script_path))
        return ScriptLaunchResult::FileNotFound;

    std::string interpreter;
    const auto extension = script_path.extension().string();
    if(extension == ".js")
        interpreter = "node";
    else if(extension == ".py")
#ifdef _WIN32
        interpreter = "python";
#else
        interpreter = "python3";
#endif
    else
        return ScriptLaunchResult::UnsupportedType;

    const std::string command = interpreter + " \"" + script_path.string() + "\"";
    return m_commandRunner.Start(command, false)
        ? ScriptLaunchResult::Started
        : ScriptLaunchResult::StartFailed;
}
