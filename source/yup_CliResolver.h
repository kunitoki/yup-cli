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

#include "yup_CliResult.h"

#include <map>
#include <vector>

//==============================================================================
/** A module something needs from a registry. */
struct CliRequirement
{
    /** The module, and the range of its versions that is accepted: "*" for any. */
    yup::String name, range;

    /** Who needs it, for messages: "the project" or a module with its version. */
    yup::String requirer;

    /** The name of the registry to take it from: empty for the default one. */
    yup::String registry;
};

/** A version of a registry module chosen for a project. */
struct CliResolvedModule
{
    /** The module, its version and the name of the registry it comes from. */
    yup::String name, version, registry;

    /** Where its sources are, and their tree hash. */
    yup::String git, commit, subdir, treeHash;

    /** Why the version is yanked, when it is: it is only chosen when a lock already pins it. */
    yup::String yanked;
};

/** What the resolver works with. */
struct CliResolverInput
{
    /** What the project and its packages that are not of a registry need. */
    std::vector<CliRequirement> requirements;

    /** The version of the framework of the project, and the modules it provides. */
    yup::String frameworkVersion;
    yup::StringArray frameworkModules;

    /** The modules the project takes from a folder or a repository: they are not looked up. */
    yup::StringArray provided;

    /** The versions to keep when they are still accepted: the ones of the lock, without what is being updated. */
    std::map<yup::String, yup::String> locked;

    /** The indexes of the registries by name. "default" is the YUP marketplace unless it is there. */
    yup::StringPairArray registries = yup::StringPairArray (false);

    /** Whether the indexes are read from the cache only. */
    bool isOffline = false;
};

/** Chooses one version of every registry module a project needs, directly or not.

    A build has one version of a module, so each module gets the newest version that everything needing it
    accepts and that supports the framework of the project, going back to older versions when the newest
    ones can't be combined. A failure names the ranges that can't be satisfied together and who asks for them.
*/
CliOutcome<std::vector<CliResolvedModule>> resolveCliModules (const CliResolverInput& input);
