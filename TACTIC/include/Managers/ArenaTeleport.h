#pragma once

#include <functional>
#include <random>
#include <string>

#include <RE/Skyrim.h>

/// <summary>
/// Runs a console command exactly as if it had been typed. `command` includes any "player." prefix.
/// </summary>
/// <returns>False if the game couldn't create the script that runs it.</returns>
bool RunArenaConsoleCommand(const std::string& command);

/// <summary>
/// Sends the player to a random spawn point of a random location of CapturedLocations.json (read on every call), other than the cell the player is in.
/// No location comes again until all have been picked: a pick takes its location off a list held in memory. A used up list is not filled again by itself, only by
/// RefillArenaLocations. (A location added to CapturedLocations.json joins at the next filling.) The list starts over when the game is closed.
/// An interior is reset first, so that the enemies placed in it are back: `resetinterior` and `pcb` are run while the player is somewhere else, and the player is
/// only moved a moment later (the cell must not be loaded, nor in the game's cell buffer, for the reset to take). The player is then moved once, straight to the
/// spawn point, facing the direction saved with it (a random one if it has none), the game loading the cell on the way.
/// </summary>
/// <param name="random">The arena's random generator.</param>
/// <param name="done">Called with a message when the player has arrived, or when it couldn't be done. Not called if a newer call has taken over.</param>
/// <param name="arrived">Called as well, only when the player has arrived.</param>
void TeleportToRandomLocation(std::mt19937& random, std::function<void(const std::string& message)> done, std::function<void()> arrived = {});

/// <summary>
/// True when there is no location left on the list that the player can be sent to now. False before the first pick.
/// </summary>
bool ArenaLocationsUsedUp();

/// <summary>
/// Makes the next move start from the full list of locations again.
/// </summary>
void RefillArenaLocations();

/// <summary>
/// Stops a move that is still on. Called when a save is loaded or a new game starts.
/// </summary>
void CancelArenaTeleport();
