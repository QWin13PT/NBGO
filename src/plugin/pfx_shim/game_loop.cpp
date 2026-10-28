// Shim for Phantom FX's game_loop.cpp (ADR-0069). Their hook on the main loop's frame start drives Reflex, the weather and
// character menus and the draw distance. Ours (am. 16) is the same hook, at the same address after the same byte check,
// calling only the draw distance; no Reflex, weather or character. Without the hook, the frame count is read from the
// game's own copy (their docs/DEVELOPMENT.md, "Frame generation": loop + 0x150, copied to 0x2C6C7BC).
#include "game_loop.hpp"
#include "device_check.hpp"
#include "draw_distance.hpp"
#include "game_code.hpp"
#include "game_memory.hpp"

#include <Windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstring>

namespace phantom_fx::game_loop
{
namespace
{
// Their game_loop.cpp @ e4af1ef: the main loop's frame start, on the loop object (rcx).
constexpr std::uintptr_t FrameStartRva = 0x7F840;
// push rbx; push rsi; push rdi; sub rsp, 0x60; mov qword ptr [rsp + 0x20], -2
constexpr unsigned char FrameStartCode[]{0x40, 0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x60, 0x48, 0xC7, 0x44, 0x24, 0x20, 0xFE, 0xFF, 0xFF, 0xFF};

using FrameStart = void (*)(std::uint8_t* loop, void* argument);
FrameStart originalFrameStart{};

void frameStart(std::uint8_t* loop, void* argument)
{
    draw_distance::onFrameStart();
    originalFrameStart(loop, argument);
}
}

std::string hook() noexcept
{
    if (!supportedBuild()) return "Unknown game build; the game loop is not hooked.";

    auto* base = game_code::image();
    if (std::memcmp(base + FrameStartRva, FrameStartCode, sizeof(FrameStartCode)))
        return "The game loop has unexpected code; the draw distance's detail stays the game's.";

    if (const auto status = game_code::hookAt(base + FrameStartRva, &frameStart, originalFrameStart); status != MH_OK)
        return std::string("Hooking the game loop failed (") + MH_StatusToString(status) + "); the draw distance's detail stays the game's.";

    return "The game loop's frame start is hooked, for the draw distance.";
}

std::uint32_t currentFrame() noexcept
{
    static const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    return game_memory::read<std::uint32_t>(base + 0x2C6C7BC).value_or(0);
}
}
