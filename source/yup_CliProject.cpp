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

#include "yup_CliProject.h"
#include "yup_CliGit.h"
#include "yup_CliHash.h"
#include "yup_CliModuleDeclaration.h"
#include "yup_CliResolver.h"
#include "yup_CliVersion.h"

#include "yup_CliBootstrapData.h"

#include <algorithm>

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

/** Writes a text file with the line endings of the text, replacing it only when it differs. */
bool writeText (const File& file, const String& text)
{
    if (file.existsAsFile() && file.loadFileAsString() == text)
        return true;

    return file.getParentDirectory().createDirectory().wasOk() && file.replaceWithText (text, false, false, "\n");
}

//==============================================================================
/** The commit and the tree hash a folder of .yup was fetched at, as the bootstrap also reads and writes them. */
struct Stamp
{
    static Stamp read (const File& file)
    {
        const auto json = JSON::parse (file);
        return { json["commit"].toString(), json["treeHash"].toString() };
    }

    bool write (const File& file) const
    {
        return writeText (file, "{\n  \"commit\": \"" + commit + "\",\n  \"treeHash\": \"" + treeHash + "\"\n}\n");
    }

    String commit;
    String treeHash;
};

//==============================================================================
/** A commit, tag or branch of a repository, as a manifest names it. */
struct GitReference
{
    String repository;
    String rev;
    String tag;
    String branch;

    /** What is looked up in the repository: empty for a commit, which is not looked up. */
    String getName() const
    {
        if (rev.isNotEmpty())
            return {};

        return tag.isNotEmpty()    ? "refs/tags/" + tag
             : branch.isNotEmpty() ? "refs/heads/" + branch
                                   : String ("HEAD");
    }

    /** A branch, or nothing at all, moves: a lock keeps the commit it found there until `yup update`. */
    bool isMoving() const { return rev.isEmpty() && tag.isEmpty(); }
};

CliOutcome<String> findCommit (const GitReference& reference, const String& where, const CliSyncOptions& options)
{
    if (reference.rev.isNotEmpty())
    {
        if (! isCliGitCommit (reference.rev))
            return makeError (CliErrorCode::manifestInvalid, where + ".rev must be a full commit id: 40 hex digits");

        return reference.rev;
    }

    if (options.isOffline)
        return makeError (CliErrorCode::network, where + " can't be looked up in " + reference.repository + " offline");

    const auto name = reference.getName();
    const auto commit = findCliGitCommit (reference.repository, name);

    if (commit.failed())
        return makeError (CliErrorCode::network, where + ": " + commit.getErrorMessage());

    if (commit.getReference().isEmpty())
        return makeError (CliErrorCode::notFound, where + ": " + reference.repository + " has no " + name);

    return commit.getReference();
}

//==============================================================================
/** What a module folder tells about itself. */
struct ModuleInfo
{
    String vendor;
    String version;
    String cmake;
    StringArray dependencies;
};

CliOutcome<ModuleInfo> readModule (const File& folder, const String& name)
{
    const auto header = folder.getChildFile (name + ".h");

    if (! header.existsAsFile())
        return makeError (CliErrorCode::notFound, folder.getFullPathName() + " is not the module " + name + ": it has no " + name + ".h");

    const auto declaration = CliModuleDeclaration::parse (header.loadFileAsString());

    if (declaration.failed())
        return makeError (CliErrorCode::manifestInvalid, name + ".h: " + declaration.getErrorMessage());

    ModuleInfo info;
    info.vendor = declaration.getReference().get ("vendor");
    info.version = declaration.getReference().get ("version");
    info.dependencies = declaration.getReference().getDependencies();

    if (info.vendor.isEmpty() || info.version.isEmpty())
        return makeError (CliErrorCode::manifestInvalid, name + ".h: the declaration needs a vendor and a version");

    if (const auto manifestFile = folder.getChildFile ("yup.yaml"); manifestFile.existsAsFile())
    {
        const auto manifest = CliManifest::parse (manifestFile.loadFileAsString());

        if (manifest.failed())
        {
            auto error = makeError (CliErrorCode::manifestInvalid, "the yup.yaml of " + name + " is not valid");
            error.problems = StringArray::fromLines (manifest.getErrorMessage());
            return error;
        }

        info.cmake = manifest.getReference().moduleInfo["cmake"].toString();
    }

    return info;
}

//==============================================================================
/** The framework a project builds with: what the lock says of it, and where it is. */
struct Framework
{
    CliLockFramework lock;
    CliFrameworkInfo info;
    bool wasFetched = false;
};

CliOutcome<Framework> resolveFramework (const File& root, const CliFramework& wanted, const std::optional<CliLock>& oldLock, const CliSyncOptions& options)
{
    Framework framework;
    File folder;

    if (wanted.kind == CliFramework::Kind::path)
    {
        folder = root.getChildFile (wanted.path);
        framework.lock.source = "path";
        framework.lock.path = wanted.path.replaceCharacter ('\\', '/');
    }
    else
    {
        const auto isRelease = wanted.kind == CliFramework::Kind::version;
        const GitReference reference { isRelease ? getCliFrameworkRepository() : wanted.git, wanted.rev, wanted.tag, wanted.branch };
        const auto range = CliVersionRange::parse (wanted.range);

        framework.lock.source = "git";
        framework.lock.git = reference.repository;
        framework.lock.reference = isRelease ? String() : reference.getName();

        // A lock keeps what it pins for as long as the manifest still asks for the same
        if (oldLock.has_value() && ! options.updates ("yup") && oldLock->framework.source == "git" && oldLock->framework.git == reference.repository && oldLock->framework.reference == framework.lock.reference)
        {
            const auto lockedVersion = CliVersion::parse (oldLock->framework.version);
            const auto isAllowed = isRelease ? (range.has_value() && lockedVersion.has_value() && range->matches (*lockedVersion))
                                             : reference.isMoving();

            if (isAllowed)
                framework.lock.commit = oldLock->framework.commit;
        }

        if (framework.lock.commit.isEmpty() && isRelease)
        {
            if (options.isOffline)
                return makeError (CliErrorCode::network, "the releases of YUP can't be listed offline");

            const auto tags = listCliGitTags (reference.repository);
            if (tags.failed())
                return makeError (CliErrorCode::network, "can't list the releases of YUP: " + tags.getErrorMessage());

            std::optional<CliVersion> newest;

            for (const auto& tag : tags.getReference())
            {
                const auto version = tag.name.startsWith ("v") ? CliVersion::parse (tag.name.substring (1)) : std::nullopt;

                if (version.has_value() && range.has_value() && range->matches (*version) && (! newest.has_value() || *newest < *version))
                {
                    newest = version;
                    framework.lock.commit = tag.commit;
                }
            }

            if (! newest.has_value())
                return makeError (CliErrorCode::resolutionFailed, "no release of YUP is in the range " + wanted.range, "the releases are the tags v<version> of " + reference.repository);
        }
        else if (framework.lock.commit.isEmpty())
        {
            const auto commit = findCommit (reference, "yup", options);
            if (commit.failed())
                return *commit.error;

            framework.lock.commit = *commit.value;
        }

        folder = root.getChildFile (".yup/yup");
        const auto stampFile = root.getChildFile (".yup/yup.json");

        if (Stamp::read (stampFile).commit != framework.lock.commit || ! folder.getChildFile ("CMakeLists.txt").existsAsFile())
        {
            if (options.isOffline)
                return makeError (CliErrorCode::network, "YUP at " + framework.lock.commit + " is not in .yup and can't be fetched offline");

            if (const auto fetched = checkoutCliGitCommit (reference.repository, framework.lock.commit, folder); fetched.failed())
                return makeError (CliErrorCode::network, "can't fetch YUP at " + framework.lock.commit + ": " + fetched.getErrorMessage());

            Stamp { framework.lock.commit, {} }.write (stampFile);
            framework.wasFetched = true;
        }
    }

    const auto info = readCliFrameworkInfo (folder);
    if (info.failed())
        return makeError (CliErrorCode::manifestInvalid, info.getErrorMessage());

    framework.info = info.getReference();
    framework.lock.version = framework.info.version;
    return framework;
}

//==============================================================================
/** A module a project depends on that the framework does not provide. */
struct Package
{
    CliLockPackage lock;
    bool wasFetched = false;
};

CliOutcome<Package> resolvePackage (const File& root, const CliDependency& wanted, const std::optional<CliLock>& oldLock, const CliSyncOptions& options)
{
    const auto where = "dependencies." + wanted.name;

    Package package;
    package.lock.name = wanted.name;

    File folder;

    if (wanted.kind == CliDependency::Kind::path)
    {
        folder = root.getChildFile (wanted.path);

        if (folder.getFileName() != wanted.name)
            return makeError (CliErrorCode::manifestInvalid, where + ".path: the folder of a module has the name of the module");

        package.lock.source = "path";
        package.lock.path = wanted.path.replaceCharacter ('\\', '/');
    }
    else if (wanted.kind == CliDependency::Kind::git)
    {
        const GitReference reference { wanted.git, wanted.rev, wanted.tag, wanted.branch };
        const auto subdir = wanted.subdir.isEmpty() ? String (".") : wanted.subdir.replaceCharacter ('\\', '/');

        if (subdir != "." && subdir.fromLastOccurrenceOf ("/", false, false) != wanted.name)
            return makeError (CliErrorCode::manifestInvalid, where + ".subdir: the folder of a module has the name of the module");

        const auto locked = oldLock.has_value() ? std::find_if (oldLock->packages.begin(), oldLock->packages.end(), [&] (const CliLockPackage& other)
        {
            return other.name == wanted.name && other.source == "git" && other.git == wanted.git && other.subdir == subdir && other.reference == reference.getName();
        })
                                                : std::vector<CliLockPackage>::const_iterator();

        const auto isLocked = oldLock.has_value() && locked != oldLock->packages.end();

        package.lock.source = "git";
        package.lock.git = wanted.git;
        package.lock.reference = reference.getName();
        package.lock.subdir = subdir;

        if (isLocked && reference.isMoving() && ! options.updates (wanted.name))
        {
            package.lock.commit = locked->commit;
        }
        else
        {
            const auto commit = findCommit (reference, where, options);
            if (commit.failed())
                return *commit.error;

            package.lock.commit = *commit.value;
        }

        folder = root.getChildFile (".yup/packages").getChildFile (wanted.name);
        const auto stampFile = root.getChildFile (".yup/packages").getChildFile (wanted.name + ".json");

        if (Stamp::read (stampFile).commit != package.lock.commit || ! folder.isDirectory())
        {
            if (options.isOffline)
                return makeError (CliErrorCode::network, wanted.name + " at " + package.lock.commit + " is not in .yup and can't be fetched offline");

            const auto checkout = root.getChildFile (".yup/tmp").getChildFile (wanted.name);

            if (const auto fetched = checkoutCliGitCommit (wanted.git, package.lock.commit, checkout); fetched.failed())
                return makeError (CliErrorCode::network, "can't fetch " + wanted.name + ": " + fetched.getErrorMessage());

            const auto source = subdir == "." ? checkout : checkout.getChildFile (subdir);

            if (! source.isDirectory())
                return makeError (CliErrorCode::notFound, where + ": " + wanted.git + " has no folder " + subdir + " at " + package.lock.commit);

            // A link would be copied as what it points to here, and as a link by the bootstrap
            if (const auto files = listCliTreeFiles (source); files.failed())
                return makeError (CliErrorCode::validationFailed, wanted.name + ": " + files.getErrorMessage());

            deleteCliFolder (folder);

            if (! source.copyDirectoryTo (folder))
                return makeError (CliErrorCode::internal, "can't copy " + wanted.name + " into " + folder.getFullPathName());

            deleteCliFolder (folder.getChildFile (".git"));
            deleteCliFolder (checkout);
            package.wasFetched = true;
        }

        const auto treeHash = getCliTreeHash (folder);
        if (treeHash.failed())
            return makeError (CliErrorCode::integrity, wanted.name + ": " + treeHash.getErrorMessage());

        package.lock.treeHash = treeHash.getReference();

        if (isLocked && locked->commit == package.lock.commit && locked->treeHash != package.lock.treeHash)
        {
            return makeError (CliErrorCode::integrity,
                              wanted.name + " is not what yup.lock pins: its tree hash is " + package.lock.treeHash + " and not " + locked->treeHash,
                              "delete .yup/packages/" + wanted.name + " to fetch it again");
        }

        Stamp { package.lock.commit, package.lock.treeHash }.write (stampFile);
    }
    else
    {
        jassertfalse; // A module of a registry is resolved first, then fetched as the repository at a commit it is
        return makeError (CliErrorCode::internal, wanted.name + " has no source");
    }

    const auto info = readModule (folder, wanted.name);
    if (info.failed())
        return *info.error;

    package.lock.vendor = info.value->vendor;
    package.lock.version = info.value->version;
    package.lock.cmake = info.value->cmake;
    package.lock.dependencies = info.value->dependencies;
    return package;
}

} // namespace

//==============================================================================

String getCliFrameworkRepository()
{
    return SystemStats::getEnvironmentVariable ("YUP_REPOSITORY", "https://github.com/kunitoki/yup.git");
}

String getCliBootstrapText()
{
    return String::fromUTF8 (reinterpret_cast<const char*> (yupCliBootstrapData));
}

//==============================================================================

std::optional<File> findCliProjectRoot (const File& folder)
{
    for (auto candidate = folder;; candidate = candidate.getParentDirectory())
    {
        if (candidate.getChildFile ("yup.yaml").existsAsFile())
            return candidate;

        if (candidate.isRoot())
            return std::nullopt;
    }
}

CliOutcome<File> findCliProjectRoot()
{
    if (const auto root = findCliProjectRoot (File::getCurrentWorkingDirectory()))
        return *root;

    return makeError (CliErrorCode::manifestInvalid, "there is no yup.yaml in this folder nor in its parents", "yup init creates one");
}

CliOutcome<CliManifest> readCliProjectManifest (const File& root)
{
    const auto parsed = CliManifest::parse (root.getChildFile ("yup.yaml").loadFileAsString());

    if (parsed.failed())
    {
        auto error = makeError (CliErrorCode::manifestInvalid, "yup.yaml is not valid");
        error.problems = StringArray::fromLines (parsed.getErrorMessage());
        return error;
    }

    return parsed.getReference();
}

CliOutcome<CliLock> readCliProjectLock (const File& root)
{
    const auto file = root.getChildFile ("yup.lock");

    if (! file.existsAsFile())
        return makeError (CliErrorCode::manifestInvalid, "there is no yup.lock", "yup sync writes it");

    const auto parsed = CliLock::parse (file.loadFileAsString());

    if (parsed.failed())
    {
        auto error = makeError (CliErrorCode::manifestInvalid, "yup.lock is not valid", "delete it, then yup sync writes it again");
        error.problems = StringArray::fromLines (parsed.getErrorMessage());
        return error;
    }

    return parsed.getReference();
}

bool isCliProjectLockCurrent (const File& root, const CliLock& lock)
{
    MemoryBlock bytes;
    return root.getChildFile ("yup.yaml").loadFileAsData (bytes) && getCliManifestHash (bytes) == lock.manifestHash;
}

//==============================================================================

ResultValue<CliFrameworkInfo> readCliFrameworkInfo (const File& folder)
{
    const auto header = folder.getChildFile ("modules/yup_core/yup_core.h");
    const auto declaration = CliModuleDeclaration::parse (header.loadFileAsString());

    if (! header.existsAsFile() || declaration.failed())
        return makeResultValueFail (folder.getFullPathName() + " is not a checkout of YUP");

    CliFrameworkInfo info;
    info.version = declaration.getReference().get ("version");

    for (const auto* group : { "modules", "thirdparty" })
        for (const auto& module : folder.getChildFile (group).findChildFiles (File::findDirectories, false))
            if (module.getChildFile (module.getFileName() + ".h").existsAsFile())
                info.modules.add (module.getFileName());

    info.modules.sort (false);
    return makeResultValueOk (std::move (info));
}

CliResult withCliSyncWarnings (CliResult result, const CliSyncReport& report)
{
    for (const auto& warning : report.warnings)
        result.warn ("yanked", warning);

    return result;
}

ResultValue<std::vector<CliFrameworkRelease>> listCliFrameworkReleases (const String& repository)
{
    const auto tags = listCliGitTags (repository);
    if (tags.failed())
        return makeResultValueFail (tags.getErrorMessage());

    std::vector<CliFrameworkRelease> releases;

    for (const auto& tag : tags.getReference())
        if (const auto version = tag.name.startsWith ("v") ? CliVersion::parse (tag.name.substring (1)) : std::nullopt; version.has_value() && version->prerelease.isEmpty())
            releases.push_back ({ version->toString(), tag.name, tag.commit, {} });

    std::sort (releases.begin(), releases.end(), [] (const CliFrameworkRelease& first, const CliFrameworkRelease& second)
    {
        return *CliVersion::parse (second.version) < *CliVersion::parse (first.version);
    });

    // A repository without a checkout, which only gets the folders of each release: listing them needs no file
    const CliScopedFolder scratch { CliScopedFolder::makeTemporary ("yup_releases") };
    const auto path = scratch.folder.getFullPathName();

    const auto git = [&path] (std::initializer_list<String> arguments)
    {
        StringArray command { "-C" };
        command.add (path);

        for (const auto& argument : arguments)
            command.add (argument);

        return runCliGit (command);
    };

    if (! scratch.folder.createDirectory().wasOk() || git ({ "init", "--quiet" }).failed())
        return makeResultValueFail ("can't create a repository in " + path);

    CliStep step ("Reading the releases of YUP");

    for (auto& release : releases)
    {
        step.setDetail (release.version);

        if (const auto fetched = git ({ "fetch", "--quiet", "--depth", "1", "--filter=blob:none", repository, release.commit }); fetched.failed())
            return makeResultValueFail (fetched.getErrorMessage());

        const auto files = git ({ "ls-tree", "-r", "--name-only", release.commit, "modules", "thirdparty" });
        if (files.failed())
            return makeResultValueFail (files.getErrorMessage());

        // A module is a folder with a header of its name
        for (const auto& file : StringArray::fromLines (files.getReference()))
        {
            const auto parts = StringArray::fromTokens (file, "/", {});

            if (parts.size() == 3 && parts[2] == parts[1] + ".h")
                release.modules.add (parts[1]);
        }

        release.modules.sort (false);
    }

    return makeResultValueOk (std::move (releases));
}

//==============================================================================

CliOutcome<CliSyncReport> syncCliProject (const File& root, const CliSyncOptions& options)
{
    const auto manifest = readCliProjectManifest (root);
    if (manifest.failed())
        return *manifest.error;

    if (manifest.value->isModule())
        return makeError (CliErrorCode::usage, "this is the manifest of a module", "a module is built from a project that depends on it by path");

    MemoryBlock manifestBytes;
    root.getChildFile ("yup.yaml").loadFileAsData (manifestBytes);
    const auto manifestHash = getCliManifestHash (manifestBytes);

    // ==== What is locked already
    const auto lockFile = root.getChildFile ("yup.lock");
    const auto oldLockText = lockFile.existsAsFile() ? lockFile.loadFileAsString() : String();
    std::optional<CliLock> oldLock;

    if (lockFile.existsAsFile())
    {
        const auto parsed = readCliProjectLock (root);
        if (parsed.failed())
            return *parsed.error;

        oldLock = *parsed.value;
    }

    if (options.isLocked && (! oldLock.has_value() || oldLock->manifestHash != manifestHash))
        return makeError (CliErrorCode::lockStale, "yup.lock was not written for this yup.yaml", "run yup sync without --locked, and commit yup.lock");

    // ==== Every dependency once, whatever the group it is in
    std::vector<CliDependency> wanted;

    const auto collect = [&wanted] (const std::vector<CliDependency>& dependencies)
    {
        for (const auto& dependency : dependencies)
        {
            const auto isKnown = std::any_of (wanted.begin(), wanted.end(), [&] (const CliDependency& other)
            {
                return other.name == dependency.name;
            });

            if (! isKnown)
                wanted.push_back (dependency);
        }
    };

    collect (manifest.value->dependencies);
    for (const auto& group : manifest.value->groups)
        collect (group.dependencies);

    const auto needsGit = manifest.value->framework.kind != CliFramework::Kind::path || std::any_of (wanted.begin(), wanted.end(), [] (const CliDependency& dependency)
    {
        return dependency.kind == CliDependency::Kind::git;
    });

    if (needsGit && ! isCliGitAvailable())
        return makeError (CliErrorCode::toolchainMissing, "git is needed to fetch the framework and the packages", "install git, or set YUP_GIT to its executable");

    // ==== The framework, then the packages
    const auto framework = resolveFramework (root, manifest.value->framework, oldLock, options);
    if (framework.failed())
        return *framework.error;

    CliSyncReport report;
    auto& lock = report.lock;

    lock.generator = "yup " YUP_CLI_VERSION;
    lock.manifestHash = manifestHash;
    lock.project = manifest.value->project;
    lock.app = manifest.value->app;
    lock.plugin = manifest.value->plugin;
    lock.custom = manifest.value->custom;
    lock.framework = framework.value->lock;

    if (framework.value->wasFetched)
        report.fetched.add ("yup");

    for (const auto& dependency : manifest.value->dependencies)
        lock.dependencies.add (dependency.name);

    for (const auto& group : manifest.value->groups)
    {
        CliLockGroup lockGroup { group.name, {} };

        for (const auto& dependency : group.dependencies)
            lockGroup.dependencies.add (dependency.name);

        lock.groups.push_back (std::move (lockGroup));
    }

    const auto& frameworkModules = framework.value->info.modules;
    CliResolverInput resolver;

    for (const auto& dependency : wanted)
    {
        if (frameworkModules.contains (dependency.name))
        {
            if (dependency.kind != CliDependency::Kind::automatic)
                return makeError (CliErrorCode::manifestInvalid, "dependencies." + dependency.name + " is a module of the framework: it takes no version nor source");

            continue;
        }

        if (dependency.kind == CliDependency::Kind::automatic || dependency.kind == CliDependency::Kind::registry)
        {
            resolver.requirements.push_back ({ dependency.name, dependency.range, "the project", dependency.registry });
            continue;
        }

        const auto package = resolvePackage (root, dependency, oldLock, options);
        if (package.failed())
            return *package.error;

        if (package.value->wasFetched)
            report.fetched.add (dependency.name);

        lock.packages.push_back (package.value->lock);
    }

    // ==== The modules of a registry: what the manifest asks for, and what the other packages need that nothing else provides
    for (const auto& package : lock.packages)
        resolver.provided.add (package.name);

    for (const auto& package : lock.packages)
        for (const auto& dependency : package.dependencies)
            if (! resolver.provided.contains (dependency) && ! frameworkModules.contains (dependency))
                resolver.requirements.push_back ({ dependency, "*", package.name + " " + package.version, {} });

    if (! resolver.requirements.empty())
    {
        resolver.frameworkVersion = lock.framework.version;
        resolver.frameworkModules = frameworkModules;
        resolver.registries = manifest.value->registries;
        resolver.isOffline = options.isOffline;

        std::vector<CliResolvedModule> modules;

        for (const auto& package : oldLock.has_value() ? oldLock->packages : std::vector<CliLockPackage>())
        {
            if (package.source != "registry")
                continue;

            modules.push_back ({ package.name, package.version, package.registry, package.git, package.commit, package.subdir, package.treeHash, {} });

            if (! options.updates (package.name))
                resolver.locked[package.name] = package.version;
        }

        // The lock stands while the manifest is the one it was written for: no registry is asked
        const auto isResolved = oldLock.has_value() && oldLock->manifestHash == manifestHash && ! options.updatesAll && options.updated.isEmpty()
                             && std::all_of (resolver.requirements.begin(), resolver.requirements.end(), [&] (const CliRequirement& requirement)
        {
            return resolver.locked.find (requirement.name) != resolver.locked.end();
        });

        if (! isResolved)
        {
            const auto resolved = resolveCliModules (resolver);
            if (resolved.failed())
                return *resolved.error;

            modules = *resolved.value;
        }

        for (const auto& module : modules)
        {
            CliDependency pinned;
            pinned.name = module.name;
            pinned.kind = CliDependency::Kind::git;
            pinned.git = module.git;
            pinned.rev = module.commit;
            pinned.subdir = module.subdir == "." ? String() : module.subdir;

            auto package = resolvePackage (root, pinned, oldLock, options);
            if (package.failed())
                return *package.error;

            if (package.value->lock.treeHash != module.treeHash || package.value->lock.version != module.version)
            {
                return makeError (CliErrorCode::integrity,
                                  module.name + " " + module.version + " is not what its registry says: the sources are the version " + package.value->lock.version
                                      + " with the tree hash " + package.value->lock.treeHash + " and not " + module.treeHash,
                                  "delete .yup/packages/" + module.name + " to fetch it again");
            }

            package.value->lock.source = "registry";
            package.value->lock.registry = module.registry;

            if (package.value->wasFetched)
                report.fetched.add (module.name);

            if (module.yanked.isNotEmpty())
                report.warnings.add (module.name + " " + module.version + " is yanked: " + module.yanked);

            lock.packages.push_back (package.value->lock);
        }
    }

    // ==== A lock that says the same is left alone, whatever the version of yup that wrote it
    if (oldLock.has_value())
        lock.generator = oldLock->generator;

    report.lockChanged = lock.toString() != oldLockText;

    if (report.lockChanged)
    {
        lock.generator = "yup " YUP_CLI_VERSION;

        if (options.isLocked)
            return makeError (CliErrorCode::lockStale, "yup.lock does not pin what the manifest resolves to", "run yup sync without --locked, and commit yup.lock");
    }

    if (options.isDryRun)
        return report;

    const auto wasWritten = (! report.lockChanged || writeText (lockFile, lock.toString()))
                         && writeText (root.getChildFile ("cmake/yup_bootstrap.cmake"), getCliBootstrapText())
                         && writeText (root.getChildFile (".yup/.gitignore"), "*\n");

    if (! wasWritten)
        return makeError (CliErrorCode::internal, "can't write in " + root.getFullPathName());

    return report;
}
