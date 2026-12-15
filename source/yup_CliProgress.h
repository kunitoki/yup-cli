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

#include <yup_core/yup_core.h>

//==============================================================================
/** How a command tells what it is doing while it waits for git or the network. */
enum class CliProgressMode
{
    none,    /**< Nothing is told: the output is read by a program, or the tool was asked to be quiet. */
    lines,   /**< Each step is a line of the standard error, as --verbose asks. */
    animated /**< The step is one line of the terminal, redrawn while it lasts and erased when it ends. */
};

/** Chooses how the steps are told. Nothing is told before it is called. */
void setCliProgressMode (CliProgressMode mode);

/** Whether the standard error is a terminal a line can be redrawn on. */
bool isCliTerminal();

//==============================================================================
/** A step of a command that takes time, told while it lasts.

    Steps are made by the thread that runs the command, one inside the other: the innermost is the one told.
*/
class CliStep
{
public:
    /** Starts a step, such as "Fetching github.com/kunitoki/yup at 21a4488". */
    explicit CliStep (const yup::String& message);

    ~CliStep();

    /** Whether how far a step is gets shown: what a program prints about its own progress is then worth asking for. */
    static bool showsDetails();

    /** Tells how far the step is, such as "45%". */
    void setDetail (const yup::String& detail);

private:
    YUP_DECLARE_NON_COPYABLE (CliStep)
};
