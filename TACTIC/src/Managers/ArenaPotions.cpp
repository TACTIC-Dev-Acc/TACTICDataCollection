#include "Managers/ArenaPotions.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <vector>

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <nlohmann/json.hpp>

#include "Managers/ResourceRestorationManager.h"

namespace {
    constexpr const char* kPotionsPath = "Data/SKSE/Plugins/TACTIC/ArenaPotions.json";

    // The three types, in the order they are given and written to the log
    constexpr const char* kTypes[] = {"Health", "Magicka", "Stamina"};

    struct Range { int min; int max; };
    struct QuantityGroup { std::string name; Range range; std::map<std::string, Range> byType; };  // byType: the types with their own range

    struct PotionConfig
    {
        std::map<std::string, std::vector<std::string>> builds;
        std::map<std::string, std::vector<std::string>> potions;
        std::map<std::string, std::vector<int>> strengths; 
        std::vector<QuantityGroup> groups;
        std::map<std::string, std::vector<double>> groupWeights; 
        std::vector<std::pair<std::string, int>> always;  
    };

    std::optional<PotionConfig> LoadConfig()
    {
        std::ifstream file(kPotionsPath);
        if (not file.is_open())
        {
            SKSE::log::error("[ArenaPotions] {} not found", kPotionsPath);
            return std::nullopt;
        }

        try
        {
            nlohmann::json json;
            file >> json;

            PotionConfig config;
            for (const char* type : kTypes)
            {
                config.builds[type] = json.at("builds").at(type).get<std::vector<std::string>>();
                config.potions[type] = json.at("potions").at(type).get<std::vector<std::string>>();
            }
            for (const auto& [bucket, strengths] : json.at("strength_by_bucket").items()) config.strengths[bucket] = strengths.get<std::vector<int>>();
            for (const auto& group : json.at("quantity_groups"))
            {
                auto readRange = [](const nlohmann::json& from) { return Range{from.at("min").get<int>(), from.at("max").get<int>()}; };
                config.groups.push_back({group.at("name").get<std::string>(), readRange(group), {}});
                if (group.contains("by_type"))
                {
                    for (const auto& [type, range] : group.at("by_type").items()) config.groups.back().byType[type] = readRange(range);
                }
                const auto& added = config.groups.back();
                auto sensible = [](const Range& range) { return range.min >= 0 and range.min <= range.max; };
                if (not sensible(added.range) or not std::ranges::all_of(added.byType, [&](const auto& entry) { return sensible(entry.second); }))
                    throw std::runtime_error(std::format("quantity group '{}' makes no sense", added.name));
            }
            for (const auto& [bucket, weights] : json.at("quantity_weights_by_bucket").items())
            {
                double total = 0.0;
                for (const auto& group : config.groups)
                {
                    const double weight = weights.value(group.name, 0.0);
                    if (weight < 0.0) throw std::runtime_error(std::format("'{}': the weight of '{}' is below 0", bucket, group.name));
                    config.groupWeights[bucket].push_back(weight);
                    total += weight;
                }
                if (total <= 0.0) throw std::runtime_error(std::format("no quantity group has a weight above 0 for the bucket '{}'", bucket));
            }
            if (json.contains("every_build"))
            {
                for (const auto& entry : json.at("every_build")) config.always.emplace_back(entry.at("name").get<std::string>(), entry.at("count").get<int>());
            }
            return config;
        }
        catch (const std::exception& e)
        {
            SKSE::log::error("[ArenaPotions] couldn't read {}: {}", kPotionsPath, e.what());
            return std::nullopt;
        }
    }

    std::string Lower(std::string text)
    {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // The potion of the game with this exact name. Skyrim.esm's comes first, should an add-on have one of the same name
    RE::AlchemyItem* FindPotion(const std::string& name)
    {
        RE::AlchemyItem* best = nullptr;
        int bestScore = -1;
        if (auto* handler = RE::TESDataHandler::GetSingleton())
        {
            const std::string key = Lower(name);
            for (auto* potion : handler->GetFormArray<RE::AlchemyItem>())
            {
                const char* potionName = potion ? potion->GetName() : nullptr;
                if (not potionName or Lower(potionName) != key) continue;

                const int score = (potion->GetFormID() < 0x01000000 ? 2 : 0) + (potion->IsFood() or potion->IsPoison() ? 0 : 1);
                if (score > bestScore)
                {
                    best = potion;
                    bestScore = score;
                }
            }
        }
        return best;
    }

    // Removes everything that restores health, magicka or stamina, by the same rule the data collection counts restoratives by. Returns how many items went
    int RemoveRestoratives(RE::PlayerCharacter* self)
    {
        int removed = 0;
        const auto inventory = self->GetInventory([](RE::TESBoundObject& object) { return object.As<RE::AlchemyItem>() != nullptr; });
        for (const auto& [object, entry] : inventory)
        {
            const int count = entry.first;
            float magnitude = 0.0f;
            float duration = 0.0f;
            if (count <= 0 or ClassifyRestorative(object->As<RE::AlchemyItem>(), magnitude, duration) == RestoreType::kNone) continue;

            self->RemoveItem(object, count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
            removed += count;
        }
        return removed;
    }
}

// Returns a summary of what was added, and how many potions were missing
ArenaPotionResult RandomizeArenaPotions(const std::string& bucket, const std::string& className, const std::string& subclassName, std::mt19937& random)
{
    ArenaPotionResult result;
    auto* self = RE::PlayerCharacter::GetSingleton();
    const auto config = LoadConfig();
    if (not self or not config) return result;
    result.ok = true;

    const int removed = RemoveRestoratives(self);

    auto add = [&](const std::string& text) { result.summary += std::format("{}{}", result.summary.empty() ? "" : ", ", text); };

    const auto strengths = config->strengths.find(bucket);
    const auto weights = config->groupWeights.find(bucket);
    if (weights == config->groupWeights.end())
    {
        SKSE::log::error("[ArenaPotions] no quantity weights for the level bucket '{}'", bucket);
        result.ok = false;
        return result;
    }

    for (const char* type : kTypes)
    {
        const auto& builds = config->builds.at(type);
        const bool gets = std::ranges::find(builds, className) != builds.end() or std::ranges::find(builds, subclassName) != builds.end();
        if (not gets) continue;

        // The quantity: a group first, then a number inside it
        std::discrete_distribution<std::size_t> groupIndex(weights->second.begin(), weights->second.end());
        const QuantityGroup& group = config->groups[groupIndex(random)];
        const auto own = group.byType.find(type);
        const Range range = own != group.byType.end() ? own->second : group.range;
        std::uniform_int_distribution<int> amount(range.min, range.max);
        const int count = amount(random);
        if (count == 0)
        {
            add(std::format("{}: none ({})", type, group.name));
            continue;
        }

        // The strength: one of those the level bucket allows
        const auto& names = config->potions.at(type);
        RE::AlchemyItem* potion = nullptr;
        if (strengths != config->strengths.end() and not strengths->second.empty() and not names.empty())
        {
            std::uniform_int_distribution<std::size_t> pick(0, strengths->second.size() - 1);
            const int index = std::clamp(strengths->second[pick(random)], 1, static_cast<int>(names.size())) - 1;
            potion = FindPotion(names[index]);
        }
        if (not potion)
        {
            ++result.missing;
            add(std::format("{}: no potion found", type));
            SKSE::log::warn("[ArenaPotions] no {} potion for the level bucket '{}' was found", type, bucket);
            continue;
        }

        self->AddObjectToContainer(potion, nullptr, count, nullptr);
        add(std::format("{}: {} x{} ({})", type, potion->GetName(), count, group.name));
    }

    // What every build has, whatever it rolled. Topped up, so it doesn't pile up from one build to the next
    for (const auto& [name, count] : config->always)
    {
        RE::AlchemyItem* potion = FindPotion(name);
        if (not potion)
        {
            ++result.missing;
            add(std::format("{}: not found", name));
            SKSE::log::warn("[ArenaPotions] '{}' isn't in the game", name);
            continue;
        }

        int held = 0;
        for (const auto& [object, entry] : self->GetInventory([potion](RE::TESBoundObject& object) { return &object == potion; })) held += std::max(entry.first, 0);
        if (held < count) self->AddObjectToContainer(potion, nullptr, count - held, nullptr);
        add(std::format("{} x{}", potion->GetName(), std::max(held, count)));
    }

    result.summary += std::format(" | removed {} earlier restoratives", removed);
    return result;
}
