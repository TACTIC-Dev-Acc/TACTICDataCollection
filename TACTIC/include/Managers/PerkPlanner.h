#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <random>
#include <string>
#include <vector>

/// <summary>
/// Chooses which perks a randomised build gets. It knows nothing about the game: ArenaPerks turns the perk trees into the chains below and applies the result.
/// The order is:
///   A. the first perk of each skill (Armsman, Juggernaut, ...) with as many ranks as the skill level and the points allow, skills in order of their share
///   B. the perks that go with the chosen weapon or element (Skullcrusher for a warhammer, Augmented Flames for fire), with as many ranks as possible
///   C. the remaining allowed perks, drawn at random with the skill's share as weight, each only taken with the pick chance (a perk that fails the roll is put off, not dropped)
///   D. the perks that were put off in C, so that the build's own skills have nothing left to take before anything else gets a point
///   E. whatever is still left, on the leftover skills (Restoration, the build's second school, a fallback weapon style), drawn by weight, as far as their perks go
/// Points stay unspent only when the build has no perk it can take. The pick chance changes the order in which the build's own perks are taken,
/// which only matters when there are fewer points than perks.
/// A perk is only allowed if its skill level, its "needs" and one of its prerequisites (when it has any) are met.
/// </summary>
namespace PerkPlanner
{
    // One perk of a skill tree with all its ranks
    struct Chain
    {
        std::string skill;
        std::string name;
        std::vector<int> levels;   // The skill level each rank needs
        std::string needs;         // Empty, "choice:Warhammer" (the build has that weapon, spell or shield; "choice:A|B" means either), or "subclass:Dual Melee" (also "A|B")
        bool focus = false;        // Goes with the chosen weapon or element: phase B
        bool first = false;        // The first perk of its tree: phase A
        std::vector<int> parents;  // Indexes of the chains that unlock this one. One of them is enough, unless allParents is set
        bool allParents = false;   // Every parent is needed (Deft Movement needs Wind Walker and Matching Set)
        int owned = 0;             // Ranks chosen
        bool rejected = false;     // Phase C turned it down
    };

    struct Inputs
    {
        std::vector<Chain> chains;
        std::map<std::string, int> skillLevel;
        std::vector<std::pair<std::string, double>> activeSkills;  // Skill and share, largest share first
        std::string subclass;
        std::vector<std::string> choices;  // Every weapon, spell and shield the build was given
        double pickChance = 0.8;
        std::vector<std::pair<std::string, double>> leftoverSkills;  // Where the points nothing else wanted go, with their weights
        int points = 0;
    };

    struct Outcome
    {
        int spent = 0;
        int leftoverSpent = 0;  // Of `spent`, what phase D put on the leftover skill
    };

    inline std::string Lower(std::string text)
    {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    class Planner
    {
    public:
        Planner(Inputs& inputs, std::mt19937& random) : in(inputs), rng(random), points(inputs.points) {}

        Outcome Run()
        {
            for (const auto& [skill, share] : in.activeSkills) PhaseA(skill);
            for (const auto& [skill, share] : in.activeSkills) PhaseB(skill);
            PhaseC();
            PhaseDeferred();
            const int before = spent;
            PhaseLeftover();
            return {spent, spent - before};
        }

    private:
        Inputs& in;
        std::mt19937& rng;
        int points;
        int spent = 0;

        bool NeedsMet(const Chain& c) const
        {
            if (c.needs.empty()) return true;
            const auto separator = c.needs.find(':');
            const std::string kind = c.needs.substr(0, separator);
            const std::string value = Lower(c.needs.substr(separator + 1));

            // "A|B" is satisfied by either
            for (std::size_t start = 0; start <= value.size();)
            {
                const auto end = std::min(value.find('|', start), value.size());
                const std::string wanted = value.substr(start, end - start);
                if (kind == "subclass" and Lower(in.subclass) == wanted) return true;
                if (kind == "choice" and std::ranges::any_of(in.choices, [&](const std::string& choice) { return Lower(choice) == wanted; })) return true;
                start = end + 1;
            }
            return false;
        }

        bool PrereqsMet(const Chain& c) const
        {
            if (c.parents.empty()) return true;
            if (c.allParents) return std::ranges::all_of(c.parents, [&](int parent) { return in.chains[parent].owned > 0; });
            return std::ranges::any_of(c.parents, [&](int parent) { return in.chains[parent].owned > 0; });
        }

        // The next rank is allowed by the skill level and the build, ignoring prerequisites and points
        bool RankAllowed(const Chain& c) const
        {
            if (c.owned >= static_cast<int>(c.levels.size())) return false;
            const auto level = in.skillLevel.find(c.skill);
            if (level == in.skillLevel.end() or level->second < c.levels[c.owned]) return false;
            return NeedsMet(c);
        }

        bool CanTake(const Chain& c) const { return points > 0 and RankAllowed(c) and PrereqsMet(c); }

        void Take(Chain& c)
        {
            ++c.owned;
            --points;
            ++spent;
        }

        // Takes the prerequisites a chain still lacks, as far as the points and the build allow
        bool Reach(int index, int depth = 0)
        {
            Chain& chain = in.chains[index];
            if (PrereqsMet(chain)) return true;
            if (depth > 6) return false;

            if (chain.allParents)
            {
                for (int parent : chain.parents)
                {
                    if (in.chains[parent].owned > 0) continue;
                    if (points > 0 and RankAllowed(in.chains[parent]) and Reach(parent, depth + 1)) Take(in.chains[parent]);
                    else return false;
                }
                return PrereqsMet(chain);
            }

            for (int parent : chain.parents)
            {
                if (points > 0 and RankAllowed(in.chains[parent]) and Reach(parent, depth + 1))
                {
                    Take(in.chains[parent]);
                    return true;
                }
            }
            return false;
        }

        void TakeAllRanks(int index)
        {
            if (not Reach(index)) return;
            while (CanTake(in.chains[index])) Take(in.chains[index]);
        }

        void PhaseA(const std::string& skill)
        {
            for (std::size_t i = 0; i < in.chains.size(); ++i)
            {
                if (in.chains[i].skill == skill and in.chains[i].first) TakeAllRanks(static_cast<int>(i));
            }
        }

        void PhaseB(const std::string& skill)
        {
            for (std::size_t i = 0; i < in.chains.size(); ++i)
            {
                if (in.chains[i].skill == skill and in.chains[i].focus) TakeAllRanks(static_cast<int>(i));
            }
        }

        double Share(const std::string& skill) const
        {
            for (const auto& [name, share] : in.activeSkills)
            {
                if (name == skill) return share;
            }
            return 0.0;
        }

        void PhaseC()
        {
            std::uniform_real_distribution<double> unit(0.0, 1.0);
            while (points > 0)
            {
                std::vector<int> candidates;
                std::vector<double> weights;
                for (std::size_t i = 0; i < in.chains.size(); ++i)
                {
                    const Chain& chain = in.chains[i];
                    const double share = Share(chain.skill);
                    if (share <= 0.0 or chain.rejected or not CanTake(chain)) continue;  // A skill without a share is only a leftover skill
                    candidates.push_back(static_cast<int>(i));
                    weights.push_back(share);
                }
                if (candidates.empty()) return;

                std::discrete_distribution<std::size_t> pick(weights.begin(), weights.end());
                Chain& chosen = in.chains[candidates[pick(rng)]];
                if (unit(rng) < in.pickChance) Take(chosen);
                else chosen.rejected = true;
            }
        }

        // The perks phase C put off, now that the build has nothing else of its own to take
        void PhaseDeferred()
        {
            while (points > 0)
            {
                std::vector<int> candidates;
                std::vector<double> weights;
                for (std::size_t i = 0; i < in.chains.size(); ++i)
                {
                    const double share = Share(in.chains[i].skill);
                    if (share <= 0.0 or not CanTake(in.chains[i])) continue;
                    candidates.push_back(static_cast<int>(i));
                    weights.push_back(share);
                }
                if (candidates.empty()) return;

                std::discrete_distribution<std::size_t> pick(weights.begin(), weights.end());
                Take(in.chains[candidates[pick(rng)]]);
            }
        }

        void PhaseLeftover()
        {
            while (points > 0)
            {
                std::vector<int> candidates;
                std::vector<double> weights;
                for (std::size_t i = 0; i < in.chains.size(); ++i)
                {
                    for (const auto& [skill, weight] : in.leftoverSkills)
                    {
                        if (in.chains[i].skill != skill or weight <= 0.0 or not CanTake(in.chains[i])) continue;
                        candidates.push_back(static_cast<int>(i));
                        weights.push_back(weight);
                        break;
                    }
                }
                if (candidates.empty()) return;

                std::discrete_distribution<std::size_t> pick(weights.begin(), weights.end());
                Take(in.chains[candidates[pick(rng)]]);
            }
        }
    };
}
