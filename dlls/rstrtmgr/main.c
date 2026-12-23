/*
 * Copyright 2010 Louis Lenders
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

#include <stdarg.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "winternl.h"
#include "winver.h"
#include "wincon.h"
#include "ntsecapi.h"
#include "psapi.h"
#include "wine/debug.h"

#include "restartmanager.h"

WINE_DEFAULT_DEBUG_CHANNEL(rstrtmgr);

/* Behaviour of sessions, lists, shutdown and restart as measured on Windows 10 (wine-dev issue 677). */

#define MAX_SESSIONS      64
#define SHUTDOWN_TIMEOUT  30000

struct app
{
    RM_PROCESS_INFO info;
    HANDLE          process;                         /* keeps the process id from being used again */
    WCHAR           image[MAX_PATH];
    WCHAR           restart[RESTART_MAX_CMD_LINE];   /* command line from RegisterApplicationRestart() */
};

struct session
{
    WCHAR     **files;
    UINT        file_count;
    struct app *apps;
    UINT        app_count;
};

static struct session *sessions[MAX_SESSIONS];
static CRITICAL_SECTION session_cs = { NULL, -1, 0, 0, 0, 0 };

/* returns with session_cs held on success */
static struct session *get_session( DWORD handle )
{
    EnterCriticalSection( &session_cs );
    if (handle < MAX_SESSIONS && sessions[handle]) return sessions[handle];
    LeaveCriticalSection( &session_cs );
    return NULL;
}

/* the top-level windows of a process that have no owner, visible or not: these are the ones Windows asks
 * and closes */
struct window_list
{
    DWORD pid;
    HWND  windows[256];
    UINT  count;
    UINT  visible;
};

static BOOL CALLBACK enum_windows_proc( HWND hwnd, LPARAM lparam )
{
    struct window_list *list = (struct window_list *)lparam;
    WCHAR class[8];
    DWORD pid;

    GetWindowThreadProcessId( hwnd, &pid );
    if (pid != list->pid || list->count == ARRAY_SIZE(list->windows)) return TRUE;
    if (GetWindow( hwnd, GW_OWNER )) return TRUE;
    /* the default IME window of a thread has an owner on Windows */
    if (GetClassNameW( hwnd, class, ARRAY_SIZE(class) ) && !wcsicmp( class, L"IME" )) return TRUE;
    list->windows[list->count++] = hwnd;
    if (IsWindowVisible( hwnd )) list->visible++;
    return TRUE;
}

static void get_process_windows( DWORD pid, struct window_list *list )
{
    list->pid = pid;
    list->count = list->visible = 0;
    EnumWindows( enum_windows_proc, (LPARAM)list );
}

static BOOL is_console_image( const WCHAR *path )
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS nt;
    BOOL ret = FALSE;
    HANDLE file;
    DWORD size;

    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, 0, 0 );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    /* the subsystem is at the same place in both optional headers */
    if (ReadFile( file, &dos, sizeof(dos), &size, NULL ) && size == sizeof(dos) &&
        dos.e_magic == IMAGE_DOS_SIGNATURE &&
        SetFilePointer( file, dos.e_lfanew, NULL, FILE_BEGIN ) != INVALID_SET_FILE_POINTER &&
        ReadFile( file, &nt, sizeof(nt), &size, NULL ) && size >= sizeof(IMAGE_NT_HEADERS32) - sizeof(IMAGE_DATA_DIRECTORY) * 16 &&
        nt.Signature == IMAGE_NT_SIGNATURE)
        ret = nt.OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI;
    CloseHandle( file );
    return ret;
}

/* the FileDescription of the image, or its name without extension */
static void get_app_name( const WCHAR *path, WCHAR *name, DWORD len )
{
    const WCHAR *base;
    WCHAR *desc, *ext, sub[64];
    struct { WORD lang, codepage; } *trans;
    DWORD size, dummy;
    void *data;
    UINT count;

    name[0] = 0;
    if ((size = GetFileVersionInfoSizeW( path, &dummy )) && (data = malloc( size )))
    {
        if (GetFileVersionInfoW( path, 0, size, data ) &&
            VerQueryValueW( data, L"\\VarFileInfo\\Translation", (void **)&trans, &count ) && count >= sizeof(*trans))
        {
            swprintf( sub, ARRAY_SIZE(sub), L"\\StringFileInfo\\%04x%04x\\FileDescription", trans->lang, trans->codepage );
            if (VerQueryValueW( data, sub, (void **)&desc, &count ) && count) lstrcpynW( name, desc, len );
        }
        free( data );
    }
    if (name[0]) return;

    base = wcsrchr( path, '\\' );
    lstrcpynW( name, base ? base + 1 : path, len );
    if ((ext = wcsrchr( name, '.' ))) *ext = 0;
}

static BOOL is_app_running( const struct app *app )
{
    return WaitForSingleObject( app->process, 0 ) == WAIT_TIMEOUT;
}

/* fill what can change while the process is running */
static void update_app( struct app *app )
{
    struct window_list list;
    DWORD size = ARRAY_SIZE(app->restart);

    app->info.bRestartable = GetApplicationRestartSettings( app->process, app->restart, &size, NULL ) == S_OK;
    if (app->info.Process.dwProcessId == GetCurrentProcessId())
        app->info.ApplicationType = RmCritical;
    else
    {
        get_process_windows( app->info.Process.dwProcessId, &list );
        if (list.visible) app->info.ApplicationType = RmMainWindow;
        else app->info.ApplicationType = is_console_image( app->image ) ? RmConsole : RmUnknownApp;
    }
}

static void add_app( struct session *session, DWORD pid, const FILETIME *start )
{
    FILETIME created, dummy;
    struct app *app, *apps;
    HANDLE process;
    DWORD size, desktop_pid = 0;
    UINT i;

    for (i = 0; i < session->app_count; i++)
        if (session->apps[i].info.Process.dwProcessId == pid) return;

    /* closing the process of the desktop window would end every other one */
    GetWindowThreadProcessId( GetDesktopWindow(), &desktop_pid );
    if (pid == desktop_pid) return;

    if (!(process = OpenProcess( PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
                                 PROCESS_CREATE_THREAD | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid )))
    {
        WARN( "cannot open process %04lx, error %lu\n", pid, GetLastError() );
        return;
    }
    if (!GetProcessTimes( process, &created, &dummy, &dummy, &dummy ) ||
        (start && CompareFileTime( start, &created )) ||
        !(apps = realloc( session->apps, (session->app_count + 1) * sizeof(*apps) )))
    {
        CloseHandle( process );
        return;
    }
    session->apps = apps;
    app = &apps[session->app_count++];
    memset( app, 0, sizeof(*app) );
    app->process = process;
    app->info.Process.dwProcessId = pid;
    app->info.Process.ProcessStartTime = created;
    app->info.AppStatus = RmStatusRunning;
    if (!ProcessIdToSessionId( pid, &app->info.TSSessionID )) app->info.TSSessionID = RM_INVALID_TS_SESSION;
    size = ARRAY_SIZE(app->image);
    if (!QueryFullProcessImageNameW( process, 0, app->image, &size )) app->image[0] = 0;
    get_app_name( app->image, app->info.strAppName, ARRAY_SIZE(app->info.strAppName) );
    TRACE( "process %04lx %s %s\n", pid, debugstr_w(app->image), debugstr_w(app->info.strAppName) );
}

static void remove_app( struct session *session, UINT index )
{
    CloseHandle( session->apps[index].process );
    memmove( &session->apps[index], &session->apps[index + 1],
             (--session->app_count - index) * sizeof(*session->apps) );
}

static DWORD add_file_users( struct session *session, const WCHAR *path )
{
    FILE_PROCESS_IDS_USING_FILE_INFORMATION *info;
    ULONG size = 1024, i;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    HANDLE file;
    DWORD attr;

    if ((attr = GetFileAttributesW( path )) == INVALID_FILE_ATTRIBUTES) return ERROR_SUCCESS;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) return ERROR_ACCESS_DENIED;

    file = CreateFileW( path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, 0, 0 );
    if (file == INVALID_HANDLE_VALUE) return ERROR_SUCCESS;

    for (;;)
    {
        if (!(info = malloc( size )))
        {
            CloseHandle( file );
            return ERROR_OUTOFMEMORY;
        }
        status = NtQueryInformationFile( file, &io, info, size, FileProcessIdsUsingFileInformation );
        if (status != STATUS_BUFFER_OVERFLOW) break;
        free( info );
        size *= 2;
    }
    if (!status)
    {
        for (i = 0; i < info->NumberOfProcessIdsInList; i++)
            add_app( session, info->ProcessIdList[i], NULL );
    }
    else WARN( "querying the users of %s failed, status %#lx\n", debugstr_w(path), status );
    free( info );
    CloseHandle( file );
    return ERROR_SUCCESS;
}

/* look up the processes that use the registered files; the ones that were shut down stay in the list */
static DWORD update_session( struct session *session, DWORD *reasons )
{
    DWORD ret;
    UINT i;

    for (i = 0; i < session->file_count; i++)
        if ((ret = add_file_users( session, session->files[i] ))) return ret;

    *reasons = RmRebootReasonNone;
    for (i = 0; i < session->app_count; )
    {
        struct app *app = &session->apps[i];

        if (app->info.AppStatus & (RmStatusStopped | RmStatusErrorOnStop)) { i++; continue; }
        if (!is_app_running( app ))
        {
            remove_app( session, i );
            continue;
        }
        update_app( app );
        if (app->info.Process.dwProcessId == GetCurrentProcessId()) *reasons |= RmRebootReasonDetectedSelf;
        i++;
    }
    return ERROR_SUCCESS;
}

/***********************************************************************
 * RmGetList (rstrtmgr.@)
 *
 * Retrieve the list of all applications and services using resources registered with the Restart Manager session
 */
DWORD WINAPI RmGetList( DWORD handle, UINT *needed, UINT *count, RM_PROCESS_INFO *infos, DWORD *reasons )
{
    struct session *session;
    DWORD ret, mask;
    UINT i;

    TRACE( "%lu, %p, %p, %p, %p\n", handle, needed, count, infos, reasons );

    if (!needed || !count || !reasons || (*count && !infos)) return ERROR_INVALID_PARAMETER;
    if (!(session = get_session( handle ))) return ERROR_INVALID_HANDLE;

    if (!(ret = update_session( session, &mask )))
    {
        *reasons = mask;
        *needed = session->app_count;
        if (*count < session->app_count)
        {
            *count = 0;
            ret = ERROR_MORE_DATA;
        }
        else
        {
            for (i = 0; i < session->app_count; i++) infos[i] = session->apps[i].info;
            *count = session->app_count;
        }
    }
    LeaveCriticalSection( &session_cs );
    TRACE( "returning %lu\n", ret );
    return ret;
}

/***********************************************************************
 * RmRegisterResources (rstrtmgr.@)
 *
 * Register resources for a Restart Manager session
 */
DWORD WINAPI RmRegisterResources( DWORD handle, UINT file_count, LPCWSTR *files, UINT app_count,
                                  RM_UNIQUE_PROCESS *apps, UINT service_count, LPCWSTR *services )
{
    struct session *session;
    DWORD ret = ERROR_SUCCESS;
    WCHAR **new_files;
    UINT i;

    TRACE( "%lu, %u, %p, %u, %p, %u, %p\n", handle, file_count, files, app_count, apps, service_count, services );

    if (!(session = get_session( handle ))) return ERROR_INVALID_HANDLE;

    if (file_count)
    {
        if (!(new_files = realloc( session->files, (session->file_count + file_count) * sizeof(*new_files) )))
            ret = ERROR_OUTOFMEMORY;
        else
        {
            session->files = new_files;
            for (i = 0; i < file_count; i++)
            {
                TRACE( "file %s\n", debugstr_w(files[i]) );
                if (!(new_files[session->file_count] = wcsdup( files[i] )))
                {
                    ret = ERROR_OUTOFMEMORY;
                    break;
                }
                session->file_count++;
            }
        }
    }
    for (i = 0; !ret && i < app_count; i++)
        add_app( session, apps[i].dwProcessId, &apps[i].ProcessStartTime );
    if (service_count) FIXME( "services are not supported\n" );

    LeaveCriticalSection( &session_cs );
    return ret;
}

/***********************************************************************
 * RmStartSession (rstrtmgr.@)
 *
 * Start a new Restart Manager session
 */
DWORD WINAPI RmStartSession( DWORD *handle, DWORD flags, WCHAR *key )
{
    DWORD ret = ERROR_MAX_SESSIONS_REACHED;
    BYTE id[RM_SESSION_KEY_LEN];
    UINT i, j;

    TRACE( "%p, %#lx, %p\n", handle, flags, key );

    if (!handle || !key) return ERROR_INVALID_PARAMETER;

    EnterCriticalSection( &session_cs );
    for (i = 0; i < MAX_SESSIONS; i++)
    {
        if (sessions[i]) continue;
        if (!(sessions[i] = calloc( 1, sizeof(*sessions[i]) )))
        {
            ret = ERROR_OUTOFMEMORY;
            break;
        }
        RtlGenRandom( id, sizeof(id) );
        for (j = 0; j < sizeof(id); j++) swprintf( key + 2 * j, 3, L"%02x", id[j] );
        *handle = i;
        ret = ERROR_SUCCESS;
        break;
    }
    LeaveCriticalSection( &session_cs );
    return ret;
}

/***********************************************************************
 * RmEndSession (rstrtmgr.@)
 */
DWORD WINAPI RmEndSession( DWORD handle )
{
    struct session *session;
    UINT i;

    TRACE( "%lu\n", handle );

    if (!(session = get_session( handle ))) return ERROR_INVALID_HANDLE;
    sessions[handle] = NULL;
    LeaveCriticalSection( &session_cs );

    for (i = 0; i < session->app_count; i++) CloseHandle( session->apps[i].process );
    for (i = 0; i < session->file_count; i++) free( session->files[i] );
    free( session->apps );
    free( session->files );
    free( session );
    return ERROR_SUCCESS;
}

static DWORD remaining_time( DWORD start )
{
    DWORD elapsed = GetTickCount() - start;
    return elapsed < SHUTDOWN_TIMEOUT ? SHUTDOWN_TIMEOUT - elapsed : 0;
}

/* Returns FALSE if a window refuses or does not answer in time.  Nobody is asked after the first refusal
 * unless it is ignored; the list is cut to the windows that were asked. */
static BOOL query_end_session( struct window_list *list, BOOL force, DWORD start )
{
    DWORD_PTR result;
    UINT i;

    for (i = 0; i < list->count; i++)
    {
        result = TRUE;
        if (!SendMessageTimeoutW( list->windows[i], WM_QUERYENDSESSION, 0, ENDSESSION_CLOSEAPP, SMTO_NORMAL,
                                  max( remaining_time( start ), 1 ), &result ))
            result = !IsWindow( list->windows[i] );
        if (result || force) continue;
        TRACE( "window %p refuses\n", list->windows[i] );
        list->count = i + 1;
        return FALSE;
    }
    return TRUE;
}

static void send_end_session( const struct window_list *list, BOOL end, DWORD start )
{
    DWORD_PTR result;
    UINT i;

    for (i = 0; i < list->count; i++)
        SendMessageTimeoutW( list->windows[i], WM_ENDSESSION, end, ENDSESSION_CLOSEAPP, SMTO_NORMAL,
                             max( remaining_time( start ), 1 ), &result );
    if (!end) return;
    for (i = 0; i < list->count; i++) PostMessageW( list->windows[i], WM_CLOSE, 0, 0 );
}

/* run the console control handlers of the process with CTRL_CLOSE_EVENT, then end it */
static void close_console_app( struct app *app )
{
    HMODULE local = GetModuleHandleW( L"kernelbase.dll" ), modules[256];
    char *routine = (char *)GetProcAddress( local, "CtrlRoutine" );
    BOOL wow64, wow64_self;
    HANDLE thread = 0;
    WCHAR name[32];
    DWORD size;
    UINT i;

    if (IsWow64Process( app->process, &wow64 ) && IsWow64Process( GetCurrentProcess(), &wow64_self ) &&
        wow64 == wow64_self && EnumProcessModules( app->process, modules, sizeof(modules), &size ))
    {
        for (i = 0; i < min( size / sizeof(*modules), ARRAY_SIZE(modules) ); i++)
        {
            if (!GetModuleBaseNameW( app->process, modules[i], name, ARRAY_SIZE(name) )) continue;
            if (wcsicmp( name, L"kernelbase.dll" )) continue;
            thread = CreateRemoteThread( app->process, NULL, 0,
                                         (void *)((char *)modules[i] + (routine - (char *)local)),
                                         (void *)CTRL_CLOSE_EVENT, 0, NULL );
            break;
        }
    }
    if (thread)
    {
        WaitForSingleObject( thread, 5000 );
        CloseHandle( thread );
    }
    TerminateProcess( app->process, STATUS_CONTROL_C_EXIT );
}

/***********************************************************************
 * RmShutdown (rstrtmgr.@)
 */
DWORD WINAPI RmShutdown( DWORD handle, ULONG flags, RM_WRITE_STATUS_CALLBACK status )
{
    DWORD ret = ERROR_SUCCESS, reasons, start = GetTickCount();
    const BOOL force = !!(flags & RmForceShutdown);
    struct window_list *lists = NULL;
    struct session *session;
    BOOL refused = FALSE;
    UINT i;

    TRACE( "%lu, %#lx, %p\n", handle, flags, status );

    if (flags & ~(RmForceShutdown | RmShutdownOnlyRegistered)) return ERROR_INVALID_PARAMETER;
    if (!(session = get_session( handle ))) return ERROR_INVALID_HANDLE;

    if ((ret = update_session( session, &reasons ))) goto done;
    if (reasons) ret = ERROR_FAIL_NOACTION_REBOOT;
    for (i = 0; i < session->app_count; i++)
    {
        if (!is_app_running( &session->apps[i] )) continue;
        if ((flags & RmShutdownOnlyRegistered) && !session->apps[i].info.bRestartable) ret = ERROR_FAIL_NOACTION_REBOOT;
    }
    if (ret) goto done;

    if (session->app_count && !(lists = calloc( session->app_count, sizeof(*lists) )))
    {
        ret = ERROR_OUTOFMEMORY;
        goto done;
    }

    /* ask everyone first: when one of them refuses, nobody is closed */
    for (i = 0; i < session->app_count; i++)
    {
        struct app *app = &session->apps[i];

        if (!is_app_running( app )) continue;
        if (refused) break;
        update_app( app );
        if (app->info.ApplicationType == RmMainWindow)
        {
            get_process_windows( app->info.Process.dwProcessId, &lists[i] );
            if (!query_end_session( &lists[i], force, start )) refused = TRUE;
        }
        else if (app->info.ApplicationType != RmConsole && !force) refused = TRUE;
    }

    for (i = 0; i < session->app_count; i++)
    {
        struct app *app = &session->apps[i];

        if (!is_app_running( app )) continue;
        if (lists[i].count) send_end_session( &lists[i], !refused, start );
        else if (refused) continue;
        else if (app->info.ApplicationType == RmConsole) close_console_app( app );
        else TerminateProcess( app->process, 0 );
    }

    if (refused) ret = ERROR_FAIL_SHUTDOWN;
    else for (i = 0; i < session->app_count; i++)
    {
        struct app *app = &session->apps[i];

        if (!(app->info.AppStatus & RmStatusRunning)) continue;
        if (WaitForSingleObject( app->process, remaining_time( start )) == WAIT_TIMEOUT)
        {
            if (!force)
            {
                TRACE( "process %04lx did not end in time\n", app->info.Process.dwProcessId );
                app->info.AppStatus |= RmStatusErrorOnStop;
                ret = ERROR_FAIL_SHUTDOWN;
                continue;
            }
            TerminateProcess( app->process, 0 );
            WaitForSingleObject( app->process, 5000 );
        }
        app->info.AppStatus = RmStatusStopped;
        if (status) status( 100 * (i + 1) / (session->app_count + 1) );
    }
    if (!ret && status) status( 100 );

done:
    free( lists );
    LeaveCriticalSection( &session_cs );
    TRACE( "returning %lu\n", ret );
    return ret;
}

/***********************************************************************
 * RmRestart (rstrtmgr.@)
 */
DWORD WINAPI RmRestart( DWORD handle, DWORD flags, RM_WRITE_STATUS_CALLBACK status )
{
    WCHAR cmdline[MAX_PATH + RESTART_MAX_CMD_LINE + 4];
    DWORD ret = ERROR_SUCCESS;
    struct session *session;
    UINT i;

    TRACE( "%lu, %#lx, %p\n", handle, flags, status );

    if (flags) return ERROR_INVALID_PARAMETER;
    if (!(session = get_session( handle ))) return ERROR_INVALID_HANDLE;

    for (i = 0; i < session->app_count; i++)
    {
        struct app *app = &session->apps[i];
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;

        if (app->info.AppStatus != RmStatusStopped || !app->info.bRestartable) continue;
        swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%s\" %s", app->image, app->restart );
        if (CreateProcessW( app->image, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
        {
            FILETIME dummy;

            /* the entry stands for the new process from now on */
            CloseHandle( pi.hThread );
            CloseHandle( app->process );
            app->process = pi.hProcess;
            app->info.Process.dwProcessId = pi.dwProcessId;
            GetProcessTimes( pi.hProcess, &app->info.Process.ProcessStartTime, &dummy, &dummy, &dummy );
            app->info.AppStatus |= RmStatusRunning | RmStatusRestarted;
        }
        else
        {
            WARN( "restarting %s failed, error %lu\n", debugstr_w(cmdline), GetLastError() );
            app->info.AppStatus |= RmStatusErrorOnRestart;
            ret = ERROR_FAIL_RESTART;
        }
    }
    if (!ret && status) status( 100 );

    LeaveCriticalSection( &session_cs );
    return ret;
}

/***********************************************************************
 * RmAddFilter (rstrtmgr.@)
 */
DWORD WINAPI RmAddFilter(DWORD handle, LPCWSTR moduleName, RM_UNIQUE_PROCESS *process,
                         LPCWSTR serviceShortName, RM_FILTER_ACTION filter)
{
    FIXME("%lu, %s %p %s 0x%08x stub!\n", handle, debugstr_w(moduleName), process,
        debugstr_w(serviceShortName), filter);
    return ERROR_SUCCESS;
}

/***********************************************************************
 * RmRemoveFilter (rstrtmgr.@)
 */
DWORD WINAPI RmRemoveFilter(DWORD handle, LPCWSTR moduleName, RM_UNIQUE_PROCESS *process,
                            LPCWSTR serviceShortName)
{
    FIXME("%lu, %s %p %s stub!\n", handle, debugstr_w(moduleName), process,
        debugstr_w(serviceShortName));
    return ERROR_SUCCESS;
}
