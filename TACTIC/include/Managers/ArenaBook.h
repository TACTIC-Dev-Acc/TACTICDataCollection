#pragma once

#include <functional>

/// <summary>
/// The "Combat Randomizer" book, the one book of TACTIC.esp. Reading it from the inventory closes the book and the inventory and opens the arena's menu.
/// It is found by the plugin it comes from, so no form ID is written down here.
/// </summary>

/// <summary>
/// Starts watching for the book being read. Called once, when the game's data has loaded.
/// </summary>
/// <param name="onRead">What reading the book does. It is called with the menus closed. Returning false from isEnabled leaves it an ordinary book.</param>
/// <param name="isEnabled">Whether the arena is switched on.</param>
void RegisterArenaBook(std::function<void()> onRead, std::function<bool()> isEnabled);

/// <summary>
/// Puts the book into the player's inventory, unless one is there already. Without TACTIC.esp it only writes a warning to the log.
/// </summary>
void GiveArenaBookIfMissing();
