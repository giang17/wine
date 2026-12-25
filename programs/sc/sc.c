/*
 * Copyright 2010 Hans Leidekker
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

#define WIN32_LEAN_AND_MEAN

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <windows.h>
#include <winsvc.h>
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(sc);

static void WINAPIV output( const WCHAR *format, ... )
{
    HANDLE handle = GetStdHandle( STD_OUTPUT_HANDLE );
    DWORD count, lenA;
    va_list args;
    WCHAR *str;
    char *strA;
    int len;

    va_start( args, format );
    len = _vscwprintf( format, args );
    va_end( args );
    if (len <= 0 || !(str = malloc( (len + 1) * sizeof(WCHAR) ))) return;
    va_start( args, format );
    _vsnwprintf( str, len + 1, format, args );
    va_end( args );

    /* WriteConsoleW() fails when the output is redirected */
    if (!WriteConsoleW( handle, str, len, &count, NULL ))
    {
        lenA = WideCharToMultiByte( GetOEMCP(), 0, str, len, NULL, 0, NULL, NULL );
        if ((strA = malloc( lenA )))
        {
            WideCharToMultiByte( GetOEMCP(), 0, str, len, strA, lenA, NULL, NULL );
            WriteFile( handle, strA, lenA, &count, NULL );
            free( strA );
        }
    }
    free( str );
}

/* scripts look for these lines on the standard output */
static DWORD report_error( const WCHAR *function )
{
    DWORD err = GetLastError();
    WCHAR *message = NULL;

    FormatMessageW( FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                    NULL, err, 0, (WCHAR *)&message, 0, NULL );
    output( L"[SC] %ls FAILED %lu:\r\n\r\n%ls\r\n", function, err, message ? message : L"\r\n" );
    LocalFree( message );
    return err;
}

static void report_success( const WCHAR *function )
{
    output( L"[SC] %ls SUCCESS\r\n", function );
}

static BOOL parse_string_param( int argc, const WCHAR *argv[], unsigned int *index,
                                const WCHAR *param_name, size_t name_len, const WCHAR **out )
{
    if (!wcsnicmp( argv[*index], param_name, name_len ))
    {
        if (argv[*index][name_len])
        {
            *out = &argv[*index][name_len];
            return TRUE;
        }
        else if (*index < argc - 1)
        {
            *index += 1;
            *out = argv[*index];
            return TRUE;
        }
    }
    return FALSE;
}

struct service_params
{
    const WCHAR *displayname;
    const WCHAR *binpath;
    const WCHAR *group;
    WCHAR *depend;
    const WCHAR *obj;
    const WCHAR *password;
    DWORD type;
    DWORD start;
    DWORD error;
    BOOL delayed;
    BOOL tag;
};

struct param_value
{
    const WCHAR *name;
    DWORD value;
};

static BOOL parse_value( const WCHAR *param, const WCHAR *str, const struct param_value *values,
                         unsigned int count, DWORD *ret )
{
    unsigned int i;

    for (i = 0; i < count; i++)
    {
        if (wcsicmp( str, values[i].name )) continue;
        *ret = values[i].value;
        return TRUE;
    }
    output( L"\r\nERROR: Invalid %ls field\r\n\r\n", param );
    return FALSE;
}

/* the names are separated by slashes, a single slash stands for no dependencies */
static WCHAR *parse_dependencies( const WCHAR *str )
{
    WCHAR *ret, *dst;

    if (!(ret = dst = calloc( wcslen( str ) + 2, sizeof(WCHAR) ))) return NULL;
    while (*str)
    {
        size_t len = wcscspn( str, L"/" );

        if (len)
        {
            memcpy( dst, str, len * sizeof(WCHAR) );
            dst += len + 1;
        }
        str += len;
        if (*str) str++;
    }
    return ret;
}

/* parameters that are not there are left at NULL and SERVICE_NO_CHANGE */
static BOOL parse_service_params( int argc, const WCHAR *argv[], struct service_params *sp )
{
    static const struct param_value types[] =
    {
        { L"own", SERVICE_WIN32_OWN_PROCESS },
        { L"share", SERVICE_WIN32_SHARE_PROCESS },
        { L"kernel", SERVICE_KERNEL_DRIVER },
        { L"filesys", SERVICE_FILE_SYSTEM_DRIVER },
        { L"rec", SERVICE_RECOGNIZER_DRIVER },
        { L"interact", SERVICE_INTERACTIVE_PROCESS },
    };
    static const struct param_value starts[] =
    {
        { L"boot", SERVICE_BOOT_START },
        { L"system", SERVICE_SYSTEM_START },
        { L"auto", SERVICE_AUTO_START },
        { L"demand", SERVICE_DEMAND_START },
        { L"disabled", SERVICE_DISABLED },
        { L"delayed-auto", SERVICE_AUTO_START },
    };
    static const struct param_value errors[] =
    {
        { L"normal", SERVICE_ERROR_NORMAL },
        { L"severe", SERVICE_ERROR_SEVERE },
        { L"critical", SERVICE_ERROR_CRITICAL },
        { L"ignore", SERVICE_ERROR_IGNORE },
    };
    DWORD type = 0, interactive = 0, value;
    unsigned int i;

    memset( sp, 0, sizeof(*sp) );
    sp->type = sp->start = sp->error = SERVICE_NO_CHANGE;

#define PARSE(x, y) parse_string_param( (argc), (argv), &(i), (x), ARRAY_SIZE(x) - 1, (y) )
    for (i = 0; i < argc; i++)
    {
        const WCHAR *str;

        if (PARSE( L"displayname=", &sp->displayname )) continue;
        if (PARSE( L"binpath=", &sp->binpath )) continue;
        if (PARSE( L"group=", &sp->group )) continue;
        if (PARSE( L"obj=", &sp->obj )) continue;
        if (PARSE( L"password=", &sp->password )) continue;

        if (PARSE( L"depend=", &str ))
        {
            free( sp->depend );
            if (!(sp->depend = parse_dependencies( str ))) return FALSE;
        }
        else if (PARSE( L"tag=", &str ))
        {
            if ((sp->tag = !wcsicmp( str, L"yes" ))) WINE_FIXME("tag argument not supported\n");
        }
        else if (PARSE( L"type=", &str ))
        {
            if (!parse_value( L"type=", str, types, ARRAY_SIZE(types), &value )) goto failed;
            if (value == SERVICE_INTERACTIVE_PROCESS) interactive = value;
            else type = value;
            sp->type = type | interactive;
        }
        else if (PARSE( L"start=", &str ))
        {
            if (!parse_value( L"start=", str, starts, ARRAY_SIZE(starts), &sp->start )) goto failed;
            sp->delayed = !wcsicmp( str, L"delayed-auto" );
        }
        else if (PARSE( L"error=", &str ))
        {
            if (!parse_value( L"error=", str, errors, ARRAY_SIZE(errors), &sp->error )) goto failed;
        }
        else goto failed;
    }
#undef PARSE
    return TRUE;

failed:
    free( sp->depend );
    return FALSE;
}

static BOOL set_delayed_start( SC_HANDLE service, BOOL delayed )
{
    SERVICE_DELAYED_AUTO_START_INFO info = { delayed };

    return ChangeServiceConfig2W( service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &info );
}

static BOOL parse_failure_actions( const WCHAR *arg, SERVICE_FAILURE_ACTIONSW *fa )
{
    unsigned int i, count;
    WCHAR *actions, *p;

    actions = wcsdup( arg );
    if (!actions) return FALSE;

    for (p = actions, count = 0; *p; p++)
    {
        if (*p == '/')
        {
            count++;
            *p = 0;
        }
    }
    count = count / 2 + 1;

    fa->cActions = count;
    fa->lpsaActions = malloc( fa->cActions * sizeof(SC_ACTION) );
    if (!fa->lpsaActions)
    {
        free( actions );
        return FALSE;
    }

    p = actions;
    for (i = 0; i < count; i++)
    {
        if (!wcsicmp( p, L"run" )) fa->lpsaActions[i].Type = SC_ACTION_RUN_COMMAND;
        else if (!wcsicmp( p, L"restart" )) fa->lpsaActions[i].Type = SC_ACTION_RESTART;
        else if (!wcsicmp( p, L"reboot" )) fa->lpsaActions[i].Type = SC_ACTION_REBOOT;
        else fa->lpsaActions[i].Type = SC_ACTION_NONE;

        p += lstrlenW( p ) + 1;
        fa->lpsaActions[i].Delay = wcstol( p, NULL, 10 );
        p += lstrlenW( p ) + 1;
    }

    free( actions );
    return TRUE;
}

static BOOL parse_failure_params( int argc, const WCHAR *argv[], SERVICE_FAILURE_ACTIONSW *fa )
{
    unsigned int i;

    fa->dwResetPeriod = 0;
    fa->lpRebootMsg   = NULL;
    fa->lpCommand     = NULL;
    fa->cActions      = 0;
    fa->lpsaActions   = NULL;

#define PARSE(x, y) parse_string_param( (argc), (argv), &(i), (x), ARRAY_SIZE(x) - 1, (y) )
    for (i = 0; i < argc; i++)
    {
        const WCHAR *reset, *actions;

        if (PARSE( L"reset=", &reset ))
        {
            fa->dwResetPeriod = wcstol( reset, NULL, 10 );
            continue;
        }
        if (PARSE( L"reboot=", (const WCHAR **)&fa->lpRebootMsg )) continue;
        if (PARSE( L"command=", (const WCHAR **)&fa->lpCommand )) continue;
        if (PARSE( L"actions=", &actions ))
        {
            if (!parse_failure_actions( actions, fa )) return FALSE;
            continue;
        }
    }
#undef PARSE
    return TRUE;
}

static void enable_shutdown_privilege( void )
{
    TOKEN_PRIVILEGES privs;
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token )) return;
    privs.PrivilegeCount = 1;
    privs.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW( NULL, L"SeShutdownPrivilege", &privs.Privileges[0].Luid ))
        AdjustTokenPrivileges( token, FALSE, &privs, 0, NULL, NULL );
    CloseHandle( token );
}

static void usage( void )
{
    output( L"Usage: sc command servicename [parameter= value ...]\r\n" );
    exit( ERROR_INVALID_COMMAND_LINE );
}

static const WCHAR *service_type_string( DWORD type )
{
    switch (type)
    {
        case SERVICE_WIN32_OWN_PROCESS: return L"WIN32_OWN_PROCESS";
        case SERVICE_WIN32_SHARE_PROCESS: return L"WIN32_SHARE_PROCESS";
        case SERVICE_WIN32: return L"WIN32";
        default: return L"";
    }
}

static const WCHAR *service_state_string( DWORD state )
{
    static const WCHAR * const state_str[] = { L"", L"STOPPED", L"START_PENDING",
        L"STOP_PENDING", L"RUNNING", L"CONTINUE_PENDING", L"PAUSE_PENDING", L"PAUSED" };

    if (state < ARRAY_SIZE( state_str )) return state_str[ state ];
    return L"";
}

static void print_status( const WCHAR *name, const SERVICE_STATUS *status )
{
    output( L"\r\nSERVICE_NAME: %ls \r\n"
            L"        TYPE               : %lx  %ls  %ls\r\n"
            L"        STATE              : %lx  %ls \r\n",
            name, status->dwServiceType, service_type_string( status->dwServiceType & ~SERVICE_INTERACTIVE_PROCESS ),
            status->dwServiceType & SERVICE_INTERACTIVE_PROCESS ? L"(interactive)" : L"",
            status->dwCurrentState, service_state_string( status->dwCurrentState ) );
    if (status->dwCurrentState != SERVICE_STOPPED)
        output( L"                                (%ls, %ls, %ls)\r\n",
                status->dwControlsAccepted & SERVICE_ACCEPT_STOP ? L"STOPPABLE" : L"NOT_STOPPABLE",
                status->dwControlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE ? L"PAUSABLE" : L"NOT_PAUSABLE",
                status->dwControlsAccepted & SERVICE_ACCEPT_PRESHUTDOWN ? L"ACCEPTS_PRESHUTDOWN" :
                status->dwControlsAccepted & SERVICE_ACCEPT_SHUTDOWN ? L"ACCEPTS_SHUTDOWN" : L"IGNORES_SHUTDOWN" );
    output( L"        WIN32_EXIT_CODE    : %lu  (0x%lx)\r\n"
            L"        SERVICE_EXIT_CODE  : %lu  (0x%lx)\r\n"
            L"        CHECKPOINT         : 0x%lx\r\n"
            L"        WAIT_HINT          : 0x%lx\r\n",
            status->dwWin32ExitCode, status->dwWin32ExitCode,
            status->dwServiceSpecificExitCode, status->dwServiceSpecificExitCode,
            status->dwCheckPoint, status->dwWaitHint );
}

static DWORD query_service( SC_HANDLE manager, const WCHAR *name, BOOL extended )
{
    SERVICE_STATUS_PROCESS status;
    DWORD size, ret = ERROR_SUCCESS;
    SC_HANDLE service;

    if (!(service = OpenServiceW( manager, name, SERVICE_QUERY_STATUS )))
        return report_error( L"EnumQueryServicesStatus:OpenService" );

    if (QueryServiceStatusEx( service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size ))
    {
        /* SERVICE_STATUS_PROCESS begins with the members of SERVICE_STATUS */
        print_status( name, (const SERVICE_STATUS *)&status );
        if (extended)
            output( L"        PID                : %lu\r\n"
                    L"        FLAGS              : %ls\r\n", status.dwProcessId,
                    status.dwServiceFlags & SERVICE_RUNS_IN_SYSTEM_PROCESS ? L"RUNS_IN_SYSTEM_PROCESS" : L"" );
    }
    else ret = report_error( L"QueryServiceStatusEx" );

    CloseServiceHandle( service );
    return ret;
}

static DWORD create_service( SC_HANDLE manager, const WCHAR *name, const struct service_params *sp )
{
    DWORD ret = ERROR_SUCCESS;
    SC_HANDLE service;

    if (!sp->binpath)
    {
        SetLastError( ERROR_INVALID_ADDRESS );
        return report_error( L"CreateService" );
    }
    if (sp->tag && !sp->group)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return report_error( L"CreateService" );
    }

    service = CreateServiceW( manager, name, sp->displayname, SERVICE_ALL_ACCESS,
                              sp->type == SERVICE_NO_CHANGE ? SERVICE_WIN32_OWN_PROCESS : sp->type,
                              sp->start == SERVICE_NO_CHANGE ? SERVICE_DEMAND_START : sp->start,
                              sp->error == SERVICE_NO_CHANGE ? SERVICE_ERROR_NORMAL : sp->error,
                              sp->binpath, sp->group, NULL, sp->depend, sp->obj, sp->password );
    if (!service) return report_error( L"CreateService" );

    if (sp->delayed && !set_delayed_start( service, TRUE )) ret = report_error( L"ChangeServiceConfig2" );
    else report_success( L"CreateService" );
    CloseServiceHandle( service );
    return ret;
}

static DWORD config_service( SC_HANDLE manager, const WCHAR *name, const struct service_params *sp )
{
    DWORD ret = ERROR_SUCCESS;
    SC_HANDLE service;

    if (!(service = OpenServiceW( manager, name, SERVICE_CHANGE_CONFIG ))) return report_error( L"OpenService" );

    if (!ChangeServiceConfigW( service, sp->type, sp->start, sp->error, sp->binpath, sp->group, NULL,
                               sp->depend, sp->obj, sp->password, sp->displayname ))
        ret = report_error( L"ChangeServiceConfig" );
    /* any other start type ends the delayed start */
    else if (sp->start != SERVICE_NO_CHANGE && !set_delayed_start( service, sp->delayed ))
        ret = report_error( L"ChangeServiceConfig2" );
    else
        report_success( L"ChangeServiceConfig" );
    CloseServiceHandle( service );
    return ret;
}

int __cdecl wmain( int argc, const WCHAR *argv[] )
{
    SC_HANDLE manager, service;
    SERVICE_STATUS status;
    DWORD ret = ERROR_SUCCESS;

    if (argc < 3) usage();

    if (argv[2][0] == '\\' && argv[2][1] == '\\')
    {
        WINE_FIXME("server argument not supported\n");
        return ERROR_INVALID_COMMAND_LINE;
    }

    manager = OpenSCManagerW( NULL, NULL, SC_MANAGER_ALL_ACCESS );
    if (!manager)
    {
        return report_error( L"OpenSCManager" );
    }

    if (!wcsicmp( argv[1], L"create" ) || !wcsicmp( argv[1], L"config" ))
    {
        struct service_params sp;

        if (argc < 4 || !parse_service_params( argc - 3, argv + 3, &sp ))
        {
            CloseServiceHandle( manager );
            usage();
        }
        if (!wcsicmp( argv[1], L"create" )) ret = create_service( manager, argv[2], &sp );
        else ret = config_service( manager, argv[2], &sp );
        free( sp.depend );
    }
    else if (!wcsicmp( argv[1], L"description" ) && argc < 4)
    {
        output( L"Usage: sc description servicename text\r\n" );
    }
    else if (!wcsicmp( argv[1], L"description" ))
    {
        service = OpenServiceW( manager, argv[2], SERVICE_CHANGE_CONFIG );
        if (service)
        {
            SERVICE_DESCRIPTIONW sd;
            sd.lpDescription = (WCHAR *)argv[3];
            if (!ChangeServiceConfig2W( service, SERVICE_CONFIG_DESCRIPTION, &sd ))
                ret = report_error( L"ChangeServiceConfig2" );
            else
                report_success( L"ChangeServiceConfig2" );
            CloseServiceHandle( service );
        }
        else
            ret = report_error( L"OpenService" );
    }
    else if (!wcsicmp( argv[1], L"failure" ))
    {
        /* a restart action needs SERVICE_START, a reboot action the shutdown privilege */
        service = OpenServiceW( manager, argv[2], SERVICE_CHANGE_CONFIG | SERVICE_START );
        if (service)
        {
            SERVICE_FAILURE_ACTIONSW sfa;
            if (parse_failure_params( argc - 3, argv + 3, &sfa ))
            {
                enable_shutdown_privilege();
                if (!ChangeServiceConfig2W( service, SERVICE_CONFIG_FAILURE_ACTIONS, &sfa ))
                    ret = report_error( L"ChangeServiceConfig2" );
                else
                    report_success( L"ChangeServiceConfig2" );
                free( sfa.lpsaActions );
            }
            else
                WINE_ERR("failed to parse failure parameters\n");
            CloseServiceHandle( service );
        }
        else
            ret = report_error( L"OpenService" );
    }
    else if (!wcsicmp( argv[1], L"delete" ))
    {
        service = OpenServiceW( manager, argv[2], DELETE );
        if (service)
        {
            if (!DeleteService( service ))
                ret = report_error( L"DeleteService" );
            else
                report_success( L"DeleteService" );
            CloseServiceHandle( service );
        }
        else
            ret = report_error( L"OpenService" );
    }
    else if (!wcsicmp( argv[1], L"start" ))
    {
        service = OpenServiceW( manager, argv[2], SERVICE_START );
        if (service)
        {
            if (!StartServiceW( service, argc - 3, argv + 3 ))
                ret = report_error( L"StartService" );
            else
                ret = query_service( manager, argv[2], TRUE );
            CloseServiceHandle( service );
        }
        else
            ret = report_error( L"StartService: OpenService" );
    }
    else if (!wcsicmp( argv[1], L"stop" ))
    {
        service = OpenServiceW( manager, argv[2], SERVICE_STOP );
        if (service)
        {
            if (!ControlService( service, SERVICE_CONTROL_STOP, &status ))
                ret = report_error( L"ControlService" );
            else
                print_status( argv[2], &status );
            CloseServiceHandle( service );
        }
        else
            ret = report_error( L"OpenService" );
    }
    else if (!wcsicmp( argv[1], L"query" ))
    {
        ret = query_service( manager, argv[2], FALSE );
    }
    else if (!wcsicmp( argv[1], L"queryex" ))
    {
        ret = query_service( manager, argv[2], TRUE );
    }
    else if (!wcsicmp( argv[1], L"sdset" ))
    {
        WINE_FIXME("SdSet command not supported, faking success\n");
    }
    else
    {
        WINE_FIXME("command %s not supported\n", debugstr_w(argv[1]));
        output( L"\r\nERROR: Unrecognized command\r\n\r\n" );
        ret = ERROR_INVALID_COMMAND_LINE;
    }

    CloseServiceHandle( manager );
    return ret;
}
