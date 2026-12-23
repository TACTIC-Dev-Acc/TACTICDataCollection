#pragma once

#include <cstdint>
#include <format>
#include <string>

#include "PCH.h"

namespace Logging
{
    /// <summary>
    /// An address as an offset into SkyrimSE.exe, e.g. "SkyrimSE.exe+05BAB10": uppercase hex padded to 7 digits, exactly how CrashLogger writes it,
    /// so a hook's address in our log can be matched against a crash log's call stack by eye or by search.
    /// </summary>
    inline std::string GameOffset(std::uintptr_t address)
    {
        return std::format("SkyrimSE.exe+{:07X}", address - REL::Module::get().base());
    }

    /// <summary>
    /// Whether the byte at an address is the opcode of a 5-byte relative call (E8).
    /// A hook that patches a call site by a fixed offset checks this first, so a game update that moved the call makes the hook skip itself
    /// instead of overwriting unrelated code.
    /// </summary>
    inline bool IsRelativeCall(std::uintptr_t address)
    {
        return *reinterpret_cast<const std::uint8_t*>(address) == 0xE8;
    }

    /// <summary>
    /// Where the 5-byte relative call at an address goes, as an address. Only valid if IsRelativeCall(address) is true.
    /// </summary>
    inline std::uintptr_t CallTarget(std::uintptr_t address)
    {
        const auto rel32 = *reinterpret_cast<const std::int32_t*>(address + 1);
        return address + 5 + rel32;
    }
}
