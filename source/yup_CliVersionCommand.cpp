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

CliCommand makeCliVersionCommand()
{
    const auto run = [] (const CliContext& context)
    {
        if (context.arguments.size() > 0)
            return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help version'");

        // The framework version is the one the tool was built with, not the one of a project
        return CliResult::ok (makeCliObject ({ { "version", YUP_CLI_VERSION },
                                               { "yup", YUP_VERSION_STRING } }),
                              "yup " YUP_CLI_VERSION);
    };

    return { "version", "", "Shows the version of the tool", {}, run };
}
