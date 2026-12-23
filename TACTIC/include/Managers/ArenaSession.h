#pragma once

#include <functional>

/// <summary>
/// A visit to the arena that the player can come back from. Starting one first makes a save of the game as it is, under its own name, and only when that save is on disk
/// is anything changed. Once the player has arrived at a location, the game is saved again (see SaveArenaCheckpoint). "Return" loads the first save, which puts everything back: position, level, skills, perks, inventory and the world. (The combat data already written to the
/// CSV file isn't part of a save, so it stays.) Which save to return to is stored in SKSE's co-save of every save made during the visit, so a visit survives saving,
/// quitting and loading; the save to return to was made before the visit, so loading it ends the visit.
/// </summary>

/// <summary>
/// Registers the co-save callbacks. Called once, when the plugin is loaded.
/// </summary>
void RegisterArenaSessionStorage();

/// <summary>
/// Shows the arena's message box: "Start" and "Cancel", or during a visit "Next", "Return" and "Cancel". Once every location has been picked (see ArenaLocationsUsedUp), a visit's box has only
/// "Return". Every "Return" refills the list and tries to upload the collected data. While data is being collected from a fight (see
/// IsDataBeingCollected) it says "Still in combat" instead, with only "Cancel", or during a visit "Return" and "Cancel".
/// </summary>
/// <param name="makeBuild">What "Start" (once the save is made) and "Next" do.</param>
void ShowArenaMenu(std::function<void()> makeBuild);

/// <summary>
/// True from the moment the save made by "Start" is on disk until "Return" loads it, saves made in between included. Recorded in the combat data.
/// </summary>
bool IsArenaVisitOn();

/// <summary>
/// Saves the game a moment from now, if a visit is on, so that dying brings the player back to the build and place they were just given, not to an earlier one.
/// There is one such save, "TACTIC_ArenaCheckpoint", written over each time. Nothing is saved if a save is loaded in the meantime or the player has died.
/// </summary>
void SaveArenaCheckpoint();

/// <summary>
/// Stops a start that is still waiting for its save, and a checkpoint that hasn't been made yet. Called when a save is loaded or a new game starts.
/// </summary>
void CancelArenaStart();
