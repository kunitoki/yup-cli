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
// The readers of the fields of the YAML files of the tool: manifests, registry entries. Each adds
// a line to the problems for what it refuses, starting with where it is in the file.

/** Whether a value is a number. */
bool isNumber (const yup::var& value);

/** Whether a value is a string, a boolean or a number. */
bool isScalar (const yup::var& value);

/** The properties of a mapping, or nullptr after telling that the value is not one. */
const yup::NamedValueSet* getMapping (const yup::var& value, const yup::String& where, yup::StringArray& problems);

/** Tells the keys of a mapping that are not known ones. */
void checkKeys (const yup::NamedValueSet& mapping, const yup::StringArray& knownKeys, const yup::String& where, yup::StringArray& problems);

/** The string of a key, or an empty one when it is not there or is not a string. */
yup::String readString (const yup::NamedValueSet& mapping, const char* key, const yup::String& where, yup::StringArray& problems, bool isRequired = false);

/** The list of strings of a key, or an empty one when it is not there or is not one. */
yup::StringArray readList (const yup::NamedValueSet& mapping, const char* key, const yup::String& where, yup::StringArray& problems);

/** A version range, or an empty string when the value is not one. */
yup::String readRange (const yup::var& value, const yup::String& where, yup::StringArray& problems);

/** Tells the items that are not among the choices, and the ones that are there twice. */
void checkChoices (const yup::StringArray& items, const yup::StringArray& choices, const yup::String& where, yup::StringArray& problems);
