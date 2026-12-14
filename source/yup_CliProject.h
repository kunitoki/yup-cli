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

#pragma once

#include "yup_CliLock.h"
#include "yup_CliManifest.h"
#include "yup_CliResult.h"

#include <optional>

//==============================================================================
/** The repository the releases of the framework come from: YUP_REPOSITORY, or the one of YUP. */
yup::String getCliFrameworkRepository();

/** The text of cmake/yup_bootstrap.cmake, the file a project builds its lock with. */
yup::String getCliBootstrapText();

//==============================================================================
/** The folder of the yup.yaml that governs a folder: the folder itself, or the nearest of its parents. */
std::optional<yup::File> findCliProjectRoot (const yup::File& folder);

/** The project the working folder is in, or the failure telling there is none. */
CliOutcome<yup::File> findCliProjectRoot();

/** Reads and checks the manifest of a project. */
CliOutcome<CliManifest> readCliProjectManifest (const yup::File& root);

/** Reads the lock of a project, failing when it has none: `yup sync` writes it. */
CliOutcome<CliLock> readCliProjectLock (const yup::File& root);

/** Whether the lock of a project was written for its manifest as it is now. */
bool isCliProjectLockCurrent (const yup::File& root, const CliLock& lock);

//==============================================================================
/** What a checkout of the framework holds. */
struct CliFrameworkInfo
{
    /** The kind of framework specification: version-based, git-based or path-based. */
    yup::String version;

    /** The modules it provides: its own and the third-party ones it bundles. */
    yup::StringArray modules;
};

/** Reads a checkout of the framework, failing when the folder is not one. */
yup::ResultValue<CliFrameworkInfo> readCliFrameworkInfo (const yup::File& folder);

/** A release of the framework: a tag v<version> of its repository. */
struct CliFrameworkRelease
{
    /** The version, the tag that names it and the commit the tag points to. */
    yup::String version, tag, commit;

    /** The modules it provides: its own and the third-party ones it bundles. */
    yup::StringArray modules;
};

/** Lists the releases of a repository of the framework, newest first, with the modules of each.

    Pre-releases are left out. Only the folders of each release are fetched, not its files.
*/
yup::ResultValue<std::vector<CliFrameworkRelease>> listCliFrameworkReleases (const yup::String& repository);

//==============================================================================
/** How a project is synchronised. */
struct CliSyncOptions
{
    /** Fails instead of changing the lock. */
    bool isLocked = false;

    /** Never uses the network. */
    bool isOffline = false;

    /** Leaves yup.lock and the bootstrap as they are. What is missing is still fetched into .yup, which is a cache. */
    bool isDryRun = false;

    /** Looks up everything again, instead of keeping the releases and the commits the lock pins. */
    bool updatesAll = false;

    /** Looks up these again: "yup" for the framework, and the names of dependencies. */
    yup::StringArray updated;

    /** Whether what the lock pins for a name is looked up again. */
    bool updates (const yup::String& name) const { return updatesAll || updated.contains (name); }
};

/** What synchronising a project did. */
struct CliSyncReport
{
    /** The lock of the project after synchronisation. */
    CliLock lock;

    /** Whether the lock changed during synchronisation. */
    bool lockChanged = false;

    /** What was fetched into .yup: "yup" for the framework, and the names of packages. */
    yup::StringArray fetched;

    /** What is worth telling: a version the lock pins that its registry has yanked. */
    yup::StringArray warnings;
};

/** Adds the warnings of a synchronisation to the result of the command that ran it. */
CliResult withCliSyncWarnings (CliResult result, const CliSyncReport& report);

/** Makes yup.lock, .yup and cmake/yup_bootstrap.cmake match the manifest of a project.

    A dependency is a module of the framework, a folder, a git repository or a module of a registry. The
    versions of registry modules are the ones of the lock while the manifest is the one it was written for.
*/
CliOutcome<CliSyncReport> syncCliProject (const yup::File& root, const CliSyncOptions& options);
