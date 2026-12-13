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

using namespace yup;

namespace
{

String getUsage (const CliCommand& command)
{
    auto usage = "yup " + String (command.name);

    if (*command.arguments != 0)
        usage << " " << command.arguments;

    return usage;
}

String getUsage (const CliOption& option)
{
    auto usage = String (option.names).replace ("|", ", ");

    if (*option.value != 0)
        usage << " " << option.value;

    return usage;
}

/** Lists rows of a name and what it does, with the names padded to one width. */
template <typename Rows>
String listRows (const String& title, const Rows& rows)
{
    int width = 0;
    for (const auto& row : rows)
        width = jmax (width, getUsage (row).length());

    String text;
    text << "\n\n"
         << title << ":";

    for (const auto& row : rows)
        text << "\n  " << getUsage (row).paddedRight (' ', width + 2) << row.summary;

    return text;
}

//==============================================================================

var describeOptions (const std::vector<CliOption>& options)
{
    Array<var> result;

    for (const auto& option : options)
    {
        Array<var> names;
        for (const auto& name : StringArray::fromTokens (option.names, "|", {}))
            names.add (name);

        result.add (makeCliObject ({ { "names", names },
                                     { "value", option.value },
                                     { "summary", option.summary } }));
    }

    return result;
}

var describeCommand (const CliCommand& command)
{
    return makeCliObject ({ { "name", command.name },
                            { "usage", getUsage (command) },
                            { "summary", command.summary },
                            { "options", describeOptions (command.options) } });
}

var describeExitCodes()
{
    Array<var> result;

    for (const auto& exitCode : getCliExitCodes())
        result.add (makeCliObject ({ { "code", exitCode.code },
                                     { "name", exitCode.name },
                                     { "summary", exitCode.summary } }));

    return result;
}

//==============================================================================

CliResult runHelp (const CliContext& context)
{
    StringArray words;
    for (const auto& argument : context.arguments)
        words.add (argument.text);

    const auto name = words.joinIntoString (" ");
    const auto* command = findCliCommand (name);

    if (command == nullptr && name.isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "unknown command '" + name + "'", "run 'yup help' to list the commands");

    Array<var> commands;
    String text;

    if (command != nullptr)
    {
        commands.add (describeCommand (*command));

        text << "Usage: " << getUsage (*command) << "\n\n"
             << command->summary;

        if (! command->options.empty())
            text << listRows ("Options", command->options);
    }
    else
    {
        for (const auto& each : getCliCommands())
            commands.add (describeCommand (each));

        text << "yup " YUP_CLI_VERSION " - creates and manages YUP projects\n\n"
             << "Usage: yup [options] <command> [arguments]"
             << listRows ("Commands", getCliCommands());
    }

    text << listRows ("Global options", getCliGlobalOptions());

    if (command == nullptr)
        text << "\n\nRun 'yup help <command>' for the options of a command.";

    return CliResult::ok (makeCliObject ({ { "name", "yup" },
                                           { "version", YUP_CLI_VERSION },
                                           { "commands", commands },
                                           { "globalOptions", describeOptions (getCliGlobalOptions()) },
                                           { "exitCodes", describeExitCodes() } }),
                          text);
}

} // namespace

//==============================================================================

CliCommand makeCliHelpCommand()
{
    return { "help", "[<command>]", "Shows the usage of the tool, or of one command", {}, runHelp };
}
