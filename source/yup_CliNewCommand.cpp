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

#include <yup_yaml/yup_yaml.h>

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

/** The repository `yup new` takes its templates from, unless it is given another: YUP_TEMPLATE_REPOSITORY, or the one of YUP. */
String getTemplateRepository()
{
    return SystemStats::getEnvironmentVariable ("YUP_TEMPLATE_REPOSITORY", "https://github.com/kunitoki/yup-template.git");
}

StringArray toStrings (const var& value)
{
    StringArray strings;

    if (const auto* items = value.getArray())
        for (const auto& item : *items)
            strings.add (item.toString());

    return strings;
}

/** The AGENTS.md of a new project, for a template that has none: how a program works on the project with the tool. */
const char* const agentsText = R"(# AGENTS.md

{project.name} is a YUP project managed with the `yup` command line tool.

## Files

- `yup.yaml` - the manifest: the values of the project and its dependencies. Edit it by hand, or with `yup add`, `yup remove` and `yup set`.
- `yup.lock` - the framework and the modules, pinned. Written by `yup sync`, committed, never edited by hand.
- `cmake/yup_bootstrap.cmake` - what CMake builds the lock with. Written by `yup sync`, committed, never edited by hand.
- `.yup/` - the fetched sources. A cache, never committed.
- `CMakeLists.txt` - the targets. `YUP_PROJECT_MODULES` lists the modules to link, and the values of the manifest are the variables `YUP_PROJECT_*`, `YUP_APP_*`, `YUP_PLUGIN_*` and `YUP_CUSTOM_*`.

## Workflow

- Run `yup sync` after changing `yup.yaml`: CMake does not configure with a lock that is older than the manifest.
- `yup add <module>` and `yup remove <module>` change the dependencies. A module that is not of the framework comes with `--git <url>` and `--tag`, `--branch` or `--rev`, or with `--path <dir>`.
- `yup update [<name>...]` moves what the lock pins to the newest the manifest allows. `yup update yup` moves the framework.
- `yup get <key>` and `yup set <key> <value>` read and write a value, such as `project.version`.
- `yup list`, `yup tree` and `yup graph` show what the project depends on.
- `yup build`, `yup run` and `yup test` configure and build with CMake into `build/<platform>`. `yup doctor` tells what the machine lacks.
- CMake alone builds the project too, with git and without the tool: `cmake -B build`, then `cmake --build build`.

## For programs

- `yup metadata --json` tells the state of the project in one call.
- Every command takes `--json` and prints one document on stdout: `{ "schema", "command", "ok", "data", "warnings", "error" }`.
- Exit codes are stable and `error.code` names them. `yup help --json` lists every command, option and exit code.
- No command prompts unless it runs on a terminal.
- In CI, `yup sync --locked` fails instead of changing the lock.
)";

//==============================================================================
/** What a template.yaml tells for the variant that was chosen: docs/design/cli.md describes the file. */
struct Template
{
    String variant;

    /** The folder that is copied. */
    File source;

    /** The folders and the patterns that are not copied. */
    StringArray excluded;

    /** The sections taken out of the manifest. */
    StringArray removedSections;

    /** The texts replaced in what is copied, and what replaces each: "{project.name}" is a value of the new manifest. */
    std::vector<std::pair<String, String>> replacements;

    /** The values of the manifest made from others, such as "app.bundleId" from "{project.bundleId}.app". */
    std::vector<std::pair<String, String>> derived;
};

CliOutcome<Template> readTemplate (const File& folder, const String& wantedVariant, const String& where)
{
    const auto file = folder.getChildFile ("template.yaml");

    if (! file.existsAsFile())
        return makeError (CliErrorCode::notFound, where + " is not a template: it has no template.yaml");

    var root;
    if (const auto parsed = YAML::parse (file.loadFileAsString(), root); parsed.failed())
        return makeError (CliErrorCode::manifestInvalid, "template.yaml: " + parsed.getErrorMessage());

    auto* variants = root["variants"].getDynamicObject();

    if (static_cast<int> (root["template"]) != 1 || variants == nullptr || variants->getProperties().size() == 0)
        return makeError (CliErrorCode::manifestInvalid, "template.yaml needs template: 1 and its variants");

    // The variant asked for, or the default one, or the first
    String name = wantedVariant;
    StringArray names;

    for (const auto& variant : variants->getProperties())
    {
        names.add (variant.name.toString());

        if (wantedVariant.isEmpty() && (name.isEmpty() || static_cast<bool> (variant.value["default"])))
            name = variant.name.toString();
    }

    if (! names.contains (name))
        return makeError (CliErrorCode::notFound, where + " has no variant " + name, "it has " + names.joinIntoString (", "));

    const auto& variant = variants->getProperty (Identifier (name));

    Template result;
    result.variant = name;
    result.source = variant["root"].toString().isNotEmpty() ? folder.getChildFile (variant["root"].toString()) : folder;
    result.excluded = toStrings (root["exclude"]);
    result.excluded.addArray (toStrings (variant["exclude"]));
    result.excluded.addArray ({ "template.yaml", "yup.lock", ".git", ".yup", "build", "*.DS_Store", "*Thumbs.db" });
    result.removedSections = toStrings (variant["remove"]);

    if (const auto* derived = root["set"].getDynamicObject())
        for (const auto& value : derived->getProperties())
            result.derived.push_back ({ value.name.toString(), value.value.toString() });

    if (const auto* replacements = root["replace"].getArray())
        for (const auto& replacement : *replacements)
            if (replacement["from"].toString().isNotEmpty())
                result.replacements.push_back ({ replacement["from"].toString(), replacement["to"].toString() });

    if (result.source != folder && ! result.source.isAChildOf (folder))
        return makeError (CliErrorCode::manifestInvalid, "the variant " + name + " of " + where + " has its root outside the template");

    if (! result.source.getChildFile ("yup.yaml").existsAsFile())
        return makeError (CliErrorCode::manifestInvalid, "the variant " + name + " of " + where + " has no yup.yaml");

    return result;
}

/** Whether a file is left out: by a folder it is in, by its own path or by a pattern with * and ?. */
bool isExcluded (const String& path, const StringArray& excluded)
{
    return std::any_of (excluded.begin(), excluded.end(), [&path] (const String& pattern)
    {
        const auto clean = pattern.trimCharactersAtEnd ("/");
        return path == clean || path.startsWith (clean + "/") || path.matchesWildcard (clean, false);
    });
}

/** Replaces the "{section.key}" of a text with the values of a manifest. Fails for a value the manifest lacks. */
bool expandPlaceholders (String& text, const var& manifest)
{
    String expanded;
    auto remaining = text;

    for (;;)
    {
        const auto start = remaining.indexOfChar ('{');
        const auto end = remaining.indexOfChar ('}');

        if (start < 0 || end < start)
            break;

        auto value = manifest;

        for (const auto& key : StringArray::fromTokens (remaining.substring (start + 1, end), ".", {}))
            value = key.isNotEmpty() ? var (value[Identifier (key)]) : var();

        if (! value.isString())
            return false;

        expanded << remaining.substring (0, start) << value.toString();
        remaining = remaining.substring (end + 1);
    }

    text = expanded + remaining;
    return true;
}

//==============================================================================

CliResult runNew (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");
    const auto skipsGit = arguments.removeOptionIfFound ("--no-git");
    const auto skipsSync = arguments.removeOptionIfFound ("--no-sync");

    String templateName, variantName, framework, directory, company, bundleId, description;

    const auto takeValue = [&arguments] (const char* option, String& value) -> std::optional<CliError>
    {
        if (! arguments.containsOption (option))
            return std::nullopt;

        value = arguments.removeValueForOption (option).value_or (String());
        return value.isEmpty() ? std::optional<CliError> (makeError (CliErrorCode::usage, String (option) + " takes a value")) : std::nullopt;
    };

    for (auto error : { takeValue ("--template", templateName), takeValue ("--variant", variantName), takeValue ("--yup", framework), takeValue ("--dir", directory), takeValue ("--company", company), takeValue ("--bundle-id", bundleId), takeValue ("--description", description) })
        if (error.has_value())
            return CliResult::fail (*error);

    if (arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup new takes the name of the project", "run 'yup help new'");

    const auto name = arguments[0].text;
    const auto workingFolder = File::getCurrentWorkingDirectory();
    const auto destination = workingFolder.getChildFile (directory.isNotEmpty() ? directory : name);

    if (destination.existsAsFile() || (destination.isDirectory() && destination.getNumberOfChildFiles (File::findFilesAndDirectories) > 0))
        return CliResult::fail (CliErrorCode::usage, destination.getFullPathName() + " is there already, and is not empty", "--dir <folder> creates the project somewhere else");

    // ==== The framework of the new project, when one is asked for: a folder or a range of releases
    String frameworkKey, frameworkValue;
    int frameworkMajor = 0;

    if (framework.isNotEmpty() && workingFolder.getChildFile (framework).isDirectory())
    {
        const auto folder = workingFolder.getChildFile (framework);
        const auto info = readCliFrameworkInfo (folder);

        if (info.failed())
            return CliResult::fail (CliErrorCode::usage, info.getErrorMessage());

        frameworkKey = "path";
        frameworkValue = folder.getRelativePathFrom (destination).replaceCharacter ('\\', '/');
        frameworkMajor = info.getReference().version.getIntValue();
    }
    else if (framework.isNotEmpty())
    {
        if (! CliVersionRange::parse (framework).has_value())
            return CliResult::fail (CliErrorCode::usage, "--yup takes a folder or a range of versions, and '" + framework + "' is neither");

        frameworkKey = "version";
        frameworkValue = framework;
        frameworkMajor = framework.trimCharactersAtStart ("^~=<> ").getIntValue();
    }

    // ==== The template: a folder, a repository, or a variant of the templates of YUP
    CliScopedFolder checkout;
    File templateFolder;
    String templateSource;

    if (templateName.isNotEmpty() && workingFolder.getChildFile (templateName).isDirectory())
    {
        templateFolder = workingFolder.getChildFile (templateName);
        templateSource = templateFolder.getFullPathName();
    }
    else
    {
        const auto isRepository = templateName.contains ("://") || templateName.startsWith ("git@") || templateName.upToFirstOccurrenceOf ("#", false, false).endsWith (".git");
        const auto repository = isRepository ? templateName.upToFirstOccurrenceOf ("#", false, false) : getTemplateRepository();
        const auto wantedReference = isRepository ? templateName.fromFirstOccurrenceOf ("#", false, false) : String();

        // A word that is neither a folder nor a repository is a variant of the templates of YUP
        if (! isRepository && templateName.isNotEmpty())
        {
            if (variantName.isNotEmpty() && variantName != templateName)
                return CliResult::fail (CliErrorCode::usage, "--template " + templateName + " is neither a folder nor a repository, and --variant asks for another variant");

            variantName = templateName;
        }

        if (context.options.offline)
            return CliResult::fail (CliErrorCode::network, "the template can't be fetched from " + repository + " offline", "--template <folder> uses a template that is here");

        if (! isCliGitAvailable())
            return CliResult::fail (CliErrorCode::toolchainMissing, "git is needed to fetch the template", "install git, or set YUP_GIT to its executable");

        // The branch or the tag asked for, or the branch made for the framework the project uses, or the default one
        StringArray references;

        if (wantedReference.isNotEmpty())
        {
            references.add ("refs/heads/" + wantedReference);
            references.add ("refs/tags/" + wantedReference);
        }
        else
        {
            if (frameworkMajor > 0)
                references.add ("refs/heads/yup-" + String (frameworkMajor));

            references.add ("HEAD");
        }

        String commit;

        for (const auto& reference : references)
        {
            const auto found = findCliGitCommit (repository, reference);

            if (found.failed())
                return CliResult::fail (CliErrorCode::network, "can't reach the template: " + found.getErrorMessage());

            if (commit.isEmpty())
                commit = found.getReference();
        }

        if (commit.isEmpty())
            return CliResult::fail (CliErrorCode::notFound, repository + " has no branch nor tag " + wantedReference);

        checkout.folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("yup_template_" + Uuid().toString());

        if (const auto fetched = checkoutCliGitCommit (repository, commit, checkout.folder); fetched.failed())
            return CliResult::fail (CliErrorCode::network, "can't fetch the template: " + fetched.getErrorMessage());

        templateFolder = checkout.folder;
        templateSource = repository;
    }

    const auto chosen = readTemplate (templateFolder, variantName, templateSource);
    if (chosen.failed())
        return CliResult::fail (*chosen.error);

    // ==== The manifest of the project: the one of the template, with the values asked for
    CliManifestEditor editor (chosen.value->source.getChildFile ("yup.yaml").loadFileAsString());
    const auto quote = CliManifestEditor::quoteYaml;

    std::vector<std::pair<StringArray, String>> changes { { { "project", "name" }, quote (name) }, { { "project", "version" }, cliInitialVersion } };

    if (company.isNotEmpty())
        changes.push_back ({ { "project", "company" }, quote (company) });

    if (bundleId.isNotEmpty())
        changes.push_back ({ { "project", "bundleId" }, quote (bundleId) });

    if (description.isNotEmpty())
        changes.push_back ({ { "project", "description" }, quote (description) });

    if (frameworkKey.isNotEmpty())
        changes.push_back ({ { "yup", frameworkKey.toRawUTF8() }, quote (frameworkValue) });

    for (const auto& [path, value] : changes)
        if (const auto changed = editor.set (path, value); changed.failed())
            return CliResult::fail (CliErrorCode::manifestInvalid, "the yup.yaml of the template can't be filled in: " + changed.getErrorMessage());

    // The framework that was asked for replaces the one of the template
    if (frameworkKey.isNotEmpty())
        for (const auto* key : { "version", "git", "rev", "tag", "branch", "path" })
            if (frameworkKey != key && editor.contains ({ "yup", key }))
                editor.remove ({ "yup", key });

    for (const auto& section : chosen.value->removedSections)
        if (editor.contains ({ section.toRawUTF8() }))
            editor.remove ({ section.toRawUTF8() });

    // What the template makes from the values of the project: each one sees the ones before it
    for (const auto& [key, pattern] : chosen.value->derived)
    {
        const auto section = key.upToFirstOccurrenceOf (".", false, false);
        const auto name = key.fromFirstOccurrenceOf (".", false, false);
        auto value = pattern;

        if (name.isEmpty() || ! editor.contains ({ section.toRawUTF8() }) || ! expandPlaceholders (value, YAML::parse (editor.toString())))
            continue;

        if (const auto changed = editor.set ({ section.toRawUTF8(), name.toRawUTF8() }, quote (value)); changed.failed())
            return CliResult::fail (CliErrorCode::manifestInvalid, "the yup.yaml of the template can't be filled in: " + changed.getErrorMessage());
    }

    const auto manifestText = editor.toString();

    if (const auto parsed = CliManifest::parse (manifestText); parsed.failed())
    {
        auto error = makeError (CliErrorCode::manifestInvalid, "the project would have a yup.yaml that is not valid");
        error.problems = StringArray::fromLines (parsed.getErrorMessage());
        return CliResult::fail (error);
    }

    // ==== What is copied
    std::vector<std::pair<String, File>> files;

    for (const auto& entry : RangedDirectoryIterator (chosen.value->source, true, "*", File::findFiles, File::FollowSymlinks::no))
    {
        const auto path = entry.getFile().getRelativePathFrom (chosen.value->source).replaceCharacter ('\\', '/');

        if (path != "yup.yaml" && ! isExcluded (path, chosen.value->excluded))
            files.push_back ({ path, entry.getFile() });
    }

    const auto writesAgents = std::none_of (files.begin(), files.end(), [] (const auto& file)
    {
        return file.first == "AGENTS.md";
    });

    const auto data = makeCliObject ({ { "root", destination.getFullPathName() },
                                       { "name", name },
                                       { "template", templateSource },
                                       { "variant", chosen.value->variant },
                                       { "files", static_cast<int> (files.size()) + (writesAgents ? 2 : 1) } });

    if (isDryRun)
        return CliResult::ok (data, "Would create " + name + " in " + destination.getFullPathName() + " from the template " + chosen.value->variant);

    // ==== Create the project. What is created is removed when something fails
    CliScopedFolder created { destination };

    const auto manifest = YAML::parse (manifestText);
    auto wasWritten = destination.createDirectory().wasOk() && destination.getChildFile ("yup.yaml").replaceWithText (manifestText, false, false, "\n");

    if (writesAgents)
        wasWritten = wasWritten && destination.getChildFile ("AGENTS.md").replaceWithText (String::fromUTF8 (agentsText).replace ("{project.name}", name), false, false, "\n");

    for (const auto& [path, source] : files)
    {
        const auto target = destination.getChildFile (path);
        wasWritten = wasWritten && target.getParentDirectory().createDirectory().wasOk() && source.copyFileTo (target);

        // The names the template gives itself are replaced in what is text
        MemoryBlock bytes;

        const auto isText = target.loadFileAsData (bytes)
                         && ! bytes.isEmpty()
                         && std::memchr (bytes.getData(), 0, bytes.getSize()) == nullptr
                         && CharPointer_UTF8::isValidString (static_cast<const char*> (bytes.getData()), static_cast<int> (bytes.getSize()));

        if (! isText)
            continue;

        const auto original = String::fromUTF8 (static_cast<const char*> (bytes.getData()), static_cast<int> (bytes.getSize()));
        auto text = original;

        for (const auto& [from, to] : chosen.value->replacements)
            if (auto replacement = to; expandPlaceholders (replacement, manifest))
                text = text.replace (from, replacement);

        if (text != original)
        {
            const auto utf8 = text.toStdString();
            wasWritten = wasWritten && target.replaceWithData (utf8.data(), utf8.size());
        }
    }

    if (! wasWritten)
        return CliResult::fail (CliErrorCode::internal, "can't write the project in " + destination.getFullPathName());

    String frameworkVersion;

    if (! skipsSync)
    {
        CliSyncOptions options;
        options.isOffline = context.options.offline;

        const auto report = syncCliProject (destination, options);
        if (report.failed())
            return CliResult::fail (*report.error);

        frameworkVersion = report.value->lock.framework.version;
    }

    // A project is a repository from the start, unless it is created inside one
    if (! skipsGit && isCliGitAvailable())
    {
        StringArray inRepository, makeRepository;

        for (const auto& argument : { String ("-C"), destination.getFullPathName(), String ("rev-parse"), String ("--is-inside-work-tree") })
            inRepository.add (argument);

        for (const auto& argument : { String ("-C"), destination.getFullPathName(), String ("init"), String ("--quiet") })
            makeRepository.add (argument);

        if (runCliGit (inRepository).failed())
            runCliGit (makeRepository);
    }

    created.folder = File();

    auto text = "Created " + name + " in " + destination.getFullPathName() + " from the template " + chosen.value->variant;

    if (frameworkVersion.isNotEmpty())
        text << ", with YUP " << frameworkVersion;

    text << "\n\nTo build it:\n  cd " << destination.getRelativePathFrom (workingFolder) << "\n  cmake -B build\n  cmake --build build";

    return CliResult::ok (data, text);
}

} // namespace

//==============================================================================

CliCommand makeCliNewCommand()
{
    return { "new", "<name>", "Creates a project from a template, with its manifest, its lock and the bootstrap",
             { { "--template", "<name|url|dir>", "A variant of the templates of YUP, or the repository or the folder of a template" },
               { "--variant", "<name>", "The variant of the template to take, its default one otherwise" },
               { "--yup", "<range|dir>", "The framework: a range of releases or a checkout, the one of the template otherwise" },
               { "--dir", "<dir>", "Where to create the project, a folder with its name otherwise" },
               { "--company", "<name>", "The company of the project" },
               { "--bundle-id", "<id>", "The bundle identifier of the project" },
               { "--description", "<text>", "The description of the project" },
               { "--no-git", "", "Don't make the project a repository" },
               { "--no-sync", "", "Don't lock nor fetch what the project depends on" },
               { "--dry-run", "", "Tell what would be created without writing anything" } },
             runNew };
}
