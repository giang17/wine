/*
 * Script interpreter for the PowerShell subset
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

#ifndef __POWERSHELL_SCRIPT_H
#define __POWERSHELL_SCRIPT_H

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* Values.  Nothing is freed: the process ends with the script. */

enum pv_type
{
    PV_NULL,
    PV_BOOL,
    PV_INT,
    PV_DOUBLE,
    PV_STRING,
    PV_ENUM,        /* str: name, u.i: number */
    PV_ARRAY,
    PV_HASH,
    PV_TIMESPAN,    /* u.i: 100 ns ticks */
    PV_DATETIME,    /* u.i: FILETIME ticks, local time */
    PV_SERVICE,     /* str: service name, str2: display name */
    PV_PROCESS,     /* u.i: process id, str: name, obj: handle or NULL */
    PV_CIM,         /* obj: IWbemClassObject, str: class name */
    PV_ERROR,       /* str: message, str2: command, soft: statement-terminating only */
    PV_EXCEPTION,   /* str: message */
};

struct psval
{
    enum pv_type type;
    union
    {
        BOOL b;
        LONGLONG i;
        double d;
    } u;
    WCHAR *str;
    WCHAR *str2;
    struct psval **items;       /* array elements, hash values */
    WCHAR **keys;               /* hash keys */
    unsigned int count;
    void *obj;
    BOOL soft;
};

/* Syntax tree */

enum node_type
{
    /* expressions */
    N_CONST,        /* value; name: the source text of a bare number */
    N_EXPAND,       /* list: parts of an expandable string */
    N_VAR,          /* name; op: VAR_xxx */
    N_MEMBER,       /* a.name */
    N_INVOKE,       /* a.name( list ) */
    N_STATIC,       /* [name]::name2, op != 0: called with list */
    N_CAST,         /* [name]a */
    N_ARRAYEXPR,    /* @( a: block ) */
    N_HASH,         /* list: key, value, key, value, ... */
    N_UNARY,        /* op a */
    N_BINARY,       /* a op b */
    N_SUBEXPR,      /* ( a: block ) or $( a: block ) */
    N_INDEX,        /* a[b] */
    N_COMMA,        /* list */
    /* statements */
    N_PIPELINE,     /* list: an expression or command, then commands */
    N_COMMAND,      /* name or a (invocation operator); list: arguments; op: REDIR_xxx */
    N_PARAMARG,     /* -name[:a] */
    N_ASSIGN,       /* a op= b; name: type of a typed assignment */
    N_IF,           /* list: condition, block, ...; c: else block */
    N_WHILE,        /* a: condition, b: block */
    N_FOREACH,      /* name in a, b: block */
    N_SWITCH,       /* a: value; list: key, block, ...; c: default block */
    N_TRY,          /* a: block, b: catch block, c: finally block */
    N_FUNCTION,     /* name, params, a: block */
    N_RETURN,       /* a: optional statement */
    N_EXIT,
    N_THROW,
    N_BREAK,
    N_CONTINUE,
    N_BLOCK,        /* list: statements; params for a script */
};

enum
{
    VAR_PLAIN,
    VAR_ENV,        /* $env:name */
    VAR_SCRIPT,     /* $script:name, $global:name */
};

enum
{
    REDIR_OUT_NULL    = 1,  /* > $null */
    REDIR_ERR_NULL    = 2,  /* 2> $null */
    REDIR_ERR_TO_OUT  = 4,  /* 2>&1 */
    CMD_INVOKE        = 8,  /* & <command> */
};

enum
{
    OP_NONE,
    OP_AND, OP_OR, OP_XOR,
    OP_EQ, OP_NE, OP_GT, OP_GE, OP_LT, OP_LE, OP_LIKE, OP_NOTLIKE,
    OP_CONTAINS, OP_NOTCONTAINS, OP_IN, OP_NOTIN, OP_JOIN,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_NOT, OP_NEG,
    OP_UNSUPPORTED,
    OP_CASE_SENSITIVE = 0x100,
};

struct node;

struct param
{
    WCHAR *name;
    WCHAR *type;                /* NULL if untyped */
    struct node *def;           /* default value or NULL */
    BOOL mandatory;
};

struct node
{
    enum node_type type;
    int op;
    WCHAR *name;
    WCHAR *name2;
    struct psval *value;
    struct node *a, *b, *c;
    struct node **list;
    unsigned int count;
    struct param *params;
    unsigned int param_count;
    BOOL has_params;            /* a param() block or parameter list is present */
    BOOL advanced;              /* [CmdletBinding()] or a [Parameter()]: no $args, no surplus arguments */
};

/* Interpreter state */

struct sink
{
    struct psval **items;
    unsigned int count, size;
    BOOL console;               /* write to stdout instead of collecting */
};

enum flow
{
    FLOW_NONE,
    FLOW_BREAK,
    FLOW_CONTINUE,
    FLOW_RETURN,
    FLOW_EXIT,
    FLOW_THROW,
};

struct scope
{
    struct scope *parent;
    WCHAR **names;
    struct psval **values;
    unsigned int count, size;
};

struct interp
{
    enum flow flow;
    struct psval *thrown;       /* the error of FLOW_THROW */
    int exit_code;
    struct sink *out;
    struct scope *scope, *global;
    struct node **funcs;
    unsigned int func_count;
    unsigned int try_depth;     /* try blocks with a catch around the current statement */
    unsigned int quiet;         /* errors are not written (2> $null) */
    BOOL last_ok;               /* the statement that runs has not failed so far */
    BOOL prev_ok;               /* $?: the statement before it succeeded */
    LONGLONG last_exit;         /* $LASTEXITCODE */
    BOOL ran_native;            /* a program has run, $LASTEXITCODE has a value */
};

/* Arguments of a command after binding */
struct bound
{
    const WCHAR *names[32];
    struct psval *values[32];
    unsigned int count;
    struct psval *rest[32];     /* positional arguments no parameter took */
    unsigned int rest_count;
};

struct cmdlet
{
    const WCHAR *name;
    const WCHAR *params;        /* parameter names separated by blanks, a switch ends in '!' */
    const WCHAR *positional;    /* the parameters that take positional arguments, in order */
    void (*func)( struct interp *ip, struct bound *args, struct psval **input, unsigned int input_count );
    BOOL legacy;                /* the line-by-line subset in main.c carries it out as well */
};

enum error_action
{
    EA_SILENT,
    EA_STOP,
    EA_CONTINUE,
};

/* main.c */
extern void write_output( const WCHAR *text );
extern LSTATUS open_registry_path( const WCHAR *path, HKEY *key );

/* parse.c */
extern struct node *parse_script( const WCHAR *text, const WCHAR **error );
extern BOOL check_script( struct node *script, BOOL *structured, const WCHAR **error );

/* eval.c */
extern struct psval ps_null_value;
extern struct psval ps_void_value;
#define ps_null (&ps_null_value)
#define ps_void (&ps_void_value)     /* what a command that wrote nothing gives: null, but no element of @() */
extern void *ps_alloc( size_t size );
extern WCHAR *ps_strdup( const WCHAR *str );
extern WCHAR *ps_strndup( const WCHAR *str, size_t len );
extern WCHAR *ps_printf( const WCHAR *format, ... );
extern struct psval *new_value( enum pv_type type );
extern struct psval *new_bool( BOOL b );
extern struct psval *new_int( LONGLONG i );
extern struct psval *new_double( double d );
extern struct psval *new_string( const WCHAR *str );
extern struct psval *new_enum( const WCHAR *name, LONGLONG number );
extern struct psval *new_array( struct psval **items, unsigned int count );
extern void array_add( struct psval *array, struct psval *item );
extern struct psval *hash_get( struct psval *hash, const WCHAR *key );
extern void hash_set( struct psval *hash, const WCHAR *key, struct psval *value );
extern WCHAR *to_string( struct psval *v );
extern BOOL to_bool( struct psval *v );
extern BOOL to_number( struct psval *v, double *d, BOOL *integer );
extern LONGLONG to_int( struct psval *v );
extern BOOL values_equal( struct psval *l, struct psval *r, BOOL case_sensitive );
extern BOOL wildcard_match( const WCHAR *str, const WCHAR *pattern, BOOL case_sensitive );
extern void emit( struct interp *ip, struct psval *v );
extern void sink_add( struct sink *sink, struct psval *v );
extern struct psval *get_var( struct interp *ip, const WCHAR *name );
extern void stmt_error( struct interp *ip, const WCHAR *format, ... );
extern void cmd_error( struct interp *ip, struct bound *args, const WCHAR *cmd, const WCHAR *format, ... );
extern enum error_action error_action( struct interp *ip, struct bound *args );
extern struct psval *arg( struct bound *args, const WCHAR *name );
extern const WCHAR *match_param( const WCHAR *spec, const WCHAR *given, BOOL common, BOOL *is_switch );
extern WCHAR *function_spec( struct node *func );
extern BOOL run_interpreter( const WCHAR *text, const WCHAR *path, int argc, WCHAR *argv[],
                             BOOL file, int *exit_code );

/* cmdlets.c */
extern const struct cmdlet *find_cmdlet( const WCHAR *name );
extern BOOL find_native( const WCHAR *name, WCHAR *path, unsigned int size );
extern BOOL is_known_property( const WCHAR *name );
extern BOOL is_known_method( const WCHAR *name );
extern BOOL is_known_type( const WCHAR *name );
extern BOOL is_known_static( const WCHAR *type, const WCHAR *member, BOOL call );
extern struct psval *get_member( struct interp *ip, struct psval *obj, const WCHAR *name );
extern struct psval *call_method( struct interp *ip, struct psval *obj, const WCHAR *name,
                                  struct psval **args, unsigned int count );
extern struct psval *call_static( struct interp *ip, const WCHAR *type, const WCHAR *member, BOOL call,
                                  struct psval **args, unsigned int count );
extern struct psval *convert_value( struct interp *ip, struct psval *v, const WCHAR *type );
extern void run_native( struct interp *ip, const WCHAR *file, struct psval **args, unsigned int count,
                        int redir );

#endif  /* __POWERSHELL_SCRIPT_H */
