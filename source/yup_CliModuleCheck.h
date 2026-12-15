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
#include "yup_CliModuleDeclaration.h"

//==============================================================================
/** What checking the folder of a module found. */
struct CliModuleReport
{
    /** The name of the folder, which is the name of the module. */
    yup::String name;

    /** The declaration of the master header. */
    CliModuleDeclaration declaration;

    /** The manifest of the module, when it has a valid one. */
    CliManifest manifest;

    /** The tree hash of the folder, when it has one. */
    yup::String treeHash;

    /** What keeps the module from being published: empty when it is ready. */
    yup::StringArray problems;
};

/** Whether a text is a vendor id: two to 32 lowercase letters and digits, starting with a letter. */
bool isCliVendorId (const yup::String& text);

/** Whether a text is a module name: a vendor id, alone or with words of lowercase letters and digits after underscores, 64 characters at most. */
bool isCliModuleName (const yup::String& text);

/** Whether a text is an SPDX license expression made of the open source licenses in common use, such as "MIT" or
    "Apache-2.0 OR MIT". "LicenseRef-<name>" stands for a license SPDX does not list.
*/
bool isCliSpdxExpression (const yup::String& text);

/** Checks that a folder is a module ready to be published: layout, declaration, manifest, license, files and CMake file. */
CliModuleReport checkCliModule (const yup::File& folder);
