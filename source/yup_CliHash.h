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

#include <string>
#include <vector>

//==============================================================================
/** A file of a module folder, as its tree hash sees it. */
struct CliTreeFile
{
    /** The path relative to the folder, in UTF-8 with forward slashes. */
    std::string path;
    /** The file within the tree, as its tree hash sees it. */
    yup::File file;
};

/** Lists the files a tree hash covers, sorted by the bytes of their paths.

    Fails when the folder has a symbolic link: docs/design/manifest-and-lock.md tells what is skipped.
*/
yup::ResultValue<std::vector<CliTreeFile>> listCliTreeFiles (const yup::File& folder);

/** The tree hash of a module folder: "sha256-" and 64 hex digits. */
yup::ResultValue<yup::String> getCliTreeHash (const yup::File& folder);

/** The hash of the bytes of a manifest, whatever its line endings: "sha256-" and 64 hex digits. */
yup::String getCliManifestHash (const yup::MemoryBlock& manifestBytes);
