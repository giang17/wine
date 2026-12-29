/* sysbench.c -- what system calls, processes, messages, heap, locks and network queries cost.
 *   sysbench.exe [filter]     runs every case whose name contains the filter
 * Output: "RESULT <case> <value> <unit>", lower is better for every unit used here.
 * Every case repeats its batch for at least MIN_MS and reports the mean time of one operation of that run. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <nb30.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN_MS 250.0

static const char *filter = "";
static LARGE_INTEGER freq;

static double now_ms(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter( &c );
    return c.QuadPart * 1000.0 / freq.QuadPart;
}

static void result( const char *name, double value, const char *unit )
{
    printf( "RESULT %s %.4f %s\n", name, value, unit );
    fflush( stdout );
}

static int wanted( const char *name ) { return !!strstr( name, filter ); }

/* fn does n operations; the first batch only warms up */
static void bench( const char *name, void (*fn)(int), int n )
{
    double t0, t = 0;
    int done = 0;

    if (!wanted( name )) return;
    fn( n );
    t0 = now_ms();
    while ((t = now_ms() - t0) < MIN_MS) { fn( n ); done += n; }
    result( name, t * 1000.0 / done, "us" );
}

static unsigned int rnd( unsigned int *s ) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }

/* ---- processes ---- */

static void start_child( const char *name, const char *exe, int count )
{
    char path[MAX_PATH], cmd[MAX_PATH + 2], *p;
    double t0 = 0;
    int i;

    if (!wanted( name )) return;
    GetModuleFileNameA( NULL, path, sizeof(path) );
    if ((p = strrchr( path, '\\' ))) strcpy( p + 1, exe );
    snprintf( cmd, sizeof(cmd), "\"%s\"", path );
    for (i = -5; i < count; i++)   /* five to warm up */
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        DWORD code = 1;
        if (!i) t0 = now_ms();
        if (!CreateProcessA( NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi ))
        {
            printf( "ERROR %s CreateProcess %lu\n", name, GetLastError() );
            return;
        }
        WaitForSingleObject( pi.hProcess, INFINITE );
        GetExitCodeProcess( pi.hProcess, &code );
        CloseHandle( pi.hThread ); CloseHandle( pi.hProcess );
        if (code) { printf( "ERROR %s exit code %lu\n", name, code ); return; }
    }
    result( name, (now_ms() - t0) / count, "ms" );
}

/* ---- messages ---- */

static HWND msg_wnd, other_wnd;
static HHOOK hook;

static LRESULT CALLBACK hook_proc( int code, WPARAM wp, LPARAM lp ) { return CallNextHookEx( hook, code, wp, lp ); }
static void msg_send( int n ) { while (n--) SendMessageW( msg_wnd, WM_NULL, 0, 0 ); }
static void msg_send_other( int n ) { while (n--) SendMessageW( other_wnd, WM_NULL, 0, 0 ); }
static void msg_post( int n )
{
    MSG msg;
    while (n--) { PostMessageW( msg_wnd, WM_APP, 0, 0 ); GetMessageW( &msg, msg_wnd, WM_APP, WM_APP ); DispatchMessageW( &msg ); }
}
static DWORD WINAPI other_thread( void *event )
{
    MSG msg;
    other_wnd = CreateWindowExW( 0, L"static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0 );
    SetEvent( event );
    while (GetMessageW( &msg, 0, 0, 0 )) DispatchMessageW( &msg );
    return 0;
}
static void messages(void)
{
    HANDLE event;
    if (!wanted( "msg_send_same_thread" ) && !wanted( "msg_send_hooked" ) && !wanted( "msg_send_other_thread" )
        && !wanted( "msg_post_get" )) return;
    event = CreateEventW( NULL, FALSE, FALSE, NULL );
    msg_wnd = CreateWindowExW( 0, L"static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0 );
    CloseHandle( CreateThread( NULL, 0, other_thread, event, 0, NULL ) );
    WaitForSingleObject( event, INFINITE );
    bench( "msg_send_same_thread", msg_send, 2000 );
    hook = SetWindowsHookExW( WH_CALLWNDPROC, hook_proc, 0, GetCurrentThreadId() );
    bench( "msg_send_hooked", msg_send, 2000 );
    UnhookWindowsHookEx( hook );
    bench( "msg_send_other_thread", msg_send_other, 500 );
    bench( "msg_post_get", msg_post, 500 );
}

/* ---- heap ---- */

static HANDLE heap;
struct churn { SIZE_T min, span; int live, ops; };

/* a pool of live blocks of random size; each step frees one of them and allocates another */
static DWORD WINAPI churn_thread( void *arg )
{
    const struct churn *c = arg;
    unsigned int seed = 0x1234567 + GetCurrentThreadId() * 2654435761u;
    void **p = VirtualAlloc( NULL, c->live * sizeof(*p), MEM_COMMIT, PAGE_READWRITE );
    int i;
    for (i = 0; i < c->live; i++) p[i] = HeapAlloc( heap, 0, c->min + rnd( &seed ) % c->span );
    for (i = 0; i < c->ops; i++)
    {
        int j = rnd( &seed ) % c->live;
        HeapFree( heap, 0, p[j] );
        p[j] = HeapAlloc( heap, 0, c->min + rnd( &seed ) % c->span );
        *(volatile char *)p[j] = 1;
    }
    for (i = 0; i < c->live; i++) HeapFree( heap, 0, p[i] );
    VirtualFree( p, 0, MEM_RELEASE );
    return 0;
}
static void heap_churn( const char *name, SIZE_T min, SIZE_T max, int live, int ops, int threads )
{
    struct churn c = { min, max - min + 1, live, ops };
    HANDLE h[16];
    double t0;
    int i;
    if (!wanted( name )) return;
    heap = HeapCreate( 0, 0, 0 );
    t0 = now_ms();
    for (i = 0; i < threads; i++) h[i] = CreateThread( NULL, 0, churn_thread, &c, 0, NULL );
    WaitForMultipleObjects( threads, h, TRUE, INFINITE );
    /* wall time for one free/alloc pair of one thread, filling and emptying the pool included */
    result( name, (now_ms() - t0) * 1000.0 / ops, "us" );
    for (i = 0; i < threads; i++) CloseHandle( h[i] );
    HeapDestroy( heap );
}

/* ---- locks ---- */

static CRITICAL_SECTION cs;
static SRWLOCK srw = SRWLOCK_INIT;
static volatile LONG shared_counter;
static int lock_kind, lock_ops;

static void cs_free( int n ) { while (n--) { EnterCriticalSection( &cs ); LeaveCriticalSection( &cs ); } }
static DWORD WINAPI lock_thread( void *arg )
{
    int i, k;
    for (i = 0; i < lock_ops; i++)
    {
        if (lock_kind) AcquireSRWLockExclusive( &srw ); else EnterCriticalSection( &cs );
        for (k = 0; k < 20; k++) shared_counter++;
        if (lock_kind) ReleaseSRWLockExclusive( &srw ); else LeaveCriticalSection( &cs );
        for (k = 0; k < 40; k++) YieldProcessor();
    }
    return 0;
}
static void lock_contended( const char *fmt, int kind, int threads, int ops )
{
    char name[64];
    HANDLE h[32];
    double t0;
    int i;
    snprintf( name, sizeof(name), fmt, threads );
    if (!wanted( name )) return;
    lock_kind = kind; lock_ops = ops;
    t0 = now_ms();
    for (i = 0; i < threads; i++) h[i] = CreateThread( NULL, 0, lock_thread, NULL, 0, NULL );
    WaitForMultipleObjects( threads, h, TRUE, INFINITE );
    result( name, (now_ms() - t0) * 1000.0 / ((double)ops * threads), "us" );
    for (i = 0; i < threads; i++) CloseHandle( h[i] );
}

/* a waiter that is terminated must not swallow the wake-up of the next one */
static HANDLE got_b;
static DWORD WINAPI waiter( void *arg )
{
    EnterCriticalSection( &cs );
    if (arg) SetEvent( got_b );
    LeaveCriticalSection( &cs );
    return 0;
}
static void terminated_waiter(void)
{
    HANDLE a, b;
    double t0;
    if (!wanted( "lock_terminated_waiter" )) return;
    got_b = CreateEventW( NULL, FALSE, FALSE, NULL );
    EnterCriticalSection( &cs );
    a = CreateThread( NULL, 0, waiter, NULL, 0, NULL ); Sleep( 50 );
    b = CreateThread( NULL, 0, waiter, (void *)1, 0, NULL ); Sleep( 50 );
    TerminateThread( a, 0 );
    WaitForSingleObject( a, INFINITE );
    t0 = now_ms();
    LeaveCriticalSection( &cs );
    WaitForSingleObject( got_b, 20000 );
    result( "lock_terminated_waiter", now_ms() - t0, "ms" );
    WaitForSingleObject( b, INFINITE );
    CloseHandle( a ); CloseHandle( b ); CloseHandle( got_b );
}

static HANDLE ping, pong;
static DWORD WINAPI ponger( void *arg ) { while (!WaitForSingleObject( ping, INFINITE )) SetEvent( pong ); return 0; }
static void event_pingpong( int n ) { while (n--) { SetEvent( ping ); WaitForSingleObject( pong, INFINITE ); } }
static HANDLE mutex;
static void mutex_free( int n ) { while (n--) { WaitForSingleObject( mutex, INFINITE ); ReleaseMutex( mutex ); } }

/* ---- network ---- */

static void net_adapters( int n )
{
    static char buffer[256 * 1024];
    while (n--)
    {
        ULONG size = sizeof(buffer);
        GetAdaptersAddresses( AF_UNSPEC, 0, NULL, (IP_ADAPTER_ADDRESSES *)buffer, &size );
    }
}
static void net_iftable2( int n ) { MIB_IF_TABLE2 *t; while (n--) if (!GetIfTable2( &t )) FreeMibTable( t ); }
/* what JUCE's MACAddress::findAllAddresses() does: load, ask, unload */
static void net_netbios( int n )
{
    while (n--)
    {
        HMODULE mod = LoadLibraryW( L"netapi32.dll" );
        UCHAR (WINAPI *pNetbios)( NCB * ) = (void *)GetProcAddress( mod, "Netbios" );
        LANA_ENUM lanas = {0};
        NCB ncb = {0};
        int i;
        ncb.ncb_command = NCBENUM; ncb.ncb_buffer = (UCHAR *)&lanas; ncb.ncb_length = sizeof(lanas);
        pNetbios( &ncb );
        for (i = 0; i < lanas.length; i++)
        {
            struct { ADAPTER_STATUS s; NAME_BUFFER n[30]; } st;
            memset( &ncb, 0, sizeof(ncb) );
            ncb.ncb_command = NCBRESET; ncb.ncb_lana_num = lanas.lana[i]; pNetbios( &ncb );
            memset( &ncb, 0, sizeof(ncb) );
            ncb.ncb_command = NCBASTAT; ncb.ncb_lana_num = lanas.lana[i];
            memcpy( ncb.ncb_callname, "*               ", NCBNAMSZ );
            ncb.ncb_buffer = (UCHAR *)&st; ncb.ncb_length = sizeof(st); pNetbios( &ncb );
        }
        FreeLibrary( mod );
    }
}
static SOCKET sock_a, sock_b;
static DWORD WINAPI echo( void *arg ) { char c; while (recv( sock_b, &c, 1, 0 ) == 1) send( sock_b, &c, 1, 0 ); return 0; }
static void tcp_pingpong( int n ) { char c = 0; while (n--) { send( sock_a, &c, 1, 0 ); recv( sock_a, &c, 1, 0 ); } }
static void tcp_init(void)
{
    struct sockaddr_in addr = { AF_INET };
    int len = sizeof(addr), one = 1;
    SOCKET l = socket( AF_INET, SOCK_STREAM, 0 );
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    bind( l, (struct sockaddr *)&addr, sizeof(addr) ); listen( l, 1 );
    getsockname( l, (struct sockaddr *)&addr, &len );
    sock_a = socket( AF_INET, SOCK_STREAM, 0 );
    connect( sock_a, (struct sockaddr *)&addr, sizeof(addr) );
    sock_b = accept( l, NULL, NULL ); closesocket( l );
    setsockopt( sock_a, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof(one) );
    setsockopt( sock_b, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof(one) );
    CloseHandle( CreateThread( NULL, 0, echo, NULL, 0, NULL ) );
}

/* ---- controls: files, registry, memory, loader, plain computing ---- */

static char tmpdir[MAX_PATH];
static void file_cycle( int n )
{
    static char data[4096];
    char name[MAX_PATH + 32];
    DWORD got;
    while (n--)
    {
        HANDLE f;
        snprintf( name, sizeof(name), "%s\\f%d.tmp", tmpdir, n );
        f = CreateFileA( name, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
        WriteFile( f, data, sizeof(data), &got, NULL );
        SetFilePointer( f, 0, NULL, FILE_BEGIN );
        ReadFile( f, data, sizeof(data), &got, NULL );
        CloseHandle( f );
        DeleteFileA( name );
    }
}
static void file_enum( int n )
{
    WIN32_FIND_DATAW fd;
    while (n--)
    {
        HANDLE h = FindFirstFileW( L"C:\\windows\\system32\\*", &fd );
        while (FindNextFileW( h, &fd )) ;
        FindClose( h );
    }
}
static void reg_read( int n )
{
    while (n--)
    {
        HKEY key; char buf[256]; DWORD size = sizeof(buf);
        RegOpenKeyExA( HKEY_LOCAL_MACHINE, "Software\\Microsoft\\Windows\\CurrentVersion", 0, KEY_READ, &key );
        RegQueryValueExA( key, "ProgramFilesDir", NULL, NULL, (BYTE *)buf, &size );
        RegCloseKey( key );
    }
}
static void vm_cycle( int n )
{
    while (n--)
    {
        char *p = VirtualAlloc( NULL, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE );
        p[0] = p[32768] = 1;
        VirtualFree( p, 0, MEM_RELEASE );
    }
}
static void dll_load( int n ) { while (n--) FreeLibrary( LoadLibraryW( L"winspool.drv" ) ); }
static void thread_cycle( int n );
static DWORD WINAPI nothing( void *arg ) { return 0; }
static void thread_cycle( int n )
{
    while (n--) { HANDLE h = CreateThread( NULL, 0, nothing, NULL, 0, NULL ); WaitForSingleObject( h, INFINITE ); CloseHandle( h ); }
}
static volatile double sink;
static void compute( int n ) { double x = 1.0; while (n--) { int i; for (i = 0; i < 1000; i++) x = x * 1.0000001 + 0.5 / x; } sink = x; }

int main( int argc, char **argv )
{
    WSADATA wsa;

    if (argc > 1) filter = argv[1];
    QueryPerformanceFrequency( &freq );
    WSAStartup( 0x202, &wsa );
    InitializeCriticalSection( &cs );

    start_child( "proc_start_console", "child.exe", 30 );
    start_child( "proc_start_gui", "childgui.exe", 20 );

    messages();

    heap_churn( "heap_16-1024_1thread", 16, 1024, 4000, 1000000, 1 );
    heap_churn( "heap_16-1024_8threads", 16, 1024, 4000, 300000, 8 );
    heap_churn( "heap_1K-16K_1thread", 1024, 16384, 4000, 300000, 1 );
    heap_churn( "heap_1K-16K_8threads", 1024, 16384, 1000, 100000, 8 );

    bench( "lock_cs_uncontended", cs_free, 10000 );
    lock_contended( "lock_cs_%dthreads", 0, 4, 100000 );
    lock_contended( "lock_cs_%dthreads", 0, 16, 25000 );
    lock_contended( "lock_srw_%dthreads", 1, 4, 100000 );
    lock_contended( "lock_srw_%dthreads", 1, 16, 25000 );
    terminated_waiter();

    bench( "net_GetAdaptersAddresses", net_adapters, 5 );
    bench( "net_GetIfTable2", net_iftable2, 5 );
    bench( "net_Netbios_MAC", net_netbios, 2 );

    ping = CreateEventW( NULL, FALSE, FALSE, NULL ); pong = CreateEventW( NULL, FALSE, FALSE, NULL );
    CloseHandle( CreateThread( NULL, 0, ponger, NULL, 0, NULL ) );
    bench( "ctl_event_pingpong", event_pingpong, 500 );
    mutex = CreateMutexW( NULL, FALSE, NULL );
    bench( "ctl_mutex", mutex_free, 1000 );
    tcp_init();
    bench( "ctl_tcp_pingpong", tcp_pingpong, 200 );
    GetTempPathA( sizeof(tmpdir), tmpdir ); strcat( tmpdir, "sysbench" ); CreateDirectoryA( tmpdir, NULL );
    bench( "ctl_file_4K_cycle", file_cycle, 50 );
    RemoveDirectoryA( tmpdir );
    bench( "ctl_enum_system32", file_enum, 1 );
    bench( "ctl_registry_read", reg_read, 100 );
    bench( "ctl_virtualalloc_64K", vm_cycle, 200 );
    bench( "ctl_thread_create", thread_cycle, 20 );
    bench( "ctl_dll_load", dll_load, 5 );
    bench( "ctl_compute", compute, 100 );
    return 0;
}
