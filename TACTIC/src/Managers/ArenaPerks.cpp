#include "Managers/ArenaPerks.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <set>

#include <nlohmann/json.hpp>

#include "Managers/PerkPlanner.h"

namespace {
    constexpr const char* kPerksPath = "Data/SKSE/Plugins/TACTIC/ArenaPerks.json";

    // The ranks of a multi-rank perk are separate perks, each pointing to the next. This stops a broken chain from looping forever
    constexpr std::size_t kMaxRanks = 10;


    struct PerkRule
    {
        std::string name;
        std::string needs;
        bool focus = false;
        bool allParents = false; 
        std::vector<int> levels;
        bool ownParents = false; 
        std::vector<std::string> parents;
    };
    struct PerkConfig
    {
        double pickChance = 0.8;
        std::string leftoverSkill;
        std::string rankMode = "all"; 
        std::map<std::string, std::vector<PerkRule>> trees;
    };

    // Lower case
    std::string Normalize(std::string text)
    {
        for (std::size_t at = text.find("\xE2\x80\x99"); at != std::string::npos; at = text.find("\xE2\x80\x99", at + 1)) text.replace(at, 3, "'");
        return PerkPlanner::Lower(text);
    }

    // Reads ArenaPerks.json
    std::optional<PerkConfig> LoadConfig()
    {
        std::ifstream file(kPerksPath);
        if (not file.is_open())
        {
            SKSE::log::error("[ArenaPerks] {} not found", kPerksPath);
            return std::nullopt;
        }

        try
        {
            nlohmann::json json;
            file >> json;

            PerkConfig config;
            config.pickChance = json.at("pick_chance").get<double>();
            config.leftoverSkill = json.at("leftover_skill").get<std::string>();
            config.rankMode = json.value("rank_mode", "all");
            if (config.rankMode != "all" and config.rankMode != "highest") throw std::runtime_error("rank_mode must be 'all' or 'highest'");
            for (const auto& [skill, perks] : json.at("trees").items())
            {
                if (not ArenaCombatSkills().contains(skill)) throw std::runtime_error(std::format("unknown skill '{}'", skill));
                for (const auto& perk : perks)
                {
                    PerkRule rule;
                    if (perk.is_string()) rule.name = perk.get<std::string>();
                    else
                    {
                        rule.name = perk.at("name").get<std::string>();
                        rule.needs = perk.value("needs", "");
                        rule.focus = perk.value("focus", false);
                        rule.allParents = perk.value("all_parents", false);
                        if (perk.contains("levels")) rule.levels = perk.at("levels").get<std::vector<int>>();
                        if (perk.contains("parents"))
                        {
                            rule.ownParents = true;
                            rule.parents = perk.at("parents").get<std::vector<std::string>>();
                        }
                    }
                    config.trees[skill].push_back(std::move(rule));
                }
            }
            return config;
        }
        catch (const std::exception& e)
        {
            SKSE::log::error("[ArenaPerks] couldn't read {}: {}", kPerksPath, e.what());
            return std::nullopt;
        }
    }

    // Every node of a skill's perk tree, parents before the nodes they lead to
    std::vector<RE::BGSSkillPerkTreeNode*> TreeNodes(RE::ActorValue skill)
    {
        std::vector<RE::BGSSkillPerkTreeNode*> nodes;
        auto* info = RE::ActorValueList::GetActorValueInfo(skill);
        if (not info or not info->perkTree) return nodes;

        std::set<RE::BGSSkillPerkTreeNode*> seen;
        std::vector<RE::BGSSkillPerkTreeNode*> pending{info->perkTree};
        while (not pending.empty())
        {
            auto* node = pending.back();
            pending.pop_back();
            if (not node or not seen.insert(node).second) continue;

            nodes.push_back(node);
            for (auto* child : node->children) pending.push_back(child);
        }
        return nodes;
    }

    // The ranks of a perk: the perk, then the one it leads to, and so on
    std::vector<RE::BGSPerk*> PerkRanks(RE::BGSPerk* perk)
    {
        std::vector<RE::BGSPerk*> ranks;
        for (auto* rank = perk; rank and ranks.size() < kMaxRanks; rank = rank->nextPerk) ranks.push_back(rank);
        return ranks;
    }

    const char* PerkName(const RE::BGSPerk* perk)
    {
        const char* name = perk ? perk->GetName() : nullptr;
        return name ? name : "";
    }

    // The skill level a perk (one rank) needs: a condition of the perk, "skill >= N"
    int SkillRequirement(RE::BGSPerk* perk, RE::ActorValue skill)
    {
        using Function = RE::FUNCTION_DATA::FunctionID;
        using OpCode = RE::CONDITION_ITEM_DATA::OpCode;

        int required = 0;
        for (auto* item = perk->perkConditions.head; item; item = item->next)
        {
            const auto function = item->data.functionData.function.get();
            if (function != Function::kGetActorValue and function != Function::kGetBaseActorValue and function != Function::kGetPermanentActorValue) continue;
            if (reinterpret_cast<std::uintptr_t>(item->data.functionData.params[0]) != static_cast<std::uintptr_t>(std::to_underlying(skill))) continue;
            if (item->data.flags.global) continue;

            const OpCode op = item->data.flags.opCode;
            if (op != OpCode::kGreaterThanOrEqualTo and op != OpCode::kGreaterThan) continue;
            required = std::max(required, static_cast<int>(item->data.comparisonValue.f) + (op == OpCode::kGreaterThan ? 1 : 0));
        }
        return required;
    }

    // ---- Getting the player's perks to match the plan ----
    // The game doesn't always apply a removal or an addition at once: a perk the old build and the new one share can be added and then removed by the old build's removal.
    // So the player's perks are compared with the plan, and fixed, once per frame until they have matched for a few frames in a row.

    constexpr int kMaxPerkFrames = 90;  // Gives up after this many frames
    constexpr int kStablePerkFrames = 3;  // Frames in a row that the perks must match for
    constexpr int kPerkRetryGap = 4;      // A perk the game was just asked to change isn't asked again for this many frames

    struct PerkJob
    {
        std::map<RE::BGSPerk*, bool> wanted;  // Every rank of every perk of the combat trees: should the player hold it
        std::map<RE::BGSPerk*, int> lastAsked;
        std::vector<std::pair<std::string, std::vector<RE::BGSPerk*>>> planned;  // "Armsman 5" and the ranks that must be held
        ArenaPerkResult result;
        std::function<void(const std::optional<ArenaPerkResult>&)> done;
        unsigned generation = 0;
        int frame = 0;
        int stable = 0;
    };

    unsigned g_perkJobGeneration = 0;

    void FinishPerkJob(const std::shared_ptr<PerkJob>& job, RE::PlayerCharacter* self)
    {
        for (const auto& [name, ranks] : job->planned)
        {
            const bool held = std::ranges::all_of(ranks, [&](RE::BGSPerk* rank) { return self->HasPerk(rank); });
            if (held) ++job->result.applied;
            else SKSE::log::warn("[ArenaPerks] the player doesn't hold {} after {} frames", name, job->frame);
        }

        int extra = 0;
        for (const auto& [perk, wanted] : job->wanted)
        {
            if (not wanted and self->HasPerk(perk)) ++extra;
        }
        if (extra > 0) SKSE::log::warn("[ArenaPerks] {} perks of the combat trees are still held that the build doesn't have", extra);

        SKSE::log::info("[ArenaPerks] perks settled after {} frames", job->frame);
        job->done(job->result);
    }

    void StepPerkJob(const std::shared_ptr<PerkJob>& job)
    {
        if (job->generation != g_perkJobGeneration) return;  // A newer press has taken over

        auto* self = RE::PlayerCharacter::GetSingleton();
        if (not self)
        {
            job->done(std::nullopt);
            return;
        }

        int unsettled = 0;
        for (const auto& [perk, wanted] : job->wanted)
        {
            if (self->HasPerk(perk) == wanted) continue;

            ++unsettled;
            const auto asked = job->lastAsked.find(perk);
            if (asked != job->lastAsked.end() and job->frame - asked->second < kPerkRetryGap) continue;

            job->lastAsked[perk] = job->frame;
            if (wanted) self->AddPerk(perk);
            else self->RemovePerk(perk);
        }

        ++job->frame;
        job->stable = unsettled == 0 ? job->stable + 1 : 0;
        if (job->stable < kStablePerkFrames and job->frame < kMaxPerkFrames)
        {
            SKSE::GetTaskInterface()->AddTask([job]() { StepPerkJob(job); });
            return;
        }
        FinishPerkJob(job, self);
    }
}

const std::map<std::string, RE::ActorValue>& ArenaCombatSkills()
{
    static const std::map<std::string, RE::ActorValue> skills = {
        {"One-Handed", RE::ActorValue::kOneHanded},     {"Two-Handed", RE::ActorValue::kTwoHanded},
        {"Archery", RE::ActorValue::kArchery},          {"Block", RE::ActorValue::kBlock},
        {"Heavy Armor", RE::ActorValue::kHeavyArmor},   {"Light Armor", RE::ActorValue::kLightArmor},
        {"Destruction", RE::ActorValue::kDestruction},  {"Restoration", RE::ActorValue::kRestoration},
        {"Conjuration", RE::ActorValue::kConjuration},  {"Illusion", RE::ActorValue::kIllusion},
        {"Alteration", RE::ActorValue::kAlteration}};
    return skills;
}

std::string GrantArenaLockpicking(RE::PlayerCharacter* self)
{
    constexpr float kSkill = 100.0f;
    constexpr int kLockpicks = 100;
    constexpr RE::FormID kLockpick = 0x0000000A;  // Skyrim.esm

    if (not self) return "lockpicking not applied";

    auto* values = self->AsActorValueOwner();
    values->SetBaseActorValue(RE::ActorValue::kLockpicking, kSkill);

    // Every rank of every perk of the tree. The build's own perks only ever remove those of the combat trees, so these stay
    int perks = 0;
    int held = 0;
    for (auto* node : TreeNodes(RE::ActorValue::kLockpicking))
    {
        if (not node->perk) continue;
        for (auto* rank : PerkRanks(node->perk))
        {
            ++perks;
            if (not self->HasPerk(rank)) self->AddPerk(rank);
            if (self->HasPerk(rank)) ++held;
        }
    }

    // Topped up to 100. A player who has more keeps them
    auto* lockpick = RE::TESForm::LookupByID<RE::TESObjectMISC>(kLockpick);
    int carried = 0;
    if (lockpick)
    {
        auto count = [&]() {
            const auto inventory = self->GetInventory([lockpick](RE::TESBoundObject& object) { return &object == lockpick; });
            const auto it = inventory.find(lockpick);
            return it == inventory.end() ? 0 : static_cast<int>(it->second.first);
        };
        carried = count();
        if (carried < kLockpicks)
        {
            self->AddObjectToContainer(lockpick, nullptr, kLockpicks - carried, nullptr);
            carried = count();
        }
    }
    else SKSE::log::warn("[ArenaPerks] the lockpick isn't in the game");

    return std::format("Lockpicking {:.0f}, {}/{} lockpicking perks, {} lockpicks", values->GetBaseActorValue(RE::ActorValue::kLockpicking), held, perks, carried);
}

void ApplyArenaPerks(int points, const std::vector<std::pair<std::string, double>>& activeSkills,
                     const std::vector<std::pair<std::string, double>>& leftoverSkills, const std::map<std::string, int>& skillLevels,
                     const ArenaPerkBuild& build, std::mt19937& random, std::function<void(const std::optional<ArenaPerkResult>&)> done)
{
    auto* self = RE::PlayerCharacter::GetSingleton();
    const auto config = LoadConfig();
    if (not self or not config)
    {
        done(std::nullopt);
        return;
    }

    // The chains of the perks the build can take: the listed perks of its skills' trees, found in the game's trees by name
    PerkPlanner::Inputs inputs;
    std::vector<std::vector<RE::BGSPerk*>> chainRanks;
    std::map<RE::BGSSkillPerkTreeNode*, int> chainOfNode;
    std::vector<const PerkRule*> ruleOfChain;
    std::vector<RE::BGSSkillPerkTreeNode*> nodeOfChain;

    inputs.activeSkills = activeSkills;
    inputs.leftoverSkills = leftoverSkills.empty() ? std::vector<std::pair<std::string, double>>{{config->leftoverSkill, 1.0}} : leftoverSkills;

    // The trees of the build's own skills, and of the leftover skills (which only the leftover points go to)
    std::vector<std::string> treeSkills;
    for (const auto& entry : activeSkills) treeSkills.push_back(entry.first);
    for (const auto& entry : inputs.leftoverSkills)
    {
        if (std::ranges::find(treeSkills, entry.first) == treeSkills.end()) treeSkills.push_back(entry.first);
    }

    for (const auto& skillName : treeSkills)
    {
        const auto rules = config->trees.find(skillName);
        const auto skill = ArenaCombatSkills().find(skillName);
        if (rules == config->trees.end() or skill == ArenaCombatSkills().end()) continue;

        std::vector<bool> found(rules->second.size(), false);
        for (auto* node : TreeNodes(skill->second))
        {
            if (not node->perk) continue;

            const std::string name = Normalize(PerkName(node->perk));
            for (std::size_t r = 0; r < rules->second.size(); ++r)
            {
                if (found[r] or Normalize(rules->second[r].name) != name) continue;
                found[r] = true;

                const auto ranks = PerkRanks(node->perk);
                if (ranks.size() == 1 and node->perk->data.numRanks > 1)
                    SKSE::log::warn("[ArenaPerks] {} is one perk with {} ranks, only one rank is given", PerkName(node->perk), static_cast<int>(node->perk->data.numRanks));

                PerkPlanner::Chain chain;
                chain.skill = skillName;
                chain.name = PerkName(node->perk);
                if (rules->second[r].levels.empty())
                {
                    for (auto* rank : ranks) chain.levels.push_back(SkillRequirement(rank, skill->second));
                }
                else
                {
                    // The JSON's levels, one per rank. A rank the JSON has no level for isn't given, and a level the game has no rank for is ignored
                    chain.levels = rules->second[r].levels;
                    if (chain.levels.size() != ranks.size())
                        SKSE::log::warn("[ArenaPerks] {} has {} ranks in the game but {} levels in the JSON", chain.name, ranks.size(), chain.levels.size());
                    chain.levels.resize(std::min(chain.levels.size(), ranks.size()));
                }
                chain.needs = rules->second[r].needs;
                chain.focus = rules->second[r].focus;
                chain.allParents = rules->second[r].allParents;
                chain.first = r == 0;

                chainOfNode[node] = static_cast<int>(inputs.chains.size());
                ruleOfChain.push_back(&rules->second[r]);
                nodeOfChain.push_back(node);
                chainRanks.push_back(ranks);
                inputs.chains.push_back(std::move(chain));
                break;
            }
        }
        for (std::size_t r = 0; r < found.size(); ++r)
        {
            if (not found[r]) SKSE::log::warn("[ArenaPerks] '{}' of {} isn't in the game's perk tree", rules->second[r].name, skillName);
        }
    }

    // A perk is unlocked by one of the perks above it in the tree. Prerequisites that aren't listed are ignored, so a listed perk is never out of reach because of one
    // (A perk whose rule names its parents takes those instead: the game's tree lets some be reached by a way it shouldn't, such as Magic Resistance with nothing before it)
    for (std::size_t i = 0; i < inputs.chains.size(); ++i)
    {
        if (ruleOfChain[i]->ownParents)
        {
            for (const auto& wanted : ruleOfChain[i]->parents)
            {
                bool found = false;
                for (std::size_t j = 0; j < inputs.chains.size(); ++j)
                {
                    if (inputs.chains[j].skill != inputs.chains[i].skill or Normalize(inputs.chains[j].name) != Normalize(wanted)) continue;
                    inputs.chains[i].parents.push_back(static_cast<int>(j));
                    found = true;
                    break;
                }
                if (not found) SKSE::log::warn("[ArenaPerks] {}: its parent '{}' isn't a listed perk of {}", inputs.chains[i].name, wanted, inputs.chains[i].skill);
            }
            continue;
        }

        for (auto* parent : nodeOfChain[i]->parents)
        {
            const auto it = chainOfNode.find(parent);
            if (it != chainOfNode.end()) inputs.chains[i].parents.push_back(it->second);
        }
    }

    inputs.skillLevel = skillLevels;
    inputs.subclass = build.subclass;
    inputs.choices = build.choices;
    inputs.pickChance = config->pickChance;
    inputs.points = points;
    const auto outcome = PerkPlanner::Planner(inputs, random).Run();

    // The player should hold exactly the chosen perks of the combat skills: every perk of their trees is wanted or not
    // Every rank is a perk of its own. The perk menu counts a perk's ranks from the first one, so by default all ranks up to the chosen one are wanted,
    // as buying them one at a time does ("rank_mode": "highest" wants only the chosen rank)
    auto job = std::make_shared<PerkJob>();
    job->generation = ++g_perkJobGeneration;
    job->done = std::move(done);
    for (const auto& [skillName, skill] : ArenaCombatSkills())
    {
        for (auto* node : TreeNodes(skill))
        {
            for (auto* rank : PerkRanks(node->perk)) job->wanted[rank] = false;
        }
    }

    job->result.points = points;
    job->result.spent = outcome.spent;
    job->result.leftoverSpent = outcome.leftoverSpent;
    for (std::size_t i = 0; i < inputs.chains.size(); ++i)
    {
        const auto& chain = inputs.chains[i];
        if (chain.owned == 0) continue;

        const std::size_t count = std::min<std::size_t>(chain.owned, chainRanks[i].size());
        const std::size_t first = config->rankMode == "all" ? 0 : count - 1;
        std::vector<RE::BGSPerk*> ranks;
        for (std::size_t rank = first; rank < count; ++rank)
        {
            job->wanted[chainRanks[i][rank]] = true;
            ranks.push_back(chainRanks[i][rank]);
        }
        job->planned.emplace_back(std::format("{} {}", chain.name, chain.owned), std::move(ranks));

        ++job->result.planned;
        job->result.perks.insert(chain.name);
        job->result.summary += std::format("{}{} {}", job->result.summary.empty() ? "" : ", ", chain.name, chain.owned);
    }

    StepPerkJob(job);
}
