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
#include "yup_CliHash.h"
#include "yup_CliIndex.h"
#include "yup_CliManifestEditor.h"
#include "yup_CliModuleCheck.h"
#include "yup_CliProject.h"
#include "yup_CliRegistry.h"
#include "yup_CliVersion.h"

#include <ctime>

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

String quote (const String& text)
{
    return CliManifestEditor::quoteYaml (text);
}

String toYamlList (const StringArray& items)
{
    StringArray quoted;
    for (const auto& item : items)
        quoted.add (quote (item));

    return "[" + quoted.joinIntoString (", ") + "]";
}

StringArray toStrings (const var& value)
{
    StringArray strings;

    if (const auto* items = value.getArray())
        for (const auto& item : *items)
            strings.add (item.toString());

    return strings;
}

ResultValue<String> runGit (const File& folder, std::initializer_list<String> arguments)
{
    StringArray command { "-C" };
    command.add (folder.getFullPathName());

    for (const auto& argument : arguments)
        command.add (argument);

    return runCliGit (command);
}

ResultValue<String> runGh (std::initializer_list<String> arguments)
{
    StringArray command;
    command.add (SystemStats::getEnvironmentVariable ("YUP_GH", "gh"));

    for (const auto& argument : arguments)
        command.add (argument);

    return runCliProcess (command);
}

/** Takes the values of the options of a command out of its arguments, or tells the one that has none. */
std::optional<CliError> takeValues (ArgumentList& arguments, std::initializer_list<std::pair<const char*, String*>> options)
{
    for (const auto& [option, value] : options)
    {
        if (! arguments.containsOption (option))
            continue;

        *value = arguments.removeValueForOption (option).value_or (String());

        if (value->isEmpty())
            return makeError (CliErrorCode::usage, String (option) + " takes a value");
    }

    return std::nullopt;
}

//==============================================================================
/** A file of a change of a registry: its path in the registry, and its text or the file it is a copy of. */
struct RegistryFile
{
    String path, text;
    File source;
};

/** A checkout of a registry that a change is written in, and how it becomes a pull request. */
struct RegistryCheckout
{
    File folder;

    /** The repository of the registry, the login of who publishes and the branch of the change: empty when the checkout is the one of the user. */
    String upstream, login, branch, remote;
    bool isOwner = false;
};

/** The checkout to change: the one given, or a clone of the registry or the user's fork. */
CliOutcome<RegistryCheckout> openRegistry (const CliContext& context, const String& registryFolder, const String& branch)
{
    RegistryCheckout checkout;

    if (registryFolder.isNotEmpty())
    {
        checkout.folder = File::getCurrentWorkingDirectory().getChildFile (registryFolder);

        if (! checkout.folder.getChildFile ("registry/modules").isDirectory())
            return makeError (CliErrorCode::notFound, checkout.folder.getFullPathName() + " is not a checkout of a registry");

        return checkout;
    }

    const auto hint = "--registry-dir <checkout> writes the change in a checkout of the registry, for a pull request made by hand";

    if (context.options.offline)
        return makeError (CliErrorCode::network, "a pull request can't be opened offline", hint);

    // The repository of the registry is told by its index, and the fork of the user has its name
    CliIndex index (getCliDefaultRegistry(), false);
    const auto config = index.read ("config.json");
    if (config.failed())
        return *config.error;

    checkout.upstream = (*config.value)["repository"].toString().trimCharactersAtEnd ("/").upToLastOccurrenceOf (".git", false, false);
    checkout.branch = branch;

    const auto name = checkout.upstream.fromLastOccurrenceOf ("/", false, false);
    const auto host = checkout.upstream.upToLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf ("/", false, false);

    if (! checkout.upstream.startsWith ("https://") || name.isEmpty() || host.length() < 9)
        return makeError (CliErrorCode::notFound, "the registry " + index.getLocation() + " does not tell the repository it is made from", hint);

    const auto login = runGh ({ "api", "user", "--hostname", host.fromFirstOccurrenceOf ("://", false, false), "--jq", ".login" });
    if (login.failed() || login.getReference().trim().isEmpty())
        return makeError (CliErrorCode::toolchainMissing, "gh, the command of GitHub, is needed to open the pull request, signed in with gh auth login", hint);

    checkout.login = login.getReference().trim();
    checkout.remote = host + "/" + checkout.login + "/" + name + ".git";
    checkout.isOwner = checkout.remote.equalsIgnoreCase (checkout.upstream + ".git");

    const CliStep step ("Preparing a checkout of " + checkout.upstream);

    if (! checkout.isOwner)
    {
        if (const auto forked = runGh ({ "repo", "fork", checkout.upstream, "--clone=false" }); forked.failed())
            return makeError (CliErrorCode::network, "can't fork " + checkout.upstream + ": " + forked.getErrorMessage(), hint);
    }

    checkout.folder = getCliHomeFolder().getChildFile ("cache/publish").getChildFile (name);

    if (! checkout.folder.getChildFile (".git").isDirectory())
    {
        deleteCliFolder (checkout.folder);

        if (const auto cloned = runCliGit (StringArray { "clone", "--quiet", checkout.remote.toRawUTF8(), checkout.folder.getFullPathName().toRawUTF8() }); cloned.failed())
            return makeError (CliErrorCode::network, "can't clone " + checkout.remote + ": " + cloned.getErrorMessage(), hint);
    }

    // The change starts from the registry as it is now, whatever the fork has
    for (const auto& step : { StringArray { "fetch", "--quiet", (checkout.upstream + ".git").toRawUTF8(), "HEAD" },
                              StringArray { "checkout", "--quiet", "--force", "-B", branch.toRawUTF8(), "FETCH_HEAD" },
                              StringArray { "clean", "--quiet", "-fd" } })
    {
        StringArray command { "-C", checkout.folder.getFullPathName().toRawUTF8() };
        command.addArray (step);

        if (const auto done = runCliGit (command); done.failed())
            return makeError (CliErrorCode::network, "can't prepare the checkout of the registry: " + done.getErrorMessage(), hint);
    }

    return checkout;
}

bool writeRegistryFiles (const File& folder, const std::vector<RegistryFile>& files)
{
    for (const auto& file : files)
    {
        const auto target = folder.getChildFile (file.path);

        if (! target.getParentDirectory().createDirectory().wasOk())
            return false;

        if (! (file.source != File() ? file.source.copyFileTo (target) : target.replaceWithText (file.text, false, false, "\n")))
            return false;
    }

    return true;
}

/** Commits and pushes the change and opens the pull request. Returns its address. */
CliOutcome<String> openPullRequest (const RegistryCheckout& checkout, const String& title, const String& body)
{
    const CliStep step ("Opening the pull request");

    // The cached clone's origin may belong to another account.
    StringArray push { "push", "--quiet" };
    if (! checkout.isOwner)
        push.add ("--force");
    push.add (checkout.remote);
    push.add (checkout.branch);

    for (const auto& step : { StringArray { "add", "--all" },
                              StringArray { "commit", "--quiet", "--message", title.toRawUTF8() },
                              push })
    {
        StringArray command { "-C", checkout.folder.getFullPathName().toRawUTF8() };
        command.addArray (step);

        if (const auto done = runCliGit (command); done.failed())
            return makeError (CliErrorCode::network, "can't push the change to " + checkout.remote + ": " + done.getErrorMessage());
    }

    const auto head = checkout.isOwner ? checkout.branch : checkout.login + ":" + checkout.branch;
    const auto created = runGh ({ "pr", "create", "--repo", checkout.upstream, "--head", head, "--title", title, "--body", body });
    if (created.failed())
        return makeError (CliErrorCode::network, "the change is pushed to the branch " + checkout.branch + " of " + checkout.remote + ", but the pull request can't be opened: " + created.getErrorMessage());

    const auto lines = StringArray::fromLines (created.getReference().trim());
    return lines[lines.size() - 1];
}

/** The result of a command that changed a registry: the pull request it opened, or what is left to do by hand. */
CliResult finishChange (const RegistryCheckout& checkout, const std::vector<RegistryFile>& files, const String& title, const String& body, DynamicObject::Ptr data, bool isDryRun)
{
    Array<var> described;
    StringArray paths;

    for (const auto& file : files)
    {
        paths.add (file.path);
        described.add (file.source != File() ? makeCliObject ({ { "path", file.path }, { "copyOf", file.source.getFullPathName() } })
                                             : makeCliObject ({ { "path", file.path }, { "text", file.text } }));
    }

    data->setProperty ("files", described);

    if (isDryRun)
    {
        String text = "Would write in the registry:";

        for (const auto& file : files)
            text << "\n\n" << file.path << (file.source != File() ? "  (a copy of " + file.source.getFullPathName() + ")" : ":\n" + file.text.trimEnd());

        return CliResult::ok (var (data.get()), text);
    }

    data->setProperty ("registry", checkout.folder.getFullPathName());

    if (checkout.upstream.isEmpty())
        return CliResult::ok (var (data.get()), "Wrote " + paths.joinIntoString (", ") + " in " + checkout.folder.getFullPathName()
                                                    + "\n\nCommit them on a branch, push it and open a pull request named '" + title + "'."
                                                    + "\nA maintainer of the registry approves it before it is merged.");

    const auto address = openPullRequest (checkout, title, body);
    if (address.failed())
        return CliResult::fail (*address.error);

    data->setProperty ("pullRequest", *address.value);
    return CliResult::ok (var (data.get()), "Opened " + *address.value + "\nIt is checked, then approved by a maintainer of the registry before it is merged.");
}

//==============================================================================

CliResult runPublish (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");
    const auto isHosted = arguments.removeOptionIfFound ("--hosted");

    String registryFolder, owner, vendorName;
    if (const auto error = takeValues (arguments, { { "--registry-dir", &registryFolder }, { "--owner", &owner }, { "--vendor-name", &vendorName } }))
        return CliResult::fail (*error);

    if (arguments.size() > 1)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + arguments[1].text + "'", "run 'yup help publish'");

    const auto folder = arguments.size() == 1 ? File::getCurrentWorkingDirectory().getChildFile (arguments[0].text) : File::getCurrentWorkingDirectory();

    if (! folder.isDirectory())
        return CliResult::fail (CliErrorCode::notFound, "'" + folder.getFullPathName() + "' is not a folder");

    // ==== The module, which has to be ready
    const auto report = checkCliModule (folder);

    if (! report.problems.isEmpty())
    {
        auto result = CliResult::fail (CliErrorCode::validationFailed, String (report.problems.size()) + (report.problems.size() == 1 ? " problem in " : " problems in ") + report.name);
        result.error->problems = report.problems;
        return result;
    }

    const auto& name = report.name;
    const auto vendor = report.declaration.get ("vendor");
    const auto version = report.declaration.get ("version");
    const auto& info = report.manifest.moduleInfo;

    // ==== Where its sources are: in the registry, or at a commit of its repository that anyone can fetch
    String source = "  hosted: true\n";

    if (! isHosted)
    {
        const auto commit = runGit (folder, { "rev-parse", "HEAD" });
        const auto prefix = runGit (folder, { "rev-parse", "--show-prefix" });
        const auto changes = runGit (folder, { "status", "--porcelain", "--", "." });
        // The address as it is written, and not as the configuration of this machine rewrites it
        const auto origin = runGit (folder, { "config", "--get", "remote.origin.url" });

        if (commit.failed() || prefix.failed() || changes.failed())
            return CliResult::fail (CliErrorCode::usage, folder.getFullPathName() + " is not in a git repository", "--hosted publishes the sources in the registry itself");

        if (changes.getReference().trim().isNotEmpty())
            return CliResult::fail (CliErrorCode::usage, name + " has changes that are not committed: a version is a commit of its repository");

        auto repository = origin.wasOk() ? origin.getReference().trim() : String();

        if (repository.startsWith ("git@") && repository.containsChar (':'))
            repository = "https://" + repository.fromFirstOccurrenceOf ("@", false, false).replaceCharacter (':', '/');

        if (! repository.startsWith ("https://"))
            return CliResult::fail (CliErrorCode::usage, "the repository of " + name + " has no remote origin that anyone can fetch over https", "--hosted publishes the sources in the registry itself");

        if (const auto branches = runGit (folder, { "branch", "--remotes", "--contains", commit.getReference().trim() }); branches.failed() || branches.getReference().trim().isEmpty())
            return CliResult::fail (CliErrorCode::usage, "the commit of " + name + " is not pushed: the registry fetches it from " + repository, "git push, then publish again");

        const auto subdir = prefix.getReference().trim().trimCharactersAtEnd ("/");

        source = "  git: " + quote (repository) + "\n  commit: \"" + commit.getReference().trim() + "\"\n  subdir: " + quote (subdir.isEmpty() ? String (".") : subdir) + "\n";
    }

    // ==== The files of the registry
    const auto entry = "registry/modules/" + name + "/";
    std::vector<RegistryFile> files;

    String versionText;
    versionText << "version: " << version << "\nsource:\n" << source
                << "treeHash: " << report.treeHash << "\n"
                << "license: " << quote (report.declaration.get ("license")) << "\n"
                << "yup: " << quote (report.manifest.framework.range) << "\n";

    if (! report.manifest.dependencies.empty())
    {
        versionText << "dependencies:\n";

        for (const auto& dependency : report.manifest.dependencies)
            versionText << "  " << dependency.name << ":" << (dependency.range.isNotEmpty() ? " " + quote (dependency.range) : String()) << "\n";
    }

    versionText << "platforms: " << toYamlList (toStrings (info["platforms"])) << "\n";

    for (const auto* key : { "cmake", "example" })
        if (const auto value = info[key].toString(); value.isNotEmpty())
            versionText << key << ": " << quote (value) << "\n";

    const auto branch = "publish/" + name + "-" + version;
    RegistryCheckout checkout;

    if (! isDryRun || registryFolder.isNotEmpty())
    {
        const auto opened = openRegistry (context, registryFolder, branch);
        if (opened.failed())
            return CliResult::fail (*opened.error);

        checkout = *opened.value;
    }

    const auto versionFile = checkout.folder.getChildFile (entry + "versions/" + version + ".yaml");

    if (checkout.folder != File() && versionFile.existsAsFile())
        return CliResult::fail (CliErrorCode::usage, name + " " + version + " is published already, and a version never changes", "change the version of the declaration to publish what is new");

    // What the owners of the module wrote in the registry stays: its maintainers and its deprecation
    const auto existing = checkout.folder != File() ? CliRegistry::read (checkout.folder) : CliRegistry();
    const auto* published = existing.findModule (name);

    String moduleText;
    moduleText << "name: " << name << "\nsummary: " << quote (info["summary"].toString()) << "\ncategories: " << toYamlList (toStrings (info["categories"])) << "\n";

    if (const auto keywords = toStrings (info["keywords"]); ! keywords.isEmpty())
        moduleText << "keywords: " << toYamlList (keywords) << "\n";

    for (const auto* key : { "homepage", "repository", "documentation" })
        if (const auto value = info[key].toString(); value.isNotEmpty())
            moduleText << key << ": " << quote (value) << "\n";

    if (published != nullptr && ! published->maintainers.isEmpty())
        moduleText << "maintainers: " << toYamlList (published->maintainers) << "\n";

    const auto addImage = [&] (const String& path)
    {
        const auto target = "images/" + path.fromLastOccurrenceOf ("/", false, false);
        files.push_back ({ entry + target, {}, folder.getChildFile (path) });
        return target;
    };

    const auto icon = info["images"]["icon"].toString();
    const auto cover = info["images"]["cover"].toString();
    const auto screenshots = toStrings (info["images"]["screenshots"]);

    if (icon.isNotEmpty() || cover.isNotEmpty() || ! screenshots.isEmpty())
    {
        moduleText << "images:\n";

        if (icon.isNotEmpty())
            moduleText << "  icon: " << quote (addImage (icon)) << "\n";

        if (cover.isNotEmpty())
            moduleText << "  cover: " << quote (addImage (cover)) << "\n";

        StringArray targets;
        for (const auto& screenshot : screenshots)
            targets.add (addImage (screenshot));

        if (! targets.isEmpty())
            moduleText << "  screenshots: " << toYamlList (targets) << "\n";
    }

    if (published != nullptr && published->deprecated.isNotEmpty())
        moduleText << "deprecated: " << quote (published->deprecated) << "\n";

    files.push_back ({ entry + "module.yaml", moduleText, {} });
    files.push_back ({ entry + "versions/" + version + ".yaml", versionText, {} });

    if (const auto readme = folder.getChildFile (info["readme"].toString().isNotEmpty() ? info["readme"].toString() : String ("README.md")); readme.existsAsFile())
        files.push_back ({ entry + "README.md", {}, readme });

    // The first module of a vendor claims its prefix for who publishes it
    const auto isNewVendor = checkout.folder != File() && existing.findVendor (vendor) == nullptr;

    if (isNewVendor)
    {
        if (owner.isEmpty())
            owner = checkout.login;

        if (owner.isEmpty())
            return CliResult::fail (CliErrorCode::usage, "the registry has no vendor " + vendor + " yet", "--owner <login> is the GitHub login that will own it, and --vendor-name <name> how it is shown");

        files.push_back ({ "registry/vendors/" + vendor + ".yaml", "name: " + quote (vendorName.isNotEmpty() ? vendorName : vendor) + "\nowners: " + toYamlList ({ owner.toRawUTF8() }) + "\n", {} });
    }

    const auto destination = checkout.folder.getChildFile ("hosted").getChildFile (name);
    const auto copySources = isHosted && (checkout.folder == File() || folder != destination);
    if (copySources)
    {
        // A different spelling of the same folder must never cause the author's sources to be deleted.
        if (checkout.folder != File() && destination.exists()
            && (folder.isAChildOf (destination) || destination.isAChildOf (folder)
                || destination.isSymbolicLink() || folder.getFileIdentifier() == destination.getFileIdentifier()))
            return CliResult::fail (CliErrorCode::usage, "can't safely replace " + destination.getFullPathName());

        const auto listed = listCliTreeFiles (folder);
        if (listed.failed())
            return CliResult::fail (CliErrorCode::internal, listed.getErrorMessage());

        for (const auto& [path, file] : listed.getReference())
            files.push_back ({ "hosted/" + name + "/" + String::fromUTF8 (path.c_str()), {}, file });
    }

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("name", name);
    data->setProperty ("version", version);
    data->setProperty ("treeHash", report.treeHash);
    data->setProperty ("isNewModule", checkout.folder != File() && published == nullptr);
    data->setProperty ("isNewVendor", isNewVendor);

    if (! isDryRun)
    {
        // The sources of the version replace the ones of the version before it
        if (copySources && destination.exists() && ! deleteCliFolder (destination))
            return CliResult::fail (CliErrorCode::internal, "can't replace " + destination.getFullPathName());

        if (! writeRegistryFiles (checkout.folder, files))
            return CliResult::fail (CliErrorCode::internal, "can't write in " + checkout.folder.getFullPathName());

        // What was written has to be a registry that is valid, or the version is taken back
        if (const auto written = CliRegistry::read (checkout.folder); ! written.problems.isEmpty())
        {
            versionFile.deleteFile();

            auto result = CliResult::fail (CliErrorCode::validationFailed, name + " " + version + " can't be published in the registry as it is");
            result.error->problems = written.problems;
            return result;
        }
    }

    const auto body = name + " " + version + ", published with yup publish.\n\n- license: " + report.declaration.get ("license") + "\n- yup: " + report.manifest.framework.range
                    + "\n- tree hash: " + report.treeHash + "\n";

    return finishChange (checkout, files, name + " " + version, body, data, isDryRun);
}

//==============================================================================

CliResult runYank (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");
    const auto isUndo = arguments.removeOptionIfFound ("--undo");

    String registryFolder, reason;
    if (const auto error = takeValues (arguments, { { "--registry-dir", &registryFolder }, { "--reason", &reason } }))
        return CliResult::fail (*error);

    const auto name = arguments.size() == 1 ? arguments[0].text.upToFirstOccurrenceOf ("@", false, false) : String();
    const auto version = arguments.size() == 1 ? arguments[0].text.fromFirstOccurrenceOf ("@", false, false) : String();

    if (name.isEmpty() || version.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup yank takes a version of a module: <module>@<version>", "run 'yup help yank'");

    if (reason.isEmpty() != isUndo)
        return CliResult::fail (CliErrorCode::usage, isUndo ? "--undo takes no reason" : "--reason <text> tells why the version should not be used");

    const auto opened = openRegistry (context, registryFolder, String (isUndo ? "unyank/" : "yank/") + name + "-" + version);
    if (opened.failed())
        return CliResult::fail (*opened.error);

    const auto path = "registry/modules/" + name + "/versions/" + version + ".yaml";
    const auto file = opened.value->folder.getChildFile (path);

    if (! file.existsAsFile())
        return CliResult::fail (CliErrorCode::notFound, "the registry has no " + name + " " + version);

    CliManifestEditor editor (file.loadFileAsString());

    if (isUndo && ! editor.contains ({ "yanked" }))
        return CliResult::fail (CliErrorCode::usage, name + " " + version + " is not yanked");

    // A version that is yanked already gets its new reason, and one that is not gets a last line
    const auto isYanked = editor.contains ({ "yanked" });

    if (const auto changed = isUndo ? editor.remove ({ "yanked" }) : isYanked ? editor.set ({ "yanked" }, quote (reason)) : Result::ok(); changed.failed())
        return CliResult::fail (CliErrorCode::internal, changed.getErrorMessage());

    const auto text = isUndo || isYanked ? editor.toString() : editor.toString().trimEnd() + "\nyanked: " + quote (reason) + "\n";
    const std::vector<RegistryFile> files { { path, text, {} } };

    if (! isDryRun && ! writeRegistryFiles (opened.value->folder, files))
        return CliResult::fail (CliErrorCode::internal, "can't write " + file.getFullPathName());

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("name", name);
    data->setProperty ("version", version);
    data->setProperty ("yanked", ! isUndo);

    const auto title = String (isUndo ? "Unyank " : "Yank ") + name + " " + version;
    return finishChange (*opened.value, files, title, isUndo ? title + "." : title + ": " + reason, data, isDryRun);
}

//==============================================================================

const char* const iscLicense = R"(Copyright (c) {year} {holder}

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR
OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THIS SOFTWARE.
)";

CliResult runModuleNew (const CliContext& context)
{
    auto arguments = context.arguments;

    String directory, summary = "A module", license = "ISC", framework = ">=2.0", holder;
    if (const auto error = takeValues (arguments, { { "--dir", &directory }, { "--summary", &summary }, { "--license", &license }, { "--yup", &framework }, { "--holder", &holder } }))
        return CliResult::fail (*error);

    if (arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup module new takes the name of the module", "run 'yup help module new'");

    const auto name = arguments[0].text;
    const auto vendor = name.upToFirstOccurrenceOf ("_", false, false);

    if (! isCliModuleName (name))
        return CliResult::fail (CliErrorCode::usage, "'" + name + "' is not the name of a module", "a name is a vendor id, alone or with an underscore and lowercase words: acme or acme_knobs");

    if (! isCliSpdxExpression (license) || ! CliVersionRange::parse (framework).has_value())
        return CliResult::fail (CliErrorCode::usage, "--license takes an SPDX expression such as MIT, and --yup a range of versions such as \">=2.0\"");

    // The folder of a module has its name
    const auto folder = File::getCurrentWorkingDirectory().getChildFile (directory.isNotEmpty() ? directory : String (".")).getChildFile (name);

    if (folder.exists())
        return CliResult::fail (CliErrorCode::usage, folder.getFullPathName() + " is there already");

    String header;
    header << "/*\n  BEGIN_YUP_MODULE_DECLARATION\n\n"
           << "    ID:               " << name << "\n"
           << "    vendor:           " << vendor << "\n"
           << "    version:          " << cliInitialVersion << "\n"
           << "    name:             " << name << "\n"
           << "    description:      " << summary << "\n"
           << "    license:          " << license << "\n\n"
           << "    dependencies:     yup_core\n\n"
           << "  END_YUP_MODULE_DECLARATION\n*/\n\n#pragma once\n\n#include <yup_core/yup_core.h>\n";

    String manifest;
    manifest << "manifest: 1\n\nmodule:\n  summary: " << quote (summary) << "\n  categories: [utilities]\n  platforms: [mac, ios, windows, linux, android, wasm]\n\n"
             << "yup:\n  version: " << quote (framework) << "\n\ndependencies:\n  yup_core:\n";

    std::vector<RegistryFile> files { { name + ".h", header, {} },
                                      { name + ".cpp", "#include \"" + name + ".h\"\n", {} },
                                      { "yup.yaml", manifest, {} },
                                      { "README.md", "# " + name + "\n\n" + summary + "\n", {} } };

    if (license == "ISC")
    {
        const auto now = std::time (nullptr);
        char year[8] = {};
        std::strftime (year, sizeof (year), "%Y", std::gmtime (&now));

        files.push_back ({ "LICENSE", String (iscLicense).replace ("{year}", year).replace ("{holder}", holder.isNotEmpty() ? holder : vendor), {} });
    }

    if (! writeRegistryFiles (folder, files))
        return CliResult::fail (CliErrorCode::internal, "can't write in " + folder.getFullPathName());

    String text;
    text << "Created the module " << name << " in " << folder.getFullPathName()
         << (license == "ISC" ? "" : "\nAdd a LICENSE file with the text of " + license)
         << "\n\nyup add " << name << " --path <the folder>   uses it in a project\nyup module check                        tells when it is ready to publish";

    return CliResult::ok (makeCliObject ({ { "name", name }, { "root", folder.getFullPathName() }, { "version", cliInitialVersion } }), text);
}

} // namespace

//==============================================================================

CliCommand makeCliModuleNewCommand()
{
    return { "module new", "<name>", "Creates the folder of a module: its header with the declaration, its source, its manifest and a README",
             { { "--dir", "<dir>", "Where to create the folder of the module, here otherwise" },
               { "--summary", "<text>", "What the module is, in one line" },
               { "--license", "<spdx>", "The license of the module, ISC otherwise" },
               { "--yup", "<range>", "The versions of the framework the module supports, >=2.0 otherwise" },
               { "--holder", "<name>", "Who holds the copyright, for the LICENSE file" } },
             runModuleNew };
}

CliCommand makeCliPublishCommand()
{
    return { "publish", "[<dir>]", "Writes the entry of a version of a module in the registry, and opens the pull request that publishes it",
             { { "--hosted", "", "Keep the sources of the module in the registry, and not in a repository of its own" },
               { "--registry-dir", "<dir>", "Write the entry in this checkout of the registry, and open no pull request" },
               { "--owner", "<login>", "The GitHub login that owns a vendor that is new to the registry" },
               { "--vendor-name", "<name>", "How a vendor that is new to the registry is shown" },
               { "--dry-run", "", "Print the files without writing anything" } },
             runPublish };
}

CliCommand makeCliYankCommand()
{
    return { "yank", "<module>@<version>", "Opens the pull request that takes a version out of new resolutions",
             { { "--reason", "<text>", "Why the version should not be used" },
               { "--undo", "", "Make the version usable again" },
               { "--registry-dir", "<dir>", "Change this checkout of the registry, and open no pull request" },
               { "--dry-run", "", "Print the file without writing anything" } },
             runYank };
}
