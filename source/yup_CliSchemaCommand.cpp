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

#include "yup_CliCommand.h"

#include "yup_CliSchemaData.h"

using namespace yup;

namespace
{

String getText (const YupCliSchemaData& schema)
{
    return String::fromUTF8 (reinterpret_cast<const char*> (schema.text));
}

CliResult runSchema (const CliContext& context)
{
    if (context.arguments.size() > 1)
        return CliResult::fail (CliErrorCode::usage, "yup schema takes the name of one schema", "run 'yup schema' to list them");

    if (context.arguments.size() == 0)
    {
        Array<var> schemas;
        StringArray lines;

        for (const auto& schema : yupCliSchemas)
        {
            const auto document = JSON::parse (getText (schema));

            schemas.add (makeCliObject ({ { "name", schema.name }, { "title", document["title"] } }));

            lines.add (String (schema.name).paddedRight (' ', 18) + document["title"].toString());
        }

        return CliResult::ok (makeCliObject ({ { "schemas", schemas } }), lines.joinIntoString ("\n"));
    }

    const auto name = context.arguments[0].text;

    for (const auto& schema : yupCliSchemas)
    {
        if (name != schema.name)
            continue;

        const auto text = getText (schema);

        return CliResult::ok (makeCliObject ({ { "name", name }, { "schema", JSON::parse (text) } }), text.trimEnd());
    }

    return CliResult::fail (CliErrorCode::notFound, "there is no schema named '" + name + "'", "the schemas are " + getCliSchemaNames().joinIntoString (", "));
}

} // namespace

//==============================================================================

StringArray getCliSchemaNames()
{
    StringArray names;

    for (const auto& schema : yupCliSchemas)
        names.add (schema.name);

    return names;
}

CliCommand makeCliSchemaCommand()
{
    return { "schema", "[<name>]", "Prints the JSON Schema of a format of the tool, or lists them", {}, runSchema };
}
