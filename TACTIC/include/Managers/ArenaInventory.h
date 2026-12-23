#pragma once

#include <random>
#include <string>
#include <utility>
#include <vector>

#include <RE/Skyrim.h>

/// <summary>
/// What a build's equipment depends on: the level bucket its gear is picked from, its armor type, and the weapon slots it was given with what was chosen for each.
/// </summary>
struct ArenaInventoryRequest
{
    std::string bucket;  // "very low", "low", "medium", "high" or "very high": the level bucket of the build
    std::string armor;   // "Heavy Armor", "Light Armor" or "Clothing" (no armor is given for clothing yet)
    std::vector<std::pair<std::string, std::string>> slots;  // {"Right hand", "Sword"}, {"Off hand", "Shield"}, {"Weapon", "Bow"}, {"Melee fallback", "Mace"}, ...
    std::string staffElement;  // "Fire", "Frost" or "Shock": the element of the staff, for a slot whose choice is "Staff"
    bool leaveUnequipped = false;  // The items are only added: the caller puts them on later (a mage build, whose hands and armor are equipped in steps)
    int level = 1;                 // The build's character level: decides the health jewelry
    bool healthJewelry = false;    // A ring and a necklace of health, for the builds that get none of magicka (every build but a mage's)
};

struct ArenaInventoryResult
{
    bool ok = false;      // False if ArenaItems.json couldn't be read
    int wanted = 0;       // Items the build should hold
    int missing = 0;      // Of those, the ones that couldn't be found in the game or that the game didn't give
    std::string summary;  // "Iron armor, Steel Sword + Iron Shield, ..."
    RE::TESBoundObject* mainWeapon = nullptr;  // The one-handed weapon put in the right hand, if any
    RE::TESBoundObject* shield = nullptr;      // The shield put on, if any
    std::vector<RE::TESBoundObject*> armor;    // The armor pieces to be worn (the shield is not one of them)
};

/// <summary>
/// Gives the player a random loadout for a build, from ArenaItems.json (read on every call): every weapon, armor piece and arrow the player carries is removed,
/// a matched armor set of the build's armor type is added and worn, and the weapons of its slots are added and put in the hands. The armor set comes from the build's level
/// bucket (one of that bucket at random; the nearest bucket if nothing in it fits), and its "weapons" decide the weapon material. A weapon those materials haven't
/// comes from any material of the set's bucket; without an armor set, from the build's bucket. Slots named "... fallback" are carried, not equipped, and so is the shield of a build whose main weapon is a bow.
/// A "Staff" choice is a staff of the request's element, as strong as the level bucket says, held in the right hand.
/// Slots whose choice is not an item (spells, summons) are left alone.
/// </summary>
/// A build with healthJewelry also gets a ring and a necklace of health, the best its level allows ("health_jewelry" of the file).
/// Each weapon (not a staff) and each piece of armor with an armor rating (so no clothing and no jewelry) is tempered with the chance of "tempering" in the file,
/// as well as the level bucket says.
/// <param name="request">The build's bucket, armor type and weapon slots.</param>
/// <param name="random">The arena's random generator.</param>
ArenaInventoryResult RandomizeArenaInventory(const ArenaInventoryRequest& request, std::mt19937& random);
