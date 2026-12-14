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

#include <yup_core/yup_core.h>

#include <vector>

//==============================================================================
/** The framework a lock pins. */
struct CliLockFramework
{
    /** "git" or "path". */
    yup::String source;
    /** The version of the framework. */
    yup::String version;
    /** The URL of the git repository. */
    yup::String git;
    /** The branch or tag the commit was found at, such as "refs/heads/main": empty for a release or a commit. */
    yup::String reference;
    /** The commit hash of the framework. */
    yup::String commit;
    /** The path to the framework, if it is a local checkout. */
    yup::String path;
};

/** A module a lock pins, which is not part of the framework. */
struct CliLockPackage
{
    /** The name of the package. */
    yup::String name;
    /** The vendor of the package. */
    yup::String vendor;
    /** The version of the package. */
    yup::String version;
    /** "registry", "git" or "path". */
    yup::String source;
    /** The source of the package: "registry", "git" or "path". */
    yup::String registry;
    /** The git URL of the package, if the source is "git". */
    yup::String git;
    /** The branch or tag the commit was found at, such as "refs/heads/main": empty for a commit. */
    yup::String reference;
    /** The commit hash of the package, if the source is "git". */
    yup::String commit;
    /** The subdirectory within the repository, if applicable. */
    yup::String subdir;
    /** The tree hash of the package, if applicable. */
    yup::String treeHash;
    /** The CMake configuration of the package, if applicable. */
    yup::String cmake;
    /** The local path of the package, if the source is "path". */
    yup::String path;
    /** The dependencies of the package. */
    yup::StringArray dependencies;
};

/** The direct dependencies of a group of a lock. */
struct CliLockGroup
{   
    /** The name of the group. */
    yup::String name;
    /** The direct dependencies of the group. */
    yup::StringArray dependencies;
};

//==============================================================================
/** A yup.lock, as docs/design/manifest-and-lock.md describes it. */
struct CliLock
{
    /** Reads a lock. When it is not valid, the error message has one line for each problem found. */
    static yup::ResultValue<CliLock> parse (const yup::String& jsonText);

    /** The text of the file: the same lock always gives the same bytes, with packages sorted by name. */
    yup::String toString() const;

    /** The generator used to create the lock. */
    yup::String generator;
    /** The hash of the manifest used to create the lock. */
    yup::String manifestHash;

    /** The sections copied from the manifest: objects, or void for the ones it doesn't have. */
    yup::var project;
    /** The app section copied from the manifest, or void if it doesn't exist. */
    yup::var app;
    /** The plugin section copied from the manifest, or void if it doesn't exist. */
    yup::var plugin;
    /** The custom section copied from the manifest, or void if it doesn't exist. */
    yup::var custom;

    /** The framework of the lock. */
    CliLockFramework framework;
    /** The direct dependencies of the lock. */
    yup::StringArray dependencies;
    /** The groups of the lock. */
    std::vector<CliLockGroup> groups;
    /** The packages of the lock. */
    std::vector<CliLockPackage> packages;
};
