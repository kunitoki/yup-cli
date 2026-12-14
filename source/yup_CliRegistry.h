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

#include "yup_CliManifest.h"

#include <vector>

//==============================================================================
/** Who owns a name prefix of a registry: registry/vendors/<id>.yaml. */
struct CliRegistryVendor
{
    /** The id, which starts the name of every module of the vendor. */
    yup::String id;

    /** The name shown for the vendor. */
    yup::String name;

    /** The website of the vendor. */
    yup::String url;

    /** The GitHub logins that can publish every module of the vendor. */
    yup::StringArray owners;
};

/** A published version of a module: registry/modules/<name>/versions/<version>.yaml. */
struct CliRegistryVersion
{
    /** The version, which is the name of the file. */
    yup::String version;

    /** Whether the sources are in hosted/<name> of the registry, and not in a repository of the author. */
    bool isHosted = false;

    /** The repository, the commit and the folder of the module, for sources that are not hosted. */
    yup::String git, commit, subdir;

    /** The tree hash of the module folder. */
    yup::String treeHash;

    /** The SPDX expression of the license. */
    yup::String license;

    /** The range of framework releases supported. */
    yup::String frameworkRange;

    /** The modules needed: of the framework, or of the registry with a range. */
    std::vector<CliDependency> dependencies;

    /** The platforms supported. */
    yup::StringArray platforms;

    /** The CMake file of the module and the folder that uses it, when it has them. */
    yup::String cmake, example;

    /** Why the version is yanked, when it is. */
    yup::String yanked;
};

/** A module of a registry: registry/modules/<name>/module.yaml and its versions. */
struct CliRegistryModule
{
    /** The greatest version that is neither yanked nor a pre-release, or nullptr. */
    const CliRegistryVersion* findLatest() const;

    /** A version, or nullptr. */
    const CliRegistryVersion* findVersion (const yup::String& version) const;

    /** The name, which is the name of the folder, and the vendor id it starts with. */
    yup::String name, vendor;

    /** How the module is presented. */
    yup::String summary, homepage, repository, documentation, deprecated;

    /** The categories, the keywords and the GitHub logins that can publish versions besides the owners of the vendor. */
    yup::StringArray categories, keywords, maintainers;

    /** The images, as paths in the folder of the module. */
    yup::String icon, cover;

    /** The screenshots, as paths in the folder of the module. */
    yup::StringArray screenshots;

    /** Whether the folder has a README.md. */
    bool hasReadme = false;

    /** The versions, newest first. */
    std::vector<CliRegistryVersion> versions;
};

//==============================================================================
/** A registry of modules, as docs/design/registry-and-index.md describes it. */
struct CliRegistry
{
    /** Reads the registry of a folder and checks everything that can be told from its files alone. */
    static CliRegistry read (const yup::File& root);

    /** Reads a version file, adding what it refuses to the problems. */
    static CliRegistryVersion parseVersion (const yup::String& yamlText, yup::StringArray& problems);

    /** The vendor with an id, or nullptr. */
    const CliRegistryVendor* findVendor (const yup::String& id) const;

    /** The module with a name, or nullptr. */
    const CliRegistryModule* findModule (const yup::String& name) const;

    /** The folder holding registry/ and hosted/. */
    yup::File root;

    /** The vendors, sorted by id. */
    std::vector<CliRegistryVendor> vendors;

    /** The modules, sorted by name. */
    std::vector<CliRegistryModule> modules;

    /** What is wrong, one line each, starting with the file it is in. */
    yup::StringArray problems;
};
