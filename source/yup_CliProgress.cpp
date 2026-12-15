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

#include "yup_CliProgress.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

#if YUP_WINDOWS
#include <io.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

using namespace yup;

namespace
{

using Clock = std::chrono::steady_clock;

/** A step that ends before this is never drawn: the line would only flicker. */
constexpr auto firstDrawDelay = std::chrono::milliseconds (150);

constexpr auto redrawInterval = std::chrono::milliseconds (100);

/** From when a step tells how long it has lasted. */
constexpr int secondsBeforeElapsedIsTold = 3;

int getTerminalWidth()
{
#if ! YUP_WINDOWS
    winsize size {};

    if (ioctl (STDERR_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0)
        return size.ws_col;
#endif

    return 80;
}

/** The line of the terminal that tells the step a command is at, redrawn by a thread while there is one. */
class ProgressLine
{
public:
    static ProgressLine& get()
    {
        static ProgressLine line;
        return line;
    }

    void setMode (CliProgressMode newMode) { mode = newMode; }

    bool isAnimated() const { return mode == CliProgressMode::animated; }

    void push (const String& message)
    {
        if (mode == CliProgressMode::lines)
            std::cerr << message << std::endl;

        if (! isAnimated())
            return;

        {
            const std::lock_guard lock (mutex);
            steps.push_back ({ message, {} });

            if (steps.size() > 1)
                return;

            started = Clock::now();
        }

        thread = std::thread ([this]
        {
            run();
        });
    }

    void pop()
    {
        if (! isAnimated())
            return;

        {
            const std::lock_guard lock (mutex);
            steps.pop_back();

            if (! steps.empty())
                return;
        }

        // The line is erased before the command goes on, so that what it prints next starts on an empty one
        changed.notify_one();
        thread.join();
    }

    void setDetail (const String& detail)
    {
        if (! isAnimated())
            return;

        const std::lock_guard lock (mutex);

        if (! steps.empty())
            steps.back().detail = detail;
    }

private:
    struct Step
    {
        String message, detail;
    };

    void run()
    {
        std::unique_lock lock (mutex);
        const auto hasEnded = [this]
        {
            return steps.empty();
        };

        int frame = 0;
        int drawnLength = 0;

        changed.wait_for (lock, firstDrawDelay, hasEnded);

        while (! steps.empty())
        {
            const auto seconds = static_cast<int> (std::chrono::duration_cast<std::chrono::seconds> (Clock::now() - started).count());

            auto text = String::charToString (static_cast<yup_wchar> ("-\\|/"[frame++ % 4])) + " " + steps.back().message;

            if (steps.back().detail.isNotEmpty())
                text << ": " << steps.back().detail;

            if (seconds >= secondsBeforeElapsedIsTold)
                text << " (" << String (seconds) << "s)";

            // A line longer than the terminal wraps, and could not be drawn over
            text = text.substring (0, getTerminalWidth() - 1);

            write ("\r" + text.paddedRight (' ', drawnLength));
            drawnLength = text.length();

            changed.wait_for (lock, redrawInterval, hasEnded);
        }

        if (drawnLength > 0)
            write ("\r" + String::repeatedString (" ", drawnLength) + "\r");
    }

    static void write (const String& text)
    {
        std::fputs (text.toRawUTF8(), stderr);
        std::fflush (stderr);
    }

    CliProgressMode mode = CliProgressMode::none;
    std::mutex mutex;
    std::condition_variable changed;
    std::thread thread;
    std::vector<Step> steps;
    Clock::time_point started;
};

} // namespace

//==============================================================================

void setCliProgressMode (CliProgressMode mode)
{
    ProgressLine::get().setMode (mode);
}

bool isCliTerminal()
{
#if YUP_WINDOWS
    const auto isTerminal = _isatty (_fileno (stderr)) != 0;
#else
    const auto isTerminal = isatty (STDERR_FILENO) != 0;
#endif

    return isTerminal && SystemStats::getEnvironmentVariable ("TERM", {}) != "dumb";
}

//==============================================================================

CliStep::CliStep (const String& message)
{
    ProgressLine::get().push (message);
}

CliStep::~CliStep()
{
    ProgressLine::get().pop();
}

bool CliStep::showsDetails()
{
    return ProgressLine::get().isAnimated();
}

void CliStep::setDetail (const String& detail)
{
    ProgressLine::get().setDetail (detail);
}
