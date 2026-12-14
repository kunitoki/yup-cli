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

    yup::String version;
    yup::String git;
    yup::String commit;
    yup::String path;
};

/** A module a lock pins, which is not part of the framework. */
struct CliLockPackage
{
    yup::String name;
    yup::String vendor;
    yup::String version;

    /** "registry", "git" or "path". */
    yup::String source;

    yup::String registry;
    yup::String git;
    yup::String commit;
    yup::String subdir;
    yup::String treeHash;
    yup::String cmake;
    yup::String path;

    yup::StringArray dependencies;
};

/** The direct dependencies of a group of a lock. */
struct CliLockGroup
{
    yup::String name;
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

    yup::String generator;
    yup::String manifestHash;

    /** The sections copied from the manifest: objects, or void for the ones it doesn't have. */
    yup::var project;
    yup::var app;
    yup::var plugin;
    yup::var custom;

    CliLockFramework framework;
    yup::StringArray dependencies;
    std::vector<CliLockGroup> groups;
    std::vector<CliLockPackage> packages;
};
