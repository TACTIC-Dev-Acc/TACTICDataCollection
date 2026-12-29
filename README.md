# TACTIC Data Collection
Data collection stage for the Skyrim mod TACTIC, which is currently being developed as my master thesis. **TACTIC**, or **Training Adaptive Combatants Through Imitation &amp; Continual-learning**, revolves around using imitation learning and player-specific continual learning to create human-like, adaptive combat behavior for NPCs in Skyrim.

The source code is provided for legal and clarity reasons.

An example of the data the mod collects can be found [Here](https://github.com/TACTIC-Dev-Acc/TACTICDataCollection/blob/main/CSVExample.csv)

Before installing, please read and complete the [consent form](https://docs.google.com/forms/d/e/1FAIpQLSfIXJZ9i0_HJpwZkGCRZ1VqVwmx8pai9sPvkbajo4hylVi5tw/viewform). If you do not consent, please do not install the mod.

# How to Install the Mod
1. Make sure you have **Skyrim Special Edition** or **Skyrim Anniversary Edition** **1.7.104.0** (this might work with older versions, but it has not been tested yet):
   1. Go into your main Skyrim directory (e.g. SteamLibrary\steamapps\common\Skyrim Special Edition)
   2. Right-click on **SkyrimSE.exe** and click on **Properties**
   3. Go into **Details** and check **File Version**
2. **ESSENTIAL MODS:**
   1. **WON'T RUN WITHOUT:**
      1. [SKSE](https://www.nexusmods.com/skyrimspecialedition/mods/30379?tab=files): Make sure you download the one that is compatible with your Skyrim version
      2. [Address Library](https://www.nexusmods.com/skyrimspecialedition/mods/32444?tab=files): Make sure you download the one that is compatible with your Skyrim version
   2. **WILL MESS UP DATA COLLECTION WITHOUT:**
      1. [Fnar Combat - Draugr Don't Shout](https://www.nexusmods.com/skyrimspecialedition/mods/88535?tab=files)
      2. [Disable Kill Cam And Kill Moves](https://www.nexusmods.com/skyrimspecialedition/mods/111190?tab=files)
      3. [No Racial Abilities (No Racial Powers)](https://www.nexusmods.com/skyrimspecialedition/mods/135411?tab=files)
   3. **RECOMMENDED:**
      1. [Sleep to Level Up](https://www.nexusmods.com/skyrimspecialedition/mods/32357?tab=files): If you decide not to use this, please **DO NOT** level-up during combat, since it creates unrealistic combat scenarios for NPCs.
3. Go to [Releases](https://github.com/TACTIC-Dev-Acc/TACTICDataCollection/releases/tag/TACTIC-Data-Collection-V1) and download **TACTIC.zip**.
4. Open your Mod Manager (e.g. [Vortex](https://www.nexusmods.com/vortex)), click on **Install from File** and select **TACTIC.zip**

# Notes:
1. Shouts and transformations (werewolf/vampire):
   1. **Disabled**, since they provide abilities that regular NPCs can't use.
   2. Pressing **F10** enables them for 10 seconds, but data collection gets paused. Please use them **ONLY WHEN NECESSARY.**
   3. You can change the F10 keybind or the 10-second duration by modifying the relevant keys in **TACTIC\SKSE\Plugins\TACTIC\TacticSettings.json** in the mod's folder.
2. Scrolls:
   1. **Disabled**, since they introduced a few bugs that were too complex to fix.
   2. You can enable them by modifying the relevant key in **TACTIC\SKSE\Plugins\TACTIC\TacticSettings.json** in the mod's folder, in which case please **DO NOT** use them in combat.
3. Paralysis effects are disabled (apart from quest-specific moments).
4. **PLEASE DO NOT USE CHEATS OR MODS THAT AFFECT COMBAT** (e.g. God Mode, or mods that add new abilities, such as dodges).
5. **PLEASE USE FIRST-PERSON**
6. Data uploading:
   1. Data is uploaded to a server automatically every 30 minutes or the first time a save file is loaded during a session. An internet connection is therefore required.
   2. You can delete the values in **TACTIC\SKSE\Plugins\TACTIC\UploadSettings.json** to prevent automatic uploads.
   3. In that case, please send your **CombatData.csv** file located in your **Skyrim Special Edition\Data\SKSE\Plugins\TACTIC** directory to **TACTICDataCollection@outlook.com** and **delete it immediately after** so that duplicate combats are never sent.

# Combat Randomizer (Recommended Use)
**This is the recommended usage for this mod**.
1. Start a new game.
2. Once your hands are unbound at Helgen, you receive a book called **Combat Randomizer**. Reading it will allow you to play through randomized combats. You need **TACTIC.esp** enabled in your Mod Manager to get it. 
3. Read the book and choose **Start**. Your game is saved first.
4. Your character gets a random level, skills, perks, gear and potions, and is sent to a random combat location. The weapons, armor, arrows, restorative potions and food you carried are removed.
5. Read the book again to move on to the **Next** build and location, or to **Return**.
6. Helpful Information:
   1. Archers and Mages always get a dagger to fall back to.
   2. Mages always have access to Wards and Alteration Armor spells
   3. Staff Mages always get filled Black Soul Gems
   4. You always get Cure Disease Potions
   5. You always get 100 Lockpicks and your Lockpicking level is set to 100
   6. You always have access to at least one Healing spell

**Always Return before you continue your own game.** Return loads the save made when you pressed **Start**, so everything since then is lost, but your collected combat data is kept.

**Recommended difficulty is either Adept or Expert**. If a dungeon is too easy or too hard, you are free to change the difficulty or read the book and move on to the next randomized location. 

**Make sure that the plugin (TACTIC.esp) is enabled in your Mod Manager.**

# Bug or Crash Reporting
1. Locate the **TACTIC.log** file located in **Documents\My Games\Skyrim Special Edition\SKSE** immediately after a crash if you believe it was caused by this mod. If you use [Crash Logger SSE AE VR - PDB support](https://www.nexusmods.com/skyrimspecialedition/mods/59818?tab=description) please also locate the latest crash report
2. Create an issue, explain the crash or bug and post your **TACTIC.log** and crash report
