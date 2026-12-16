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
#include "yup_CliProgress.h"

#include <algorithm>
#include <cstdlib>
#include <exception>

using namespace yup;

namespace
{

bool isEnvironmentSet (const char* name)
{
    return SystemStats::getEnvironmentVariable (name, {}).isNotEmpty();
}

bool applyGitHubEnvironment()
{
    const auto environment = SystemStats::getEnvironmentVariables();

    for (const auto& key : environment.getAllKeys())
    {
        if (! key.startsWith ("YUP_GH_") || key.length() == 7)
            continue;

        const auto value = environment.getValue (key, {});

        if (value.isEmpty())
            continue;

        const auto name = key.substring (4);
#if YUP_WINDOWS
        if (! SystemStats::setEnvironmentVariable (name, value))
#else
        // YUP's POSIX setter currently returns false on success.
        if (SystemStats::setEnvironmentVariable (name, value))
#endif
            return false;
    }

    return true;
}

/** Takes the global options out of the arguments, wherever they are, and applies the ones that act at once. */
std::optional<CliError> takeGlobalOptions (ArgumentList& arguments, CliGlobalOptions& options)
{
    options.json = arguments.removeOptionIfFound ("--json");
    options.quiet = arguments.removeOptionIfFound ("--quiet|-q");
    options.verbose = arguments.removeOptionIfFound ("--verbose|-v");
    options.noInput = arguments.removeOptionIfFound ("--no-input") || isEnvironmentSet ("YUP_NO_INPUT") || isEnvironmentSet ("CI");
    options.offline = arguments.removeOptionIfFound ("--offline") || SystemStats::getEnvironmentVariable ("YUP_OFFLINE", {}) == "1";

    if (isEnvironmentSet ("NO_COLOR"))
        options.color = "never";

    if (arguments.containsOption ("--color"))
    {
        options.color = arguments.removeValueForOption ("--color").value_or (String());

        if (! StringArray { "auto", "always", "never" }.contains (options.color))
            return CliError { CliErrorCode::usage, "--color takes auto, always or never", {}, {} };
    }

    if (arguments.containsOption ("--directory|-C"))
    {
        const auto path = arguments.removeValueForOption ("--directory|-C").value_or (String());
        if (path.isEmpty())
            return CliError { CliErrorCode::usage, "--directory takes a folder", {}, {} };

        const auto directory = File::getCurrentWorkingDirectory().getChildFile (path);
        if (! directory.isDirectory() || ! directory.setAsCurrentWorkingDirectory())
            return CliError { CliErrorCode::usage, "can't run in '" + path + "': it is not a folder", {}, {} };
    }

    return std::nullopt;
}

/** What a command is doing is told to a person at a terminal, and to who asks with --verbose: never to a program. */
CliProgressMode getProgressMode (const CliGlobalOptions& options)
{
    if (options.quiet)
        return CliProgressMode::none;

    if (options.verbose)
        return CliProgressMode::lines;

    return ! options.json && ! options.noInput && isCliTerminal() ? CliProgressMode::animated : CliProgressMode::none;
}

/** Finds the command the first arguments name, trying the longest name first, and takes its name out of them. */
const CliCommand* takeCommand (ArgumentList& arguments)
{
    for (int numWords = jmin (2, arguments.size()); numWords > 0; --numWords)
    {
        StringArray words;
        for (int i = 0; i < numWords; ++i)
            words.add (arguments[i].text);

        if (const auto* command = findCliCommand (words.joinIntoString (" ")))
        {
            arguments.arguments.removeRange (0, numWords);
            return command;
        }
    }

    return nullptr;
}

/** Returns the first option given that the command doesn't take. */
std::optional<String> findUnknownOption (const CliCommand& command, const ArgumentList& arguments)
{
    for (const auto& argument : arguments)
    {
        if (argument.text == "--")
            break;

        if (! argument.isOption())
            continue;

        const auto isKnown = std::any_of (command.options.begin(), command.options.end(), [&] (const CliOption& option)
        {
            return argument == option.names;
        });

        if (! isKnown)
            return argument.text;
    }

    return std::nullopt;
}

CliResult run (ArgumentList arguments, CliGlobalOptions& options, String& commandName)
{
    // What follows "--" is for what the command runs: no option of the tool is looked for in it
    Array<ArgumentList::Argument> passedOn;

    for (int i = 0; i < arguments.size(); ++i)
    {
        if (arguments[i].text != "--")
            continue;

        for (int j = i; j < arguments.size(); ++j)
            passedOn.add (arguments[j]);

        arguments.arguments.removeRange (i, arguments.size() - i);
        break;
    }

    if (auto error = takeGlobalOptions (arguments, options))
        return CliResult::fail (error->code, error->message, error->hint);

    setCliProgressMode (getProgressMode (options));

    const auto wantsHelp = arguments.removeOptionIfFound ("--help|-h");
    const auto wantsVersion = arguments.removeOptionIfFound ("--version|-V");

    const auto* command = wantsVersion ? findCliCommand ("version") : takeCommand (arguments);

    if (command == nullptr && arguments.size() > 0)
    {
        const auto first = arguments[0];

        return CliResult::fail (CliErrorCode::usage,
                                (first.isOption() ? "unknown option '" : "unknown command '") + first.text + "'",
                                "run 'yup help' to list the commands and the options");
    }

    // Asking for the help of a command, or for nothing at all, is the help command
    if (command == nullptr || wantsHelp)
    {
        const auto* help = findCliCommand ("help");
        arguments = ArgumentList (arguments.executableName, command != nullptr && command != help ? StringArray::fromTokens (command->name, " ", {}) : StringArray());
        command = help;
    }

    commandName = command->name;

    if (command->name != String ("help"))
        arguments.arguments.addArray (passedOn);

    if (const auto option = findUnknownOption (*command, arguments))
        return CliResult::fail (CliErrorCode::usage,
                                "unknown option '" + *option + "' for 'yup " + commandName + "'",
                                "run 'yup help " + commandName + "'");

    try
    {
        if (! applyGitHubEnvironment())
            return CliResult::fail (CliErrorCode::internal, "can't apply YUP_GH_* environment overrides");

        return command->run ({ options, arguments });
    }
    catch (const std::exception& exception)
    {
        return CliResult::fail (CliErrorCode::internal, exception.what());
    }
}

} // namespace

//==============================================================================

int main (int argc, char** argv)
{
    CliGlobalOptions options;
    String commandName;

    const auto result = run (ArgumentList (argc, argv), options, commandName);

    return printCliResult (result, commandName, options.json);
}
