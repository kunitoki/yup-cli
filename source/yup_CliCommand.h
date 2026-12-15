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

#include "yup_CliResult.h"

#include <functional>
#include <vector>

//==============================================================================
/** An option, as the usage of a command shows it. */
struct CliOption
{
    /** The option and its alternatives, separated by pipes: "--quiet|-q". */
    const char* names;
    /** What it takes, such as "<dir>", or an empty string when it takes nothing. */
    const char* value;
    /** A short summary of what the option does. */
    const char* summary;
};

//==============================================================================
/** The options every command takes. */
struct CliGlobalOptions
{
    /** Whether to output JSON. */
    bool json = false;
    /** Whether to suppress non-error output. */
    bool quiet = false;
    /** Whether to output verbose information. */
    bool verbose = false;
    /** Whether to disable interactive prompts. */
    bool noInput = false;
    /** Whether to operate offline. */
    bool offline = false;
    /** The color mode: "auto", "always" or "never". */
    yup::String color = "auto";
};

/** What a command runs with: the global options, and its own arguments without its name. */
struct CliContext
{
    /** The global options the command runs with. */
    CliGlobalOptions options;
    /** The arguments of the command, without its name. */
    yup::ArgumentList arguments;
};

//==============================================================================
/** A command of the tool. */
struct CliCommand
{
    /** The words that select it, such as "module new". */
    const char* name;

    /** What follows the name in its usage, such as "<name>". */
    const char* arguments;

    /** A short summary of what the command does. */
    const char* summary;

    /** The options it takes besides the global ones: any other option is refused before it runs. */
    std::vector<CliOption> options;

    /** The function that runs the command. */
    std::function<CliResult (const CliContext&)> run;
};

/** Every command, in the order `yup help` lists them. */
const std::vector<CliCommand>& getCliCommands();

/** The command with the given name, or nullptr. */
const CliCommand* findCliCommand (const yup::String& name);

/** The global options, as `yup help` lists them. */
const std::vector<CliOption>& getCliGlobalOptions();

/** The names `yup schema` takes. */
yup::StringArray getCliSchemaNames();

//==============================================================================
CliCommand makeCliAddCommand();
CliCommand makeCliBuildCommand();
CliCommand makeCliCleanCommand();
CliCommand makeCliConfigureCommand();
CliCommand makeCliDoctorCommand();
CliCommand makeCliRunCommand();
CliCommand makeCliTestCommand();
CliCommand makeCliGetCommand();
CliCommand makeCliHelpCommand();
CliCommand makeCliInitCommand();
CliCommand makeCliListCommand();
CliCommand makeCliMetadataCommand();
CliCommand makeCliModuleCheckCommand();
CliCommand makeCliModuleNewCommand();
CliCommand makeCliPublishCommand();
CliCommand makeCliYankCommand();
CliCommand makeCliInfoCommand();
CliCommand makeCliNewCommand();
CliCommand makeCliOutdatedCommand();
CliCommand makeCliSearchCommand();
CliCommand makeCliSelfUpdateCommand();
CliCommand makeCliWhyCommand();
CliCommand makeCliRegistryBuildIndexCommand();
CliCommand makeCliRegistryBuildsCommand();
CliCommand makeCliRegistryRecordCommand();
CliCommand makeCliRegistryValidateCommand();
CliCommand makeCliRemoveCommand();
CliCommand makeCliSetCommand();
CliCommand makeCliSyncCommand();
CliCommand makeCliTreeCommand();
CliCommand makeCliGraphCommand();
CliCommand makeCliUpdateCommand();
CliCommand makeCliVersionCommand();
CliCommand makeCliSchemaCommand();
CliCommand makeCliCompletionsCommand();
CliCommand makeCliMcpCommand();
CliCommand makeCliCacheDirCommand();
CliCommand makeCliCacheCleanCommand();
