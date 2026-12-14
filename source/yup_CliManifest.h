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
/** A dependency of a manifest: a module and where it comes from. */
struct CliDependency
{
    /** The kind of dependency. */
    enum class Kind
    {
        automatic, ///< Nothing is said: a module of the framework, or the newest of a registry
        registry,  ///< A version range of a registry module
        git,       ///< A folder of a git repository
        path       ///< A local folder
    };

    /** The name of the dependency. */
    yup::String name;
    /** The kind of dependency. */
    Kind kind = Kind::automatic;

    /** The version range, for registry dependencies. */
    yup::String range;
    /** The registry name, for registry dependencies. */
    yup::String registry;

    /** The URL of the git repository, for git dependencies. */
    yup::String git;
    /** The commit, for git dependencies. */
    yup::String rev;
    /** The tag, for git dependencies. */
    yup::String tag;
    /** The branch, for git dependencies. */
    yup::String branch;
    /** The subdirectory within the repository, for git dependencies. */
    yup::String subdir;

    /** The local path, for path dependencies. */
    yup::String path;
};

/** A named set of extra dependencies of a manifest, such as "test". */
struct CliDependencyGroup
{
    /** The name of the dependency group. */
    yup::String name;
    /** The dependencies of the group. */
    std::vector<CliDependency> dependencies;
};

//==============================================================================
/** The framework a manifest asks for. */
struct CliFramework
{
    /** The kind of framework specification. */
    enum class Kind
    {
        version, ///< A range of releases
        git,     ///< A commit, tag or branch of a repository
        path     ///< A local checkout
    };

    /** The kind of framework specification. */
    Kind kind = Kind::version;

    /** The version range, for version-based framework specifications. */
    yup::String range;

    /** The URL of the git repository, for git-based framework specifications. */
    yup::String git;
    /** The commit, for git-based framework specifications. */
    yup::String rev;
    /** The tag, for git-based framework specifications. */
    yup::String tag;
    /** The branch, for git-based framework specifications. */
    yup::String branch;

    /** The local path, for path-based framework specifications. */
    yup::String path;
};

//==============================================================================
/** A yup.yaml, read and checked as docs/design/manifest-and-lock.md describes it. */
struct CliManifest
{
    /** Reads a manifest. When it is not valid, the error message has one line for each problem found. */
    static yup::ResultValue<CliManifest> parse (const yup::String& yamlText);

    /** Reads a mapping of dependencies as a manifest writes it, adding what it refuses to the problems. */
    static std::vector<CliDependency> parseDependencies (const yup::var& value, const yup::String& where, yup::StringArray& problems);

    /** Whether it is the manifest of a module, and not the one of a project. */
    bool isModule() const { return moduleInfo.isObject(); }

    /** The sections as they are written: mappings, or void for the ones the manifest doesn't have. */
    yup::var project;
    /** The module information section of the manifest. */
    yup::var moduleInfo;
    /** The app section of the manifest. */
    yup::var app;
    /** The plugin section of the manifest. */
    yup::var plugin;
    /** The custom section of the manifest. */
    yup::var custom;

    /** The framework specification of the manifest. */
    CliFramework framework;
    /** The dependencies of the manifest. */
    std::vector<CliDependency> dependencies;
    /** The dependency groups of the manifest. */
    std::vector<CliDependencyGroup> groups;
    /** The registries of the manifest. */
    yup::StringPairArray registries = yup::StringPairArray (false);
};
