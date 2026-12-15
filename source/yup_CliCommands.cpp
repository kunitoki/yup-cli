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

const std::vector<CliCommand>& getCliCommands()
{
    static const std::vector<CliCommand> commands {
        makeCliNewCommand(),
        makeCliInitCommand(),
        makeCliAddCommand(),
        makeCliRemoveCommand(),
        makeCliUpdateCommand(),
        makeCliSyncCommand(),
        makeCliListCommand(),
        makeCliTreeCommand(),
        makeCliGraphCommand(),
        makeCliWhyCommand(),
        makeCliOutdatedCommand(),
        makeCliMetadataCommand(),
        makeCliGetCommand(),
        makeCliSetCommand(),
        makeCliConfigureCommand(),
        makeCliBuildCommand(),
        makeCliRunCommand(),
        makeCliTestCommand(),
        makeCliCleanCommand(),
        makeCliDoctorCommand(),
        makeCliSearchCommand(),
        makeCliInfoCommand(),
        makeCliModuleNewCommand(),
        makeCliModuleCheckCommand(),
        makeCliPublishCommand(),
        makeCliYankCommand(),
        makeCliRegistryValidateCommand(),
        makeCliRegistryBuildIndexCommand(),
        makeCliRegistryBuildsCommand(),
        makeCliRegistryRecordCommand(),
        makeCliSchemaCommand(),
        makeCliCompletionsCommand(),
        makeCliMcpCommand(),
        makeCliSelfUpdateCommand(),
        makeCliCacheDirCommand(),
        makeCliCacheCleanCommand(),
        makeCliHelpCommand(),
        makeCliVersionCommand()
    };

    return commands;
}

const CliCommand* findCliCommand (const String& name)
{
    for (const auto& command : getCliCommands())
        if (name == command.name)
            return &command;

    return nullptr;
}

const std::vector<CliOption>& getCliGlobalOptions()
{
    static const std::vector<CliOption> options {
        { "--json", "", "Print one JSON document on stdout instead of text" },
        { "--directory|-C", "<dir>", "Run as if started in that folder" },
        { "--quiet|-q", "", "Only print results and errors" },
        { "--verbose|-v", "", "Print what is run and fetched" },
        { "--color", "<auto|always|never>", "Colors of the output: auto uses them on a terminal" },
        { "--no-input", "", "Never prompt" },
        { "--offline", "", "Never use the network" },
        { "--help|-h", "", "Show the usage of the command" },
        { "--version|-V", "", "Show the version of the tool" }
    };

    return options;
}
