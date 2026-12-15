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

const StringArray shells { "bash", "zsh", "fish", "powershell" };

/** Something a shell completes: a word, or an option with its other names. */
struct Choice
{
    StringArray names;
    String summary;
    bool takesValue = false;
};

using Choices = std::vector<Choice>;

Choices toChoices (const std::vector<CliOption>& options)
{
    Choices choices;

    for (const auto& option : options)
        choices.push_back ({ StringArray::fromTokens (option.names, "|", {}), option.summary, *option.value != 0 });

    return choices;
}

Choices toChoices (const StringArray& names)
{
    Choices choices;

    for (const auto& name : names)
        choices.push_back ({ StringArray (name), {} });

    return choices;
}

/** What the scripts complete, the same for every shell. */
struct Completions
{
    Completions()
    {
        Choices first;

        for (const auto& command : getCliCommands())
        {
            const auto name = String (command.name);
            const auto group = name.upToFirstOccurrenceOf (" ", false, false);

            if (! command.options.empty())
                options.push_back ({ name, toChoices (command.options) });

            if (group == name)
            {
                first.push_back ({ StringArray (name), command.summary });
                continue;
            }

            if (! groups.contains (group))
            {
                groups.add (group);
                first.push_back ({ StringArray (group), {} });
                words.push_back ({ group + " ", {} });
            }

            const auto word = name.fromFirstOccurrenceOf (" ", false, false);

            for (auto& [typed, choices] : words)
                if (typed == group + " ")
                    choices.push_back ({ StringArray (word), command.summary });

            // A group is told by the commands it has
            for (auto& choice : first)
                if (choice.names[0] == group)
                    choice.summary << (choice.summary.isEmpty() ? "" : ", ") << word;
        }

        words.emplace (words.begin(), String(), first);
        words.push_back ({ "help", first });
        words.push_back ({ "completions", toChoices (shells) });
        words.push_back ({ "schema", toChoices (getCliSchemaNames()) });

        globals = toChoices (getCliGlobalOptions());

        for (const auto& option : globals)
            if (option.takesValue)
                valueOptions.addArray (option.names);
    }

    /** The words that can follow, by what is typed before them: nothing, "module " for a group, or a command that takes names. */
    std::vector<std::pair<String, Choices>> words;

    /** The options of each command that has some. */
    std::vector<std::pair<String, Choices>> options;

    /** The options every command takes. */
    Choices globals;

    /** The first words of the commands of two words, and the global options a value follows. */
    StringArray groups, valueOptions;
};

String joinNames (const Choices& choices)
{
    StringArray names;

    for (const auto& choice : choices)
        names.addArray (choice.names);

    return names.joinIntoString (" ");
}

/** Lists every name of the choices on a line of its own, each written by the function given from the name and its summary. */
template <typename Writer>
String listChoices (const Choices& choices, const String& indent, Writer&& write)
{
    String lines;

    for (const auto& choice : choices)
        for (const auto& name : choice.names)
            lines << indent << write (name, choice.summary) << "\n";

    return lines;
}

//==============================================================================

String makeBashScript (const Completions& completions)
{
    String words, options;

    for (const auto& [typed, choices] : completions.words)
        words << "        \"" << typed << "\") words=\"" << joinNames (choices) << "\" ;;\n";

    for (const auto& [command, choices] : completions.options)
        options << "        \"" << command << "\") options=\"" << joinNames (choices) << "\" ;;\n";

    return String (R"sh(# Completions of yup for bash: eval "$(yup completions bash)"

_yup()
{
    local cur="${COMP_WORDS[COMP_CWORD]}" first="" second="" skip=0 word i

    for ((i = 1; i < COMP_CWORD; i++)); do
        word="${COMP_WORDS[i]}"

        if ((skip)); then
            skip=0
            continue
        fi

        case "$word" in
            @VALUE_OPTIONS@) skip=1 ;;
            --) return ;;
            -*) ;;
            *) if [[ -z "$first" ]]; then first="$word"; elif [[ -z "$second" ]]; then second="$word"; fi ;;
        esac
    done

    local name="$first" words="" options=""

    case "$first" in
        @GROUPS@) name="$first $second" ;;
    esac

    case "$name" in
@WORDS@    esac

    case "$name" in
@OPTIONS@    esac

    if [[ "$cur" == -* ]]; then
        COMPREPLY=($(compgen -W "$options @GLOBALS@" -- "$cur"))
    else
        COMPREPLY=($(compgen -W "$words" -- "$cur"))
    fi
}

complete -o default -F _yup yup
)sh")
        .replace ("@VALUE_OPTIONS@", completions.valueOptions.joinIntoString ("|"))
        .replace ("@GROUPS@", completions.groups.joinIntoString ("|"))
        .replace ("@WORDS@", words)
        .replace ("@OPTIONS@", options)
        .replace ("@GLOBALS@", joinNames (completions.globals));
}

String makeZshScript (const Completions& completions)
{
    const auto describe = [] (const String& name, const String& summary)
    {
        const auto text = summary.isEmpty() ? name : name + ":" + summary.replace ("\\", "\\\\").replace (":", "\\:");
        return "'" + text.replace ("'", "'\\''") + "'";
    };

    String words, options;

    for (const auto& [typed, choices] : completions.words)
        words << "        \"" << typed << "\") choices=(\n"
              << listChoices (choices, "            ", describe) << "        ) ;;\n";

    for (const auto& [command, choices] : completions.options)
        options << "        \"" << command << "\") flags=(\n"
                << listChoices (choices, "            ", describe) << "        ) ;;\n";

    return String (R"sh(#compdef yup
# Completions of yup for zsh: source <(yup completions zsh), or save it as _yup in a folder of $fpath

_yup()
{
    local first="" second="" skip=0 word i

    for ((i = 2; i < CURRENT; i++)); do
        word="${words[i]}"

        if ((skip)); then
            skip=0
            continue
        fi

        case "$word" in
            @VALUE_OPTIONS@) skip=1 ;;
            --) _files; return ;;
            -*) ;;
            *) if [[ -z "$first" ]]; then first="$word"; elif [[ -z "$second" ]]; then second="$word"; fi ;;
        esac
    done

    local name="$first"
    local -a choices flags

    case "$first" in
        @GROUPS@) name="$first $second" ;;
    esac

    case "$name" in
@WORDS@    esac

    case "$name" in
@OPTIONS@    esac

    flags+=(
@GLOBALS@    )

    if [[ "${words[CURRENT]}" == -* ]]; then
        _describe -o 'option' flags
    elif ((${#choices})); then
        _describe 'command' choices
    else
        _files
    fi
}

if [[ "${funcstack[1]}" == "_yup" ]]; then
    _yup "$@"
else
    compdef _yup yup
fi
)sh")
        .replace ("@VALUE_OPTIONS@", completions.valueOptions.joinIntoString ("|"))
        .replace ("@GROUPS@", completions.groups.joinIntoString ("|"))
        .replace ("@WORDS@", words)
        .replace ("@OPTIONS@", options)
        .replace ("@GLOBALS@", listChoices (completions.globals, "        ", describe));
}

String makeFishScript (const Completions& completions)
{
    const auto quote = [] (const String& text)
    {
        return "'" + text.replace ("\\", "\\\\").replace ("'", "\\'") + "'";
    };

    const auto describe = [&] (const String& summary)
    {
        return summary.isEmpty() ? String() : " -d " + quote (summary);
    };

    const auto listOptions = [&] (const String& condition, const Choices& choices)
    {
        String lines;

        for (const auto& choice : choices)
        {
            lines << "complete -c yup" << condition;

            for (const auto& name : choice.names)
                lines << (name.startsWith ("--") ? " -l " + name.substring (2) : " -s " + name.substring (1));

            lines << (choice.takesValue ? " -r" : "") << describe (choice.summary) << "\n";
        }

        return lines;
    };

    String words, options;

    for (const auto& [typed, choices] : completions.words)
        for (const auto& choice : choices)
            words << "complete -c yup -f -n " << quote ("__yup_is \"" + typed + "\"") << " -a " << choice.names[0] << describe (choice.summary) << "\n";

    for (const auto& [command, choices] : completions.options)
        options << listOptions (" -n " + quote ("__yup_is \"" + command + "\""), choices);

    return String (R"sh(# Completions of yup for fish: yup completions fish > ~/.config/fish/completions/yup.fish

function __yup_name
    set -l tokens (commandline -opc)
    set -e tokens[1]
    set -l first ''
    set -l second ''
    set -l skip 0

    for token in $tokens
        if test $skip -eq 1
            set skip 0
            continue
        end

        switch $token
            case @VALUE_OPTIONS@
                set skip 1
            case '-*'
            case '*'
                if test -z "$first"
                    set first $token
                else if test -z "$second"
                    set second $token
                end
        end
    end

    switch $first
        case @GROUPS@
            echo "$first $second"
        case '*'
            echo $first
    end
end

function __yup_is
    set -l name (__yup_name)
    test "$name" = "$argv[1]"
end

@WORDS@
@OPTIONS@
@GLOBALS@)sh")
        .replace ("@VALUE_OPTIONS@", completions.valueOptions.joinIntoString (" "))
        .replace ("@GROUPS@", completions.groups.joinIntoString (" "))
        .replace ("@WORDS@", words)
        .replace ("@OPTIONS@", options)
        .replace ("@GLOBALS@", listOptions ({}, completions.globals));
}

String makePowerShellScript (const Completions& completions)
{
    const auto quote = [] (const String& text)
    {
        return "'" + text.replace ("'", "''") + "'";
    };

    const auto describe = [&] (const String& name, const String& summary)
    {
        return quote (summary.isEmpty() ? name : name + "|" + summary);
    };

    const auto listByName = [&] (const std::vector<std::pair<String, Choices>>& entries)
    {
        String lines;

        for (const auto& [name, choices] : entries)
            lines << "        " << quote (name) << " = @(\n"
                  << listChoices (choices, "            ", describe) << "        )\n";

        return lines;
    };

    StringArray valueOptions, groups;

    for (const auto& option : completions.valueOptions)
        valueOptions.add (quote (option));

    for (const auto& group : completions.groups)
        groups.add (quote (group));

    return String (R"sh(# Completions of yup for PowerShell: yup completions powershell | Out-String | Invoke-Expression

Register-ArgumentCompleter -Native -CommandName yup -ScriptBlock {
    param($wordToComplete, $commandAst, $cursorPosition)

    $words = @{
@WORDS@    }

    $options = @{
@OPTIONS@    }

    $globals = @(
@GLOBALS@    )

    $first = ''
    $second = ''
    $skip = $false

    foreach ($element in ($commandAst.CommandElements | Select-Object -Skip 1)) {
        if ($element.Extent.EndOffset -ge $cursorPosition) { break }

        $word = $element.ToString()

        if ($skip) { $skip = $false }
        elseif ($word -cin @(@VALUE_OPTIONS@)) { $skip = $true }
        elseif ($word.StartsWith('-')) { }
        elseif (-not $first) { $first = $word }
        elseif (-not $second) { $second = $word }
    }

    $command = $first
    if ($first -cin @(@GROUPS@)) { $command = "$first $second" }

    $choices = @()

    if ($wordToComplete.StartsWith('-')) {
        if ($options.ContainsKey($command)) { $choices += $options[$command] }
        $choices += $globals
    }
    elseif ($words.ContainsKey($command)) {
        $choices += $words[$command]
    }

    foreach ($choice in $choices) {
        $name, $summary = $choice -split '\|', 2
        if (-not $summary) { $summary = $name }

        if ($name.StartsWith($wordToComplete)) {
            [System.Management.Automation.CompletionResult]::new($name, $name, 'ParameterValue', $summary)
        }
    }
}
)sh")
        .replace ("@VALUE_OPTIONS@", valueOptions.joinIntoString (", "))
        .replace ("@GROUPS@", groups.joinIntoString (", "))
        .replace ("@WORDS@", listByName (completions.words))
        .replace ("@OPTIONS@", listByName (completions.options))
        .replace ("@GLOBALS@", listChoices (completions.globals, "        ", describe));
}

//==============================================================================

CliResult runCompletions (const CliContext& context)
{
    if (context.arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup completions takes a shell: " + shells.joinIntoString (", "), "run 'yup help completions'");

    const auto shell = context.arguments[0].text;

    if (! shells.contains (shell))
        return CliResult::fail (CliErrorCode::usage, "there are no completions for '" + shell + "'", "the shells are " + shells.joinIntoString (", "));

    const Completions completions;
    const auto script = shell == "bash" ? makeBashScript (completions)
                      : shell == "zsh"  ? makeZshScript (completions)
                      : shell == "fish" ? makeFishScript (completions)
                                        : makePowerShellScript (completions);

    return CliResult::ok (makeCliObject ({ { "shell", shell }, { "script", script } }), script.trimEnd());
}

} // namespace

//==============================================================================

CliCommand makeCliCompletionsCommand()
{
    return { "completions", "<shell>", "Prints the script that completes the commands and their options in bash, zsh, fish or powershell", {}, runCompletions };
}
