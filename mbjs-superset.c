/*
 * mbjs-superset.c - MochiBerry ECMAScript superset selector registry.
 *
 * Split TU of the engine (see mbjs-superset.h). Keeps the registry in one
 * place so the CLI/REPL and the runtime setter agree on the accepted names.
 */
#include "mbjs-superset.h"

#include <string.h>

static const MBJSSupersetDesc mbjs_superset_registry[] = {
    { "typescript",  "typed superset; types erased by the MBTS front-end", "strict" },
    { "objective-j", "Objective-C style inheritance and dynamic dispatch", "strict" },
    { "js++",        "superset with a sound type system",                  "strict" },
    { "atscript",    "(defunct) superset of TypeScript",                   "strict" },
    { "six",         "ECMAScript 6 syntax via a transpiler",               "strict" },
    { "latte",       "CoffeeScript-like features in JS syntax",            "strict" },
    { "jsx",         "XML-like element syntax",                            "strict" },
    { "oj",          "Objective-C inspired superset with a small runtime", "strict" },
    { "yapl",        "superset adding Ruby/Python features",               "strict" },
    { "civet",       "terser TypeScript superset",                         "strict" },
    { "yappacino",   "esolang superset transpiled to JavaScript",          "strict" },
    { NULL, NULL, NULL },
};

const MBJSSupersetDesc *mbjs_superset_list(void)
{
    return mbjs_superset_registry;
}

const MBJSSupersetDesc *mbjs_superset_lookup(const char *name)
{
    const MBJSSupersetDesc *d;

    if (!name || !*name || !strcmp(name, MBJS_SUPERSET_DEFAULT))
        return NULL;
    for (d = mbjs_superset_registry; d->name; d++)
        if (!strcmp(d->name, name))
            return d;
    return NULL;
}

int mbjs_superset_is(const char *name, const char *which)
{
    if (!which)
        return 0;
    if (!name || !*name)
        name = MBJS_SUPERSET_DEFAULT;
    return !strcmp(name, which);
}
