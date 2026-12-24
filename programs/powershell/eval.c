/*
 * Evaluation of scripts for the PowerShell subset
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

/* A script that parse.c accepts and check_script() passes is carried out
 * here as PowerShell would: statements write to a pipeline that is either
 * collected (assignments, conditions, arguments) or printed, functions and
 * parameters are bound by name and position, and errors follow
 * $ErrorActionPreference, -ErrorAction and try/catch. */

struct psval ps_null_value = { PV_NULL };
struct psval ps_void_value = { PV_NULL };

static struct psval *eval( struct interp *ip, struct node *n );
static void exec( struct interp *ip, struct node *n );
static void exec_block( struct interp *ip, struct node *block );

void *ps_alloc( size_t size )
{
    void *ret = calloc( 1, size );

    if (!ret) ExitProcess( 1 );
    return ret;
}

WCHAR *ps_strndup( const WCHAR *str, size_t len )
{
    WCHAR *ret = ps_alloc( (len + 1) * sizeof(WCHAR) );

    memcpy( ret, str, len * sizeof(WCHAR) );
    return ret;
}

WCHAR *ps_strdup( const WCHAR *str )
{
    return ps_strndup( str, wcslen( str ) );
}

static WCHAR *ps_vprintf( const WCHAR *format, va_list args )
{
    size_t size = 256;
    WCHAR *buf;
    int len;

    for (;;)
    {
        va_list copy;

        buf = ps_alloc( size * sizeof(WCHAR) );
        va_copy( copy, args );
        len = _vsnwprintf( buf, size - 1, format, copy );
        va_end( copy );
        if (len >= 0 && len < size - 1) return buf;
        free( buf );
        size *= 2;
    }
}

WCHAR *ps_printf( const WCHAR *format, ... )
{
    va_list args;
    WCHAR *ret;

    va_start( args, format );
    ret = ps_vprintf( format, args );
    va_end( args );
    return ret;
}

struct psval *new_value( enum pv_type type )
{
    struct psval *v = ps_alloc( sizeof(*v) );
    v->type = type;
    return v;
}

struct psval *new_bool( BOOL b )
{
    struct psval *v = new_value( PV_BOOL );
    v->u.b = !!b;
    return v;
}

struct psval *new_int( LONGLONG i )
{
    struct psval *v = new_value( PV_INT );
    v->u.i = i;
    return v;
}

struct psval *new_double( double d )
{
    struct psval *v = new_value( PV_DOUBLE );
    v->u.d = d;
    return v;
}

struct psval *new_string( const WCHAR *str )
{
    struct psval *v = new_value( PV_STRING );
    v->str = ps_strdup( str );
    return v;
}

struct psval *new_enum( const WCHAR *name, LONGLONG number )
{
    struct psval *v = new_value( PV_ENUM );
    v->str = ps_strdup( name );
    v->u.i = number;
    return v;
}

struct psval *new_array( struct psval **items, unsigned int count )
{
    struct psval *v = new_value( PV_ARRAY );

    v->items = ps_alloc( (count + 1) * sizeof(*items) );
    if (count) memcpy( v->items, items, count * sizeof(*items) );
    v->count = count;
    return v;
}

void array_add( struct psval *array, struct psval *item )
{
    array->items = realloc( array->items, (array->count + 1) * sizeof(*array->items) );
    array->items[array->count++] = item;
}

struct psval *hash_get( struct psval *hash, const WCHAR *key )
{
    unsigned int i;

    for (i = 0; i < hash->count; i++) if (!wcsicmp( hash->keys[i], key )) return hash->items[i];
    return NULL;
}

void hash_set( struct psval *hash, const WCHAR *key, struct psval *value )
{
    unsigned int i;

    for (i = 0; i < hash->count; i++)
    {
        if (wcsicmp( hash->keys[i], key )) continue;
        hash->items[i] = value;
        return;
    }
    hash->items = realloc( hash->items, (hash->count + 1) * sizeof(*hash->items) );
    hash->keys = realloc( hash->keys, (hash->count + 1) * sizeof(*hash->keys) );
    hash->keys[hash->count] = ps_strdup( key );
    hash->items[hash->count++] = value;
}

WCHAR *to_string( struct psval *v )
{
    WCHAR buf[64], *ret;
    unsigned int i;
    size_t len;

    switch (v->type)
    {
    case PV_NULL:
        return ps_strdup( L"" );
    case PV_BOOL:
        return ps_strdup( v->u.b ? L"True" : L"False" );
    case PV_INT:
        swprintf( buf, ARRAY_SIZE(buf), L"%I64d", v->u.i );
        return ps_strdup( buf );
    case PV_DOUBLE:
        swprintf( buf, ARRAY_SIZE(buf), L"%.15g", v->u.d );
        return ps_strdup( buf );
    case PV_STRING:
    case PV_ENUM:
    case PV_ERROR:
    case PV_EXCEPTION:
        return v->str;
    case PV_ARRAY:
        for (i = 0, len = 1; i < v->count; i++) len += wcslen( to_string( v->items[i] ) ) + 1;
        ret = ps_alloc( len * sizeof(WCHAR) );
        for (i = 0; i < v->count; i++)
        {
            if (i) wcscat( ret, L" " );
            wcscat( ret, to_string( v->items[i] ) );
        }
        return ret;
    case PV_HASH:
        return ps_strdup( L"System.Collections.Hashtable" );
    case PV_TIMESPAN:
    {
        LONGLONG ticks = v->u.i < 0 ? -v->u.i : v->u.i, seconds = ticks / 10000000;
        WCHAR days[32] = L"", fraction[16] = L"";

        if (seconds >= 86400) swprintf( days, ARRAY_SIZE(days), L"%I64d.", seconds / 86400 );
        if (ticks % 10000000) swprintf( fraction, ARRAY_SIZE(fraction), L".%07I64d", ticks % 10000000 );
        return ps_printf( L"%s%s%02d:%02d:%02d%s", v->u.i < 0 ? L"-" : L"", days, (int)(seconds / 3600 % 24),
                          (int)(seconds / 60 % 60), (int)(seconds % 60), fraction );
    }
    case PV_DATETIME:
    {
        SYSTEMTIME st;
        FILETIME ft;

        ft.dwLowDateTime = (DWORD)v->u.i;
        ft.dwHighDateTime = (DWORD)(v->u.i >> 32);
        FileTimeToSystemTime( &ft, &st );
        return ps_printf( L"%02u/%02u/%04u %02u:%02u:%02u", st.wMonth, st.wDay, st.wYear, st.wHour, st.wMinute,
                          st.wSecond );
    }
    case PV_SERVICE:
        return ps_strdup( L"System.ServiceProcess.ServiceController" );
    case PV_PROCESS:
        return ps_printf( L"System.Diagnostics.Process (%s)", v->str );
    case PV_CIM:
        return v->str;
    }
    return ps_strdup( L"" );
}

BOOL to_bool( struct psval *v )
{
    switch (v->type)
    {
    case PV_NULL:   return FALSE;
    case PV_BOOL:   return v->u.b;
    case PV_INT:    return v->u.i != 0;
    case PV_DOUBLE: return v->u.d != 0;
    case PV_STRING: return v->str[0] != 0;
    case PV_ARRAY:  return v->count > 1 || (v->count == 1 && to_bool( v->items[0] ));
    default:        return TRUE;
    }
}

BOOL to_number( struct psval *v, double *d, BOOL *integer )
{
    const WCHAR *p;
    WCHAR *end;

    *integer = TRUE;
    switch (v->type)
    {
    case PV_NULL:
        *d = 0;
        return TRUE;
    case PV_BOOL:
        *d = v->u.b;
        return TRUE;
    case PV_INT:
    case PV_ENUM:
        *d = v->u.i;
        return TRUE;
    case PV_DOUBLE:
        *d = v->u.d;
        *integer = FALSE;
        return TRUE;
    case PV_STRING:
        for (p = v->str; *p == ' ' || *p == '\t'; p++) ;
        if (!*p)
        {
            *d = 0;
            return TRUE;
        }
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
        {
            *d = _wcstoui64( p + 2, &end, 16 );
            if (end == p + 2) return FALSE;
        }
        else
        {
            *d = wcstod( p, &end );
            if (end == p) return FALSE;
            if (wcscspn( p, L".eE" ) < end - p) *integer = FALSE;
        }
        while (*end == ' ' || *end == '\t') end++;
        return !*end;
    default:
        return FALSE;
    }
}

LONGLONG to_int( struct psval *v )
{
    BOOL integer;
    double d;

    if (v->type == PV_INT || v->type == PV_ENUM) return v->u.i;
    if (!to_number( v, &d, &integer )) return 0;
    /* a conversion to an integer rounds to the nearest even number */
    if (!integer)
    {
        double floor_d = (double)(LONGLONG)d - (d < 0 && d != (LONGLONG)d);
        double diff = d - floor_d;

        if (diff > 0.5 || (diff == 0.5 && ((LONGLONG)floor_d & 1))) floor_d += 1;
        return floor_d;
    }
    return d;
}

static int compare_strings( const WCHAR *l, const WCHAR *r, BOOL case_sensitive )
{
    return CompareStringW( LOCALE_USER_DEFAULT, case_sensitive ? 0 : NORM_IGNORECASE, l, -1, r, -1 ) - 2;
}

BOOL values_equal( struct psval *l, struct psval *r, BOOL case_sensitive )
{
    BOOL li, ri;
    double ld, rd;

    if (l->type == PV_NULL) return r->type == PV_NULL;
    if (r->type == PV_NULL) return FALSE;
    switch (l->type)
    {
    case PV_BOOL:
        return l->u.b == to_bool( r );
    case PV_INT:
    case PV_DOUBLE:
        return to_number( l, &ld, &li ) && to_number( r, &rd, &ri ) && ld == rd;
    case PV_ENUM:
        if (r->type == PV_INT || r->type == PV_DOUBLE) return to_number( r, &rd, &ri ) && rd == l->u.i;
        return !compare_strings( l->str, to_string( r ), FALSE );
    case PV_STRING:
        return !compare_strings( l->str, to_string( r ), case_sensitive );
    case PV_TIMESPAN:
    case PV_DATETIME:
        return r->type == l->type && r->u.i == l->u.i;
    default:
        return l == r;
    }
}

BOOL wildcard_match( const WCHAR *str, const WCHAR *pattern, BOOL case_sensitive )
{
    for (; *pattern; pattern++, str++)
    {
        if (*pattern == '*')
        {
            while (*pattern == '*') pattern++;
            if (!*pattern) return TRUE;
            for (; *str; str++) if (wildcard_match( str, pattern, case_sensitive )) return TRUE;
            return FALSE;
        }
        if (!*str) return FALSE;
        if (*pattern == '?') continue;
        if (*pattern == '[' && wcschr( pattern, ']' ))
        {
            const WCHAR *end = wcschr( pattern, ']' ), *p;
            BOOL found = FALSE;

            for (p = pattern + 1; p < end; p++)
            {
                if (p + 2 < end && p[1] == '-')
                {
                    if (towlower( *str ) >= towlower( p[0] ) && towlower( *str ) <= towlower( p[2] )) found = TRUE;
                    p += 2;
                }
                else if (towlower( *str ) == towlower( *p )) found = TRUE;
            }
            if (!found) return FALSE;
            pattern = end;
            continue;
        }
        if (*pattern == '`' && pattern[1]) pattern++;
        if (case_sensitive ? *str != *pattern : towlower( *str ) != towlower( *pattern )) return FALSE;
    }
    return !*str;
}

/* Output */

void sink_add( struct sink *sink, struct psval *v )
{
    if (sink->count == sink->size)
    {
        sink->size = sink->size ? sink->size * 2 : 16;
        sink->items = realloc( sink->items, sink->size * sizeof(*sink->items) );
    }
    sink->items[sink->count++] = v;
}

static void emit_one( struct interp *ip, struct psval *v )
{
    WCHAR *text, *line;

    if (!ip->out->console)
    {
        sink_add( ip->out, v );
        return;
    }
    switch (v->type)
    {
    case PV_NULL:
        return;
    case PV_HASH:
    case PV_SERVICE:
    case PV_PROCESS:
    case PV_CIM:
        WINE_FIXME( "objects of type %d are not formatted for output\n", v->type );
        return;
    default:
        text = to_string( v );
        line = ps_alloc( (wcslen( text ) + 3) * sizeof(WCHAR) );
        wcscpy( line, text );
        wcscat( line, L"\r\n" );
        write_output( line );
    }
}

/* Write a value to the pipeline; an array goes element by element. */
void emit( struct interp *ip, struct psval *v )
{
    unsigned int i;

    if (v->type == PV_NULL) return;
    if (v->type == PV_ARRAY) for (i = 0; i < v->count; i++) emit_one( ip, v->items[i] );
    else emit_one( ip, v );
}

static struct psval *sink_value( struct sink *sink, BOOL always_array )
{
    if (always_array || sink->count > 1) return new_array( sink->items, sink->count );
    return sink->count ? sink->items[0] : ps_void;
}

/* Variables */

static struct scope *new_scope( struct scope *parent )
{
    struct scope *s = ps_alloc( sizeof(*s) );
    s->parent = parent;
    return s;
}

static struct psval **find_in_scope( struct scope *s, const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < s->count; i++) if (!wcsicmp( s->names[i], name )) return &s->values[i];
    return NULL;
}

static void set_in_scope( struct scope *s, const WCHAR *name, struct psval *v )
{
    struct psval **slot = find_in_scope( s, name );

    if (slot)
    {
        *slot = v;
        return;
    }
    if (s->count == s->size)
    {
        s->size = s->size ? s->size * 2 : 16;
        s->names = realloc( s->names, s->size * sizeof(*s->names) );
        s->values = realloc( s->values, s->size * sizeof(*s->values) );
    }
    s->names[s->count] = ps_strdup( name );
    s->values[s->count++] = v;
}

struct psval *get_var( struct interp *ip, const WCHAR *name )
{
    struct psval **slot;
    struct scope *s;

    for (s = ip->scope; s; s = s->parent) if ((slot = find_in_scope( s, name ))) return *slot;
    return ps_null;
}

/* Errors */

static struct psval *new_error( const WCHAR *cmd, WCHAR *message, BOOL soft )
{
    struct psval *v = new_value( PV_ERROR );

    v->str = message;
    v->str2 = cmd ? ps_strdup( cmd ) : NULL;
    v->soft = soft;
    return v;
}

static void print_error( struct interp *ip, struct psval *err )
{
    if (ip->quiet) return;
    fflush( stdout );
    if (err->str2) fwprintf( stderr, L"%s : %s\n", err->str2, err->str );
    else fwprintf( stderr, L"%s\n", err->str );
    fflush( stderr );
}

struct psval *arg( struct bound *args, const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < args->count; i++) if (!wcsicmp( args->names[i], name )) return args->values[i];
    return NULL;
}

/* What an error of a command does: -ErrorAction, else $ErrorActionPreference. */
enum error_action error_action( struct interp *ip, struct bound *args )
{
    struct psval *v = args ? arg( args, L"ErrorAction" ) : NULL;
    const WCHAR *str;

    if (!v) v = get_var( ip, L"ErrorActionPreference" );
    if (v->type == PV_INT) return v->u.i == 1 ? EA_STOP : (v->u.i == 0 || v->u.i == 4) ? EA_SILENT : EA_CONTINUE;
    str = to_string( v );
    if (!wcsicmp( str, L"Stop" )) return EA_STOP;
    if (!wcsicmp( str, L"SilentlyContinue" ) || !wcsicmp( str, L"Ignore" )) return EA_SILENT;
    return EA_CONTINUE;
}

/* An error that ends the statement: an exception of a method, a command
 * that does not exist, a failed conversion.  A try block catches it, and
 * $ErrorActionPreference = 'Stop' makes it end the script. */
void stmt_error( struct interp *ip, const WCHAR *format, ... )
{
    va_list args;

    va_start( args, format );
    ip->thrown = new_error( NULL, ps_vprintf( format, args ), TRUE );
    va_end( args );
    ip->flow = FLOW_THROW;
    ip->last_ok = FALSE;
    WINE_TRACE( "%s\n", debugstr_w(ip->thrown->str) );
}

/* An error of a command, which goes on unless it is told to stop. */
void cmd_error( struct interp *ip, struct bound *args, const WCHAR *cmd, const WCHAR *format, ... )
{
    struct psval *err;
    va_list va;

    va_start( va, format );
    err = new_error( cmd, ps_vprintf( format, va ), FALSE );
    va_end( va );
    ip->last_ok = FALSE;
    WINE_TRACE( "%s: %s\n", debugstr_w(cmd), debugstr_w(err->str) );
    switch (error_action( ip, args ))
    {
    case EA_SILENT:
        break;
    case EA_STOP:
        ip->thrown = err;
        ip->flow = FLOW_THROW;
        break;
    case EA_CONTINUE:
        print_error( ip, err );
        break;
    }
}

/* Parameters */

/* The parameter of the list that the given name means: its full name or an
 * unambiguous beginning.  A switch ends in '!' in the list. */
const WCHAR *match_param( const WCHAR *spec, const WCHAR *given, BOOL common, BOOL *is_switch )
{
    static const WCHAR common_spec[] = L"ErrorAction WarningAction Verbose! Debug! Confirm!";
    const WCHAR *specs[2] = { spec, common ? common_spec : NULL }, *p, *found = NULL;
    size_t len, word_len, found_len = 0;
    unsigned int i, matches = 0;
    BOOL found_switch = FALSE;

    if (common && !wcsicmp( given, L"ea" )) given = L"ErrorAction";
    len = wcslen( given );
    for (i = 0; i < 2; i++)
    {
        for (p = specs[i]; p && *p; p += word_len)
        {
            while (*p == ' ' || *p == '!') p++;
            if (!(word_len = wcscspn( p, L" !" ))) break;
            if (word_len < len || wcsnicmp( p, given, len )) continue;
            if (word_len == len)
            {
                *is_switch = p[word_len] == '!';
                return ps_strndup( p, word_len );
            }
            if (!matches++)
            {
                found = p;
                found_len = word_len;
                found_switch = p[word_len] == '!';
            }
        }
    }
    if (matches != 1) return NULL;
    *is_switch = found_switch;
    return ps_strndup( found, found_len );
}

static BOOL is_switch_param( const struct param *param )
{
    return param->type && !wcsicmp( param->type, L"switch" );
}

/* The parameters of a function or script as a list for match_param(). */
WCHAR *function_spec( struct node *func )
{
    size_t len = 1;
    unsigned int i;
    WCHAR *spec;

    for (i = 0; i < func->param_count; i++) len += wcslen( func->params[i].name ) + 2;
    spec = ps_alloc( len * sizeof(WCHAR) );
    for (i = 0; i < func->param_count; i++)
    {
        if (i) wcscat( spec, L" " );
        wcscat( spec, func->params[i].name );
        if (is_switch_param( &func->params[i] )) wcscat( spec, L"!" );
    }
    return spec;
}

static WCHAR *function_positional( struct node *func )
{
    size_t len = 1;
    unsigned int i;
    WCHAR *spec;

    for (i = 0; i < func->param_count; i++) len += wcslen( func->params[i].name ) + 1;
    spec = ps_alloc( len * sizeof(WCHAR) );
    for (i = 0; i < func->param_count; i++)
    {
        if (is_switch_param( &func->params[i] )) continue;
        if (spec[0]) wcscat( spec, L" " );
        wcscat( spec, func->params[i].name );
    }
    return spec;
}

static void bind_named( struct bound *b, const WCHAR *name, struct psval *value )
{
    if (b->count == ARRAY_SIZE(b->names)) return;
    b->names[b->count] = name;
    b->values[b->count++] = value;
}

/* Give the positional arguments to the positional parameters that are free. */
static void bind_positional( struct bound *b, const WCHAR *positional )
{
    unsigned int used = 0;
    const WCHAR *p = positional;
    size_t len;

    while (used < b->rest_count)
    {
        while (*p == ' ') p++;
        if (!(len = wcscspn( p, L" " )) || *p == '*') break;
        if (!arg( b, ps_strndup( p, len ) )) bind_named( b, ps_strndup( p, len ), b->rest[used++] );
        p += len;
    }
    memmove( b->rest, b->rest + used, (b->rest_count - used) * sizeof(*b->rest) );
    b->rest_count -= used;
}

/* Evaluate the arguments of a command and sort them by parameter. */
static BOOL bind_args( struct interp *ip, struct node *cmd, const WCHAR *spec, const WCHAR *positional,
                       BOOL common, struct bound *b )
{
    const WCHAR *name;
    struct psval *value;
    unsigned int i;
    BOOL is_switch;

    memset( b, 0, sizeof(*b) );
    for (i = 0; i < cmd->count; i++)
    {
        struct node *n = cmd->list[i];

        if (n->type != N_PARAMARG)
        {
            value = eval( ip, n );
            if (ip->flow) return FALSE;
            if (b->rest_count < ARRAY_SIZE(b->rest)) b->rest[b->rest_count++] = value;
            continue;
        }
        if (!(name = match_param( spec, n->name, common, &is_switch )))
        {
            stmt_error( ip, L"A parameter cannot be found that matches parameter name '%s'.", n->name );
            return FALSE;
        }
        if (n->a) value = eval( ip, n->a );
        else if (is_switch) value = new_bool( TRUE );
        else if (i + 1 < cmd->count && cmd->list[i + 1]->type != N_PARAMARG) value = eval( ip, cmd->list[++i] );
        else
        {
            stmt_error( ip, L"Missing an argument for parameter '%s'.", name );
            return FALSE;
        }
        if (ip->flow) return FALSE;
        bind_named( b, name, value );
    }
    bind_positional( b, positional );
    return TRUE;
}

/* Set the parameters of a function or script as variables of its scope. */
static void bind_params( struct interp *ip, struct node *owner, struct bound *b )
{
    struct psval *v;
    unsigned int i;

    for (i = 0; i < owner->param_count && !ip->flow; i++)
    {
        const struct param *param = &owner->params[i];

        if ((v = arg( b, param->name )))
        {
            if (is_switch_param( param )) v = new_bool( to_bool( v ) );
            else if (param->type) v = convert_value( ip, v, param->type );
        }
        else if (param->def) v = eval( ip, param->def );
        else if (param->mandatory)
        {
            ip->thrown = new_error( NULL, ps_printf( L"Cannot process command because of one or more missing "
                                                     L"mandatory parameters: %s.", param->name ), FALSE );
            ip->flow = FLOW_THROW;
            return;
        }
        else if (is_switch_param( param )) v = new_bool( FALSE );
        else if (param->type) v = convert_value( ip, ps_null, param->type );
        else v = ps_null;
        set_in_scope( ip->scope, param->name, v );
    }
    if (!owner->advanced) set_in_scope( ip->scope, L"args", new_array( b->rest, b->rest_count ) );
    else if (b->rest_count && !ip->flow)
    {
        ip->thrown = new_error( NULL, ps_printf( L"A positional parameter cannot be found that accepts "
                                                 L"argument '%s'.", to_string( b->rest[0] ) ), FALSE );
        ip->flow = FLOW_THROW;
    }
}

/* Expressions */

static struct psval *collect_block( struct interp *ip, struct node *block, BOOL always_array )
{
    struct sink sink = { 0 }, *prev = ip->out;

    ip->out = &sink;
    exec_block( ip, block );
    ip->out = prev;
    return sink_value( &sink, always_array );
}

/* The value of a statement where a value is needed.  An expression keeps
 * its value as it is; a command gives what it wrote to the pipeline. */
static struct psval *capture( struct interp *ip, struct node *stmt )
{
    struct sink sink = { 0 }, *prev = ip->out;

    if (stmt->type == N_PIPELINE && stmt->count == 1 && stmt->list[0]->type != N_COMMAND)
        return eval( ip, stmt->list[0] );
    ip->out = &sink;
    exec( ip, stmt );
    ip->out = prev;
    return sink_value( &sink, FALSE );
}

static struct psval *filter_array( struct psval *array, int op, struct psval *r, BOOL cs );

static BOOL compare_one( int op, struct psval *l, struct psval *r, BOOL cs )
{
    BOOL li, ri;
    double ld, rd;
    int order;

    switch (op)
    {
    case OP_EQ:      return values_equal( l, r, cs );
    case OP_NE:      return !values_equal( l, r, cs );
    case OP_LIKE:    return wildcard_match( to_string( l ), to_string( r ), cs );
    case OP_NOTLIKE: return !wildcard_match( to_string( l ), to_string( r ), cs );
    }
    if ((l->type == PV_DATETIME || l->type == PV_TIMESPAN) && r->type == l->type)
        order = l->u.i < r->u.i ? -1 : l->u.i > r->u.i;
    else if (l->type == PV_STRING)
        order = compare_strings( l->str, to_string( r ), cs );
    else if (to_number( l, &ld, &li ) && to_number( r, &rd, &ri ))
        order = ld < rd ? -1 : ld > rd;
    else return FALSE;
    switch (op)
    {
    case OP_GT: return order > 0;
    case OP_GE: return order >= 0;
    case OP_LT: return order < 0;
    default:    return order <= 0;
    }
}

static struct psval *filter_array( struct psval *array, int op, struct psval *r, BOOL cs )
{
    struct psval *ret = new_array( NULL, 0 );
    unsigned int i;

    for (i = 0; i < array->count; i++)
        if (compare_one( op, array->items[i], r, cs )) array_add( ret, array->items[i] );
    return ret;
}

static BOOL array_contains( struct psval *array, struct psval *v, BOOL cs )
{
    unsigned int i;

    if (array->type != PV_ARRAY) return values_equal( array, v, cs );
    for (i = 0; i < array->count; i++) if (values_equal( array->items[i], v, cs )) return TRUE;
    return FALSE;
}

static struct psval *join_values( struct psval *v, const WCHAR *separator )
{
    unsigned int i;
    size_t len = 1;
    WCHAR *ret;

    if (v->type != PV_ARRAY) return new_string( to_string( v ) );
    for (i = 0; i < v->count; i++) len += wcslen( to_string( v->items[i] ) ) + wcslen( separator );
    ret = ps_alloc( len * sizeof(WCHAR) );
    for (i = 0; i < v->count; i++)
    {
        if (i) wcscat( ret, separator );
        wcscat( ret, to_string( v->items[i] ) );
    }
    return new_string( ret );
}

static struct psval *new_ticks( enum pv_type type, LONGLONG ticks )
{
    struct psval *v = new_value( type );
    v->u.i = ticks;
    return v;
}

static struct psval *binary_op( struct interp *ip, int op, struct psval *l, struct psval *r )
{
    BOOL cs = !!(op & OP_CASE_SENSITIVE), li, ri;
    struct psval *ret;
    double ld, rd;
    unsigned int i;
    WCHAR *str;

    op &= 0xff;
    switch (op)
    {
    case OP_EQ: case OP_NE: case OP_GT: case OP_GE: case OP_LT: case OP_LE: case OP_LIKE: case OP_NOTLIKE:
        if (l->type == PV_ARRAY) return filter_array( l, op, r, cs );
        return new_bool( compare_one( op, l, r, cs ) );
    case OP_CONTAINS:    return new_bool( array_contains( l, r, cs ) );
    case OP_NOTCONTAINS: return new_bool( !array_contains( l, r, cs ) );
    case OP_IN:          return new_bool( array_contains( r, l, cs ) );
    case OP_NOTIN:       return new_bool( !array_contains( r, l, cs ) );
    case OP_JOIN:        return join_values( l, to_string( r ) );
    case OP_ADD:
        if (l->type == PV_ARRAY)
        {
            ret = new_array( l->items, l->count );
            if (r->type == PV_ARRAY) for (i = 0; i < r->count; i++) array_add( ret, r->items[i] );
            else array_add( ret, r );
            return ret;
        }
        if (l->type == PV_STRING)
        {
            WCHAR *rs = to_string( r );

            str = ps_alloc( (wcslen( l->str ) + wcslen( rs ) + 1) * sizeof(WCHAR) );
            wcscpy( str, l->str );
            wcscat( str, rs );
            return new_string( str );
        }
        if (l->type == PV_NULL) return r;
        if ((l->type == PV_DATETIME || l->type == PV_TIMESPAN) && r->type == PV_TIMESPAN)
            return new_ticks( l->type, l->u.i + r->u.i );
        break;
    case OP_SUB:
        if (l->type == PV_DATETIME && r->type == PV_DATETIME) return new_ticks( PV_TIMESPAN, l->u.i - r->u.i );
        if ((l->type == PV_DATETIME || l->type == PV_TIMESPAN) && r->type == PV_TIMESPAN)
            return new_ticks( l->type, l->u.i - r->u.i );
        break;
    case OP_MUL:
        if (l->type == PV_STRING)
        {
            LONGLONG count = to_int( r );
            size_t len = wcslen( l->str );

            if (count < 0 || count * len > 0x100000) count = 0;
            str = ps_alloc( (count * len + 1) * sizeof(WCHAR) );
            for (i = 0; i < count; i++) wcscat( str, l->str );
            return new_string( str );
        }
        break;
    }
    if (!to_number( l, &ld, &li ) || !to_number( r, &rd, &ri ))
    {
        stmt_error( ip, L"Cannot convert value \"%s\" to type \"System.Double\".",
                    to_string( to_number( l, &ld, &li ) ? r : l ) );
        return ps_null;
    }
    switch (op)
    {
    case OP_ADD: ld += rd; break;
    case OP_SUB: ld -= rd; break;
    case OP_MUL: ld *= rd; break;
    case OP_DIV:
    case OP_MOD:
        if (!rd)
        {
            stmt_error( ip, L"Attempted to divide by zero." );
            return ps_null;
        }
        if (op == OP_MOD) ld = ld - rd * (LONGLONG)(ld / rd);
        else
        {
            if (li && ri && (LONGLONG)ld % (LONGLONG)rd) li = FALSE;
            ld /= rd;
        }
        break;
    }
    if (li && ri) return new_int( ld );
    return new_double( ld );
}

static struct psval *eval_var( struct interp *ip, struct node *n )
{
    struct psval **slot;
    WCHAR *buf;
    DWORD len;

    switch (n->op)
    {
    case VAR_ENV:
        if (!(len = GetEnvironmentVariableW( n->name, NULL, 0 ))) return ps_null;
        buf = ps_alloc( len * sizeof(WCHAR) );
        GetEnvironmentVariableW( n->name, buf, len );
        return new_string( buf );
    case VAR_SCRIPT:
        return (slot = find_in_scope( ip->global, n->name )) ? *slot : ps_null;
    }
    if (!wcscmp( n->name, L"?" )) return new_bool( ip->prev_ok );
    if (ip->ran_native && !wcsicmp( n->name, L"LASTEXITCODE" )) return new_int( ip->last_exit );
    return get_var( ip, n->name );
}

static struct psval *eval_index( struct interp *ip, struct psval *obj, struct psval *index )
{
    LONGLONG i;
    struct psval *v;

    switch (obj->type)
    {
    case PV_NULL:
        stmt_error( ip, L"Cannot index into a null array." );
        return ps_null;
    case PV_HASH:
        return (v = hash_get( obj, to_string( index ) )) ? v : ps_null;
    case PV_ARRAY:
        i = to_int( index );
        if (i < 0) i += obj->count;
        return i >= 0 && i < obj->count ? obj->items[i] : ps_null;
    case PV_STRING:
        i = to_int( index );
        if (i < 0) i += wcslen( obj->str );
        return i >= 0 && i < wcslen( obj->str ) ? new_string( ps_strndup( obj->str + i, 1 ) ) : ps_null;
    default:
        return to_int( index ) ? ps_null : obj;
    }
}

static struct psval *eval( struct interp *ip, struct node *n )
{
    struct psval *v, *l, *r, *args[8];
    unsigned int i, count;
    WCHAR *str, *part;

    if (ip->flow) return ps_null;
    switch (n->type)
    {
    case N_CONST:
        return n->value;
    case N_EXPAND:
        str = ps_strdup( L"" );
        for (i = 0; i < n->count; i++)
        {
            part = to_string( eval( ip, n->list[i] ) );
            if (ip->flow) return ps_null;
            str = realloc( str, (wcslen( str ) + wcslen( part ) + 1) * sizeof(WCHAR) );
            wcscat( str, part );
        }
        return new_string( str );
    case N_VAR:
        return eval_var( ip, n );
    case N_MEMBER:
        v = eval( ip, n->a );
        if (ip->flow) return ps_null;
        return get_member( ip, v, n->name );
    case N_INVOKE:
    case N_STATIC:
        v = n->type == N_INVOKE ? eval( ip, n->a ) : ps_null;
        count = min( n->count, ARRAY_SIZE(args) );
        for (i = 0; i < count; i++) args[i] = eval( ip, n->list[i] );
        if (ip->flow) return ps_null;
        if (n->type == N_INVOKE) return call_method( ip, v, n->name, args, count );
        return call_static( ip, n->name, n->name2, n->op, args, count );
    case N_CAST:
        v = eval( ip, n->a );
        if (ip->flow) return ps_null;
        return convert_value( ip, v, n->name );
    case N_ARRAYEXPR:
        if (n->a->count == 1)
        {
            v = capture( ip, n->a->list[0] );
            if (v->type == PV_ARRAY) return v;
            return v == ps_void ? new_array( NULL, 0 ) : new_array( &v, 1 );
        }
        return collect_block( ip, n->a, TRUE );
    case N_SUBEXPR:
        if (n->a->count == 1) return capture( ip, n->a->list[0] );
        return collect_block( ip, n->a, FALSE );
    case N_HASH:
        v = new_value( PV_HASH );
        for (i = 0; i + 1 < n->count && !ip->flow; i += 2)
            hash_set( v, n->list[i]->value->str, capture( ip, n->list[i + 1] ) );
        return v;
    case N_UNARY:
        v = eval( ip, n->a );
        if (ip->flow) return ps_null;
        switch (n->op)
        {
        case OP_NOT:  return new_bool( !to_bool( v ) );
        case OP_JOIN: return join_values( v, L"" );
        default:      return binary_op( ip, OP_SUB, new_int( 0 ), v );
        }
    case N_BINARY:
        l = eval( ip, n->a );
        if (ip->flow) return ps_null;
        if (n->op == OP_AND && !to_bool( l )) return new_bool( FALSE );
        if (n->op == OP_OR && to_bool( l )) return new_bool( TRUE );
        r = eval( ip, n->b );
        if (ip->flow) return ps_null;
        if (n->op == OP_AND || n->op == OP_OR) return new_bool( to_bool( r ) );
        if (n->op == OP_XOR) return new_bool( to_bool( l ) != to_bool( r ) );
        return binary_op( ip, n->op, l, r );
    case N_INDEX:
        l = eval( ip, n->a );
        r = eval( ip, n->b );
        if (ip->flow) return ps_null;
        return eval_index( ip, l, r );
    case N_COMMA:
        v = new_array( NULL, 0 );
        for (i = 0; i < n->count; i++) array_add( v, eval( ip, n->list[i] ) );
        return v;
    default:
        return capture( ip, n );
    }
}

/* Commands */

static struct node *find_function( struct interp *ip, const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < ip->func_count; i++) if (!wcsicmp( ip->funcs[i]->name, name )) return ip->funcs[i];
    return NULL;
}

static void call_function( struct interp *ip, struct node *func, struct node *cmd )
{
    struct scope *scope = new_scope( ip->scope );
    struct bound b;

    if (!bind_args( ip, cmd, function_spec( func ), function_positional( func ), FALSE, &b )) return;
    ip->scope = scope;
    bind_params( ip, func, &b );
    if (!ip->flow) exec_block( ip, func->a );
    ip->scope = scope->parent;
    if (ip->flow == FLOW_RETURN) ip->flow = FLOW_NONE;
}

/* The arguments of a program as the words of its command line. */
static void call_native( struct interp *ip, const WCHAR *path, struct node *cmd )
{
    struct psval *v, *args = new_array( NULL, 0 );
    unsigned int i, j;

    for (i = 0; i < cmd->count; i++)
    {
        struct node *n = cmd->list[i];

        if (n->type == N_PARAMARG)
        {
            if (n->a) v = new_string( ps_printf( L"-%s:%s", n->name, to_string( eval( ip, n->a ) ) ) );
            else v = new_string( ps_printf( L"-%s", n->name ) );
        }
        else if (n->type == N_CONST && n->name) v = new_string( n->name );
        else v = eval( ip, n );
        if (ip->flow) return;
        if (v->type == PV_ARRAY) for (j = 0; j < v->count; j++) array_add( args, v->items[j] );
        else array_add( args, v );
    }
    run_native( ip, path, args->items, args->count, cmd->op );
}

static void run_command( struct interp *ip, struct node *cmd, struct psval **input, unsigned int input_count )
{
    struct sink discard = { 0 }, *prev = ip->out;
    const struct cmdlet *cmdlet;
    const WCHAR *name = cmd->name;
    WCHAR path[MAX_PATH];
    struct node *func;
    struct bound b;

    if (!name)
    {
        name = to_string( eval( ip, cmd->a ) );
        if (ip->flow) return;
    }
    if (cmd->op & REDIR_OUT_NULL) ip->out = &discard;
    if (cmd->op & REDIR_ERR_NULL) ip->quiet++;

    if ((func = find_function( ip, name ))) call_function( ip, func, cmd );
    else if ((cmdlet = find_cmdlet( name )))
    {
        if (bind_args( ip, cmd, cmdlet->params, cmdlet->positional, TRUE, &b ))
            cmdlet->func( ip, &b, input, input_count );
    }
    else if (find_native( name, path, ARRAY_SIZE(path) )) call_native( ip, path, cmd );
    else stmt_error( ip, L"The term '%s' is not recognized as the name of a cmdlet, function, script file, "
                     L"or operable program.", name );

    if (cmd->op & REDIR_ERR_NULL) ip->quiet--;
    ip->out = prev;
}

/* Statements */

static void exec_pipeline( struct interp *ip, struct node *pipe )
{
    struct sink *final = ip->out, stage = { 0 };
    struct psval **input = NULL;
    unsigned int i, input_count = 0;

    for (i = 0; i < pipe->count && !ip->flow; i++)
    {
        struct node *n = pipe->list[i];

        memset( &stage, 0, sizeof(stage) );
        ip->out = i == pipe->count - 1 ? final : &stage;
        if (n->type == N_COMMAND) run_command( ip, n, input, input_count );
        else emit( ip, eval( ip, n ) );
        input = stage.items;
        input_count = stage.count;
    }
    ip->out = final;
}

static void exec_assign( struct interp *ip, struct node *n )
{
    struct psval *v = capture( ip, n->b ), *obj, *index;
    struct node *target = n->a;
    LONGLONG i;

    if (ip->flow) return;
    if (n->op != '=')
    {
        v = binary_op( ip, n->op == '+' ? OP_ADD : OP_SUB, eval( ip, target ), v );
        if (ip->flow) return;
    }
    if (n->name)
    {
        v = convert_value( ip, v, n->name );
        if (ip->flow) return;
    }
    switch (target->type)
    {
    case N_VAR:
        if (target->op == VAR_ENV) SetEnvironmentVariableW( target->name, v->type == PV_NULL ? NULL : to_string( v ) );
        else set_in_scope( target->op == VAR_SCRIPT ? ip->global : ip->scope, target->name, v );
        break;
    case N_MEMBER:
        obj = eval( ip, target->a );
        if (ip->flow) return;
        if (obj->type == PV_HASH) hash_set( obj, target->name, v );
        else stmt_error( ip, L"The property '%s' cannot be found on this object. Verify that the property "
                         L"exists and can be set.", target->name );
        break;
    case N_INDEX:
        obj = eval( ip, target->a );
        index = eval( ip, target->b );
        if (ip->flow) return;
        if (obj->type == PV_HASH) hash_set( obj, to_string( index ), v );
        else if (obj->type == PV_ARRAY)
        {
            i = to_int( index );
            if (i < 0) i += obj->count;
            if (i >= 0 && i < obj->count) obj->items[i] = v;
            else stmt_error( ip, L"Index was outside the bounds of the array." );
        }
        else stmt_error( ip, L"Unable to index into an object of this type." );
        break;
    default:    /* $null = ... */
        break;
    }
}

/* The body of a loop.  FALSE if the loop ends. */
static BOOL exec_loop_body( struct interp *ip, struct node *body )
{
    exec_block( ip, body );
    if (ip->flow == FLOW_CONTINUE) ip->flow = FLOW_NONE;
    else if (ip->flow == FLOW_BREAK)
    {
        ip->flow = FLOW_NONE;
        return FALSE;
    }
    return !ip->flow;
}

static void exec_switch( struct interp *ip, struct node *n )
{
    struct psval *value = capture( ip, n->a ), *v, *key;
    unsigned int i, j, count = 1;
    BOOL matched;

    if (ip->flow) return;
    if (value->type == PV_ARRAY) count = value->count;
    for (j = 0; j < count; j++)
    {
        v = value->type == PV_ARRAY ? value->items[j] : value;
        matched = FALSE;
        for (i = 0; i + 1 < n->count && !ip->flow; i += 2)
        {
            key = eval( ip, n->list[i] );
            if (ip->flow) return;
            if (!values_equal( v, key, FALSE ) && !values_equal( key, v, FALSE )) continue;
            matched = TRUE;
            exec_block( ip, n->list[i + 1] );
        }
        if (!matched && n->c && !ip->flow) exec_block( ip, n->c );
        if (ip->flow == FLOW_CONTINUE) ip->flow = FLOW_NONE;
        else if (ip->flow == FLOW_BREAK)
        {
            ip->flow = FLOW_NONE;
            return;
        }
        if (ip->flow) return;
    }
}

static void exec_try( struct interp *ip, struct node *n )
{
    struct psval *thrown, *prev;
    enum flow flow;
    int exit_code;

    if (n->b) ip->try_depth++;
    exec_block( ip, n->a );
    if (n->b) ip->try_depth--;

    if (ip->flow == FLOW_THROW && n->b)
    {
        ip->flow = FLOW_NONE;
        prev = get_var( ip, L"_" );
        set_in_scope( ip->scope, L"_", ip->thrown );
        exec_block( ip, n->b );
        set_in_scope( ip->scope, L"_", prev );
    }
    if (n->c)
    {
        /* the block runs whatever leaves the try statement, and that goes on afterwards */
        flow = ip->flow;
        thrown = ip->thrown;
        exit_code = ip->exit_code;
        ip->flow = FLOW_NONE;
        exec_block( ip, n->c );
        if (!ip->flow)
        {
            ip->flow = flow;
            ip->thrown = thrown;
            ip->exit_code = exit_code;
        }
    }
}

static void exec( struct interp *ip, struct node *n )
{
    struct psval *v;
    unsigned int i;

    if (ip->flow) return;
    switch (n->type)
    {
    case N_PIPELINE:
        exec_pipeline( ip, n );
        break;
    case N_ASSIGN:
        exec_assign( ip, n );
        break;
    case N_IF:
        for (i = 0; i + 1 < n->count; i += 2)
        {
            v = capture( ip, n->list[i] );
            if (ip->flow) return;
            if (!to_bool( v )) continue;
            exec_block( ip, n->list[i + 1] );
            return;
        }
        if (n->c) exec_block( ip, n->c );
        break;
    case N_WHILE:
        for (;;)
        {
            v = capture( ip, n->a );
            if (ip->flow || !to_bool( v ) || !exec_loop_body( ip, n->b )) break;
        }
        break;
    case N_FOREACH:
        v = capture( ip, n->a );
        if (ip->flow || v->type == PV_NULL) break;
        if (v->type != PV_ARRAY) v = new_array( &v, 1 );
        for (i = 0; i < v->count; i++)
        {
            set_in_scope( ip->scope, n->name, v->items[i] );
            if (!exec_loop_body( ip, n->b )) break;
        }
        break;
    case N_SWITCH:
        exec_switch( ip, n );
        break;
    case N_TRY:
        exec_try( ip, n );
        break;
    case N_FUNCTION:
        for (i = 0; i < ip->func_count; i++) if (!wcsicmp( ip->funcs[i]->name, n->name )) break;
        if (i == ip->func_count)
        {
            ip->funcs = realloc( ip->funcs, (ip->func_count + 1) * sizeof(*ip->funcs) );
            ip->func_count++;
        }
        ip->funcs[i] = n;
        break;
    case N_RETURN:
        if (n->a) exec( ip, n->a );
        if (!ip->flow) ip->flow = FLOW_RETURN;
        break;
    case N_EXIT:
        v = n->a ? capture( ip, n->a ) : ps_null;
        if (ip->flow) return;
        ip->exit_code = to_int( v );
        ip->flow = FLOW_EXIT;
        break;
    case N_THROW:
        /* without a value in a catch block: the error that was caught, again */
        v = n->a ? capture( ip, n->a ) : get_var( ip, L"_" );
        if (ip->flow) return;
        if (v->type == PV_ERROR)
        {
            ip->thrown = new_error( v->str2, v->str, FALSE );
        }
        else ip->thrown = new_error( NULL, n->a ? to_string( v ) : ps_strdup( L"ScriptHalted" ), FALSE );
        ip->flow = FLOW_THROW;
        ip->last_ok = FALSE;
        break;
    case N_BREAK:
        ip->flow = FLOW_BREAK;
        break;
    case N_CONTINUE:
        ip->flow = FLOW_CONTINUE;
        break;
    case N_BLOCK:
        exec_block( ip, n );
        break;
    default:
        emit( ip, eval( ip, n ) );
        break;
    }
}

static void exec_block( struct interp *ip, struct node *block )
{
    unsigned int i;

    for (i = 0; i < block->count && !ip->flow; i++)
    {
        ip->prev_ok = ip->last_ok;
        ip->last_ok = TRUE;
        exec( ip, block->list[i] );
        /* an error that ends only its statement, unless something catches it */
        if (ip->flow == FLOW_THROW && ip->thrown->soft && !ip->try_depth)
        {
            enum error_action action = error_action( ip, NULL );

            if (action == EA_STOP) return;
            if (action == EA_CONTINUE) print_error( ip, ip->thrown );
            ip->flow = FLOW_NONE;
            ip->last_ok = FALSE;
        }
    }
}

/* The arguments behind the script on the command line, which arrive as
 * strings: -Name value, -Name:value, -Switch and positional ones. */
static void bind_script_args( struct interp *ip, struct node *script, int argc, WCHAR *argv[] )
{
    const WCHAR *spec = function_spec( script ), *name;
    struct bound b = { 0 };
    BOOL is_switch;
    WCHAR *colon;
    int i;

    for (i = 0; i < argc; i++)
    {
        if (argv[i][0] == '-' && iswalpha( argv[i][1] ))
        {
            colon = wcschr( argv[i], ':' );
            name = ps_strndup( argv[i] + 1, colon ? colon - argv[i] - 1 : wcslen( argv[i] + 1 ) );
            if ((name = match_param( spec, name, FALSE, &is_switch )))
            {
                if (colon && is_switch)
                    bind_named( &b, name, new_bool( wcsicmp( colon + 1, L"$false" ) && wcscmp( colon + 1, L"0" ) ) );
                else if (colon) bind_named( &b, name, new_string( colon + 1 ) );
                else if (is_switch) bind_named( &b, name, new_bool( TRUE ) );
                else if (i + 1 < argc) bind_named( &b, name, new_string( argv[++i] ) );
                else
                {
                    ip->thrown = new_error( NULL, ps_printf( L"Missing an argument for parameter '%s'.", name ), FALSE );
                    ip->flow = FLOW_THROW;
                    return;
                }
                continue;
            }
        }
        if (b.rest_count < ARRAY_SIZE(b.rest)) b.rest[b.rest_count++] = new_string( argv[i] );
    }
    bind_positional( &b, function_positional( script ) );
    bind_params( ip, script, &b );
}

static struct psval *new_hash( void )
{
    return new_value( PV_HASH );
}

static void init_variables( struct interp *ip, const WCHAR *path )
{
    struct psval *version = new_hash(), *table = new_hash(), *invocation = new_hash(), *command = new_hash();
    WCHAR full[MAX_PATH] = L"", *file = NULL;

    if (path && !GetFullPathNameW( path, ARRAY_SIZE(full), full, &file )) full[0] = 0;
    set_in_scope( ip->global, L"ErrorActionPreference", new_string( L"Continue" ) );
    set_in_scope( ip->global, L"ProgressPreference", new_string( L"Continue" ) );
    set_in_scope( ip->global, L"VerbosePreference", new_string( L"SilentlyContinue" ) );
    set_in_scope( ip->global, L"DebugPreference", new_string( L"SilentlyContinue" ) );
    set_in_scope( ip->global, L"WarningPreference", new_string( L"Continue" ) );
    set_in_scope( ip->global, L"ConfirmPreference", new_string( L"High" ) );
    set_in_scope( ip->global, L"pid", new_int( GetCurrentProcessId() ) );
    set_in_scope( ip->global, L"PSCommandPath", new_string( full ) );

    hash_set( command, L"Path", new_string( full ) );
    hash_set( command, L"Definition", new_string( full ) );
    hash_set( command, L"Name", new_string( file ? file : L"" ) );
    hash_set( invocation, L"MyCommand", command );
    set_in_scope( ip->global, L"MyInvocation", invocation );

    if (file && file > full) file[-1] = 0;
    set_in_scope( ip->global, L"PSScriptRoot", new_string( file ? full : L"" ) );

    /* the PowerShell that ships with Windows 10 22H2 */
    hash_set( version, L"Major", new_int( 5 ) );
    hash_set( version, L"Minor", new_int( 1 ) );
    hash_set( version, L"Build", new_int( 19041 ) );
    hash_set( version, L"Revision", new_int( 6456 ) );
    hash_set( table, L"PSVersion", version );
    hash_set( table, L"PSEdition", new_string( L"Desktop" ) );
    set_in_scope( ip->global, L"PSVersionTable", table );
}

/* Carry out a script if all of it is understood and it has something the
 * line-by-line subset in main.c cannot do.  FALSE leaves it to that subset,
 * nothing has been executed then.
 *
 * The exit code is that of an exit statement; 1 for an error that ended the
 * script; otherwise 0 for a file and, for a command string, whether its last
 * statement succeeded. */
BOOL run_interpreter( const WCHAR *text, const WCHAR *path, int argc, WCHAR *argv[], BOOL file, int *exit_code )
{
    struct sink console = { 0 };
    struct interp ip = { 0 };
    const WCHAR *error = NULL;
    struct node *script;
    BOOL structured;

    if (!(script = parse_script( text, &error )))
    {
        WINE_TRACE( "not parsed: %s\n", debugstr_w(error) );
        return FALSE;
    }
    if (!check_script( script, &structured, &error ))
    {
        WINE_TRACE( "not interpreted: %s\n", debugstr_w(error) );
        return FALSE;
    }
    if (!structured) return FALSE;

    WINE_TRACE( "interpreting %s with %d arguments\n", debugstr_w(path), argc );
    console.console = TRUE;
    ip.out = &console;
    ip.global = ip.scope = new_scope( NULL );
    ip.last_ok = ip.prev_ok = TRUE;
    init_variables( &ip, path );
    bind_script_args( &ip, script, argc, argv );
    exec_block( &ip, script );

    switch (ip.flow)
    {
    case FLOW_EXIT:
        *exit_code = ip.exit_code;
        break;
    case FLOW_THROW:
        print_error( &ip, ip.thrown );
        *exit_code = 1;
        break;
    default:
        *exit_code = file || ip.last_ok ? 0 : 1;
        break;
    }
    fflush( stdout );
    WINE_TRACE( "exit code %d\n", *exit_code );
    return TRUE;
}
