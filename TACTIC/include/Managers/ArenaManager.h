#pragma once

#include <cstdint>
#include <optional>

/// <summary>
/// The combat arena. Everything it does is driven by reading the "Combat Randomizer" book (see ArenaBook). A build randomises the player's:
///   - a character level, picked from one of the level buckets of the data (very low ... very high) first and then within it, so every bucket is equally common
///   - a class, subclass and armor type, from ArenaClasses.json
///   - the 11 combat skills, from a skill budget that grows with the level and is shared out according to the subclass
///   - health, magicka and stamina, from the level-ups the class would have spent
///   - a weapon, spell or element for each slot of the subclass
///   - perks (see ArenaPerks), from the level's perk points, with the points nothing else wants going to Restoration
///   - health, magicka and stamina potions (see ArenaPotions), in place of every restorative the player carried
/// Every build also gets Lockpicking 100, every lockpicking perk and 100 lockpicks (see GrantArenaLockpicking).
/// Unless "arena_teleport" is false, the player is then sent to a random spawn point of a random location of CapturedLocations.json (see ArenaTeleport),
/// the cell reset first if it is an interior.
/// Reading the book shows the arena's message box (see ArenaSession): start a visit that can be returned from, make the next build, or return. A build is only made from there.
/// Off unless "arena_enabled" is true in TacticSettings.json.
/// </summary>
void RegisterArena();

/// <summary>
/// Gives the player the arena's book if it is missing and the arena is on. Called whenever the mod is set up for a save, which it only is once it is active.
/// </summary>
void GiveArenaBook();

/// <summary>
/// Stops a start that is waiting for its save, a build that is still being equipped, and a move that is on its way. Called when a save is loaded or a new game starts.
/// </summary>
void CancelArenaWork();

/// <summary>
/// Applies the arena settings. Every call starts again from the defaults (off, levels 1 to 80), so a key removed from the settings file stops applying.
/// ArenaClasses.json is read for every build, not here.
/// </summary>
/// <param name="enabled">The "arena_enabled" setting.</param>
/// <param name="minLevel">Lowest level a build can have ("arena_min_level"). Level buckets are cut to fit.</param>
/// <param name="maxLevel">Highest level a build can have ("arena_max_level").</param>
/// <param name="teleport">Whether making a build also sends the player to a random location ("arena_teleport", default true).</param>
void ConfigureArena(std::optional<bool> enabled, std::optional<int> minLevel, std::optional<int> maxLevel,
                    std::optional<bool> teleport);
