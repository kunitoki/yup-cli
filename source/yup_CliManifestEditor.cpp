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

#include "yup_CliManifestEditor.h"

using namespace yup;

namespace
{

/** The number of spaces a line starts with, or -1 for a line that is blank or only a comment. */
int getIndent (const String& line)
{
    const auto text = line.trimStart();

    if (text.isEmpty() || text.startsWith ("#"))
        return -1;

    return line.length() - text.length();
}

/** Where the comment ending a line starts, or -1: at a '#' that follows a space, outside quotes. */
int findComment (const String& line)
{
    yup_wchar quote = 0;

    for (int i = 0; i < line.length(); ++i)
    {
        const auto character = line[i];

        if (quote != 0)
        {
            if (character == quote)
                quote = 0;
        }
        else if (character == '"' || character == '\'')
        {
            quote = character;
        }
        else if (character == '#' && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t'))
        {
            return i;
        }
    }

    return -1;
}

} // namespace

//==============================================================================

CliManifestEditor::CliManifestEditor (const String& yamlText)
    : lines (StringArray::fromLines (yamlText))
{
    // The text after the last line ending is a line too, and an empty one for a text that ends with one
    if (lines.size() > 0 && lines[lines.size() - 1].isEmpty())
        lines.remove (lines.size() - 1);
}

String CliManifestEditor::toString() const
{
    return lines.joinIntoString ("\n") + "\n";
}

//==============================================================================

int CliManifestEditor::getChildIndent (const Entry& parent) const
{
    for (int i = parent.line + 1; i < parent.end; ++i)
        if (const auto indent = getIndent (lines[i]); indent > parent.indent)
            return indent;

    return parent.indent < 0 ? 0 : parent.indent + 2;
}

CliManifestEditor::Entry CliManifestEditor::findKey (const Entry& parent, const String& key) const
{
    const auto indent = getChildIndent (parent);

    for (int i = parent.line + 1; i < parent.end; ++i)
    {
        const auto text = lines[i].substring (indent);
        const auto afterKey = text.substring (key.length() + 1);

        if (getIndent (lines[i]) != indent || ! text.startsWith (key + ":") || ! (afterKey.isEmpty() || afterKey.startsWith (" ") || afterKey.startsWith ("\t")))
            continue;

        // The entry has the lines that are indented more than its key, but for the blank ones and the comments after them
        auto end = i + 1;
        while (end < parent.end && (getIndent (lines[end]) < 0 || getIndent (lines[end]) > indent))
            ++end;

        while (end > i + 1 && getIndent (lines[end - 1]) < 0)
            --end;

        return { i, end, indent };
    }

    return {};
}

CliManifestEditor::Entry CliManifestEditor::find (const StringArray& path, int numKeys) const
{
    Entry entry { -1, lines.size(), -1 };

    for (int i = 0; i < numKeys && (i == 0 || entry.line >= 0); ++i)
        entry = findKey (entry, path[i]);

    return entry;
}

bool CliManifestEditor::contains (const StringArray& path) const
{
    return find (path, path.size()).line >= 0;
}

//==============================================================================

Result CliManifestEditor::set (const StringArray& path, const String& yamlValue)
{
    Entry parent { -1, lines.size(), -1 };

    for (int depth = 0; depth < path.size(); ++depth)
    {
        const auto isLast = depth == path.size() - 1;
        const auto entry = findKey (parent, path[depth]);

        if (entry.line < 0)
        {
            // What is not there is added after the last entry of its section, or at the end of the manifest
            auto position = parent.end;
            const auto indent = getChildIndent (parent);

            StringArray added;

            if (parent.line < 0)
            {
                // A new section follows the last line with something on it, after one blank line
                while (position > 0 && lines[position - 1].trim().isEmpty())
                    --position;

                lines.removeRange (position, lines.size() - position);

                if (position > 0)
                    added.add ({});
            }

            for (int i = depth; i < path.size(); ++i)
            {
                const auto value = i == path.size() - 1 && yamlValue.isNotEmpty() ? " " + yamlValue : String();
                added.add (String::repeatedString (" ", indent + (i - depth) * 2) + path[i] + ":" + value);
            }

            for (int i = 0; i < added.size(); ++i)
                lines.insert (position + i, added[i]);

            return Result::ok();
        }

        const auto line = lines[entry.line];
        const auto valueStart = entry.indent + path[depth].length() + 1;
        const auto afterKey = line.substring (valueStart);
        const auto commentStart = findComment (afterKey);
        const auto comment = commentStart >= 0 ? afterKey.substring (commentStart) : String();
        const auto value = (commentStart >= 0 ? afterKey.substring (0, commentStart) : afterKey).trim();

        if (isLast)
        {
            auto changed = line.substring (0, valueStart);

            if (yamlValue.isNotEmpty())
                changed << " " << yamlValue;

            if (comment.isNotEmpty())
                changed << "  " << comment;

            lines.removeRange (entry.line + 1, entry.end - entry.line - 1);
            lines.set (entry.line, changed);
            return Result::ok();
        }

        if (value.isNotEmpty())
            return Result::fail (path[depth] + " is written on one line: write it as a block, one key per line, to change what is in it");

        parent = entry;
    }

    return Result::fail ("there is nothing to set");
}

Result CliManifestEditor::remove (const StringArray& path)
{
    const auto entry = find (path, path.size());

    if (entry.line < 0)
        return Result::fail (path.joinIntoString (".") + " is not in the manifest");

    lines.removeRange (entry.line, entry.end - entry.line);
    return Result::ok();
}

//==============================================================================

String CliManifestEditor::quoteYaml (const String& text)
{
    const auto isPlainWord = text.isNotEmpty()
                          && text.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-/")
                          && CharacterFunctions::isLetter (text[0])
                          && ! StringArray { "true", "false", "null", "yes", "no", "on", "off" }.contains (text.toLowerCase());

    if (isPlainWord)
        return text;

    return "\"" + text.replace ("\\", "\\\\").replace ("\"", "\\\"") + "\"";
}
