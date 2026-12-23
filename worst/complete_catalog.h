// Worst - editor autocomplete catalog (modular suggestion data + ranking).
//
// Everything the editor can suggest lives here, in plain tables, so growing
// or correcting the lists never touches the popup UI in executor.c:
//
//   g_keywords    Luau keywords
//   g_globals     Luau / Roblox / executor globals (functions, classes,
//                 modules, variables)
//   g_snippets    insertable code blocks
//   member tables per library object (task, math, ...) and per Roblox class
//                 (Instance, Player, Humanoid, BasePart, ...), resolved
//                 through the registry at the bottom of complete_catalog.c
//
// To teach the editor a new object's members, add one entry table plus one
//                registry row. To add a global, add one row to g_globals.
//
// executor.c owns the popup window/paint/input and asks this module for a
// ranked list via comp_catalog_build().
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

enum
{
    COMP_KIND_KEYWORD = 0,
    COMP_KIND_FUNCTION,
    COMP_KIND_METHOD,
    COMP_KIND_PROPERTY,
    COMP_KIND_VARIABLE,
    COMP_KIND_CLASS,
    COMP_KIND_MODULE,
    COMP_KIND_SNIPPET
};

typedef struct CompSuggestion
{
    wchar_t insert[192]; // text inserted on accept (may include "(" or newlines)
    wchar_t label[128];  // shown label (no trailing "(")
    wchar_t detail[96];  // right-aligned muted text, e.g. "method", "Player"
    int kind;            // COMP_KIND_*
    int score;           // match quality; higher sorts first
} CompSuggestion;

BOOL comp_is_ident_char(wchar_t c);

// Builds the ranked suggestion list for the word/member at the caret.
//
//   prefix    the partial identifier being typed (may be empty)
//   member    TRUE when completing after "." or ":" on `object`
//   object    identifier before the dot (member mode only, may be NULL)
//   document  full editor text (used for document words and for inferring
//             a variable's class from assignments like
//             `local p = Instance.new("Part")` or `:WaitForChild("Humanoid")`)
//   out/max   caller-provided buffer
//
// Returns the number of suggestions written (best first).
int comp_catalog_build(const wchar_t* prefix, BOOL member, const wchar_t* object, const wchar_t* document,
                       CompSuggestion* out, int max_items);
