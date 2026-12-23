#include "Managers/ArenaSession.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <thread>

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include "DataCollection.h"
#include "Managers/ArenaTeleport.h"
#include "Managers/UploadManager.h"
#include "Misc.h"

namespace 
{
    constexpr std::uint32_t kPluginId = 'TCTC'; 
    constexpr std::uint32_t kSessionRecord = 'ASES';
    constexpr std::uint32_t kSessionVersion = 1;
    constexpr std::uint32_t kLongestName = 200;

    constexpr const char* kSavePrefix = "TACTIC_BeforeArena_";
    constexpr const char* kCheckpointName = "TACTIC_ArenaCheckpoint";
    constexpr auto kCheckpointDelay = std::chrono::milliseconds(1500);

    constexpr auto kMenuCloses = std::chrono::milliseconds(700); 
    constexpr auto kSavePoll = std::chrono::milliseconds(500);
    constexpr int kMaxSavePolls = 40;                           

    std::string g_returnSave; 
    bool g_starting = false; 
    unsigned g_startGeneration = 0;
    std::function<void()> g_makeBuild;

    void Notify(const std::string& message)
    {
        SKSE::log::info("[ArenaSession] {}", message);
        RE::DebugNotification(message.c_str());
    }

    // Runs a task after a pause, on the main thread
    void RunAfter(std::chrono::milliseconds pause, std::function<void()> task)
    {
        std::thread([pause, task = std::move(task)]() {
            std::this_thread::sleep_for(pause);
            SKSE::GetTaskInterface()->AddTask(task);
        }).detach();
    }

    // The folder the game keeps its saves in: next to the SKSE log folder, under the name Skyrim.ini gives it
    std::filesystem::path SaveFolder()
    {
        const auto logFolder = SKSE::log::log_directory();
        if (not logFolder) return {};

        std::string name = "Saves\\";
        if (auto* settings = RE::INISettingCollection::GetSingleton())
        {
            if (const auto* setting = settings->GetSetting("sLocalSavePath:General"); setting and setting->GetString()) name = setting->GetString();
        }
        return logFolder->parent_path() / name;
    }

    std::filesystem::path SaveFile(const std::string& name)
    {
        return SaveFolder() / (name + ".ess");
    }

    // The size of a save, or 0 if it isn't there
    std::uintmax_t SaveSize(const std::string& name)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(SaveFile(name), error);
        return error ? 0 : size;
    }

    std::string NewSaveName()
    {
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        return std::format("{}{:%Y%m%d_%H%M%S}", kSavePrefix, now);
    }

    // Waits for the save to be on disk and to have stopped growing. Only then does the visit begin and anything change
    void WaitForSave(const std::string& name, std::uintmax_t lastSize, int polls, unsigned generation)
    {
        if (generation != g_startGeneration) return;

        const std::uintmax_t size = SaveSize(name);
        if (size > 0 and size == lastSize)
        {
            g_starting = false;
            g_returnSave = name;
            SKSE::log::info("[ArenaSession] saved the game as {} ({} bytes), the visit begins", name, size);
            if (g_makeBuild) g_makeBuild();
            return;
        }
        if (polls >= kMaxSavePolls)
        {
            g_starting = false;
            SKSE::log::error("[ArenaSession] no save appeared at {}", SaveFile(name).string());
            RE::DebugMessageBox("TACTIC couldn't save your game, so nothing was changed.");
            return;
        }
        RunAfter(kSavePoll, [name, size, polls, generation]() { WaitForSave(name, size, polls + 1, generation); });
    }

    void Start()
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        auto* saves = RE::BGSSaveLoadManager::GetSingleton();
        if (g_starting or not self or not saves) return;
        if (IsDataBeingCollected())
        {
            Notify("TACTIC: you can't start during combat");
            return;
        }

        // A new visit begins with locations to go to
        if (ArenaLocationsUsedUp()) RefillArenaLocations();

        g_starting = true;
        const unsigned generation = ++g_startGeneration;
        const std::string name = NewSaveName();
        Notify("TACTIC: saving your game first...");
        SKSE::log::info("[ArenaSession] saving to {}", SaveFile(name).string());
        saves->Save(name.c_str());
        RunAfter(kSavePoll, [name, generation]() { WaitForSave(name, 0, 0, generation); });
    }

    void Return()
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        auto* saves = RE::BGSSaveLoadManager::GetSingleton();
        if (not self or not saves or g_returnSave.empty()) return;
        RefillArenaLocations();  // Every "Return" starts the locations over
        TryFlushAndUploadCombatData();  // The visit's data is sent now, in the background
        if (SaveSize(g_returnSave) == 0)
        {
            SKSE::log::error("[ArenaSession] the save to return to is gone: {}", SaveFile(g_returnSave).string());
            RE::DebugMessageBox(std::format("TACTIC can't find the save made before you started:\n{}", g_returnSave).c_str());
            return;
        }

        const std::string name = g_returnSave;  // Loading clears it
        SKSE::log::info("[ArenaSession] returning: loading {}", name);
        saves->Load(name.c_str());
    }

    // ---- The message box ----

    void OnStartMenu(std::uint8_t button)
    {
        SKSE::log::info("[ArenaSession] start menu, button {}", button);
        if (button == 0) RunAfter(kMenuCloses, []() { Start(); });
    }

    void OnVisitMenu(std::uint8_t button)
    {
        SKSE::log::info("[ArenaSession] visit menu, button {}", button);
        if (button == 0)
        {
            RunAfter(kMenuCloses, []() {
                if (not RE::PlayerCharacter::GetSingleton()) return;
                if (IsDataBeingCollected()) Notify("TACTIC: you can't move on during combat");
                else if (g_makeBuild) g_makeBuild();
            });
        }
        else if (button == 1) RunAfter(kMenuCloses, []() { Return(); });
    }

    // The box shown instead during a visit once every location has been picked: only "Return"
    void OnUsedUpMenu(std::uint8_t button)
    {
        SKSE::log::info("[ArenaSession] no locations left menu, button {}", button);
        RunAfter(kMenuCloses, []() { Return(); });
    }

    // The box shown instead during a visit while a fight is on: no "Next"
    void OnCombatVisitMenu(std::uint8_t button)
    {
        SKSE::log::info("[ArenaSession] combat menu, button {}", button);
        if (button == 0) RunAfter(kMenuCloses, []() { Return(); });
    }

    // ... and before a visit, with nothing but "Cancel"
    void OnCombatStartMenu(std::uint8_t)
    {
    }

    // ---- The co-save ----

    void SaveCallback(SKSE::SerializationInterface* storage)
    {
        if (g_returnSave.empty()) return;
        if (not storage->OpenRecord(kSessionRecord, kSessionVersion))
        {
            SKSE::log::error("[ArenaSession] couldn't write the visit to the co-save");
            return;
        }
        const auto length = static_cast<std::uint32_t>(g_returnSave.size());
        storage->WriteRecordData(length);
        storage->WriteRecordData(g_returnSave.data(), length);
    }

    void LoadCallback(SKSE::SerializationInterface* storage)
    {
        std::uint32_t type = 0;
        std::uint32_t version = 0;
        std::uint32_t size = 0;
        while (storage->GetNextRecordInfo(type, version, size))
        {
            if (type != kSessionRecord or version != kSessionVersion) continue;

            std::uint32_t length = 0;
            if (storage->ReadRecordData(&length, sizeof(length)) != sizeof(length) or length > kLongestName) continue;

            std::string name(length, '\0');
            if (storage->ReadRecordData(name.data(), length) != length) continue;
            g_returnSave = std::move(name);
            SKSE::log::info("[ArenaSession] this save is from a visit, \"Return\" loads {}", g_returnSave);
        }
    }

    // Before every load and new game: nothing of the game before carries over
    void RevertCallback(SKSE::SerializationInterface*)
    {
        g_returnSave.clear();
    }
}

void RegisterArenaSessionStorage()
{
    auto* storage = const_cast<SKSE::SerializationInterface*>(SKSE::GetSerializationInterface());
    if (not storage)
    {
        SKSE::log::error("[ArenaSession] SKSE's save storage isn't available, a visit won't be remembered across loads");
        return;
    }
    storage->SetUniqueID(kPluginId);
    storage->SetSaveCallback(SaveCallback);
    storage->SetLoadCallback(LoadCallback);
    storage->SetRevertCallback(RevertCallback);
}

void ShowArenaMenu(std::function<void()> makeBuild)
{
    if (g_starting) return;
    g_makeBuild = std::move(makeBuild);

    constexpr std::uint8_t kFirstButton = 0;
    constexpr std::int32_t kWarningType = 4;  // The values the game's own debug message box uses
    constexpr std::int32_t kMenuDepth = 10;

    if (IsDataBeingCollected())
    {
        SKSE::log::info("[ArenaSession] data is being collected, showing the combat message box");
        if (g_returnSave.empty())
        {
            RE::MessageBoxMenu::Create("Still in combat.\n\nYou can't start yet.", OnCombatStartMenu, kFirstButton, kWarningType, kMenuDepth,
                                       static_cast<const char*>("Cancel"));
        }
        else
        {
            RE::MessageBoxMenu::Create("Still in combat.\n\nYou can't move to the next location yet.", OnCombatVisitMenu, kFirstButton, kWarningType, kMenuDepth,
                                       static_cast<const char*>("Return"), static_cast<const char*>("Cancel"));
        }
        return;
    }

    if (g_returnSave.empty())
    {
        RE::MessageBoxMenu::Create(
            "Combat Randomizer\n\nStart saves your game first. Then your character gets a random level, skills, perks, gear and potions (the weapons, armor, arrows, restorative potions and food you "
            "carry are removed) and is taken to a random combat location. The game is saved when you arrive.\n\nUse this book again to move on or to return. Return loads the first save, so return before you continue your own game.",
            OnStartMenu, kFirstButton, kWarningType, kMenuDepth, static_cast<const char*>("Start"), static_cast<const char*>("Cancel"));
    }
    else if (ArenaLocationsUsedUp())
    {
        RE::MessageBoxMenu::Create(
            "Combat Randomizer\n\nYou have been to every location.\n\nReturn: back to the way you were when you pressed Start. Everything since then is lost, but your collected combat data is "
            "kept. The next Start has all locations again.",
            OnUsedUpMenu, kFirstButton, kWarningType, kMenuDepth, static_cast<const char*>("Return"));
    }
    else
    {
        RE::MessageBoxMenu::Create(
            "Combat Randomizer\n\nNext: a new random build at a new location, saved when you arrive.\nReturn: back to the way you were when you pressed Start. Everything since then is lost.",
            OnVisitMenu, kFirstButton, kWarningType, kMenuDepth, static_cast<const char*>("Next"), static_cast<const char*>("Return"),
            static_cast<const char*>("Cancel"));
    }
}

bool IsArenaVisitOn()
{
    return not g_returnSave.empty();
}

void SaveArenaCheckpoint()
{
    const unsigned generation = g_startGeneration;
    RunAfter(kCheckpointDelay, [generation]() {
        auto* self = RE::PlayerCharacter::GetSingleton();
        auto* saves = RE::BGSSaveLoadManager::GetSingleton();
        if (generation != g_startGeneration or g_returnSave.empty() or not self or not saves or self->IsDead()) return;

        saves->Save(kCheckpointName);
        Notify("TACTIC: game saved");
        SKSE::log::info("[ArenaSession] checkpoint saved to {}", SaveFile(kCheckpointName).string());
    });
}

void CancelArenaStart()
{
    ++g_startGeneration;
    g_starting = false;
}
