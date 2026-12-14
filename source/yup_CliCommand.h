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

    const char* summary;
};

//==============================================================================
/** The options every command takes. */
struct CliGlobalOptions
{
    bool json = false;
    bool quiet = false;
    bool verbose = false;
    bool noInput = false;
    bool offline = false;
    yup::String color = "auto";
};

/** What a command runs with: the global options, and its own arguments without its name. */
struct CliContext
{
    CliGlobalOptions options;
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

    const char* summary;

    /** The options it takes besides the global ones: any other option is refused before it runs. */
    std::vector<CliOption> options;

    std::function<CliResult (const CliContext&)> run;
};

/** Every command, in the order `yup help` lists them. */
const std::vector<CliCommand>& getCliCommands();

/** The command with the given name, or nullptr. */
const CliCommand* findCliCommand (const yup::String& name);

/** The global options, as `yup help` lists them. */
const std::vector<CliOption>& getCliGlobalOptions();

//==============================================================================
CliCommand makeCliHelpCommand();
CliCommand makeCliModuleCheckCommand();
CliCommand makeCliVersionCommand();
