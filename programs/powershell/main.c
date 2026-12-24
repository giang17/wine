/*
 * Copyright 2017 Jactry Zeng for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <initguid.h>
#include <oleauto.h>
#include <wbemcli.h>

#include "wine/debug.h"

#include "script.h"

WINE_DEFAULT_DEBUG_CHANNEL(powershell);

/* This is not a PowerShell interpreter.  It runs the small subset that
 * installers and launchers use to start other programs -- Start-Process
 * (also on the right-hand side of "$var = " / "$var += "), Wait-Process and
 * New-Item -ItemType Directory -- from a -Command string, a -File script or a
 * bare command line, and reports the outcome honestly: 1 when nothing was
 * executed, otherwise 0 unless a process the script waited for failed, in
 * which case that process's exit code is returned.  Everything else
 * (assignments, conditions, exit statements, sleeps, log polling) is skipped:
 * scripts of this kind wait for a child process and hand its result on, and
 * the child's exit code is that result.
 *
 * It also answers version queries -- $PSVersionTable.PSVersion, $Host.Version
 * and (Get-Host).Version with their members, string and number literals and
 * the -f format operator -- by writing the value to stdout the way
 * PowerShell 5.1 formats it.  Applications check the version before they use
 * PowerShell at all.  A script that only produces values succeeds only if
 * every statement in it was understood.
 *
 * And it answers the size of a directory tree, which applications ask for as
 * "Get-ChildItem -Recurse <path> | Measure-Object -Sum Length |
 * Select-Object -ExpandProperty Sum" (usually with the aliases ls, measure
 * and select), also as "(... | measure -s Length).Sum".
 *
 * And it answers one property of the instances of a WMI class or of a
 * registry key, which applications use to identify the machine and the
 * system: "(Get-CimInstance -Class <class>).<property>" and
 * "Get-ItemProperty <key> | Select-Object -ExpandProperty <value>", each in
 * both spellings, with Get-WmiObject and with Get-ItemPropertyValue.
 *
 * A script with parameters, functions, control flow or commands this file
 * does not have is not taken line by line: parse.c, eval.c and cmdlets.c
 * carry it out as a whole if they know everything in it (run_interpreter()),
 * and only what they refuse comes here. */

/* The PowerShell that ships with Windows 10 22H2 (19045.6456). */
static const LONG ps_version[4] = { 5, 1, 19041, 6456 };

struct script
{
    HANDLE procs[64];       /* started but not yet awaited */
    unsigned int count;
    DWORD failure;          /* exit code of the first awaited process that failed */
    BOOL started;           /* at least one process was started */
    BOOL printed;           /* at least one value was written to stdout */
    BOOL executed;          /* at least one statement ran without writing a value */
    BOOL skipped;           /* at least one statement was not executed */
    BOOL failed;            /* the last statement ended with an error */
};

static WCHAR *strip_quotes( WCHAR *str )
{
    size_t len = wcslen( str );
    if (len >= 2 && (str[0] == '\'' || str[0] == '"') && str[len - 1] == str[0])
    {
        str[len - 1] = 0;
        str++;
    }
    return str;
}

static BOOL is_space( WCHAR c )
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Split one statement into words.  Both quote characters delimit a single
 * word (-ArgumentList is usually written with single quotes); an unquoted
 * '|' is a word of its own so pipelines can be split afterwards. */
static int tokenize( WCHAR *cmd, WCHAR **argv, int max )
{
    int argc = 0;
    WCHAR *p = cmd;

    while (*p && argc < max)
    {
        while (is_space( *p )) p++;
        if (!*p) break;
        if (*p == '"' || *p == '\'')
        {
            WCHAR quote = *p;
            argv[argc++] = ++p;
            while (*p && *p != quote) p++;
        }
        else if (*p == '|')
        {
            argv[argc++] = p++;
            if (*p) { *p++ = 0; continue; }
            break;
        }
        else
        {
            argv[argc++] = p;
            while (*p && !is_space( *p ) && *p != '|') p++;
            if (*p == '|') continue;
        }
        if (*p) *p++ = 0;
    }
    return argc;
}

static BOOL is_start_process( const WCHAR *word )
{
    return !wcsicmp( word, L"Start-Process" ) || !wcsicmp( word, L"start" );
}

static void wait_process( struct script *s, HANDLE process )
{
    DWORD code = 0;

    WaitForSingleObject( process, INFINITE );
    GetExitCodeProcess( process, &code );
    WINE_TRACE( "process %p exited with %lu\n", process, code );
    if (code && !s->failure) s->failure = code;
}

static void wait_all( struct script *s )
{
    unsigned int i;

    for (i = 0; i < s->count; i++)
    {
        wait_process( s, s->procs[i] );
        CloseHandle( s->procs[i] );
    }
    s->count = 0;
}

/* Start-Process [-FilePath] <file> [-ArgumentList <args>] [-Verb <verb>]
 * [-WindowStyle <style>] [-WorkingDirectory <dir>] [-Wait] [-PassThru]
 * [-NoNewWindow].  Returns -1 for a form this subset does not understand;
 * nothing is started then. */
static int start_process( struct script *s, int argc, WCHAR *argv[], int i )
{
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    WCHAR *file = NULL, *verb = NULL, *params = NULL, *dir = NULL;
    BOOL wait = FALSE;
    int show = SW_SHOWNORMAL;

    for (i = i + 1; i < argc; i++)
    {
        if (!wcsicmp( argv[i], L"-FilePath" ) && i + 1 < argc)
            file = strip_quotes( argv[++i] );
        else if (!wcsicmp( argv[i], L"-ArgumentList" ) && i + 1 < argc)
            params = strip_quotes( argv[++i] );
        else if (!wcsicmp( argv[i], L"-WorkingDirectory" ) && i + 1 < argc)
            dir = strip_quotes( argv[++i] );
        else if (!wcsicmp( argv[i], L"-Verb" ) && i + 1 < argc)
            verb = strip_quotes( argv[++i] );
        else if (!wcsicmp( argv[i], L"-WindowStyle" ) && i + 1 < argc)
        {
            i++;
            if (!wcsicmp( argv[i], L"hidden" )) show = SW_HIDE;
            else if (!wcsicmp( argv[i], L"minimized" )) show = SW_SHOWMINIMIZED;
            else if (!wcsicmp( argv[i], L"maximized" )) show = SW_SHOWMAXIMIZED;
        }
        else if (!wcsicmp( argv[i], L"-Wait" ))
            wait = TRUE;
        else if (!wcsicmp( argv[i], L"-PassThru" ) || !wcsicmp( argv[i], L"-NoNewWindow" ))
            continue;   /* the handle is kept in any case; there is no console to share */
        else if (argv[i][0] != '-' && !file)
            file = strip_quotes( argv[i] );
        else
        {
            WINE_FIXME( "unsupported Start-Process parameter %s\n", wine_dbgstr_w(argv[i]) );
            return -1;
        }
    }
    if (!file) return -1;

    /* Processes are not restricted under Wine, so an elevation request
     * reduces to a plain launch. */
    if (verb && wcsicmp( verb, L"runas" )) sei.lpVerb = verb;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = file;
    sei.lpParameters = params;
    sei.lpDirectory = dir;
    sei.nShow = show;

    WINE_TRACE( "starting %s params %s verb %s show %d wait %d\n", wine_dbgstr_w(file),
                wine_dbgstr_w(params), wine_dbgstr_w(verb), show, wait );

    if (!ShellExecuteExW( &sei ))
    {
        WINE_WARN( "failed to start %s, error %lu\n", wine_dbgstr_w(file), GetLastError() );
        if (!s->failure) s->failure = 1;
        return 1;
    }
    s->started = TRUE;
    if (sei.hProcess)
    {
        if (wait)
        {
            wait_process( s, sei.hProcess );
            CloseHandle( sei.hProcess );
        }
        else if (s->count < ARRAY_SIZE(s->procs))
            s->procs[s->count++] = sei.hProcess;
        else
            CloseHandle( sei.hProcess );
    }
    return 0;
}

/* New-Item -ItemType Directory [-Path] <path> [-Force]: installers create
 * the directory their /LOG= file goes to, and Inno Setup aborts when it is
 * missing.  Other item types are not created. */
static void new_item( int argc, WCHAR *argv[], int i )
{
    WCHAR *path = NULL, *type = NULL, full[1024];
    int ret;

    for (i = i + 1; i < argc; i++)
    {
        if (!wcsicmp( argv[i], L"-ItemType" ) && i + 1 < argc)
            type = strip_quotes( argv[++i] );
        else if (!wcsicmp( argv[i], L"-Path" ) && i + 1 < argc)
            path = strip_quotes( argv[++i] );
        else if (argv[i][0] != '-' && !path)
            path = strip_quotes( argv[i] );
    }
    if (!path || !type || wcsicmp( type, L"Directory" ))
    {
        WINE_FIXME( "not creating %s of type %s\n", wine_dbgstr_w(path), wine_dbgstr_w(type) );
        return;
    }
    if (!GetFullPathNameW( path, ARRAY_SIZE(full), full, NULL )) return;
    ret = SHCreateDirectoryExW( NULL, full, NULL );
    WINE_TRACE( "creating directory %s: %d\n", wine_dbgstr_w(full), ret );
}

enum value_type { VAL_NUMBER, VAL_STRING, VAL_VERSION };

struct value
{
    enum value_type type;
    LONG number;
    WCHAR string[256];
};

static const WCHAR *skip_space( const WCHAR *p )
{
    while (is_space( *p )) p++;
    return p;
}

/* A case-insensitive identifier that is not the start of a longer one. */
static BOOL match_word( const WCHAR **p, const WCHAR *word )
{
    size_t len = wcslen( word );
    WCHAR next = (*p)[len];

    if (wcsnicmp( *p, word, len )) return FALSE;
    if (iswalnum( next ) || next == '_' || next == '-') return FALSE;
    *p += len;
    return TRUE;
}

/* A System.Version, or one of its members after a '.'. */
static BOOL parse_version_members( const WCHAR **p, struct value *v )
{
    static const WCHAR *fields[] = { L"Major", L"Minor", L"Build", L"Revision" };
    unsigned int i;

    v->type = VAL_VERSION;
    if (**p != '.') return TRUE;
    (*p)++;
    for (i = 0; i < ARRAY_SIZE(fields); i++)
    {
        if (!match_word( p, fields[i] )) continue;
        v->type = VAL_NUMBER;
        v->number = ps_version[i];
        return TRUE;
    }
    if (match_word( p, L"ToString" ) && (*p)[0] == '(' && (*p)[1] == ')')
    {
        *p += 2;
        v->type = VAL_STRING;
        swprintf( v->string, ARRAY_SIZE(v->string), L"%ld.%ld.%ld.%ld",
                  ps_version[0], ps_version[1], ps_version[2], ps_version[3] );
        return TRUE;
    }
    return FALSE;
}

/* A quoted string, a decimal number, or one of the version values. */
static BOOL parse_operand( const WCHAR **p, struct value *v )
{
    const WCHAR *s = *p;
    unsigned int len = 0;

    if (*s == '\'' || *s == '"')
    {
        WCHAR quote = *s++;

        v->type = VAL_STRING;
        for (;;)
        {
            if (!*s) return FALSE;
            if (*s == quote)
            {
                if (s[1] != quote) break;
                s++;    /* a doubled quote is a literal one */
            }
            /* no variable expansion or escapes in double-quoted strings */
            else if (quote == '"' && (*s == '$' || *s == '`')) return FALSE;
            if (len == ARRAY_SIZE(v->string) - 1) return FALSE;
            v->string[len++] = *s++;
        }
        v->string[len] = 0;
        s++;
    }
    else if (iswdigit( *s ))
    {
        v->type = VAL_NUMBER;
        v->number = 0;
        while (iswdigit( *s ))
        {
            if (v->number > 100000000) return FALSE;
            v->number = v->number * 10 + (*s++ - '0');
        }
        if (iswalnum( *s ) || *s == '.') return FALSE;
    }
    else if (*s == '$')
    {
        s++;
        if (match_word( &s, L"PSVersionTable" ))
        {
            if (*s++ != '.' || !match_word( &s, L"PSVersion" )) return FALSE;
        }
        else if (match_word( &s, L"Host" ))
        {
            if (*s++ != '.' || !match_word( &s, L"Version" )) return FALSE;
        }
        else return FALSE;
        if (!parse_version_members( &s, v )) return FALSE;
    }
    else if (!wcsnicmp( s, L"(Get-Host).", 11 ))
    {
        s += 11;
        if (!match_word( &s, L"Version" ) || !parse_version_members( &s, v )) return FALSE;
    }
    else return FALSE;

    *p = s;
    return TRUE;
}

static void value_to_string( const struct value *v, WCHAR *buf, size_t size )
{
    switch (v->type)
    {
    case VAL_NUMBER:
        swprintf( buf, size, L"%ld", v->number );
        break;
    case VAL_STRING:
        lstrcpynW( buf, v->string, size );
        break;
    case VAL_VERSION:
        swprintf( buf, size, L"%ld.%ld.%ld.%ld",
                  ps_version[0], ps_version[1], ps_version[2], ps_version[3] );
        break;
    }
}

/* The -f operator with plain {N} items; alignment and format strings are not
 * supported. */
static BOOL format_string( struct value *v, const struct value *args, unsigned int count )
{
    WCHAR result[256], arg[256];
    const WCHAR *f = v->string;
    size_t len = 0, n;

    while (*f)
    {
        if ((f[0] == '{' && f[1] == '{') || (f[0] == '}' && f[1] == '}'))
        {
            arg[0] = *f;
            arg[1] = 0;
            f += 2;
        }
        else if (*f == '{')
        {
            unsigned int index = 0;

            if (!iswdigit( *++f )) return FALSE;
            while (iswdigit( *f )) index = index * 10 + (*f++ - '0');
            if (*f++ != '}' || index >= count) return FALSE;
            value_to_string( &args[index], arg, ARRAY_SIZE(arg) );
        }
        else if (*f == '}') return FALSE;
        else
        {
            arg[0] = *f++;
            arg[1] = 0;
        }
        n = wcslen( arg );
        if (len + n >= ARRAY_SIZE(result)) return FALSE;
        memcpy( result + len, arg, n * sizeof(WCHAR) );
        len += n;
    }
    result[len] = 0;
    wcscpy( v->string, result );
    return TRUE;
}

/* A statement that is a value: an operand, optionally formatted with
 * "-f <operand>, <operand>, ...".  The whole statement must be consumed. */
static BOOL parse_expression( const WCHAR *text, struct value *v )
{
    struct value args[16];
    unsigned int count = 0;
    const WCHAR *p = skip_space( text );

    if (!parse_operand( &p, v )) return FALSE;
    p = skip_space( p );
    if (p[0] == '-' && (p[1] == 'f' || p[1] == 'F') && is_space( p[2] ))
    {
        if (v->type != VAL_STRING) return FALSE;
        p = skip_space( p + 2 );
        for (;;)
        {
            if (count == ARRAY_SIZE(args) || !parse_operand( &p, &args[count++] )) return FALSE;
            p = skip_space( p );
            if (*p != ',') break;
            p = skip_space( p + 1 );
        }
        if (!format_string( v, args, count )) return FALSE;
    }
    return !*p;
}

void write_output( const WCHAR *text )
{
    HANDLE out = GetStdHandle( STD_OUTPUT_HANDLE );
    DWORD mode, written, len = wcslen( text );
    UINT cp;
    char *buf;
    int size;

    if (GetConsoleMode( out, &mode ))
    {
        WriteConsoleW( out, text, len, &written, NULL );
        return;
    }
    /* redirected output uses the console output code page, like PowerShell */
    if (!(cp = GetConsoleOutputCP())) cp = GetOEMCP();
    size = WideCharToMultiByte( cp, 0, text, len, NULL, 0, NULL, NULL );
    if (!(buf = malloc( size ))) return;
    WideCharToMultiByte( cp, 0, text, len, buf, size, NULL, NULL );
    WriteFile( out, buf, size, &written, NULL );
    free( buf );
}

/* PowerShell's default output formatting: numbers and strings on a line of
 * their own, a System.Version as a table. */
static void output_value( const struct value *v )
{
    WCHAR buf[512];

    if (v->type == VAL_VERSION)
        swprintf( buf, ARRAY_SIZE(buf),
                  L"\r\nMajor  Minor  Build  Revision\r\n"
                  L"-----  -----  -----  --------\r\n"
                  L"%-5ld  %-5ld  %-5ld  %-8ld\r\n\r\n\r\n",
                  ps_version[0], ps_version[1], ps_version[2], ps_version[3] );
    else
    {
        value_to_string( v, buf, ARRAY_SIZE(buf) - 2 );
        wcscat( buf, L"\r\n" );
    }
    write_output( buf );
}

/* A parameter name, which PowerShell accepts shortened to an unambiguous prefix. */
static BOOL is_param( const WCHAR *word, const WCHAR *name, size_t min_len )
{
    size_t len = wcslen( word );

    return len >= min_len && len <= wcslen( name ) && !wcsnicmp( word, name, len );
}

struct tree_size
{
    ULONGLONG sum;      /* bytes in the files */
    ULONGLONG files;
    BOOL any;           /* something was listed, a file or a directory */
};

/* What Get-ChildItem lists below a directory: hidden entries only with -Force,
 * and nothing below a hidden directory.  Links to directories are listed but
 * not followed. */
static void measure_directory( const WCHAR *dir, BOOL recurse, BOOL force, struct tree_size *size )
{
    size_t len = wcslen( dir );
    WIN32_FIND_DATAW data;
    HANDLE find;
    WCHAR *path;

    if (!(path = malloc( (len + 3) * sizeof(WCHAR) ))) return;
    wcscpy( path, dir );
    wcscpy( path + len, L"\\*" );
    find = FindFirstFileW( path, &data );
    free( path );
    if (find == INVALID_HANDLE_VALUE) return;

    do
    {
        if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
        if (!force && (data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
        size->any = TRUE;
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            size->files++;
            size->sum += ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        }
        else if (recurse && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            if (!(path = malloc( (len + wcslen( data.cFileName ) + 2) * sizeof(WCHAR) ))) continue;
            wcscpy( path, dir );
            path[len] = '\\';
            wcscpy( path + len + 1, data.cFileName );
            measure_directory( path, recurse, force, size );
            free( path );
        }
    } while (FindNextFileW( find, &data ));
    FindClose( find );
}

/* Get-ChildItem [-Recurse] [-Force] [-Path] <path> | Measure-Object -Sum [-Property] Length,
 * followed by "| Select-Object -ExpandProperty Sum" or wrapped as "( ... ).Sum";
 * Count instead of Sum gives the number of files, and without either the
 * measurement is written as a list.  Returns FALSE, without running anything,
 * for every other statement. */
static BOOL run_size_query( struct script *s, const WCHAR *stmt )
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    struct tree_size size = { 0 };
    BOOL recurse = FALSE, force = FALSE, sum = FALSE, length = FALSE, ret = FALSE;
    const WCHAR *member = NULL;
    WCHAR *copy, *text, *path = NULL, *tok[32], buf[160];
    int n, i = 0;
    size_t len;

    if (!(copy = wcsdup( stmt ))) return FALSE;
    text = copy;
    len = wcslen( text );
    while (len && is_space( text[len - 1] )) text[--len] = 0;

    if (text[0] == '(')
    {
        if (len > 5 && !wcsicmp( text + len - 5, L").Sum" )) member = L"Sum";
        else if (len > 7 && !wcsicmp( text + len - 7, L").Count" )) member = L"Count";
        else goto done;
        text[len - wcslen( member ) - 2] = 0;
        text++;
    }

    n = tokenize( text, tok, ARRAY_SIZE(tok) );
    if (n == ARRAY_SIZE(tok)) goto done;

    /* Get-ChildItem */
    if (i >= n || (wcsicmp( tok[i], L"Get-ChildItem" ) && wcsicmp( tok[i], L"gci" )
                   && wcsicmp( tok[i], L"ls" ) && wcsicmp( tok[i], L"dir" ))) goto done;
    for (i++; i < n && wcscmp( tok[i], L"|" ); i++)
    {
        if (is_param( tok[i], L"-Recurse", 2 )) recurse = TRUE;
        else if (is_param( tok[i], L"-Force", 3 )) force = TRUE;
        else if (is_param( tok[i], L"-Path", 2 ) || is_param( tok[i], L"-LiteralPath", 2 ))
        {
            if (path || ++i >= n || !wcscmp( tok[i], L"|" )) goto done;
            path = tok[i];
        }
        else if (tok[i][0] == '-' || path) goto done;
        else path = tok[i];
    }
    if (!path || i++ >= n) goto done;

    /* Measure-Object */
    if (i >= n || (wcsicmp( tok[i], L"Measure-Object" ) && wcsicmp( tok[i], L"measure" ))) goto done;
    for (i++; i < n && wcscmp( tok[i], L"|" ); i++)
    {
        if (is_param( tok[i], L"-Sum", 2 )) sum = TRUE;
        else if (is_param( tok[i], L"-Property", 2 ))
        {
            if (length || ++i >= n || wcsicmp( tok[i], L"Length" )) goto done;
            length = TRUE;
        }
        else if (!length && !wcsicmp( tok[i], L"Length" )) length = TRUE;
        else goto done;
    }
    if (!sum || !length) goto done;

    /* Select-Object -ExpandProperty */
    if (!member && i >= n) member = L"";  /* the measurement itself, as a list */
    else if (!member)
    {
        if (++i + 3 != n) goto done;
        if (wcsicmp( tok[i], L"Select-Object" ) && wcsicmp( tok[i], L"select" )) goto done;
        if (!is_param( tok[i + 1], L"-ExpandProperty", 4 )) goto done;
        if (!wcsicmp( tok[i + 2], L"Sum" )) member = L"Sum";
        else if (!wcsicmp( tok[i + 2], L"Count" )) member = L"Count";
        else goto done;
    }
    else if (i != n) goto done;

    ret = TRUE;
    len = wcslen( path );
    while (len > 3 && (path[len - 1] == '\\' || path[len - 1] == '/')) path[--len] = 0;
    WINE_TRACE( "size of %s, recurse %d, force %d\n", wine_dbgstr_w(path), recurse, force );

    /* a path that does not exist gives no output and no error */
    if (GetFileAttributesExW( path, GetFileExInfoStandard, &info ))
    {
        if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            measure_directory( path, recurse, force, &size );
        else
        {
            size.any = TRUE;
            size.files = 1;
            size.sum = ((ULONGLONG)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        }
    }

    if (size.files)
    {
        if (!*member)
            swprintf( buf, ARRAY_SIZE(buf), L"\r\n\r\nCount    : %I64u\r\nAverage  : \r\nSum      : %I64u\r\n"
                      L"Maximum  : \r\nMinimum  : \r\nProperty : Length\r\n\r\n\r\n\r\n", size.files, size.sum );
        else
            swprintf( buf, ARRAY_SIZE(buf), L"%I64u\r\n", !wcscmp( member, L"Sum" ) ? size.sum : size.files );
        write_output( buf );
        s->printed = TRUE;
    }
    else if (size.any)
    {
        /* only directories: Measure-Object finds no Length to add up */
        fputws( L"Measure-Object : The property \"Length\" cannot be found in the input for any objects.\n", stderr );
        s->failed = TRUE;
    }
    else s->executed = TRUE;

done:
    free( copy );
    return ret;
}

struct output
{
    WCHAR *text;
    size_t len, size;
};

static BOOL append_line( struct output *out, const WCHAR *str )
{
    size_t len = wcslen( str );

    if (out->len + len + 3 > out->size)
    {
        size_t size = max( out->size * 2, out->len + len + 256 );
        WCHAR *text = realloc( out->text, size * sizeof(WCHAR) );

        if (!text) return FALSE;
        out->text = text;
        out->size = size;
    }
    memcpy( out->text + out->len, str, len * sizeof(WCHAR) );
    wcscpy( out->text + out->len + len, L"\r\n" );
    out->len += len + 2;
    return TRUE;
}

enum query_status
{
    QUERY_OK,           /* the values, possibly none, are in the output */
    QUERY_ERROR,        /* the command failed */
    QUERY_NO_PROPERTY,  /* the command ran, but an object has no such property */
    QUERY_UNSUPPORTED,  /* a value this subset cannot format */
};

/* One value the way PowerShell writes it on a line of its own.  Numbers with
 * a fraction depend on the locale and are left out. */
static BOOL append_scalar( struct output *out, const VARIANT *v, CIMTYPE type )
{
    WCHAR buf[32];

    switch (V_VT(v))
    {
    case VT_BSTR:
        return append_line( out, V_BSTR(v) ? V_BSTR(v) : L"" );
    case VT_BOOL:
        return append_line( out, V_BOOL(v) ? L"True" : L"False" );
    case VT_UI1:
        swprintf( buf, ARRAY_SIZE(buf), L"%u", V_UI1(v) );
        break;
    case VT_I1:
        swprintf( buf, ARRAY_SIZE(buf), L"%d", V_I1(v) );
        break;
    case VT_I2:
        swprintf( buf, ARRAY_SIZE(buf), L"%d", V_I2(v) );
        break;
    case VT_UI2:
        swprintf( buf, ARRAY_SIZE(buf), L"%u", V_UI2(v) );
        break;
    case VT_I4:
        if (type == CIM_UINT32) swprintf( buf, ARRAY_SIZE(buf), L"%lu", V_UI4(v) );
        else swprintf( buf, ARRAY_SIZE(buf), L"%ld", V_I4(v) );
        break;
    case VT_UI4:
        swprintf( buf, ARRAY_SIZE(buf), L"%lu", V_UI4(v) );
        break;
    case VT_I8:
        swprintf( buf, ARRAY_SIZE(buf), L"%I64d", V_I8(v) );
        break;
    case VT_UI8:
        swprintf( buf, ARRAY_SIZE(buf), L"%I64u", V_UI8(v) );
        break;
    default:
        return FALSE;
    }
    return append_line( out, buf );
}

/* A property value: nothing for null, the elements of an array each on a
 * line.  Get-CimInstance turns a date into a DateTime, which is written in
 * the format of the locale; Get-WmiObject leaves the string as it is. */
static BOOL append_variant( struct output *out, VARIANT *v, CIMTYPE type, BOOL cim )
{
    VARTYPE vt = V_VT(v) & ~VT_ARRAY;
    LONG i, low, high;

    type &= ~CIM_FLAG_ARRAY;
    if (V_VT(v) == VT_NULL || V_VT(v) == VT_EMPTY) return TRUE;
    if (type == CIM_OBJECT || type == CIM_REFERENCE || (cim && type == CIM_DATETIME)) return FALSE;
    if (!(V_VT(v) & VT_ARRAY)) return append_scalar( out, v, type );

    if (FAILED(SafeArrayGetLBound( V_ARRAY(v), 1, &low ))
        || FAILED(SafeArrayGetUBound( V_ARRAY(v), 1, &high ))) return FALSE;
    for (i = low; i <= high; i++)
    {
        VARIANT elem;
        BOOL ret;

        VariantInit( &elem );
        if (FAILED(SafeArrayGetElement( V_ARRAY(v), &i, &V_BYREF(&elem) ))) return FALSE;
        V_VT(&elem) = vt;
        ret = append_scalar( out, &elem, type );
        VariantClear( &elem );
        if (!ret) return FALSE;
    }
    return TRUE;
}

/* The property of every object a WQL query returns. */
static enum query_status query_wmi( const WCHAR *cmd, const WCHAR *namespace, const WCHAR *query,
                                    const WCHAR *prop, BOOL cim, struct output *out )
{
    IWbemLocator *locator = NULL;
    IWbemServices *services = NULL;
    IEnumWbemClassObject *result = NULL;
    enum query_status status = QUERY_ERROR;
    BSTR path = NULL, wql = NULL, text = NULL;
    HRESULT hr, init;

    init = CoInitializeEx( NULL, COINIT_MULTITHREADED );
    CoInitializeSecurity( NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT,
                          RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL );

    hr = CoCreateInstance( &CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator,
                           (void **)&locator );
    if (hr != S_OK) goto done;
    if (!(path = SysAllocString( namespace )) || !(wql = SysAllocString( L"WQL" ))
        || !(text = SysAllocString( query ))) goto done;
    hr = IWbemLocator_ConnectServer( locator, path, NULL, NULL, NULL, 0, NULL, NULL, &services );
    if (hr != S_OK) goto done;
    hr = IWbemServices_ExecQuery( services, wql, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                  NULL, &result );
    if (hr != S_OK) goto done;

    status = QUERY_OK;
    for (;;)
    {
        IWbemClassObject *obj;
        CIMTYPE type = 0;
        ULONG count = 0;
        VARIANT v;

        hr = IEnumWbemClassObject_Next( result, WBEM_INFINITE, 1, &obj, &count );
        if (FAILED(hr)) status = QUERY_ERROR;
        if (hr != S_OK || !count) break;

        VariantInit( &v );
        if (FAILED(IWbemClassObject_Get( obj, prop, 0, &v, &type, NULL ))) status = QUERY_NO_PROPERTY;
        else if (!append_variant( out, &v, type, cim )) status = QUERY_UNSUPPORTED;
        VariantClear( &v );
        IWbemClassObject_Release( obj );
        if (status != QUERY_OK) break;
    }

done:
    if (status == QUERY_ERROR)
    {
        WINE_WARN( "query %s in %s failed, hr %#lx\n", wine_dbgstr_w(query), wine_dbgstr_w(namespace), hr );
        if (hr == WBEM_E_INVALID_CLASS) fwprintf( stderr, L"%s : Invalid class\n", cmd );
        else if (hr == WBEM_E_INVALID_NAMESPACE) fwprintf( stderr, L"%s : Invalid namespace\n", cmd );
        else if (hr == WBEM_E_INVALID_QUERY) fwprintf( stderr, L"%s : Invalid query\n", cmd );
        else fwprintf( stderr, L"%s : The query failed with error 0x%08lx\n", cmd, hr );
    }
    if (result) IEnumWbemClassObject_Release( result );
    if (services) IWbemServices_Release( services );
    if (locator) IWbemLocator_Release( locator );
    SysFreeString( path );
    SysFreeString( wql );
    SysFreeString( text );
    if (SUCCEEDED(init)) CoUninitialize();
    return status;
}

/* Get-CimInstance / Get-WmiObject [-ClassName] <class> [-Namespace <namespace>]
 * [-Filter <condition>], or -Query <query> in place of the class. */
static enum query_status wmi_property( int argc, WCHAR *argv[], const WCHAR *prop, BOOL cim,
                                       struct output *out )
{
    const WCHAR *class = NULL, *filter = NULL, *text = NULL, *ns = L"ROOT\\CIMV2";
    WCHAR *namespace, *query, *p;
    enum query_status status;
    size_t len;
    int i;

    for (i = 1; i < argc; i++)
    {
        const WCHAR **value;

        if (is_param( argv[i], L"-ClassName", 3 )) value = &class;
        else if (is_param( argv[i], L"-Namespace", 2 )) value = &ns;
        else if (is_param( argv[i], L"-Filter", 2 )) value = &filter;
        else if (is_param( argv[i], L"-Query", 6 )) value = &text;
        else if (argv[i][0] == '-' || class || text) return QUERY_UNSUPPORTED;
        else
        {
            class = argv[i];
            continue;
        }
        if (++i >= argc) return QUERY_UNSUPPORTED;
        *value = argv[i];
    }
    if (!class == !text || (text && filter)) return QUERY_UNSUPPORTED;

    len = wcslen( L"SELECT * FROM  WHERE " ) + 1;
    if (class) len += wcslen( class );
    if (filter) len += wcslen( filter );
    if (text) len += wcslen( text );
    if (!(namespace = wcsdup( ns ))) return QUERY_ERROR;
    if (!(query = malloc( len * sizeof(WCHAR) )))
    {
        free( namespace );
        return QUERY_ERROR;
    }
    for (p = namespace; *p; p++) if (*p == '/') *p = '\\';
    if (text) wcscpy( query, text );
    else if (filter) swprintf( query, len, L"SELECT * FROM %s WHERE %s", class, filter );
    else swprintf( query, len, L"SELECT * FROM %s", class );

    WINE_TRACE( "%s of %s in %s\n", wine_dbgstr_w(prop), wine_dbgstr_w(query), wine_dbgstr_w(namespace) );
    status = query_wmi( argv[0], namespace, query, prop, cim, out );
    free( namespace );
    free( query );
    return status;
}

/* The key behind a path of the registry provider: the drives HKLM: and HKCU:,
 * or a root key by name after "Registry::". */
LSTATUS open_registry_path( const WCHAR *path, HKEY *key )
{
    static const struct
    {
        const WCHAR *name;
        HKEY root;
    }
    drives[] =
    {
        { L"HKLM:", HKEY_LOCAL_MACHINE },
        { L"HKCU:", HKEY_CURRENT_USER },
    },
    roots[] =
    {
        { L"HKEY_LOCAL_MACHINE", HKEY_LOCAL_MACHINE },
        { L"HKLM", HKEY_LOCAL_MACHINE },
        { L"HKEY_CURRENT_USER", HKEY_CURRENT_USER },
        { L"HKCU", HKEY_CURRENT_USER },
        { L"HKEY_CLASSES_ROOT", HKEY_CLASSES_ROOT },
        { L"HKCR", HKEY_CLASSES_ROOT },
        { L"HKEY_USERS", HKEY_USERS },
        { L"HKU", HKEY_USERS },
        { L"HKEY_CURRENT_CONFIG", HKEY_CURRENT_CONFIG },
        { L"HKCC", HKEY_CURRENT_CONFIG },
    };
    static const WCHAR *providers[] = { L"Microsoft.PowerShell.Core\\Registry::", L"Registry::" };
    HKEY root = 0;
    WCHAR *subkey, *p;
    LSTATUS ret;
    unsigned int i;
    size_t len;

    for (i = 0; i < ARRAY_SIZE(providers); i++)
    {
        len = wcslen( providers[i] );
        if (wcsnicmp( path, providers[i], len )) continue;
        path += len;
        for (i = 0; i < ARRAY_SIZE(roots); i++)
        {
            len = wcslen( roots[i].name );
            if (wcsnicmp( path, roots[i].name, len )) continue;
            if (path[len] && path[len] != '\\' && path[len] != '/') continue;
            root = roots[i].root;
            path += len;
            break;
        }
        if (!root) return ERROR_PATH_NOT_FOUND;
        break;
    }
    for (i = 0; !root && i < ARRAY_SIZE(drives); i++)
    {
        len = wcslen( drives[i].name );
        if (wcsnicmp( path, drives[i].name, len )) continue;
        root = drives[i].root;
        path += len;
    }
    if (!root) return ERROR_PATH_NOT_FOUND;

    while (*path == '\\' || *path == '/') path++;
    if (!(subkey = wcsdup( path ))) return ERROR_OUTOFMEMORY;
    for (p = subkey; *p; p++) if (*p == '/') *p = '\\';
    ret = RegOpenKeyExW( root, subkey, 0, KEY_READ, key );
    free( subkey );
    return ret;
}

/* A registry value as the registry provider returns it: a string with its
 * variables expanded, a number, the strings or bytes each on a line. */
static enum query_status registry_value( HKEY key, const WCHAR *name, struct output *out )
{
    enum query_status status = QUERY_UNSUPPORTED;
    DWORD type, size = 0, i;
    WCHAR buf[32], *str, *expanded;
    BYTE *data;

    if (RegQueryValueExW( key, name, NULL, &type, NULL, &size )) return QUERY_NO_PROPERTY;
    if (!(data = calloc( 1, size + 2 * sizeof(WCHAR) ))) return QUERY_ERROR;
    if (RegQueryValueExW( key, name, NULL, &type, data, &size ))
    {
        free( data );
        return QUERY_ERROR;
    }
    str = (WCHAR *)data;

    switch (type)
    {
    case REG_SZ:
        if (append_line( out, str )) status = QUERY_OK;
        break;
    case REG_EXPAND_SZ:
        i = ExpandEnvironmentStringsW( str, NULL, 0 );
        if (!i || !(expanded = malloc( i * sizeof(WCHAR) ))) break;
        ExpandEnvironmentStringsW( str, expanded, i );
        if (append_line( out, expanded )) status = QUERY_OK;
        free( expanded );
        break;
    case REG_MULTI_SZ:
        status = QUERY_OK;
        for (; *str && status == QUERY_OK; str += wcslen( str ) + 1)
            if (!append_line( out, str )) status = QUERY_ERROR;
        break;
    case REG_DWORD:
        /* numbers with the top bit set are left out */
        if (size != sizeof(DWORD) || (LONG)*(DWORD *)data < 0) break;
        swprintf( buf, ARRAY_SIZE(buf), L"%lu", *(DWORD *)data );
        if (append_line( out, buf )) status = QUERY_OK;
        break;
    case REG_QWORD:
        if (size != sizeof(ULONGLONG) || (LONGLONG)*(ULONGLONG *)data < 0) break;
        swprintf( buf, ARRAY_SIZE(buf), L"%I64u", *(ULONGLONG *)data );
        if (append_line( out, buf )) status = QUERY_OK;
        break;
    case REG_BINARY:
        status = QUERY_OK;
        for (i = 0; i < size && status == QUERY_OK; i++)
        {
            swprintf( buf, ARRAY_SIZE(buf), L"%u", data[i] );
            if (!append_line( out, buf )) status = QUERY_ERROR;
        }
        break;
    }
    free( data );
    return status;
}

/* Get-ItemProperty [-Path] <key> [-Name <value>], or
 * Get-ItemPropertyValue [-Path] <key> [-Name] <value> when prop is NULL. */
static enum query_status registry_property( int argc, WCHAR *argv[], const WCHAR *prop,
                                            struct output *out )
{
    const WCHAR *path = NULL, *name = NULL;
    enum query_status status;
    HKEY key;
    int i;

    for (i = 1; i < argc; i++)
    {
        const WCHAR **value;

        if (is_param( argv[i], L"-Path", 2 ) || is_param( argv[i], L"-LiteralPath", 2 )) value = &path;
        else if (is_param( argv[i], L"-Name", 2 )) value = &name;
        else if (argv[i][0] == '-') return QUERY_UNSUPPORTED;
        else
        {
            if (!path) path = argv[i];
            else if (!name) name = argv[i];
            else return QUERY_UNSUPPORTED;
            continue;
        }
        if (*value || ++i >= argc) return QUERY_UNSUPPORTED;
        *value = argv[i];
    }
    if (!path) return QUERY_UNSUPPORTED;
    if (!prop)
    {
        if (!(prop = name)) return QUERY_UNSUPPORTED;
    }
    else
    {
        /* the object holds the values, with -Name only that one, and the
         * members the provider adds */
        static const WCHAR *added[] = { L"PSPath", L"PSParentPath", L"PSChildName", L"PSDrive", L"PSProvider" };

        if (name && wcsicmp( name, prop )) return QUERY_UNSUPPORTED;
        for (i = 0; i < ARRAY_SIZE(added); i++) if (!wcsicmp( prop, added[i] )) return QUERY_UNSUPPORTED;
    }

    WINE_TRACE( "%s of %s\n", wine_dbgstr_w(prop), wine_dbgstr_w(path) );
    if (open_registry_path( path, &key ))
    {
        fwprintf( stderr, L"%s : Cannot find path '%s' because it does not exist.\n", argv[0], path );
        return QUERY_ERROR;
    }
    status = registry_value( key, prop, out );
    RegCloseKey( key );
    /* asking for a value by name fails when it is missing, a member is just empty */
    if (status == QUERY_NO_PROPERTY && name)
    {
        fwprintf( stderr, L"%s : Property %s does not exist at path %s.\n", argv[0], name, path );
        status = QUERY_ERROR;
    }
    return status;
}

static BOOL is_identifier( const WCHAR *str )
{
    if (!*str) return FALSE;
    for (; *str; str++) if (!iswalnum( *str ) && *str != '_') return FALSE;
    return TRUE;
}

/* One property of the objects a command returns: "( <command> ).<property>"
 * or "<command> | Select-Object -ExpandProperty <property>", where the command
 * is Get-CimInstance or Get-WmiObject with a class, or Get-ItemProperty with a
 * registry key; also Get-ItemPropertyValue.  Each value is written on a line
 * of its own; an error goes to stderr.  Returns FALSE, without writing
 * anything, for every other statement. */
static BOOL run_property_query( struct script *s, const WCHAR *stmt )
{
    enum query_status status = QUERY_UNSUPPORTED;
    struct output out = { 0 };
    WCHAR *copy, *text, *prop = NULL, *tok[32];
    BOOL member = FALSE, wmi = FALSE;
    int n, argc;
    size_t len;

    if (!(copy = wcsdup( stmt ))) return FALSE;
    text = copy;
    len = wcslen( text );
    while (len && is_space( text[len - 1] )) text[--len] = 0;

    if (text[0] == '(')
    {
        WCHAR *p = text + 1, quote = 0;
        int depth = 1;

        for (; *p; p++)
        {
            if (quote) { if (*p == quote) quote = 0; }
            else if (*p == '\'' || *p == '"') quote = *p;
            else if (*p == '(') depth++;
            else if (*p == ')' && !--depth) break;
        }
        if (p[0] != ')' || p[1] != '.') goto done;
        *p = 0;
        prop = strip_quotes( p + 2 );
        if (!is_identifier( prop )) goto done;
        member = TRUE;
        text++;
    }

    n = tokenize( text, tok, ARRAY_SIZE(tok) );
    if (!n || n == ARRAY_SIZE(tok)) goto done;
    for (argc = 0; argc < n && wcscmp( tok[argc], L"|" ); argc++) ;
    if (member)
    {
        if (argc != n) goto done;
    }
    else if (argc != n)
    {
        if (argc + 4 != n) goto done;
        if (wcsicmp( tok[argc + 1], L"Select-Object" ) && wcsicmp( tok[argc + 1], L"select" )) goto done;
        if (!is_param( tok[argc + 2], L"-ExpandProperty", 4 )) goto done;
        prop = tok[argc + 3];
        if (!is_identifier( prop )) goto done;
    }

    if (!wcsicmp( tok[0], L"Get-CimInstance" ) || !wcsicmp( tok[0], L"gcim" ))
    {
        wmi = TRUE;
        if (prop) status = wmi_property( argc, tok, prop, TRUE, &out );
    }
    else if (!wcsicmp( tok[0], L"Get-WmiObject" ) || !wcsicmp( tok[0], L"gwmi" ))
    {
        wmi = TRUE;
        if (prop) status = wmi_property( argc, tok, prop, FALSE, &out );
    }
    else if (!wcsicmp( tok[0], L"Get-ItemProperty" ) || !wcsicmp( tok[0], L"gp" ))
    {
        if (prop) status = registry_property( argc, tok, prop, &out );
    }
    else if (!wcsicmp( tok[0], L"Get-ItemPropertyValue" ) || !wcsicmp( tok[0], L"gpv" ))
    {
        if (!prop) status = registry_property( argc, tok, NULL, &out );
    }

    switch (status)
    {
    case QUERY_NO_PROPERTY:
        /* a member that does not exist is null; Select-Object reports it, but
         * not for a WMI instance */
        if (member || wmi) break;
        fwprintf( stderr, L"Select-Object : Property \"%s\" cannot be found.\n", prop );
        s->failed = TRUE;
        break;
    case QUERY_ERROR:
        /* the error is written by the command; taking a member of the null it
         * leaves behind succeeds */
        if (!member) s->failed = TRUE;
        break;
    case QUERY_OK:
        if (!out.len) break;
        write_output( out.text );
        s->printed = TRUE;
        break;
    case QUERY_UNSUPPORTED:
        break;
    }
    if (status != QUERY_UNSUPPORTED && !s->failed && !out.len) s->executed = TRUE;

done:
    free( out.text );
    free( copy );
    return status != QUERY_UNSUPPORTED;
}

/* One pipeline segment: an optional "$var =" / "$var +=" followed by the
 * command and its parameters, already split into words. */
static void run_command( struct script *s, int argc, WCHAR *argv[] )
{
    WCHAR *cmd;
    int i = 0;

    if (argc >= 3 && argv[0][0] == '$' && (!wcscmp( argv[1], L"=" ) || !wcscmp( argv[1], L"+=" )))
        i = 2;
    if (i >= argc) return;

    cmd = strip_quotes( argv[i] );
    if (is_start_process( cmd ))
    {
        if (start_process( s, argc, argv, i ) < 0) s->skipped = TRUE;
    }
    else if (!wcsicmp( cmd, L"Wait-Process" ))
        wait_all( s );
    else if (!wcsicmp( cmd, L"New-Item" ))
        new_item( argc, argv, i );
    else
    {
        WINE_TRACE( "skipping %s\n", wine_dbgstr_w(cmd) );
        s->skipped = TRUE;
    }
}

/* One statement: a value to write out, or commands split at unquoted '|'
 * into pipeline segments. */
static void run_statement( struct script *s, WCHAR *stmt )
{
    struct value value;
    WCHAR *tok[64];
    int n, i, start = 0;

    s->failed = FALSE;
    if (parse_expression( stmt, &value ))
    {
        WINE_TRACE( "value %s\n", wine_dbgstr_w(stmt) );
        output_value( &value );
        s->printed = TRUE;
        return;
    }
    if (run_size_query( s, stmt )) return;
    if (run_property_query( s, stmt )) return;

    n = tokenize( stmt, tok, ARRAY_SIZE(tok) );
    for (i = 0; i <= n; i++)
    {
        if (i < n && wcscmp( tok[i], L"|" )) continue;
        if (i > start) run_command( s, i - start, tok + start );
        start = i + 1;
    }
}

/* The body of a script that is a single "& { ... }" invocation, as in
 * powershell -Command "& { ... }"; NULL for anything else. */
static WCHAR *script_block_body( WCHAR *text )
{
    WCHAR *p = (WCHAR *)skip_space( text ), *body, quote = 0;
    int depth = 0;

    if (*p++ != '&') return NULL;
    p = (WCHAR *)skip_space( p );
    if (*p != '{') return NULL;
    body = p + 1;
    for (; *p; p++)
    {
        if (quote) { if (*p == quote) quote = 0; }
        else if (*p == '\'' || *p == '"') quote = *p;
        else if (*p == '{') depth++;
        else if (*p == '}' && !--depth) break;
    }
    if (!*p || *skip_space( p + 1 )) return NULL;
    *p = 0;
    return body;
}

/* Statements end at an unquoted ';' or newline; '#' starts a comment line. */
static void run_script( struct script *s, WCHAR *text )
{
    WCHAR *p = text, *stmt, *body;

    if ((body = script_block_body( text )))
    {
        run_script( s, body );
        return;
    }

    while (*p)
    {
        WCHAR quote = 0;

        stmt = p;
        while (*p && (quote || (*p != ';' && *p != '\n')))
        {
            if (quote) { if (*p == quote) quote = 0; }
            else if (*p == '\'' || *p == '"') quote = *p;
            p++;
        }
        if (*p) *p++ = 0;
        while (is_space( *stmt )) stmt++;
        if (*stmt && *stmt != '#') run_statement( s, stmt );
    }
}

static int script_result( struct script *s )
{
    unsigned int i;

    /* Processes nobody waited for keep running, as they would in PowerShell. */
    for (i = 0; i < s->count; i++) CloseHandle( s->procs[i] );
    s->count = 0;

    /* A command we did not execute must not report success: installers use
     * these as yes/no probes, and a blanket 0 traps them in impossible states
     * (e.g. "app is running, close it"). */
    if (s->started) return s->failure;
    /* Like PowerShell, report whether the last statement succeeded. */
    if (s->failed) return 1;
    /* Values alone count only if nothing else in the script was skipped. */
    if ((s->printed || s->executed) && !s->skipped) return 0;
    return 1;
}

/* Read a -File script: UTF-16LE or UTF-8 with BOM, otherwise UTF-8 and, if
 * that does not decode, the ANSI code page. */
static WCHAR *read_script( const WCHAR *path )
{
    HANDLE file;
    DWORD size, read = 0, len;
    char *data;
    WCHAR *text;

    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE)
    {
        WINE_WARN( "cannot open %s, error %lu\n", wine_dbgstr_w(path), GetLastError() );
        return NULL;
    }
    size = GetFileSize( file, NULL );
    if (size == INVALID_FILE_SIZE || !(data = malloc( size + 2 )))
    {
        CloseHandle( file );
        return NULL;
    }
    ReadFile( file, data, size, &read, NULL );
    CloseHandle( file );

    if (read >= 2 && (BYTE)data[0] == 0xff && (BYTE)data[1] == 0xfe)
    {
        if (!(text = malloc( read )))
        {
            free( data );
            return NULL;
        }
        memcpy( text, data + 2, read - 2 );
        text[(read - 2) / sizeof(WCHAR)] = 0;
    }
    else
    {
        const char *src = data;
        UINT cp = CP_UTF8;

        if (read >= 3 && !memcmp( data, "\xef\xbb\xbf", 3 ))
        {
            src += 3;
            read -= 3;
        }
        len = MultiByteToWideChar( CP_UTF8, MB_ERR_INVALID_CHARS, src, read, NULL, 0 );
        if (!len && read)
        {
            cp = CP_ACP;
            len = MultiByteToWideChar( cp, 0, src, read, NULL, 0 );
        }
        if (!(text = malloc( (len + 1) * sizeof(WCHAR) )))
        {
            free( data );
            return NULL;
        }
        MultiByteToWideChar( cp, 0, src, read, text, len );
        text[len] = 0;
    }
    free( data );
    return text;
}

int __cdecl wmain(int argc, WCHAR *argv[])
{
    struct script script = { 0 };
    int i, code;

    WINE_FIXME("stub.\n");
    for (i = 0; i < argc; i++)
        WINE_FIXME("argv[%d] %s\n", i, wine_dbgstr_w(argv[i]));

    for (i = 1; i < argc; i++)
    {
        /* switches that do not take an argument */
        if (!wcsicmp( argv[i], L"-NoProfile" ) || !wcsicmp( argv[i], L"-NoLogo" )
            || !wcsicmp( argv[i], L"-NonInteractive" ) || !wcsicmp( argv[i], L"-NoExit" )
            || !wcsicmp( argv[i], L"-Sta" ) || !wcsicmp( argv[i], L"-Mta" ))
            continue;
        /* switches whose argument does not start the command */
        if ((!wcsicmp( argv[i], L"-InputFormat" ) || !wcsicmp( argv[i], L"-OutputFormat" )
             || !wcsicmp( argv[i], L"-ExecutionPolicy" ) || !wcsicmp( argv[i], L"-WindowStyle" ))
            && i + 1 < argc)
        {
            i++;
            continue;
        }
        if ((!wcsicmp( argv[i], L"-command" ) || !wcsicmp( argv[i], L"-c" )) && i + 1 < argc)
        {
            if (!wcscmp( argv[i + 1], L"-" ))
            {
                char command[4096], *p;

                ++i;
                while (fgets(command, sizeof(command), stdin))
                {
                    WINE_FIXME("command %s.\n", debugstr_a(command));
                    p = command;
                    while (*p && !isspace(*p)) ++p;
                    *p = 0;
                    if (!stricmp(command, "exit"))
                        break;
                }
                return 0;
            }
            /* Parameter form: the shell already split the command into
             * words (powershell -Command Start-Process -FilePath <file> ...). */
            if (is_start_process( strip_quotes( argv[i + 1] ) ))
                run_command( &script, argc - i - 1, argv + i + 1 );
            /* Inline form: the whole script sits in one argument. */
            else
            {
                if (run_interpreter( argv[i + 1], NULL, 0, NULL, FALSE, &code )) return code;
                run_script( &script, argv[i + 1] );
            }
            return script_result( &script );
        }
        if (!wcsicmp( argv[i], L"-File" ) && i + 1 < argc)
        {
            WCHAR *text = read_script( argv[i + 1] );

            if (!text) return 1;
            if (run_interpreter( text, argv[i + 1], argc - i - 2, argv + i + 2, TRUE, &code ))
            {
                free( text );
                return code;
            }
            run_script( &script, text );
            free( text );
            return script_result( &script );
        }
        if (argv[i][0] && (wcschr( L"$'\"(&", argv[i][0] ) || iswdigit( argv[i][0] )))
        {
            /* A bare script that starts with a value or an invocation:
             * powershell $PSVersionTable.PSVersion.Major.  PowerShell joins
             * the remaining arguments with spaces. */
            WCHAR *text;
            size_t len = 0;
            int j;

            for (j = i; j < argc; j++) len += wcslen( argv[j] ) + 1;
            if (!(text = malloc( len * sizeof(WCHAR) ))) return 1;
            text[0] = 0;
            for (j = i; j < argc; j++)
            {
                if (j > i) wcscat( text, L" " );
                wcscat( text, argv[j] );
            }
            if (run_interpreter( text, NULL, 0, NULL, FALSE, &code ))
            {
                free( text );
                return code;
            }
            run_script( &script, text );
            free( text );
            return script_result( &script );
        }
        if (argv[i][0] != '-')
        {
            /* A bare command: powershell Start-Process -FilePath <file> ... */
            run_command( &script, argc - i, argv + i );
            return script_result( &script );
        }
        /* -EncodedCommand, unknown switches: cannot run what follows */
        return 1;
    }
    return 0;
}
