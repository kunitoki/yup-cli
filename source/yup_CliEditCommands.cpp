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
#include "yup_CliManifestEditor.h"
#include "yup_CliProject.h"
#include "yup_CliVersion.h"

#include <algorithm>

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

/** Takes an option and its value out of the arguments. The value stays empty when the option is not given. */
std::optional<CliError> takeValue (ArgumentList& arguments, const char* option, String& value)
{
    if (! arguments.containsOption (option))
        return std::nullopt;

    value = arguments.removeValueForOption (option).value_or (String());

    if (value.isEmpty())
        return makeError (CliErrorCode::usage, String (option) + " takes a value");

    return std::nullopt;
}

/** The arguments that are left once the options are taken: the names a command works on. */
StringArray getNames (const ArgumentList& arguments)
{
    StringArray names;

    for (const auto& argument : arguments)
        names.add (argument.text);

    return names;
}

/** A path given from the working folder, as the manifest of a project writes it: from its own folder. */
String toManifestPath (const File& root, const String& path)
{
    return File::getCurrentWorkingDirectory().getChildFile (path).getRelativePathFrom (root).replaceCharacter ('\\', '/');
}

/** The package a lock pins under a name, or nullptr for a module of the framework. */
const CliLockPackage* findPackage (const CliLock& lock, const String& name)
{
    for (const auto& package : lock.packages)
        if (package.name == name)
            return &package;

    return nullptr;
}

//==============================================================================
/** Writes a changed manifest and synchronises the project. The manifest is put back when that fails. */
CliOutcome<CliSyncReport> writeAndSync (const File& root, const String& manifestText, const CliSyncOptions& options)
{
    if (const auto parsed = CliManifest::parse (manifestText); parsed.failed())
    {
        auto error = makeError (CliErrorCode::manifestInvalid, "the change would make yup.yaml invalid");
        error.problems = StringArray::fromLines (parsed.getErrorMessage());
        return error;
    }

    const auto file = root.getChildFile ("yup.yaml");

    MemoryBlock previous;
    const auto hadManifest = file.loadFileAsData (previous);

    if (! file.replaceWithText (manifestText, false, false, "\n"))
        return makeError (CliErrorCode::internal, "can't write " + file.getFullPathName());

    auto report = syncCliProject (root, options);

    if (report.failed())
    {
        if (hadManifest)
            file.replaceWithData (previous.getData(), previous.getSize());
        else
            file.deleteFile();
    }

    return report;
}

/** Tells the packages that bring CMake code with them, which runs when the project is configured. */
void warnAboutCmake (CliResult& result, const CliLock& lock, const StringArray& names)
{
    for (const auto& package : lock.packages)
        if (names.contains (package.name) && package.cmake.isNotEmpty())
            result.warn ("cmake_support", package.name + " brings CMake code that runs when the project is configured: " + package.cmake);
}

//==============================================================================

CliResult runInit (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");

    String name, framework;

    for (auto error : { takeValue (arguments, "--name", name), takeValue (arguments, "--yup", framework) })
        if (error.has_value())
            return CliResult::fail (*error);

    if (arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + arguments[0].text + "'", "run 'yup help init'");

    const auto root = File::getCurrentWorkingDirectory();

    if (root.getChildFile ("yup.yaml").existsAsFile())
        return CliResult::fail (CliErrorCode::usage, "this folder has a yup.yaml already");

    // ==== The name of the project: the one given, or the name of the folder made a valid one
    if (name.isEmpty())
    {
        name = root.getFileName().retainCharacters ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");

        if (name.isEmpty() || ! CharacterFunctions::isLetter (name[0]))
            name = "Project" + name;
    }

    // ==== The framework: a folder, a range of releases, or the newest release
    String frameworkYaml;

    if (framework.isNotEmpty() && root.getChildFile (framework).isDirectory())
    {
        frameworkYaml = "path: " + CliManifestEditor::quoteYaml (framework.replaceCharacter ('\\', '/'));
    }
    else if (framework.isNotEmpty())
    {
        if (! CliVersionRange::parse (framework).has_value())
            return CliResult::fail (CliErrorCode::usage, "--yup takes a folder or a range of versions, and '" + framework + "' is neither");

        frameworkYaml = "version: " + CliManifestEditor::quoteYaml (framework);
    }
    else
    {
        const auto tags = context.options.offline ? makeResultValueFail ("the network is off") : listCliGitTags (getCliFrameworkRepository());
        std::optional<CliVersion> newest;

        if (tags.wasOk())
        {
            for (const auto& tag : tags.getReference())
            {
                const auto version = tag.name.startsWith ("v") ? CliVersion::parse (tag.name.substring (1)) : std::nullopt;

                if (version.has_value() && version->prerelease.isEmpty() && (! newest.has_value() || *newest < *version))
                    newest = version;
            }
        }

        if (! newest.has_value())
            return CliResult::fail (CliErrorCode::network, "can't find the newest release of YUP" + (tags.failed() ? ": " + tags.getErrorMessage() : String()), "tell the framework with --yup <range> or --yup <folder>");

        frameworkYaml = "version: " + CliManifestEditor::quoteYaml ("^" + newest->toString());
    }

    const auto manifestText = "manifest: 1\n\nproject:\n  name: " + CliManifestEditor::quoteYaml (name) + "\n  version: " + cliInitialVersion + "\n\nyup:\n  " + frameworkYaml + "\n\ndependencies:\n";

    if (isDryRun)
        return CliResult::ok (makeCliObject ({ { "root", root.getFullPathName() }, { "manifest", manifestText } }), "Would write yup.yaml:\n\n" + manifestText.trimEnd());

    CliSyncOptions options;
    options.isOffline = context.options.offline;

    const auto report = writeAndSync (root, manifestText, options);
    if (report.failed())
        return CliResult::fail (*report.error);

    const auto& lock = report.value->lock;

    return CliResult::ok (makeCliObject ({ { "root", root.getFullPathName() },
                                           { "name", name },
                                           { "framework", lock.framework.version } }),
                          "Created yup.yaml for " + name + ", with YUP " + lock.framework.version + "\n\n"
                              "To build with it, in CMakeLists.txt:\n"
                              "  include (cmake/yup_bootstrap.cmake)     before project()\n"
                              "  yup_bootstrap_dependencies()            after project()\n"
                              "  MODULES ${YUP_PROJECT_MODULES}          in yup_standalone_app or yup_audio_plugin");
}

//==============================================================================

CliResult runAdd (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");

    String git, rev, tag, branch, subdir, path, registry, group;

    for (auto error : { takeValue (arguments, "--git", git), takeValue (arguments, "--rev", rev), takeValue (arguments, "--tag", tag), takeValue (arguments, "--branch", branch), takeValue (arguments, "--subdir", subdir), takeValue (arguments, "--path", path), takeValue (arguments, "--registry", registry), takeValue (arguments, "--group", group) })
        if (error.has_value())
            return CliResult::fail (*error);

    const auto modules = getNames (arguments);
    const auto hasSource = git.isNotEmpty() || path.isNotEmpty();

    if (modules.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup add takes the modules to add", "run 'yup help add'");

    if (git.isNotEmpty() && path.isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "a module comes from --git or from --path, not from both");

    if (git.isEmpty() && (rev + tag + branch + subdir).isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "--rev, --tag, --branch and --subdir tell what to take from --git");

    if (hasSource && modules.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "--git and --path are the source of one module");

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    CliManifestEditor editor (root.value->getChildFile ("yup.yaml").loadFileAsString());
    StringArray names;

    for (const auto& module : modules)
    {
        const auto name = module.upToFirstOccurrenceOf ("@", false, false);
        const auto range = module.fromFirstOccurrenceOf ("@", false, false);
        const auto quote = CliManifestEditor::quoteYaml;

        if (hasSource && range.isNotEmpty())
            return CliResult::fail (CliErrorCode::usage, "a module from --git or --path takes no version: it has the one of its sources");

        String value;

        if (git.isNotEmpty())
        {
            value << "{ git: " << quote (git);

            for (const auto& [key, text] : { std::pair { "rev", rev }, std::pair { "tag", tag }, std::pair { "branch", branch }, std::pair { "subdir", subdir } })
                if (text.isNotEmpty())
                    value << ", " << key << ": " << quote (text);

            value << " }";
        }
        else if (path.isNotEmpty())
        {
            value << "{ path: " << quote (toManifestPath (*root.value, path)) << " }";
        }
        else if (registry.isNotEmpty())
        {
            value << "{ version: " << quote (range.isNotEmpty() ? range : String ("*")) << ", registry: " << quote (registry) << " }";
        }
        else if (range.isNotEmpty())
        {
            value = "\"" + range + "\"";
        }

        const auto entry = group.isEmpty() ? StringArray { "dependencies" } : StringArray { "groups", group.toRawUTF8() };
        auto entryPath = entry;
        entryPath.add (name);

        if (const auto changed = editor.set (entryPath, value); changed.failed())
            return CliResult::fail (CliErrorCode::manifestInvalid, changed.getErrorMessage(), "change yup.yaml by hand, then run yup sync");

        names.add (name);
    }

    if (isDryRun)
        return CliResult::ok (makeCliObject ({ { "added", names }, { "manifest", editor.toString() } }), "Would add " + names.joinIntoString (", "));

    CliSyncOptions options;
    options.isOffline = context.options.offline;

    auto report = writeAndSync (*root.value, editor.toString(), options);
    if (report.failed())
        return CliResult::fail (*report.error);

    // A registry module added without a range keeps to the versions compatible with the one found, as cargo does
    auto wasPinned = false;

    for (const auto& module : modules)
    {
        const auto name = module.upToFirstOccurrenceOf ("@", false, false);
        const auto* package = findPackage (report.value->lock, name);

        if (hasSource || registry.isNotEmpty() || module.containsChar ('@') || package == nullptr || package->source != "registry")
            continue;

        auto entryPath = group.isEmpty() ? StringArray { "dependencies" } : StringArray { "groups", group.toRawUTF8() };
        entryPath.add (name);
        wasPinned = editor.set (entryPath, "\"^" + package->version + "\"").wasOk() || wasPinned;
    }

    if (wasPinned)
    {
        const auto fetched = report.value->fetched;

        report = writeAndSync (*root.value, editor.toString(), options);
        if (report.failed())
            return CliResult::fail (*report.error);

        report.value->fetched = fetched;
    }

    const auto& lock = report.value->lock;

    Array<var> added;
    StringArray lines;

    for (const auto& name : names)
    {
        const auto* package = findPackage (lock, name);

        added.add (makeCliObject ({ { "name", name },
                                    { "version", package != nullptr ? package->version : lock.framework.version },
                                    { "isFramework", package == nullptr } }));

        lines.add ("Added " + name + " " + (package != nullptr ? package->version : "(YUP " + lock.framework.version + ")"));
    }

    auto result = CliResult::ok (makeCliObject ({ { "added", added }, { "fetched", report.value->fetched } }), lines.joinIntoString ("\n"));
    warnAboutCmake (result, lock, names);
    return withCliSyncWarnings (std::move (result), *report.value);
}

//==============================================================================

CliResult runRemove (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");

    String group;
    if (const auto error = takeValue (arguments, "--group", group))
        return CliResult::fail (*error);

    const auto names = getNames (arguments);
    if (names.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup remove takes the modules to remove", "run 'yup help remove'");

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    CliManifestEditor editor (root.value->getChildFile ("yup.yaml").loadFileAsString());

    for (const auto& name : names)
    {
        auto entryPath = group.isEmpty() ? StringArray { "dependencies" } : StringArray { "groups", group.toRawUTF8() };
        entryPath.add (name);

        if (editor.remove (entryPath).failed())
            return CliResult::fail (CliErrorCode::notFound, name + " is not a dependency" + (group.isEmpty() ? String() : " of the group " + group), "yup list tells what the project depends on");
    }

    if (isDryRun)
        return CliResult::ok (makeCliObject ({ { "removed", names }, { "manifest", editor.toString() } }), "Would remove " + names.joinIntoString (", "));

    CliSyncOptions options;
    options.isOffline = context.options.offline;

    const auto report = writeAndSync (*root.value, editor.toString(), options);
    if (report.failed())
        return CliResult::fail (*report.error);

    return withCliSyncWarnings (CliResult::ok (makeCliObject ({ { "removed", names } }), "Removed " + names.joinIntoString (", ")), *report.value);
}

//==============================================================================
/** A value given on the command line as YAML: true, false and numbers as they are, anything else as a text. */
String toYamlValue (const String& text, bool isAlwaysText)
{
    const auto isNumber = text.isNotEmpty()
                       && text.containsOnly ("0123456789.-")
                       && text.retainCharacters ("0123456789").isNotEmpty()
                       && text.indexOfChar ('.') == text.lastIndexOfChar ('.')
                       && text.lastIndexOfChar ('-') <= 0;

    if (! isAlwaysText && (text == "true" || text == "false" || isNumber))
        return text;

    return CliManifestEditor::quoteYaml (text);
}

CliResult runSet (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");

    if (arguments.size() < 2)
        return CliResult::fail (CliErrorCode::usage, "yup set takes a key and its value, such as project.version 1.1.0", "run 'yup help set'");

    const auto key = arguments[0].text;
    const auto keys = StringArray::fromTokens (key, ".", {});

    if (keys.size() != 2 || ! StringArray { "project", "app", "plugin", "custom", "yup" }.contains (keys[0]))
        return CliResult::fail (CliErrorCode::usage, "'" + key + "' is not a key of project, app, plugin, custom or yup", "dependencies are changed with yup add and yup remove");

    // The values of the project and of the framework are texts, whatever they look like: a version is not a number
    const auto isAlwaysText = keys[0] == "project" || keys[0] == "yup";

    StringArray values;
    for (int i = 1; i < arguments.size(); ++i)
        values.add (toYamlValue (arguments[i].text, isAlwaysText));

    const auto yaml = values.size() == 1 ? values[0] : "[" + values.joinIntoString (", ") + "]";

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    CliManifestEditor editor (root.value->getChildFile ("yup.yaml").loadFileAsString());

    if (const auto changed = editor.set (keys, yaml); changed.failed())
        return CliResult::fail (CliErrorCode::manifestInvalid, changed.getErrorMessage(), "change yup.yaml by hand, then run yup sync");

    const auto data = makeCliObject ({ { "key", key }, { "yaml", yaml } });

    if (isDryRun)
        return CliResult::ok (data, "Would set " + key + " to " + yaml);

    CliSyncOptions options;
    options.isOffline = context.options.offline;

    const auto report = writeAndSync (*root.value, editor.toString(), options);
    if (report.failed())
        return CliResult::fail (*report.error);

    return withCliSyncWarnings (CliResult::ok (data, "Set " + key + " to " + yaml), *report.value);
}

//==============================================================================

CliResult runUpdate (const CliContext& context)
{
    auto arguments = context.arguments;

    CliSyncOptions options;
    options.isDryRun = arguments.removeOptionIfFound ("--dry-run");
    options.isOffline = context.options.offline;
    options.updated = getNames (arguments);
    options.updatesAll = options.updated.isEmpty();

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return CliResult::fail (*manifest.error);

    // What was pinned before, to tell what moved
    const auto before = readCliProjectLock (*root.value);

    for (const auto& name : options.updated)
    {
        // What a dependency needs can be moved by itself too
        if (! before.failed() && findPackage (*before.value, name) != nullptr)
            continue;

        const auto isDependency = [&name] (const CliDependency& dependency)
        {
            return dependency.name == name;
        };

        const auto isInGroup = [&isDependency] (const CliDependencyGroup& group)
        {
            return std::any_of (group.dependencies.begin(), group.dependencies.end(), isDependency);
        };

        if (name != "yup"
            && ! std::any_of (manifest.value->dependencies.begin(), manifest.value->dependencies.end(), isDependency)
            && ! std::any_of (manifest.value->groups.begin(), manifest.value->groups.end(), isInGroup))
        {
            return CliResult::fail (CliErrorCode::notFound, name + " is not a dependency", "yup update takes dependencies, or yup for the framework");
        }
    }

    const auto report = syncCliProject (*root.value, options);
    if (report.failed())
        return CliResult::fail (*report.error);

    const auto& lock = report.value->lock;

    Array<var> moved;
    StringArray lines;

    const auto compare = [&] (const String& name, const String& oldVersion, const String& oldCommit, const String& newVersion, const String& newCommit)
    {
        if (oldCommit == newCommit)
            return;

        moved.add (makeCliObject ({ { "name", name }, { "from", oldVersion }, { "to", newVersion }, { "commit", newCommit } }));
        lines.add ((options.isDryRun ? "Would update " : "Updated ") + name + " " + oldVersion + " (" + oldCommit.substring (0, 7) + ") to " + newVersion + " (" + newCommit.substring (0, 7) + ")");
    };

    if (! before.failed())
    {
        compare ("yup", before.value->framework.version, before.value->framework.commit, lock.framework.version, lock.framework.commit);

        for (const auto& package : lock.packages)
            for (const auto& old : before.value->packages)
                if (old.name == package.name)
                    compare (package.name, old.version, old.commit, package.version, package.commit);
    }

    return withCliSyncWarnings (CliResult::ok (makeCliObject ({ { "updated", moved }, { "fetched", report.value->fetched } }),
                                               lines.isEmpty() ? String ("Everything is as new as the manifest allows") : lines.joinIntoString ("\n")),
                                *report.value);
}

} // namespace

//==============================================================================

CliCommand makeCliInitCommand()
{
    return { "init", "", "Adds a manifest, a lock and the bootstrap to the project of this folder", { { "--name", "<name>", "The name of the project, the one of the folder by default" }, { "--yup", "<range|dir>", "The framework: a range of releases or a checkout, the newest release by default" }, { "--dry-run", "", "Print the manifest without writing anything" } }, runInit };
}

CliCommand makeCliAddCommand()
{
    return { "add", "<module>[@<range>]...", "Adds dependencies to the manifest, and fetches them", { { "--git", "<url>", "Take the module from a repository" }, { "--rev", "<commit>", "The commit of --git to take" }, { "--tag", "<tag>", "The tag of --git to take" }, { "--branch", "<branch>", "The branch of --git to follow" }, { "--subdir", "<dir>", "The folder of the module in --git" }, { "--path", "<dir>", "Take the module from a folder" }, { "--registry", "<name>", "Take the module from this registry" }, { "--group", "<name>", "Add to a group of dependencies, such as test" }, { "--dry-run", "", "Print the manifest without writing anything" } }, runAdd };
}

CliCommand makeCliRemoveCommand()
{
    return { "remove", "<module>...", "Removes dependencies from the manifest", { { "--group", "<name>", "Remove from a group of dependencies" }, { "--dry-run", "", "Print the manifest without writing anything" } }, runRemove };
}

CliCommand makeCliSetCommand()
{
    return { "set", "<key> <value>...", "Changes a value of the manifest, such as project.version", { { "--dry-run", "", "Tell the change without writing anything" } }, runSet };
}

CliCommand makeCliUpdateCommand()
{
    return { "update", "[<name>...]", "Moves the lock to the newest the manifest allows: all of it, or yup and the dependencies named", { { "--dry-run", "", "Tell what would move without writing yup.lock" } }, runUpdate };
}
