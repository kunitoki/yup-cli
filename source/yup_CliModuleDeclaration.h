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

//==============================================================================
/** The BEGIN_YUP_MODULE_DECLARATION block of the master header of a module.

    It is read as the build system of YUP reads it: one "key: value" per line, and a line
    without a key continuing the value before it as one more item of a list.
*/
struct CliModuleDeclaration
{
    /** Reads the declaration in the text of a master header, or tells why it can't. */
    static yup::ResultValue<CliModuleDeclaration> parse (const yup::String& headerText);

    /** The value of a key, or an empty string. Keys are case sensitive. */
    yup::String get (const yup::String& key) const { return values[key]; }

    /** The value of a key as the list it is, separated by spaces or commas. */
    yup::StringArray getList (const yup::String& key) const;

    /** The modules it needs on at least one platform: `dependencies` and every `<platform>Deps`. */
    yup::StringArray getDependencies() const;

    yup::StringPairArray values = yup::StringPairArray (false);
};
