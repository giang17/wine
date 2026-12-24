/*
 * Parser for the PowerShell subset
 *
 * Copyright 2026 Giang Nguyen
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

#include "script.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(powershell);

/* The parser accepts the part of the language the interpreter carries out
 * and fails on everything else; a script it fails on is left to the
 * line-by-line subset in main.c.  It never guesses: a construct that is not
 * listed here (script blocks, regular expression operators, format operator,
 * typed catch clauses, do/for loops, ...) makes the whole script fail. */

struct parser
{
    const WCHAR *p;
    const WCHAR *error;
    BOOL no_comma;      /* a comma ends the expression (method arguments, parameter defaults) */
};

static struct node *parse_statement( struct parser *ps );
static struct node *parse_statements( struct parser *ps, WCHAR close );
static struct node *parse_pipeline( struct parser *ps );
static struct node *parse_expr( struct parser *ps );
static struct node *parse_unary( struct parser *ps );
static struct node *parse_postfix( struct parser *ps );
static struct node *parse_argument( struct parser *ps );
static const WCHAR *scan_dq( const WCHAR *p );

static struct node *fail( struct parser *ps, const WCHAR *why )
{
    if (!ps->error)
    {
        ps->error = why;
        WINE_TRACE( "%s at %s\n", debugstr_w(why), debugstr_wn(ps->p, 40) );
    }
    return NULL;
}

static struct node *new_node( enum node_type type )
{
    struct node *n = ps_alloc( sizeof(*n) );
    n->type = type;
    return n;
}

static void add_child( struct node *n, struct node *child )
{
    if (!(n->count % 8)) n->list = realloc( n->list, (n->count + 8) * sizeof(*n->list) );
    n->list[n->count++] = child;
}

static struct node *const_node( struct psval *v )
{
    struct node *n = new_node( N_CONST );
    n->value = v;
    return n;
}

static BOOL is_blank( WCHAR c )
{
    return c == ' ' || c == '\t' || c == '\r' || c == 0xa0 || c == 0xfeff;
}

static BOOL is_ident( WCHAR c )
{
    return iswalnum( c ) || c == '_';
}

/* the characters that end a command or an expression statement */
static BOOL at_end( WCHAR c )
{
    return !c || c == '\n' || c == ';' || c == '|' || c == ')' || c == '}';
}

/* Blanks, line continuations and comments, but not line ends. */
static void skip_space( struct parser *ps )
{
    for (;;)
    {
        WCHAR c = *ps->p;

        if (is_blank( c )) ps->p++;
        else if (c == '`' && ps->p[1] == '\n') ps->p += 2;
        else if (c == '`' && ps->p[1] == '\r' && ps->p[2] == '\n') ps->p += 3;
        else if (c == '#') while (*ps->p && *ps->p != '\n') ps->p++;
        else if (c == '<' && ps->p[1] == '#')
        {
            const WCHAR *end = wcsstr( ps->p + 2, L"#>" );
            ps->p = end ? end + 2 : ps->p + wcslen( ps->p );
        }
        else break;
    }
}

static void skip_lines( struct parser *ps )
{
    for (;;)
    {
        skip_space( ps );
        if (*ps->p != '\n') break;
        ps->p++;
    }
}

static BOOL keyword( struct parser *ps, const WCHAR *word )
{
    size_t len = wcslen( word );
    WCHAR next;

    if (wcsnicmp( ps->p, word, len )) return FALSE;
    next = ps->p[len];
    if (is_ident( next ) || next == '-' || next == '.' || next == '\\' || next == ':') return FALSE;
    ps->p += len;
    return TRUE;
}

/* The end of a "$( ... )" whose content starts at p, or NULL. */
static const WCHAR *scan_nested( const WCHAR *p )
{
    int depth = 1;

    while (*p)
    {
        if (*p == '`' && p[1]) { p += 2; continue; }
        if (*p == '\'')
        {
            for (p++; *p; p++)
            {
                if (*p != '\'') continue;
                if (p[1] != '\'') break;
                p++;
            }
            if (!*p) return NULL;
        }
        else if (*p == '"')
        {
            if (!(p = scan_dq( p + 1 ))) return NULL;
        }
        else if (*p == '(') depth++;
        else if (*p == ')' && !--depth) return p;
        p++;
    }
    return NULL;
}

/* The closing quote of a double-quoted string whose content starts at p, or NULL. */
static const WCHAR *scan_dq( const WCHAR *p )
{
    while (*p)
    {
        if (*p == '`' && p[1]) { p += 2; continue; }
        if (*p == '"')
        {
            if (p[1] != '"') return p;
            p += 2;
            continue;
        }
        if (*p == '$' && p[1] == '(')
        {
            if (!(p = scan_nested( p + 2 ))) return NULL;
        }
        p++;
    }
    return NULL;
}

static struct node *make_variable( WCHAR *name )
{
    WCHAR *colon = wcschr( name, ':' );
    struct node *n;

    if (!wcsicmp( name, L"true" )) return const_node( new_bool( TRUE ) );
    if (!wcsicmp( name, L"false" )) return const_node( new_bool( FALSE ) );
    if (!wcsicmp( name, L"null" )) return const_node( ps_null );

    n = new_node( N_VAR );
    n->name = name;
    if (colon)
    {
        *colon = 0;
        n->name = colon + 1;
        if (!wcsicmp( name, L"env" )) n->op = VAR_ENV;
        else if (!wcsicmp( name, L"script" ) || !wcsicmp( name, L"global" )) n->op = VAR_SCRIPT;
        else if (!wcsicmp( name, L"local" ) || !wcsicmp( name, L"private" )) n->op = VAR_PLAIN;
        else n->op = -1;    /* a drive or scope this interpreter does not have */
    }
    return n;
}

/* A variable reference after its '$'.  Returns the number of characters it
 * takes, 0 if there is none. */
static size_t scan_variable( const WCHAR *p, size_t max, struct node **ret )
{
    size_t len = 0;
    WCHAR *name;

    if (!max) return 0;
    if (p[0] == '{')
    {
        while (len < max && p[len] != '}') len++;
        if (len == max) return 0;
        name = ps_strndup( p + 1, len - 1 );
        len++;
    }
    else if (p[0] == '?')
    {
        name = ps_strdup( L"?" );
        len = 1;
    }
    else
    {
        while (len < max && is_ident( p[len] )) len++;
        if (!len) return 0;
        if (len + 1 < max && p[len] == ':' && is_ident( p[len + 1] ))
        {
            len++;
            while (len < max && is_ident( p[len] )) len++;
        }
        name = ps_strndup( p, len );
    }
    *ret = make_variable( name );
    return len;
}

/* The content of a double-quoted string or of a bare word with a '$' in it. */
static struct node *expand_string( struct parser *ps, const WCHAR *text, size_t len )
{
    struct node *n = new_node( N_EXPAND ), *part;
    WCHAR *buf = ps_alloc( (len + 1) * sizeof(WCHAR) );
    size_t pos = 0, i = 0, used;

    while (i < len)
    {
        WCHAR c = text[i];

        if (c == '`' && i + 1 < len)
        {
            c = text[i + 1];
            i += 2;
            switch (c)
            {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'a': c = '\a'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'v': c = '\v'; break;
            case '0': continue;
            }
            buf[pos++] = c;
            continue;
        }
        if (c == '"' && i + 1 < len && text[i + 1] == '"')
        {
            buf[pos++] = '"';
            i += 2;
            continue;
        }
        if (c == '$' && i + 1 < len)
        {
            part = NULL;
            used = 0;
            if (text[i + 1] == '(')
            {
                const WCHAR *end = scan_nested( text + i + 2 );
                struct parser sub = { 0 };

                if (!end || end >= text + len) return fail( ps, L"unterminated $(" );
                sub.p = ps_strndup( text + i + 2, end - (text + i + 2) );
                part = new_node( N_SUBEXPR );
                if (!(part->a = parse_statements( &sub, 0 ))) return fail( ps, sub.error );
                used = end - (text + i);
            }
            else used = scan_variable( text + i + 1, len - i - 1, &part );
            if (used)
            {
                if (pos)
                {
                    buf[pos] = 0;
                    add_child( n, const_node( new_string( buf ) ) );
                    pos = 0;
                }
                add_child( n, part );
                i += used + 1;
                continue;
            }
        }
        buf[pos++] = c;
        i++;
    }
    buf[pos] = 0;
    if (pos || !n->count) add_child( n, const_node( new_string( buf ) ) );
    if (n->count == 1 && n->list[0]->type == N_CONST) return n->list[0];
    return n;
}

static struct node *parse_single_quoted( struct parser *ps )
{
    const WCHAR *start = ++ps->p;
    WCHAR *buf;
    size_t pos = 0;

    while (*ps->p && (*ps->p != '\'' || ps->p[1] == '\'')) ps->p += *ps->p == '\'' ? 2 : 1;
    if (!*ps->p) return fail( ps, L"unterminated string" );
    buf = ps_alloc( (ps->p - start + 1) * sizeof(WCHAR) );
    for (; start < ps->p; start++)
    {
        buf[pos++] = *start;
        if (*start == '\'') start++;
    }
    buf[pos] = 0;
    ps->p++;
    return const_node( new_string( buf ) );
}

static struct node *parse_double_quoted( struct parser *ps )
{
    const WCHAR *start = ps->p + 1, *end = scan_dq( start );

    if (!end) return fail( ps, L"unterminated string" );
    ps->p = end + 1;
    return expand_string( ps, start, end - start );
}

/* @' ... '@ and @" ... "@ */
static struct node *parse_here_string( struct parser *ps )
{
    WCHAR quote = ps->p[1], close[4] = { '\n', quote, '@', 0 };
    const WCHAR *start = wcschr( ps->p, '\n' ), *end;
    size_t len;

    if (!start || !(end = wcsstr( start, close ))) return fail( ps, L"unterminated here-string" );
    start++;
    len = end > start ? end - start : 0;
    if (len && start[len - 1] == '\r') len--;
    ps->p = end + 3;
    if (quote == '"') return expand_string( ps, start, len );
    return const_node( new_string( ps_strndup( start, len ) ) );
}

/* A number, with the size suffixes; nothing if the word goes on after it. */
static struct psval *parse_number( const WCHAR *text, size_t *used )
{
    const WCHAR *p = text;
    WCHAR *end;
    LONGLONG mult = 1;
    BOOL real = FALSE;
    double d;

    if (*p == '-' || *p == '+') p++;
    if (!iswdigit( *p ) && !(*p == '.' && iswdigit( p[1] ))) return NULL;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        LONGLONG value = _wcstoui64( p + 2, &end, 16 );
        if (end == p + 2) return NULL;
        if (used) *used = end - text;
        return new_int( *text == '-' ? -value : value );
    }
    while (iswdigit( *p )) p++;
    if (*p == '.' && iswdigit( p[1] ))
    {
        real = TRUE;
        p++;
        while (iswdigit( *p )) p++;
    }
    if ((*p == 'e' || *p == 'E') && (iswdigit( p[1] ) || ((p[1] == '-' || p[1] == '+') && iswdigit( p[2] ))))
    {
        real = TRUE;
        p += 2;
        while (iswdigit( *p )) p++;
    }
    d = wcstod( text, &end );
    if (end != p) return NULL;
    if (!wcsnicmp( p, L"kb", 2 )) mult = 1024;
    else if (!wcsnicmp( p, L"mb", 2 )) mult = 1024 * 1024;
    else if (!wcsnicmp( p, L"gb", 2 )) mult = 1024 * 1024 * 1024;
    if (mult != 1) p += 2;
    if (used) *used = p - text;
    if (real) return new_double( d * mult );
    return new_int( _wcstoi64( text, NULL, 10 ) * mult );
}

/* The text between a '[' at ps->p and its ']'. */
static WCHAR *parse_bracket( struct parser *ps )
{
    const WCHAR *start = ++ps->p;
    int depth = 1;

    for (; *ps->p; ps->p++)
    {
        if (*ps->p == '\'' || *ps->p == '"')
        {
            WCHAR quote = *ps->p++;
            while (*ps->p && *ps->p != quote) ps->p++;
            if (!*ps->p) break;
        }
        else if (*ps->p == '[') depth++;
        else if (*ps->p == ']' && !--depth) break;
    }
    if (!*ps->p)
    {
        fail( ps, L"unterminated [" );
        return NULL;
    }
    return ps_strndup( start, ps->p++ - start );
}

static WCHAR *parse_ident( struct parser *ps )
{
    const WCHAR *start = ps->p;

    while (is_ident( *ps->p )) ps->p++;
    return ps_strndup( start, ps->p - start );
}

/* "( expression, ... )" after a method name; ps->p is behind the '('. */
static BOOL parse_call_args( struct parser *ps, struct node *call )
{
    BOOL no_comma = ps->no_comma;
    struct node *n;

    ps->no_comma = TRUE;
    skip_lines( ps );
    while (*ps->p != ')')
    {
        if (!(n = parse_expr( ps ))) return FALSE;
        add_child( call, n );
        skip_lines( ps );
        if (*ps->p == ',')
        {
            ps->p++;
            skip_lines( ps );
        }
        else if (*ps->p != ')') return !!fail( ps, L"missing ) after method arguments" );
    }
    ps->p++;
    ps->no_comma = no_comma;
    return TRUE;
}

static struct node *parse_hash( struct parser *ps )
{
    struct node *n = new_node( N_HASH ), *key, *value;
    BOOL no_comma = ps->no_comma;

    ps->no_comma = FALSE;
    for (;;)
    {
        skip_lines( ps );
        while (*ps->p == ';')
        {
            ps->p++;
            skip_lines( ps );
        }
        if (*ps->p == '}') break;
        if (*ps->p == '\'') key = parse_single_quoted( ps );
        else if (*ps->p == '"') key = parse_double_quoted( ps );
        else if (is_ident( *ps->p )) key = const_node( new_string( parse_ident( ps ) ) );
        else return fail( ps, L"unsupported hash key" );
        if (!key || key->type != N_CONST) return fail( ps, L"unsupported hash key" );
        skip_space( ps );
        if (*ps->p != '=') return fail( ps, L"missing = in hash literal" );
        ps->p++;
        skip_lines( ps );
        if (!(value = parse_statement( ps ))) return NULL;
        add_child( n, key );
        add_child( n, value );
        skip_space( ps );
        if (*ps->p != ';' && *ps->p != '\n' && *ps->p != '}') return fail( ps, L"unexpected token in hash literal" );
    }
    ps->p++;
    ps->no_comma = no_comma;
    return n;
}

static struct node *parse_primary( struct parser *ps )
{
    BOOL no_comma = ps->no_comma;
    struct node *n, *block;
    struct psval *number;
    size_t used;
    WCHAR *type;
    WCHAR c = *ps->p;

    if (iswdigit( c ) || (c == '.' && iswdigit( ps->p[1] )))
    {
        if (!(number = parse_number( ps->p, &used ))) return fail( ps, L"bad number" );
        if (is_ident( ps->p[used] )) return fail( ps, L"bad number" );
        n = const_node( number );
        n->name = ps_strndup( ps->p, used );
        ps->p += used;
        return n;
    }
    switch (c)
    {
    case '\'':
        return parse_single_quoted( ps );
    case '"':
        return parse_double_quoted( ps );
    case '@':
        if (ps->p[1] == '(')
        {
            ps->p += 2;
            ps->no_comma = FALSE;
            n = new_node( N_ARRAYEXPR );
            if (!(n->a = parse_statements( ps, ')' ))) return NULL;
            ps->p++;
            ps->no_comma = no_comma;
            return n;
        }
        if (ps->p[1] == '{')
        {
            ps->p += 2;
            return parse_hash( ps );
        }
        if (ps->p[1] == '\'' || ps->p[1] == '"') return parse_here_string( ps );
        return fail( ps, L"unsupported @ expression" );
    case '$':
        if (ps->p[1] == '(')
        {
            ps->p += 2;
            ps->no_comma = FALSE;
            n = new_node( N_SUBEXPR );
            if (!(n->a = parse_statements( ps, ')' ))) return NULL;
            ps->p++;
            ps->no_comma = no_comma;
            return n;
        }
        if (!(used = scan_variable( ps->p + 1, wcslen( ps->p + 1 ), &n ))) return fail( ps, L"bad variable" );
        ps->p += used + 1;
        return n;
    case '(':
        ps->p++;
        ps->no_comma = FALSE;
        skip_lines( ps );
        n = new_node( N_SUBEXPR );
        n->a = block = new_node( N_BLOCK );
        if (!(n->b = parse_statement( ps ))) return NULL;
        add_child( block, n->b );
        n->b = NULL;
        skip_lines( ps );
        if (*ps->p != ')') return fail( ps, L"missing )" );
        ps->p++;
        ps->no_comma = no_comma;
        return n;
    case '[':
        if (!(type = parse_bracket( ps ))) return NULL;
        if (ps->p[0] == ':' && ps->p[1] == ':')
        {
            ps->p += 2;
            n = new_node( N_STATIC );
            n->name = type;
            n->name2 = parse_ident( ps );
            if (!n->name2[0]) return fail( ps, L"missing static member" );
            if (*ps->p == '(')
            {
                ps->p++;
                n->op = 1;
                if (!parse_call_args( ps, n )) return NULL;
            }
            return n;
        }
        skip_space( ps );
        if (at_end( *ps->p ) || *ps->p == ',') return fail( ps, L"type literal as a value" );
        n = new_node( N_CAST );
        n->name = type;
        if (!(n->a = parse_unary( ps ))) return NULL;
        return n;
    case '{':
        return fail( ps, L"script block" );
    }
    return fail( ps, L"unexpected character" );
}

/* A primary expression with its member accesses, method calls and indexes. */
static struct node *parse_postfix( struct parser *ps )
{
    struct node *n = parse_primary( ps ), *m;

    while (n)
    {
        if (ps->p[0] == '.' && (iswalpha( ps->p[1] ) || ps->p[1] == '_'))
        {
            ps->p++;
            m = new_node( N_MEMBER );
            m->a = n;
            m->name = parse_ident( ps );
            if (*ps->p == '(')
            {
                ps->p++;
                m->type = N_INVOKE;
                if (!parse_call_args( ps, m )) return NULL;
            }
            n = m;
        }
        else if (ps->p[0] == '[')
        {
            BOOL no_comma = ps->no_comma;

            ps->p++;
            ps->no_comma = FALSE;
            skip_lines( ps );
            m = new_node( N_INDEX );
            m->a = n;
            if (!(m->b = parse_expr( ps ))) return NULL;
            skip_lines( ps );
            if (*ps->p != ']') return fail( ps, L"missing ]" );
            ps->p++;
            ps->no_comma = no_comma;
            n = m;
        }
        else if (ps->p[0] == ':' && ps->p[1] == ':') return fail( ps, L"static member of a value" );
        else break;
    }
    return n;
}

static const struct
{
    const WCHAR *name;
    int op;
}
operators[] =
{
    { L"and", OP_AND }, { L"or", OP_OR }, { L"xor", OP_XOR },
    { L"eq", OP_EQ }, { L"ne", OP_NE }, { L"gt", OP_GT }, { L"ge", OP_GE }, { L"lt", OP_LT }, { L"le", OP_LE },
    { L"like", OP_LIKE }, { L"notlike", OP_NOTLIKE },
    { L"contains", OP_CONTAINS }, { L"notcontains", OP_NOTCONTAINS }, { L"in", OP_IN }, { L"notin", OP_NOTIN },
    { L"join", OP_JOIN }, { L"not", OP_NOT },
    { L"match", OP_UNSUPPORTED }, { L"notmatch", OP_UNSUPPORTED }, { L"replace", OP_UNSUPPORTED },
    { L"split", OP_UNSUPPORTED }, { L"f", OP_UNSUPPORTED }, { L"is", OP_UNSUPPORTED }, { L"isnot", OP_UNSUPPORTED },
    { L"as", OP_UNSUPPORTED }, { L"band", OP_UNSUPPORTED }, { L"bor", OP_UNSUPPORTED }, { L"bxor", OP_UNSUPPORTED },
    { L"bnot", OP_UNSUPPORTED }, { L"shl", OP_UNSUPPORTED }, { L"shr", OP_UNSUPPORTED },
};

/* The operator word at ps->p, which is at a '-'; OP_NONE if it is none. */
static int peek_operator( struct parser *ps, const WCHAR **end )
{
    const WCHAR *p = ps->p + 1;
    WCHAR word[16];
    unsigned int i, len = 0;

    while (iswalpha( p[len] ) && len < ARRAY_SIZE(word) - 1)
    {
        word[len] = towlower( p[len] );
        len++;
    }
    word[len] = 0;
    if (!len || is_ident( p[len] )) return OP_NONE;
    *end = p + len;
    for (i = 0; i < ARRAY_SIZE(operators); i++)
        if (!wcscmp( word, operators[i].name )) return operators[i].op;
    if (len > 1 && (word[0] == 'i' || word[0] == 'c'))
    {
        for (i = 0; i < ARRAY_SIZE(operators); i++)
        {
            if (operators[i].op < OP_EQ || operators[i].op > OP_NOTIN) continue;
            if (wcscmp( word + 1, operators[i].name )) continue;
            return operators[i].op | (word[0] == 'c' ? OP_CASE_SENSITIVE : 0);
        }
    }
    return OP_NONE;
}

static struct node *unary_node( int op, struct node *a )
{
    struct node *n;

    if (!a) return NULL;
    n = new_node( N_UNARY );
    n->op = op;
    n->a = a;
    return n;
}

static struct node *parse_unary( struct parser *ps )
{
    const WCHAR *end;
    int op;

    skip_space( ps );
    if (*ps->p == '!')
    {
        ps->p++;
        return unary_node( OP_NOT, parse_unary( ps ) );
    }
    if (*ps->p == '-')
    {
        op = peek_operator( ps, &end );
        if (op == OP_NOT || op == OP_JOIN)
        {
            ps->p = end;
            return unary_node( op, parse_unary( ps ) );
        }
        if (op != OP_NONE) return fail( ps, L"unsupported unary operator" );
        if (iswalpha( ps->p[1] )) return fail( ps, L"unknown operator" );
        ps->p++;
        return unary_node( OP_NEG, parse_unary( ps ) );
    }
    return parse_postfix( ps );
}

static struct node *parse_comma( struct parser *ps )
{
    struct node *first = parse_unary( ps ), *list, *next;

    if (!first || ps->no_comma) return first;
    skip_space( ps );
    if (*ps->p != ',') return first;
    list = new_node( N_COMMA );
    add_child( list, first );
    while (*ps->p == ',')
    {
        ps->p++;
        skip_lines( ps );
        if (!(next = parse_unary( ps ))) return NULL;
        add_child( list, next );
        skip_space( ps );
    }
    return list;
}

static struct node *binary_node( int op, struct node *a, struct node *b )
{
    struct node *n;

    if (!a || !b) return NULL;
    n = new_node( N_BINARY );
    n->op = op;
    n->a = a;
    n->b = b;
    return n;
}

static struct node *parse_multiplicative( struct parser *ps )
{
    struct node *l = parse_comma( ps );
    int op;

    while (l)
    {
        skip_space( ps );
        if (*ps->p == '*') op = OP_MUL;
        else if (*ps->p == '/') op = OP_DIV;
        else if (*ps->p == '%') op = OP_MOD;
        else break;
        ps->p++;
        skip_lines( ps );
        l = binary_node( op, l, parse_comma( ps ) );
    }
    return l;
}

static struct node *parse_additive( struct parser *ps )
{
    struct node *l = parse_multiplicative( ps );
    int op;

    while (l)
    {
        skip_space( ps );
        if (*ps->p == '+' && ps->p[1] != '=') op = OP_ADD;
        else if (*ps->p == '-' && ps->p[1] != '=' && !iswalpha( ps->p[1] )) op = OP_SUB;
        else break;
        ps->p++;
        skip_lines( ps );
        l = binary_node( op, l, parse_multiplicative( ps ) );
    }
    return l;
}

static struct node *parse_comparison( struct parser *ps )
{
    struct node *l = parse_additive( ps );
    const WCHAR *end;
    int op;

    while (l)
    {
        skip_space( ps );
        if (*ps->p != '-') break;
        op = peek_operator( ps, &end );
        if (op == OP_UNSUPPORTED) return fail( ps, L"unsupported operator" );
        if ((op & 0xff) < OP_EQ || (op & 0xff) > OP_JOIN) break;
        ps->p = end;
        skip_lines( ps );
        l = binary_node( op, l, parse_additive( ps ) );
    }
    return l;
}

static struct node *parse_expr( struct parser *ps )
{
    struct node *l = parse_comparison( ps );
    const WCHAR *end;
    int op;

    while (l)
    {
        skip_space( ps );
        if (*ps->p != '-') break;
        op = peek_operator( ps, &end );
        if (op != OP_AND && op != OP_OR && op != OP_XOR) break;
        ps->p = end;
        skip_lines( ps );
        l = binary_node( op, l, parse_comparison( ps ) );
    }
    return l;
}

/* One argument of a command: a variable, string or parenthesized expression
 * with its members, or a bare word. */
static struct node *parse_argument( struct parser *ps )
{
    const WCHAR *start = ps->p;
    struct psval *number;
    struct node *n;
    size_t used;
    WCHAR *text;
    WCHAR c = *ps->p;

    if (c == '$' && ps->p[1] != '(')
    {
        /* a variable with its members, or a word that starts with one ($dir\file.txt) */
        struct parser probe = *ps;

        if ((n = parse_postfix( &probe )) && (at_end( *probe.p ) || is_blank( *probe.p ) || *probe.p == ','))
        {
            ps->p = probe.p;
            return n;
        }
    }
    else if (c == '$' || c == '(' || c == '\'' || c == '"' ||
             (c == '@' && (ps->p[1] == '(' || ps->p[1] == '{' || ps->p[1] == '\'' || ps->p[1] == '"')))
    {
        if (!(n = parse_postfix( ps ))) return NULL;
        /* anything glued to its end would belong to the same word */
        if (!at_end( *ps->p ) && !is_blank( *ps->p ) && *ps->p != ',')
            return fail( ps, L"compound word" );
        return n;
    }
    if (c == '[' || c == '{') return fail( ps, L"unsupported argument" );

    while (*ps->p && !is_blank( *ps->p ) && !wcschr( L"\n|;)}(,{", *ps->p ))
    {
        if (*ps->p == '\'' || *ps->p == '"') return fail( ps, L"quote inside a word" );
        if (*ps->p == '`' && ps->p[1]) ps->p++;
        ps->p++;
    }
    if (ps->p == start) return fail( ps, L"missing argument" );
    text = ps_strndup( start, ps->p - start );
    if (wcschr( text, '$' ) || wcschr( text, '`' )) return expand_string( ps, text, wcslen( text ) );
    if ((number = parse_number( text, &used )) && !text[used])
    {
        n = const_node( number );
        n->name = text;
        return n;
    }
    return const_node( new_string( text ) );
}

/* "> $null", "2> $null" and "2>&1"; ps->p is at the stream number or the '>'. */
static BOOL parse_redirection( struct parser *ps, struct node *cmd )
{
    WCHAR stream = '1';
    struct node *target;

    if (*ps->p != '>') stream = *ps->p++;
    ps->p++;
    if (*ps->p == '>') ps->p++;
    if (stream == '2' && ps->p[0] == '&' && ps->p[1] == '1')
    {
        ps->p += 2;
        cmd->op |= REDIR_ERR_TO_OUT;
        return TRUE;
    }
    skip_space( ps );
    if (*ps->p != '$' || !scan_variable( ps->p + 1, wcslen( ps->p + 1 ), &target ) ||
        target->type != N_CONST || target->value != ps_null)
        return !!fail( ps, L"redirection to a file" );
    ps->p += 5;
    if (stream != '2') cmd->op |= REDIR_OUT_NULL;
    if (stream != '1') cmd->op |= REDIR_ERR_NULL;
    return TRUE;
}

static struct node *parse_command( struct parser *ps )
{
    struct node *cmd = new_node( N_COMMAND ), *n, *list;
    const WCHAR *start;

    if (*ps->p == '&')
    {
        ps->p++;
        skip_space( ps );
        cmd->op = CMD_INVOKE;
        if (!(cmd->a = parse_argument( ps ))) return NULL;
        if (cmd->a->type == N_CONST && cmd->a->value->type == PV_STRING) cmd->name = cmd->a->value->str;
    }
    else if (*ps->p == '.' && is_blank( ps->p[1] )) return fail( ps, L"dot sourcing" );
    else
    {
        start = ps->p;
        while (*ps->p && !is_blank( *ps->p ) && !wcschr( L"\n|;(){}'\"$,", *ps->p )) ps->p++;
        if (ps->p == start) return fail( ps, L"missing command" );
        if (*ps->p && !is_blank( *ps->p ) && !at_end( *ps->p )) return fail( ps, L"compound command name" );
        cmd->name = ps_strndup( start, ps->p - start );
    }

    for (;;)
    {
        WCHAR c;

        skip_space( ps );
        c = *ps->p;
        if (at_end( c )) break;
        if (c == '>' || ((c == '1' || c == '2' || c == '*') && ps->p[1] == '>'))
        {
            if (!parse_redirection( ps, cmd )) return NULL;
            continue;
        }
        if (c == '-' && iswalpha( ps->p[1] ))
        {
            ps->p++;
            n = new_node( N_PARAMARG );
            n->name = parse_ident( ps );
            if (*ps->p == ':')
            {
                ps->p++;
                if (!(n->a = parse_argument( ps ))) return NULL;
            }
            else if (!at_end( *ps->p ) && !is_blank( *ps->p ))
            {
                /* a word that only starts like a parameter, such as -a=b */
                ps->p -= wcslen( n->name ) + 1;
                if (!(n = parse_argument( ps ))) return NULL;
            }
            add_child( cmd, n );
            continue;
        }
        if (!(n = parse_argument( ps ))) return NULL;
        skip_space( ps );
        if (*ps->p == ',')
        {
            list = new_node( N_COMMA );
            add_child( list, n );
            while (*ps->p == ',')
            {
                ps->p++;
                skip_lines( ps );
                if (!(n = parse_argument( ps ))) return NULL;
                add_child( list, n );
                skip_space( ps );
            }
            n = list;
        }
        add_child( cmd, n );
    }
    return cmd;
}

static BOOL is_expr_start( struct parser *ps )
{
    const WCHAR *end;
    WCHAR c = *ps->p;

    if (iswdigit( c ) || wcschr( L"$'\"(@[!{", c )) return TRUE;
    if (c == '-') return iswdigit( ps->p[1] ) || ps->p[1] == '$' || ps->p[1] == '(' ||
                         peek_operator( ps, &end ) != OP_NONE;
    return FALSE;
}

/* An assignment, or an expression or command with the commands it is piped to. */
static struct node *parse_pipeline( struct parser *ps )
{
    const WCHAR *save;
    struct node *n, *pipe, *target;
    WCHAR *type = NULL;

    skip_space( ps );
    save = ps->p;
    if (*ps->p == '[')
    {
        /* [type]$variable = ... */
        struct parser probe = *ps;

        if ((type = parse_bracket( &probe )))
        {
            while (is_blank( *probe.p )) probe.p++;
            if (*probe.p == '$') ps->p = probe.p;
            else type = NULL;
        }
    }
    if ((ps->p[0] == '+' || ps->p[0] == '-') && ps->p[1] == ps->p[0] && ps->p[2] == '$')
    {
        /* ++$variable as a statement */
        n = new_node( N_ASSIGN );
        n->op = ps->p[0];
        ps->p += 2;
        if (!(n->a = parse_postfix( ps ))) return NULL;
        if (n->a->type != N_VAR && n->a->type != N_MEMBER && n->a->type != N_INDEX)
            return fail( ps, L"bad assignment target" );
        n->b = const_node( new_int( 1 ) );
        return n;
    }
    if (*ps->p == '$' && ps->p[1] != '(')
    {
        struct parser probe = *ps;

        if ((target = parse_postfix( &probe )))
        {
            if ((probe.p[0] == '+' || probe.p[0] == '-') && probe.p[1] == probe.p[0] &&
                (target->type == N_VAR || target->type == N_MEMBER || target->type == N_INDEX))
            {
                /* $variable++ as a statement */
                n = new_node( N_ASSIGN );
                n->a = target;
                n->op = probe.p[0];
                n->b = const_node( new_int( 1 ) );
                ps->p = probe.p + 2;
                return n;
            }
            skip_space( &probe );
            if ((probe.p[0] == '=' && probe.p[1] != '=') ||
                ((probe.p[0] == '+' || probe.p[0] == '-') && probe.p[1] == '='))
            {
                if (target->type != N_VAR && target->type != N_MEMBER && target->type != N_INDEX &&
                    !(target->type == N_CONST && target->value == ps_null))
                    return fail( ps, L"bad assignment target" );
                n = new_node( N_ASSIGN );
                n->a = target;
                n->name = type;
                n->op = probe.p[0];
                ps->p = probe.p + (probe.p[0] == '=' ? 1 : 2);
                skip_lines( ps );
                if (!(n->b = parse_statement( ps ))) return NULL;
                return n;
            }
        }
    }
    ps->p = save;

    if (is_expr_start( ps )) n = parse_expr( ps );
    else n = parse_command( ps );
    if (!n) return NULL;
    pipe = new_node( N_PIPELINE );
    add_child( pipe, n );
    for (;;)
    {
        skip_space( ps );
        if (ps->p[0] != '|' || ps->p[1] == '|') break;
        ps->p++;
        skip_lines( ps );
        if (!(n = parse_command( ps ))) return NULL;
        add_child( pipe, n );
    }
    return pipe;
}

static struct node *parse_braced( struct parser *ps )
{
    struct node *block;

    skip_lines( ps );
    if (*ps->p != '{') return fail( ps, L"missing {" );
    ps->p++;
    if ((block = parse_statements( ps, '}' ))) ps->p++;
    return block;
}

/* "( condition )" of if and while */
static struct node *parse_condition( struct parser *ps )
{
    struct node *n;

    skip_space( ps );
    if (*ps->p != '(') return fail( ps, L"missing (" );
    ps->p++;
    skip_lines( ps );
    if (!(n = parse_statement( ps ))) return NULL;
    skip_lines( ps );
    if (*ps->p != ')') return fail( ps, L"missing ) after condition" );
    ps->p++;
    return n;
}

/* The parameters of a script or function; ps->p is behind the '('. */
static BOOL parse_params( struct parser *ps, struct node *owner )
{
    BOOL no_comma = ps->no_comma;
    struct param *param;
    WCHAR *text;

    owner->has_params = TRUE;
    ps->no_comma = TRUE;
    for (;;)
    {
        skip_lines( ps );
        if (*ps->p == ')') break;
        if (!(owner->param_count % 8))
            owner->params = realloc( owner->params, (owner->param_count + 8) * sizeof(*owner->params) );
        param = &owner->params[owner->param_count];
        memset( param, 0, sizeof(*param) );
        while (*ps->p == '[')
        {
            if (!(text = parse_bracket( ps ))) return FALSE;
            if (!wcschr( text, '(' )) param->type = text;
            else if (!wcsnicmp( text, L"Parameter", 9 ))
            {
                const WCHAR *m = text;

                owner->advanced = TRUE;
                for (; *m; m++)
                {
                    if (wcsnicmp( m, L"Mandatory", 9 )) continue;
                    m += 9;
                    while (is_blank( *m )) m++;
                    param->mandatory = *m != '=' || !wcsstr( m, L"$false" );
                    break;
                }
                if (wcsstr( text, L"ValueFrom" )) return !!fail( ps, L"pipeline parameter" );
            }
            else if (wcsnicmp( text, L"Alias", 5 ) && wcsnicmp( text, L"ValidateNot", 11 ) &&
                     wcsnicmp( text, L"Allow", 5 ))
                return !!fail( ps, L"unsupported parameter attribute" );
            skip_lines( ps );
        }
        if (*ps->p != '$') return !!fail( ps, L"missing parameter name" );
        ps->p++;
        param->name = parse_ident( ps );
        if (!param->name[0]) return !!fail( ps, L"missing parameter name" );
        skip_space( ps );
        if (*ps->p == '=')
        {
            ps->p++;
            skip_lines( ps );
            if (!(param->def = parse_expr( ps ))) return FALSE;
        }
        owner->param_count++;
        skip_lines( ps );
        if (*ps->p == ',') ps->p++;
        else if (*ps->p != ')') return !!fail( ps, L"unexpected token in parameter list" );
    }
    ps->p++;
    ps->no_comma = no_comma;
    return TRUE;
}

/* A leading "[CmdletBinding()] param( ... )" of a script or function body. */
static BOOL parse_param_block( struct parser *ps, struct node *owner )
{
    struct parser probe;
    BOOL binding = FALSE;

    skip_lines( ps );
    probe = *ps;
    if (*probe.p == '[' && !wcsnicmp( probe.p + 1, L"CmdletBinding", 13 ))
    {
        if (!parse_bracket( &probe )) return FALSE;
        skip_lines( &probe );
        binding = TRUE;
    }
    if (!keyword( &probe, L"param" )) return TRUE;
    skip_lines( &probe );
    if (*probe.p != '(') return TRUE;
    probe.p++;
    if (binding) owner->advanced = TRUE;
    if (!parse_params( &probe, owner ))
    {
        fail( ps, probe.error );
        return FALSE;
    }
    ps->p = probe.p;
    return TRUE;
}

static struct node *parse_if( struct parser *ps )
{
    struct node *n = new_node( N_IF ), *cond, *block;
    const WCHAR *save;

    for (;;)
    {
        if (!(cond = parse_condition( ps )) || !(block = parse_braced( ps ))) return NULL;
        add_child( n, cond );
        add_child( n, block );
        save = ps->p;
        skip_lines( ps );
        if (keyword( ps, L"elseif" )) continue;
        if (keyword( ps, L"else" ))
        {
            if (!(n->c = parse_braced( ps ))) return NULL;
        }
        else ps->p = save;
        return n;
    }
}

static struct node *parse_foreach( struct parser *ps )
{
    struct node *n = new_node( N_FOREACH ), *var;
    size_t used;

    skip_space( ps );
    if (*ps->p != '(') return fail( ps, L"missing (" );
    ps->p++;
    skip_space( ps );
    if (*ps->p != '$' || !(used = scan_variable( ps->p + 1, wcslen( ps->p + 1 ), &var )) ||
        var->type != N_VAR || var->op != VAR_PLAIN)
        return fail( ps, L"bad foreach variable" );
    ps->p += used + 1;
    n->name = var->name;
    skip_space( ps );
    if (!keyword( ps, L"in" )) return fail( ps, L"missing in" );
    skip_space( ps );
    if (!(n->a = parse_statement( ps ))) return NULL;
    skip_lines( ps );
    if (*ps->p != ')') return fail( ps, L"missing ) after foreach" );
    ps->p++;
    if (!(n->b = parse_braced( ps ))) return NULL;
    return n;
}

static struct node *parse_switch( struct parser *ps )
{
    struct node *n = new_node( N_SWITCH ), *key, *block;

    skip_space( ps );
    if (*ps->p == '-') return fail( ps, L"switch option" );
    if (!(n->a = parse_condition( ps ))) return NULL;
    skip_lines( ps );
    if (*ps->p != '{') return fail( ps, L"missing { after switch" );
    ps->p++;
    for (;;)
    {
        skip_lines( ps );
        while (*ps->p == ';')
        {
            ps->p++;
            skip_lines( ps );
        }
        if (*ps->p == '}') break;
        if (keyword( ps, L"default" ))
        {
            if (n->c || !(n->c = parse_braced( ps ))) return fail( ps, L"bad default clause" );
            continue;
        }
        if (!(key = parse_argument( ps )) || !(block = parse_braced( ps ))) return NULL;
        add_child( n, key );
        add_child( n, block );
    }
    ps->p++;
    return n;
}

static struct node *parse_try( struct parser *ps )
{
    struct node *n = new_node( N_TRY );
    const WCHAR *save;

    if (!(n->a = parse_braced( ps ))) return NULL;
    save = ps->p;
    skip_lines( ps );
    if (keyword( ps, L"catch" ))
    {
        skip_space( ps );
        if (*ps->p == '[') return fail( ps, L"typed catch" );
        if (!(n->b = parse_braced( ps ))) return NULL;
        save = ps->p;
        skip_lines( ps );
        if (keyword( ps, L"catch" )) return fail( ps, L"several catch clauses" );
    }
    if (keyword( ps, L"finally" ))
    {
        if (!(n->c = parse_braced( ps ))) return NULL;
    }
    else ps->p = save;
    if (!n->b && !n->c) return fail( ps, L"try without catch or finally" );
    return n;
}

static struct node *parse_function( struct parser *ps )
{
    struct node *n = new_node( N_FUNCTION );
    const WCHAR *start;

    skip_space( ps );
    start = ps->p;
    while (*ps->p && !is_blank( *ps->p ) && !wcschr( L"\n({};|", *ps->p )) ps->p++;
    if (ps->p == start) return fail( ps, L"missing function name" );
    n->name = ps_strndup( start, ps->p - start );
    if (wcschr( n->name, ':' )) return fail( ps, L"scoped function" );
    skip_space( ps );
    if (*ps->p == '(')
    {
        ps->p++;
        if (!parse_params( ps, n )) return NULL;
    }
    skip_lines( ps );
    if (*ps->p != '{') return fail( ps, L"missing function body" );
    ps->p++;
    if (!parse_param_block( ps, n )) return NULL;
    if (!(n->a = parse_statements( ps, '}' ))) return NULL;
    ps->p++;
    return n;
}

/* return, exit and throw with their optional value */
static struct node *parse_jump( struct parser *ps, enum node_type type )
{
    struct node *n = new_node( type );

    skip_space( ps );
    if (!at_end( *ps->p ) && !(n->a = parse_pipeline( ps ))) return NULL;
    return n;
}

static struct node *parse_statement( struct parser *ps )
{
    static const WCHAR *unsupported[] =
    {
        L"do", L"for", L"trap", L"class", L"enum", L"using", L"filter", L"workflow", L"begin", L"process",
        L"end", L"data", L"dynamicparam", L"elseif", L"else", L"catch", L"finally", L"until", L"param",
    };
    struct node *n;
    unsigned int i;

    skip_space( ps );
    if (keyword( ps, L"if" )) return parse_if( ps );
    if (keyword( ps, L"while" ))
    {
        n = new_node( N_WHILE );
        if (!(n->a = parse_condition( ps )) || !(n->b = parse_braced( ps ))) return NULL;
        return n;
    }
    if (keyword( ps, L"foreach" )) return parse_foreach( ps );
    if (keyword( ps, L"switch" )) return parse_switch( ps );
    if (keyword( ps, L"try" )) return parse_try( ps );
    if (keyword( ps, L"function" )) return parse_function( ps );
    if (keyword( ps, L"return" )) return parse_jump( ps, N_RETURN );
    if (keyword( ps, L"exit" )) return parse_jump( ps, N_EXIT );
    if (keyword( ps, L"throw" )) return parse_jump( ps, N_THROW );
    if (keyword( ps, L"break" ) || keyword( ps, L"continue" ))
    {
        n = new_node( towlower( ps->p[-1] ) == 'k' ? N_BREAK : N_CONTINUE );
        skip_space( ps );
        if (!at_end( *ps->p )) return fail( ps, L"loop label" );
        return n;
    }
    for (i = 0; i < ARRAY_SIZE(unsupported); i++)
    {
        const WCHAR *save = ps->p;

        if (!keyword( ps, unsupported[i] )) continue;
        ps->p = save;
        return fail( ps, L"unsupported keyword" );
    }
    return parse_pipeline( ps );
}

/* Statements up to the closing character, which is left in place; 0 for the
 * end of the text. */
static struct node *parse_statements( struct parser *ps, WCHAR close )
{
    struct node *block = new_node( N_BLOCK ), *stmt;

    for (;;)
    {
        skip_lines( ps );
        while (*ps->p == ';')
        {
            ps->p++;
            skip_lines( ps );
        }
        if (*ps->p == close) break;
        if (!*ps->p) return fail( ps, L"missing closing bracket" );
        if (*ps->p == ')' || *ps->p == '}') return fail( ps, L"unbalanced bracket" );
        if (!(stmt = parse_statement( ps ))) return NULL;
        add_child( block, stmt );
        skip_space( ps );
        switch (stmt->type)
        {
        case N_IF: case N_WHILE: case N_FOREACH: case N_SWITCH: case N_TRY: case N_FUNCTION:
            break;
        default:
            if (*ps->p && *ps->p != ';' && *ps->p != '\n' && *ps->p != close)
                return fail( ps, L"unexpected token after statement" );
        }
    }
    return block;
}

struct node *parse_script( const WCHAR *text, const WCHAR **error )
{
    struct parser ps = { text };
    struct node *script = new_node( N_BLOCK ), *block;

    if (*ps.p == 0xfeff) ps.p++;
    if (parse_param_block( &ps, script ) && (block = parse_statements( &ps, 0 )))
    {
        script->list = block->list;
        script->count = block->count;
        return script;
    }
    *error = ps.error;
    return NULL;
}


/* The check that follows the parse: every command, parameter, variable,
 * member and type in the script has to be one the interpreter has. */

struct check
{
    struct node **funcs;
    unsigned int func_count;
    WCHAR **vars;
    unsigned int var_count;
    WCHAR **keys;
    unsigned int key_count;
    BOOL cim;           /* objects with members of their class are in use */
    BOOL structured;    /* control flow, functions or parameters */
    BOOL modern;        /* a command the line-by-line subset does not have */
    BOOL legacy;        /* a command the line-by-line subset carries out */
    BOOL jump;          /* an exit or throw statement */
    const WCHAR *error;
};

static void add_name( WCHAR ***list, unsigned int *count, WCHAR *name )
{
    if (!(*count % 16)) *list = realloc( *list, (*count + 16) * sizeof(**list) );
    (*list)[(*count)++] = name;
}

static BOOL has_name( WCHAR **list, unsigned int count, const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < count; i++) if (!wcsicmp( list[i], name )) return TRUE;
    return FALSE;
}

static void collect_params( struct check *c, struct node *n )
{
    unsigned int i;

    for (i = 0; i < n->param_count; i++) add_name( &c->vars, &c->var_count, n->params[i].name );
}

static void collect( struct check *c, struct node *n )
{
    const struct cmdlet *cmdlet;
    unsigned int i;

    if (!n) return;
    switch (n->type)
    {
    case N_FUNCTION:
        if (!(c->func_count % 16)) c->funcs = realloc( c->funcs, (c->func_count + 16) * sizeof(*c->funcs) );
        c->funcs[c->func_count++] = n;
        collect_params( c, n );
        c->structured = TRUE;
        break;
    case N_ASSIGN:
        if (n->a->type == N_VAR) add_name( &c->vars, &c->var_count, n->a->name );
        if (n->a->type == N_MEMBER) add_name( &c->keys, &c->key_count, n->a->name );
        break;
    case N_FOREACH:
        add_name( &c->vars, &c->var_count, n->name );
        c->structured = TRUE;
        break;
    case N_TRY:
        if (n->b) add_name( &c->vars, &c->var_count, ps_strdup( L"_" ) );
        c->structured = TRUE;
        break;
    case N_IF: case N_WHILE: case N_SWITCH:
        c->structured = TRUE;
        break;
    case N_EXIT: case N_THROW:
        c->jump = TRUE;
        break;
    case N_HASH:
        for (i = 0; i < n->count; i += 2) add_name( &c->keys, &c->key_count, n->list[i]->value->str );
        break;
    case N_COMMAND:
        /* the members of the objects these return depend on the class */
        if (n->name && (cmdlet = find_cmdlet( n->name )) &&
            (!wcsicmp( cmdlet->name, L"Get-CimInstance" ) || !wcsicmp( cmdlet->name, L"Get-WmiObject" ) ||
             !wcsicmp( cmdlet->name, L"Invoke-CimMethod" )))
            c->cim = TRUE;
        break;
    default:
        break;
    }
    collect( c, n->a );
    collect( c, n->b );
    collect( c, n->c );
    for (i = 0; i < n->count; i++) collect( c, n->list[i] );
    for (i = 0; i < n->param_count; i++) collect( c, n->params[i].def );
}

static BOOL reject( struct check *c, const WCHAR *why, const WCHAR *what )
{
    if (!c->error)
    {
        c->error = why;
        WINE_TRACE( "%s %s\n", debugstr_w(why), debugstr_w(what) );
    }
    return FALSE;
}

static BOOL check_command( struct check *c, struct node *n )
{
    const struct cmdlet *cmdlet;
    unsigned int i, positional = 0, max = 0;
    const WCHAR *spec = NULL, *p;
    BOOL is_switch;
    WCHAR path[MAX_PATH];

    if (!n->name)
    {
        c->modern = TRUE;   /* a command taken from a value is resolved when it runs */
        return TRUE;
    }
    for (i = 0; i < c->func_count; i++)
    {
        if (wcsicmp( c->funcs[i]->name, n->name )) continue;
        spec = function_spec( c->funcs[i] );
        for (i = 0; i < n->count; i++)
        {
            if (n->list[i]->type != N_PARAMARG) continue;
            if (!match_param( spec, n->list[i]->name, FALSE, &is_switch ))
                return reject( c, L"unknown function parameter", n->list[i]->name );
        }
        return TRUE;
    }
    if (!(cmdlet = find_cmdlet( n->name )))
    {
        if (!find_native( n->name, path, ARRAY_SIZE(path) )) return reject( c, L"unknown command", n->name );
        c->modern = TRUE;
        return TRUE;
    }
    if (cmdlet->legacy) c->legacy = TRUE;
    else c->modern = TRUE;

    for (p = cmdlet->positional; *p; p++) if (p == cmdlet->positional || p[-1] == ' ') max++;
    if (wcschr( cmdlet->positional, '*' )) max = ~0u;
    for (i = 0; i < n->count; i++)
    {
        if (n->list[i]->type != N_PARAMARG)
        {
            positional++;
            continue;
        }
        if (!match_param( cmdlet->params, n->list[i]->name, TRUE, &is_switch ))
            return reject( c, L"unsupported parameter", n->list[i]->name );
        if (!is_switch && !n->list[i]->a)
        {
            if (i + 1 >= n->count || n->list[i + 1]->type == N_PARAMARG)
                return reject( c, L"parameter without value", n->list[i]->name );
            i++;
        }
    }
    if (positional > max) return reject( c, L"too many positional arguments for", n->name );
    return TRUE;
}

static BOOL check_node( struct check *c, struct node *n )
{
    static const WCHAR *automatic[] =
    {
        L"?", L"LASTEXITCODE", L"args", L"PSScriptRoot", L"PSCommandPath", L"ErrorActionPreference", L"pid",
        L"PSVersionTable", L"MyInvocation", L"ProgressPreference", L"VerbosePreference", L"WarningPreference",
        L"ConfirmPreference", L"DebugPreference",
    };
    unsigned int i;

    if (!n) return TRUE;
    switch (n->type)
    {
    case N_VAR:
        if (n->op == -1) return reject( c, L"unsupported variable scope", n->name );
        if (n->op == VAR_ENV) break;
        if (has_name( c->vars, c->var_count, n->name )) break;
        for (i = 0; i < ARRAY_SIZE(automatic); i++) if (!wcsicmp( automatic[i], n->name )) break;
        if (i == ARRAY_SIZE(automatic)) return reject( c, L"unknown variable", n->name );
        break;
    case N_MEMBER:
        if (!c->cim && !is_known_property( n->name ) && !has_name( c->keys, c->key_count, n->name ))
            return reject( c, L"unknown property", n->name );
        break;
    case N_INVOKE:
        if (!is_known_method( n->name )) return reject( c, L"unknown method", n->name );
        break;
    case N_STATIC:
        if (!is_known_static( n->name, n->name2, n->op )) return reject( c, L"unknown static member", n->name2 );
        break;
    case N_CAST:
        if (!is_known_type( n->name )) return reject( c, L"unknown type", n->name );
        break;
    case N_ASSIGN:
        if (n->name && !is_known_type( n->name )) return reject( c, L"unknown type", n->name );
        break;
    case N_BINARY:
    case N_UNARY:
        if ((n->op & 0xff) == OP_UNSUPPORTED) return reject( c, L"unsupported operator", L"" );
        break;
    case N_COMMAND:
        if (!check_command( c, n )) return FALSE;
        break;
    default:
        break;
    }
    if (!check_node( c, n->a ) || !check_node( c, n->b ) || !check_node( c, n->c )) return FALSE;
    for (i = 0; i < n->count; i++) if (!check_node( c, n->list[i] )) return FALSE;
    for (i = 0; i < n->param_count; i++)
    {
        if (n->params[i].type && wcsicmp( n->params[i].type, L"switch" ) && !is_known_type( n->params[i].type ))
            return reject( c, L"unknown parameter type", n->params[i].type );
        if (!check_node( c, n->params[i].def )) return FALSE;
    }
    return TRUE;
}

/* TRUE if the interpreter can carry out all of the script.  *structured says
 * whether it has anything the line-by-line subset cannot do: control flow,
 * functions, parameters, one of the newer commands, or an exit or throw
 * statement without a command of the subset. */
BOOL check_script( struct node *script, BOOL *structured, const WCHAR **error )
{
    struct check c = { 0 };

    if (script->has_params) c.structured = TRUE;
    collect_params( &c, script );
    collect( &c, script );
    if (!check_node( &c, script ))
    {
        *error = c.error;
        return FALSE;
    }
    /* a script that starts programs line by line and ends in an exit statement stays with
     * the subset, which hands on the exit code of the program it waited for */
    *structured = c.structured || c.modern || (c.jump && !c.legacy);
    return TRUE;
}
