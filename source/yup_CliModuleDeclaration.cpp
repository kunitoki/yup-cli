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

#include "yup_CliModuleDeclaration.h"

using namespace yup;

namespace
{

bool isKey (const String& text)
{
    return text.isNotEmpty()
        && text.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
        && ! CharacterFunctions::isDigit (text[0]);
}

} // namespace

//==============================================================================

ResultValue<CliModuleDeclaration> CliModuleDeclaration::parse (const String& headerText)
{
    CliModuleDeclaration declaration;
    String lastKey;

    auto isInside = false;
    auto wasFound = false;

    for (const auto& line : StringArray::fromLines (headerText))
    {
        if (line.contains ("BEGIN_YUP_MODULE_DECLARATION"))
        {
            if (wasFound)
                return makeResultValueFail ("there is more than one BEGIN_YUP_MODULE_DECLARATION");

            isInside = true;
            wasFound = true;
            continue;
        }

        if (! isInside)
            continue;

        if (line.contains ("END_YUP_MODULE_DECLARATION"))
        {
            isInside = false;
            continue;
        }

        const auto text = line.trim();
        if (text.isEmpty())
            continue;

        // A key is followed by a colon, then by a space or by nothing: "website: https://..." has one key
        const auto key = text.upToFirstOccurrenceOf (":", false, false);
        const auto value = text.substring (key.length() + 1);

        if (text.containsChar (':') && isKey (key) && (value.isEmpty() || value.startsWith (" ") || value.startsWith ("\t")))
        {
            lastKey = key;
            declaration.values.set (key, value.trim());
        }
        else if (lastKey.isNotEmpty())
        {
            declaration.values.set (lastKey, declaration.values[lastKey] + ", " + text);
        }
        else
        {
            return makeResultValueFail ("the declaration starts with '" + text + "', which is not a 'key: value'");
        }
    }

    if (! wasFound)
        return makeResultValueFail ("there is no BEGIN_YUP_MODULE_DECLARATION");

    if (isInside)
        return makeResultValueFail ("there is no END_YUP_MODULE_DECLARATION");

    return makeResultValueOk (std::move (declaration));
}

StringArray CliModuleDeclaration::getList (const String& key) const
{
    auto items = StringArray::fromTokens (values[key], ", \t", {});
    items.removeEmptyStrings();
    return items;
}

StringArray CliModuleDeclaration::getDependencies() const
{
    StringArray dependencies;

    for (const auto& key : values.getAllKeys())
    {
        const auto isPlatformList = key.endsWith ("Deps") && key != "optionalDeps" && key != "testDeps";

        if (key == "dependencies" || isPlatformList)
            for (const auto& dependency : getList (key))
                dependencies.addIfNotAlreadyThere (dependency);
    }

    return dependencies;
}
