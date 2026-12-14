/*
  ==============================================================================

   This file is part of the YUP library.
   Copyright (c) 2026 - kunitoki@gmail.com

   YUP is an open source library subject to open-source licensing.

   The code included in this file is provided under the terms of the ISC license
   http://www.isc.org/downloads/software-support-policy/isc-license. Permission
   to use, copy, modify, and/or distribute this software for any purpose with or
   without fee is hereby granted provided that the above copyright notice and
   this permission notice appear in all copies.

   YUP IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

  ==============================================================================
*/

#include "yup_CliResolver.h"
#include "yup_CliIndex.h"
#include "yup_CliVersion.h"

#include <algorithm>
#include <memory>

using namespace yup;

namespace
{

/** A version of a module, as an index tells it. */
struct Candidate
{
    CliResolvedModule module;
    CliVersion version;
    String frameworkRange;
    std::vector<std::pair<String, String>> dependencies;
};

class Resolver
{
public:
    explicit Resolver (const CliResolverInput& resolverInput)
        : input (resolverInput)
    {
    }

    CliOutcome<std::vector<CliResolvedModule>> run()
    {
        std::map<String, Candidate> chosen;

        if (! solve (input.requirements, chosen))
            return failure.value_or (CliError { CliErrorCode::resolutionFailed, "the dependencies can't be resolved", {}, {} });

        std::vector<CliResolvedModule> modules;
        for (const auto& [name, candidate] : chosen)
            modules.push_back (candidate.module);

        return modules;
    }

private:
    bool isProvided (const String& name) const
    {
        return input.frameworkModules.contains (name) || input.provided.contains (name);
    }

    CliIndex& getIndex (const String& registry)
    {
        auto& index = indexes[registry];

        if (index == nullptr)
        {
            const auto location = input.registries[registry];
            index = std::make_unique<CliIndex> (location.isNotEmpty() ? location : getCliDefaultRegistry(), input.isOffline);
        }

        return *index;
    }

    /** The versions of a module, newest first, or nullptr after a failure that no other choice can avoid. */
    const std::vector<Candidate>* findCandidates (const String& name, const String& wantedRegistry)
    {
        if (const auto known = candidates.find (name); known != candidates.end())
            return &known->second;

        // A module is looked up in the registry of what needs it, then in the default one
        StringArray registries;
        registries.add (wantedRegistry.isNotEmpty() ? wantedRegistry : String ("default"));
        registries.addIfNotAlreadyThere ("default");

        if (wantedRegistry.isNotEmpty() && wantedRegistry != "default" && input.registries[wantedRegistry].isEmpty())
        {
            failure = CliError { CliErrorCode::manifestInvalid, "there is no registry named " + wantedRegistry, "registries: of yup.yaml gives each registry a name and the address of its index", {} };
            return nullptr;
        }

        for (const auto& registry : registries)
        {
            auto& index = getIndex (registry);
            const auto document = index.read ("modules/" + name + ".json");

            if (document.failed())
            {
                failure = *document.error;
                return nullptr;
            }

            const auto* versions = (*document.value)["versions"].getArray();
            if (versions == nullptr)
                continue;

            std::vector<Candidate> found;

            for (const auto& entry : *versions)
            {
                const auto version = CliVersion::parse (entry["version"].toString());
                if (! version.has_value())
                    continue;

                Candidate candidate;
                candidate.version = *version;
                candidate.frameworkRange = entry["yup"].toString();
                candidate.module = { name, version->toString(), registry, entry["source"]["git"].toString(), entry["source"]["commit"].toString(), entry["source"]["subdir"].toString(), entry["treeHash"].toString(), entry["yanked"].toString() };

                if (const auto* dependencies = entry["dependencies"].getDynamicObject())
                    for (const auto& dependency : dependencies->getProperties())
                        candidate.dependencies.push_back ({ dependency.name.toString(), dependency.value.isString() ? dependency.value.toString() : String ("*") });

                found.push_back (std::move (candidate));
            }

            std::sort (found.begin(), found.end(), [] (const Candidate& first, const Candidate& second)
            {
                return second.version < first.version;
            });

            // The version a lock pins is tried first, so that it stays while it can
            if (const auto locked = input.locked.find (name); locked != input.locked.end())
                std::stable_partition (found.begin(), found.end(), [&locked] (const Candidate& candidate)
                {
                    return candidate.module.version == locked->second;
                });

            return &candidates.emplace (name, std::move (found)).first->second;
        }

        failure = CliError { CliErrorCode::resolutionFailed,
                             name + " is neither a module of YUP " + input.frameworkVersion + " nor of the registry " + getIndex (registries[0]).getLocation(),
                             "yup search finds the modules of the registry; --git <url> or --path <dir> take a module from elsewhere",
                             {} };
        return nullptr;
    }

    static bool accepts (const String& range, const CliVersion& version)
    {
        const auto parsed = CliVersionRange::parse (range.isEmpty() ? String ("*") : range);
        return parsed.has_value() && parsed->matches (version);
    }

    bool solve (const std::vector<CliRequirement>& requirements, std::map<String, Candidate>& chosen)
    {
        // The next module that has no version yet
        const auto next = std::find_if (requirements.begin(), requirements.end(), [&] (const CliRequirement& requirement)
        {
            return ! isProvided (requirement.name) && chosen.find (requirement.name) == chosen.end();
        });

        if (next == requirements.end())
            return true;

        const auto name = next->name;
        const auto* found = findCandidates (name, next->registry);

        if (found == nullptr)
            return false;

        const auto isLockedVersion = [&] (const Candidate& candidate)
        {
            const auto locked = input.locked.find (name);
            return locked != input.locked.end() && locked->second == candidate.module.version;
        };

        auto isInRanges = false;
        auto supportsFramework = false;

        for (const auto& candidate : *found)
        {
            const auto isAccepted = std::all_of (requirements.begin(), requirements.end(), [&] (const CliRequirement& requirement)
            {
                return requirement.name != name || accepts (requirement.range, candidate.version);
            });

            if (! isAccepted || (candidate.module.yanked.isNotEmpty() && ! isLockedVersion (candidate)))
                continue;

            isInRanges = true;

            if (const auto framework = CliVersion::parse (input.frameworkVersion); framework.has_value() && ! accepts (candidate.frameworkRange, *framework))
                continue;

            supportsFramework = true;

            auto nextRequirements = requirements;
            auto fits = true;

            for (const auto& [dependency, range] : candidate.dependencies)
            {
                if (isProvided (dependency))
                    continue;

                nextRequirements.push_back ({ dependency, range, name + " " + candidate.module.version, candidate.module.registry });

                if (const auto other = chosen.find (dependency); other != chosen.end() && ! accepts (range, other->second.version))
                    fits = false;
            }

            auto nextChosen = chosen;
            nextChosen.emplace (name, candidate);

            if (fits && solve (nextRequirements, nextChosen))
            {
                chosen = std::move (nextChosen);
                return true;
            }
        }

        // The first dead end is the one of the newest versions, which is what is worth telling
        if (! failure.has_value())
        {
            StringArray wanted;

            for (const auto& requirement : requirements)
                if (requirement.name == name)
                    wanted.add ((requirement.range.isEmpty() ? String ("*") : requirement.range) + " (" + requirement.requirer + ")");

            failure = CliError { CliErrorCode::resolutionFailed,
                                 "no version of " + name + " is in " + wanted.joinIntoString (" and ") + (isInRanges && ! supportsFramework ? ", and supports YUP " + input.frameworkVersion : String()),
                                 "yup info " + name + " lists its versions",
                                 {} };
        }

        return false;
    }

    const CliResolverInput& input;
    std::map<String, std::unique_ptr<CliIndex>> indexes;
    std::map<String, std::vector<Candidate>> candidates;
    std::optional<CliError> failure;
};

} // namespace

//==============================================================================

CliOutcome<std::vector<CliResolvedModule>> resolveCliModules (const CliResolverInput& input)
{
    return Resolver (input).run();
}
