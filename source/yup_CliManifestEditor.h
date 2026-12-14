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
/** Changes single entries of a yup.yaml, leaving its comments, its order and its layout as they are.

    An entry is told by the keys leading to it: { "dependencies", "acme_knobs" } or
    { "project", "version" }. It works on manifests written as blocks, one key per line: a
    mapping written on one line, such as `plugin: { code: Demo }`, can't be changed inside.
*/
class CliManifestEditor
{
public:
    /** Creates an editor for the given YAML text. */
    explicit CliManifestEditor (const yup::String& yamlText);

    /** Sets the value of an entry, adding the entry and the sections leading to it when they are not there.

        The path is the keys leading to the entry, e.g., { "dependencies", "acme_knobs" }.

        The value is YAML already, as quoteYaml() makes it: an empty one leaves the key alone on its line.
    */
    yup::Result set (const yup::StringArray& path, const yup::String& yamlValue);

    /** Removes an entry, with everything inside it. Fails when it is not there. */
    yup::Result remove (const yup::StringArray& path);

    /** Whether an entry is there. */
    bool contains (const yup::StringArray& path) const;

    /** The text of the manifest, with lines ending as Unix does. */
    yup::String toString() const;

    //==============================================================================
    /** A text as a YAML scalar that is read back as that text: between quotes unless it is a plain word. */
    static yup::String quoteYaml (const yup::String& text);

private:
    struct Entry
    {
        int line = -1;      // Of the key, -1 when the entry is not there
        int end = 0;        // The line after the last one of the entry
        int indent = 0;     // Of the key
    };

    Entry find (const yup::StringArray& path, int numKeys) const;
    Entry findKey (const Entry& parent, const yup::String& key) const;
    int getChildIndent (const Entry& parent) const;

    yup::StringArray lines;
};
