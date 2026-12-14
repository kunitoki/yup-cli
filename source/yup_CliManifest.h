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
    enum class Kind
    {
        automatic, ///< Nothing is said: a module of the framework, or the newest of a registry
        registry,  ///< A version range of a registry module
        git,       ///< A folder of a git repository
        path       ///< A local folder
    };

    yup::String name;
    Kind kind = Kind::automatic;

    yup::String range;
    yup::String registry;

    yup::String git;
    yup::String rev;
    yup::String tag;
    yup::String branch;
    yup::String subdir;

    yup::String path;
};

/** A named set of extra dependencies of a manifest, such as "test". */
struct CliDependencyGroup
{
    yup::String name;
    std::vector<CliDependency> dependencies;
};

//==============================================================================
/** The framework a manifest asks for. */
struct CliFramework
{
    enum class Kind
    {
        version, ///< A range of releases
        git,     ///< A commit, tag or branch of a repository
        path     ///< A local checkout
    };

    Kind kind = Kind::version;

    yup::String range;

    yup::String git;
    yup::String rev;
    yup::String tag;
    yup::String branch;

    yup::String path;
};

//==============================================================================
/** A yup.yaml, read and checked as docs/design/manifest-and-lock.md describes it. */
struct CliManifest
{
    /** Reads a manifest. When it is not valid, the error message has one line for each problem found. */
    static yup::ResultValue<CliManifest> parse (const yup::String& yamlText);

    /** Whether it is the manifest of a module, and not the one of a project. */
    bool isModule() const { return moduleInfo.isObject(); }

    /** The sections as they are written: mappings, or void for the ones the manifest doesn't have. */
    yup::var project;
    yup::var moduleInfo;
    yup::var app;
    yup::var plugin;
    yup::var custom;

    CliFramework framework;
    std::vector<CliDependency> dependencies;
    std::vector<CliDependencyGroup> groups;
    yup::StringPairArray registries = yup::StringPairArray (false);
};
