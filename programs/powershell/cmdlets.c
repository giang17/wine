/*
 * Commands and object members for the PowerShell subset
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

#define COBJMACROS

#include "script.h"

#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <oleauto.h>
#include <wbemcli.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(powershell);

/* The commands scripts of installers use to manage a service, processes and
 * files, with the members of the objects they return.  A command, parameter
 * or member that is not listed here makes check_script() refuse the script. */

static WCHAR *path_leaf( const WCHAR *path );
static struct psval *new_ticks( enum pv_type type, LONGLONG ticks );

static struct psval *first_arg( struct bound *args, const WCHAR *name )
{
    struct psval *v = arg( args, name );

    if (v && v->type == PV_ARRAY) return v->count ? v->items[0] : NULL;
    return v;
}

static BOOL has_switch( struct bound *args, const WCHAR *name )
{
    struct psval *v = arg( args, name );

    return v && to_bool( v );
}

/* The values of a parameter that takes a list, or the pipeline input. */
static struct psval *list_arg( struct bound *args, const WCHAR *name, struct psval **input, unsigned int count )
{
    struct psval *v = arg( args, name );

    if (!v) return input ? new_array( input, count ) : NULL;
    if (v->type == PV_ARRAY) return v;
    return new_array( &v, 1 );
}


/* Services */

static const WCHAR *status_names[] =
{
    L"", L"Stopped", L"StartPending", L"StopPending", L"Running", L"ContinuePending", L"PausePending", L"Paused",
};

static SC_HANDLE open_service( const WCHAR *name, DWORD access )
{
    SC_HANDLE scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CONNECT ), service;
    DWORD err;

    if (!scm) return NULL;
    service = OpenServiceW( scm, name, access );
    err = GetLastError();
    CloseServiceHandle( scm );
    SetLastError( err );
    return service;
}

/* The state of a service, 0 if it cannot be queried. */
static DWORD service_state( const WCHAR *name )
{
    SC_HANDLE service = open_service( name, SERVICE_QUERY_STATUS );
    SERVICE_STATUS status = { 0 };

    if (!service) return 0;
    if (!QueryServiceStatus( service, &status )) status.dwCurrentState = 0;
    CloseServiceHandle( service );
    return status.dwCurrentState < ARRAY_SIZE(status_names) ? status.dwCurrentState : 0;
}

static struct psval *new_service( const WCHAR *name )
{
    SC_HANDLE scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CONNECT ), service;
    WCHAR display[256] = L"";
    DWORD len = ARRAY_SIZE(display);
    struct psval *v;

    if (!scm) return NULL;
    if (!(service = OpenServiceW( scm, name, SERVICE_QUERY_STATUS )))
    {
        CloseServiceHandle( scm );
        return NULL;
    }
    CloseServiceHandle( service );
    if (!GetServiceDisplayNameW( scm, name, display, &len )) wcscpy( display, name );
    CloseServiceHandle( scm );
    v = new_value( PV_SERVICE );
    v->str = ps_strdup( name );
    v->str2 = ps_strdup( display );
    return v;
}

static DWORD service_start( const WCHAR *name )
{
    SC_HANDLE service = open_service( name, SERVICE_START );
    DWORD err = ERROR_SUCCESS;

    if (!service) return GetLastError();
    if (!StartServiceW( service, 0, NULL )) err = GetLastError();
    CloseServiceHandle( service );
    WINE_TRACE( "%s: %lu\n", debugstr_w(name), err );
    return err;
}

static DWORD service_stop( const WCHAR *name )
{
    SC_HANDLE service = open_service( name, SERVICE_STOP );
    DWORD err = ERROR_SUCCESS;
    SERVICE_STATUS status;

    if (!service) return GetLastError();
    if (!ControlService( service, SERVICE_CONTROL_STOP, &status )) err = GetLastError();
    CloseServiceHandle( service );
    WINE_TRACE( "%s: %lu\n", debugstr_w(name), err );
    return err;
}

/* Wait until the service is in the state; a negative time waits without limit. */
static BOOL service_wait( const WCHAR *name, DWORD state, LONGLONG timeout_ms )
{
    ULONGLONG start = GetTickCount64();

    while (service_state( name ) != state)
    {
        if (timeout_ms >= 0 && GetTickCount64() - start >= timeout_ms) return FALSE;
        Sleep( 250 );
    }
    return TRUE;
}

static void cmd_get_service( struct interp *ip, struct bound *args, struct psval **input, unsigned int input_count )
{
    struct psval *names = list_arg( args, L"Name", NULL, 0 ), *service;
    ENUM_SERVICE_STATUS_PROCESSW *list;
    DWORD needed = 0, count = 0, j;
    unsigned int i;
    SC_HANDLE scm;

    for (i = 0; names && i < names->count; i++)
    {
        const WCHAR *name = to_string( names->items[i] );

        if (wcspbrk( name, L"*?" )) break;
        if ((service = new_service( name ))) emit( ip, service );
        else cmd_error( ip, args, L"Get-Service", L"Cannot find any service with service name '%s'.", name );
        if (ip->flow) return;
    }
    if (names && i == names->count) return;

    /* every service, or those a pattern matches */
    if (!(scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE ))) return;
    EnumServicesStatusExW( scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, NULL, 0, &needed, &count,
                           NULL, NULL );
    list = ps_alloc( needed + sizeof(*list) );
    if (EnumServicesStatusExW( scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, (BYTE *)list, needed,
                               &needed, &count, NULL, NULL ))
    {
        for (j = 0; j < count; j++)
        {
            for (i = 0; names && i < names->count; i++)
                if (wildcard_match( list[j].lpServiceName, to_string( names->items[i] ), FALSE )) break;
            if (names && i == names->count) continue;
            service = new_value( PV_SERVICE );
            service->str = ps_strdup( list[j].lpServiceName );
            service->str2 = ps_strdup( list[j].lpDisplayName );
            emit( ip, service );
        }
    }
    CloseServiceHandle( scm );
}

enum service_action { SERVICE_ACTION_START, SERVICE_ACTION_STOP, SERVICE_ACTION_RESTART };

static void change_services( struct interp *ip, struct bound *args, struct psval **input, unsigned int input_count,
                             const WCHAR *cmd, enum service_action action )
{
    struct psval *list = arg( args, L"InputObject" ) ? list_arg( args, L"InputObject", NULL, 0 )
                                                     : list_arg( args, L"Name", input, input_count );
    BOOL wait = !has_switch( args, L"NoWait" );
    unsigned int i;
    DWORD err;

    for (i = 0; list && i < list->count && !ip->flow; i++)
    {
        const WCHAR *name = list->items[i]->type == PV_SERVICE ? list->items[i]->str : to_string( list->items[i] );
        struct psval *service = new_service( name );

        if (!service)
        {
            cmd_error( ip, args, cmd, L"Cannot find any service with service name '%s'.", name );
            continue;
        }
        if (action != SERVICE_ACTION_START && service_state( name ) != SERVICE_STOPPED)
        {
            err = service_stop( name );
            if ((err && err != ERROR_SERVICE_NOT_ACTIVE) || (wait && !service_wait( name, SERVICE_STOPPED, 30000 )))
            {
                cmd_error( ip, args, cmd, L"Service '%s (%s)' cannot be stopped due to the following error: "
                           L"Cannot stop %s service on computer '.'.", service->str2, name, name );
                continue;
            }
        }
        if (action != SERVICE_ACTION_STOP && service_state( name ) != SERVICE_RUNNING)
        {
            err = service_start( name );
            if ((err && err != ERROR_SERVICE_ALREADY_RUNNING) || !service_wait( name, SERVICE_RUNNING, 30000 ))
            {
                cmd_error( ip, args, cmd, L"Service '%s (%s)' cannot be started due to the following error: "
                           L"Cannot start service %s on computer '.'.", service->str2, name, name );
                continue;
            }
        }
        if (has_switch( args, L"PassThru" )) emit( ip, service );
    }
}

static void cmd_start_service( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    change_services( ip, args, input, count, L"Start-Service", SERVICE_ACTION_START );
}

static void cmd_stop_service( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    change_services( ip, args, input, count, L"Stop-Service", SERVICE_ACTION_STOP );
}

static void cmd_restart_service( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    change_services( ip, args, input, count, L"Restart-Service", SERVICE_ACTION_RESTART );
}

/* A list of names as the double-null-terminated string of the service functions. */
static WCHAR *multi_string( struct psval *list )
{
    unsigned int i;
    size_t len = 2;
    WCHAR *ret, *p;

    for (i = 0; i < list->count; i++) len += wcslen( to_string( list->items[i] ) ) + 1;
    p = ret = ps_alloc( len * sizeof(WCHAR) );
    for (i = 0; i < list->count; i++)
    {
        wcscpy( p, to_string( list->items[i] ) );
        p += wcslen( p ) + 1;
    }
    return ret;
}

static void cmd_new_service( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *name = first_arg( args, L"Name" ), *path = first_arg( args, L"BinaryPathName" );
    struct psval *display = first_arg( args, L"DisplayName" ), *description = first_arg( args, L"Description" );
    struct psval *startup = first_arg( args, L"StartupType" ), *depends = list_arg( args, L"DependsOn", NULL, 0 );
    DWORD start = SERVICE_AUTO_START, err;
    SC_HANDLE scm, service;
    const WCHAR *type;

    if (!name || !path)
    {
        stmt_error( ip, L"Cannot process command because of one or more missing mandatory parameters: %s.",
                    name ? L"BinaryPathName" : L"Name" );
        return;
    }
    if (startup)
    {
        type = to_string( startup );
        if (!wcsicmp( type, L"Automatic" )) start = SERVICE_AUTO_START;
        else if (!wcsicmp( type, L"Manual" )) start = SERVICE_DEMAND_START;
        else if (!wcsicmp( type, L"Disabled" )) start = SERVICE_DISABLED;
        else if (!wcsicmp( type, L"Boot" )) start = SERVICE_BOOT_START;
        else if (!wcsicmp( type, L"System" )) start = SERVICE_SYSTEM_START;
        else
        {
            stmt_error( ip, L"Cannot bind parameter 'StartupType'. Cannot convert value \"%s\" to type "
                        L"\"System.ServiceProcess.ServiceStartMode\".", type );
            return;
        }
    }
    if (!display) display = name;

    if (!(scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CREATE_SERVICE ))) err = GetLastError();
    else
    {
        service = CreateServiceW( scm, to_string( name ), to_string( display ), SERVICE_ALL_ACCESS,
                                  SERVICE_WIN32_OWN_PROCESS, start, SERVICE_ERROR_NORMAL, to_string( path ), NULL,
                                  NULL, depends ? multi_string( depends ) : NULL, NULL, NULL );
        err = service ? ERROR_SUCCESS : GetLastError();
        if (service && description)
        {
            SERVICE_DESCRIPTIONW desc = { to_string( description ) };
            ChangeServiceConfig2W( service, SERVICE_CONFIG_DESCRIPTION, &desc );
        }
        if (service) CloseServiceHandle( service );
        CloseServiceHandle( scm );
    }
    WINE_TRACE( "%s -> %s: %lu\n", debugstr_w(to_string( name )), debugstr_w(to_string( path )), err );
    if (err)
    {
        cmd_error( ip, args, L"New-Service", L"Service '%s (%s)' cannot be created due to the following error: %s",
                   to_string( display ), to_string( name ),
                   err == ERROR_SERVICE_EXISTS ? L"The specified service already exists" : L"Access is denied" );
        return;
    }
    emit( ip, new_service( to_string( name ) ) );
}


/* WMI */

static HRESULT wmi_query( const WCHAR *namespace, const WCHAR *query, const WCHAR *class, struct psval *result )
{
    static BOOL initialized;
    IEnumWbemClassObject *objects = NULL;
    IWbemServices *services = NULL;
    IWbemLocator *locator = NULL;
    BSTR path, wql, text;
    HRESULT hr;

    if (!initialized)
    {
        CoInitializeEx( NULL, COINIT_MULTITHREADED );
        CoInitializeSecurity( NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL,
                              EOAC_NONE, NULL );
        initialized = TRUE;
    }
    path = SysAllocString( namespace );
    wql = SysAllocString( L"WQL" );
    text = SysAllocString( query );
    hr = CoCreateInstance( &CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator );
    if (hr == S_OK) hr = IWbemLocator_ConnectServer( locator, path, NULL, NULL, NULL, 0, NULL, NULL, &services );
    if (hr == S_OK) hr = IWbemServices_ExecQuery( services, wql, text, WBEM_FLAG_FORWARD_ONLY |
                                                  WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &objects );
    while (hr == S_OK)
    {
        IWbemClassObject *obj;
        struct psval *v;
        ULONG count = 0;

        hr = IEnumWbemClassObject_Next( objects, WBEM_INFINITE, 1, &obj, &count );
        if (hr != S_OK || !count) break;
        v = new_value( PV_CIM );
        v->obj = obj;
        v->str = ps_strdup( class );
        array_add( result, v );
    }
    if (hr == WBEM_S_FALSE) hr = S_OK;
    if (objects) IEnumWbemClassObject_Release( objects );
    if (services) IWbemServices_Release( services );
    if (locator) IWbemLocator_Release( locator );
    SysFreeString( path );
    SysFreeString( wql );
    SysFreeString( text );
    return hr;
}

static struct psval *variant_value( VARIANT *var )
{
    struct psval *v;
    LONG i, low, high;
    VARIANT str;

    switch (V_VT( var ))
    {
    case VT_EMPTY:
    case VT_NULL: return ps_null;
    case VT_BSTR: return new_string( V_BSTR( var ) ? V_BSTR( var ) : L"" );
    case VT_BOOL: return new_bool( V_BOOL( var ) );
    case VT_I1:   return new_int( V_I1( var ) );
    case VT_UI1:  return new_int( V_UI1( var ) );
    case VT_I2:   return new_int( V_I2( var ) );
    case VT_UI2:  return new_int( V_UI2( var ) );
    case VT_I4:
    case VT_INT:  return new_int( V_I4( var ) );
    case VT_UI4:
    case VT_UINT: return new_int( V_UI4( var ) );
    case VT_I8:   return new_int( V_I8( var ) );
    case VT_UI8:  return new_int( V_UI8( var ) );
    case VT_R4:   return new_double( V_R4( var ) );
    case VT_R8:   return new_double( V_R8( var ) );
    }
    if (V_VT( var ) & VT_ARRAY)
    {
        v = new_array( NULL, 0 );
        if (SafeArrayGetDim( V_ARRAY( var ) ) != 1 || FAILED(SafeArrayGetLBound( V_ARRAY( var ), 1, &low )) ||
            FAILED(SafeArrayGetUBound( V_ARRAY( var ), 1, &high )))
            return v;
        for (i = low; i <= high; i++)
        {
            VARIANT elem;

            VariantInit( &elem );
            V_VT( &elem ) = V_VT( var ) & ~VT_ARRAY;
            if (FAILED(SafeArrayGetElement( V_ARRAY( var ), &i, &V_BYREF( &elem ) ))) break;
            array_add( v, variant_value( &elem ) );
            VariantClear( &elem );
        }
        return v;
    }
    VariantInit( &str );
    if (FAILED(VariantChangeType( &str, var, 0, VT_BSTR ))) return ps_null;
    v = new_string( V_BSTR( &str ) );
    VariantClear( &str );
    return v;
}

static struct psval *cim_property( struct psval *obj, const WCHAR *name )
{
    struct psval *v;
    VARIANT var;

    VariantInit( &var );
    if (FAILED(IWbemClassObject_Get( (IWbemClassObject *)obj->obj, name, 0, &var, NULL, NULL ))) return ps_null;
    v = variant_value( &var );
    VariantClear( &var );
    return v;
}

/* Get-CimInstance / Get-WmiObject [-ClassName] <class> [-Filter <condition>]
 * [-Namespace <namespace>], or -Query <query> in place of the class. */
static void cmd_get_cim( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *class = first_arg( args, L"ClassName" ), *filter = first_arg( args, L"Filter" );
    struct psval *ns = first_arg( args, L"Namespace" ), *text = first_arg( args, L"Query" );
    struct psval *result = new_array( NULL, 0 );
    WCHAR *namespace, *query, *p;
    HRESULT hr;

    if (!class) class = first_arg( args, L"Class" );
    if (!class == !text)
    {
        stmt_error( ip, L"Parameter set cannot be resolved using the specified named parameters." );
        return;
    }
    namespace = ps_strdup( ns ? to_string( ns ) : L"ROOT\\CIMV2" );
    for (p = namespace; *p; p++) if (*p == '/') *p = '\\';
    if (text) query = to_string( text );
    else if (filter) query = ps_printf( L"SELECT * FROM %s WHERE %s", to_string( class ), to_string( filter ) );
    else query = ps_printf( L"SELECT * FROM %s", to_string( class ) );

    WINE_TRACE( "%s in %s\n", debugstr_w(query), debugstr_w(namespace) );
    hr = wmi_query( namespace, query, class ? to_string( class ) : L"", result );
    if (FAILED(hr))
    {
        cmd_error( ip, args, L"Get-CimInstance", hr == WBEM_E_INVALID_CLASS ? L"Invalid class" :
                   hr == WBEM_E_INVALID_NAMESPACE ? L"Invalid namespace" :
                   hr == WBEM_E_INVALID_QUERY ? L"Invalid query" : L"The query failed with error 0x%08lx", hr );
        return;
    }
    emit( ip, result );
}

/* Invoke-CimMethod -InputObject <Win32_Service instance> -MethodName <method>
 * [-Arguments <table>]: the methods that have a function of the service
 * control manager behind them.  The result has the ReturnValue of the method. */
static void cmd_invoke_cim_method( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *obj = first_arg( args, L"InputObject" ), *method = first_arg( args, L"MethodName" );
    struct psval *table = first_arg( args, L"Arguments" ), *result, *v;
    const WCHAR *name, *path = NULL, *display = NULL;
    DWORD err = ERROR_SUCCESS, start = SERVICE_NO_CHANGE, code;
    WCHAR *depends = NULL;
    SC_HANDLE service;
    unsigned int i;

    if (!obj && input && count) obj = input[0];
    if (!obj || !method || obj->type != PV_CIM || wcsicmp( obj->str, L"Win32_Service" ))
    {
        WINE_FIXME( "only methods of Win32_Service instances are supported\n" );
        stmt_error( ip, L"Invoke-CimMethod : the method is not supported for this object." );
        return;
    }
    name = to_string( cim_property( obj, L"Name" ) );

    if (!wcsicmp( to_string( method ), L"StartService" )) err = service_start( name );
    else if (!wcsicmp( to_string( method ), L"StopService" )) err = service_stop( name );
    else if (!wcsicmp( to_string( method ), L"Delete" ))
    {
        if (!(service = open_service( name, DELETE ))) err = GetLastError();
        else
        {
            if (!DeleteService( service )) err = GetLastError();
            CloseServiceHandle( service );
        }
    }
    else if (!wcsicmp( to_string( method ), L"Change" ))
    {
        for (i = 0; table && table->type == PV_HASH && i < table->count; i++)
        {
            v = table->items[i];
            if (!wcsicmp( table->keys[i], L"PathName" )) path = to_string( v );
            else if (!wcsicmp( table->keys[i], L"DisplayName" )) display = to_string( v );
            else if (!wcsicmp( table->keys[i], L"ServiceDependencies" ))
                depends = multi_string( v->type == PV_ARRAY ? v : new_array( &v, 1 ) );
            else if (!wcsicmp( table->keys[i], L"StartMode" ))
            {
                const WCHAR *mode = to_string( v );

                if (!wcsicmp( mode, L"Automatic" )) start = SERVICE_AUTO_START;
                else if (!wcsicmp( mode, L"Manual" )) start = SERVICE_DEMAND_START;
                else if (!wcsicmp( mode, L"Disabled" )) start = SERVICE_DISABLED;
                else err = ERROR_INVALID_PARAMETER;
            }
            else
            {
                WINE_FIXME( "argument %s of Win32_Service.Change is not supported\n", debugstr_w(table->keys[i]) );
                stmt_error( ip, L"Invoke-CimMethod : the argument %s is not supported.", table->keys[i] );
                return;
            }
        }
        if (!err)
        {
            if (!(service = open_service( name, SERVICE_CHANGE_CONFIG ))) err = GetLastError();
            else
            {
                if (!ChangeServiceConfigW( service, SERVICE_NO_CHANGE, start, SERVICE_NO_CHANGE, path, NULL, NULL,
                                           depends, NULL, NULL, display ))
                    err = GetLastError();
                CloseServiceHandle( service );
            }
        }
    }
    else
    {
        WINE_FIXME( "method %s of Win32_Service is not supported\n", debugstr_w(to_string( method )) );
        stmt_error( ip, L"Invoke-CimMethod : the method %s is not supported.", to_string( method ) );
        return;
    }
    WINE_TRACE( "%s of %s: %lu\n", debugstr_w(to_string( method )), debugstr_w(name), err );

    /* the return values of the methods of Win32_Service */
    switch (err)
    {
    case ERROR_SUCCESS:                   code = 0; break;
    case ERROR_ACCESS_DENIED:             code = 2; break;
    case ERROR_DEPENDENT_SERVICES_RUNNING: code = 3; break;
    case ERROR_INVALID_SERVICE_CONTROL:   code = 4; break;
    case ERROR_SERVICE_CANNOT_ACCEPT_CTRL:
    case ERROR_SERVICE_NOT_ACTIVE:        code = 5; break;
    case ERROR_SERVICE_REQUEST_TIMEOUT:   code = 7; break;
    case ERROR_PATH_NOT_FOUND:
    case ERROR_FILE_NOT_FOUND:            code = 9; break;
    case ERROR_SERVICE_ALREADY_RUNNING:   code = 10; break;
    case ERROR_SERVICE_DEPENDENCY_DELETED: code = 13; break;
    case ERROR_SERVICE_DISABLED:          code = 14; break;
    case ERROR_SERVICE_MARKED_FOR_DELETE: code = 16; break;
    case ERROR_INVALID_PARAMETER:         code = 21; break;
    default:                              code = 8; break;
    }
    result = new_value( PV_HASH );
    hash_set( result, L"ReturnValue", new_int( code ) );
    emit( ip, result );
}


/* Processes */

static struct psval *new_process( DWORD pid, const WCHAR *exe, HANDLE handle )
{
    struct psval *v = new_value( PV_PROCESS );
    size_t len = wcslen( exe );

    if (len > 4 && !wcsicmp( exe + len - 4, L".exe" )) len -= 4;
    v->u.i = pid;
    v->str = ps_strndup( exe, len );
    v->obj = handle;
    return v;
}

/* The processes with the id, or all of them for 0. */
static struct psval *list_processes( DWORD pid )
{
    HANDLE snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
    PROCESSENTRY32W entry = { sizeof(entry) };
    struct psval *list = new_array( NULL, 0 );

    if (snapshot == INVALID_HANDLE_VALUE) return list;
    if (Process32FirstW( snapshot, &entry ))
    {
        do
        {
            if (pid && entry.th32ProcessID != pid) continue;
            array_add( list, new_process( entry.th32ProcessID, entry.szExeFile, NULL ) );
        }
        while (Process32NextW( snapshot, &entry ));
    }
    CloseHandle( snapshot );
    return list;
}

static HANDLE process_handle( struct psval *process )
{
    if (!process->obj)
        process->obj = OpenProcess( SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process->u.i );
    return process->obj;
}

static BOOL process_exited( struct psval *process )
{
    HANDLE handle = process_handle( process );

    return !handle || WaitForSingleObject( handle, 0 ) == WAIT_OBJECT_0;
}

/* The processes a command names with -Id, -Name, -InputObject or its input. */
static struct psval *select_processes( struct interp *ip, struct bound *args, const WCHAR *cmd,
                                       struct psval **input, unsigned int input_count )
{
    struct psval *ids = list_arg( args, L"Id", NULL, 0 ), *names = list_arg( args, L"Name", NULL, 0 );
    struct psval *objects = list_arg( args, L"InputObject", NULL, 0 ), *result = new_array( NULL, 0 ), *all;
    unsigned int i, j, found;

    if (!ids && !names && !objects && input) objects = new_array( input, input_count );
    for (i = 0; objects && i < objects->count; i++)
        if (objects->items[i]->type == PV_PROCESS) array_add( result, objects->items[i] );
    for (i = 0; ids && i < ids->count && !ip->flow; i++)
    {
        all = list_processes( to_int( ids->items[i] ) );
        if (all->count && !process_exited( all->items[0] )) array_add( result, all->items[0] );
        else cmd_error( ip, args, cmd, L"Cannot find a process with the process identifier %I64d.",
                        to_int( ids->items[i] ) );
    }
    if (names) all = list_processes( 0 );
    for (i = 0; names && i < names->count && !ip->flow; i++)
    {
        const WCHAR *name = to_string( names->items[i] );

        for (j = found = 0; j < all->count; j++)
        {
            if (!wildcard_match( all->items[j]->str, name, FALSE )) continue;
            array_add( result, all->items[j] );
            found++;
        }
        if (!found && !wcspbrk( name, L"*?" ))
            cmd_error( ip, args, cmd, L"Cannot find a process with the name \"%s\". Verify the process name and "
                       L"call the cmdlet again.", name );
    }
    return result;
}

static void cmd_get_process( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    if (!arg( args, L"Id" ) && !arg( args, L"Name" )) emit( ip, list_processes( 0 ) );
    else emit( ip, select_processes( ip, args, L"Get-Process", NULL, 0 ) );
}

static void cmd_stop_process( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *list = select_processes( ip, args, L"Stop-Process", input, count );
    unsigned int i;
    HANDLE handle;

    for (i = 0; i < list->count && !ip->flow; i++)
    {
        struct psval *process = list->items[i];

        handle = OpenProcess( PROCESS_TERMINATE, FALSE, process->u.i );
        WINE_TRACE( "terminating %s (%I64d)\n", debugstr_w(process->str), process->u.i );
        if (!handle || !TerminateProcess( handle, 1 ))
            cmd_error( ip, args, L"Stop-Process", L"Cannot stop process \"%s (%I64d)\" because of the following "
                       L"error: Access is denied", process->str, process->u.i );
        else if (has_switch( args, L"PassThru" )) emit( ip, process );
        if (handle) CloseHandle( handle );
    }
}

static void cmd_wait_process( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *list = select_processes( ip, args, L"Wait-Process", input, count ), *timeout = arg( args, L"Timeout" );
    ULONGLONG start = GetTickCount64(), limit = timeout ? to_int( timeout ) * 1000 : 0;
    unsigned int i;
    HANDLE handle;
    DWORD wait;

    for (i = 0; i < list->count && !ip->flow; i++)
    {
        if (!(handle = process_handle( list->items[i] ))) continue;
        if (!timeout) wait = INFINITE;
        else wait = GetTickCount64() - start >= limit ? 0 : limit - (GetTickCount64() - start);
        if (WaitForSingleObject( handle, wait ) == WAIT_TIMEOUT)
            cmd_error( ip, args, L"Wait-Process", L"This command stopped operation because process \"%s (%I64d)\" "
                       L"is not stopped in the specified time-out.", list->items[i]->str, list->items[i]->u.i );
    }
}

/* Start-Process [-FilePath] <file> [[-ArgumentList] <arguments>] [-WorkingDirectory <dir>]
 * [-Verb <verb>] [-WindowStyle <style>] [-Wait] [-PassThru] [-NoNewWindow] */
static void cmd_start_process( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *file = first_arg( args, L"FilePath" ), *params = arg( args, L"ArgumentList" );
    struct psval *dir = first_arg( args, L"WorkingDirectory" ), *verb = first_arg( args, L"Verb" );
    struct psval *style = first_arg( args, L"WindowStyle" ), *process;
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    unsigned int i;
    size_t len = 1;
    WCHAR *str;

    if (!file)
    {
        stmt_error( ip, L"Cannot process command because of one or more missing mandatory parameters: FilePath." );
        return;
    }
    if (params && params->type == PV_ARRAY)
    {
        for (i = 0; i < params->count; i++) len += wcslen( to_string( params->items[i] ) ) + 1;
        str = ps_alloc( len * sizeof(WCHAR) );
        for (i = 0; i < params->count; i++)
        {
            if (i) wcscat( str, L" " );
            wcscat( str, to_string( params->items[i] ) );
        }
        sei.lpParameters = str;
    }
    else if (params) sei.lpParameters = to_string( params );

    /* processes are not restricted under Wine, so an elevation request reduces to a plain launch */
    if (verb && wcsicmp( to_string( verb ), L"runas" )) sei.lpVerb = to_string( verb );
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    if (has_switch( args, L"NoNewWindow" )) sei.fMask |= SEE_MASK_NO_CONSOLE;
    sei.lpFile = to_string( file );
    sei.lpDirectory = dir ? to_string( dir ) : NULL;
    sei.nShow = SW_SHOWNORMAL;
    if (style)
    {
        if (!wcsicmp( to_string( style ), L"hidden" )) sei.nShow = SW_HIDE;
        else if (!wcsicmp( to_string( style ), L"minimized" )) sei.nShow = SW_SHOWMINIMIZED;
        else if (!wcsicmp( to_string( style ), L"maximized" )) sei.nShow = SW_SHOWMAXIMIZED;
    }
    WINE_TRACE( "starting %s params %s\n", debugstr_w(sei.lpFile), debugstr_w(sei.lpParameters) );

    if (!ShellExecuteExW( &sei ))
    {
        cmd_error( ip, args, L"Start-Process", L"This command cannot be run due to the error: The system cannot "
                   L"find the file specified." );
        return;
    }
    if (!sei.hProcess) return;
    if (has_switch( args, L"Wait" )) WaitForSingleObject( sei.hProcess, INFINITE );
    if (has_switch( args, L"PassThru" ))
    {
        process = new_process( GetProcessId( sei.hProcess ), path_leaf( sei.lpFile ), sei.hProcess );
        emit( ip, process );
    }
    else CloseHandle( sei.hProcess );
}


/* Files */

static BOOL is_registry_path( const WCHAR *path )
{
    return !wcsnicmp( path, L"HKLM:", 5 ) || !wcsnicmp( path, L"HKCU:", 5 ) || wcsstr( path, L"Registry::" );
}

static void cmd_test_path( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *paths = arg( args, L"LiteralPath" ) ? list_arg( args, L"LiteralPath", NULL, 0 )
                                                      : list_arg( args, L"Path", input, count );
    struct psval *type = first_arg( args, L"PathType" );
    BOOL leaf = type && !wcsicmp( to_string( type ), L"Leaf" );
    BOOL container = type && !wcsicmp( to_string( type ), L"Container" );
    unsigned int i;

    if (!paths || !paths->count)
    {
        stmt_error( ip, L"Cannot bind argument to parameter 'Path' because it is null." );
        return;
    }
    for (i = 0; i < paths->count; i++)
    {
        const WCHAR *path = to_string( paths->items[i] );
        WIN32_FIND_DATAW data;
        BOOL exists = FALSE;
        HANDLE find;
        DWORD attrs;
        HKEY key;

        if (!path[0])
        {
            stmt_error( ip, L"Cannot bind argument to parameter 'Path' because it is an empty string." );
            return;
        }
        if (is_registry_path( path ))
        {
            if ((exists = !open_registry_path( path, &key ))) RegCloseKey( key );
            if (leaf) exists = FALSE;
        }
        else if (!arg( args, L"LiteralPath" ) && wcspbrk( path, L"*?" ))
        {
            if ((find = FindFirstFileW( path, &data )) != INVALID_HANDLE_VALUE)
            {
                do
                {
                    BOOL is_dir = !!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);

                    if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
                    if ((leaf && is_dir) || (container && !is_dir)) continue;
                    exists = TRUE;
                }
                while (!exists && FindNextFileW( find, &data ));
                FindClose( find );
            }
        }
        else if ((attrs = GetFileAttributesW( path )) != INVALID_FILE_ATTRIBUTES)
        {
            BOOL is_dir = !!(attrs & FILE_ATTRIBUTE_DIRECTORY);

            exists = !(leaf && is_dir) && !(container && !is_dir);
        }
        emit( ip, new_bool( exists ) );
    }
}

static BOOL directory_is_empty( const WCHAR *dir )
{
    WCHAR *pattern = ps_printf( L"%s\\*", dir );
    WIN32_FIND_DATAW data;
    BOOL empty = TRUE;
    HANDLE find;

    if ((find = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE) return TRUE;
    do
    {
        if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
        empty = FALSE;
    }
    while (empty && FindNextFileW( find, &data ));
    FindClose( find );
    return empty;
}

/* Delete a file or a directory with all it holds.  Returns the error. */
static DWORD remove_tree( const WCHAR *path, DWORD attrs, BOOL force )
{
    WCHAR *pattern, *child;
    WIN32_FIND_DATAW data;
    DWORD err = ERROR_SUCCESS;
    HANDLE find;

    if (attrs & FILE_ATTRIBUTE_READONLY)
    {
        if (!force) return ERROR_ACCESS_DENIED;
        SetFileAttributesW( path, attrs & ~FILE_ATTRIBUTE_READONLY );
    }
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryW( path ) ? ERROR_SUCCESS : GetLastError();
        return DeleteFileW( path ) ? ERROR_SUCCESS : GetLastError();
    }
    pattern = ps_printf( L"%s\\*", path );
    if ((find = FindFirstFileW( pattern, &data )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            child = ps_printf( L"%s\\%s", path, data.cFileName );
            err = remove_tree( child, data.dwFileAttributes, force );
        }
        while (!err && FindNextFileW( find, &data ));
        FindClose( find );
    }
    if (err) return err;
    return RemoveDirectoryW( path ) ? ERROR_SUCCESS : GetLastError();
}

static void remove_one( struct interp *ip, struct bound *args, const WCHAR *path )
{
    DWORD attrs = GetFileAttributesW( path ), err;
    WCHAR full[MAX_PATH];

    if (attrs == INVALID_FILE_ATTRIBUTES)
    {
        cmd_error( ip, args, L"Remove-Item", L"Cannot find path '%s' because it does not exist.", path );
        return;
    }
    /* never a whole drive: under Wine that can be the file system of the host */
    if (!GetFullPathNameW( path, ARRAY_SIZE(full), full, NULL ) || wcslen( full ) <= 3)
    {
        WINE_FIXME( "not removing %s\n", debugstr_w(path) );
        cmd_error( ip, args, L"Remove-Item", L"Cannot remove item %s: Access is denied.", path );
        return;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && !has_switch( args, L"Recurse" ) && !directory_is_empty( full ))
    {
        cmd_error( ip, args, L"Remove-Item", L"The item at %s has children and the Recurse parameter was not "
                   L"specified.", path );
        return;
    }
    WINE_TRACE( "removing %s\n", debugstr_w(full) );
    if ((err = remove_tree( full, attrs, has_switch( args, L"Force" ) )))
        cmd_error( ip, args, L"Remove-Item", err == ERROR_ACCESS_DENIED ?
                   L"Cannot remove item %s: You do not have sufficient access rights to perform this operation." :
                   L"Cannot remove item %s: The process cannot access the file.", path );
}

static void cmd_remove_item( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    BOOL literal = !!arg( args, L"LiteralPath" );
    struct psval *paths = literal ? list_arg( args, L"LiteralPath", NULL, 0 ) : list_arg( args, L"Path", input, count );
    unsigned int i;

    for (i = 0; paths && i < paths->count && !ip->flow; i++)
    {
        const WCHAR *path = to_string( paths->items[i] ), *name;
        WIN32_FIND_DATAW data;
        struct psval *found;
        unsigned int j;
        HANDLE find;
        WCHAR *dir;

        if (is_registry_path( path ))
        {
            WINE_FIXME( "registry keys are not removed: %s\n", debugstr_w(path) );
            cmd_error( ip, args, L"Remove-Item", L"Cannot remove item %s: the registry is not supported.", path );
            continue;
        }
        if (literal || !wcspbrk( path, L"*?" ))
        {
            remove_one( ip, args, path );
            continue;
        }
        /* a pattern in the last part of the path */
        name = wcsrchr( path, '\\' );
        if (wcsrchr( path, '/' ) > name) name = wcsrchr( path, '/' );
        dir = name ? ps_strndup( path, name - path + 1 ) : ps_strdup( L"" );
        if (wcspbrk( dir, L"*?" ))
        {
            WINE_FIXME( "pattern in a directory name: %s\n", debugstr_w(path) );
            cmd_error( ip, args, L"Remove-Item", L"Cannot find path '%s' because it does not exist.", path );
            continue;
        }
        found = new_array( NULL, 0 );
        if ((find = FindFirstFileW( path, &data )) != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
                array_add( found, new_string( ps_printf( L"%s%s", dir, data.cFileName ) ) );
            }
            while (FindNextFileW( find, &data ));
            FindClose( find );
        }
        for (j = 0; j < found->count && !ip->flow; j++) remove_one( ip, args, found->items[j]->str );
    }
}

/* New-Item [-Path] <path> -ItemType Directory | File [-Force] */
static void cmd_new_item( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *path = first_arg( args, L"Path" ), *type = first_arg( args, L"ItemType" );
    struct psval *name = first_arg( args, L"Name" );
    WCHAR full[MAX_PATH], *str;
    HANDLE file;
    DWORD attrs;
    int ret;

    if (!type) type = first_arg( args, L"Type" );
    if (!path && !name)
    {
        stmt_error( ip, L"Cannot process command because of one or more missing mandatory parameters: Path." );
        return;
    }
    if (path && name) str = ps_printf( L"%s\\%s", to_string( path ), to_string( name ) );
    else str = to_string( path ? path : name );
    if (!GetFullPathNameW( str, ARRAY_SIZE(full), full, NULL )) return;
    attrs = GetFileAttributesW( full );

    if (type && !wcsicmp( to_string( type ), L"Directory" ))
    {
        if (attrs != INVALID_FILE_ATTRIBUTES)
        {
            if (!has_switch( args, L"Force" ) || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
                cmd_error( ip, args, L"New-Item", L"An item with the specified name %s already exists.", full );
            return;
        }
        ret = SHCreateDirectoryExW( NULL, full, NULL );
        WINE_TRACE( "creating directory %s: %d\n", debugstr_w(full), ret );
        if (ret) cmd_error( ip, args, L"New-Item", L"Could not create the directory '%s'.", full );
    }
    else if (!type || !wcsicmp( to_string( type ), L"File" ))
    {
        if (attrs != INVALID_FILE_ATTRIBUTES && !has_switch( args, L"Force" ))
        {
            cmd_error( ip, args, L"New-Item", L"The file '%s' already exists.", full );
            return;
        }
        file = CreateFileW( full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
        WINE_TRACE( "creating file %s: %p\n", debugstr_w(full), file );
        if (file == INVALID_HANDLE_VALUE)
            cmd_error( ip, args, L"New-Item", L"Could not find a part of the path '%s'.", full );
        else CloseHandle( file );
    }
    else
    {
        WINE_FIXME( "not creating %s of type %s\n", debugstr_w(full), debugstr_w(to_string( type )) );
        cmd_error( ip, args, L"New-Item", L"The type %s is not supported.", to_string( type ) );
    }
}

static WCHAR *join_path( const WCHAR *path, const WCHAR *child )
{
    size_t len = wcslen( path );

    while (len && (path[len - 1] == '\\' || path[len - 1] == '/')) len--;
    while (*child == '\\' || *child == '/') child++;
    if (!len && path[0]) return ps_printf( L"\\%s", child );
    return ps_printf( L"%.*s\\%s", (int)len, path, child );
}

static void cmd_join_path( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *path = first_arg( args, L"Path" ), *child = first_arg( args, L"ChildPath" );

    if (!path || !child)
    {
        stmt_error( ip, L"Cannot process command because of one or more missing mandatory parameters: %s.",
                    path ? L"ChildPath" : L"Path" );
        return;
    }
    emit( ip, new_string( join_path( to_string( path ), to_string( child ) ) ) );
}

static WCHAR *path_parent( const WCHAR *path )
{
    size_t len = wcslen( path );

    while (len && (path[len - 1] == '\\' || path[len - 1] == '/')) len--;
    while (len && path[len - 1] != '\\' && path[len - 1] != '/') len--;
    while (len > 1 && (path[len - 1] == '\\' || path[len - 1] == '/') && path[len - 2] != ':') len--;
    return ps_strndup( path, len );
}

static WCHAR *path_leaf( const WCHAR *path )
{
    size_t len = wcslen( path ), start;

    while (len && (path[len - 1] == '\\' || path[len - 1] == '/')) len--;
    for (start = len; start && path[start - 1] != '\\' && path[start - 1] != '/'; start--) ;
    return ps_strndup( path + start, len - start );
}

static void cmd_split_path( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *path = first_arg( args, L"Path" );

    if (!path) path = first_arg( args, L"LiteralPath" );
    if (!path)
    {
        stmt_error( ip, L"Cannot process command because of one or more missing mandatory parameters: Path." );
        return;
    }
    if (has_switch( args, L"Leaf" )) emit( ip, new_string( path_leaf( to_string( path ) ) ) );
    else emit( ip, new_string( path_parent( to_string( path ) ) ) );
}


/* Output and the rest */

static void cmd_write_output( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *v = arg( args, L"InputObject" );
    unsigned int i;

    if (v) emit( ip, v );
    for (i = 0; i < args->rest_count; i++) emit( ip, args->rest[i] );
}

static void cmd_write_host( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *v = arg( args, L"Object" ), *all = new_array( NULL, 0 );
    unsigned int i;
    WCHAR *text;

    if (v) array_add( all, v );
    for (i = 0; i < args->rest_count; i++) array_add( all, args->rest[i] );
    text = to_string( all );
    write_output( has_switch( args, L"NoNewline" ) ? text : ps_printf( L"%s\r\n", text ) );
}

static void cmd_write_error( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *v = arg( args, L"Message" );

    cmd_error( ip, args, L"Write-Error", L"%s", v ? to_string( v ) : L"" );
}

static void cmd_write_warning( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *v = arg( args, L"Message" );

    write_output( ps_printf( L"WARNING: %s\r\n", v ? to_string( v ) : L"" ) );
}

static void cmd_nothing( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
}

static void cmd_start_sleep( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    struct psval *seconds = first_arg( args, L"Seconds" ), *ms = first_arg( args, L"Milliseconds" );
    BOOL integer;
    double d = 0;

    if (ms) Sleep( to_int( ms ) );
    else if (seconds && to_number( seconds, &d, &integer ) && d > 0) Sleep( d * 1000 );
}

static LONGLONG current_time( BOOL local )
{
    FILETIME now, ft;

    GetSystemTimeAsFileTime( &now );
    if (!local || !FileTimeToLocalFileTime( &now, &ft )) ft = now;
    return ((LONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

static struct psval *new_ticks( enum pv_type type, LONGLONG ticks )
{
    struct psval *v = new_value( type );
    v->u.i = ticks;
    return v;
}

static void cmd_get_date( struct interp *ip, struct bound *args, struct psval **input, unsigned int count )
{
    emit( ip, new_ticks( PV_DATETIME, current_time( TRUE ) ) );
}

static const struct cmdlet cmdlets[] =
{
    { L"Get-CimInstance",     L"ClassName Filter Namespace Query", L"ClassName", cmd_get_cim, TRUE },
    { L"Get-Date",            L"", L"", cmd_get_date },
    { L"Get-Process",         L"Name Id", L"Name", cmd_get_process },
    { L"Get-Service",         L"Name", L"Name", cmd_get_service },
    { L"Get-WmiObject",       L"Class Filter Namespace Query", L"Class", cmd_get_cim, TRUE },
    { L"Invoke-CimMethod",    L"InputObject MethodName Arguments", L"", cmd_invoke_cim_method },
    { L"Join-Path",           L"Path ChildPath", L"Path ChildPath", cmd_join_path },
    { L"New-Item",            L"Path ItemType Type Name Force!", L"Path", cmd_new_item, TRUE },
    { L"New-Service",         L"Name BinaryPathName DisplayName Description StartupType DependsOn",
                              L"Name BinaryPathName", cmd_new_service },
    { L"Out-Null",            L"InputObject", L"", cmd_nothing },
    { L"Remove-Item",         L"Path LiteralPath Recurse! Force!", L"Path", cmd_remove_item },
    { L"Restart-Service",     L"Name InputObject PassThru! Force!", L"Name", cmd_restart_service },
    { L"Set-ExecutionPolicy", L"ExecutionPolicy Scope Force!", L"ExecutionPolicy Scope", cmd_nothing },
    { L"Set-StrictMode",      L"Version Off!", L"", cmd_nothing },
    { L"Split-Path",          L"Path LiteralPath Parent! Leaf!", L"Path", cmd_split_path },
    { L"Start-Process",       L"FilePath ArgumentList WorkingDirectory Verb WindowStyle Wait! PassThru! NoNewWindow!",
                              L"FilePath ArgumentList", cmd_start_process, TRUE },
    { L"Start-Service",       L"Name InputObject PassThru!", L"Name", cmd_start_service },
    { L"Start-Sleep",         L"Seconds Milliseconds", L"Seconds", cmd_start_sleep },
    { L"Stop-Process",        L"Id Name InputObject Force! PassThru!", L"Id", cmd_stop_process },
    { L"Stop-Service",        L"Name InputObject PassThru! Force! NoWait!", L"Name", cmd_stop_service },
    { L"Test-Path",           L"Path LiteralPath PathType", L"Path", cmd_test_path },
    { L"Wait-Process",        L"Name Id InputObject Timeout", L"Name", cmd_wait_process, TRUE },
    { L"Write-Debug",         L"Message", L"Message", cmd_nothing },
    { L"Write-Error",         L"Message", L"Message", cmd_write_error },
    { L"Write-Host",          L"Object NoNewline! ForegroundColor BackgroundColor", L"Object *", cmd_write_host },
    { L"Write-Output",        L"InputObject", L"InputObject *", cmd_write_output },
    { L"Write-Verbose",       L"Message", L"Message", cmd_nothing },
    { L"Write-Warning",       L"Message", L"Message", cmd_write_warning },
};

static const struct
{
    const WCHAR *alias, *name;
}
aliases[] =
{
    { L"del", L"Remove-Item" }, { L"echo", L"Write-Output" }, { L"erase", L"Remove-Item" },
    { L"gcim", L"Get-CimInstance" }, { L"gps", L"Get-Process" }, { L"gsv", L"Get-Service" },
    { L"gwmi", L"Get-WmiObject" }, { L"kill", L"Stop-Process" }, { L"ni", L"New-Item" }, { L"ps", L"Get-Process" },
    { L"rd", L"Remove-Item" }, { L"ri", L"Remove-Item" }, { L"rm", L"Remove-Item" }, { L"rmdir", L"Remove-Item" },
    { L"saps", L"Start-Process" }, { L"sasv", L"Start-Service" }, { L"sleep", L"Start-Sleep" },
    { L"spps", L"Stop-Process" }, { L"spsv", L"Stop-Service" }, { L"start", L"Start-Process" },
    { L"write", L"Write-Output" },
};

const struct cmdlet *find_cmdlet( const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(aliases); i++)
    {
        if (wcsicmp( aliases[i].alias, name )) continue;
        name = aliases[i].name;
        break;
    }
    for (i = 0; i < ARRAY_SIZE(cmdlets); i++) if (!wcsicmp( cmdlets[i].name, name )) return &cmdlets[i];
    return NULL;
}

/* A program for a command name.  The aliases and functions of PowerShell
 * that are not implemented here come before a program of the same name
 * there (sc is Set-Content, not sc.exe), so those names are no programs. */
BOOL find_native( const WCHAR *name, WCHAR *path, unsigned int size )
{
    static const WCHAR *taken[] =
    {
        L"ac", L"asnp", L"cat", L"cd", L"chdir", L"clc", L"clear", L"clhy", L"cli", L"clp", L"cls", L"clv", L"cnsn",
        L"compare", L"copy", L"cp", L"cpi", L"cpp", L"curl", L"cvpa", L"dbp", L"diff", L"dir", L"dnsn", L"ebp",
        L"epal", L"epcsv", L"epsn", L"etsn", L"exsn", L"fc", L"fl", L"foreach", L"ft", L"fw", L"gal", L"gbp", L"gc",
        L"gci", L"gcm", L"gcs", L"gdr", L"ghy", L"gi", L"gjb", L"gl", L"gm", L"gmo", L"gp", L"gpv", L"group", L"gsn",
        L"gsnp", L"gu", L"gv", L"h", L"help", L"history", L"icm", L"iex", L"ihy", L"ii", L"ipal", L"ipcsv", L"ipmo",
        L"ipsn", L"irm", L"ise", L"iwmi", L"iwr", L"lp", L"ls", L"man", L"md", L"measure", L"mi", L"mkdir", L"more",
        L"mount", L"move", L"mp", L"mv", L"nal", L"ndr", L"nmo", L"npssc", L"nsn", L"nv", L"ogv", L"oh", L"oss",
        L"pause", L"popd", L"prompt", L"pushd", L"pwd", L"r", L"rbp", L"rcjb", L"rcsn", L"rdr", L"ren", L"rjb",
        L"rmo", L"rni", L"rnp", L"rp", L"rsn", L"rsnp", L"rujb", L"rv", L"rvpa", L"rwmi", L"sajb", L"sal", L"sbp",
        L"sc", L"select", L"set", L"shcm", L"si", L"sl", L"sls", L"sort", L"sp", L"spjb", L"sujb", L"sv", L"swmi",
        L"tee", L"trcm", L"type", L"wget", L"where", L"wjb",
    };
    static const WCHAR *extensions[] = { L".exe", L".com", L".bat", L".cmd" };
    unsigned int i;
    DWORD attrs;

    if (wcspbrk( name, L"\\/" ) || (name[0] && name[1] == ':'))
    {
        attrs = GetFileAttributesW( name );
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            lstrcpynW( path, name, size );
            return TRUE;
        }
        for (i = 0; i < ARRAY_SIZE(extensions); i++)
        {
            swprintf( path, size, L"%s%s", name, extensions[i] );
            attrs = GetFileAttributesW( path );
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return TRUE;
        }
        return FALSE;
    }
    for (i = 0; i < ARRAY_SIZE(taken); i++) if (!wcsicmp( taken[i], name )) return FALSE;
    if (wcschr( name, '.' )) return SearchPathW( NULL, name, NULL, size, path, NULL ) != 0;
    for (i = 0; i < ARRAY_SIZE(extensions); i++)
        if (SearchPathW( NULL, name, extensions[i], size, path, NULL )) return TRUE;
    return FALSE;
}

static WCHAR *quote_arg( const WCHAR *str )
{
    if (!str[0] || str[0] == '"' || !wcspbrk( str, L" \t" )) return ps_strdup( str );
    return ps_printf( L"\"%s\"", str );
}

/* Run a program and wait for it.  Its output goes to the pipeline unless
 * that is the console; the exit code goes to $LASTEXITCODE. */
void run_native( struct interp *ip, const WCHAR *file, struct psval **args, unsigned int count, int redir )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    BOOL captured = !ip->out->console || (redir & REDIR_OUT_NULL);
    HANDLE read = NULL, write = NULL, nul = NULL;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR *cmdline, *text, *p, *line;
    char *data = NULL, buf[4096];
    DWORD len, size = 0, code = 0;
    unsigned int i;
    UINT cp;

    cmdline = ps_printf( L"\"%s\"", file );
    for (i = 0; i < count; i++)
    {
        WCHAR *word = to_string( args[i] );

        if (!word[0]) continue;    /* PowerShell 5.1 drops an empty argument */
        cmdline = ps_printf( L"%s %s", cmdline, quote_arg( word ) );
    }
    WINE_TRACE( "running %s\n", debugstr_w(cmdline) );

    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    si.hStdOutput = GetStdHandle( STD_OUTPUT_HANDLE );
    si.hStdError = GetStdHandle( STD_ERROR_HANDLE );
    if (captured && CreatePipe( &read, &write, &sa, 0 ))
    {
        SetHandleInformation( read, HANDLE_FLAG_INHERIT, 0 );
        si.hStdOutput = write;
        if (redir & REDIR_ERR_TO_OUT) si.hStdError = write;
    }
    if (redir & REDIR_ERR_NULL)
    {
        nul = CreateFileW( L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL );
        if (nul != INVALID_HANDLE_VALUE) si.hStdError = nul;
    }

    if (!CreateProcessW( NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi ))
    {
        if (read) CloseHandle( read );
        if (write) CloseHandle( write );
        stmt_error( ip, L"Program '%s' failed to run: error %lu.", file, GetLastError() );
        return;
    }
    if (write) CloseHandle( write );
    if (read)
    {
        while (ReadFile( read, buf, sizeof(buf), &len, NULL ) && len)
        {
            data = realloc( data, size + len );
            memcpy( data + size, buf, len );
            size += len;
        }
        CloseHandle( read );
    }
    WaitForSingleObject( pi.hProcess, INFINITE );
    GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    if (nul && nul != INVALID_HANDLE_VALUE) CloseHandle( nul );
    WINE_TRACE( "exit code %lu, %lu bytes of output\n", code, size );

    ip->last_exit = (int)code;
    ip->ran_native = TRUE;
    ip->last_ok = !code;
    if (!size) return;

    /* the output line by line, in the code page of the console */
    if (!(cp = GetConsoleOutputCP())) cp = GetOEMCP();
    len = MultiByteToWideChar( cp, 0, data, size, NULL, 0 );
    text = ps_alloc( (len + 1) * sizeof(WCHAR) );
    MultiByteToWideChar( cp, 0, data, size, text, len );
    free( data );
    for (line = text; *line; line = p)
    {
        for (p = line; *p && *p != '\n'; p++) ;
        len = p - line;
        if (*p) p++;
        if (len && line[len - 1] == '\r') len--;
        emit( ip, new_string( ps_strndup( line, len ) ) );
    }
}


/* Members */

static const WCHAR *properties[] =
{
    L"Build", L"Count", L"Days", L"Definition", L"DisplayName", L"Exception", L"ExitCode", L"HasExited", L"Hours",
    L"Id", L"Keys", L"Length", L"MachineName", L"Major", L"Message", L"Milliseconds", L"Minor", L"Minutes",
    L"MyCommand", L"Name", L"Path", L"ProcessName", L"PSEdition", L"PSVersion", L"Revision", L"Seconds",
    L"ServiceName", L"Status", L"Ticks", L"TotalDays", L"TotalHours", L"TotalMilliseconds", L"TotalMinutes",
    L"TotalSeconds", L"Values",
};

static const WCHAR *methods[] =
{
    L"Add", L"AddDays", L"AddHours", L"AddMilliseconds", L"AddMinutes", L"AddSeconds", L"Contains", L"ContainsKey",
    L"EndsWith", L"Equals", L"IndexOf", L"Kill", L"Refresh", L"Remove", L"Replace", L"Start", L"StartsWith", L"Stop",
    L"Substring", L"ToLower", L"ToLowerInvariant", L"ToString", L"ToUpper", L"ToUpperInvariant", L"Trim", L"TrimEnd",
    L"TrimStart", L"WaitForExit", L"WaitForStatus",
};

static const WCHAR *types[] =
{
    L"array", L"bool", L"boolean", L"double", L"float", L"hashtable", L"int", L"int16", L"int32", L"int32[]",
    L"int64", L"int[]", L"long", L"object", L"object[]", L"psobject", L"single", L"string", L"string[]", L"uint32",
    L"uint64", L"void",
};

static const struct
{
    const WCHAR *type, *member;
    BOOL call;
}
statics[] =
{
    { L"datetime", L"Now" }, { L"datetime", L"UtcNow" },
    { L"environment", L"ExpandEnvironmentVariables", TRUE }, { L"environment", L"Exit", TRUE },
    { L"environment", L"GetEnvironmentVariable", TRUE }, { L"environment", L"Is64BitOperatingSystem" },
    { L"environment", L"Is64BitProcess" }, { L"environment", L"MachineName" }, { L"environment", L"NewLine" },
    { L"environment", L"UserName" },
    { L"intptr", L"Size" },
    { L"io.directory", L"Exists", TRUE }, { L"io.file", L"Exists", TRUE },
    { L"io.path", L"Combine", TRUE }, { L"io.path", L"GetDirectoryName", TRUE }, { L"io.path", L"GetExtension", TRUE },
    { L"io.path", L"GetFileName", TRUE }, { L"io.path", L"GetFileNameWithoutExtension", TRUE },
    { L"io.path", L"GetTempPath", TRUE },
    { L"math", L"Abs", TRUE }, { L"math", L"Ceiling", TRUE }, { L"math", L"Floor", TRUE }, { L"math", L"Max", TRUE },
    { L"math", L"Min", TRUE }, { L"math", L"Round", TRUE },
    { L"string", L"IsNullOrEmpty", TRUE }, { L"string", L"IsNullOrWhiteSpace", TRUE }, { L"string", L"Join", TRUE },
    { L"timespan", L"FromDays", TRUE }, { L"timespan", L"FromHours", TRUE }, { L"timespan", L"FromMilliseconds", TRUE },
    { L"timespan", L"FromMinutes", TRUE }, { L"timespan", L"FromSeconds", TRUE },
};

static BOOL in_list( const WCHAR **list, unsigned int count, const WCHAR *name )
{
    unsigned int i;

    for (i = 0; i < count; i++) if (!wcsicmp( list[i], name )) return TRUE;
    return FALSE;
}

/* a type name without blanks and the System namespace */
static const WCHAR *type_name( const WCHAR *type )
{
    WCHAR *ret = ps_alloc( (wcslen( type ) + 1) * sizeof(WCHAR) ), *p = ret;

    for (; *type; type++) if (*type != ' ' && *type != '\t') *p++ = *type;
    if (!wcsnicmp( ret, L"System.", 7 )) ret += 7;
    return ret;
}

BOOL is_known_property( const WCHAR *name )
{
    return in_list( properties, ARRAY_SIZE(properties), name );
}

BOOL is_known_method( const WCHAR *name )
{
    return in_list( methods, ARRAY_SIZE(methods), name );
}

BOOL is_known_type( const WCHAR *name )
{
    return in_list( types, ARRAY_SIZE(types), type_name( name ) );
}

BOOL is_known_static( const WCHAR *type, const WCHAR *member, BOOL call )
{
    unsigned int i;

    type = type_name( type );
    for (i = 0; i < ARRAY_SIZE(statics); i++)
        if (!wcsicmp( statics[i].type, type ) && !wcsicmp( statics[i].member, member ) && statics[i].call == !!call)
            return TRUE;
    return FALSE;
}

struct psval *get_member( struct interp *ip, struct psval *obj, const WCHAR *name )
{
    struct psval *v, *ret;
    unsigned int i;
    DWORD state, code;
    LONGLONG ticks;

    if (obj->type != PV_HASH && obj->type != PV_CIM)
    {
        if (!wcsicmp( name, L"Count" )) return new_int( obj->type == PV_ARRAY ? obj->count : obj->type != PV_NULL );
        if (!wcsicmp( name, L"Length" ))
        {
            if (obj->type == PV_STRING) return new_int( wcslen( obj->str ) );
            return new_int( obj->type == PV_ARRAY ? obj->count : obj->type != PV_NULL );
        }
    }
    switch (obj->type)
    {
    case PV_ARRAY:
        /* the member of every element */
        ret = new_array( NULL, 0 );
        for (i = 0; i < obj->count && !ip->flow; i++)
        {
            v = get_member( ip, obj->items[i], name );
            if (v->type != PV_NULL) array_add( ret, v );
        }
        if (!ret->count) return ps_null;
        return ret->count == 1 ? ret->items[0] : ret;
    case PV_HASH:
        if ((v = hash_get( obj, name ))) return v;
        if (!wcsicmp( name, L"Count" )) return new_int( obj->count );
        if (!wcsicmp( name, L"Values" )) return new_array( obj->items, obj->count );
        if (!wcsicmp( name, L"Keys" ))
        {
            ret = new_array( NULL, 0 );
            for (i = 0; i < obj->count; i++) array_add( ret, new_string( obj->keys[i] ) );
            return ret;
        }
        break;
    case PV_TIMESPAN:
        ticks = obj->u.i;
        if (!wcsicmp( name, L"Ticks" )) return new_int( ticks );
        if (!wcsicmp( name, L"TotalMilliseconds" )) return new_double( ticks / 10000.0 );
        if (!wcsicmp( name, L"TotalSeconds" )) return new_double( ticks / 10000000.0 );
        if (!wcsicmp( name, L"TotalMinutes" )) return new_double( ticks / 600000000.0 );
        if (!wcsicmp( name, L"TotalHours" )) return new_double( ticks / 36000000000.0 );
        if (!wcsicmp( name, L"TotalDays" )) return new_double( ticks / 864000000000.0 );
        if (!wcsicmp( name, L"Milliseconds" )) return new_int( ticks / 10000 % 1000 );
        if (!wcsicmp( name, L"Seconds" )) return new_int( ticks / 10000000 % 60 );
        if (!wcsicmp( name, L"Minutes" )) return new_int( ticks / 600000000 % 60 );
        if (!wcsicmp( name, L"Hours" )) return new_int( ticks / 36000000000 % 24 );
        if (!wcsicmp( name, L"Days" )) return new_int( ticks / 864000000000 );
        break;
    case PV_DATETIME:
        /* the ticks of .NET count from the year 1 */
        if (!wcsicmp( name, L"Ticks" )) return new_int( obj->u.i + 504911232000000000 );
        break;
    case PV_SERVICE:
        if (!wcsicmp( name, L"Name" ) || !wcsicmp( name, L"ServiceName" )) return new_string( obj->str );
        if (!wcsicmp( name, L"DisplayName" )) return new_string( obj->str2 );
        if (!wcsicmp( name, L"MachineName" )) return new_string( L"." );
        if (!wcsicmp( name, L"Status" ))
        {
            if ((state = service_state( obj->str ))) return new_enum( status_names[state], state );
            stmt_error( ip, L"Service %s was not found on computer '.'.", obj->str );
            return ps_null;
        }
        break;
    case PV_PROCESS:
        if (!wcsicmp( name, L"Id" )) return new_int( obj->u.i );
        if (!wcsicmp( name, L"Name" ) || !wcsicmp( name, L"ProcessName" )) return new_string( obj->str );
        if (!wcsicmp( name, L"HasExited" )) return new_bool( process_exited( obj ) );
        if (!wcsicmp( name, L"ExitCode" ))
        {
            if (!process_handle( obj ) || !GetExitCodeProcess( obj->obj, &code ) || code == STILL_ACTIVE)
                return ps_null;
            return new_int( (int)code );
        }
        break;
    case PV_CIM:
        return cim_property( obj, name );
    case PV_ERROR:
        if (!wcsicmp( name, L"Exception" ))
        {
            v = new_value( PV_EXCEPTION );
            v->str = obj->str;
            return v;
        }
        break;
    case PV_EXCEPTION:
        if (!wcsicmp( name, L"Message" )) return new_string( obj->str );
        break;
    default:
        break;
    }
    return ps_null;
}

static void method_error( struct interp *ip, const WCHAR *name, unsigned int count, const WCHAR *message )
{
    stmt_error( ip, L"Exception calling \"%s\" with \"%u\" argument(s): \"%s\"", name, count, message );
}

static BOOL is_trim_char( WCHAR c, const WCHAR *set )
{
    return set ? wcschr( set, c ) != NULL : (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

static struct psval *string_method( struct interp *ip, struct psval *obj, const WCHAR *name, struct psval **args,
                                    unsigned int count, BOOL *found )
{
    const WCHAR *str = obj->str, *a = count ? to_string( args[0] ) : NULL, *p;
    size_t len = wcslen( str ), alen = a ? wcslen( a ) : 0, start;
    BOOL ignore_case = FALSE;
    WCHAR *ret;

    *found = TRUE;
    if (count > 1 && (args[1]->type == PV_BOOL ? args[1]->u.b : !!wcsstr( to_string( args[1] ), L"IgnoreCase" )))
        ignore_case = TRUE;

    if (!wcsicmp( name, L"ToLower" ) || !wcsicmp( name, L"ToLowerInvariant" ) ||
        !wcsicmp( name, L"ToUpper" ) || !wcsicmp( name, L"ToUpperInvariant" ))
    {
        ret = ps_strdup( str );
        for (start = 0; start < len; start++)
            ret[start] = towlower( name[2] ) == 'l' ? towlower( ret[start] ) : towupper( ret[start] );
        return new_string( ret );
    }
    if (!wcsicmp( name, L"Trim" ) || !wcsicmp( name, L"TrimStart" ) || !wcsicmp( name, L"TrimEnd" ))
    {
        start = 0;
        if (wcsicmp( name, L"TrimEnd" )) while (start < len && is_trim_char( str[start], a )) start++;
        if (wcsicmp( name, L"TrimStart" )) while (len > start && is_trim_char( str[len - 1], a )) len--;
        return new_string( ps_strndup( str + start, len - start ) );
    }
    if (!a)
    {
        *found = FALSE;
        return ps_null;
    }
    if (!wcsicmp( name, L"StartsWith" ))
        return new_bool( alen <= len && !(ignore_case ? wcsnicmp( str, a, alen ) : wcsncmp( str, a, alen )) );
    if (!wcsicmp( name, L"EndsWith" ))
        return new_bool( alen <= len && !(ignore_case ? wcsicmp( str + len - alen, a ) : wcscmp( str + len - alen, a )) );
    if (!wcsicmp( name, L"Contains" )) return new_bool( wcsstr( str, a ) != NULL );
    if (!wcsicmp( name, L"IndexOf" )) return new_int( (p = wcsstr( str, a )) ? p - str : -1 );
    if (!wcsicmp( name, L"Replace" ) && count > 1)
    {
        const WCHAR *b = to_string( args[1] );
        size_t blen = wcslen( b ), size = 1;

        if (!alen)
        {
            method_error( ip, name, count, L"String cannot be of zero length." );
            return ps_null;
        }
        for (p = str; *p; ) if (!wcsncmp( p, a, alen )) { size += blen; p += alen; } else { size++; p++; }
        ret = ps_alloc( size * sizeof(WCHAR) );
        for (p = str, start = 0; *p; )
        {
            if (!wcsncmp( p, a, alen ))
            {
                memcpy( ret + start, b, blen * sizeof(WCHAR) );
                start += blen;
                p += alen;
            }
            else ret[start++] = *p++;
        }
        return new_string( ret );
    }
    if (!wcsicmp( name, L"Substring" ))
    {
        LONGLONG from = to_int( args[0] ), size = count > 1 ? to_int( args[1] ) : (LONGLONG)len - from;

        if (from < 0 || size < 0 || from + size > len)
        {
            method_error( ip, name, count, L"Index and length must refer to a location within the string." );
            return ps_null;
        }
        return new_string( ps_strndup( str + from, size ) );
    }
    *found = FALSE;
    return ps_null;
}

static struct psval *service_method( struct interp *ip, struct psval *obj, const WCHAR *name, struct psval **args,
                                     unsigned int count, BOOL *found )
{
    LONGLONG timeout = -1;
    const WCHAR *status;
    unsigned int i;
    DWORD err;

    *found = TRUE;
    if (!wcsicmp( name, L"Refresh" )) return ps_null;
    if (!wcsicmp( name, L"Start" ))
    {
        if ((err = service_start( obj->str )))
            method_error( ip, name, count, ps_printf( L"Cannot start service %s on computer '.'.", obj->str ) );
        return ps_null;
    }
    if (!wcsicmp( name, L"Stop" ))
    {
        if ((err = service_stop( obj->str )))
            method_error( ip, name, count, ps_printf( L"Cannot stop %s service on computer '.'.", obj->str ) );
        return ps_null;
    }
    if (!wcsicmp( name, L"WaitForStatus" ) && count)
    {
        status = to_string( args[0] );
        for (i = 1; i < ARRAY_SIZE(status_names); i++)
            if (!wcsicmp( status_names[i], status ) || (args[0]->type == PV_INT && args[0]->u.i == i)) break;
        if (i == ARRAY_SIZE(status_names))
        {
            stmt_error( ip, L"Cannot convert value \"%s\" to type \"System.ServiceProcess.ServiceControllerStatus\".",
                        status );
            return ps_null;
        }
        if (count > 1 && args[1]->type == PV_TIMESPAN) timeout = args[1]->u.i / 10000;
        if (!service_state( obj->str ))
            method_error( ip, name, count, ps_printf( L"Service %s was not found on computer '.'.", obj->str ) );
        else if (!service_wait( obj->str, i, timeout ))
            method_error( ip, name, count, L"Time out has expired and the operation has not been completed." );
        return ps_null;
    }
    *found = FALSE;
    return ps_null;
}

struct psval *call_method( struct interp *ip, struct psval *obj, const WCHAR *name, struct psval **args,
                           unsigned int count )
{
    static const struct
    {
        const WCHAR *name;
        LONGLONG ticks;
    }
    add[] =
    {
        { L"AddMilliseconds", 10000 }, { L"AddSeconds", 10000000 }, { L"AddMinutes", 600000000 },
        { L"AddHours", 36000000000 }, { L"AddDays", 864000000000 },
    };
    BOOL found = FALSE, integer;
    struct psval *ret = ps_null, *v;
    unsigned int i;
    HANDLE handle;
    double d;

    if (obj->type == PV_NULL)
    {
        stmt_error( ip, L"You cannot call a method on a null-valued expression." );
        return ps_null;
    }
    if (!wcsicmp( name, L"ToString" ) && !count) return new_string( to_string( obj ) );
    if (!wcsicmp( name, L"Equals" ) && count == 1) return new_bool( values_equal( obj, args[0], TRUE ) );

    switch (obj->type)
    {
    case PV_STRING:
        ret = string_method( ip, obj, name, args, count, &found );
        break;
    case PV_ARRAY:
        if ((found = !wcsicmp( name, L"Contains" ) && count == 1))
        {
            for (i = 0; i < obj->count; i++) if (values_equal( obj->items[i], args[0], TRUE )) break;
            ret = new_bool( i < obj->count );
        }
        break;
    case PV_HASH:
        if (!count) break;
        if ((found = !wcsicmp( name, L"ContainsKey" ) || !wcsicmp( name, L"Contains" )))
            ret = new_bool( hash_get( obj, to_string( args[0] ) ) != NULL );
        else if ((found = !wcsicmp( name, L"Add" ) && count == 2))
        {
            if (hash_get( obj, to_string( args[0] ) ))
                method_error( ip, name, count, ps_printf( L"Item has already been added. Key in dictionary: '%s'  "
                                                          L"Key being added: '%s'", to_string( args[0] ),
                                                          to_string( args[0] ) ) );
            else hash_set( obj, to_string( args[0] ), args[1] );
        }
        else if ((found = !wcsicmp( name, L"Remove" )))
        {
            for (i = 0; i < obj->count; i++)
            {
                if (wcsicmp( obj->keys[i], to_string( args[0] ) )) continue;
                memmove( obj->keys + i, obj->keys + i + 1, (obj->count - i - 1) * sizeof(*obj->keys) );
                memmove( obj->items + i, obj->items + i + 1, (obj->count - i - 1) * sizeof(*obj->items) );
                obj->count--;
                break;
            }
        }
        break;
    case PV_DATETIME:
        for (i = 0; i < ARRAY_SIZE(add) && count == 1; i++)
        {
            if (wcsicmp( name, add[i].name )) continue;
            if (!to_number( args[0], &d, &integer )) break;
            v = new_value( PV_DATETIME );
            v->u.i = obj->u.i + (LONGLONG)(d * add[i].ticks);
            return v;
        }
        break;
    case PV_SERVICE:
        ret = service_method( ip, obj, name, args, count, &found );
        break;
    case PV_PROCESS:
        if ((found = !wcsicmp( name, L"Refresh" ))) break;
        if ((found = !wcsicmp( name, L"Kill" )))
        {
            handle = OpenProcess( PROCESS_TERMINATE, FALSE, obj->u.i );
            if (!handle || !TerminateProcess( handle, -1 )) method_error( ip, name, count, L"Access is denied" );
            if (handle) CloseHandle( handle );
        }
        else if ((found = !wcsicmp( name, L"WaitForExit" )))
        {
            handle = process_handle( obj );
            if (!count)
            {
                if (handle) WaitForSingleObject( handle, INFINITE );
            }
            else ret = new_bool( !handle || WaitForSingleObject( handle, to_int( args[0] ) ) == WAIT_OBJECT_0 );
        }
        break;
    default:
        break;
    }
    if (!found && !ip->flow)
        stmt_error( ip, L"Method invocation failed because the object does not contain a method named '%s'.", name );
    return ret;
}

struct psval *call_static( struct interp *ip, const WCHAR *type, const WCHAR *member, BOOL call,
                           struct psval **args, unsigned int count )
{
    static const struct
    {
        const WCHAR *name;
        LONGLONG ticks;
    }
    from[] =
    {
        { L"FromMilliseconds", 10000 }, { L"FromSeconds", 10000000 }, { L"FromMinutes", 600000000 },
        { L"FromHours", 36000000000 }, { L"FromDays", 864000000000 },
    };
    const WCHAR *a = count ? to_string( args[0] ) : L"", *p;
    WCHAR buf[MAX_PATH], *str;
    unsigned int i;
    DWORD len, attrs;
    BOOL integer;
    double d, e;

    type = type_name( type );
    if (!wcsicmp( type, L"timespan" ) && count == 1 && to_number( args[0], &d, &integer ))
    {
        for (i = 0; i < ARRAY_SIZE(from); i++)
        {
            struct psval *v;

            if (wcsicmp( member, from[i].name )) continue;
            v = new_value( PV_TIMESPAN );
            v->u.i = d * from[i].ticks;
            return v;
        }
    }
    else if (!wcsicmp( type, L"datetime" ))
        return new_ticks( PV_DATETIME, current_time( wcsicmp( member, L"UtcNow" ) ) );
    else if (!wcsicmp( type, L"intptr" )) return new_int( sizeof(void *) );
    else if (!wcsicmp( type, L"string" ) && count)
    {
        if (!wcsicmp( member, L"IsNullOrEmpty" )) return new_bool( !a[0] );
        if (!wcsicmp( member, L"IsNullOrWhiteSpace" ))
        {
            for (p = a; *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'; p++) ;
            return new_bool( !*p );
        }
        if (!wcsicmp( member, L"Join" ) && count == 2)
        {
            struct psval *list = args[1]->type == PV_ARRAY ? args[1] : new_array( &args[1], 1 );
            size_t size = 1;

            for (i = 0; i < list->count; i++) size += wcslen( to_string( list->items[i] ) ) + wcslen( a );
            str = ps_alloc( size * sizeof(WCHAR) );
            for (i = 0; i < list->count; i++)
            {
                if (i) wcscat( str, a );
                wcscat( str, to_string( list->items[i] ) );
            }
            return new_string( str );
        }
    }
    else if (!wcsicmp( type, L"environment" ))
    {
        if (!wcsicmp( member, L"NewLine" )) return new_string( L"\r\n" );
        if (!wcsicmp( member, L"Is64BitProcess" )) return new_bool( sizeof(void *) == 8 );
        if (!wcsicmp( member, L"Is64BitOperatingSystem" ))
        {
            BOOL wow64 = FALSE;

            IsWow64Process( GetCurrentProcess(), &wow64 );
            return new_bool( sizeof(void *) == 8 || wow64 );
        }
        if (!wcsicmp( member, L"MachineName" ) || !wcsicmp( member, L"UserName" ))
        {
            len = ARRAY_SIZE(buf);
            buf[0] = 0;
            if (towlower( member[0] ) == 'm') GetComputerNameW( buf, &len );
            else GetUserNameW( buf, &len );
            return new_string( buf );
        }
        if (!wcsicmp( member, L"Exit" ))
        {
            ip->exit_code = count ? to_int( args[0] ) : 0;
            ip->flow = FLOW_EXIT;
            return ps_null;
        }
        if (!wcsicmp( member, L"GetEnvironmentVariable" ) && count)
        {
            if (!(len = GetEnvironmentVariableW( a, NULL, 0 ))) return ps_null;
            str = ps_alloc( len * sizeof(WCHAR) );
            GetEnvironmentVariableW( a, str, len );
            return new_string( str );
        }
        if (!wcsicmp( member, L"ExpandEnvironmentVariables" ) && count)
        {
            len = ExpandEnvironmentStringsW( a, NULL, 0 );
            str = ps_alloc( (len + 1) * sizeof(WCHAR) );
            ExpandEnvironmentStringsW( a, str, len );
            return new_string( str );
        }
    }
    else if (!wcsicmp( type, L"io.file" ) || !wcsicmp( type, L"io.directory" ))
    {
        attrs = GetFileAttributesW( a );
        if (attrs == INVALID_FILE_ATTRIBUTES) return new_bool( FALSE );
        return new_bool( !(attrs & FILE_ATTRIBUTE_DIRECTORY) == !wcsicmp( type, L"io.file" ) );
    }
    else if (!wcsicmp( type, L"io.path" ))
    {
        if (!wcsicmp( member, L"GetTempPath" ))
        {
            GetTempPathW( ARRAY_SIZE(buf), buf );
            return new_string( buf );
        }
        if (!count) return ps_null;
        if (!wcsicmp( member, L"Combine" ))
        {
            str = ps_strdup( a );
            for (i = 1; i < count; i++)
            {
                const WCHAR *next = to_string( args[i] );
                size_t size = wcslen( str );

                if (next[0] == '\\' || next[0] == '/' || (next[0] && next[1] == ':')) str = ps_strdup( next );
                else if (!size || str[size - 1] == '\\' || str[size - 1] == '/') str = ps_printf( L"%s%s", str, next );
                else str = ps_printf( L"%s\\%s", str, next );
            }
            return new_string( str );
        }
        if (!wcsicmp( member, L"GetDirectoryName" )) return new_string( path_parent( a ) );
        str = path_leaf( a );
        if (!wcsicmp( member, L"GetFileName" )) return new_string( str );
        p = wcsrchr( str, '.' );
        if (!wcsicmp( member, L"GetExtension" )) return new_string( p ? p : L"" );
        return new_string( p ? ps_strndup( str, p - str ) : str );
    }
    else if (!wcsicmp( type, L"math" ) && count && to_number( args[0], &d, &integer ))
    {
        LONGLONG whole = (LONGLONG)d;

        if (!wcsicmp( member, L"Abs" )) return integer ? new_int( d < 0 ? -d : d ) : new_double( d < 0 ? -d : d );
        if (!wcsicmp( member, L"Floor" )) return new_double( whole - (d < whole) );
        if (!wcsicmp( member, L"Ceiling" )) return new_double( whole + (d > whole) );
        if (!wcsicmp( member, L"Round" ) && count == 1) return new_double( to_int( new_double( d ) ) );
        if (count == 2 && to_number( args[1], &e, &integer ))
        {
            if (!wcsicmp( member, L"Max" )) return d >= e ? args[0] : args[1];
            if (!wcsicmp( member, L"Min" )) return d <= e ? args[0] : args[1];
        }
    }
    stmt_error( ip, L"Method invocation failed because [%s] does not contain a method named '%s'.", type, member );
    return ps_null;
}

struct psval *convert_value( struct interp *ip, struct psval *v, const WCHAR *type )
{
    struct psval *ret;
    unsigned int i;
    BOOL integer;
    double d;

    type = type_name( type );
    if (!wcsicmp( type, L"void" )) return ps_null;
    if (!wcsicmp( type, L"string" )) return v->type == PV_STRING ? v : new_string( to_string( v ) );
    if (!wcsicmp( type, L"bool" ) || !wcsicmp( type, L"boolean" )) return new_bool( to_bool( v ) );
    if (!wcsicmp( type, L"object" ) || !wcsicmp( type, L"psobject" ) || !wcsicmp( type, L"hashtable" )) return v;
    if (!wcsicmp( type, L"array" ) || !wcsicmp( type, L"object[]" ))
    {
        if (v->type == PV_ARRAY) return v;
        return v->type == PV_NULL ? new_array( NULL, 0 ) : new_array( &v, 1 );
    }
    if (!wcsicmp( type, L"string[]" ) || !wcsicmp( type, L"int[]" ) || !wcsicmp( type, L"int32[]" ))
    {
        const WCHAR *elem = type[0] == 's' || type[0] == 'S' ? L"string" : L"int";

        ret = new_array( NULL, 0 );
        if (v->type != PV_ARRAY)
        {
            if (v->type != PV_NULL) array_add( ret, convert_value( ip, v, elem ) );
            return ret;
        }
        for (i = 0; i < v->count && !ip->flow; i++) array_add( ret, convert_value( ip, v->items[i], elem ) );
        return ret;
    }
    /* the numeric types */
    if (!to_number( v, &d, &integer ))
    {
        stmt_error( ip, L"Cannot convert value \"%s\" to type \"System.%s\". Error: \"Input string was not in a "
                    L"correct format.\"", to_string( v ), type );
        return ps_null;
    }
    if (!wcsicmp( type, L"double" ) || !wcsicmp( type, L"single" ) || !wcsicmp( type, L"float" ))
        return new_double( d );
    return new_int( to_int( v ) );
}
