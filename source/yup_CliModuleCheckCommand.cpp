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
#include "yup_CliHash.h"
#include "yup_CliManifest.h"
#include "yup_CliModuleCheck.h"
#include "yup_CliVersion.h"

using namespace yup;

namespace
{

constexpr int64 maxFileSize = 5 * 1024 * 1024;
constexpr const char* lowercaseLettersAndDigits = "abcdefghijklmnopqrstuvwxyz0123456789";

void checkDeclaration (const CliModuleDeclaration& declaration, const String& name, StringArray& problems)
{
    for (const auto* key : { "ID", "vendor", "version", "name", "description", "license" })
        if (declaration.get (key).isEmpty())
            problems.add ("the declaration has no " + String (key));

    if (const auto id = declaration.get ("ID"); id.isNotEmpty() && id != name)
        problems.add ("the declaration has the ID " + id + ", which is not the name of the folder");

    if (const auto version = declaration.get ("version"); version.isNotEmpty() && ! CliVersion::parse (version).has_value())
        problems.add ("the version " + version + " of the declaration is not MAJOR.MINOR.PATCH");

    if (const auto license = declaration.get ("license"); license.isNotEmpty() && ! isCliSpdxExpression (license))
        problems.add ("the license " + license + " of the declaration is not an SPDX expression, such as MIT or Apache-2.0 OR MIT");

    const auto vendor = declaration.get ("vendor");
    if (vendor.isEmpty())
        return;

    if (! isCliVendorId (vendor))
        problems.add ("the vendor " + vendor + " must be two to 32 lowercase letters and digits, starting with a letter");

    const auto rest = name.substring (vendor.length() + 1);
    const auto isNamedAfterVendor = name == vendor || (name.startsWith (vendor + "_") && rest.isNotEmpty() && rest.containsOnly (String (lowercaseLettersAndDigits) + "_"));

    if (! isNamedAfterVendor || name.length() > 64)
        problems.add ("the name must be the vendor, alone or with an underscore and lowercase letters, digits or underscores: " + vendor + " or " + vendor + "_...");
}

/** The CMake file of a module only defines what is named after the module, and is included once. */
void checkCmakeFile (const File& file, const String& path, const String& name, StringArray& problems)
{
    const auto prefix = name + "_";
    const auto cachePrefix = prefix.toUpperCase();
    auto hasGuard = false;

    for (const auto& line : StringArray::fromLines (file.loadFileAsString()))
    {
        const auto text = line.trim();
        if (text.startsWith ("#") || ! text.containsChar ('('))
            continue;

        const auto command = text.upToFirstOccurrenceOf ("(", false, false).trim().toLowerCase();

        auto arguments = StringArray::fromTokens (text.fromFirstOccurrenceOf ("(", false, false).upToLastOccurrenceOf (")", false, false), " \t", "\"");
        arguments.removeEmptyStrings();

        const auto first = arguments[0];

        if (command == "include_guard" && first == "GLOBAL")
            hasGuard = true;

        if ((command == "function" || command == "macro") && ! first.startsWith (prefix) && ! first.startsWith ("_" + prefix))
            problems.add (path + ": the " + command + " " + first + " must be named " + prefix + "...");

        if ((command == "option" || (command == "set" && arguments.contains ("CACHE"))) && ! first.startsWith (cachePrefix))
            problems.add (path + ": the cache variable " + first + " must be named " + cachePrefix + "...");
    }

    if (! hasGuard)
        problems.add (path + " must start with include_guard (GLOBAL)");
}

void checkManifest (const CliManifest& manifest, const CliModuleDeclaration& declaration, const File& folder, const String& name, StringArray& problems)
{
    const auto needed = declaration.getDependencies();
    StringArray listed;

    for (const auto& dependency : manifest.dependencies)
    {
        listed.add (dependency.name);

        if (! needed.contains (dependency.name))
            problems.add ("yup.yaml: " + dependency.name + " is not a dependency of the declaration");

        if (dependency.kind == CliDependency::Kind::git || dependency.kind == CliDependency::Kind::path)
            problems.add ("yup.yaml: " + dependency.name + " comes from git or a path: a published module depends on framework and registry modules");
    }

    for (const auto& dependency : needed)
        if (! listed.contains (dependency))
            problems.add ("yup.yaml: dependencies lacks " + dependency + ", which the declaration needs");

    const auto& info = manifest.moduleInfo;

    StringArray files;
    files.add (info["readme"].toString());
    files.add (info["images"]["icon"].toString());
    files.add (info["images"]["cover"].toString());

    if (const auto* screenshots = info["images"]["screenshots"].getArray())
        for (const auto& screenshot : *screenshots)
            files.add (screenshot.toString());

    files.removeEmptyStrings();

    for (const auto& path : files)
        if (! folder.getChildFile (path).existsAsFile())
            problems.add ("yup.yaml: " + path + " does not exist");

    if (const auto cmake = info["cmake"].toString(); cmake.isNotEmpty())
    {
        if (const auto file = folder.getChildFile (cmake); file.existsAsFile())
            checkCmakeFile (file, cmake, name, problems);
        else
            problems.add ("yup.yaml: " + cmake + " does not exist");
    }

    if (const auto example = info["example"].toString(); example.isNotEmpty() && ! folder.getChildFile (example).getChildFile ("CMakeLists.txt").existsAsFile())
        problems.add ("yup.yaml: " + example + " has no CMakeLists.txt");
}

/** Checks the files of the folder, and returns its tree hash when it has one. */
String checkFiles (const File& folder, StringArray& problems)
{
    const auto files = listCliTreeFiles (folder);

    if (files.failed())
    {
        problems.add (files.getErrorMessage());
        return {};
    }

    StringArray lowercasePaths;
    auto hasLicense = false;

    for (const auto& [utf8Path, file] : files.getReference())
    {
        const auto path = String::fromUTF8 (utf8Path.c_str());

        if (file.getSize() > maxFileSize)
            problems.add (path + " is over 5 MB");

        if (! lowercasePaths.addIfNotAlreadyThere (path.toLowerCase()))
            problems.add (path + " differs from another file only by the case of its letters");

        const auto upperName = path.toUpperCase();
        hasLicense = hasLicense || upperName.startsWith ("LICENSE") || upperName.startsWith ("COPYING");
    }

    if (! hasLicense)
        problems.add ("the folder has no LICENSE file");

    const auto hash = getCliTreeHash (folder);

    if (hash.failed())
    {
        problems.add (hash.getErrorMessage());
        return {};
    }

    return hash.getReference();
}

} // namespace

//==============================================================================

bool isCliVendorId (const String& text)
{
    return text.length() >= 2 && text.length() <= 32 && text.containsOnly (lowercaseLettersAndDigits) && ! CharacterFunctions::isDigit (text[0]);
}

/** A module name is a vendor id, alone or with words of lowercase letters and digits after underscores: 64 characters at most. */
bool isCliModuleName (const String& text)
{
    auto words = StringArray::fromTokens (text, "_", {});
    const auto vendor = words[0];
    words.remove (0);

    return text.length() <= 64 && isCliVendorId (vendor) && std::all_of (words.begin(), words.end(), [] (const String& word)
    {
        return word.isNotEmpty() && word.containsOnly (lowercaseLettersAndDigits);
    });
}

bool isCliSpdxExpression (const String& text)
{
    static const StringArray licenses { "0BSD", "AGPL-3.0-only", "AGPL-3.0-or-later", "Apache-2.0", "Artistic-2.0", "BSD-2-Clause", "BSD-3-Clause", "BSD-3-Clause-Clear", "BSD-4-Clause", "BSL-1.0", "BlueOak-1.0.0", "CC-BY-4.0", "CC-BY-SA-4.0", "CC0-1.0", "EPL-2.0", "EUPL-1.2", "FTL", "GPL-2.0-only", "GPL-2.0-or-later", "GPL-3.0-only", "GPL-3.0-or-later", "IJG", "ISC", "LGPL-2.1-only", "LGPL-2.1-or-later", "LGPL-3.0-only", "LGPL-3.0-or-later", "Libpng", "MIT", "MIT-0", "MPL-2.0", "NCSA", "OFL-1.1", "OpenSSL", "PostgreSQL", "Python-2.0", "Unicode-3.0", "Unlicense", "WTFPL", "X11", "Zlib", "curl", "libpng-2.0" };

    auto depth = 0;

    for (const auto character : text)
    {
        depth += character == '(' ? 1 : character == ')' ? -1 : 0;

        if (depth < 0)
            return false;
    }

    auto tokens = StringArray::fromTokens (text.replaceCharacters ("()", "  "), " ", {});
    tokens.removeEmptyStrings();

    if (depth != 0 || tokens.size() % 2 == 0)
        return false;

    for (int i = 0; i < tokens.size(); ++i)
    {
        const auto& token = tokens[i];
        const auto isException = i > 0 && tokens[i - 1] == "WITH";
        const auto id = token.endsWithChar ('+') ? token.dropLastCharacters (1) : token;

        const auto isValid = i % 2 == 1 ? (token == "AND" || token == "OR" || token == "WITH")
                           : isException ? token.containsOnly (String (lowercaseLettersAndDigits) + "ABCDEFGHIJKLMNOPQRSTUVWXYZ.-")
                                         : (licenses.contains (id) || (id.startsWith ("LicenseRef-") && id.length() > 11));

        if (! isValid)
            return false;
    }

    return true;
}

CliModuleReport checkCliModule (const File& folder)
{
    CliModuleReport report;
    report.name = folder.getFileName();

    const auto& name = report.name;
    auto& problems = report.problems;
    auto& declaration = report.declaration;

    if (const auto header = folder.getChildFile (name + ".h"); ! header.existsAsFile())
    {
        problems.add ("there is no master header " + name + ".h: the folder of a module has the name of the module");
    }
    else if (const auto parsed = CliModuleDeclaration::parse (header.loadFileAsString()); parsed.failed())
    {
        problems.add (name + ".h: " + parsed.getErrorMessage());
    }
    else
    {
        declaration = parsed.getReference();
        checkDeclaration (declaration, name, problems);
    }

    if (const auto manifestFile = folder.getChildFile ("yup.yaml"); ! manifestFile.existsAsFile())
    {
        problems.add ("there is no yup.yaml");
    }
    else if (const auto parsed = CliManifest::parse (manifestFile.loadFileAsString()); parsed.failed())
    {
        for (const auto& problem : StringArray::fromLines (parsed.getErrorMessage()))
            problems.add ("yup.yaml: " + problem);
    }
    else if (! parsed.getReference().isModule())
    {
        problems.add ("yup.yaml describes a project: the one of a module has a module section");
    }
    else
    {
        report.manifest = parsed.getReference();
        checkManifest (report.manifest, declaration, folder, name, problems);
    }

    report.treeHash = checkFiles (folder, problems);
    return report;
}

//==============================================================================

namespace
{

CliResult runModuleCheck (const CliContext& context)
{
    if (context.arguments.size() > 1)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[1].text + "'", "run 'yup help module check'");

    const auto folder = context.arguments.size() == 1
                          ? File::getCurrentWorkingDirectory().getChildFile (context.arguments[0].text)
                          : File::getCurrentWorkingDirectory();

    if (! folder.isDirectory())
        return CliResult::fail (CliErrorCode::notFound, "'" + folder.getFullPathName() + "' is not a folder");

    const auto report = checkCliModule (folder);
    const auto& [name, declaration, manifest, treeHash, problems] = report;

    if (! problems.isEmpty())
    {
        auto result = CliResult::fail (CliErrorCode::validationFailed,
                                       String (problems.size()) + (problems.size() == 1 ? " problem in " : " problems in ") + name);
        result.error->problems = problems;
        return result;
    }

    const auto version = declaration.get ("version");

    return CliResult::ok (makeCliObject ({ { "name", name },
                                           { "vendor", declaration.get ("vendor") },
                                           { "version", version },
                                           { "license", declaration.get ("license") },
                                           { "yup", manifest.framework.range },
                                           { "dependencies", declaration.getDependencies() },
                                           { "treeHash", treeHash } }),
                          name + " " + version + " is ready to publish\ntree hash: " + treeHash);
}

} // namespace

//==============================================================================

CliCommand makeCliModuleCheckCommand()
{
    return { "module check", "[<dir>]", "Checks the layout, the declaration and the manifest of a module", {}, runModuleCheck };
}
