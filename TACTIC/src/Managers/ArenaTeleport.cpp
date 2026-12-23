#include "Managers/ArenaTeleport.h"

#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <thread>

#include <nlohmann/json.hpp>

namespace {
    constexpr const char* kLocationsPath = "Data/SKSE/Plugins/TACTIC/CapturedLocations.json";

    constexpr auto kPoll = std::chrono::milliseconds(250);
    constexpr auto kBeforeTravel = std::chrono::milliseconds(750);  
    constexpr auto kPlaceAgain = std::chrono::seconds(10);          
    constexpr auto kTravelTimeout = std::chrono::seconds(60);
    constexpr float kAtSpot = 600.0f; 

    struct Location
    {
        std::string id;
        std::string name;
        bool interior = false;
        std::string cellReference;      
        std::string cellEditorId;     
        std::string worldspaceReference;
        std::vector<RE::NiPoint3> spawns;
        std::vector<std::optional<float>> headings; 
    };

    // The form a "Plugin.esm|0x00ABCDEF" reference names
    RE::TESForm* LookupFormReference(const std::string& reference)
    {
        const auto separator = reference.find('|');
        auto* dataHandler = RE::TESDataHandler::GetSingleton();
        if (separator == std::string::npos or not dataHandler) return nullptr;

        try
        {
            const auto localId = static_cast<RE::FormID>(std::stoul(reference.substr(separator + 1), nullptr, 16));
            return dataHandler->LookupForm(localId, reference.substr(0, separator));
        }
        catch (const std::exception&)
        {
            return nullptr;
        }
    }

    // Load locations from the JSON file
    std::vector<Location> LoadLocations()
    {
        std::vector<Location> locations;
        std::ifstream file(kLocationsPath);
        if (not file.is_open()) return locations;

        try
        {
            nlohmann::json json;
            file >> json;
            for (const auto& entry : json)
            {
                Location location;
                location.id = entry.value("id", "?");
                location.name = entry.value("location_name", "");
                for (const auto& tag : entry.value("tags", nlohmann::json::array()))
                {
                    if (tag.is_string() and tag.get<std::string>() == "interior") location.interior = true;
                }
                location.cellReference = entry.value("cell", "");
                location.cellEditorId = entry.value("cell_editor_id", "");
                if (entry.contains("worldspace") and entry["worldspace"].is_string()) location.worldspaceReference = entry["worldspace"].get<std::string>();

                for (const auto& spawn : entry.value("spawns", nlohmann::json::array()))
                {
                    const auto& pos = spawn.at("pos");
                    location.spawns.emplace_back(pos.at(0).get<float>(), pos.at(1).get<float>(), pos.at(2).get<float>());
                    if (spawn.contains("heading") and spawn["heading"].is_number()) location.headings.emplace_back(spawn["heading"].get<float>());
                    else location.headings.emplace_back(std::nullopt);
                }
                if (not location.spawns.empty()) locations.push_back(std::move(location));
            }
        }
        catch (const std::exception& e)
        {
            SKSE::log::error("[ArenaTeleport] couldn't read {}: {}", kLocationsPath, e.what());
            locations.clear();
        }
        return locations;
    }

    // ---- Every location is visited once before any comes again ----

    // The IDs of the locations not yet visited in this round, and the last one picked.
    struct Round
    {
        bool filled = false;
        std::vector<std::string> left;
        std::string last;
    };

    Round g_round;

    using Candidate = std::pair<const Location*, RE::TESObjectCELL*>;  // The cell is null for a location outside

    // The locations of the file that are in the game: an interior's cell must be found
    std::vector<Candidate> FindInGame(const std::vector<Location>& locations)
    {
        std::vector<Candidate> found;
        for (const auto& location : locations)
        {
            RE::TESObjectCELL* cell = nullptr;
            if (location.interior)
            {
                RE::TESForm* form = LookupFormReference(location.cellReference);
                cell = form ? form->As<RE::TESObjectCELL>() : nullptr;
                if (not cell)
                {
                    SKSE::log::warn("[ArenaTeleport] {}: the cell {} isn't in the game", location.id, location.cellReference);
                    continue;
                }
            }
            found.emplace_back(&location, cell);
        }
        return found;
    }

    // Not the interior the player is in: it can't be reset while loaded
    bool CanGoTo(const Candidate& candidate, const RE::TESObjectCELL* current)
    {
        return not candidate.second or candidate.second != current;
    }

    // ---- The journey: reset, wait, move, see that the player got there ----

    struct Journey
    {
        std::string label;   
        bool interior = false;
        RE::TESObjectCELL* cell = nullptr; 
        RE::TESWorldSpace* worldspace = nullptr;
        RE::NiPoint3 position;
        float heading = 0.0f;
        std::string spawnText;
        std::function<void(const std::string&)> done;
        std::function<void()> arrived;
        unsigned generation = 0;
        bool traveling = false;
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point travelStarted;
    };

    unsigned g_journeyGeneration = 0;

    // The player is in the process of being moved to a location
    bool IsLoading()
    {
        auto* ui = RE::UI::GetSingleton();
        return not ui or ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);
    }

    // The player is at the location
    bool HasArrived(const Journey& journey, RE::PlayerCharacter* self)
    {
        auto* cell = self->GetParentCell();
        if (not cell or IsLoading() or not self->Is3DLoaded()) return false;

        if (journey.interior) return cell == journey.cell;
        return not cell->IsInteriorCell() and self->GetWorldspace() == journey.worldspace;
    }

    // Moves the player to the location
    void MoveStraightTo(RE::PlayerCharacter* self, const Journey& journey)
    {
        using MoveTo = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
        static REL::Relocation<MoveTo> move{RELOCATION_ID(56227, 56626)};

        const RE::ObjectRefHandle noTarget;
        const RE::NiPoint3 rotation{0.0f, 0.0f, journey.heading};
        move(self, noTarget, journey.interior ? journey.cell : nullptr, journey.interior ? nullptr : journey.worldspace, journey.position, rotation);
    }

    // The player is moved to the location, and then checked for arrival
    void StepJourney(const std::shared_ptr<Journey>& journey);

    // After a pause, StepJourney is called on the main thread
    void StepJourneyAfter(std::chrono::milliseconds pause, const std::shared_ptr<Journey>& journey)
    {
        std::thread([pause, journey]() {
            std::this_thread::sleep_for(pause);
            SKSE::GetTaskInterface()->AddTask([journey]() { StepJourney(journey); });
        }).detach();
    }

    // The player is moved to the location, and then checked for arrival
    void StepJourney(const std::shared_ptr<Journey>& journey)
    {
        if (journey->generation != g_journeyGeneration) return;  // A newer move has taken over, or a save is loading

        auto* self = RE::PlayerCharacter::GetSingleton();
        if (not self)
        {
            journey->done("Arena: the player isn't available");
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        if (not journey->traveling)
        {
            if (now - journey->started >= kBeforeTravel)
            {
                SKSE::log::info("[ArenaTeleport] {}: moving to ({:.0f}, {:.0f}, {:.0f})", journey->label, journey->position.x, journey->position.y, journey->position.z);
                MoveStraightTo(self, *journey);
                journey->traveling = true;
                journey->travelStarted = std::chrono::steady_clock::now();
            }
            StepJourneyAfter(kPoll, journey);
            return;
        }

        const auto travelled = now - journey->travelStarted;
        if (HasArrived(*journey, self))
        {
            const float distance = self->GetPosition().GetDistance(journey->position);
            const bool atSpot = distance <= kAtSpot;
            if (atSpot or travelled >= kPlaceAgain)
            {
                if (not atSpot)
                {
                    SKSE::log::warn("[ArenaTeleport] {}: in the cell but {:.0f} units from the spot, putting the player on it", journey->label, distance);
                    self->SetPosition(journey->position, true);
                    self->SetAngle({0.0f, 0.0f, journey->heading});
                }
                SKSE::log::info("[ArenaTeleport] {}: there after {} ms, {:.0f} units from the spot", journey->label,
                                std::chrono::duration_cast<std::chrono::milliseconds>(travelled).count(), distance);
                journey->done(std::format("Arena: {} ({})", journey->label, journey->spawnText));
                if (journey->arrived) journey->arrived();
                return;
            }
        }
        if (travelled > kTravelTimeout)
        {
            journey->done(std::format("Arena: didn't arrive at {} in time, see the log", journey->label));
            return;
        }
        StepJourneyAfter(kPoll, journey);
    }
}

// The player is moved to a random location, and then checked for arrival
bool RunArenaConsoleCommand(const std::string& command)
{
    auto* factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::Script>();
    RE::Script* script = factory ? factory->Create() : nullptr;
    if (not script)
    {
        SKSE::log::error("[Arena] couldn't create a script to run '{}'", command);
        return false;
    }

    script->SetCommand(command);
    script->CompileAndRun(nullptr);
    delete script;
    return true;
}

// The player is moved to a random location, and then checked for arrival
bool ArenaLocationsUsedUp()
{
    auto* self = RE::PlayerCharacter::GetSingleton();
    if (not self or not g_round.filled) return false;

    const auto locations = LoadLocations();
    if (locations.empty()) return false;

    const RE::TESObjectCELL* current = self->GetParentCell();
    return std::ranges::none_of(FindInGame(locations), [&](const Candidate& candidate) {
        return CanGoTo(candidate, current) and std::ranges::find(g_round.left, candidate.first->id) != g_round.left.end();
    });
}

// The locations are refilled for a new round
void RefillArenaLocations()
{
    g_round.filled = false;
    g_round.left.clear();
    SKSE::log::info("[ArenaTeleport] the locations are refilled");
}

// The player is moved to a random location, and then checked for arrival
void TeleportToRandomLocation(std::mt19937& random, std::function<void(const std::string& message)> done, std::function<void()> arrived)
{
    auto* self = RE::PlayerCharacter::GetSingleton();
    if (not self)
    {
        done("Arena: the player isn't available");
        return;
    }

    const auto locations = LoadLocations();
    if (locations.empty())
    {
        done("Arena: no location with spawn points in CapturedLocations.json");
        return;
    }

    const RE::TESObjectCELL* current = self->GetParentCell();
    const std::vector<Candidate> inGame = FindInGame(locations);
    if (std::ranges::none_of(inGame, [&](const Candidate& candidate) { return CanGoTo(candidate, current); }))
    {
        done("Arena: no location to go to (the only interiors are the one you're in, or they aren't in the game)");
        return;
    }

    // The pick, out of the locations left in this round. IDs that are no longer in the file drop out of the list
    auto candidateOf = [&](const std::string& id) {
        return std::ranges::find_if(inGame, [&](const Candidate& candidate) { return candidate.first->id == id; });
    };
    std::erase_if(g_round.left, [&](const std::string& id) { return candidateOf(id) == inGame.end(); });

    const bool newRound = not g_round.filled;
    if (newRound)
    {
        g_round.filled = true;
        g_round.left.clear();
        for (const auto& candidate : inGame) g_round.left.push_back(candidate.first->id);
        SKSE::log::info("[ArenaTeleport] a new round of {} locations", g_round.left.size());
    }

    std::vector<std::size_t> pickable;  // Places in g_round.left that can be gone to now
    for (std::size_t i = 0; i < g_round.left.size(); ++i)
    {
        if (CanGoTo(*candidateOf(g_round.left[i]), current)) pickable.push_back(i);
    }
    // A new round doesn't open with the location the last one ended on
    if (newRound and pickable.size() > 1) std::erase_if(pickable, [&](std::size_t i) { return g_round.left[i] == g_round.last; });
    if (pickable.empty())
    {
        done("Arena: no locations left, use the book to return");
        return;
    }

    std::uniform_int_distribution<std::size_t> locationIndex(0, pickable.size() - 1);
    const std::size_t picked = pickable[locationIndex(random)];
    const auto& [location, cell] = *candidateOf(g_round.left[picked]);
    g_round.last = location->id;
    g_round.left.erase(g_round.left.begin() + static_cast<std::ptrdiff_t>(picked));
    SKSE::log::info("[ArenaTeleport] picked {}, {} left in this round", location->id, g_round.left.size());

    std::uniform_int_distribution<std::size_t> spawnIndex(0, location->spawns.size() - 1);
    const std::size_t spawn = spawnIndex(random);
    std::uniform_real_distribution<float> heading(0.0f, 2.0f * std::numbers::pi_v<float>);

    auto journey = std::make_shared<Journey>();
    journey->generation = ++g_journeyGeneration;
    journey->done = std::move(done);
    journey->arrived = std::move(arrived);
    journey->label = location->name.empty() ? location->id : std::format("{} {}", location->id, location->name);
    journey->interior = location->interior;
    journey->cell = cell;
    journey->position = location->spawns[spawn];
    journey->heading = location->headings[spawn].value_or(heading(random));  // The saved look angle, or a random one for a point saved without it
    journey->spawnText = std::format("spawn point {} of {}", spawn + 1, location->spawns.size());

    if (location->interior)
    {
        if (location->cellEditorId.empty())
        {
            journey->done(std::format("Arena: {} has no cell_editor_id in the file, which `resetinterior` needs", journey->label));
            return;
        }

        // The reset takes effect for a cell that isn't loaded, so it is done before the player goes in: the enemies placed in it are back when it loads
        RunArenaConsoleCommand(std::format("resetinterior {}", location->cellEditorId));
        RunArenaConsoleCommand("pcb");
    }
    else
    {
        RE::TESForm* form = LookupFormReference(location->worldspaceReference);
        journey->worldspace = form ? form->As<RE::TESWorldSpace>() : nullptr;
        if (not journey->worldspace)
        {
            journey->done(std::format("Arena: {}'s worldspace isn't in the game", journey->label));
            return;
        }
    }

    StepJourneyAfter(kPoll, journey);
}

// The player is moved to a random location, and then checked for arrival
void CancelArenaTeleport()
{
    ++g_journeyGeneration;
}
