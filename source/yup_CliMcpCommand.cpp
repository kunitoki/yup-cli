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

#include <yup_ai/yup_ai.h>

using namespace yup;

namespace
{

/** How much of what a command printed besides its result is given back, from its end. */
constexpr int maxLogLength = 32 * 1024;

/** The commands that are not tools: the ones about the tool itself that a client has no use for, or can't use while it is served. */
bool isServed (const CliCommand& command)
{
    return ! StringArray { "mcp", "help", "completions", "self update" }.contains (command.name);
}

bool changesNothing (const CliCommand& command)
{
    return StringArray { "list", "tree", "why", "outdated", "metadata", "get", "search", "info", "doctor", "module check", "registry validate", "schema", "cache dir", "version" }.contains (command.name);
}

/** The option as a command line takes it: its first name that is a word. */
String getOptionName (const CliOption& option)
{
    const auto names = StringArray::fromTokens (option.names, "|", {});

    for (const auto& name : names)
        if (name.startsWith ("--"))
            return name;

    return names[0];
}

var makeProperty (const char* type, const String& description)
{
    return makeCliObject ({ { "type", type }, { "description", description } });
}

var makeListProperty (const String& description)
{
    return makeCliObject ({ { "type", "array" },
                            { "items", makeCliObject ({ { "type", "string" } }) },
                            { "description", description } });
}

/** What a tool takes: the options of the command by their names, what follows its name, and where to run. */
var makeInputSchema (const CliCommand& command)
{
    DynamicObject::Ptr properties = new DynamicObject();

    const auto usage = String (command.arguments);
    const auto positional = usage.upToFirstOccurrenceOf ("[--", false, false).trim();
    const auto passedOn = usage.fromFirstOccurrenceOf ("[--", false, false).upToLastOccurrenceOf ("]", false, false).trim();

    if (positional.isNotEmpty())
        properties->setProperty ("arguments", makeListProperty ("What follows the name of the command: " + positional));

    if (passedOn.isNotEmpty())
        properties->setProperty ("passedOn", makeListProperty ("What follows --: " + passedOn));

    for (const auto& option : command.options)
    {
        const auto takesValue = *option.value != 0;

        properties->setProperty (getOptionName (option).substring (2),
                                 makeProperty (takesValue ? "string" : "boolean", String (option.summary) + (takesValue ? " (" + String (option.value) + ")" : String())));
    }

    properties->setProperty ("directory", makeProperty ("string", "The folder to run in, such as the one of the project: the one the server was started in otherwise"));
    properties->setProperty ("offline", makeProperty ("boolean", "Never use the network"));

    return makeCliObject ({ { "type", "object" }, { "properties", var (properties.get()) } });
}

void addAll (StringArray& line, const var& values)
{
    if (const auto* array = values.getArray())
        for (const auto& value : *array)
            line.add (value.toString());
}

/** Runs a command as another process of the tool, so that calls don't share a working folder nor an output, and gives its JSON document.

    What it printed besides, such as the output of CMake and of the compiler, follows as text.
*/
MCPToolResult callCommand (const CliCommand& command, const var& arguments)
{
    StringArray line;
    line.add (File::getSpecialLocation (File::currentExecutableFile).getFullPathName());
    line.add ("--json");
    line.add ("--no-input");

    if (const auto directory = arguments["directory"].toString(); directory.isNotEmpty())
    {
        line.add ("--directory");
        line.add (directory);
    }

    if (arguments["offline"])
        line.add ("--offline");

    line.addArray (StringArray::fromTokens (command.name, " ", {}));

    for (const auto& option : command.options)
    {
        const auto name = getOptionName (option);
        const auto value = arguments[Identifier (name.substring (2))];

        if (value.isVoid())
            continue;

        if (*option.value == 0)
        {
            if (value)
                line.add (name);

            continue;
        }

        line.add (name);
        line.add (value.toString());
    }

    addAll (line, arguments["arguments"]);

    if (const auto* passedOn = arguments["passedOn"].getArray(); passedOn != nullptr && ! passedOn->isEmpty())
    {
        line.add ("--");
        addAll (line, arguments["passedOn"]);
    }

    ChildProcess process;

    if (! process.start (line, ChildProcess::wantStdOut | ChildProcess::wantStdErr))
        return MCPToolResult::fromError ("can't run " + line[0]);

    const auto output = process.readAllProcessOutput();
    process.waitForProcessToFinish (-1);

    // The document is the last thing a command prints, on a line of its own
    const auto start = output.lastIndexOf ("{\"schema\":\"yup.cli/1\"");
    const auto document = start >= 0 ? JSON::parse (output.substring (start)) : var();

    if (document.getDynamicObject() == nullptr)
        return MCPToolResult::fromError (output.isNotEmpty() ? output : "yup " + String (command.name) + " gave no result");

    auto result = MCPToolResult::fromJson (document);
    result.isError = ! document["ok"];

    if (const auto log = output.substring (0, start).trim(); log.isNotEmpty())
        result.content.push_back (MCPContent::makeText (log.length() > maxLogLength ? "...\n" + log.getLastCharacters (maxLogLength) : log));

    return result;
}

CliResult runMcp (const CliContext& context)
{
    if (context.arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help mcp'");

    if (context.options.json)
        return CliResult::fail (CliErrorCode::usage, "yup mcp speaks the protocol on its output: it takes no --json");

    MCPServer::Options options;
    options.serverName = "yup";
    options.serverVersion = YUP_CLI_VERSION;
    options.instructions = "The tools are the commands of yup, the command line tool that creates and manages YUP projects: yup_add is `yup add`. "
                           "Each answers with the JSON document of its command, { schema, command, ok, data, warnings, error }: an error has a code, a message, "
                           "and often a hint that tells what to run next. What CMake, the compiler and the programs printed follows as text. "
                           "Give `directory` the folder of the project, unless the server was started in it. yup_metadata tells the state of a project in one call.";

    MCPServer server (options);

    for (const auto& command : getCliCommands())
    {
        if (! isServed (command))
            continue;

        MCPToolDefinition definition;
        definition.name = "yup_" + String (command.name).replaceCharacters (" -", "__");
        definition.description = String (command.summary) + (changesNothing (command) ? ". It changes nothing." : ".");
        definition.inputSchema = makeInputSchema (command);

        server.registerTool (definition, MCPServer::ToolHandler ([&command] (const var& arguments)
        {
            return callCommand (command, arguments);
        }));
    }

    auto transport = std::make_unique<MCPStdioServerTransport>();
    auto* stdio = transport.get();

    if (const auto started = server.start (std::move (transport)); started.failed())
        return CliResult::fail (CliErrorCode::internal, started.getErrorMessage());

    // The client leaves by closing the input
    stdio->waitForInputToEnd();
    server.stop();

    return CliResult::ok ({}, {});
}

} // namespace

//==============================================================================

CliCommand makeCliMcpCommand()
{
    return { "mcp", "", "Serves the commands as tools of the Model Context Protocol, on the standard input and output", {}, runMcp };
}
