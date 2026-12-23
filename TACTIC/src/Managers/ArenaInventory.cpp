#include "Managers/ArenaInventory.h"

#include <algorithm>
#include <cstring>
#include <array>
#include <cctype>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>

#include <RE/Skyrim.h>
#include "Misc.h"
#include <SKSE/SKSE.h>
#include <nlohmann/json.hpp>

#ifdef GetObject
#undef GetObject
#endif

namespace 
{
    constexpr const char* kItemsPath = "Data/SKSE/Plugins/TACTIC/ArenaItems.json";

    // Filled black soul gem id
    constexpr RE::FormID kFilledBlackSoulGem = 0x0002E504;

    // Iron dagger id. Used to empty hands
    constexpr RE::FormID kIronDagger = 0x0001397E;

    // The size of the game's extra data list
    constexpr std::size_t kExtraDataListSize = 0x20;

    // A new extra data list in the game's own memory, as large as the game's object. The inventory takes it over
    RE::ExtraDataList* NewExtraDataList()
    {
        void* memory = RE::malloc(kExtraDataListSize);
        if (not memory) return nullptr;
        std::memset(memory, 0, kExtraDataListSize);
        return ::new (memory) RE::ExtraDataList();
    }

    // Player level buckets, lowest first (the names of ArenaClasses.json)
    constexpr std::array<const char*, 5> kBuckets = {"very low", "low", "medium", "high", "very high"};

    // The weapon types a slot's choice can name
    const std::set<std::string> kWeaponTypes = {"Dagger", "Sword", "War Axe", "Mace", "Greatsword", "Battleaxe", "Warhammer", "Bow"};
    const std::set<std::string> kOneHandedTypes = {"Dagger", "Sword", "War Axe", "Mace"};

    // Each piece lists the names it can be
    struct ArmorSet { std::string name; std::vector<std::string> cuirass, helmet, gauntlets, boots, shield, weapons; };

    // A JSON string or array of strings as a list of names
    std::vector<std::string> NameList(const nlohmann::json& set, const char* key)
    {
        if (not set.contains(key)) return {};
        if (set[key].is_string()) return {set[key].get<std::string>()};
        return set[key].get<std::vector<std::string>>();
    }
    // List of items of a material
    struct Material { std::string name; std::map<std::string, std::string> items; };

    // Arrow count bucket
    struct AmmoBucket { std::string name; int min; int max; };

    // The data of ArenaItems.json
    struct ItemConfig
    {
        std::map<std::string, std::map<std::string, std::vector<ArmorSet>>> armor;
        std::map<std::string, std::vector<Material>> weapons;
        std::vector<AmmoBucket> ammoBuckets;
        std::map<std::string, std::vector<double>> ammoWeights;
        std::string fallbackAmmo;
        int staffSoulGems = 0; 
        std::map<std::string, std::vector<std::string>> staves;
        std::map<std::string, int> staffStrength;             
        std::vector<std::pair<int, std::vector<std::string>>> healthJewelry;  
        double temperChance = 0.0;                              
        std::map<std::string, float> temperValue;                
    };

    // Lower case, with the typographic apostrophe turned into a plain one
    std::string Normalize(std::string text)
    {
        for (std::size_t at = text.find("\xE2\x80\x99"); at != std::string::npos; at = text.find("\xE2\x80\x99", at + 1)) text.replace(at, 3, "'");
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // Reads ArenaItems.json into a structure
    std::optional<ItemConfig> LoadConfig()
    {
        std::ifstream file(kItemsPath);
        if (not file.is_open())
        {
            SKSE::log::error("[ArenaInventory] {} not found", kItemsPath);
            return std::nullopt;
        }

        try
        {
            nlohmann::json json;
            file >> json;

            ItemConfig config;
            config.fallbackAmmo = json.value("fallback_ammo", "");
            config.staffSoulGems = json.value("staff_soul_gems", 0);
            for (const auto& [element, names] : json.at("staves").items()) config.staves[element] = names.get<std::vector<std::string>>();
            if (json.contains("health_jewelry"))
            {
                for (const auto& step : json.at("health_jewelry"))
                    config.healthJewelry.emplace_back(step.at("from_level").get<int>(), step.at("items").get<std::vector<std::string>>());
                std::ranges::sort(config.healthJewelry, [](const auto& a, const auto& b) { return a.first < b.first; });
            }
            if (json.contains("tempering"))
            {
                const auto& tempering = json.at("tempering");
                config.temperChance = tempering.at("chance").get<double>();
                for (const auto& [bucket, value] : tempering.at("value_by_bucket").items()) config.temperValue[bucket] = value.get<float>();
            }
            for (const auto& [bucket, strength] : json.at("staff_strength_by_bucket").items()) config.staffStrength[bucket] = strength.get<int>();
            for (const auto& bucket : json.at("ammo_buckets"))
            {
                config.ammoBuckets.push_back({bucket.at("name").get<std::string>(), bucket.at("min").get<int>(), bucket.at("max").get<int>()});
                if (config.ammoBuckets.back().min > config.ammoBuckets.back().max) throw std::runtime_error(std::format("ammo bucket '{}': min is above max", config.ammoBuckets.back().name));
            }
            if (config.ammoBuckets.empty()) throw std::runtime_error("no ammo_buckets");
            for (const char* levelBucket : kBuckets)
            {
                const auto& weights = json.at("ammo_weights_by_bucket").at(levelBucket);
                double total = 0.0;
                for (const auto& ammo : config.ammoBuckets)
                {
                    const double weight = weights.value(ammo.name, 0.0);
                    if (weight < 0.0) throw std::runtime_error(std::format("'{}': the weight of '{}' is below 0", levelBucket, ammo.name));
                    config.ammoWeights[levelBucket].push_back(weight);
                    total += weight;
                }
                if (total <= 0.0) throw std::runtime_error(std::format("no ammo bucket has a weight above 0 for the level bucket '{}'", levelBucket));
            }

            for (const auto& [type, buckets] : json.at("armor").items())
            {
                for (const auto& [bucket, sets] : buckets.items())
                {
                    for (const auto& set : sets)
                    {
                        config.armor[type][bucket].push_back({set.at("name").get<std::string>(), NameList(set, "cuirass"), NameList(set, "helmet"),
                                                              NameList(set, "gauntlets"), NameList(set, "boots"), NameList(set, "shield"),
                                                              NameList(set, "weapons")});
                    }
                }
            }
            for (const auto& [bucket, materials] : json.at("weapons").items())
            {
                for (const auto& material : materials)
                {
                    Material entry{material.at("material").get<std::string>(), {}};
                    for (const auto& [type, name] : material.at("items").items()) entry.items[type] = name.get<std::string>();
                    config.weapons[bucket].push_back(std::move(entry));
                }
            }
            return config;
        }
        catch (const std::exception& e)
        {
            SKSE::log::error("[ArenaInventory] couldn't read {}: {}", kItemsPath, e.what());
            return std::nullopt;
        }
    }

    // ---- Finding items in the game by name ----

    // Whether the item is enchanted
    template <class T>
    bool IsEnchanted(const T* form)
    {
        if constexpr (requires { form->formEnchanting; }) return form->formEnchanting != nullptr;
        else return false;
    }

    // The item of the game with this exact name
    template <class T>
    T* FindByName(const std::string& name)
    {
        static std::map<std::string, T*> cache;
        const std::string key = Normalize(name);
        if (const auto it = cache.find(key); it != cache.end()) return it->second;

        T* best = nullptr;
        int bestScore = -1;
        if (auto* handler = RE::TESDataHandler::GetSingleton())
        {
            for (auto* form : handler->GetFormArray<T>())
            {
                if (not form) continue;
                const char* formName = form->GetName();
                if (not formName or Normalize(formName) != key) continue;

                const int score = (IsEnchanted(form) ? 0 : 2) + (form->GetPlayable() ? 1 : 0);
                if (score > bestScore)
                {
                    best = form;
                    bestScore = score;
                }
            }
        }
        cache[key] = best;
        return best;
    }

    // The staff with this name
    RE::TESObjectWEAP* FindStaff(const std::string& name)
    {
        RE::TESObjectWEAP* best = nullptr;
        int bestScore = -1;
        if (auto* handler = RE::TESDataHandler::GetSingleton())
        {
            const std::string key = Normalize(name);
            for (auto* weapon : handler->GetFormArray<RE::TESObjectWEAP>())
            {
                const char* weaponName = weapon ? weapon->GetName() : nullptr;
                if (not weaponName or Normalize(weaponName) != key) continue;

                const int score = (weapon->GetFormID() < 0x01000000 ? 2 : 0) + (weapon->GetPlayable() ? 1 : 0);  // A form ID of load order 00 is Skyrim.esm's
                if (score > bestScore)
                {
                    best = weapon;
                    bestScore = score;
                }
            }
        }
        return best;
    }

    // ---- Picking ----

    // The bucket the build is in, then the one below, the one above, two below, and so on
    std::vector<std::string> BucketSearchOrder(const std::string& bucket)
    {
        int index = 0;
        for (std::size_t i = 0; i < kBuckets.size(); ++i)
        {
            if (bucket == kBuckets[i]) index = static_cast<int>(i);
        }

        std::vector<std::string> order{kBuckets[index]};
        for (int distance = 1; distance < static_cast<int>(kBuckets.size()); ++distance)
        {
            if (index - distance >= 0) order.emplace_back(kBuckets[index - distance]);
            if (index + distance < static_cast<int>(kBuckets.size())) order.emplace_back(kBuckets[index + distance]);
        }
        return order;
    }

    struct ResolvedSet
    {
        std::string name;
        RE::TESObjectARMO* cuirass = nullptr;
        RE::TESObjectARMO* helmet = nullptr;
        RE::TESObjectARMO* gauntlets = nullptr;
        RE::TESObjectARMO* boots = nullptr;
        RE::TESObjectARMO* shield = nullptr; 
        std::vector<std::string> weapons;   
        std::string bucket;                  
    };

    // One of the names the game has, picked at random (nothing if it has none of them)
    RE::TESObjectARMO* PickPiece(const std::vector<std::string>& names, std::mt19937& random)
    {
        std::vector<RE::TESObjectARMO*> found;
        for (const auto& name : names)
        {
            if (auto* piece = FindByName<RE::TESObjectARMO>(name)) found.push_back(piece);
        }
        if (found.empty()) return nullptr;

        std::uniform_int_distribution<std::size_t> index(0, found.size() - 1);
        return found[index(random)];
    }

    // The sets of a list that the game has all four pieces of
    std::vector<ResolvedSet> Resolve(const std::vector<ArmorSet>& sets, std::mt19937& random)
    {
        std::vector<ResolvedSet> resolved;
        for (const auto& set : sets)
        {
            ResolvedSet entry{set.name, PickPiece(set.cuirass, random), PickPiece(set.helmet, random), PickPiece(set.gauntlets, random), PickPiece(set.boots, random),
                              PickPiece(set.shield, random), set.weapons};
            if (entry.cuirass and entry.helmet and entry.gauntlets and entry.boots) resolved.push_back(entry);
        }
        return resolved;
    }

    // Everything that goes into the player's inventory, and where it goes
    struct Item
    {
        RE::TESBoundObject* object = nullptr;
        int count = 1;
        bool equip = false;
        const RE::BGSEquipSlot* slot = nullptr;  // Null: the item's own slot
        std::string label;
    };

    template <class T>
    const T& PickRandom(const std::vector<T>& items, std::mt19937& random)
    {
        std::uniform_int_distribution<std::size_t> index(0, items.size() - 1);
        return items[index(random)];
    }

    // A random shield from the sets of a level bucket, heavy and light alike. If the bucket has none, the nearest bucket below, then above, that has
    RE::TESObjectARMO* PickShieldFromBucket(const ItemConfig& config, const std::string& bucket, std::mt19937& random)
    {
        for (const auto& name : BucketSearchOrder(bucket))
        {
            std::vector<RE::TESObjectARMO*> shields;
            for (const auto& [type, buckets] : config.armor)
            {
                const auto sets = buckets.find(name);
                if (sets == buckets.end()) continue;
                for (const auto& set : Resolve(sets->second, random))
                {
                    if (set.shield) shields.push_back(set.shield);
                }
            }
            if (not shields.empty()) return PickRandom(shields, random);
        }
        return nullptr;
    }

    // Empties the player's hands by equipping and unequipping an iron dagger in each hand. The dagger is removed from the inventory afterwards
    void EmptyHands(RE::PlayerCharacter* self)
    {
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        auto* defaults = RE::BGSDefaultObjectManager::GetSingleton();
        auto* dagger = RE::TESForm::LookupByID<RE::TESObjectWEAP>(kIronDagger);
        if (not equipManager or not defaults or not dagger)
        {
            SKSE::log::warn("[ArenaInventory] the hands couldn't be emptied");
            return;
        }

        for (const bool left : {false, true})
        {
            if (not self->GetEquippedObject(left)) continue;

            auto** slotObject = defaults->GetObject<RE::BGSEquipSlot>(left ? RE::DefaultObjectID::kLeftHandEquip : RE::DefaultObjectID::kRightHandEquip);
            const RE::BGSEquipSlot* slot = slotObject ? *slotObject : nullptr;
            self->AddObjectToContainer(dagger, nullptr, 1, nullptr);
            equipManager->EquipObject(self, dagger, nullptr, 1, slot, false, false, false, true);
            equipManager->UnequipObject(self, dagger, nullptr, 1, slot, false, true, false, true);
            self->RemoveItem(dagger, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
        }

        for (const bool left : {false, true})
        {
            if (const auto* held = self->GetEquippedObject(left)) SKSE::log::warn("[ArenaInventory] the {} hand still holds {}", left ? "left" : "right", held->GetName());
        }
    }

    // Removes all weapons, armor, and arrows from the player's inventory, and empties the hands
    void ClearGear(RE::PlayerCharacter* self)
    {
        auto* equipManager = RE::ActorEquipManager::GetSingleton();
        const auto inventory = self->GetInventory([](RE::TESBoundObject& object) { return object.IsWeapon() or object.IsArmor() or object.IsAmmo(); });
        for (const auto& [object, entry] : inventory)
        {
            const int count = entry.first;
            if (count <= 0) continue;

            if (equipManager) equipManager->UnequipObject(self, object, nullptr, static_cast<std::uint32_t>(count), nullptr, false, true, false, true);
            self->RemoveItem(object, count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
        }
        EmptyHands(self);
    }
}

// Randomizes the player's inventory according to the request, and returns a summary of what was added and what was missing
ArenaInventoryResult RandomizeArenaInventory(const ArenaInventoryRequest& request, std::mt19937& random)
{
    ArenaInventoryResult result;
    auto* self = RE::PlayerCharacter::GetSingleton();
    const auto config = LoadConfig();
    if (not self or not config) return result;

    result.ok = true;

    std::vector<Item> items;
    std::vector<std::string> missing;

    // Armor: one matched set of the build's armor type from its bucket
    std::optional<ResolvedSet> armorSet;
    const auto armorLists = config->armor.find(request.armor);
    if (armorLists != config->armor.end())
    {
        for (const auto& bucket : BucketSearchOrder(request.bucket))
        {
            const auto sets = armorLists->second.find(bucket);
            if (sets == armorLists->second.end()) continue;

            const auto resolved = Resolve(sets->second, random);
            if (resolved.empty()) continue;

            armorSet = PickRandom(resolved, random);
            armorSet->bucket = bucket;
            break;
        }

        result.wanted += 4;
        if (armorSet)
        {
            for (RE::TESObjectARMO* piece : {armorSet->cuirass, armorSet->helmet, armorSet->gauntlets, armorSet->boots})
            {
                items.push_back({piece, 1, true, nullptr, piece->GetName()});
                result.armor.push_back(piece);
            }
        }
        else
        {
            result.missing += 4;
            missing.push_back(std::format("a {} set", request.armor));
        }
    }

    // Health jewelry: a ring and a necklace, the best the build's level allows
    if (request.healthJewelry)
    {
        const std::vector<std::string>* jewelry = nullptr;
        for (const auto& [fromLevel, names] : config->healthJewelry)
        {
            if (request.level >= fromLevel) jewelry = &names;
        }
        if (jewelry)
        {
            for (const auto& name : *jewelry)
            {
                ++result.wanted;
                if (auto* item = FindByName<RE::TESObjectARMO>(name)) items.push_back({item, 1, true, nullptr, item->GetName()});
                else
                {
                    ++result.missing;
                    missing.push_back(name);
                }
            }
        }
    }

    // A shield: the set's own, or if it has none a random one from the build's bucket
    auto findShield = [&]() -> RE::TESObjectARMO* {
        if (armorSet and armorSet->shield) return armorSet->shield;
        return PickShieldFromBucket(*config, request.bucket, random);
    };

    // Weapons: one material for the whole build where it has the type, otherwise another of the bucket
    std::string preferredMaterial;
    std::optional<std::string> bowAmmo;
    bool hasStaff = false;
    std::string ammoNote;

    bool bowLeads = false;
    for (const auto& [slot, choice] : request.slots)
    {
        if (choice == "Bow" and not slot.ends_with("fallback")) bowLeads = true;
    }

    for (const auto& [slot, choice] : request.slots)
    {
        const bool carried = slot.ends_with("fallback") or (bowLeads and choice == "Shield");
        const bool leftHand = slot == "Left hand" or slot == "Off hand";

        if (choice == "Shield")
        {
            ++result.wanted;
            if (RE::TESObjectARMO* shield = findShield())
            {
                items.push_back({shield, 1, not carried, nullptr, shield->GetName()});
                if (not carried) result.shield = shield;
            }
            else
            {
                ++result.missing;
                missing.push_back("a shield");
            }
            continue;
        }
        if (choice == "Staff")
        {
            ++result.wanted;
            const auto staves = config->staves.find(request.staffElement);
            const auto strength = config->staffStrength.find(request.bucket);
            RE::TESObjectWEAP* staff = nullptr;
            if (staves != config->staves.end() and strength != config->staffStrength.end() and not staves->second.empty())
            {
                const int index = std::clamp(strength->second, 1, static_cast<int>(staves->second.size())) - 1;
                staff = FindStaff(staves->second[index]);
            }
            if (not staff)
            {
                ++result.missing;
                missing.push_back(std::format("a {} staff", request.staffElement));
                continue;
            }
            auto* defaults = RE::BGSDefaultObjectManager::GetSingleton();
            auto** rightHand = defaults ? defaults->GetObject<RE::BGSEquipSlot>(RE::DefaultObjectID::kRightHandEquip) : nullptr;
            items.push_back({staff, 1, true, rightHand ? *rightHand : nullptr, staff->GetName()});
            result.mainWeapon = staff;
            hasStaff = true;
            SKSE::log::info("[ArenaInventory] {} is {:08X}", staff->GetName(), staff->GetFormID());
            continue;
        }
        if (not kWeaponTypes.contains(choice)) continue;  // A spell or a summon: not an item

        ++result.wanted;
        struct Candidate { const Material* material; RE::TESObjectWEAP* weapon; };
        std::vector<Candidate> candidates;
        auto addCandidate = [&](const Material& material) {
            const auto name = material.items.find(choice);
            if (name == material.items.end()) return;
            if (auto* weapon = FindByName<RE::TESObjectWEAP>(name->second)) candidates.push_back({&material, weapon});
        };

        // The materials that go with the armor set, from whichever level bucket lists them
        const bool armorDecides = armorSet and not armorSet->weapons.empty();
        if (armorDecides)
        {
            for (const auto& [bucket, materials] : config->weapons)
            {
                for (const auto& material : materials)
                {
                    if (std::ranges::find(armorSet->weapons, material.name) != armorSet->weapons.end()) addCandidate(material);
                }
            }
        }

        // None of those has this weapon, or there is no armor set: any material of the same tier that has it (the nearest tier below, then above, if none does)
        const bool substitute = armorDecides and candidates.empty();
        if (candidates.empty())
        {
            for (const auto& bucket : BucketSearchOrder(armorDecides ? armorSet->bucket : request.bucket))
            {
                const auto materials = config->weapons.find(bucket);
                if (materials == config->weapons.end()) continue;

                for (const auto& material : materials->second) addCandidate(material);
                if (not candidates.empty()) break;
            }
        }
        if (candidates.empty())
        {
            ++result.missing;
            missing.push_back(std::format("a {}", choice));
            continue;
        }

        // The build keeps to one material where it can. A substitute is picked at random each time, and doesn't set the material for the other weapons
        auto preferred = std::ranges::find_if(candidates, [&](const Candidate& c) { return c.material->name == preferredMaterial; });
        const Candidate& picked = (not substitute and preferred != candidates.end()) ? *preferred : PickRandom(candidates, random);
        if (not substitute and preferredMaterial.empty()) preferredMaterial = picked.material->name;

        const bool oneHanded = kOneHandedTypes.contains(choice);
        const RE::BGSEquipSlot* handSlot = nullptr;
        if (oneHanded)
        {
            auto* defaults = RE::BGSDefaultObjectManager::GetSingleton();
            auto** slotObject = defaults ? defaults->GetObject<RE::BGSEquipSlot>(leftHand ? RE::DefaultObjectID::kLeftHandEquip : RE::DefaultObjectID::kRightHandEquip) : nullptr;
            handSlot = slotObject ? *slotObject : nullptr;
        }
        items.push_back({picked.weapon, 1, not carried, handSlot, picked.weapon->GetName()});
        if (not carried and oneHanded and not leftHand and not result.mainWeapon) result.mainWeapon = picked.weapon;

        // A bow comes with arrows of its material
        if (choice == "Bow" and not bowAmmo)
        {
            const auto ammoName = picked.material->items.find("Ammo");
            RE::TESAmmo* ammo = FindByName<RE::TESAmmo>(ammoName != picked.material->items.end() ? ammoName->second : config->fallbackAmmo);
            if (not ammo) ammo = FindByName<RE::TESAmmo>(config->fallbackAmmo);
            if (ammo)
            {
                // A bucket of the data collection's arrow counts first, by the weights of the build's level bucket, then a number inside it
                const auto levelWeights = config->ammoWeights.find(request.bucket);
                const std::vector<double>& weights = levelWeights != config->ammoWeights.end() ? levelWeights->second : config->ammoWeights.begin()->second;
                std::discrete_distribution<std::size_t> bucketIndex(weights.begin(), weights.end());
                const AmmoBucket& bucket = config->ammoBuckets[bucketIndex(random)];
                std::uniform_int_distribution<int> amount(bucket.min, bucket.max);
                const int count = amount(random);

                bowAmmo = ammo->GetName();
                if (count > 0) items.push_back({ammo, count, not carried, nullptr, std::format("{} x{} ({})", ammo->GetName(), count, bucket.name)});
                else ammoNote = "no arrows (None)";
            }
            else missing.push_back("arrows");
        }
    }

    // Clear out the old gear and add the new
    ClearGear(self);
    auto* equipManager = RE::ActorEquipManager::GetSingleton();
    const auto temperValue = config->temperValue.find(request.bucket);
    std::uniform_real_distribution<double> temperRoll(0.0, 1.0);
    for (auto& item : items)
    {
        // Weapons and armor with a rating can be tempered: not staves, clothing, jewelry or arrows
        const auto* weapon = item.object->As<RE::TESObjectWEAP>();
        const auto* armorPiece = item.object->As<RE::TESObjectARMO>();
        const bool temperable = (weapon and not weapon->IsStaff()) or (armorPiece and armorPiece->armorRating > 0);

        RE::ExtraDataList* tempered = nullptr;
        if (temperable and temperValue != config->temperValue.end() and temperValue->second > 1.0f and temperRoll(random) < config->temperChance)
        {
            tempered = NewExtraDataList();
            if (tempered)
            {
                tempered->Add(new RE::ExtraHealth(temperValue->second));
                item.label += std::format(" (tempered {:.1f})", temperValue->second);
            }
        }
        self->AddObjectToContainer(item.object, tempered, item.count, nullptr);
        if (item.equip and equipManager and not request.leaveUnequipped) equipManager->EquipObject(self, item.object, nullptr, 1, item.slot, false, false, false, true);
    }

    // The game has to report the weapons in the hands, or the loadout didn't take
    for (const auto& item : items)
    {
        if (request.leaveUnequipped or not item.equip or not item.object->IsWeapon()) continue;

        const bool held = self->GetEquippedObject(false) == item.object or self->GetEquippedObject(true) == item.object;
        if (not held)
        {
            ++result.missing;
            missing.push_back(std::format("{} (not in the hand)", item.label));
        }
    }

    for (const auto& item : items) result.summary += std::format("{}{}{}", result.summary.empty() ? "" : ", ", item.label, item.equip ? "" : " (carried)");

    // Soul gems to recharge a staff with
    if (hasStaff and config->staffSoulGems > 0)
    {
        ++result.wanted;
        if (auto* gem = RE::TESForm::LookupByID<RE::TESSoulGem>(kFilledBlackSoulGem))
        {
            int held = 0;
            for (const auto& [object, entry] : self->GetInventory([gem](RE::TESBoundObject& object) { return &object == gem; })) held += std::max(entry.first, 0);
            if (held < config->staffSoulGems) self->AddObjectToContainer(gem, nullptr, config->staffSoulGems - held, nullptr);
            result.summary += std::format(", filled {} x{} (carried)", gem->GetName(), std::max(held, config->staffSoulGems));
        }
        else
        {
            ++result.missing;
            missing.push_back("filled black soul gems");
        }
    }
    if (not ammoNote.empty()) result.summary += std::format("{}{}", result.summary.empty() ? "" : ", ", ammoNote);
    if (not missing.empty())
    {
        result.summary += " | missing:";
        for (const auto& entry : missing) result.summary += " " + entry + ";";
    }
    return result;
}
