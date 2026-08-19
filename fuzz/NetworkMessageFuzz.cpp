#include "TcpMessageParser.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <span>
#include <string>
#include <string_view>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    const auto* chars = reinterpret_cast<const char*>(data);
    const std::string_view message = size == 0
        ? std::string_view{}
        : std::string_view(chars, size);

    const auto parsed = tcp_message::Parse(message);

    /* The Explorer path validator gates an unauthenticated shell action, so it
       gets the same fuzz coverage as the request classifier. */
    if(parsed && parsed->command == tcp_message::Command::OpenExplorer)
    {
        if(const auto sanitized = tcp_message::SanitizeExplorerPath(parsed->argument))
        {
            /* A successful result must be rooted, must never contain a traversal
               component, and must never re-introduce a UNC prefix. */
            if(sanitized->empty() || sanitized->front() != '\\')
                __builtin_trap();
            if(sanitized->size() >= 2 && (*sanitized)[1] == '\\')
                __builtin_trap();
            if(sanitized->find("..") != std::string::npos)
                __builtin_trap();
        }
    }
    (void)tcp_message::SanitizeExplorerPath(message);

    const auto buffered_size = std::min(size, tcp_message::MaxMessageSize);
    std::vector<char> buffer(buffered_size);
    if(buffered_size != 0)
        std::copy_n(chars, buffered_size, buffer.begin());
    const auto bounded = tcp_message::BoundedMessage(buffer, size);
    if(bounded.size() > buffer.size())
        __builtin_trap();

    return 0;
}
