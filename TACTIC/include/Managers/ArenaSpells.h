#pragma once

#include <set>
#include <string>
#include <vector>

#include <RE/Skyrim.h>

/// <summary>
/// What a mage build's spells depend on: the school it is built around, the element it rolled (for Destruction), its subclass, and the perks it was given.
/// </summary>
struct ArenaSpellRequest
{
    std::string school;    // "Destruction" or "Conjuration" (a Summoner) for a mage build. Empty for any other build: its spells are only removed
    std::string element;   // "Fire", "Frost" or "Shock": the Destruction spells of a Destruction mage, or of the right hand of "Destruction + Conjuration"
    std::string subclass;  // "Dual-Caster", "Spellsword", "Staff + Spell", "Destruction + Conjuration" or "Destruction + Ward": what goes in which hand
    std::set<std::string> perks;  // The names of the perks the build has ("Adept Destruction", "Novice Restoration", ...)
    RE::TESBoundObject* weapon = nullptr;  // The one-handed weapon or the staff held in the right hand
    std::vector<RE::TESBoundObject*> armor;  // The armor of a mage build, put on between the two hands
    std::string armorType;  // "Clothing" gets the robes of the school
    int level = 1;          // The build's character level: decides the magicka jewelry
};

struct ArenaSpellResult
{
    bool ok = false;      // False if ArenaSpells.json couldn't be read
    int wanted = 0;       // Spells the build should have
    int missing = 0;      // Of those, the ones that couldn't be found in the game
    std::string summary;  // "Fireball (Adept) in both hands, Close Wounds (Adept)"
    std::vector<RE::SpellItem*> learned;        // Every spell the build was taught
};

/// <summary>
/// Gives a mage build its spells, from ArenaSpells.json (read on every call). The spells of every earlier build are removed first, so a build never keeps them.
/// How good the spells are depends on the perks: the highest of Novice, Apprentice, Adept, Expert and Master of a school the build has (Novice if none). The build
/// learns the spell of that tier and of every tier below: of its Destruction element, of the Conjuration summons, or both, and the healing spells (by the
/// Restoration perks).
/// Dual-casters (Destruction only) hold one spell in both hands. Spellswords and "Staff + Spell" hold their school's spell in the left (the weapon or staff is always in the right).
/// "Destruction + Conjuration" holds a Destruction spell in the right hand and a summon in the left; "Destruction + Ward" a Destruction spell and a ward (Restoration).
/// The spell held is that of the highest tier whose cost (with the player's skill, perks and robes) fits in the player's full magicka; if none does, that hand stays
/// empty. A two-handed spell (Fire Storm, Blizzard, Lightning Storm) is only held by a dual-caster. The healing spells are never held.
/// A mage in Clothing also gets the enchanted robes of its school and an enchanted mage hood, whose tiers follow the same perk rule, and plain mage boots; they are
/// put on where the armor would be.
/// Every mage build, a spellsword too, also gets a ring and a necklace of magicka: the best the build's level allows ("jewelry" of the file). They are put on with
/// the armor, before the spell to hold is chosen, so their magicka counts.
/// A mage build's gear is not worn yet when this is called. It is put on a moment after the old gear has gone, with a pause before each step: the armor, then the right
/// hand, then the left hand. What the hands ended up holding is written to the log. This happens even if the spells or ArenaSpells.json can't be found.
/// </summary>
/// <param name="request">The school, element, subclass and perks of the build.</param>
ArenaSpellResult ApplyArenaSpells(const ArenaSpellRequest& request);

/// <summary>
/// Stops the equip sequence of a build that is still on. Called when a save is loaded or a new game starts.
/// </summary>
void CancelArenaEquipping();
