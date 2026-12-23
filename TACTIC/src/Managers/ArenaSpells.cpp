#include "Managers/ArenaSpells.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <thread>
#include <optional>
#include <vector>

#include <RE/Skyrim.h>
#include "Misc.h"  
#include <SKSE/SKSE.h>
#include <nlohmann/json.hpp>

#ifdef GetObject
#undef GetObject
#endif

namespace {
    constexpr const char* kSpellsPath = "Data/SKSE/Plugins/TACTIC/ArenaSpells.json";

    // The tiers of spells, in the order they are given and written to the log
    struct SpellConfig
    {
        std::vector<std::string> tiers;                                           
        std::map<std::string, std::map<std::string, std::vector<std::string>>> spells; 
        std::map<std::string, std::vector<std::string>> robes;                    
        std::vector<std::string> hoods;                                           
        std::string boots;                                                       
        std::vector<std::string> retired;                                          
        std::vector<std::pair<int, std::vector<std::string>>> jewelry;             
    };

    // Lower case
    std::string Normalize(std::string text)
    {
        for (std::size_t at = text.find("\xE2\x80\x99"); at != std::string::npos; at = text.find("\xE2\x80\x99", at + 1)) text.replace(at, 3, "'");
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // The spell the player can learn with this name
    std::optional<SpellConfig> LoadConfig()
    {
        std::ifstream file(kSpellsPath);
        if (not file.is_open())
        {
            SKSE::log::error("[ArenaSpells] {} not found", kSpellsPath);
            return std::nullopt;
        }

        try
        {
            nlohmann::json json;
            file >> json;

            SpellConfig config;
            config.tiers = json.at("tiers").get<std::vector<std::string>>();
            for (const auto& [school, elements] : json.at("spells").items())
            {
                for (const auto& [element, names] : elements.items())
                {
                    config.spells[school][element] = names.get<std::vector<std::string>>();
                    if (config.spells[school][element].size() != config.tiers.size())
                        throw std::runtime_error(std::format("{} {} needs one spell per tier ({})", school, element, config.tiers.size()));
                }
            }
            config.hoods = json.at("hoods").get<std::vector<std::string>>();
            if (config.hoods.size() != config.tiers.size()) throw std::runtime_error(std::format("hoods need one name per tier ({})", config.tiers.size()));
            config.boots = json.at("boots").get<std::string>();
            config.retired = json.value("retired", std::vector<std::string>{});
            if (json.contains("jewelry"))
            {
                for (const auto& step : json.at("jewelry"))
                    config.jewelry.emplace_back(step.at("from_level").get<int>(), step.at("items").get<std::vector<std::string>>());
                std::ranges::sort(config.jewelry, [](const auto& a, const auto& b) { return a.first < b.first; });
            }
            for (const auto& [school, names] : json.at("robes").items())
            {
                config.robes[school] = names.get<std::vector<std::string>>();
                if (config.robes[school].size() != config.tiers.size())
                    throw std::runtime_error(std::format("{} robes need one name per tier ({})", school, config.tiers.size()));
            }
            return config;
        }
        catch (const std::exception& e)
        {
            SKSE::log::error("[ArenaSpells] couldn't read {}: {}", kSpellsPath, e.what());
            return std::nullopt;
        }
    }

    const RE::BGSEquipSlot* HandSlot(bool left)
    {
        auto* defaults = RE::BGSDefaultObjectManager::GetSingleton();
        auto** slot = defaults ? defaults->GetObject<RE::BGSEquipSlot>(left ? RE::DefaultObjectID::kLeftHandEquip : RE::DefaultObjectID::kRightHandEquip) : nullptr;
        return slot ? *slot : nullptr;
    }

    // The spells that a spell tome teaches: the ones a player can learn
    const std::set<const RE::SpellItem*>& TomeSpells()
    {
        static std::set<const RE::SpellItem*> spells;
        if (spells.empty())
        {
            if (auto* handler = RE::TESDataHandler::GetSingleton())
            {
                for (auto* book : handler->GetFormArray<RE::TESObjectBOOK>())
                {
                    if (book and book->TeachesSpell() and book->GetSpell()) spells.insert(book->GetSpell());
                }
            }
        }
        return spells;
    }

    // The player's spell with this name
    RE::SpellItem* FindSpell(const std::string& name)
    {
        static std::map<std::string, RE::SpellItem*> cache;
        const std::string key = Normalize(name);
        if (const auto it = cache.find(key); it != cache.end()) return it->second;

        auto* defaults = RE::BGSDefaultObjectManager::GetSingleton();
        auto tiedToOneHand = [defaults](const RE::SpellItem* spell) {
            const RE::BGSEquipSlot* slot = spell->GetEquipSlot();
            return slot and defaults and (slot == HandSlot(false) or slot == HandSlot(true));
        };

        RE::SpellItem* best = nullptr;
        int bestScore = -1;
        if (auto* handler = RE::TESDataHandler::GetSingleton())
        {
            for (auto* spell : handler->GetFormArray<RE::SpellItem>())
            {
                if (not spell) continue;
                const char* spellName = spell->GetName();
                if (not spellName or Normalize(spellName) != key) continue;

                const int score = (TomeSpells().contains(spell) ? 8 : 0) + (tiedToOneHand(spell) ? 0 : 4) + (spell->GetSpellType() == RE::MagicSystem::SpellType::kSpell ? 2 : 0);
                if (score > bestScore)
                {
                    best = spell;
                    bestScore = score;
                }
            }
        }
        cache[key] = best;
        return best;
    }

    // Takes away every spell the player has with one of these names, whichever record it is
    void RemoveSpellsNamed(RE::PlayerCharacter* self, const std::set<std::string>& names)
    {
        auto* handler = RE::TESDataHandler::GetSingleton();
        if (not handler) return;
        for (auto* spell : handler->GetFormArray<RE::SpellItem>())
        {
            const char* spellName = spell ? spell->GetName() : nullptr;
            if (spellName and names.contains(Normalize(spellName)) and self->HasSpell(spell)) self->RemoveSpell(spell);
        }
    }

    // The robes or hood of the game with this exact name
    RE::TESObjectARMO* FindClothing(const std::string& name)
    {
        RE::TESObjectARMO* best = nullptr;
        int bestScore = -1;
        if (auto* handler = RE::TESDataHandler::GetSingleton())
        {
            const std::string key = Normalize(name);
            for (auto* armor : handler->GetFormArray<RE::TESObjectARMO>())
            {
                const char* armorName = armor ? armor->GetName() : nullptr;
                if (not armorName or Normalize(armorName) != key) continue;

                const int score = (armor->formEnchanting ? 2 : 0) + (armor->GetPlayable() ? 1 : 0);
                if (score > bestScore)
                {
                    best = armor;
                    bestScore = score;
                }
            }
        }
        return best;
    }

    // The armor record written as "Skyrim.esm|0x0006B46C"
    RE::TESObjectARMO* FindArmorRecord(const std::string& reference)
    {
        const auto separator = reference.find('|');
        auto* handler = RE::TESDataHandler::GetSingleton();
        if (not handler or separator == std::string::npos) return nullptr;
        try
        {
            const auto formId = static_cast<RE::FormID>(std::stoul(reference.substr(separator + 1), nullptr, 16));
            return handler->LookupForm<RE::TESObjectARMO>(formId, reference.substr(0, separator));
        }
        catch (const std::exception&)
        {
            return nullptr;
        }
    }

    // The tier of a school the build has: the highest "<Tier> <School>" perk it was given, the lowest tier if none
    std::size_t TierOf(const SpellConfig& config, const std::string& school, const std::set<std::string>& perks)
    {
        std::size_t tier = 0;
        for (std::size_t i = 0; i < config.tiers.size(); ++i)
        {
            if (perks.contains(std::format("{} {}", config.tiers[i], school))) tier = i;
        }
        return tier;
    }

    // The list of spells of a school and kind, or nullptr if the school or kind isn't in the JSON
    const std::vector<std::string>* FindList(const SpellConfig& config, const std::string& school, const std::string& kind)
    {
        const auto schoolIt = config.spells.find(school);
        if (schoolIt == config.spells.end()) return nullptr;

        const auto listIt = schoolIt->second.find(kind);
        return listIt == schoolIt->second.end() ? nullptr : &listIt->second;
    }

    // ---- Putting the right things into the hands ----

    constexpr auto kStepPause = std::chrono::milliseconds(500);  // Between the armor and the right hand, and between the two hands
    constexpr auto kLookPause = std::chrono::milliseconds(600);  // Before the look at what the hands hold

    // Before the first equip
    constexpr auto kOldGearPause = std::chrono::milliseconds(500);

    // Runs a task after a pause, on the main thread
    void RunAfter(std::chrono::milliseconds pause, std::function<void()> task)
    {
        std::thread([pause, task = std::move(task)]() {
            std::this_thread::sleep_for(pause);
            SKSE::GetTaskInterface()->AddTask(task);
        }).detach();
    }

    // Possible mage builds
    constexpr const char* kDualCaster = "Dual-Caster";
    constexpr const char* kSpellsword = "Spellsword";
    constexpr const char* kStaffSpell = "Staff + Spell";
    constexpr const char* kWardCaster = "Destruction + Ward";

    // The spells of one school that a hand can be given
    struct SpellLine
    {
        std::vector<std::string> names;    
        std::size_t topTier = 0;          
        RE::SpellItem* chosen = nullptr;   
    };

    // What a hand holds, and what it should hold
    struct HandGear
    {
        SpellLine rightSpell;  
        SpellLine leftSpell; 
        std::vector<std::string> tierNames;
        RE::TESBoundObject* weapon = nullptr;
        std::vector<RE::TESBoundObject*> armor;
        std::string subclass;
        unsigned generation = 0;
    };

    unsigned g_handGeneration = 0;

    // What a hand holds, as the game says it
    bool Holds(RE::PlayerCharacter* self, bool left, RE::TESForm* wanted)
    {
        if (not wanted) return true;
        return self->GetEquippedObject(left) == wanted;
    }

    // The hand the game uses for a left or right hand
    const char* HeldName(RE::PlayerCharacter* self, bool left)
    {
        RE::TESForm* held = self->GetEquippedObject(left);
        const char* name = held ? held->GetName() : nullptr;
        return name and *name ? name : "nothing";
    }

    // Equips an item into one hand
    void EquipIntoHand(RE::PlayerCharacter* self, bool left, RE::TESForm* item)
    {
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        if (not equipManager or not item) return;

        if (item->Is(RE::FormType::Spell))
        {
            auto* spell = static_cast<RE::SpellItem*>(item);
            equipManager->EquipSpell(self, spell, spell->IsTwoHanded() ? nullptr : HandSlot(left));  // A two-handed spell takes both hands by itself
        }
        else equipManager->EquipObject(self, static_cast<RE::TESBoundObject*>(item), nullptr, 1, HandSlot(left), false, false, false, true);  // Not forced, so it can be changed
    }

    // What each hand holds, by the build alone. A two-handed spell takes both hands, so nothing is asked of the left
    void WantedHands(const HandGear& job, RE::TESForm*& right, RE::TESForm*& left)
    {
        if (job.subclass == kDualCaster)
        {
            right = job.rightSpell.chosen;
            left = job.rightSpell.chosen and job.rightSpell.chosen->IsTwoHanded() ? nullptr : job.rightSpell.chosen;
        }
        else if (job.subclass == kSpellsword or job.subclass == kStaffSpell)
        {
            right = job.weapon;  // The weapon or staff is always in the right hand
            left = job.leftSpell.chosen;
        }
        else  // Destruction + Conjuration, Destruction + Ward
        {
            right = job.rightSpell.chosen;
            left = job.leftSpell.chosen;
        }
    }

    // Wear the armor
    void WearArmor(RE::PlayerCharacter* self, const std::vector<RE::TESBoundObject*>& pieces)
    {
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        if (not equipManager) return;
        for (auto* piece : pieces) equipManager->EquipObject(self, piece, nullptr, 1, nullptr, false, false, false, true); 
    }

    // The player's maximum magicka, including worn enchantments and other bonuses
    float MaximumMagicka(RE::PlayerCharacter* self)
    {
        return self->AsActorValueOwner()->GetPermanentActorValue(RE::ActorValue::kMagicka) +
               self->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kMagicka); 
    }

    // The spell of the highest tier, up to the one the perks allow
    void ChooseSpell(const HandGear& job, SpellLine& line, RE::PlayerCharacter* self)
    {
        if (line.names.empty()) return;

        const float magicka = MaximumMagicka(self);
        for (std::size_t i = line.topTier + 1; i-- > 0;)
        {
            RE::SpellItem* spell = FindSpell(line.names[i]);
            if (not spell or (spell->IsTwoHanded() and job.subclass != kDualCaster)) continue;

            const float cost = spell->CalculateMagickaCost(self);  // Of a spell that is held down (Flames), the cost of one second
            const bool affordable = cost <= magicka;
            SKSE::log::info("[ArenaSpells] {} ({}) costs {:.0f} of {:.0f} magicka{}", spell->GetName(), job.tierNames[i], cost, magicka, affordable ? "" : ": too much");
            if (not affordable) continue;

            line.chosen = spell;
            return;
        }

        SKSE::log::warn("[ArenaSpells] not enough magicka to hold any of the build's spells in one hand");
        RE::DebugNotification("Arena: not enough magicka for one of the build's spells");
    }

    // The player's combat skills, and their actor values
    void LogResult(const std::shared_ptr<HandGear>& job)
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        if (not self or job->generation != g_handGeneration) return;

        RE::TESForm* wantedRight = nullptr;
        RE::TESForm* wantedLeft = nullptr;
        WantedHands(*job, wantedRight, wantedLeft);

        if (Holds(self, false, wantedRight) and Holds(self, true, wantedLeft))
            SKSE::log::info("[ArenaSpells] {} hands: right {}, left {}", job->subclass, HeldName(self, false), HeldName(self, true));
        else
            SKSE::log::warn("[ArenaSpells] {} hands NOT as the build calls for: right {}, left {}", job->subclass, HeldName(self, false), HeldName(self, true));
    }

    // The armor first, then the right hand, then the left hand, with a pause before each; after one more, a look at what the hands hold
    void EquipHands(const std::shared_ptr<HandGear>& job)
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        if (not self or job->generation != g_handGeneration) return;

        WearArmor(self, job->armor);

        RunAfter(kStepPause, [job]() {
            auto* caster = RE::PlayerCharacter::GetSingleton();
            if (not caster or job->generation != g_handGeneration) return;
            ChooseSpell(*job, job->rightSpell, caster);
            ChooseSpell(*job, job->leftSpell, caster);

            RE::TESForm* right = nullptr;
            RE::TESForm* left = nullptr;
            WantedHands(*job, right, left);
            EquipIntoHand(caster, false, right);

            RunAfter(kStepPause, [job, left]() {
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (not player or job->generation != g_handGeneration) return;
                EquipIntoHand(player, true, left);

                RunAfter(kLookPause, [job]() { LogResult(job); });
            });
        });
    }

    // Puts a mage build's gear on, a moment from now. A line without names holds no spell
    void StartEquipping(const ArenaSpellRequest& request, SpellLine rightSpell = {}, SpellLine leftSpell = {}, std::vector<std::string> tierNames = {})
    {
        auto job = std::make_shared<HandGear>();
        job->generation = g_handGeneration;
        job->rightSpell = std::move(rightSpell);
        job->leftSpell = std::move(leftSpell);
        job->tierNames = std::move(tierNames);
        job->weapon = request.weapon;
        job->armor = request.armor;
        job->subclass = request.subclass;
        RunAfter(kOldGearPause, [job]() { EquipHands(job); });
    }
}

// The spells of a mage build are put into the player's hands, and its armor is worn
ArenaSpellResult ApplyArenaSpells(const ArenaSpellRequest& request)
{
    ArenaSpellResult result;
    auto* self = RE::PlayerCharacter::GetSingleton();
    const auto config = LoadConfig();
    if (not self) return result;
    if (not config)
    {
        ++g_handGeneration;
        if (not request.school.empty()) StartEquipping(request);
        return result;
    }
    result.ok = true;

    // The spells of earlier builds go: every spell the player has with a name of the file
    std::set<std::string> fileNames;
    for (const auto& [school, elements] : config->spells)
    {
        for (const auto& [element, names] : elements)
        {
            for (const auto& name : names) fileNames.insert(Normalize(name));
        }
    }
    for (const auto& name : config->retired) fileNames.insert(Normalize(name));
    RemoveSpellsNamed(self, fileNames);
    ++g_handGeneration;  // Whatever an earlier build was still putting in the hands stops
    if (request.school.empty()) return result;

    // A mage in clothing wears the robes of its school and a hood, of the tier its perks give (or the tier below, if the game hasn't that one), and mage boots
    ArenaSpellRequest gear = request;
    std::string clothingText;
    if (request.armorType == "Clothing")
    {
        const std::size_t perkTier = TierOf(*config, request.school, request.perks);

        auto give = [&](RE::TESObjectARMO* item, const std::string& what, const std::string& tierName) {
            ++result.wanted;
            if (not item)
            {
                ++result.missing;
                SKSE::log::warn("[ArenaSpells] no {} found in the game", what);
                clothingText += std::format("{}no {} found", clothingText.empty() ? "" : ", ", what);
                return;
            }
            self->AddObjectToContainer(item, nullptr, 1, nullptr);
            gear.armor.push_back(item);
            clothingText += std::format("{}{}{}", clothingText.empty() ? "" : ", ", item->GetName(), tierName.empty() ? "" : std::format(" ({})", tierName));
        };

        auto giveTiered = [&](const std::vector<std::string>& names, const std::string& what) {
            for (std::size_t i = perkTier + 1; i-- > 0;)
            {
                if (RE::TESObjectARMO* item = FindClothing(names[i]))
                {
                    give(item, what, config->tiers[i]);
                    return;
                }
                SKSE::log::warn("[ArenaSpells] '{}' isn't in the game", names[i]);
            }
            give(nullptr, what, {});
        };

        if (const auto it = config->robes.find(request.school); it != config->robes.end()) giveTiered(it->second, std::format("{} robes", request.school));
        else give(nullptr, std::format("{} robes", request.school), {});
        giveTiered(config->hoods, "hood");
        give(FindArmorRecord(config->boots), "mage boots", {});
    }

    // A ring and a necklace of magicka for every mage, the best its level allows. They go on with the armor, so the spell to hold is chosen with their magicka
    const std::vector<std::string>* jewelry = nullptr;
    for (const auto& [fromLevel, items] : config->jewelry)
    {
        if (request.level >= fromLevel) jewelry = &items;
    }
    if (jewelry)
    {
        for (const auto& name : *jewelry)
        {
            ++result.wanted;
            RE::TESObjectARMO* item = FindClothing(name);
            if (not item)
            {
                ++result.missing;
                SKSE::log::warn("[ArenaSpells] '{}' isn't in the game", name);
                continue;
            }
            self->AddObjectToContainer(item, nullptr, 1, nullptr);
            gear.armor.push_back(item);
            clothingText += std::format("{}{}", clothingText.empty() ? "" : ", ", item->GetName());
        }
    }

    // Teaches the spells of one list, from the lowest tier up to the one the perks allow, and says which they are
    auto teach = [&](const std::string& school, const std::string& kind) -> SpellLine {
        const std::vector<std::string>* list = FindList(*config, school, kind);
        if (not list)
        {
            ++result.wanted;
            ++result.missing;
            SKSE::log::warn("[ArenaSpells] {} has no '{}' spells in {}", school, kind, kSpellsPath);
            return {};
        }

        const std::size_t topTier = std::min(TierOf(*config, school, request.perks), list->size() - 1);
        std::string taught;
        for (std::size_t i = 0; i <= topTier; ++i)
        {
            RE::SpellItem* spell = FindSpell((*list)[i]);
            if (spell and std::ranges::find(result.learned, spell) != result.learned.end()) continue;  // Two tiers can name one spell

            ++result.wanted;
            if (not spell)
            {
                ++result.missing;
                SKSE::log::warn("[ArenaSpells] '{}' isn't in the game", (*list)[i]);
                continue;
            }
            self->AddSpell(spell);
            result.learned.push_back(spell);
            taught += std::format("{}{}", taught.empty() ? "" : ", ", spell->GetName());
        }
        result.summary += std::format("{}{} to {}: {}", result.summary.empty() ? "" : " | ", school, config->tiers[topTier], taught);
        return {*list, topTier, nullptr};
    };

    // The spells of each hand. Which one is held in the end depends on the player's magicka once the armor is on, so it is chosen then, and logged
    SpellLine rightSpell;
    SpellLine leftSpell;
    const std::string schoolKind = request.school == "Destruction" ? request.element : std::string("Summon");
    if (request.subclass == kDualCaster) rightSpell = teach(request.school, schoolKind);
    else if (request.subclass == kSpellsword or request.subclass == kStaffSpell) leftSpell = teach(request.school, schoolKind);
    else if (request.subclass == kWardCaster)
    {
        rightSpell = teach(request.school, schoolKind);
        leftSpell = teach("Restoration", "Ward");  // Held, to be switched away from when no enemy casts
    }
    else
    {
        rightSpell = teach("Destruction", request.element);
        leftSpell = teach("Conjuration", "Summon");
    }
    StartEquipping(gear, std::move(rightSpell), std::move(leftSpell), config->tiers);

    // The healing spells, which every mage knows but doesn't hold
    teach("Restoration", "Healing");

    // Wards and armor spells, known in the same way and never held. A spellsword, who fights with a weapon, has neither
    if (request.subclass != kSpellsword)
    {
        if (request.subclass != kWardCaster) teach("Restoration", "Ward");  // Already taught, and held, for this one
        teach("Alteration", "Armor");
    }
    if (not clothingText.empty()) result.summary += std::format("{}{}", result.summary.empty() ? "" : ", ", clothingText);
    return result;
}

void CancelArenaEquipping()
{
    ++g_handGeneration;
}
