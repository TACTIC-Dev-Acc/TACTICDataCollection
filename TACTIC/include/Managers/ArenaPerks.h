#pragma once

#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <RE/Skyrim.h>

/// <summary>
/// The 11 combat skills the data records, by the names the arena's JSON files use ("One-Handed", "Heavy Armor", ...).
/// </summary>
const std::map<std::string, RE::ActorValue>& ArenaCombatSkills();

/// <summary>
/// What every build gets so that locked doors and chests don't slow a dungeon down, whatever its level and class: Lockpicking 100, every perk of the Lockpicking tree
/// (they cost no perk points) and at least 100 lockpicks.
/// </summary>
/// <returns>What the game says the player has afterwards, for the log.</returns>
std::string GrantArenaLockpicking(RE::PlayerCharacter* self);

/// <summary>
/// What a build's perks depend on: its subclass and every weapon, spell and shield it was given.
/// </summary>
struct ArenaPerkBuild
{
    std::string subclass;
    std::vector<std::string> choices;
};

struct ArenaPerkResult
{
    int points = 0;         // Perk points the build had
    int spent = 0;          // Ranks chosen
    int leftoverSpent = 0;  // Of those, the ones the leftover points bought on the leftover skill
    int planned = 0;        // Perks (any rank) the plan gave the player
    int applied = 0;        // Of those, the ones the game reports the player now has
    std::string summary;    // "Armsman 4, Fighting Stance 1, ..."
    std::set<std::string> perks;  // The names of the perks chosen (any rank), for the spells' tier
};

/// <summary>
/// Chooses the build's perks from ArenaPerks.json (read on every call) and the game's own perk trees, removes every perk of the 11 combat skills from the player,
/// and gives the player the chosen ones.
/// The game doesn't always apply perk changes at once, so the player's perks are compared with the choice once per frame and corrected until they have matched
/// for a few frames: `done` is called then, a short while after this returns.
/// </summary>
/// <param name="points">Perk points to spend.</param>
/// <param name="activeSkills">The skills the build takes perks from, with their share, largest first.</param>
/// <param name="leftoverSkills">Where the points left after that go, with their weights. Empty means the default of ArenaPerks.json.</param>
/// <param name="skillLevels">The skill levels the build was given.</param>
/// <param name="build">The subclass and weapon choices.</param>
/// <param name="random">The arena's random generator.</param>
/// <param name="done">Called with what was done, or nothing if the files or the player couldn't be read. Not called if a newer call has taken over.</param>
void ApplyArenaPerks(int points, const std::vector<std::pair<std::string, double>>& activeSkills,
                     const std::vector<std::pair<std::string, double>>& leftoverSkills, const std::map<std::string, int>& skillLevels,
                     const ArenaPerkBuild& build, std::mt19937& random, std::function<void(const std::optional<ArenaPerkResult>&)> done);
