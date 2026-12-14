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

//==============================================================================
/** The folder of the caches and the configuration of the tool: YUP_HOME, or .yup in the home of the user. */
yup::File getCliHomeFolder();

/** The index of the registry used when a manifest names no other: YUP_REGISTRY, or the YUP marketplace. */
yup::String getCliDefaultRegistry();

/** Downloads what is at an address into a file, following redirections. */
yup::Result downloadCliFile (const yup::String& address, const yup::File& destination);

//==============================================================================
/** The index of a registry, as docs/design/registry-and-index.md describes it.

    Its location is a folder, or the base URL of files read over HTTP. What is read over HTTP is kept in
    the cache of the tool with its ETag, so that it is not downloaded twice and is there offline.
*/
class CliIndex
{
public:
    CliIndex (yup::String indexLocation, bool isOffline);

    /** Reads a document, such as "modules.json" or "modules/acme_knobs.json". It is void when the index has no such document. */
    CliOutcome<yup::var> read (const yup::String& path);

    /** Where the index is. */
    const yup::String& getLocation() const { return location; }

private:
    CliOutcome<yup::String> readText (const yup::String& path) const;
    CliOutcome<yup::String> download (const yup::String& path) const;

    yup::String location;
    bool offline = false;
    bool wasChecked = false;
    std::map<yup::String, yup::var> documents;
};
