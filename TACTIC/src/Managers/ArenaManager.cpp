#include "Managers/ArenaManager.h"
#include "Managers/ArenaBook.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "Managers/ArenaInventory.h"
#include "Managers/ArenaPerks.h"
#include "Managers/ArenaPotions.h"
#include "Managers/ArenaSession.h"
#include "Managers/ArenaSpells.h"
#include "Managers/ArenaTeleport.h"
#include "DataCollection.h"
#include "Misc.h"

namespace {
    constexpr const char* kClassesPath = "Data/SKSE/Plugins/TACTIC/ArenaClasses.json";

    constexpr bool kDefaultEnabled = false;
    constexpr int kDefaultMinLevel = 1;
    constexpr int kDefaultMaxLevel = 80;

    // The game's own limit for the player's level: all 18 skills at 100
    constexpr int kHighestLevel = 81;

    constexpr double kBaseSkill = 15.0;
    constexpr double kMaxSkill = 100.0;

    bool g_enabled = kDefaultEnabled;
    int g_minLevel = kDefaultMinLevel;
    int g_maxLevel = kDefaultMaxLevel;
    bool g_teleport = true;

    // The 11 combat skills the data records, by the names ArenaClasses.json uses
    const std::map<std::string, RE::ActorValue>& kCombatSkills = ArenaCombatSkills();

    // The three attributes a level-up can raise
    const std::map<std::string, RE::ActorValue> kAttributes = {
        {"Health", RE::ActorValue::kHealth}, {"Magicka", RE::ActorValue::kMagicka}, {"Stamina", RE::ActorValue::kStamina}};

    // Each level above 1 gives this many points to one attribute
    constexpr float kPointsPerLevelUp = 10.0f;

    constexpr const char* kArmorToken = "ARMOR";
    constexpr const char* kSchoolToken = "SCHOOL"; 
    constexpr const char* kNoArmor = "Clothing";

    struct LevelBucket { std::string name; int min; int max; double weight; };

    struct WeaponSlot
    {
        std::string slot;
        std::vector<std::string> choices;
        bool fromSchool = false;
        std::string sameGroupAs;
        std::vector<std::vector<std::string>> groups;
    };

    // A magic school a class can be built around
    struct School
    {
        std::string name;
        double weight;
        std::string skill;
        std::vector<std::string> choices;
        std::vector<std::pair<std::string, double>> extraSkills;
        std::vector<std::pair<std::string, double>> leftoverSkills;
        bool fallback = false;  
        double leftoverWeight = 40;

        std::string secondarySkill;
        double secondaryShare = 0.0;
        std::vector<std::string> secondarySubclasses;
    };
    struct Subclass
    {
        std::string name;
        double weight;
        std::vector<std::string> armors;
        std::vector<std::pair<std::string, double>> skills;
        std::vector<WeaponSlot> weapons;
        std::vector<std::string> onlySchools;  
        std::vector<std::string> fallbackSkills;  
        std::vector<std::pair<std::string, double>> attributeShares;  
        std::map<std::string, double> weightByBucket; 
        std::map<std::string, std::vector<std::pair<std::string, double>>> attributeSharesBySchool; 
    };

    struct AddOn
    {
        std::string name;
        double probability;
        std::vector<std::pair<std::string, double>> skills;
        std::vector<WeaponSlot> weapons;
        bool fallback = false;     
        double leftoverWeight = 40;
    };

    struct SideSkill
    {
        std::string skill;
        double shareMin = 0.0;
        double shareMax = 0.0;
        double leftoverWeight = 40.0;
        std::vector<std::string> notSubclasses;  
    };

    struct ClassDefinition
    {
        std::string name;
        double weight;
        std::string primaryAttribute;
        std::string secondaryAttribute;
        double primaryShareMin;
        double primaryShareMax;
        std::vector<Subclass> subclasses;
        std::vector<School> schools;
        std::vector<AddOn> addOns;
        bool restorationFallback = false; 
        std::vector<SideSkill> sideSkills;
    };

    struct ArenaConfig
    {
        std::vector<LevelBucket> buckets;
        std::vector<ClassDefinition> classes;
        double reserveMin = 0.0;
        double reserveMax = 0.0;
        double restorationShare = 0.0;
        double otherShare = 0.0;
        double restorationLeftoverWeight = 60.0; 
        std::map<std::string, float> attributeStart = {{"Health", 100.0f}, {"Magicka", 100.0f}, {"Stamina", 100.0f}};  
    };

    // A single random number generator for the whole plugin,
    std::mt19937& Random()
    {
        static std::mt19937 generator{std::random_device{}()};
        return generator;
    }

    // Picks one of the items with a probability proportional to its weight
    template <class T, class WeightOf>
    const T& PickWeighted(const std::vector<T>& items, WeightOf weightOf)
    {
        std::vector<double> weights;
        for (const T& item : items) weights.push_back(weightOf(item));
        std::discrete_distribution<std::size_t> distribution(weights.begin(), weights.end());
        return items[distribution(Random())];
    }

    //---- Console and notifications ----
    bool RunConsoleCommand(const std::string& command)
    {
        return RunArenaConsoleCommand(command);
    }

    void Notify(const std::string& message)
    {
        SKSE::log::info("[Arena] {}", message);
        RE::DebugNotification(message.c_str());
    }

    // ---- ArenaClasses.json ----

    std::optional<ArenaConfig> LoadConfig()
    {
        std::ifstream file(kClassesPath);
        if (not file.is_open())
        {
            Notify(std::format("Arena: {} not found", kClassesPath));
            return std::nullopt;
        }

        try
        {
            nlohmann::json json;
            file >> json;

            ArenaConfig config;
            for (const auto& bucket : json.at("level_buckets"))
                config.buckets.push_back({bucket.at("name").get<std::string>(), bucket.at("min").get<int>(), bucket.at("max").get<int>(), bucket.value("weight", 1.0)});

            config.reserveMin = json.at("non_combat_reserve").at("min").get<double>();
            config.reserveMax = json.at("non_combat_reserve").at("max").get<double>();
            config.restorationShare = json.at("restoration_share").get<double>();
            config.otherShare = json.at("other_skills_share").get<double>();
            config.restorationLeftoverWeight = json.value("restoration_leftover_weight", 60.0);
            if (json.contains("attribute_start"))
            {
                for (const auto& [name, value] : json.at("attribute_start").items())
                {
                    if (not kAttributes.contains(name)) throw std::runtime_error(std::format("attribute_start: unknown attribute '{}'", name));
                    config.attributeStart[name] = value.get<float>();
                }
            }

            for (const auto& classJson : json.at("classes"))
            {
                const auto& attributes = classJson.at("attributes");
                ClassDefinition definition{classJson.at("name").get<std::string>(), classJson.value("weight", 1.0),
                                           attributes.at("primary").get<std::string>(), attributes.at("secondary").get<std::string>(),
                                           attributes.at("primary_share").at("min").get<double>(), attributes.at("primary_share").at("max").get<double>(), {}};
                for (const auto* attribute : {&definition.primaryAttribute, &definition.secondaryAttribute})
                {
                    if (not kAttributes.contains(*attribute)) throw std::runtime_error(std::format("unknown attribute '{}'", *attribute));
                }

                definition.restorationFallback = classJson.value("restoration_fallback", false);

                if (classJson.contains("side_skills"))
                {
                    for (const auto& sideJson : classJson.at("side_skills"))
                    {
                        SideSkill side;
                        side.skill = sideJson.at("skill").get<std::string>();
                        side.shareMin = sideJson.at("share").at("min").get<double>();
                        side.shareMax = sideJson.at("share").at("max").get<double>();
                        side.leftoverWeight = sideJson.value("leftover_weight", 40.0);
                        side.notSubclasses = sideJson.value("not_subclasses", std::vector<std::string>{});
                        if (not kCombatSkills.contains(side.skill)) throw std::runtime_error(std::format("side skill: unknown skill '{}'", side.skill));
                        if (side.shareMin < 0.0 or side.shareMax < side.shareMin) throw std::runtime_error(std::format("side skill '{}': share makes no sense", side.skill));
                        definition.sideSkills.push_back(std::move(side));
                    }
                }

                if (classJson.contains("schools"))
                {
                    for (const auto& schoolJson : classJson.at("schools"))
                    {
                        School school{schoolJson.at("name").get<std::string>(), schoolJson.value("weight", 1.0), schoolJson.at("skill").get<std::string>(),
                                      schoolJson.at("choices").get<std::vector<std::string>>(), {}, {}};
                        school.fallback = schoolJson.value("fallback", false);
                        school.leftoverWeight = schoolJson.value("leftover_weight", 40.0);
                        if (not kCombatSkills.contains(school.skill)) throw std::runtime_error(std::format("unknown skill '{}'", school.skill));
                        if (school.choices.empty()) throw std::runtime_error(std::format("school '{}' has no choices", school.name));

                        if (schoolJson.contains("extra_skills"))
                        {
                            for (const auto& [skill, share] : schoolJson.at("extra_skills").items())
                            {
                                if (not kCombatSkills.contains(skill)) throw std::runtime_error(std::format("unknown skill '{}'", skill));
                                school.extraSkills.emplace_back(skill, share.get<double>());
                            }
                        }
                        if (schoolJson.contains("secondary"))
                        {
                            const auto& secondary = schoolJson.at("secondary");
                            school.secondarySkill = secondary.at("skill").get<std::string>();
                            school.secondaryShare = secondary.at("share").get<double>();
                            school.secondarySubclasses = secondary.at("subclasses").get<std::vector<std::string>>();
                            if (not kCombatSkills.contains(school.secondarySkill)) throw std::runtime_error(std::format("unknown skill '{}'", school.secondarySkill));
                        }
                        for (const auto& leftover : schoolJson.at("leftover"))
                        {
                            const auto skill = leftover.at("skill").get<std::string>();
                            if (not kCombatSkills.contains(skill)) throw std::runtime_error(std::format("unknown skill '{}'", skill));
                            school.leftoverSkills.emplace_back(skill, leftover.at("weight").get<double>());
                        }
                        definition.schools.push_back(std::move(school));
                    }
                }

                if (classJson.contains("add_ons"))
                {
                    for (const auto& addOnJson : classJson.at("add_ons"))
                    {
                        AddOn addOn{addOnJson.at("name").get<std::string>(), addOnJson.at("probability").get<double>(), {}, {}};
                        addOn.fallback = addOnJson.value("fallback", false);
                        addOn.leftoverWeight = addOnJson.value("leftover_weight", 40.0);
                        if (addOn.probability < 0.0 or addOn.probability > 1.0) throw std::runtime_error(std::format("add-on '{}': probability must be between 0 and 1", addOn.name));

                        for (const auto& [skill, share] : addOnJson.at("skills").items())
                        {
                            if (not kCombatSkills.contains(skill)) throw std::runtime_error(std::format("add-on '{}': unknown skill '{}'", addOn.name, skill));
                            addOn.skills.emplace_back(skill, share.get<double>());
                        }
                        for (const auto& slotJson : addOnJson.at("weapons"))
                        {
                            WeaponSlot slot{slotJson.at("slot").get<std::string>(), slotJson.at("choices").get<std::vector<std::string>>()};
                            if (slot.choices.empty()) throw std::runtime_error(std::format("add-on '{}': slot '{}' has no choices", addOn.name, slot.slot));
                            addOn.weapons.push_back(std::move(slot));
                        }
                        definition.addOns.push_back(std::move(addOn));
                    }
                }

                for (const auto& subclassJson : classJson.at("subclasses"))
                {
                    Subclass subclass{subclassJson.at("name").get<std::string>(), subclassJson.value("weight", 1.0), {}, {}, {}};
                    if (subclassJson.contains("weight_by_bucket"))
                    {
                        for (const auto& [bucket, multiplier] : subclassJson.at("weight_by_bucket").items())
                        {
                            const bool known = std::ranges::any_of(config.buckets, [&](const LevelBucket& candidate) { return candidate.name == bucket; });
                            if (not known) throw std::runtime_error(std::format("'{}': weight_by_bucket names the unknown level bucket '{}'", subclass.name, bucket));
                            if (multiplier.get<double>() < 0.0) throw std::runtime_error(std::format("'{}': a weight_by_bucket multiplier is below 0", subclass.name));
                            subclass.weightByBucket[bucket] = multiplier.get<double>();
                        }
                    }
                    if (subclassJson.contains("attribute_shares"))
                    {
                        double total = 0.0;
                        for (const auto& [name, share] : subclassJson.at("attribute_shares").items())
                        {
                            if (not kAttributes.contains(name)) throw std::runtime_error(std::format("'{}': unknown attribute '{}'", subclass.name, name));
                            subclass.attributeShares.emplace_back(name, share.get<double>());
                            if (share.get<double>() < 0.0) throw std::runtime_error(std::format("'{}': an attribute share is below 0", subclass.name));
                            total += share.get<double>();
                        }
                        if (total <= 0.0) throw std::runtime_error(std::format("'{}': attribute_shares add up to nothing", subclass.name));
                    }
                    if (subclassJson.contains("attribute_shares_by_school"))
                    {
                        for (const auto& [schoolName, shares] : subclassJson.at("attribute_shares_by_school").items())
                        {
                            const bool known = std::ranges::any_of(definition.schools, [&](const School& s) { return s.name == schoolName; });
                            if (not known) throw std::runtime_error(std::format("'{}': unknown school '{}' in attribute_shares_by_school", subclass.name, schoolName));

                            double total = 0.0;
                            for (const auto& [name, share] : shares.items())
                            {
                                if (not kAttributes.contains(name)) throw std::runtime_error(std::format("'{}': unknown attribute '{}'", subclass.name, name));
                                if (share.get<double>() < 0.0) throw std::runtime_error(std::format("'{}': an attribute share is below 0", subclass.name));
                                subclass.attributeSharesBySchool[schoolName].emplace_back(name, share.get<double>());
                                total += share.get<double>();
                            }
                            if (total <= 0.0) throw std::runtime_error(std::format("'{}': the attribute shares of '{}' add up to nothing", subclass.name, schoolName));
                        }
                    }
                    if (subclassJson.contains("fallback_skills"))
                    {
                        subclass.fallbackSkills = subclassJson.at("fallback_skills").get<std::vector<std::string>>();
                        for (const auto& name : subclass.fallbackSkills)
                        {
                            if (not kCombatSkills.contains(name)) throw std::runtime_error(std::format("'{}': unknown fallback skill '{}'", subclass.name, name));
                        }
                    }
                    if (subclassJson.contains("only_schools"))
                    {
                        subclass.onlySchools = subclassJson.at("only_schools").get<std::vector<std::string>>();
                        for (const auto& name : subclass.onlySchools)
                        {
                            const bool known = std::ranges::any_of(definition.schools, [&](const School& s) { return s.name == name; });
                            if (not known) throw std::runtime_error(std::format("'{}': unknown school '{}' in only_schools", subclass.name, name));
                        }
                    }
                    for (const auto& slotJson : subclassJson.at("weapons"))
                    {
                        WeaponSlot slot{slotJson.at("slot").get<std::string>(), {}};
                        if (slotJson.at("choices").is_string())
                        {
                            if (slotJson.at("choices").get<std::string>() != kSchoolToken or definition.schools.empty())
                                throw std::runtime_error(std::format("slot '{}' of '{}': choices must be a list, or SCHOOL in a class with schools", slot.slot, subclass.name));
                            slot.fromSchool = true;
                        }
                        else slot.choices = slotJson.at("choices").get<std::vector<std::string>>();
                        if (slot.choices.empty() and not slot.fromSchool) throw std::runtime_error(std::format("slot '{}' of '{}' has no choices", slot.slot, subclass.name));
                        if (slotJson.contains("same_group_as"))
                        {
                            slot.sameGroupAs = slotJson.at("same_group_as").get<std::string>();
                            slot.groups = slotJson.at("groups").get<std::vector<std::vector<std::string>>>();
                            const bool earlierSlot = std::ranges::any_of(subclass.weapons, [&](const WeaponSlot& earlier) { return earlier.slot == slot.sameGroupAs; });
                            if (not earlierSlot) throw std::runtime_error(std::format("slot '{}' of '{}': same_group_as names a slot that isn't before it", slot.slot, subclass.name));
                        }
                        subclass.weapons.push_back(std::move(slot));
                    }
                    for (const auto& armor : subclassJson.at("armors"))
                    {
                        const auto name = armor.get<std::string>();
                        if (name != kNoArmor and not kCombatSkills.contains(name)) throw std::runtime_error(std::format("unknown armor '{}'", name));
                        subclass.armors.push_back(name);
                    }
                    for (const auto& [skill, share] : subclassJson.at("skills").items())
                    {
                        const bool isToken = skill == kArmorToken or (skill == kSchoolToken and not definition.schools.empty());
                        if (not isToken and not kCombatSkills.contains(skill)) throw std::runtime_error(std::format("unknown skill '{}'", skill));
                        subclass.skills.emplace_back(skill, share.get<double>());
                    }
                    if (subclass.armors.empty()) throw std::runtime_error(std::format("'{}' has no armors", subclass.name));
                    definition.subclasses.push_back(std::move(subclass));
                }
                if (definition.subclasses.empty()) throw std::runtime_error(std::format("'{}' has no subclasses", definition.name));
                config.classes.push_back(std::move(definition));
            }
            if (config.classes.empty() or config.buckets.empty()) throw std::runtime_error("no classes or no level buckets");
            return config;
        }
        catch (const std::exception& e)
        {
            Notify("Arena: ArenaClasses.json is invalid, see the log");
            SKSE::log::error("[Arena] couldn't read {}: {}", kClassesPath, e.what());
            return std::nullopt;
        }
    }

    // ---- Skills ----

    double SkillCost(double skill) { return skill * (skill + 1.0) / 2.0 - 120.0; }
    double SkillFromCost(double cost) { return (-1.0 + std::sqrt(1.0 + 8.0 * (cost + 120.0))) / 2.0; }
    const double kAllSkillsCost = 18.0 * SkillCost(kMaxSkill);

    std::map<std::string, double> AllocateSkills(double budget, std::map<std::string, double> open)
    {
        std::map<std::string, double> skills;
        for (const auto& entry : open) skills[entry.first] = kBaseSkill;

        while (not open.empty() and budget > 0.0)
        {
            double totalWeight = 0.0;
            for (const auto& entry : open) totalWeight += entry.second;

            std::vector<std::string> capped;
            for (const auto& entry : open)
            {
                if (SkillFromCost(budget * entry.second / totalWeight) >= kMaxSkill) capped.push_back(entry.first);
            }

            if (capped.empty())
            {
                for (const auto& entry : open) skills[entry.first] = SkillFromCost(budget * entry.second / totalWeight);
                break;
            }

            for (const auto& name : capped)
            {
                skills[name] = kMaxSkill;
                budget -= SkillCost(kMaxSkill);
                open.erase(name);
            }
        }
        return skills;
    }

    // A bucket first, then a level inside it, so that every bucket of the data is equally common
    std::optional<std::pair<std::string, int>> PickLevel(const ArenaConfig& config)
    {
        struct Range { const LevelBucket* bucket; int low; int high; };
        std::vector<Range> ranges;
        for (const auto& bucket : config.buckets)
        {
            const int low = std::max(bucket.min, g_minLevel);
            const int high = std::min(bucket.max, g_maxLevel);
            if (low <= high) ranges.push_back({&bucket, low, high});
        }
        if (ranges.empty()) return std::nullopt;

        const Range& range = PickWeighted(ranges, [](const Range& r) { return r.bucket->weight; });
        std::uniform_int_distribution<int> level(range.low, range.high);
        return std::pair{range.bucket->name, level(Random())};
    }

    // Rolls the build and applies it. Returns the level it set, or nothing if the build couldn't be made (the settings or the player weren't available)
    std::optional<int> RandomizeBuild()
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        const auto config = LoadConfig();
        if (not self or not config) return std::nullopt;

        const auto picked = PickLevel(*config);
        if (not picked)
        {
            Notify("Arena: no level bucket fits arena_min_level and arena_max_level");
            return std::nullopt;
        }
        const auto& [bucketName, level] = *picked;

        // Level
        const int levelBefore = self->GetLevel();
        if (not RunConsoleCommand(std::format("player.setlevel {}", level)))
        {
            Notify("Arena: couldn't change the level, see the log");
            return std::nullopt;
        }
        const int levelAfter = self->GetLevel();

        // Class, subclass and armor
        const ClassDefinition& classDefinition = PickWeighted(config->classes, [](const ClassDefinition& c) { return c.weight; });

        // A class with schools
        const School* school = classDefinition.schools.empty() ? nullptr : &PickWeighted(classDefinition.schools, [](const School& s) { return s.weight; });
        std::string classLabel = school ? std::format("{} ({})", classDefinition.name, school->name) : classDefinition.name;

        std::vector<const Subclass*> allowedSubclasses;
        for (const auto& candidate : classDefinition.subclasses)
        {
            const bool allowed = candidate.onlySchools.empty() or (school and std::ranges::find(candidate.onlySchools, school->name) != candidate.onlySchools.end());
            if (allowed) allowedSubclasses.push_back(&candidate);
        }
        if (allowedSubclasses.empty())
        {
            Notify(std::format("Arena: no subclass of {} fits {}", classDefinition.name, school ? school->name : "the class"));
            return std::nullopt;
        }
        // A subclass's weight can depend on the level bucket (fewer dual wielders among the lowest levels)
        const Subclass& subclass = *PickWeighted(allowedSubclasses, [&](const Subclass* s) {
            const auto multiplier = s->weightByBucket.find(bucketName);
            return s->weight * (multiplier != s->weightByBucket.end() ? multiplier->second : 1.0);
        });
        std::uniform_int_distribution<std::size_t> armorIndex(0, subclass.armors.size() - 1);
        const std::string& armor = subclass.armors[armorIndex(Random())];

        // Add-ons of the class (a warrior's archery fallback), each with its own probability
        std::vector<const AddOn*> addOns;
        std::uniform_real_distribution<double> unit(0.0, 1.0);
        for (const auto& addOn : classDefinition.addOns)
        {
            if (unit(Random()) < addOn.probability)
            {
                addOns.push_back(&addOn);
                classLabel += std::format(" + {}", addOn.name);
            }
        }

        // Weights of the skills: the subclass's own, Restoration for everyone, and the rest of the combat skills share what is left
        std::map<std::string, double> weights;
        for (const auto& [skill, share] : subclass.skills)
        {
            if (skill == kArmorToken)
            {
                if (armor != kNoArmor) weights[armor] += share; 
            }
            else if (skill == kSchoolToken) weights[school->skill] += share;
            else weights[skill] += share;
        }
        const bool hasSecondary = school and std::ranges::find(school->secondarySubclasses, subclass.name) != school->secondarySubclasses.end();
        if (school)
        {
            for (const auto& [skill, share] : school->extraSkills)
            {
                if (not (hasSecondary and skill == school->secondarySkill)) weights[skill] += share;
            }
        }
        if (hasSecondary) weights[school->secondarySkill] += school->secondaryShare;
        for (const AddOn* addOn : addOns)
        {
            for (const auto& [skill, share] : addOn->skills) weights[skill] += share;
        }
        weights["Restoration"] += config->restorationShare;

        std::map<std::string, double> fallbackWeights;
        for (const auto& name : subclass.fallbackSkills) fallbackWeights[name] += 40.0;
        if (school and school->fallback) fallbackWeights[school->skill] += school->leftoverWeight;
        for (const AddOn* addOn : addOns)
        {
            if (not addOn->fallback) continue;
            for (const auto& entry : addOn->skills) fallbackWeights[entry.first] += addOn->leftoverWeight;
        }

        // The class's side skills: a share rolled for this build, perks from leftover points only
        for (const SideSkill& side : classDefinition.sideSkills)
        {
            if (std::ranges::find(side.notSubclasses, subclass.name) != side.notSubclasses.end()) continue;

            std::uniform_real_distribution<double> share(side.shareMin, side.shareMax);
            weights[side.skill] += share(Random());
            fallbackWeights[side.skill] += side.leftoverWeight;
        }

        // The skills the build takes perks from, the largest share first
        std::vector<std::pair<std::string, double>> activeSkills(weights.begin(), weights.end());
        std::ranges::stable_sort(activeSkills, [](const auto& a, const auto& b) { return a.second > b.second; });
        std::erase_if(activeSkills, [&](const auto& active) {
            if (fallbackWeights.contains(active.first)) return true;
            if (active.first == "Restoration" and (classDefinition.restorationFallback or hasSecondary)) return true;
            if (hasSecondary and active.first == school->secondarySkill) return false;
            // A school's extra skills only raise the skill level: their perks come from the leftover points
            return school and std::ranges::any_of(school->extraSkills, [&](const auto& extra) { return extra.first == active.first; });
        });

        // Where the leftover points go: the school's own list (the mage's), or Restoration; plus the fallbacks, and Restoration if it is one
        std::vector<std::pair<std::string, double>> leftoverSkills;
        if (school and not school->leftoverSkills.empty()) leftoverSkills = school->leftoverSkills;
        else leftoverSkills.emplace_back("Restoration", config->restorationLeftoverWeight);
        if (classDefinition.restorationFallback and std::ranges::none_of(leftoverSkills, [](const auto& entry) { return entry.first == "Restoration"; }))
            leftoverSkills.emplace_back("Restoration", config->restorationLeftoverWeight);
        for (const auto& [skill, weight] : fallbackWeights)
        {
            const auto existing = std::ranges::find_if(leftoverSkills, [&](const auto& entry) { return entry.first == skill; });
            if (existing != leftoverSkills.end()) existing->second += weight;
            else leftoverSkills.emplace_back(skill, weight);
        }

        std::vector<std::string> others;
        for (const auto& entry : kCombatSkills)
        {
            if (not weights.contains(entry.first)) others.push_back(entry.first);
        }
        for (const auto& skill : others) weights[skill] = config->otherShare / static_cast<double>(others.size());

        // The skill points of this level, less what the 7 non-combat skills (which the data doesn't record) are assumed to have taken
        std::uniform_real_distribution<double> reserve(config->reserveMin, config->reserveMax);
        const double levelFraction = static_cast<double>(levelAfter) / kHighestLevel;
        const double reserveFraction = reserve(Random());
        const double budget = levelFraction * levelFraction * kAllSkillsCost * (1.0 - reserveFraction);
        const auto skills = AllocateSkills(budget, weights);

        auto* values = self->AsActorValueOwner();
        std::string summary;
        bool applied = true;
        for (const auto& [name, value] : skills)
        {
            const auto actorValue = kCombatSkills.at(name);
            const float rounded = std::round(static_cast<float>(value));
            values->SetBaseActorValue(actorValue, rounded);
            applied = applied and std::abs(values->GetBaseActorValue(actorValue) - rounded) < 0.5f;
            summary += std::format("{}{} {:.0f}", summary.empty() ? "" : ", ", name, rounded);
        }

        // Health, magicka and stamina
        std::string attributeSummary;
        {
            const int levelUps = std::max(levelAfter - 1, 0);
            std::map<std::string, int> points{{"Health", 0}, {"Magicka", 0}, {"Stamina", 0}};
            // The shares of the school the build rolled, if the subclass has its own for it, otherwise the subclass's
            const auto bySchool = school ? subclass.attributeSharesBySchool.find(school->name) : subclass.attributeSharesBySchool.end();
            const auto& attributeShares = bySchool != subclass.attributeSharesBySchool.end() ? bySchool->second : subclass.attributeShares;
            if (not attributeShares.empty())
            {
                // Fixed shares. Whole level-ups only: each attribute gets its share rounded down, and the ones left over go to those that lost the most by it
                double total = 0.0;
                for (const auto& [name, share] : attributeShares) total += share;

                int given = 0;
                std::vector<std::pair<double, std::string>> remainders;
                for (const auto& [name, share] : attributeShares)
                {
                    const double exact = levelUps * share / total;
                    points[name] = static_cast<int>(exact);
                    given += points[name];
                    remainders.emplace_back(exact - points[name], name);
                }
                std::ranges::shuffle(remainders, Random());  // So that equal remainders don't always favour the same attribute
                std::ranges::stable_sort(remainders, [](const auto& a, const auto& b) { return a.first > b.first; });
                for (std::size_t i = 0; given < levelUps; ++i, ++given) ++points[remainders[i % remainders.size()].second];
            }
            else
            {
                std::uniform_real_distribution<double> primaryShare(classDefinition.primaryShareMin, classDefinition.primaryShareMax);
                const int primaryPoints = static_cast<int>(std::round(levelUps * primaryShare(Random())));
                points[classDefinition.primaryAttribute] += primaryPoints;
                points[classDefinition.secondaryAttribute] += levelUps - primaryPoints;
            }

            for (const auto& [name, actorValue] : kAttributes)
            {
                const float value = config->attributeStart.at(name) + kPointsPerLevelUp * static_cast<float>(points[name]);
                values->SetBaseActorValue(actorValue, value);
                values->RestoreActorValue(actorValue, value);  // Fills it up: the new maximum would otherwise stay empty until it regenerates
                applied = applied and std::abs(values->GetBaseActorValue(actorValue) - value) < 0.5f;
                attributeSummary += std::format("{}{} {:.0f} ({} level-ups)", attributeSummary.empty() ? "" : ", ", name, value, points[name]);
            }
        }

        // Weapon choice: each slot picks one of its choices. The equipment itself comes later
        std::string weaponDetail;
        std::string weaponNames;
        std::vector<std::string> choices;
        std::vector<std::pair<std::string, std::string>> slotChoices;
        std::vector<const WeaponSlot*> slots;
        for (const auto& slot : subclass.weapons) slots.push_back(&slot);
        for (const AddOn* addOn : addOns)
        {
            for (const auto& slot : addOn->weapons) slots.push_back(&slot);
        }
        for (const WeaponSlot* slotPointer : slots)
        {
            const WeaponSlot& slot = *slotPointer;
            std::vector<std::string> options = slot.fromSchool ? school->choices : slot.choices;
            if (not slot.sameGroupAs.empty())
            {
                // Only what is in the same group as the earlier slot's choice (all the choices if that is in none of the groups)
                const auto earlier = std::ranges::find_if(slotChoices, [&](const auto& entry) { return entry.first == slot.sameGroupAs; });
                if (earlier != slotChoices.end())
                {
                    for (const auto& group : slot.groups)
                    {
                        if (std::ranges::find(group, earlier->second) == group.end()) continue;

                        std::vector<std::string> narrowed;
                        for (const auto& option : options)
                        {
                            if (std::ranges::find(group, option) != group.end()) narrowed.push_back(option);
                        }
                        if (not narrowed.empty()) options = std::move(narrowed);
                        break;
                    }
                }
            }
            std::uniform_int_distribution<std::size_t> choiceIndex(0, options.size() - 1);
            const std::string& choice = options[choiceIndex(Random())];
            choices.push_back(choice);
            slotChoices.emplace_back(slot.slot, choice);
            weaponDetail += std::format("{}{}: {}", weaponDetail.empty() ? "" : "; ", slot.slot, choice);
            weaponNames += std::format("{}{}", weaponNames.empty() ? "" : " + ", choice);
        }

        // A mage is built around Destruction or Conjuration: that school's skill, and the element it rolled, decide the spell
        const std::string mageSchool = (school and (school->skill == "Destruction" or school->skill == "Conjuration")) ? school->skill : std::string{};

        std::string element;
        for (const auto& [slotName, choice] : slotChoices)
        {
            if (choice == "Fire" or choice == "Frost" or choice == "Shock") element = choice;
        }

        // A staff's element is rolled here: any but the one of the build's Destruction spell (a Summoner's has none, so any of the three)
        std::string staffElement;
        if (std::ranges::find(choices, "Staff") != choices.end())
        {
            std::vector<std::string> elements{"Fire", "Frost", "Shock"};
            std::erase(elements, element);
            std::uniform_int_distribution<std::size_t> index(0, elements.size() - 1);
            staffElement = elements[index(Random())];
            for (auto* text : {&weaponNames, &weaponDetail})
            {
                if (const auto at = text->rfind("Staff"); at != std::string::npos) text->replace(at, 5, staffElement + " Staff");
            }
        }

        // Equipment: armor and weapons from the build's level bucket, worn and held. A mage's are only added here: the spells step puts them on, between the hands
        const ArenaInventoryResult inventory = RandomizeArenaInventory({bucketName, armor, slotChoices, staffElement, not mageSchool.empty(), level, mageSchool.empty()}, Random());
        const std::string inventoryText = inventory.ok ? inventory.summary : "inventory not applied";

        // Potions, in place of every restorative the player carried
        const ArenaPotionResult potions = RandomizeArenaPotions(bucketName, classDefinition.name, subclass.name, Random());

        // Perkse
        std::map<std::string, int> skillLevels;
        for (const auto& [name, value] : skills) skillLevels[name] = static_cast<int>(std::round(value));
        const int perkPoints = std::max(levelAfter - 1, 0);

        // The perks settle over the next few frames (the game doesn't always apply a change at once), so the result is reported when they have
        const std::string subclassName = subclass.name;

        ApplyArenaPerks(perkPoints, activeSkills, leftoverSkills, skillLevels, {subclass.name, choices}, Random(),
                        [=](const std::optional<ArenaPerkResult>& perks) {
            const std::string perkText = perks ? std::format("{}/{} perks, {} of {} points ({} on leftover)", perks->applied, perks->planned, perks->spent,
                                                             perks->points, perks->leftoverSpent) : "perks not applied";

            SKSE::log::info("[Arena] level {} -> {} (asked for {}, bucket {}), {} / {} / {}, weapons: {}, attributes: {}, skills: {}, {}: {}", levelBefore, levelAfter,
                            level, bucketName, classLabel, subclassName, armor, weaponDetail, attributeSummary, summary, perkText,
                            perks ? perks->summary : std::string{});
            SKSE::log::info("[Arena] inventory: {}", inventoryText);
            SKSE::log::info("[Arena] potions: {}", potions.ok ? potions.summary : "not applied");

            // For every build, whatever it rolled
            SKSE::log::info("[Arena] {}", GrantArenaLockpicking(RE::PlayerCharacter::GetSingleton()));

            // The spells depend on the perks, so they are given now that the perks have settled (and the spells of an earlier build are removed)
            const ArenaSpellResult spellResult = ApplyArenaSpells({mageSchool, element, subclassName, perks ? perks->perks : std::set<std::string>{}, inventory.mainWeapon, inventory.armor, armor, level});
            if (not mageSchool.empty() or spellResult.missing > 0) SKSE::log::info("[Arena] spells: {}", spellResult.summary);

            if (levelAfter != level) Notify(std::format("Arena: asked for level {} but the level is {}", level, levelAfter));
            else if (not applied) Notify("Arena: the skills or attributes weren't applied, see the log");
            else if (not inventory.ok or inventory.missing > 0) Notify(std::format("Arena: {} of {} items couldn't be given, see the log", inventory.ok ? inventory.missing : 0, inventory.wanted));
            else if (not potions.ok or potions.missing > 0) Notify("Arena: the potions couldn't be given, see the log");
            else if (not spellResult.ok or spellResult.missing > 0) Notify(std::format("Arena: {} of {} spells or clothes couldn't be found, see the log", spellResult.ok ? spellResult.missing : 0, spellResult.wanted));
            else if (not perks or perks->applied != perks->planned) Notify(std::format("Arena: the perks weren't all applied ({}), see the log", perkText));
            else Notify(std::format("Arena: level {} ({}) - {}: {}, {}, {} - {} perks", levelAfter, bucketName, classLabel, subclassName, armor, weaponNames, perks->planned));
        });
        return level;
    }

    // The move waits for the build: its perks settle at once, but a mage's gear takes about 2 seconds to be put on
    constexpr auto kBuildTime = std::chrono::milliseconds(3000);

    unsigned g_moveGeneration = 0;

    // Clear active effects, such as armor spells, before moving to the next location
    void ClearActiveEffects()
    {
        auto* self = RE::PlayerCharacter::GetSingleton();
        auto* target = self ? self->AsMagicTarget() : nullptr;
        if (not target) return;

        int ended = 0;
        target->VisitActiveEffects([&ended](RE::ActiveEffect* effect) {
            const RE::EffectSetting* base = effect ? effect->GetBaseObject() : nullptr;
            if (not base) return RE::BSContainer::ForEachResult::kContinue;

            const bool follower = base->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kSummonCreature or
                                  base->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kReanimate;
            const auto type = effect->spell ? effect->spell->GetSpellType() : RE::MagicSystem::SpellType::kAbility;
            const bool lasting = type == RE::MagicSystem::SpellType::kAbility or type == RE::MagicSystem::SpellType::kDisease or type == RE::MagicSystem::SpellType::kAddiction;
            if (follower or (not lasting and effect->duration > 0.0f))
            {
                effect->Dispel(true);  // Only marks the effect, so it is safe while the effects are being walked
                ++ended;
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
        if (ended > 0) SKSE::log::info("[Arena] ended {} active effect(s)", ended);
    }

    // What "Start" and "Next" of the arena's message box do
    void MakeBuild()
    {
        ResetCombatTracking();
        ClearActiveEffects();
        const unsigned generation = ++g_moveGeneration;
        const std::optional<int> level = RandomizeBuild();
        if (not level) return;
        if (not g_teleport)
        {
            // No move to wait for: the checkpoint follows once the build has been put on
            std::thread([generation]() {
                std::this_thread::sleep_for(kBuildTime);
                SKSE::GetTaskInterface()->AddTask([generation]() {
                    if (generation == g_moveGeneration) SaveArenaCheckpoint();
                });
            }).detach();
            return;
        }

        std::thread([generation, level = *level]() {
            std::this_thread::sleep_for(kBuildTime);
            SKSE::GetTaskInterface()->AddTask([generation, level]() {
                auto* self = RE::PlayerCharacter::GetSingleton();
                if (generation != g_moveGeneration or not self) return;
                if (self->GetLevel() != level)
                {
                    Notify(std::format("Arena: the level is {}, not {}, so the location was not changed", self->GetLevel(), level));
                    return;
                }
                TeleportToRandomLocation(Random(), [](const std::string& message) { Notify(message); }, []() { SaveArenaCheckpoint(); });
            });
        }).detach();
    }
}

// ---- Public interface ----
void RegisterArena()
{
    RegisterArenaBook([]() { ShowArenaMenu(MakeBuild); }, []() { return g_enabled; });
}

// The book is given only once, when the mod is first installed or the settings are changed to enable it
void GiveArenaBook()
{
    if (g_enabled) GiveArenaBookIfMissing();
}

// Cancels any work that is waiting for the build to be put on, so that the next build can start immediately
void CancelArenaWork()
{
    ++g_moveGeneration;
    CancelArenaTeleport();
    CancelArenaStart();
    CancelArenaEquipping();
}

// The settings are optional: if they are not given, the current value is kept
void ConfigureArena(std::optional<bool> enabled, std::optional<int> minLevel, std::optional<int> maxLevel,
                    std::optional<bool> teleport)
{
    g_teleport = teleport.value_or(true);
    g_enabled = enabled.value_or(kDefaultEnabled);
    g_minLevel = std::clamp(minLevel.value_or(kDefaultMinLevel), 1, kHighestLevel);
    g_maxLevel = std::clamp(maxLevel.value_or(kDefaultMaxLevel), g_minLevel, kHighestLevel);

    if (g_enabled) SKSE::log::info("[Settings] arena on: levels {} to {}, teleport {}", g_minLevel, g_maxLevel, g_teleport);
}
