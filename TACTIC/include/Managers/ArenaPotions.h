#pragma once

#include <random>
#include <string>

struct ArenaPotionResult
{
    bool ok = false;      // False if ArenaPotions.json couldn't be read
    int missing = 0;      // Kinds of potion the build should have that the game couldn't give
    std::string summary;  // "Health: Potion of Healing x31 (High), Stamina: Potion of Minor Stamina x7 (Low) | removed 12 earlier restoratives"
};

/// <summary>
/// Gives the player a build's potions, from ArenaPotions.json (read on every call). Everything the player carries that restores health, magicka or stamina is removed
/// first (food too), so potions never pile up from one build to the next. Then, for each of the three types the build's class or subclass gets, a strength the level
/// bucket allows and a quantity are rolled.
/// </summary>
/// <param name="bucket">The level bucket of the build ("very low" ... "very high").</param>
/// <param name="className">The build's class ("Warrior", "Mage", "Archer").</param>
/// <param name="subclassName">The build's subclass ("Spellsword", "Dual-Caster", ...).</param>
/// <param name="random">The arena's random generator.</param>
ArenaPotionResult RandomizeArenaPotions(const std::string& bucket, const std::string& className, const std::string& subclassName, std::mt19937& random);
