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
#include "yup_CliIndex.h"
#include "yup_CliProject.h"
#include "yup_CliResolver.h"
#include "yup_CliVersion.h"

#include <algorithm>

using namespace yup;

namespace
{

/** The index of the default registry: the one of the manifest of the project when it replaces it, the marketplace otherwise. */
CliIndex openIndex (const CliContext& context)
{
    String location;

    if (const auto root = findCliProjectRoot (File::getCurrentWorkingDirectory()))
        if (const auto manifest = readCliProjectManifest (*root); ! manifest.failed())
            location = manifest.value->registries["default"];

    return CliIndex (location.isNotEmpty() ? location : getCliDefaultRegistry(), context.options.offline);
}

String joinList (const var& list)
{
    StringArray items;

    if (const auto* array = list.getArray())
        for (const auto& item : *array)
            items.add (item.toString());

    return items.joinIntoString (", ");
}

const CliLockPackage* findPackage (const CliLock& lock, const String& name)
{
    for (const auto& package : lock.packages)
        if (package.name == name)
            return &package;

    return nullptr;
}

//==============================================================================

CliResult runSearch (const CliContext& context)
{
    auto arguments = context.arguments;
    String category, platform, limitText;

    for (const auto& [option, value] : { std::pair { "--category", &category }, std::pair { "--platform", &platform }, std::pair { "--limit", &limitText } })
    {
        if (! arguments.containsOption (option))
            continue;

        *value = arguments.removeValueForOption (option).value_or (String());

        if (value->isEmpty())
            return CliResult::fail (CliErrorCode::usage, String (option) + " takes a value");
    }

    const auto limit = limitText.isEmpty() ? 20 : limitText.getIntValue();
    if (limit <= 0)
        return CliResult::fail (CliErrorCode::usage, "--limit takes a number of modules");

    StringArray words;
    for (int i = 0; i < arguments.size(); ++i)
        words.add (arguments[i].text.toLowerCase());

    auto index = openIndex (context);
    const auto document = index.read ("modules.json");
    if (document.failed())
        return CliResult::fail (*document.error);

    // Every word has to be in the name, the summary or the keywords. A module named after a word comes first
    std::vector<std::pair<int, var>> found;

    for (const auto& entry : (*document.value)["modules"].getArray() != nullptr ? *(*document.value)["modules"].getArray() : Array<var>())
    {
        const auto name = entry["name"].toString();
        const auto text = (name + " " + entry["summary"].toString() + " " + joinList (entry["keywords"])).toLowerCase();

        const auto matches = std::all_of (words.begin(), words.end(), [&text] (const String& word)
        {
            return text.contains (word);
        });

        const auto isInCategory = category.isEmpty() || joinList (entry["categories"]).contains (category);
        const auto isOnPlatform = platform.isEmpty() || StringArray::fromTokens (joinList (entry["platforms"]), ", ", {}).contains (platform);

        if (! matches || ! isInCategory || ! isOnPlatform)
            continue;

        const auto numInName = static_cast<int> (std::count_if (words.begin(), words.end(), [&name] (const String& word)
        {
            return name.contains (word);
        }));

        found.push_back ({ numInName, entry });
    }

    std::stable_sort (found.begin(), found.end(), [] (const auto& first, const auto& second)
    {
        return first.first > second.first;
    });

    Array<var> modules;
    StringArray lines;
    int width = 0;

    for (const auto& [score, entry] : found)
        if (modules.size() < limit)
            width = jmax (width, entry["name"].toString().length());

    for (const auto& [score, entry] : found)
    {
        if (modules.size() >= limit)
            break;

        modules.add (entry);
        lines.add (entry["name"].toString().paddedRight (' ', width + 2) + entry["latest"].toString().paddedRight (' ', 10) + entry["summary"].toString());
    }

    if (static_cast<int> (found.size()) > limit)
        lines.add ("... and " + String (static_cast<int> (found.size()) - limit) + " more: --limit <number> shows them");

    return CliResult::ok (makeCliObject ({ { "registry", index.getLocation() }, { "total", static_cast<int> (found.size()) }, { "modules", modules } }),
                          lines.isEmpty() ? String ("No module of the registry matches") : lines.joinIntoString ("\n"));
}

//==============================================================================

CliResult runInfo (const CliContext& context)
{
    if (context.arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup info takes a module, and a version after @ to see another than its latest", "run 'yup help info'");

    const auto name = context.arguments[0].text.upToFirstOccurrenceOf ("@", false, false);
    const auto wanted = context.arguments[0].text.fromFirstOccurrenceOf ("@", false, false);

    auto index = openIndex (context);
    const auto document = index.read ("modules/" + name + ".json");
    if (document.failed())
        return CliResult::fail (*document.error);

    const auto* versions = (*document.value)["versions"].getArray();

    if (versions == nullptr || versions->isEmpty())
        return CliResult::fail (CliErrorCode::notFound, "there is no module " + name + " in the registry " + index.getLocation(), "yup search finds the modules of the registry");

    const auto selected = wanted.isNotEmpty() ? wanted : (*document.value)["latest"].toString();
    var version;
    StringArray published;

    for (const auto& entry : *versions)
    {
        published.add (entry["version"].toString() + (entry["yanked"].toString().isNotEmpty() ? " (yanked)" : ""));

        if (entry["version"].toString() == selected || (selected.isEmpty() && version.isVoid()))
            version = entry;
    }

    if (version.isVoid())
        return CliResult::fail (CliErrorCode::notFound, name + " has no version " + selected, "it has " + published.joinIntoString (", "));

    StringArray dependencies;
    if (const auto* needed = version["dependencies"].getDynamicObject())
        for (const auto& dependency : needed->getProperties())
            dependencies.add (dependency.name.toString() + (dependency.value.isString() ? " " + dependency.value.toString() : String()));

    StringArray verified;
    if (const auto* platforms = version["platforms"]["verified"].getDynamicObject())
        for (const auto& platform : platforms->getProperties())
            verified.add (platform.name.toString());

    const auto& module = *document.value;

    String text;
    text << name << " " << version["version"].toString() << " - " << module["summary"].toString();

    const auto addLine = [&text] (const char* label, const String& value)
    {
        if (value.isNotEmpty())
            text << "\n" << String (label).paddedRight (' ', 14) << value;
    };

    addLine ("yanked:", version["yanked"].toString());
    addLine ("deprecated:", module["deprecated"].toString());
    addLine ("vendor:", module["vendor"]["name"].toString() + " (" + module["vendor"]["id"].toString() + ")");
    addLine ("license:", version["license"].toString());
    addLine ("yup:", version["yup"].toString());
    addLine ("platforms:", joinList (version["platforms"]["declared"]) + (verified.isEmpty() ? String() : " - built on " + verified.joinIntoString (", ")));
    addLine ("dependencies:", dependencies.joinIntoString (", "));
    addLine ("cmake:", version["cmake"].toString());
    addLine ("categories:", joinList (module["categories"]));
    addLine ("homepage:", module["links"]["homepage"].toString());
    addLine ("repository:", module["links"]["repository"].toString());
    addLine ("published:", version["published"].toString());
    addLine ("versions:", published.joinIntoString (", "));
    text << "\n\nyup add " << name << " adds it to a project";

    return CliResult::ok (makeCliObject ({ { "registry", index.getLocation() }, { "module", module }, { "version", version } }), text);
}

//==============================================================================

CliResult runOutdated (const CliContext& context)
{
    if (context.arguments.size() != 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help outdated'");

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto lock = readCliProjectLock (*root.value);
    if (lock.failed())
        return CliResult::fail (*lock.error);

    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return CliResult::fail (*manifest.error);

    Array<var> outdated;
    StringArray lines;

    const auto add = [&] (const String& name, const String& locked, const String& wanted, const String& latest)
    {
        if (locked == wanted && locked == latest)
            return;

        outdated.add (makeCliObject ({ { "name", name }, { "locked", locked }, { "wanted", wanted }, { "latest", latest } }));
        lines.add (name.paddedRight (' ', 24) + locked.paddedRight (' ', 12) + wanted.paddedRight (' ', 12) + latest);
    };

    // ==== The framework, when the project takes its releases: the newest in the range of the manifest, and the newest
    if (manifest.value->framework.kind == CliFramework::Kind::version && ! context.options.offline)
    {
        const auto tags = listCliGitTags (getCliFrameworkRepository());
        if (tags.failed())
            return CliResult::fail (CliErrorCode::network, "can't list the releases of YUP: " + tags.getErrorMessage());

        const auto range = CliVersionRange::parse (manifest.value->framework.range);
        std::optional<CliVersion> wanted, latest;

        for (const auto& tag : tags.getReference())
        {
            const auto version = tag.name.startsWith ("v") ? CliVersion::parse (tag.name.substring (1)) : std::nullopt;

            if (! version.has_value() || version->prerelease.isNotEmpty())
                continue;

            if (! latest.has_value() || *latest < *version)
                latest = version;

            if (range.has_value() && range->matches (*version) && (! wanted.has_value() || *wanted < *version))
                wanted = version;
        }

        const auto& locked = lock.value->framework.version;
        add ("yup", locked, wanted.has_value() ? wanted->toString() : locked, latest.has_value() ? latest->toString() : locked);
    }

    // ==== The modules of a registry: what resolving again without the lock gives, and the latest of each
    const auto isOfRegistry = [&lock] (const String& name)
    {
        const auto* package = findPackage (*lock.value, name);
        return package != nullptr && package->source == "registry";
    };

    const auto framework = readCliFrameworkInfo (root.value->getChildFile (lock.value->framework.source == "path" ? lock.value->framework.path : String (".yup/yup")));
    if (framework.failed())
        return CliResult::fail (CliErrorCode::notFound, "the framework of the project is not fetched", "run yup sync");

    CliResolverInput resolver;
    resolver.frameworkVersion = lock.value->framework.version;
    resolver.frameworkModules = framework.getReference().modules;
    resolver.registries = manifest.value->registries;
    resolver.isOffline = context.options.offline;

    auto wanted = manifest.value->dependencies;
    for (const auto& group : manifest.value->groups)
        wanted.insert (wanted.end(), group.dependencies.begin(), group.dependencies.end());

    for (const auto& dependency : wanted)
        if (isOfRegistry (dependency.name))
            resolver.requirements.push_back ({ dependency.name, dependency.range, "the project", dependency.registry });

    for (const auto& package : lock.value->packages)
    {
        if (package.source == "registry")
            continue;

        resolver.provided.add (package.name);

        for (const auto& dependency : package.dependencies)
            if (isOfRegistry (dependency))
                resolver.requirements.push_back ({ dependency, "*", package.name + " " + package.version, {} });
    }

    if (! resolver.requirements.empty())
    {
        const auto resolved = resolveCliModules (resolver);
        if (resolved.failed())
            return CliResult::fail (*resolved.error);

        auto index = openIndex (context);

        for (const auto& module : *resolved.value)
        {
            const auto* package = findPackage (*lock.value, module.name);
            const auto document = index.read ("modules/" + module.name + ".json");
            const auto latest = document.failed() ? String() : (*document.value)["latest"].toString();

            if (package != nullptr)
                add (module.name, package->version, module.version, latest.isNotEmpty() ? latest : module.version);
        }
    }

    if (! lines.isEmpty())
        lines.insert (0, String ("name").paddedRight (' ', 24) + String ("locked").paddedRight (' ', 12) + String ("wanted").paddedRight (' ', 12) + "latest");

    return CliResult::ok (makeCliObject ({ { "outdated", outdated } }),
                          lines.isEmpty() ? String ("Everything is as new as it can be") : lines.joinIntoString ("\n") + "\n\nyup update moves the lock to what is wanted");
}

//==============================================================================

CliResult runWhy (const CliContext& context)
{
    if (context.arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup why takes a module", "run 'yup help why'");

    const auto name = context.arguments[0].text;

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto lock = readCliProjectLock (*root.value);
    if (lock.failed())
        return CliResult::fail (*lock.error);

    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return CliResult::fail (*manifest.error);

    Array<var> requirers;
    StringArray lines;

    const auto add = [&] (const String& requirer, const String& version, const String& range)
    {
        DynamicObject::Ptr object = new DynamicObject();
        object->setProperty ("name", requirer);

        if (version.isNotEmpty())
            object->setProperty ("version", version);

        if (range.isNotEmpty())
            object->setProperty ("range", range);

        requirers.add (var (object.get()));
        lines.add ("  " + requirer + (version.isNotEmpty() ? " " + version : String()) + (range.isNotEmpty() ? " (" + range + ")" : String()));
    };

    const auto addDirect = [&] (const std::vector<CliDependency>& dependencies, const String& requirer)
    {
        for (const auto& dependency : dependencies)
            if (dependency.name == name)
                add (requirer, {}, dependency.range);
    };

    addDirect (manifest.value->dependencies, "the project");

    for (const auto& group : manifest.value->groups)
        addDirect (group.dependencies, "the group " + group.name);

    // The ranges of what a registry module needs are in its index, and are left out when it can't be read
    auto index = openIndex (context);

    for (const auto& package : lock.value->packages)
    {
        if (! package.dependencies.contains (name))
            continue;

        String range;

        if (package.source == "registry")
            if (const auto document = index.read ("modules/" + package.name + ".json"); ! document.failed())
                for (const auto& entry : (*document.value)["versions"].getArray() != nullptr ? *(*document.value)["versions"].getArray() : Array<var>())
                    if (entry["version"].toString() == package.version && entry["dependencies"][Identifier (name)].isString())
                        range = entry["dependencies"][Identifier (name)].toString();

        add (package.name, package.version, range);
    }

    if (requirers.isEmpty())
        return CliResult::fail (CliErrorCode::notFound, "nothing in the project needs " + name, "yup tree shows what the project depends on");

    const auto* package = findPackage (*lock.value, name);
    const auto version = package != nullptr ? package->version : lock.value->framework.version;

    return CliResult::ok (makeCliObject ({ { "name", name }, { "version", version }, { "isFramework", package == nullptr }, { "requiredBy", requirers } }),
                          name + " " + (package != nullptr ? version : "(YUP " + version + ")") + " is needed by:\n" + lines.joinIntoString ("\n"));
}

} // namespace

//==============================================================================

CliCommand makeCliSearchCommand()
{
    return { "search", "[<word>...]", "Finds the modules of the registry by their names, summaries and keywords",
             { { "--category", "<name>", "Only the modules of a category, such as dsp or widgets" },
               { "--platform", "<name>", "Only the modules that support a platform, such as linux" },
               { "--limit", "<number>", "How many modules to show, 20 otherwise" } },
             runSearch };
}

CliCommand makeCliInfoCommand()
{
    return { "info", "<module>[@<version>]", "Shows a module of the registry: versions, framework, platforms, dependencies and links", {}, runInfo };
}

CliCommand makeCliOutdatedCommand()
{
    return { "outdated", "", "Lists what the lock pins that has something newer: what an update would take, and the latest", {}, runOutdated };
}

CliCommand makeCliWhyCommand()
{
    return { "why", "<module>", "Tells what needs a module, and with which ranges", {}, runWhy };
}
