// Shim for Phantom FX's log.cpp (ADR-0069): their lines go into mgsvcs_core.log through the sink pfx_bridge sets.
#include "log.hpp"
#include "pfx_bridge.hpp"

#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_set>

namespace
{
std::mutex onceMutex;
std::unordered_set<std::string> logged;
}

namespace phantom_fx
{
void openLog(const std::filesystem::path&) {}

void log(std::string_view message)
{
    std::string line = "mgsvcs_core: rt4: ";
    line.append(message.data(), message.size());
    pfxb::emit(line.c_str());
}

void logOnce(std::string_view message)
{
    {
        std::lock_guard lock(onceMutex);
        if (!logged.emplace(message).second) return;
    }
    log(message);
}

std::string hex(std::uint64_t value)
{
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}
}
