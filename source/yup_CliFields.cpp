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

#include "yup_CliFields.h"
#include "yup_CliVersion.h"

#include <algorithm>

using namespace yup;

bool isNumber (const var& value)
{
    return value.isInt() || value.isInt64() || value.isDouble();
}

bool isScalar (const var& value)
{
    return value.isString() || value.isBool() || isNumber (value);
}

/** The properties of a mapping, or nullptr after telling that the value is not one. */
const NamedValueSet* getMapping (const var& value, const String& where, StringArray& problems)
{
    if (auto* object = value.getDynamicObject())
        return &object->getProperties();

    problems.add (where + " must be a mapping");
    return nullptr;
}

void checkKeys (const NamedValueSet& mapping, const StringArray& knownKeys, const String& where, StringArray& problems)
{
    for (const auto& property : mapping)
        if (! knownKeys.contains (property.name.toString()))
            problems.add ((where.isEmpty() ? String() : where + ".") + property.name.toString() + " is not a known key");
}

String readString (const NamedValueSet& mapping, const char* key, const String& where, StringArray& problems, bool isRequired)
{
    const auto* value = mapping.getVarPointer (key);

    if (value == nullptr || value->isVoid())
    {
        if (isRequired)
            problems.add (where + "." + key + " is missing");

        return {};
    }

    if (! value->isString())
    {
        problems.add (where + "." + key + (isScalar (*value) ? " must be a string: write it between quotes" : " must be a string"));
        return {};
    }

    return value->toString();
}

StringArray readList (const NamedValueSet& mapping, const char* key, const String& where, StringArray& problems)
{
    StringArray items;
    const auto* value = mapping.getVarPointer (key);

    if (value == nullptr || value->isVoid())
        return items;

    const auto* array = value->getArray();
    const auto isListOfStrings = array != nullptr && std::all_of (array->begin(), array->end(), [] (const var& item)
    {
        return item.isString();
    });

    if (! isListOfStrings)
    {
        problems.add (where + "." + key + " must be a list of strings");
        return items;
    }

    for (const auto& item : *array)
        items.add (item.toString());

    return items;
}

String readRange (const var& value, const String& where, StringArray& problems)
{
    if (isNumber (value))
    {
        problems.add (where + " is a number: write the range as a string, such as \"0.4\" or ^0.4");
        return {};
    }

    if (! value.isString())
    {
        problems.add (where + " must be a version range");
        return {};
    }

    const auto range = value.toString();

    if (! CliVersionRange::parse (range).has_value())
    {
        problems.add (where + ": '" + range + "' is not a version range");
        return {};
    }

    return range;
}

void checkChoices (const StringArray& items, const StringArray& choices, const String& where, StringArray& problems)
{
    StringArray seen;

    for (const auto& item : items)
    {
        if (! choices.contains (item))
            problems.add (where + ": '" + item + "' is not one of " + choices.joinIntoString (", "));

        if (! seen.addIfNotAlreadyThere (item))
            problems.add (where + " has '" + item + "' twice");
    }
}
