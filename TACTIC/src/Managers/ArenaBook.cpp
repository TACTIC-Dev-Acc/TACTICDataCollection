#include "Managers/ArenaBook.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string_view>
#include <thread>

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include "Misc.h"

namespace {
    // TACTIC.esp
    constexpr std::string_view kPluginName = "TACTIC";

    // The menus are given this long to close before the message box opens
    constexpr auto kMenusClose = std::chrono::milliseconds(500);  

    std::function<void()> g_onRead;
    std::function<bool()> g_isEnabled;

    // Returns true if the file name is that of our plugin, ignoring case and extension
    bool IsOurPlugin(std::string_view fileName)
    {
        const auto dot = fileName.rfind('.');
        const std::string_view stem = fileName.substr(0, dot);
        return std::ranges::equal(stem, kPluginName, [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
        });
    }

    // The book TACTIC.esp adds: the one whose first source file is that plugin. Null if the plugin isn't enabled
    RE::TESObjectBOOK* FindArenaBook()
    {
        static RE::TESObjectBOOK* found = nullptr;  // The game's data doesn't change while it runs
        static bool searched = false;
        if (searched) return found;

        auto* handler = RE::TESDataHandler::GetSingleton();
        if (not handler) return nullptr;
        searched = true;

        for (auto* book : handler->GetFormArray<RE::TESObjectBOOK>())
        {
            const RE::TESFile* file = book ? book->GetFile(0) : nullptr;
            if (file and IsOurPlugin(file->GetFilename()))
            {
                found = book;
                SKSE::log::info("[ArenaBook] found '{}' ({:08X}) in {}", book->GetName(), book->GetFormID(), file->GetFilename());
                break;
            }
        }
        if (not found) SKSE::log::warn("[ArenaBook] no book from TACTIC.esp, is the plugin enabled? The Combat Randomizer can't be opened without it");
        return found;
    }

    // Closes the menus that would otherwise block the message box from appearing
    void CloseMenus()
    {
        auto* queue = RE::UIMessageQueue::GetSingleton();
        if (not queue) return;

        for (const auto name : {RE::BookMenu::MENU_NAME, RE::ContainerMenu::MENU_NAME, RE::InventoryMenu::MENU_NAME, RE::TweenMenu::MENU_NAME})
        {
            queue->AddMessage(name, RE::UI_MESSAGE_TYPE::kHide, nullptr);
        }
    }

    // Handles the book menu opening event to detect when the player reads the book
    class BookMenuHandler : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        /// Returns the singleton instance of this class
        static BookMenuHandler* GetSingleton()
        {
            static BookMenuHandler s;
            return &s;
        }

        // Called when a menu opens or closes
        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (not event or not event->opening or event->menuName != RE::BookMenu::MENU_NAME) return RE::BSEventNotifyControl::kContinue;

            const RE::TESObjectBOOK* book = FindArenaBook();
            if (not book or RE::BookMenu::GetTargetForm() != book) return RE::BSEventNotifyControl::kContinue;

            // A copy lying in the world is left alone: the book menu is where it can be picked up
            if (RE::BookMenu::GetTargetReference()) return RE::BSEventNotifyControl::kContinue;
            if (not g_isEnabled or not g_isEnabled()) return RE::BSEventNotifyControl::kContinue;

            SKSE::log::info("[ArenaBook] the book was read");
            SKSE::GetTaskInterface()->AddTask([]() {
                CloseMenus();
                std::thread([]() {
                    std::this_thread::sleep_for(kMenusClose);
                    SKSE::GetTaskInterface()->AddTask([]() {
                        if (g_onRead and RE::PlayerCharacter::GetSingleton()) g_onRead();
                    });
                }).detach();
            });
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

// Registers the callbacks and the menu event handler
void RegisterArenaBook(std::function<void()> onRead, std::function<bool()> isEnabled)
{
    g_onRead = std::move(onRead);
    g_isEnabled = std::move(isEnabled);

    if (auto* ui = RE::UI::GetSingleton()) ui->AddEventSink<RE::MenuOpenCloseEvent>(BookMenuHandler::GetSingleton());
    else SKSE::log::error("[ArenaBook] the game's UI isn't available, reading the book will do nothing");
}

// Gives the player the book if they don't already have it, and logs what happened
void GiveArenaBookIfMissing()
{
    auto* self = RE::PlayerCharacter::GetSingleton();
    RE::TESObjectBOOK* book = FindArenaBook();
    if (not self or not book) return;

    const auto inventory = self->GetInventory([book](RE::TESBoundObject& object) { return &object == book; });
    if (std::ranges::any_of(inventory, [](const auto& entry) { return entry.second.first > 0; })) return;

    self->AddObjectToContainer(book, nullptr, 1, nullptr);
    SKSE::log::info("[ArenaBook] gave the player the book");
    RE::DebugNotification("TACTIC: the Combat Randomizer book was added to your inventory");
}
