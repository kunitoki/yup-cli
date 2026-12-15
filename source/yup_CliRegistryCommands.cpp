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

#include "yup_CliCommand.h"
#include "yup_CliGit.h"
#include "yup_CliModuleCheck.h"
#include "yup_CliProject.h"
#include "yup_CliRegistry.h"
#include "yup_CliVersion.h"

#include <yup_yaml/yup_yaml.h>

#include <algorithm>
#include <ctime>

using namespace yup;

namespace
{

/** Runs git in a folder. */
ResultValue<String> runGit (const File& folder, std::initializer_list<String> arguments)
{
    StringArray command { "-C" };
    command.add (folder.getFullPathName());

    for (const auto& argument : arguments)
        command.add (argument);

    return runCliGit (command);
}

String getVersionPath (const String& name, const String& version)
{
    return "registry/modules/" + name + "/versions/" + version + ".yaml";
}

String getVendorOf (const String& name)
{
    return name.upToFirstOccurrenceOf ("_", false, false);
}

var describeVersions (const std::vector<std::pair<String, String>>& versions)
{
    Array<var> items;

    for (const auto& [name, version] : versions)
        items.add (makeCliObject ({ { "module", name }, { "version", version } }));

    return items;
}

/** The registry a command is given, or the one of the working folder. */
CliOutcome<File> findRegistryRoot (const ArgumentList& arguments, const char* command)
{
    if (arguments.size() > 1)
        return CliError { CliErrorCode::usage, "unexpected argument '" + arguments[1].text + "'", "run 'yup help " + String (command) + "'", {} };

    const auto root = arguments.size() == 1 ? File::getCurrentWorkingDirectory().getChildFile (arguments[0].text) : File::getCurrentWorkingDirectory();

    if (! root.isDirectory())
        return CliError { CliErrorCode::notFound, "'" + root.getFullPathName() + "' is not a folder", {}, {} };

    return root;
}

CliResult failWithProblems (const StringArray& problems)
{
    auto result = CliResult::fail (CliErrorCode::validationFailed, String (problems.size()) + (problems.size() == 1 ? " problem in the registry" : " problems in the registry"));
    result.error->problems = problems;
    return result;
}

/** The commit of the history of a registry that added a file, and its date, or nothing for a file that is not committed.

    Only the commits of the branch itself count: a pull request merged with its commits is the merge.
*/
std::pair<String, String> findCommitThatAdded (const File& root, const String& path)
{
    const auto output = runGit (root, { "log", "--first-parent", "--diff-filter=A", "--format=%H %cs", "--", path });
    const auto lines = output.wasOk() ? StringArray::fromLines (output.getReference().trim()) : StringArray();
    const auto last = lines[lines.size() - 1];

    return { last.upToFirstOccurrenceOf (" ", false, false), last.fromFirstOccurrenceOf (" ", false, false) };
}

//==============================================================================
/** Fetches the sources of a version and tells how they differ from what its entry says. */
StringArray checkSource (const CliRegistry& registry, const CliRegistryModule& entry, const CliRegistryVersion& version, bool isNew)
{
    const CliScopedFolder scratch { CliScopedFolder::makeTemporary ("yup_registry") };
    File folder;

    if (version.isHosted)
    {
        // A version that is published is what hosted/ was when it was added, a new one is what it is now
        const auto commit = isNew ? String() : findCommitThatAdded (registry.root, getVersionPath (entry.name, version.version)).first;
        auto root = registry.root;

        if (commit.isNotEmpty())
        {
            root = scratch.folder.getChildFile ("registry");

            if (const auto fetched = checkoutCliGitCommit (registry.root.getFullPathName(), commit, root); fetched.failed())
                return { "the registry can't be read at " + commit + ": " + fetched.getErrorMessage() };
        }

        folder = root.getChildFile ("hosted").getChildFile (entry.name);
    }
    else
    {
        const auto isRoot = version.subdir == ".";
        const auto checkout = scratch.folder.getChildFile (isRoot ? entry.name : String ("checkout"));

        if (const auto fetched = checkoutCliGitCommit (version.git, version.commit, checkout); fetched.failed())
            return { "the source can't be fetched: " + fetched.getErrorMessage().upToFirstOccurrenceOf ("\n", false, false) };

        folder = isRoot ? checkout : checkout.getChildFile (version.subdir);
    }

    if (! folder.isDirectory())
        return { "the source has no folder " + (version.isHosted ? "hosted/" + entry.name : version.subdir) };

    if (folder.getFileName() != entry.name)
        return { "the folder of the source is " + folder.getFileName() + ": the folder of a module has the name of the module" };

    const auto report = checkCliModule (folder);
    StringArray problems;

    for (const auto& problem : report.problems)
        problems.add ("the source: " + problem);

    const auto& declaration = report.declaration;

    if (declaration.get ("version") != version.version)
        problems.add ("the source is the version " + declaration.get ("version"));

    if (declaration.get ("license") != version.license)
        problems.add ("the source has the license " + declaration.get ("license"));

    if (report.treeHash.isNotEmpty() && report.treeHash != version.treeHash)
        problems.add ("the source has the tree hash " + report.treeHash);

    StringArray listed;
    for (const auto& dependency : version.dependencies)
        listed.add (dependency.name);

    auto needed = declaration.getDependencies();
    needed.sort (false);
    listed.sort (false);

    if (needed != listed)
        problems.add ("the source depends on " + (needed.isEmpty() ? String ("nothing") : needed.joinIntoString (", ")));

    if (report.manifest.isModule() && report.manifest.moduleInfo["cmake"].toString() != version.cmake)
        problems.add ("the source has " + (report.manifest.moduleInfo["cmake"].toString().isEmpty() ? String ("no CMake file") : "the CMake file " + report.manifest.moduleInfo["cmake"].toString()));

    return problems;
}

/** Checks a version against the releases of the framework: the newest it supports has what it needs. */
StringArray checkFramework (const CliRegistry& registry, const CliRegistryVersion& version, const std::vector<CliFrameworkRelease>& releases)
{
    const auto range = CliVersionRange::parse (version.frameworkRange);

    const auto release = std::find_if (releases.begin(), releases.end(), [&range] (const CliFrameworkRelease& candidate)
    {
        return range.has_value() && range->matches (*CliVersion::parse (candidate.version));
    });

    if (release == releases.end())
        return { "yup: no release of YUP is in the range " + version.frameworkRange };

    StringArray problems;

    for (const auto& dependency : version.dependencies)
    {
        if (registry.findModule (dependency.name) != nullptr)
            continue;

        if (! release->modules.contains (dependency.name))
            problems.add ("dependencies." + dependency.name + " is neither a module of this registry nor of YUP " + release->version);
        else if (dependency.range.isNotEmpty())
            problems.add ("dependencies." + dependency.name + " is a module of YUP: it takes no range");
    }

    return problems;
}

//==============================================================================
/** What a change of a registry does, compared with the state it starts from. */
struct Change
{
    /** The commit the change starts from. */
    String base;

    StringArray vendors, modules, newVendors, changedOwners, newModules, outside;
    std::vector<std::pair<String, String>> newVersions, yanked;

    /** Why a maintainer of the registry has to approve it: empty when it merges by itself. */
    StringArray reasons;

    bool isNewVersion (const String& name, const String& version) const
    {
        return std::find (newVersions.begin(), newVersions.end(), std::pair { name, version }) != newVersions.end();
    }
};

/** A list of a YAML file as it was when the change started, or nothing. */
StringArray readListAtBase (const File& root, const String& base, const String& path, const char* key)
{
    StringArray items;
    var document;

    if (const auto text = runGit (root, { "show", base + ":" + path }); text.wasOk() && YAML::parse (text.getReference(), document).wasOk())
        if (const auto* list = document[Identifier (key)].getArray())
            for (const auto& item : *list)
                items.add (item.toString());

    return items;
}

/** A version file without the one key that can change after it is published. */
String withoutYanked (const String& yamlText)
{
    var document;

    if (YAML::parse (yamlText, document).failed())
        return {};

    if (auto* object = document.getDynamicObject())
        object->removeProperty ("yanked");

    return JSON::toString (document);
}

CliOutcome<Change> readChange (const CliRegistry& registry, const String& baseReference, const String& author, StringArray& problems)
{
    const auto& root = registry.root;
    const auto mergeBase = runGit (root, { "merge-base", baseReference, "HEAD" });

    if (mergeBase.failed())
        return CliError { CliErrorCode::notFound, "the registry has no history shared with " + baseReference, mergeBase.getErrorMessage(), {} };

    Change change;
    change.base = mergeBase.getReference().trim();

    const auto changed = runGit (root, { "diff", "--name-status", "--no-renames", change.base });
    const auto untracked = runGit (root, { "ls-files", "--others", "--exclude-standard" });

    if (changed.failed() || untracked.failed())
        return CliError { CliErrorCode::internal, "the changes of the registry can't be listed", changed.failed() ? changed.getErrorMessage() : untracked.getErrorMessage(), {} };

    auto lines = StringArray::fromLines (changed.getReference());

    for (const auto& path : StringArray::fromLines (untracked.getReference()))
        lines.add ("A\t" + path);

    for (const auto& line : lines)
    {
        const auto status = line.substring (0, 1);
        const auto path = line.fromFirstOccurrenceOf ("\t", false, false).trim();
        const auto parts = StringArray::fromTokens (path, "/", {});
        const auto isAdded = status == "A";
        const auto isRemoved = status == "D";

        if (path.isEmpty())
            continue;

        if (parts.size() == 3 && parts[0] == "registry" && parts[1] == "vendors" && path.endsWith (".yaml"))
        {
            const auto id = parts[2].upToLastOccurrenceOf (".yaml", false, false);
            change.vendors.addIfNotAlreadyThere (id);

            if (isAdded)
                change.newVendors.add (id);
            else if (isRemoved)
                problems.add (path + ": a vendor is never removed");
            else if (const auto* vendor = registry.findVendor (id); vendor != nullptr && vendor->owners != readListAtBase (root, change.base, path, "owners"))
                change.changedOwners.add (id);
        }
        else if (parts.size() >= 4 && parts[0] == "registry" && parts[1] == "modules")
        {
            const auto& name = parts[2];
            change.vendors.addIfNotAlreadyThere (getVendorOf (name));
            change.modules.addIfNotAlreadyThere (name);

            if (parts[3] == "module.yaml" && isAdded)
                change.newModules.add (name);
            else if (parts[3] == "module.yaml" && isRemoved)
                problems.add (path + ": a module is never removed");

            if (parts.size() != 5 || parts[3] != "versions" || ! path.endsWith (".yaml"))
                continue;

            const auto version = parts[4].upToLastOccurrenceOf (".yaml", false, false);

            if (isAdded)
                change.newVersions.push_back ({ name, version });
            else if (isRemoved)
                problems.add (path + ": a published version is never removed");
            else if (const auto before = runGit (root, { "show", change.base + ":" + path }); before.failed() || withoutYanked (before.getReference()) != withoutYanked (root.getChildFile (path).loadFileAsString()))
                problems.add (path + ": a published version never changes, except for yanked");
            else
                change.yanked.push_back ({ name, version });
        }
        else if (parts.size() >= 3 && parts[0] == "hosted")
        {
            change.vendors.addIfNotAlreadyThere (getVendorOf (parts[1]));
            change.modules.addIfNotAlreadyThere (parts[1]);
        }
        else
        {
            change.outside.add (path);
        }
    }

    if (change.vendors.size() > 1)
        problems.add ("the change touches the entries of more than one vendor: " + change.vendors.joinIntoString (", "));

    // ==== What the maintainer who approves it has to look at. Nothing is merged without one: a version
    // that was fine can be followed by one that is not, so every publish is read
    for (const auto& vendor : change.newVendors)
        change.reasons.add ("a new vendor: " + vendor);

    for (const auto& vendor : change.changedOwners)
        change.reasons.add ("the owners of " + vendor + " change");

    for (const auto& name : change.newModules)
        change.reasons.add ("a new module: " + name);

    for (const auto& [name, version] : change.newVersions)
    {
        const auto* entry = registry.findModule (name);
        const auto* added = entry != nullptr ? entry->findVersion (version) : nullptr;

        change.reasons.add ("a new version: " + name + " " + version);

        const auto hadCmake = entry != nullptr && std::any_of (entry->versions.begin(), entry->versions.end(), [&] (const CliRegistryVersion& other)
        {
            return other.cmake.isNotEmpty() && ! change.isNewVersion (name, other.version);
        });

        if (added != nullptr && added->cmake.isNotEmpty() && ! hadCmake && ! change.reasons.contains ("the first version of " + name + " with CMake code"))
            change.reasons.add ("the first version of " + name + " with CMake code");
    }

    for (const auto& [name, version] : change.yanked)
        change.reasons.add ("whether " + name + " " + version + " is yanked changes");

    if (! change.outside.isEmpty())
        change.reasons.add ("changes outside registry/ and hosted/: " + change.outside.joinIntoString (", "));

    // Who owns what is read from the state the change starts from, never from the change
    if (author.isNotEmpty())
    {
        const auto isOwner = ! change.vendors.isEmpty() && std::all_of (change.vendors.begin(), change.vendors.end(), [&] (const String& vendor)
        {
            return readListAtBase (root, change.base, "registry/vendors/" + vendor + ".yaml", "owners").contains (author, true);
        });

        const auto isMaintainer = change.vendors.size() == 1 && ! change.modules.isEmpty() && std::all_of (change.modules.begin(), change.modules.end(), [&] (const String& name)
        {
            return readListAtBase (root, change.base, "registry/modules/" + name + "/module.yaml", "maintainers").contains (author, true);
        });

        const auto touchesVendor = std::any_of (lines.begin(), lines.end(), [] (const String& line)
        {
            return line.fromFirstOccurrenceOf ("\t", false, false).startsWith ("registry/vendors/");
        });

        if (! isOwner && (! isMaintainer || touchesVendor))
            change.reasons.add (author + " is neither an owner of the vendor nor a maintainer of every module that changes");
    }

    return change;
}

var describeChange (const Change& change)
{
    return makeCliObject ({ { "base", change.base },
                            { "vendors", change.vendors },
                            { "newVendors", change.newVendors },
                            { "newModules", change.newModules },
                            { "newVersions", describeVersions (change.newVersions) },
                            { "yanked", describeVersions (change.yanked) },
                            { "outside", change.outside },
                            { "needsMaintainer", true },
                            { "reasons", change.reasons } });
}

//==============================================================================

CliResult runValidate (const CliContext& context)
{
    auto arguments = context.arguments;
    String baseReference, author;

    for (const auto& [option, value] : { std::pair { "--base", &baseReference }, std::pair { "--author", &author } })
    {
        if (! arguments.containsOption (option))
            continue;

        *value = arguments.removeValueForOption (option).value_or (String());

        if (value->isEmpty())
            return CliResult::fail (CliErrorCode::usage, String (option) + " takes a value");
    }

    if (author.isNotEmpty() && baseReference.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "--author needs --base: who can change what is read from where the change starts");

    const auto root = findRegistryRoot (arguments, "registry validate");
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto registry = CliRegistry::read (*root.value);
    auto problems = registry.problems;

    std::optional<Change> change;

    if (baseReference.isNotEmpty())
    {
        if (! isCliGitAvailable())
            return CliResult::fail (CliErrorCode::toolchainMissing, "git is needed to compare the registry with " + baseReference, "install git, or set YUP_GIT to its executable");

        const auto read = readChange (registry, baseReference, author, problems);
        if (read.failed())
            return CliResult::fail (*read.error);

        change = *read.value;
    }

    // ==== What needs the network: the releases of the framework and the sources. A change only has its new versions checked
    StringArray verified;
    Array<var> builds;
    const auto isOffline = context.options.offline || ! isCliGitAvailable();

    if (! isOffline && problems.isEmpty())
    {
        const auto releases = listCliFrameworkReleases (getCliFrameworkRepository());
        if (releases.failed())
            return CliResult::fail (CliErrorCode::network, "can't list the releases of YUP: " + releases.getErrorMessage());

        for (const auto& entry : registry.modules)
        {
            const auto isNewModule = ! change.has_value() || change->newModules.contains (entry.name);

            for (const auto& release : releases.getReference())
            {
                if (isNewModule && release.modules.contains (entry.name))
                {
                    problems.add ("registry/modules/" + entry.name + "/module.yaml: " + entry.name + " is a module of YUP " + release.version + ": the name is reserved");
                    break;
                }
            }

            for (const auto& version : entry.versions)
            {
                const auto isNew = change.has_value() && change->isNewVersion (entry.name, version.version);

                if (change.has_value() && ! isNew)
                    continue;

                auto found = checkFramework (registry, version, releases.getReference());
                found.addArray (checkSource (registry, entry, version, isNew));

                for (const auto& problem : found)
                    problems.add (getVersionPath (entry.name, version.version) + ": " + problem);

                if (! found.isEmpty())
                    continue;

                verified.add (entry.name + " " + version.version);

                // What the checks of a change build: the new version, with the oldest and the newest release of the framework it supports
                StringArray supported;
                const auto range = CliVersionRange::parse (version.frameworkRange);

                for (const auto& release : releases.getReference())
                    if (range.has_value() && range->matches (*CliVersion::parse (release.version)))
                        supported.add (release.version);

                if (isNew && ! supported.isEmpty())
                {
                    StringArray frameworks { supported[supported.size() - 1].toRawUTF8() };
                    frameworks.addIfNotAlreadyThere (supported[0]);

                    DynamicObject::Ptr build = new DynamicObject();
                    build->setProperty ("module", entry.name);
                    build->setProperty ("version", version.version);
                    build->setProperty ("platforms", version.platforms);
                    build->setProperty ("yup", frameworks);

                    // What a reviewer compares: the sources of the version, and the ones of the version published before it
                    if (version.isHosted)
                        build->setProperty ("hosted", true);
                    else
                        build->setProperty ("source", makeCliObject ({ { "git", version.git }, { "commit", version.commit }, { "subdir", version.subdir } }));

                    const auto previous = std::find_if (entry.versions.begin(), entry.versions.end(), [&] (const CliRegistryVersion& other)
                    {
                        return ! change->isNewVersion (entry.name, other.version) && *CliVersion::parse (other.version) < *CliVersion::parse (version.version);
                    });

                    if (previous != entry.versions.end())
                        build->setProperty ("previous", previous->isHosted ? makeCliObject ({ { "version", previous->version } })
                                                                             : makeCliObject ({ { "version", previous->version }, { "git", previous->git }, { "commit", previous->commit } }));

                    builds.add (var (build.get()));
                }
            }
        }
    }

    if (! problems.isEmpty())
        return failWithProblems (problems);

    int numVersions = 0;
    for (const auto& entry : registry.modules)
        numVersions += static_cast<int> (entry.versions.size());

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("root", root.value->getFullPathName());
    data->setProperty ("vendors", static_cast<int> (registry.vendors.size()));
    data->setProperty ("modules", static_cast<int> (registry.modules.size()));
    data->setProperty ("versions", numVersions);
    data->setProperty ("verified", verified);

    String text;
    text << "The registry is valid: " << String (registry.vendors.size()) << (registry.vendors.size() == 1 ? " vendor, " : " vendors, ")
         << String (registry.modules.size()) << (registry.modules.size() == 1 ? " module, " : " modules, ")
         << String (numVersions) << (numVersions == 1 ? " version" : " versions");

    if (! verified.isEmpty())
        text << "\nChecked the sources of " << verified.joinIntoString (", ");

    if (change.has_value())
    {
        data->setProperty ("change", describeChange (*change));
        data->setProperty ("builds", builds);

        text << (change->reasons.isEmpty() ? "\nThe change needs the approval of a maintainer" : "\nThe change needs the approval of a maintainer, who looks at:");

        for (const auto& reason : change->reasons)
            text << "\n  " << reason;
    }

    auto result = CliResult::ok (var (data.get()), text);

    if (isOffline)
        result.warn ("not_fetched", "the sources and the releases of YUP were not checked: that needs git and the network");

    return result;
}

//==============================================================================

bool writeJson (const File& file, const var& value)
{
    const auto text = JSON::toString (value, JSON::FormatOptions().withSpacing (JSON::Spacing::multiLine)).replace ("\r\n", "\n") + "\n";
    return file.getParentDirectory().createDirectory().wasOk() && file.replaceWithText (text, false, false, "\n");
}

const StringArray buildPlatforms { "mac", "ios", "windows", "linux", "android", "wasm" };

File getBuildResultsFile (const File& buildsFolder, const String& name, const String& version)
{
    return buildsFolder.getChildFile (name).getChildFile (version + ".json");
}

/** The builds recorded for a version: the results of builds/<name>/<version>.json, or none. */
Array<var> readBuildResults (const File& buildsFolder, const String& name, const String& version)
{
    const auto file = getBuildResultsFile (buildsFolder, name, version);
    const auto document = file.existsAsFile() ? JSON::parse (file) : var();
    const auto* results = document["results"].getArray();

    return results != nullptr ? *results : Array<var>();
}

/** The framework releases a version was built with successfully on each platform. */
var readVerifiedPlatforms (const File& buildsFolder, const String& name, const String& version)
{
    DynamicObject::Ptr verified = new DynamicObject();
    const auto results = readBuildResults (buildsFolder, name, version);

    for (const auto& platform : buildPlatforms)
    {
        StringArray releases;

        for (const auto& result : results)
            if (result["platform"].toString() == platform && static_cast<bool> (result["ok"]) && CliVersion::parse (result["yup"].toString()).has_value())
                releases.addIfNotAlreadyThere (result["yup"].toString());

        std::sort (releases.begin(), releases.end(), [] (const String& first, const String& second)
        {
            return *CliVersion::parse (first) < *CliVersion::parse (second);
        });

        if (! releases.isEmpty())
            verified->setProperty (platform, releases);
    }

    return var (verified.get());
}

/** Takes --builds out of the arguments: the folder of the build results, builds/ of the registry when it is not given. */
CliOutcome<String> takeBuildsPath (ArgumentList& arguments)
{
    if (! arguments.containsOption ("--builds"))
        return String();

    const auto path = arguments.removeValueForOption ("--builds").value_or (String());

    if (path.isEmpty())
        return CliError { CliErrorCode::usage, "--builds takes a value", {}, {} };

    return path;
}

/** Tells the builds the newest version of each module has no result for: on each of its platforms, with the oldest and
    the newest release of the framework it supports. A new release of the framework is a build that is missing.
*/
CliResult runBuilds (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto listsAll = arguments.removeOptionIfFound ("--all");
    const auto buildsPath = takeBuildsPath (arguments);

    if (buildsPath.failed())
        return CliResult::fail (*buildsPath.error);

    const auto root = findRegistryRoot (arguments, "registry builds");
    if (root.failed())
        return CliResult::fail (*root.error);

    if (context.options.offline || ! isCliGitAvailable())
        return CliResult::fail (CliErrorCode::network, "the releases of YUP can't be listed without git and the network");

    const auto registry = CliRegistry::read (*root.value);
    if (! registry.problems.isEmpty())
        return failWithProblems (registry.problems);

    const auto releases = listCliFrameworkReleases (getCliFrameworkRepository());
    if (releases.failed())
        return CliResult::fail (CliErrorCode::network, "can't list the releases of YUP: " + releases.getErrorMessage());

    const auto buildsFolder = buildsPath.value->isNotEmpty() ? File::getCurrentWorkingDirectory().getChildFile (*buildsPath.value) : root.value->getChildFile ("builds");

    Array<var> builds;
    StringArray lines;
    int numRecorded = 0;

    for (const auto& entry : registry.modules)
    {
        const auto* version = entry.findLatest();
        const auto range = version != nullptr ? CliVersionRange::parse (version->frameworkRange) : std::nullopt;

        if (! range.has_value())
            continue;

        // The releases are listed newest first
        StringArray frameworks;

        for (const auto& release : releases.getReference())
            if (range->matches (*CliVersion::parse (release.version)))
                frameworks.add (release.version);

        if (frameworks.size() > 2)
            frameworks.removeRange (1, frameworks.size() - 2);

        const auto results = readBuildResults (buildsFolder, entry.name, version->version);

        for (const auto& platform : version->platforms)
        {
            for (int i = frameworks.size(); --i >= 0;)
            {
                const auto isRecorded = std::any_of (results.begin(), results.end(), [&] (const var& result)
                {
                    return result["platform"].toString() == platform && result["yup"].toString() == frameworks[i];
                });

                if (isRecorded && ! listsAll)
                {
                    ++numRecorded;
                    continue;
                }

                builds.add (makeCliObject ({ { "module", entry.name }, { "version", version->version }, { "platform", platform }, { "yup", frameworks[i] } }));
                lines.add ("  " + entry.name + " " + version->version + " on " + platform + " with YUP " + frameworks[i]);
            }
        }
    }

    return CliResult::ok (makeCliObject ({ { "builds", builds }, { "recorded", numRecorded } }),
                          builds.isEmpty() ? String ("Every build has its result")
                                           : String (builds.size()) + (builds.size() == 1 ? " build to run:\n" : " builds to run:\n") + lines.joinIntoString ("\n"));
}

/** Writes the result of a build in builds/<name>/<version>.json, in the place of the one of the same platform and release. */
CliResult runRecord (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto buildsPath = takeBuildsPath (arguments);

    if (buildsPath.failed())
        return CliResult::fail (*buildsPath.error);

    String name, versionText, platform, framework, outcome, run, date;

    for (const auto& [option, value] : { std::pair { "--module", &name }, std::pair { "--module-version", &versionText }, std::pair { "--platform", &platform }, std::pair { "--yup", &framework }, std::pair { "--result", &outcome }, std::pair { "--run", &run }, std::pair { "--date", &date } })
    {
        if (! arguments.containsOption (option))
            continue;

        *value = arguments.removeValueForOption (option).value_or (String());

        if (value->isEmpty())
            return CliResult::fail (CliErrorCode::usage, String (option) + " takes a value");
    }

    if (name.isEmpty() || versionText.isEmpty() || platform.isEmpty() || framework.isEmpty() || outcome.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup registry record needs --module, --module-version, --platform, --yup and --result", "run 'yup help registry record'");

    if (outcome != "ok" && outcome != "failed")
        return CliResult::fail (CliErrorCode::usage, "--result takes ok or failed");

    if (run.isNotEmpty() && ! run.startsWith ("https://"))
        return CliResult::fail (CliErrorCode::usage, "--run takes the https:// address of the run that built");

    if (date.isEmpty())
    {
        const auto now = static_cast<std::time_t> (Time::getCurrentTime().toMilliseconds() / 1000);
        char today[16] = {};
        std::strftime (today, sizeof (today), "%Y-%m-%d", std::gmtime (&now));
        date = today;
    }

    if (date.length() != 10 || ! date.containsOnly ("0123456789-"))
        return CliResult::fail (CliErrorCode::usage, "--date takes a date such as 2026-12-15");

    const auto root = findRegistryRoot (arguments, "registry record");
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto registry = CliRegistry::read (*root.value);
    if (! registry.problems.isEmpty())
        return failWithProblems (registry.problems);

    // What is recorded is a build this registry asks for: a result is written by a program, from what a run tells
    const auto* entry = registry.findModule (name);
    const auto* version = entry != nullptr ? entry->findVersion (versionText) : nullptr;

    if (version == nullptr)
        return CliResult::fail (CliErrorCode::notFound, "the registry has no " + name + " " + versionText);

    if (! version->platforms.contains (platform))
        return CliResult::fail (CliErrorCode::usage, name + " " + versionText + " does not support " + platform, "its platforms are " + version->platforms.joinIntoString (", "));

    const auto range = CliVersionRange::parse (version->frameworkRange);
    const auto release = CliVersion::parse (framework);

    if (! release.has_value() || ! range.has_value() || ! range->matches (*release))
        return CliResult::fail (CliErrorCode::usage, name + " " + versionText + " does not support YUP " + framework, "it supports " + version->frameworkRange);

    const auto buildsFolder = buildsPath.value->isNotEmpty() ? File::getCurrentWorkingDirectory().getChildFile (*buildsPath.value) : root.value->getChildFile ("builds");

    DynamicObject::Ptr recorded = new DynamicObject();
    recorded->setProperty ("platform", platform);
    recorded->setProperty ("yup", framework);
    recorded->setProperty ("ok", outcome == "ok");
    recorded->setProperty ("date", date);

    if (run.isNotEmpty())
        recorded->setProperty ("run", run);

    std::vector<var> results { var (recorded.get()) };

    for (const auto& result : readBuildResults (buildsFolder, name, versionText))
        if (result["platform"].toString() != platform || result["yup"].toString() != framework)
            results.push_back (result);

    // In the order of the platforms, then of the releases, so that a file only changes where a result does
    std::stable_sort (results.begin(), results.end(), [] (const var& first, const var& second)
    {
        const auto firstPlatform = buildPlatforms.indexOf (first["platform"].toString());
        const auto secondPlatform = buildPlatforms.indexOf (second["platform"].toString());

        if (firstPlatform != secondPlatform)
            return firstPlatform < secondPlatform;

        const auto firstRelease = CliVersion::parse (first["yup"].toString());
        const auto secondRelease = CliVersion::parse (second["yup"].toString());

        return firstRelease.has_value() && secondRelease.has_value() && *firstRelease < *secondRelease;
    });

    Array<var> written;
    for (const auto& result : results)
        written.add (result);

    const auto file = getBuildResultsFile (buildsFolder, name, versionText);

    if (! writeJson (file, makeCliObject ({ { "module", name }, { "version", versionText }, { "results", written } })))
        return CliResult::fail (CliErrorCode::internal, "can't write " + file.getFullPathName());

    return CliResult::ok (makeCliObject ({ { "file", file.getFullPathName() }, { "result", var (recorded.get()) } }),
                          "Recorded that " + name + " " + versionText + (outcome == "ok" ? " builds on " : " does not build on ") + platform + " with YUP " + framework);
}

CliResult runBuildIndex (const CliContext& context)
{
    auto arguments = context.arguments;
    String outputPath, buildsPath, repository, name, website;

    for (const auto& [option, value] : { std::pair { "--output", &outputPath }, std::pair { "--builds", &buildsPath }, std::pair { "--repository", &repository }, std::pair { "--name", &name }, std::pair { "--website", &website } })
    {
        if (! arguments.containsOption (option))
            continue;

        *value = arguments.removeValueForOption (option).value_or (String());

        if (value->isEmpty())
            return CliResult::fail (CliErrorCode::usage, String (option) + " takes a value");
    }

    if (outputPath.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup registry build-index needs --output <dir>, the folder of the index", "run 'yup help registry build-index'");

    const auto root = findRegistryRoot (arguments, "registry build-index");
    if (root.failed())
        return CliResult::fail (*root.error);

    if (! isCliGitAvailable())
        return CliResult::fail (CliErrorCode::toolchainMissing, "git is needed to read the history of the registry", "install git, or set YUP_GIT to its executable");

    if (context.options.offline)
        return CliResult::fail (CliErrorCode::network, "the releases of YUP can't be listed offline");

    const auto workingFolder = File::getCurrentWorkingDirectory();
    const auto output = workingFolder.getChildFile (outputPath);
    const auto buildsFolder = buildsPath.isNotEmpty() ? workingFolder.getChildFile (buildsPath) : root.value->getChildFile ("builds");

    if (output.existsAsFile() || (output.getNumberOfChildFiles (File::findFilesAndDirectories) > 0 && ! output.getChildFile ("config.json").existsAsFile()))
        return CliResult::fail (CliErrorCode::usage, output.getFullPathName() + " is not empty and is not an index");

    // Hosted sources are fetched from the registry itself, which is where it is cloned from
    if (repository.isEmpty())
        if (const auto origin = runGit (*root.value, { "config", "--get", "remote.origin.url" }); origin.wasOk())
            repository = origin.getReference().trim();

    // Anyone fetches what the index points to: git@host:owner/name.git is https://host/owner/name.git
    if (repository.startsWith ("git@") && repository.containsChar (':'))
        repository = "https://" + repository.fromFirstOccurrenceOf ("@", false, false).replaceCharacter (':', '/');

    if (repository.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "the registry has no remote named origin", "--repository <url> tells where the registry is cloned from");

    if (name.isEmpty())
        name = repository.trimCharactersAtEnd ("/").fromLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf (".git", false, false);

    const auto registry = CliRegistry::read (*root.value);
    auto problems = registry.problems;

    const auto releases = listCliFrameworkReleases (getCliFrameworkRepository());
    if (releases.failed())
        return CliResult::fail (CliErrorCode::network, "can't list the releases of YUP: " + releases.getErrorMessage());

    // ==== Every module, with all its versions
    struct Asset
    {
        File source;
        String path;
    };

    std::vector<std::pair<String, var>> documents;
    std::vector<Asset> assets;
    Array<var> summaries;
    int numVersions = 0;

    for (const auto& entry : registry.modules)
    {
        const auto folder = root.value->getChildFile ("registry/modules").getChildFile (entry.name);
        const auto* vendor = registry.findVendor (entry.vendor);
        const auto* latest = entry.findLatest();

        Array<var> versions;
        String updated;

        for (const auto& version : entry.versions)
        {
            const auto path = getVersionPath (entry.name, version.version);
            const auto [commit, date] = findCommitThatAdded (*root.value, path);

            if (commit.isEmpty())
            {
                problems.add (path + ": the version is not committed, and the index is built from the history of the registry");
                continue;
            }

            if (&version == latest)
                updated = date;

            DynamicObject::Ptr dependencies = new DynamicObject();
            for (const auto& dependency : version.dependencies)
                dependencies->setProperty (dependency.name, dependency.range.isNotEmpty() ? var (dependency.range) : var());

            DynamicObject::Ptr object = new DynamicObject();
            object->setProperty ("version", version.version);
            object->setProperty ("published", date);
            object->setProperty ("source", version.isHosted ? makeCliObject ({ { "git", repository }, { "commit", commit }, { "subdir", "hosted/" + entry.name } })
                                                            : makeCliObject ({ { "git", version.git }, { "commit", version.commit }, { "subdir", version.subdir } }));
            object->setProperty ("treeHash", version.treeHash);
            object->setProperty ("license", version.license);
            object->setProperty ("yup", version.frameworkRange);
            object->setProperty ("dependencies", var (dependencies.get()));
            object->setProperty ("platforms", makeCliObject ({ { "declared", version.platforms }, { "verified", readVerifiedPlatforms (buildsFolder, entry.name, version.version) } }));

            if (version.cmake.isNotEmpty())
                object->setProperty ("cmake", version.cmake);

            if (version.yanked.isNotEmpty())
                object->setProperty ("yanked", version.yanked);

            versions.add (var (object.get()));
            ++numVersions;
        }

        if (versions.isEmpty() || vendor == nullptr)
            continue;

        const auto addAsset = [&] (const String& path)
        {
            const auto asset = "assets/" + entry.name + "/" + path.fromLastOccurrenceOf ("/", false, false);
            assets.push_back ({ folder.getChildFile (path), asset });
            return asset;
        };

        auto maintainers = vendor->owners;
        for (const auto& maintainer : entry.maintainers)
            maintainers.addIfNotAlreadyThere (maintainer);

        DynamicObject::Ptr vendorObject = new DynamicObject();
        vendorObject->setProperty ("id", vendor->id);
        vendorObject->setProperty ("name", vendor->name);

        if (vendor->url.isNotEmpty())
            vendorObject->setProperty ("url", vendor->url);

        DynamicObject::Ptr links = new DynamicObject();
        for (const auto& [key, link] : { std::pair { "homepage", entry.homepage }, std::pair { "repository", entry.repository }, std::pair { "documentation", entry.documentation } })
            if (link.isNotEmpty())
                links->setProperty (key, link);

        DynamicObject::Ptr images = new DynamicObject();

        if (entry.icon.isNotEmpty())
            images->setProperty ("icon", addAsset (entry.icon));

        if (entry.cover.isNotEmpty())
            images->setProperty ("cover", addAsset (entry.cover));

        if (! entry.screenshots.isEmpty())
        {
            StringArray screenshots;
            for (const auto& screenshot : entry.screenshots)
                screenshots.add (addAsset (screenshot));

            images->setProperty ("screenshots", screenshots);
        }

        DynamicObject::Ptr document = new DynamicObject();
        document->setProperty ("index", 1);
        document->setProperty ("name", entry.name);
        document->setProperty ("vendor", var (vendorObject.get()));
        document->setProperty ("summary", entry.summary);
        document->setProperty ("categories", entry.categories);
        document->setProperty ("keywords", entry.keywords);

        if (latest != nullptr)
            document->setProperty ("latest", latest->version);

        if (links->getProperties().size() > 0)
            document->setProperty ("links", var (links.get()));

        document->setProperty ("maintainers", maintainers);

        if (entry.hasReadme)
            document->setProperty ("readme", addAsset ("README.md"));

        if (images->getProperties().size() > 0)
            document->setProperty ("images", var (images.get()));

        if (entry.deprecated.isNotEmpty())
            document->setProperty ("deprecated", entry.deprecated);

        document->setProperty ("versions", versions);
        documents.push_back ({ "modules/" + entry.name + ".json", var (document.get()) });

        // A module that only has yanked versions is not found by a search, and keeps resolving the locks that have it
        if (latest == nullptr || updated.isEmpty())
            continue;

        DynamicObject::Ptr summary = new DynamicObject();
        summary->setProperty ("name", entry.name);
        summary->setProperty ("vendor", entry.vendor);
        summary->setProperty ("summary", entry.summary);
        summary->setProperty ("categories", entry.categories);
        summary->setProperty ("keywords", entry.keywords);
        summary->setProperty ("latest", latest->version);
        summary->setProperty ("yup", latest->frameworkRange);
        summary->setProperty ("platforms", latest->platforms);
        summary->setProperty ("license", latest->license);
        summary->setProperty ("updated", updated);

        if (latest->cmake.isNotEmpty())
            summary->setProperty ("cmake", true);

        // A list of modules shows their icons without reading each module
        if (images->hasProperty ("icon"))
            summary->setProperty ("icon", images->getProperty ("icon"));

        if (entry.deprecated.isNotEmpty())
            summary->setProperty ("deprecated", entry.deprecated);

        summaries.add (var (summary.get()));
    }

    if (! problems.isEmpty())
        return failWithProblems (problems);

    // ==== The other documents
    const auto now = std::time (nullptr);
    char generated[32] = {};
    std::strftime (generated, sizeof (generated), "%Y-%m-%dT%H:%M:%SZ", std::gmtime (&now));

    DynamicObject::Ptr config = new DynamicObject();
    config->setProperty ("index", 1);
    config->setProperty ("name", name);
    config->setProperty ("repository", repository);

    if (website.isNotEmpty())
        config->setProperty ("website", website);

    config->setProperty ("minimumCli", cliIndexMinimumVersion);
    config->setProperty ("generated", String (generated));

    Array<var> releaseObjects;
    for (const auto& release : releases.getReference())
        releaseObjects.add (makeCliObject ({ { "version", release.version }, { "tag", release.tag }, { "commit", release.commit }, { "modules", release.modules } }));

    documents.push_back ({ "config.json", var (config.get()) });
    documents.push_back ({ "modules.json", makeCliObject ({ { "index", 1 }, { "modules", summaries } }) });
    documents.push_back ({ "yup.json", makeCliObject ({ { "index", 1 }, { "repository", getCliFrameworkRepository() }, { "releases", releaseObjects } }) });

    // ==== Write the index, without what an index built before left there
    output.getChildFile ("modules").deleteRecursively();
    output.getChildFile ("assets").deleteRecursively();

    auto wasWritten = output.createDirectory().wasOk();

    for (const auto& [path, document] : documents)
        wasWritten = wasWritten && writeJson (output.getChildFile (path), document);

    for (const auto& [source, path] : assets)
        wasWritten = wasWritten && output.getChildFile (path).getParentDirectory().createDirectory().wasOk() && source.copyFileTo (output.getChildFile (path));

    if (! wasWritten)
        return CliResult::fail (CliErrorCode::internal, "can't write the index in " + output.getFullPathName());

    return CliResult::ok (makeCliObject ({ { "output", output.getFullPathName() },
                                           { "modules", static_cast<int> (documents.size()) - 3 },
                                           { "versions", numVersions },
                                           { "releases", static_cast<int> (releases.getReference().size()) } }),
                          "Wrote the index of " + String (documents.size() - 3) + (documents.size() == 4 ? " module and " : " modules and ")
                              + String (numVersions) + (numVersions == 1 ? " version to " : " versions to ") + output.getFullPathName());
}

} // namespace

//==============================================================================

CliCommand makeCliRegistryBuildIndexCommand()
{
    return { "registry build-index", "[<dir>]", "Writes the index of a registry: the static files the tool and the website read",
             { { "--output", "<dir>", "The folder of the index, such as index/v1" },
               { "--builds", "<dir>", "The folder of the build results, builds/ of the registry otherwise" },
               { "--repository", "<url>", "Where the registry is cloned from, its remote origin otherwise" },
               { "--name", "<name>", "The name of the registry, the one of its repository otherwise" },
               { "--website", "<url>", "The website of the registry" } },
             runBuildIndex };
}

CliCommand makeCliRegistryBuildsCommand()
{
    return { "registry builds", "[<dir>]", "Lists the builds the newest version of each module has no result for: its platforms, with the oldest and the newest YUP it supports",
             { { "--builds", "<dir>", "The folder of the build results, builds/ of the registry otherwise" },
               { "--all", "", "List the builds that have a result too" } },
             runBuilds };
}

CliCommand makeCliRegistryRecordCommand()
{
    return { "registry record", "[<dir>]", "Writes the result of a build of a version in the build results of a registry",
             { { "--builds", "<dir>", "The folder of the build results, builds/ of the registry otherwise" },
               { "--module", "<name>", "The module that was built" },
               { "--module-version", "<version>", "Its version" },
               { "--platform", "<name>", "The platform it was built on" },
               { "--yup", "<version>", "The release of YUP it was built with" },
               { "--result", "<ok|failed>", "Whether it built" },
               { "--run", "<url>", "The run that built it" },
               { "--date", "<date>", "The day it was built, today otherwise" } },
             runRecord };
}

CliCommand makeCliRegistryValidateCommand()
{
    return { "registry validate", "[<dir>]", "Checks the entries of a registry, their sources, and what a change does to it",
             { { "--base", "<ref>", "Check the change since that branch or commit too: add only, one vendor, who has to approve it" },
               { "--author", "<login>", "The GitHub login of who makes the change, to tell whether it owns what it changes" } },
             runValidate };
}
