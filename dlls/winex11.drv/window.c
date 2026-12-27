/*
 * Window related functions
 *
 * Copyright 1993, 1994, 1995, 1996, 2001 Alexandre Julliard
 * Copyright 1993 David Metcalfe
 * Copyright 1995, 1996 Alex Korobka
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#ifdef HAVE_LIBXSHAPE
#include <X11/extensions/shape.h>
#endif /* HAVE_LIBXSHAPE */
#ifdef HAVE_X11_EXTENSIONS_XINPUT2_H
#include <X11/extensions/XInput2.h>
#endif

/* avoid conflict with field names in included win32 headers */
#undef Status

#include "ntstatus.h"

#include "x11drv.h"
#include "wingdi.h"
#include "winuser.h"

#include "wine/debug.h"
#include "wine/server.h"

WINE_DEFAULT_DEBUG_CHANNEL(x11drv);
WINE_DECLARE_DEBUG_CHANNEL(systray);

#define _NET_WM_MOVERESIZE_SIZE_TOPLEFT      0
#define _NET_WM_MOVERESIZE_SIZE_TOP          1
#define _NET_WM_MOVERESIZE_SIZE_TOPRIGHT     2
#define _NET_WM_MOVERESIZE_SIZE_RIGHT        3
#define _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT  4
#define _NET_WM_MOVERESIZE_SIZE_BOTTOM       5
#define _NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT   6
#define _NET_WM_MOVERESIZE_SIZE_LEFT         7
#define _NET_WM_MOVERESIZE_MOVE              8
#define _NET_WM_MOVERESIZE_SIZE_KEYBOARD     9
#define _NET_WM_MOVERESIZE_MOVE_KEYBOARD    10

#define _NET_WM_STATE_REMOVE  0
#define _NET_WM_STATE_ADD     1
#define _NET_WM_STATE_TOGGLE  2

#define SYSTEM_TRAY_REQUEST_DOCK    0
#define SYSTEM_TRAY_BEGIN_MESSAGE   1
#define SYSTEM_TRAY_CANCEL_MESSAGE  2

static const unsigned int net_wm_state_atoms[NB_NET_WM_STATES] =
{
    XATOM__KDE_NET_WM_STATE_SKIP_SWITCHER,
    XATOM__NET_WM_STATE_FULLSCREEN,
    XATOM__NET_WM_STATE_ABOVE,
    XATOM__NET_WM_STATE_MAXIMIZED_VERT,
    XATOM__NET_WM_STATE_SKIP_PAGER,
    XATOM__NET_WM_STATE_SKIP_TASKBAR
};

#define SWP_AGG_NOPOSCHANGE (SWP_NOSIZE | SWP_NOMOVE | SWP_NOCLIENTSIZE | SWP_NOCLIENTMOVE | SWP_NOZORDER)

/* is cursor clipping active? */
BOOL clipping_cursor = FALSE;

/* X context to associate a hwnd to an X window */
XContext winContext = 0;

/* X context to associate a struct x11drv_win_data to an hwnd */
static XContext win_data_context = 0;
static XContext host_window_context = 0;

static const WCHAR whole_window_prop[] =
    {'_','_','w','i','n','e','_','x','1','1','_','w','h','o','l','e','_','w','i','n','d','o','w',0};
static const WCHAR clip_window_prop[] =
    {'_','_','w','i','n','e','_','x','1','1','_','c','l','i','p','_','w','i','n','d','o','w',0};
/* visual id of whole_window, published next to it for X11DRV_GetDC in other processes */
static const WCHAR visual_id_prop[] =
    {'_','_','w','i','n','e','_','x','1','1','_','v','i','s','u','a','l','_','i','d',0};
static const WCHAR focus_time_prop[] =
    {'_','_','w','i','n','e','_','x','1','1','_','f','o','c','u','s','_','t','i','m','e',0};
static const WCHAR dcomp_swapchain_propW[] =
    {'_','_','w','i','n','e','_','d','c','o','m','p','_','s','w','a','p','c','h','a','i','n',0};
static const WCHAR *dcomp_swapchain_prop = dcomp_swapchain_propW;
static const WCHAR dcomp_popup_parent_propW[] =
    {'_','_','w','i','n','e','_','d','c','o','m','p','_','p','o','p','u','p','_','p','a','r','e','n','t',0};
static const WCHAR *dcomp_popup_parent_prop = dcomp_popup_parent_propW;
/* Set on the desktop window by dxgi while a DComp plugin GUI is hosted in THIS
 * process.  Used to mark embedded ownerless TOOLWINDOW popups as DROPDOWN_MENU
 * (see set_style_hints) — they anchor to the host window, so the per-window
 * dcomp discriminators below cannot see they belong to a DComp plugin.
 * The name is per-process, __wine_dcomp_active_<pid:08x> (issue 74): under a
 * session-wide name the flag also mis-typed borderless tool popups of
 * unrelated non-DComp processes.  set_style_hints runs in the process that
 * owns the window, so building the name from the current pid asks exactly
 * "does the popup's own process host a DComp GUI".  Lazy init is safe: callers
 * hold the win_data lock, and rebuilding writes identical bytes anyway. */
static const WCHAR dcomp_active_prop_prefixW[] =
    {'_','_','w','i','n','e','_','d','c','o','m','p','_','a','c','t','i','v','e','_',0};

static const WCHAR *dcomp_active_prop(void)
{
    static WCHAR name[ARRAY_SIZE(dcomp_active_prop_prefixW) + 8];

    if (!name[0])
    {
        static const char hex[] = "0123456789abcdef";
        DWORD pid = HandleToULong( NtCurrentTeb()->ClientId.UniqueProcess );
        WCHAR *p = name + ARRAY_SIZE(dcomp_active_prop_prefixW) - 1;
        int i;

        memcpy( name, dcomp_active_prop_prefixW, sizeof(dcomp_active_prop_prefixW) );
        for (i = 28; i >= 0; i -= 4) *p++ = hex[(pid >> i) & 0xf];
        *p = 0;
    }
    return name;
}

static const char *debugstr_mwm_hints( const MwmHints *hints )
{
    return wine_dbg_sprintf( "%lx,%lx", hints->functions, hints->decorations );
}

static const char *debugstr_size_hints( const XSizeHints *hints )
{
    char buffer[1024], *buf = buffer;
    buf += sprintf( buf, "{" );
    if (hints->flags & PPosition) buf += sprintf( buf, " pos %d,%d", hints->x, hints->y );
    if (hints->flags & PSize) buf += sprintf( buf, " size %d,%d", hints->width, hints->height );
    if (hints->flags & PMinSize) buf += sprintf( buf, " min %d,%d", hints->min_width, hints->min_height );
    if (hints->flags & PMaxSize) buf += sprintf( buf, " max %d,%d", hints->max_width, hints->max_height );
    if (hints->flags & PResizeInc) buf += sprintf( buf, " inc %d,%d", hints->width_inc, hints->height_inc );
    if (hints->flags & PAspect) buf += sprintf( buf, " a/r min %d:%d max %d:%d", hints->min_aspect.x, hints->min_aspect.y, hints->max_aspect.x, hints->max_aspect.y );
    if (hints->flags & PBaseSize) buf += sprintf( buf, " base %d,%d", hints->base_width, hints->base_height );
    if (hints->flags & PWinGravity) buf += sprintf( buf, " grav %d", hints->win_gravity );
    buf += sprintf( buf, " }" );
    return __wine_dbg_strdup( buffer );
}

static const char *debugstr_wm_hints( const XWMHints *hints )
{
    char buffer[1024], *buf = buffer;
    buf += sprintf( buf, "{" );
    if (hints->flags & InputHint) buf += sprintf( buf, " input %u", hints->input );
    if (hints->flags & StateHint) buf += sprintf( buf, " state %u", hints->initial_state );
    if (hints->flags & IconPixmapHint) buf += sprintf( buf, " icon pix %lx", hints->icon_pixmap );
    if (hints->flags & IconWindowHint) buf += sprintf( buf, " icon win %lx", hints->icon_window );
    if (hints->flags & IconPositionHint) buf += sprintf( buf, " icon pos %d,%d", hints->icon_x, hints->icon_y );
    if (hints->flags & IconMaskHint) buf += sprintf( buf, " icon mask %lx", hints->icon_mask );
    if (hints->flags & WindowGroupHint) buf += sprintf( buf, " group %lx", hints->window_group );
    if (hints->flags & XUrgencyHint) buf += sprintf( buf, " urgent" );
    buf += sprintf( buf, " }" );
    return __wine_dbg_strdup( buffer );
}

static const char *debugstr_monitor_indices( const struct monitor_indices *monitors )
{
    return wine_dbg_sprintf( "%ld,%ld,%ld,%ld", monitors->indices[0], monitors->indices[1], monitors->indices[2], monitors->indices[3] );
}

static pthread_mutex_t win_data_mutex;

static void host_window_add_ref( struct host_window *win )
{
    int ref = ++win->refcount;
    TRACE( "host window %p/%lx increasing refcount to %d\n", win, win->window, ref );
}

static void host_window_release( struct host_window *win )
{
    int ref = --win->refcount;

    TRACE( "host window %p/%lx decreasing refcount to %d\n", win, win->window, ref );

    if (!ref)
    {
        struct x11drv_thread_data *data = x11drv_thread_data();

        if (!win->destroyed) XSelectInput( data->display, win->window, 0 );
        XDeleteContext( data->display, win->window, host_window_context );
        if (win->parent) host_window_release( win->parent );
        free( win->children );
        free( win );
    }
}

POINT host_window_map_point( struct host_window *win, int x, int y )
{
    POINT pos = {x, y};

    while (win)
    {
        pos.x += win->rect.left;
        pos.y += win->rect.top;
        win = win->parent;
    }

    return pos;
}

static unsigned int find_host_window_child( struct host_window *win, Window child )
{
    unsigned int i;
    for (i = 0; i < win->children_count; i++) if (win->children[i].window == child) break;
    return i;
}

static int host_window_error( Display *display, XErrorEvent *event, void *arg )
{
    return (event->error_code == BadWindow);
}

/* whether an X window still exists: a BadWindow means it has been destroyed */
static BOOL x_window_exists( Display *display, Window window )
{
    XWindowAttributes attr;
    BOOL ret;

    X11DRV_expect_error( display, host_window_error, NULL );
    ret = XGetWindowAttributes( display, window, &attr ) != 0;
    if (X11DRV_check_error()) ret = FALSE;
    return ret;
}

struct host_window *get_host_window( Window window, BOOL create )
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    Window xparent = 0, xroot, *xchildren;
    struct host_window *win;
    XWindowAttributes attr;
    unsigned int nchildren;

    if (window == root_window) return NULL;
    if (!XFindContext( data->display, window, host_window_context, (XPointer *)&win )) return win;

    if (!create || !(win = calloc( 1, sizeof(*win) ))) return NULL;
    win->window = window;

    X11DRV_expect_error( data->display, host_window_error, NULL );
    XSelectInput( data->display, window, StructureNotifyMask );
    if (!XGetWindowAttributes( data->display, window, &attr )) memset( &attr, 0, sizeof(attr) );
    if (!XQueryTree( data->display, window, &xroot, &xparent, &xchildren, &nchildren )) xparent = root_window;
    else XFree( xchildren );
    if (X11DRV_check_error()) WARN( "window %lx already destroyed\n", window );

    host_window_set_parent( win, xparent );
    SetRect( &win->rect, attr.x, attr.y, attr.x + attr.width, attr.y + attr.height );
    if (win->parent) host_window_configure_child( win->parent, win->window, win->rect, FALSE );

    TRACE( "created host window %p/%lx, parent %lx rect %s\n", win, win->window,
           xparent, wine_dbgstr_rect(&win->rect) );
    XSaveContext( data->display, window, host_window_context, (char *)win );
    return win;
}

static void host_window_reparent( struct host_window **win, Window parent, Window window )
{
    struct host_window *old = *win, *new = get_host_window( parent, TRUE );
    unsigned int index;
    RECT rect = {0};
    void *tmp;

    if ((*win = new)) host_window_add_ref( new );

    if (old && (index = find_host_window_child( old, window )) < old->children_count)
    {
        rect = old->children[index].rect;
        old->children[index] = old->children[old->children_count - 1];
        old->children_count--;
    }

    TRACE( "parent %lx, window %lx, rect %s, old %p/%lx -> new %p/%lx\n", parent, window,
           wine_dbgstr_rect(&rect), old, old ? old->window : 0, new, new ? new->window : 0 );

    if (new && (index = find_host_window_child( new, window )) == new->children_count)
    {
        if (!(tmp = realloc( new->children, (index + 1) * sizeof(*new->children) ))) return;
        new->children = tmp;

        OffsetRect( &rect, -rect.left, -rect.top );
        new->children[index].window = window;
        new->children[index].rect = rect;

        new->children_count++;
    }

    if (old) host_window_release( old );
}

RECT host_window_configure_child( struct host_window *win, Window window, RECT rect, BOOL root_coords )
{
    unsigned int index;

    TRACE( "host win %p/%lx, window %lx, rect %s, root_coords %u\n", win, win->window,
           window, wine_dbgstr_rect(&rect), root_coords );

    if (root_coords)
    {
        POINT offset = host_window_map_point( win, 0, 0 );
        OffsetRect( &rect, -offset.x, -offset.y );
    }

    index = find_host_window_child( win, window );
    if (index < win->children_count) win->children[index].rect = rect;
    return rect;
}

void host_window_set_parent( struct host_window *win, Window parent )
{
    TRACE( "host window %p/%lx, parent %lx\n", win, win->window, parent );
    host_window_reparent( &win->parent, parent, win->window );
}

/***********************************************************************
 * http://standards.freedesktop.org/startup-notification-spec
 */
static void remove_startup_notification( struct x11drv_win_data *data )
{
    static LONG startup_notification_removed = 0;
    char message[1024];
    const char *id;
    int i;
    int pos;
    XEvent xevent;
    const char *src;
    int srclen;

    if (InterlockedCompareExchange(&startup_notification_removed, 1, 0) != 0)
        return;

    if (!(id = getenv( "DESKTOP_STARTUP_ID" )) || !id[0]) return;
    if ((src = strstr( id, "_TIME" ))) window_set_user_time( data, atol( src + 5 ), FALSE );

    pos = snprintf(message, sizeof(message), "remove: ID=");
    message[pos++] = '"';
    for (i = 0; id[i] && pos < sizeof(message) - 3; i++)
    {
        if (id[i] == '"' || id[i] == '\\')
            message[pos++] = '\\';
        message[pos++] = id[i];
    }
    message[pos++] = '"';
    message[pos++] = '\0';
    unsetenv( "DESKTOP_STARTUP_ID" );

    xevent.xclient.type = ClientMessage;
    xevent.xclient.message_type = x11drv_atom(_NET_STARTUP_INFO_BEGIN);
    xevent.xclient.display = data->display;
    xevent.xclient.window = data->whole_window;
    xevent.xclient.format = 8;

    src = message;
    srclen = strlen(src) + 1;

    while (srclen > 0)
    {
        int msglen = srclen;
        if (msglen > 20)
            msglen = 20;
        memset(&xevent.xclient.data.b[0], 0, 20);
        memcpy(&xevent.xclient.data.b[0], src, msglen);
        src += msglen;
        srclen -= msglen;

        XSendEvent( data->display, DefaultRootWindow( data->display ), False, PropertyChangeMask, &xevent );
        xevent.xclient.message_type = x11drv_atom(_NET_STARTUP_INFO);
    }
}

static BOOL is_managed( HWND hwnd )
{
    struct x11drv_win_data *data = get_win_data( hwnd );
    BOOL ret = data && data->managed;
    release_win_data( data );
    return ret;
}

static HWND *build_hwnd_list(void)
{
    NTSTATUS status;
    HWND *list;
    ULONG count = 128;

    for (;;)
    {
        if (!(list = malloc( count * sizeof(*list) ))) return NULL;
        status = NtUserBuildHwndList( 0, 0, 0, 0, 0, count, list, &count );
        if (!status) return list;
        free( list );
        if (status != STATUS_BUFFER_TOO_SMALL) return NULL;
    }
}

static BOOL has_owned_popups( HWND hwnd )
{
    HWND *list;
    UINT i;
    BOOL ret = FALSE;

    if (!(list = build_hwnd_list())) return FALSE;

    for (i = 0; list[i] != HWND_BOTTOM; i++)
    {
        if (list[i] == hwnd) break;  /* popups are always above owner */
        if (NtUserGetWindowRelative( list[i], GW_OWNER ) != hwnd) continue;
        if ((ret = is_managed( list[i] ))) break;
    }

    free( list );
    return ret;
}

/* returns the HWND for the X11 window, or the desktop window if it isn't a Wine window */
static HWND hwnd_from_window( Display *display, Window window )
{
    HWND hwnd, desktop = NtUserGetDesktopWindow();
    HWND *list;
    UINT i;

    if (!window) return 0;
    if (window == root_window) return desktop;
    if (!XFindContext( display, window, winContext, (char **)&hwnd )) return hwnd;

    if (!(list = build_hwnd_list())) return desktop;

    for (i = 0; list[i] != HWND_BOTTOM; i++)
        if (window == X11DRV_get_whole_window( list[i] ))
            break;
    hwnd = list[i] == HWND_BOTTOM ? desktop : list[i];

    free( list );

    return hwnd;
}

/***********************************************************************
 *              alloc_win_data
 */
static struct x11drv_win_data *alloc_win_data( Display *display, HWND hwnd )
{
    struct x11drv_win_data *data;

    if ((data = calloc( 1, sizeof(*data) )))
    {
        data->display = display;
        data->vis = default_visual;
        data->hwnd = hwnd;
        data->user_time = -1;
        pthread_mutex_lock( &win_data_mutex );
        XSaveContext( gdi_display, (XID)hwnd, win_data_context, (char *)data );
    }
    return data;
}


/***********************************************************************
 *		is_window_managed
 *
 * Check if a given window should be managed
 */
static BOOL is_window_managed( HWND hwnd, UINT swp_flags, BOOL fullscreen )
{
    DWORD style, ex_style;

    if (!managed_mode) return FALSE;

    /* child windows are not managed */
    style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
    if ((style & (WS_CHILD|WS_POPUP)) == WS_CHILD) return FALSE;
    /* activated windows are managed */
    if (!(swp_flags & (SWP_NOACTIVATE|SWP_HIDEWINDOW))) return TRUE;
    if (hwnd == get_active_window()) return TRUE;
    /* windows with caption are managed */
    if ((style & WS_CAPTION) == WS_CAPTION) return TRUE;
    /* windows with thick frame are managed */
    if (style & WS_THICKFRAME) return TRUE;
    if (style & WS_POPUP)
    {
        /* popup with sysmenu == caption are managed, except tool windows shown without
         * activation.  JUCE up to 8.0.1 gives every window without a title bar WS_SYSMENU and
         * shows it with SW_SHOWNA; its popup menus and tooltips are tool windows.  Managed, a
         * window manager with focus-follows-mouse focuses the menu the pointer enters and then
         * the window the pointer leaves it for; JUCE closes a menu once the focus is on a
         * window that is not its own, so a plug-in menu in a host frame closed as soon as the
         * pointer moved over it and back (wine-dev issue 769, after Mosen333/wine
         * bf709f42fec).  The decision is taken when the window is created and on every
         * SetWindowPos() before it is shown, and a managed window stays managed: JUCE makes a
         * menu topmost only after that, so WS_EX_TOPMOST cannot tell a menu from anything else.
         * Kept managed are the layered, click-through tool windows that are not topmost: the
         * drop shadows JUCE puts around a main window live as long as that window, and
         * unmanaged they would stay on every desktop and above every window. */
        if (style & WS_SYSMENU)
        {
            ex_style = NtUserGetWindowLongW( hwnd, GWL_EXSTYLE );
            if (!(ex_style & WS_EX_TOOLWINDOW)) return TRUE;
            if ((ex_style & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST)) ==
                (WS_EX_LAYERED | WS_EX_TRANSPARENT)) return TRUE;
        }
        /* full-screen popup windows are managed */
        if (fullscreen) return TRUE;
    }
    /* application windows are managed */
    ex_style = NtUserGetWindowLongW( hwnd, GWL_EXSTYLE );
    if (ex_style & WS_EX_APPWINDOW) return TRUE;
    /* Ownerless layered popups that never take the focus and are neither
     * click-through nor topmost live as long as the application window they
     * decorate: Codejock draws the drop shadow of its frames into one
     * (XTPFrameShadow, WineHQ bug 60187). Unmanaged, the window manager keeps
     * them above every window and on every desktop. Menus, tooltips and drag
     * images are topmost or click-through and stay unmanaged; JUCE's shadow
     * windows around them are layered tool windows too, but topmost and
     * without WS_EX_NOACTIVATE. */
    if ((style & WS_POPUP) && !NtUserGetWindowRelative( hwnd, GW_OWNER ) &&
        (ex_style & (WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST)) ==
        (WS_EX_LAYERED | WS_EX_NOACTIVATE))
    {
        TRACE( "%p: ownerless layered popup %08x/%08x is managed\n", hwnd, style, ex_style );
        return TRUE;
    }
    /* An owned popup that is an ordinary application window -- neither topmost nor a tool
     * window, not layered, click-through or WS_EX_NOACTIVATE -- belongs to the window manager
     * even when it is shown without activation.  Unmanaged, the window manager draws it above
     * every managed window (KWin keeps override-redirect windows in a layer of their own,
     * whatever their X stacking), so a topmost dialog of the application opens below it:
     * Fender Studio Pro 8's video player and plug-in windows (CCLShadowWindowClass, style
     * 0x9e000000, ex style 0) hid its save query that way (wine-dev issue 568).  Menus,
     * tooltips, drop-down lists, drag images and the popups of JUCE, FL Studio, Ableton Live
     * and WebView2 carry at least one of these extended styles and stay unmanaged.
     * Wine's own popup menus (class #32768) are owned WS_POPUP windows with ex style 0 when
     * created and only become topmost when shown; managed, the first click into one activates
     * it, the owner loses the activation and the menu closes before the item is chosen. */
    if ((style & WS_POPUP) && NtUserGetWindowRelative( hwnd, GW_OWNER ) &&
        NtUserGetClassLongW( hwnd, GCW_ATOM ) != 32768 /* POPUPMENU_CLASS_ATOM */ &&
        !(ex_style & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)))
    {
        TRACE( "%p: owned application popup %08x/%08x is managed\n", hwnd, style, ex_style );
        return TRUE;
    }
    /* windows that own popups are managed */
    if (has_owned_popups( hwnd )) return TRUE;
    /* default: not managed */
    return FALSE;
}


/***********************************************************************
 *		is_window_resizable
 *
 * Check if window should be made resizable by the window manager
 */
static inline BOOL is_window_resizable( struct x11drv_win_data *data, DWORD style )
{
    if (data->is_resizable) return TRUE;
    /* Metacity needs the window to be resizable to make it fullscreen */
    return data->is_fullscreen;
}

/***********************************************************************
 *              get_mwm_decorations
 */
static unsigned long get_mwm_decorations_for_style( DWORD style, DWORD ex_style )
{
    unsigned long ret = 0;

    if (ex_style & WS_EX_LAYERED) return 0;

    if (ex_style & WS_EX_TOOLWINDOW)
    {
        /* A titled tool window (REAPER's floating FX chains) gets its frame from
         * the window manager like any other titled window; untitled tool popups
         * (menus, tooltips, shadows) stay undecorated, and windows drawing their
         * own non-client area are caught by the window == visible check in
         * get_mwm_decorations().  Tool window captions have no minimize or
         * maximize button on Windows. */
        if (!decorate_tool_windows || (style & WS_CAPTION) != WS_CAPTION) return 0;
        ret = MWM_DECOR_TITLE | MWM_DECOR_BORDER;
        if (style & WS_SYSMENU) ret |= MWM_DECOR_MENU;
        return ret;
    }

    if ((style & WS_CAPTION) == WS_CAPTION)
    {
        ret |= MWM_DECOR_TITLE | MWM_DECOR_BORDER;
        if (style & WS_SYSMENU) ret |= MWM_DECOR_MENU;
        if (style & WS_MINIMIZEBOX) ret |= MWM_DECOR_MINIMIZE;
        if (style & WS_MAXIMIZEBOX) ret |= MWM_DECOR_MAXIMIZE;
    }
    return ret;
}


/***********************************************************************
 *              get_mwm_decorations
 */
static unsigned long get_mwm_decorations( struct x11drv_win_data *data, DWORD style, DWORD ex_style )
{
    if (EqualRect( &data->rects.window, &data->rects.visible )) return 0;
    return get_mwm_decorations_for_style( style, ex_style );
}


/***********************************************************************
 *              get_window_attributes
 *
 * Fill the window attributes structure for an X window.
 */
static int get_window_attributes( struct x11drv_win_data *data, XSetWindowAttributes *attr )
{
    DWORD ex_style = NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE );

    attr->colormap          = data->whole_colormap ? data->whole_colormap : default_colormap;
    attr->save_under        = ((NtUserGetClassLongW( data->hwnd, GCL_STYLE ) & CS_SAVEBITS) != 0);
    attr->bit_gravity       = NorthWestGravity;
    attr->backing_store     = NotUseful;
    attr->border_pixel      = 0;
    attr->event_mask        = (ExposureMask | KeyPressMask | KeyReleaseMask |
                               FocusChangeMask | KeymapStateMask | StructureNotifyMask | PropertyChangeMask |
                               VisibilityChangeMask);
    /* for transparent windows, exclude mouse events to allow mouse pass-through */
    if (!(ex_style & WS_EX_TRANSPARENT)) attr->event_mask |= (PointerMotionMask | ButtonPressMask |
                                                              ButtonReleaseMask | EnterWindowMask |
                                                              LeaveWindowMask);

    /* DComp windows: use None background_pixmap to avoid black flash on map.
     * Without this, XMapWindow shows background_pixel=0 (black) for 1 frame
     * before the first surface_flush writes content. With None, the X server
     * does not paint any background, so the parent content shows through.
     *
     * Also enable backing_store = Always so the X server saves window content
     * written via surface_flush (XPutImage).  When a popup/tooltip above this
     * window is unmapped, the X server uses the saved backing store to repaint
     * the exposed area immediately, avoiding a 1-frame flash of undefined
     * content (garbage, terminal, white) that occurs with NotUseful because
     * the client has not yet processed the Expose event. */
    if (get_marker_prop( data->hwnd, dcomp_swapchain_prop ))
    {
        TRACE( "using None background_pixmap + Always backing_store for DComp window %p\n", data->hwnd );
        attr->background_pixmap = None;
        attr->backing_store = Always;
        data->black_expose_bg = 0;
        return (CWSaveUnder | CWColormap | CWBorderPixel | CWBackPixmap |
                CWEventMask | CWBitGravity | CWBackingStore);
    }

    /* Issue 55: WS_EX_LAYERED windows render their own content; how to handle the
     * X expose background depends on the window's visual:
     *
     * - Per-pixel-alpha layered windows (UpdateLayeredWindow/ULW_ALPHA, ARGB32
     *   visual, data->use_alpha) such as JUCE's DropShadower use a 32-bit ARGB
     *   visual where background_pixel = 0 means fully TRANSPARENT (alpha 0).  That
     *   is exactly what the unpainted shadow border needs, so keep background_pixel
     *   = 0.  Using background_pixmap = None here leaves the ARGB buffer
     *   uninitialised, which a compositor shows as an opaque/milky border (issue
     *   55 follow-up: KORG LegacyCell audio-device dropdown shadow).
     *
     * - Constant-alpha / colour-key layered windows (SetLayeredWindowAttributes,
     *   default RGB visual, !data->use_alpha) such as the VSTGUI Win32DragBitmap
     *   have background_pixel = 0 == opaque BLACK, which flashes black on every
     *   move expose.  For those paint NO expose background (None) instead.  NO
     *   backing_store = Always — that froze a black frame for a moving window. */
    if (ex_style & WS_EX_LAYERED)
    {
        TRACE( "layered window %p use_alpha=%u layered=%u\n",
               data->hwnd, data->use_alpha, data->layered );
        if (data->use_alpha)
        {
            attr->background_pixel = 0;  /* ARGB32: pixel 0 == transparent */
            data->black_expose_bg = 0;
            return (CWSaveUnder | CWColormap | CWBorderPixel | CWBackPixel |
                    CWEventMask | CWBitGravity | CWBackingStore);
        }
        attr->background_pixmap = None;
        data->black_expose_bg = 0;
        return (CWSaveUnder | CWColormap | CWBorderPixel | CWBackPixmap |
                CWEventMask | CWBitGravity | CWBackingStore);
    }

    /* no background is set on this path (upstream 73f7ca409a9), so there is none to suppress */
    data->black_expose_bg = 0;
    return (CWSaveUnder | CWColormap | CWBorderPixel |
            CWEventMask | CWBitGravity | CWBackingStore);
}

/***********************************************************************
 *              sync_window_input_shape
 *
 * Update the X11 window input shape for WS_EX_TRANSPARENT windows.
 * This uses the ShapeInput extension to control which areas of the window
 * can receive input events.
 */
static void sync_window_input_shape( struct x11drv_win_data *data )
{
#ifdef HAVE_LIBXSHAPE
    DWORD ex_style = NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE );

    if (!data->whole_window) return;

    if (ex_style & WS_EX_TRANSPARENT)
    {
        /* For transparent windows, set an empty input shape to allow mouse pass-through */
        static XRectangle empty_rect;
        XShapeCombineRectangles( data->display, data->whole_window, ShapeInput, 0, 0,
                                 &empty_rect, 1, ShapeSet, YXBanded );
        TRACE( "window %p/%lx set empty input shape for WS_EX_TRANSPARENT\n",
               data->hwnd, data->whole_window );
    }
    else
    {
        /* For normal windows, reset input shape to default (full window) */
        XShapeCombineMask( data->display, data->whole_window, ShapeInput, 0, 0, None, ShapeSet );
        TRACE( "window %p/%lx reset input shape to default\n",
               data->hwnd, data->whole_window );
    }
#endif
}

/***********************************************************************
 *              sync_window_style
 *
 * Change the X window attributes when the window style has changed.
 */
static void sync_window_style( struct x11drv_win_data *data )
{
    if (data->whole_window != root_window && !data->embedded)
    {
        XSetWindowAttributes attr;
        int mask = get_window_attributes( data, &attr );

        TRACE( "window %p/%lx changing attributes mask %#x, serial %lu\n", data->hwnd,
               data->whole_window, mask, NextRequest( data->display ) );
        XChangeWindowAttributes( data->display, data->whole_window, mask, &attr );
        x11drv_xinput2_enable( data->display, data->whole_window );
        sync_window_input_shape( data );
    }
}

static void sync_empty_window_shape( struct x11drv_win_data *data, struct window_surface *surface )
{
#ifdef HAVE_LIBXSHAPE
    if (IsRectEmpty( &data->rects.window ))  /* set an empty shape */
    {
        static XRectangle empty_rect;
        XShapeCombineRectangles( data->display, data->whole_window, ShapeBounding, 0, 0,
                                 &empty_rect, 1, ShapeSet, YXBanded );
    }
    else
    {
        XShapeCombineMask( gdi_display, data->whole_window, ShapeBounding, 0, 0, None, ShapeSet );
        /* invalidate surface shape to make sure it gets updated again */
        if (surface) window_surface_set_shape( surface, 0 );
    }
#endif
}

/***********************************************************************
 *              sync_window_region
 *
 * Update the X11 window region.
 */
static void sync_window_region( struct x11drv_win_data *data, HRGN win_region )
{
#ifdef HAVE_LIBXSHAPE
    HRGN hrgn = win_region;

    if (!data->whole_window) return;
    if (client_side_graphics) return; /* use surface shape instead */
    data->shaped = FALSE;

    if (hrgn == (HRGN)1)  /* hack: win_region == 1 means retrieve region from server */
    {
        if (!(hrgn = NtGdiCreateRectRgn( 0, 0, 0, 0 ))) return;
        if (NtUserGetWindowRgnEx( data->hwnd, hrgn, 0 ) == ERROR)
        {
            NtGdiDeleteObjectApp( hrgn );
            hrgn = 0;
        }
    }

    if (!hrgn)
    {
        XShapeCombineMask( data->display, data->whole_window, ShapeBounding, 0, 0, None, ShapeSet );
    }
    else
    {
        RGNDATA *pRegionData;

        if (NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE ) & WS_EX_LAYOUTRTL)
            NtUserMirrorRgn( data->hwnd, hrgn );
        if ((pRegionData = X11DRV_GetRegionData( hrgn, 0 )))
        {
            XShapeCombineRectangles( data->display, data->whole_window, ShapeBounding,
                                     data->rects.window.left - data->rects.visible.left,
                                     data->rects.window.top - data->rects.visible.top,
                                     (XRectangle *)pRegionData->Buffer,
                                     pRegionData->rdh.nCount, ShapeSet, YXBanded );
            free( pRegionData );
            data->shaped = TRUE;
        }
    }
    if (hrgn && hrgn != win_region) NtGdiDeleteObjectApp( hrgn );
#endif  /* HAVE_LIBXSHAPE */
}


/***********************************************************************
 *              sync_window_opacity
 */
static void sync_window_opacity( Display *display, Window win, BYTE alpha, DWORD flags )
{
    unsigned long opacity = 0xffffffff;

    if (flags & LWA_ALPHA) opacity = (0xffffffff / 0xff) * alpha;

    if (opacity == 0xffffffff)
        XDeleteProperty( display, win, x11drv_atom(_NET_WM_WINDOW_OPACITY) );
    else
        XChangeProperty( display, win, x11drv_atom(_NET_WM_WINDOW_OPACITY),
                         XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&opacity, 1 );
}


/***********************************************************************
 *              sync_window_text
 */
static void sync_window_text( Display *display, Window win, const WCHAR *text )
{
    DWORD count, len;
    char *buffer, *utf8_buffer;
    XTextProperty prop;

    /* allocate new buffer for window text */
    len = lstrlenW( text );
    count = len * 3 + 1;
    if (!(buffer = malloc( count ))) return;
    ntdll_wcstoumbs( text, len + 1, buffer, count, FALSE );

    RtlUnicodeToUTF8N( NULL, 0, &count, text, len * sizeof(WCHAR) );
    if (!(utf8_buffer = malloc( count )))
    {
        free( buffer );
        return;
    }
    RtlUnicodeToUTF8N( utf8_buffer, count, &count, text, len * sizeof(WCHAR) );

    if (XmbTextListToTextProperty( display, &buffer, 1, XStdICCTextStyle, &prop ) == Success)
    {
        XSetWMName( display, win, &prop );
        XSetWMIconName( display, win, &prop );
        XFree( prop.value );
    }
    /*
      Implements a NET_WM UTF-8 title. It should be without a trailing \0,
      according to the standard
      ( http://www.pps.jussieu.fr/~jch/software/UTF8_STRING/UTF8_STRING.text ).
    */
    XChangeProperty( display, win, x11drv_atom(_NET_WM_NAME), x11drv_atom(UTF8_STRING),
                     8, PropModeReplace, (unsigned char *) utf8_buffer, count);

    free( utf8_buffer );
    free( buffer );
}


/***********************************************************************
 *              get_bitmap_argb
 *
 * Return the bitmap bits in ARGB format. Helper for setting icon hints.
 */
static unsigned long *get_bitmap_argb( HDC hdc, HBITMAP color, HBITMAP mask, unsigned int *size )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    BITMAP bm;
    unsigned long *bits = NULL;
    unsigned int *ptr;
    unsigned char *mask_bits = NULL;
    int i, j;
    BOOL has_alpha = FALSE;

    if (!NtGdiExtGetObjectW( color, sizeof(bm), &bm )) return NULL;
    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biWidth = bm.bmWidth;
    info->bmiHeader.biHeight = -bm.bmHeight;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biBitCount = 32;
    info->bmiHeader.biCompression = BI_RGB;
    info->bmiHeader.biSizeImage = bm.bmWidth * bm.bmHeight * 4;
    info->bmiHeader.biXPelsPerMeter = 0;
    info->bmiHeader.biYPelsPerMeter = 0;
    info->bmiHeader.biClrUsed = 0;
    info->bmiHeader.biClrImportant = 0;
    *size = bm.bmWidth * bm.bmHeight + 2;
    if (!(bits = malloc( *size * sizeof(*bits) ))) goto failed;
    ptr = (unsigned int *)bits;
    if (!NtGdiGetDIBitsInternal( hdc, color, 0, bm.bmHeight, ptr + 2, info, DIB_RGB_COLORS, 0, 0 ))
        goto failed;

    ptr[0] = bm.bmWidth;
    ptr[1] = bm.bmHeight;

    for (i = 0; i < bm.bmWidth * bm.bmHeight; i++)
        if ((has_alpha = (ptr[i + 2] & 0xff000000) != 0)) break;

    if (!has_alpha)
    {
        unsigned int width_bytes = (bm.bmWidth + 31) / 32 * 4;
        /* generate alpha channel from the mask */
        info->bmiHeader.biBitCount = 1;
        info->bmiHeader.biSizeImage = width_bytes * bm.bmHeight;
        if (!(mask_bits = malloc( info->bmiHeader.biSizeImage ))) goto failed;
        if (!NtGdiGetDIBitsInternal( hdc, mask, 0, bm.bmHeight, mask_bits, info, DIB_RGB_COLORS, 0, 0 ))
            goto failed;
        ptr = (unsigned int *)bits + 2;
        for (i = 0; i < bm.bmHeight; i++)
            for (j = 0; j < bm.bmWidth; j++, ptr++)
                if (!((mask_bits[i * width_bytes + j / 8] << (j % 8)) & 0x80)) *ptr |= 0xff000000;
        free( mask_bits );
    }

    /* convert to array of longs */
    if (bits && sizeof(long) > sizeof(int))
    {
        ptr = (unsigned int *)bits;
        for (i = *size - 1; i >= 0; i--) bits[i] = ptr[i];
    }
    return bits;

failed:
    free( bits );
    free( mask_bits );
    return NULL;
}


/***********************************************************************
 *              create_icon_pixmaps
 */
static BOOL create_icon_pixmaps( HDC hdc, const ICONINFO *icon, Pixmap *icon_ret, Pixmap *mask_ret )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    XVisualInfo vis = default_visual;
    struct gdi_image_bits bits;
    Pixmap color_pixmap = 0, mask_pixmap = 0;
    int lines;
    unsigned int i;

    bits.ptr = NULL;
    bits.free = NULL;
    bits.is_copy = TRUE;

    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biBitCount = 0;
    if (!(lines = NtGdiGetDIBitsInternal( hdc, icon->hbmColor, 0, 0, NULL, info, DIB_RGB_COLORS, 0, 0 )))
        goto failed;
    if (!(bits.ptr = malloc( info->bmiHeader.biSizeImage ))) goto failed;
    if (!NtGdiGetDIBitsInternal( hdc, icon->hbmColor, 0, lines, bits.ptr, info, DIB_RGB_COLORS, 0, 0 ))
        goto failed;

    color_pixmap = create_pixmap_from_image( hdc, &vis, info, &bits, DIB_RGB_COLORS );
    free( bits.ptr );
    bits.ptr = NULL;
    if (!color_pixmap) goto failed;

    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biBitCount = 0;
    if (!(lines = NtGdiGetDIBitsInternal( hdc, icon->hbmMask, 0, 0, NULL, info, DIB_RGB_COLORS, 0, 0 )))
        goto failed;
    if (!(bits.ptr = malloc( info->bmiHeader.biSizeImage ))) goto failed;
    if (!NtGdiGetDIBitsInternal( hdc, icon->hbmMask, 0, lines, bits.ptr, info, DIB_RGB_COLORS, 0, 0 ))
        goto failed;

    /* invert the mask */
    for (i = 0; i < info->bmiHeader.biSizeImage / sizeof(DWORD); i++) ((DWORD *)bits.ptr)[i] ^= ~0u;

    vis.depth = 1;
    mask_pixmap = create_pixmap_from_image( hdc, &vis, info, &bits, DIB_RGB_COLORS );
    free( bits.ptr );
    bits.ptr = NULL;
    if (!mask_pixmap) goto failed;

    *icon_ret = color_pixmap;
    *mask_ret = mask_pixmap;
    return TRUE;

failed:
    if (color_pixmap) XFreePixmap( gdi_display, color_pixmap );
    free( bits.ptr );
    return FALSE;
}


/***********************************************************************
 *              set_window_icon_data
 */
static void set_window_icon_data( struct x11drv_win_data *data, HICON icon, const ICONINFO *ii,
                                  HICON icon_small, const ICONINFO *ii_small )
{
    HDC hDC;
    unsigned int size;
    unsigned long *bits;
    Pixmap icon_pixmap, mask_pixmap;

    hDC = NtGdiCreateCompatibleDC(0);
    bits = get_bitmap_argb( hDC, ii->hbmColor, ii->hbmMask, &size );
    if (bits && icon_small)
    {
        unsigned int size_small;
        unsigned long *bits_small, *new;

        if ((bits_small = get_bitmap_argb( hDC, ii_small->hbmColor, ii_small->hbmMask, &size_small )) &&
            (bits_small[0] != bits[0] || bits_small[1] != bits[1]))  /* size must be different */
        {
            if ((new = realloc( bits, (size + size_small) * sizeof(unsigned long) )))
            {
                bits = new;
                memcpy( bits + size, bits_small, size_small * sizeof(unsigned long) );
                size += size_small;
            }
        }
        free( bits_small );
    }
    if (!create_icon_pixmaps( hDC, ii, &icon_pixmap, &mask_pixmap )) icon_pixmap = mask_pixmap = 0;
    NtGdiDeleteObjectApp( hDC );

    if (data->icon_pixmap) XFreePixmap( gdi_display, data->icon_pixmap );
    if (data->icon_mask) XFreePixmap( gdi_display, data->icon_mask );
    free( data->icon_bits );
    data->net_wm_icon_serial = 0; /* allow requesting it again */
    data->icon_pixmap = icon_pixmap;
    data->icon_mask = mask_pixmap;
    data->icon_bits = bits;
    data->icon_size = size;
}

static void window_set_wm_normal_hints( struct x11drv_win_data *data, XSizeHints *new_hints )
{
    const XSizeHints *old_hints = &data->pending_state.wm_normal_hints;

    data->desired_state.wm_normal_hints = *new_hints;
    if (!data->whole_window) return; /* no window or not managed, nothing to update */
    if (!memcmp( old_hints, new_hints, sizeof(*new_hints) )) return; /* hints are the same, nothing to update */

    data->pending_state.wm_normal_hints = *new_hints;
    data->wm_normal_hints_serial = NextRequest( data->display );
    TRACE( "window %p/%lx, requesting WM_NORMAL_HINTS %s serial %lu\n", data->hwnd, data->whole_window,
           debugstr_size_hints(&data->pending_state.wm_normal_hints), data->wm_normal_hints_serial );
    XSetWMNormalHints( data->display, data->whole_window, new_hints );
}


/***********************************************************************
 *              set_size_hints
 *
 * set the window size hints
 */
static void set_size_hints( struct x11drv_win_data *data, DWORD style )
{
    XSizeHints *size_hints;

    if (!(size_hints = XAllocSizeHints())) return;

    size_hints->win_gravity = StaticGravity;
    size_hints->flags |= PWinGravity;

    /* don't update size hints if window is not in normal state */
    if (!(style & (WS_MINIMIZE | WS_MAXIMIZE)))
    {
        if (data->hwnd != NtUserGetDesktopWindow())  /* don't force position of desktop */
        {
            POINT pt = virtual_screen_to_root( data->rects.visible.left, data->rects.visible.top );
            size_hints->x = pt.x;
            size_hints->y = pt.y;
            size_hints->flags |= PPosition;
        }
        else size_hints->win_gravity = NorthWestGravity;

        if (!is_window_resizable( data, style ))
        {
            size_hints->max_width = data->rects.visible.right - data->rects.visible.left;
            size_hints->max_height = data->rects.visible.bottom - data->rects.visible.top;
            if (size_hints->max_width <= 0 ||size_hints->max_height <= 0)
                size_hints->max_width = size_hints->max_height = 1;
            size_hints->min_width = size_hints->max_width;
            size_hints->min_height = size_hints->max_height;
            size_hints->flags |= PMinSize | PMaxSize;
        }
        else
        {
            /* A resizable window gets the application's WM_GETMINMAXINFO limits.  Without
             * PMinSize the window manager shrinks it below ptMinTrackSize during an interactive
             * resize, win32 clamps every step back from WM_WINDOWPOSCHANGING, and after the
             * release the X window stays small while win32 keeps the minimum (vatSys VSCS).
             * win32u caches the sizes in raw pixels for the window rect; the hints describe the
             * visible rect, so the frame win32 draws itself comes off. */
            struct get_min_max_track_params track;

            if (NtUserGetMinMaxTrack( data->hwnd, &track ))
            {
                int frame_w = (data->rects.window.right - data->rects.window.left)
                              - (data->rects.visible.right - data->rects.visible.left);
                int frame_h = (data->rects.window.bottom - data->rects.window.top)
                              - (data->rects.visible.bottom - data->rects.visible.top);

                size_hints->min_width = max( track.min_track.x - frame_w, 1 );
                size_hints->min_height = max( track.min_track.y - frame_h, 1 );
                size_hints->flags |= PMinSize;
                if (track.max_track.x > 0 && track.max_track.y > 0)
                {
                    size_hints->max_width = max( track.max_track.x - frame_w, size_hints->min_width );
                    size_hints->max_height = max( track.max_track.y - frame_h, size_hints->min_height );
                    size_hints->flags |= PMaxSize;
                }
            }
        }
    }

    window_set_wm_normal_hints( data, size_hints );
    XFree( size_hints );
}

/* bits that can trigger spurious ConfigureNotify events */
static const UINT config_notify_mask = (1 << NET_WM_STATE_MAXIMIZED) | (1 << NET_WM_STATE_FULLSCREEN) |
                                       (1 << NET_WM_STATE_ABOVE);

static BOOL window_needs_mwm_hints_change_delay( struct x11drv_win_data *data )
{
    if (data->pending_state.wm_state == WithdrawnState) return FALSE; /* window is unmapped, should be safe to make any change */
    if (!data->configure_serial && !data->net_wm_state_serial) return FALSE; /* no other requests are pending, should be safe */
    /* check whether we have a pending configure, either directly or because of a _NET_WM_STATE change which might trigger one  */
    if (!data->configure_serial && !((data->pending_state.net_wm_state ^ data->current_state.net_wm_state) & config_notify_mask)) return FALSE;
    /* delay any new _MOTIF_WM_HINTS change which might trigger a ConfigureNotify when a config/_NET_WM_STATE change is pending */
    return (!data->desired_state.mwm_hints.decorations != !data->pending_state.mwm_hints.decorations);
}

static BOOL window_needs_net_wm_state_change_delay( struct x11drv_win_data *data )
{
    if (data->pending_state.wm_state == WithdrawnState) return FALSE; /* window is unmapped, should be safe to make any change */
    if (!data->configure_serial && !data->mwm_hints_serial) return FALSE; /* no other requests are pending, should be safe */
    /* check whether we have a pending configure, either directly or because _MOTIF_WM_HINTS decoration changed */
    if (!data->configure_serial && !(!data->pending_state.mwm_hints.decorations != !data->current_state.mwm_hints.decorations)) return FALSE;
    /* delay any new _NET_WM_STATE change which might trigger a ConfigureNotify when a config/_MOTIF_WM_HINTS change is pending */
    return (data->desired_state.net_wm_state ^ data->pending_state.net_wm_state) & config_notify_mask;
}

static BOOL window_needs_config_change_delay( struct x11drv_win_data *data )
{
    if (!data->managed || data->embedded) return FALSE; /* window is not managed or is embedded, safe to make changes */
    if (data->pending_state.wm_state == WithdrawnState) return FALSE; /* window is unmapped, should be safe to make any change */
    if (data->configure_serial) return TRUE; /* another config update is pending, wait for it to complete */
    /* delay any config request when a _NET_WM_STATE or _MOTIF_WM_HINTS change which might trigger a ConfigureNotify is in flight */
    return (data->net_wm_state_serial && (data->pending_state.net_wm_state ^ data->current_state.net_wm_state) & config_notify_mask) ||
           (data->mwm_hints_serial && (!data->pending_state.mwm_hints.decorations != !data->current_state.mwm_hints.decorations));
}

static void window_set_mwm_hints( struct x11drv_win_data *data, const MwmHints *new_hints )
{
    const MwmHints *old_hints = &data->pending_state.mwm_hints;

    data->desired_state.mwm_hints = *new_hints;
    if (data->state_locks) return; /* win32 state is being updated, delay the change */
    if (!data->whole_window || !data->managed || data->embedded) return; /* no window or not managed, nothing to update */
    if (!memcmp( old_hints, new_hints, sizeof(*new_hints) )) return; /* hints are the same, nothing to update */

    if (window_needs_mwm_hints_change_delay( data ))
    {
        TRACE( "window %p/%lx is updating _NET_WM_STATE/config, delaying request\n", data->hwnd, data->whole_window );
        return;
    }

    if (data->pending_state.wm_state == IconicState) return; /* window is iconic and may be mapped or not, don't update its state now */

    if (old_hints->decorations != new_hints->decorations) data->wm_frame_changed = TRUE;
    data->pending_state.mwm_hints = *new_hints;
    data->mwm_hints_serial = NextRequest( data->display );
    TRACE( "window %p/%lx, requesting _MOTIF_WM_HINTS %s serial %lu\n", data->hwnd, data->whole_window,
           debugstr_mwm_hints(&data->pending_state.mwm_hints), data->mwm_hints_serial );
    XChangeProperty( data->display, data->whole_window, x11drv_atom(_MOTIF_WM_HINTS), x11drv_atom(_MOTIF_WM_HINTS),
                     32, PropModeReplace, (unsigned char *)new_hints, sizeof(*new_hints) / sizeof(long) );
}


/***********************************************************************
 *              is_close_enabled
 *
 * Whether the caption close button of the window is enabled: the same test as
 * handle_wm_protocols() applies to WM_DELETE_WINDOW and as win32u uses to draw
 * the button grayed, so that the window manager does not offer a close button
 * that a click would then be discarded for.
 */
static BOOL is_close_enabled( HWND hwnd )
{
    HMENU sys_menu;
    UINT state;

    if (NtUserGetClassLongW( hwnd, GCL_STYLE ) & CS_NOCLOSE) return FALSE;
    if (!(sys_menu = NtUserGetSystemMenu( hwnd, FALSE ))) return TRUE;
    state = NtUserThunkedMenuItemInfo( sys_menu, SC_CLOSE, MF_BYCOMMAND, NtUserGetMenuState, NULL, NULL );
    return state != 0xffffffff && !(state & (MF_DISABLED | MF_GRAYED));
}


/***********************************************************************
 *              set_mwm_hints
 */
static void set_mwm_hints( struct x11drv_win_data *data, UINT style, UINT ex_style )
{
    MwmHints mwm_hints;

    if (data->hwnd == NtUserGetDesktopWindow())
    {
        mwm_hints.functions        = MWM_FUNC_MOVE | MWM_FUNC_MINIMIZE | MWM_FUNC_CLOSE;
        if (is_desktop_fullscreen())
        {
            mwm_hints.decorations = 0;
            mwm_hints.functions |= MWM_FUNC_RESIZE;  /* some WMs need this to make it fullscreen */
        }
        else mwm_hints.decorations = MWM_DECOR_TITLE | MWM_DECOR_BORDER | MWM_DECOR_MENU | MWM_DECOR_MINIMIZE;
    }
    else
    {
        mwm_hints.decorations = get_mwm_decorations( data, style, ex_style );
        mwm_hints.functions = MWM_FUNC_MOVE;
        if (is_window_resizable( data, style )) mwm_hints.functions |= MWM_FUNC_RESIZE;
        if (!(style & WS_DISABLED))
        {
            if (is_close_enabled( data->hwnd )) mwm_hints.functions |= MWM_FUNC_CLOSE;
            if (style & WS_MINIMIZEBOX) mwm_hints.functions |= MWM_FUNC_MINIMIZE;
            if (style & WS_MAXIMIZEBOX) mwm_hints.functions |= MWM_FUNC_MAXIMIZE;

            /* The window can be programmatically minimized even without
               a minimize box button. Allow the WM to restore it. */
            if (style & WS_MINIMIZE)    mwm_hints.functions |= MWM_FUNC_MINIMIZE | MWM_FUNC_MAXIMIZE;
            /* The window can be programmatically maximized even without
               a maximize box button. Allow the WM to maximize it. */
            if (style & WS_MAXIMIZE)    mwm_hints.functions |= MWM_FUNC_MAXIMIZE;
        }
    }

    mwm_hints.flags = MWM_HINTS_FUNCTIONS | MWM_HINTS_DECORATIONS;
    mwm_hints.input_mode = 0;
    mwm_hints.status = 0;
    window_set_mwm_hints( data, &mwm_hints );
}


static void window_set_net_wm_window_type( struct x11drv_win_data *data, enum x11drv_atoms atom )
{
    Atom old_type = data->pending_state.net_wm_window_type, new_type = X11DRV_Atoms[atom - FIRST_XATOM];

    data->desired_state.net_wm_window_type = new_type;
    if (!data->whole_window) return; /* no window or not managed, nothing to update */
    if (old_type == new_type) return; /* hints are the same, nothing to update */

    data->pending_state.net_wm_window_type = new_type;
    TRACE( "window %p/%lx, requesting _NET_WM_WINDOW_TYPE %lx (%s) serial %lu\n", data->hwnd, data->whole_window,
           new_type, X11DRV_atom_names[atom - FIRST_XATOM], NextRequest( data->display ) );
    XChangeProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_WINDOW_TYPE), XA_ATOM,
                     32, PropModeReplace, (unsigned char *)&new_type, 1 );
}

static void window_set_wm_hints( struct x11drv_win_data *data, XWMHints *new_hints )
{
    const XWMHints *old_hints = &data->pending_state.wm_hints;

    data->desired_state.wm_hints = *new_hints;
    if (!data->whole_window) return; /* no window or not managed, nothing to update */
    if (!memcmp( old_hints, new_hints, sizeof(*new_hints) )) return; /* hints are the same, nothing to update */

    data->pending_state.wm_hints = *new_hints;
    data->wm_hints_serial = NextRequest( data->display );
    TRACE( "window %p/%lx, requesting WM_HINTS %s serial %lu\n", data->hwnd, data->whole_window,
           debugstr_wm_hints(&data->pending_state.wm_hints), data->wm_hints_serial );
    XSetWMHints( data->display, data->whole_window, new_hints );
}

static void window_set_net_wm_icon( struct x11drv_win_data *data, const void *icon_data, UINT icon_size )
{
    /* we don't keep track of requested icon data exactly, and use net_wm_icon_serial instead */
    if (!data->whole_window) return; /* no window or not managed, nothing to update */
    if (data->net_wm_icon_serial) return; /* icon has already been requested */

    data->net_wm_icon_serial = NextRequest( data->display );
    TRACE( "window %p/%lx, requesting _NET_WM_ICON %p/%u serial %lu\n", data->hwnd, data->whole_window,
           icon_data, icon_size, data->net_wm_icon_serial );
    if (icon_data) XChangeProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_ICON), XA_CARDINAL,
                                    32, PropModeReplace, icon_data, icon_size );
    else XDeleteProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_ICON) );
}

/***********************************************************************
 *              set_style_hints
 */
static void set_style_hints( struct x11drv_win_data *data, DWORD style, DWORD ex_style )
{
    Window group_leader = data->whole_window;
    HWND owner = NtUserGetWindowRelative( data->hwnd, GW_OWNER );
    Window owner_win = 0;
    BOOL owner_from_heuristic = FALSE, anchor_is_dcomp = FALSE;
    XWMHints *wm_hints;

    if (owner)
    {
        owner = NtUserGetAncestor( owner, GA_ROOT );
        owner_win = X11DRV_get_whole_window( owner );
    }

    /* DComp popup-stack transient anchor (set by the dxgi SET_TARGET handler):
     * the previously-opened popup/main target. This is a STABLE anchor that
     * yields the correct nested hierarchy (main <- settings <- dropdown), unlike
     * get_active_window() which drifts to the GL-presenting main window and pulls
     * every popup behind it (Trinity standalone z-order regression). Read here
     * before the TOOLWINDOW heuristic so it also covers the settings target
     * (NORMAL/WS_CAPTION, which never enters the TOOLWINDOW branch). Windows
     * without this property (e.g. embedded VST3 popups) fall through to the
     * unchanged get_active_window() path below. */
    if (!owner_win)
    {
        HWND popup_parent = get_marker_prop( data->hwnd, dcomp_popup_parent_prop );
        if (popup_parent && popup_parent != data->hwnd)
        {
            Window parent_win = X11DRV_get_whole_window( NtUserGetAncestor( popup_parent, GA_ROOT ) );
            if (parent_win)
            {
                owner_win = parent_win;
                group_leader = parent_win;
            }
        }
    }

    /* For ownerless WS_POPUP|WS_EX_TOOLWINDOW windows (e.g. JUCE popup menus in
     * embedded VST3 plugins), use the active window as implicit transient parent.
     * Without transient_for, the window manager has no stacking context and may
     * place the popup behind the application window.
     *
     * Exclude windows that carry WS_CAPTION: a titled WS_EX_TOOLWINDOW is a
     * decorated top-level app window (e.g. FL Studio's invisible 1x1 container,
     * style 0x94ca0000 = WS_POPUP|WS_CAPTION|WS_SYSMENU), not a borderless popup
     * menu.  Such windows must stay out of the popup heuristic — see the matching
     * WS_CAPTION guard on the UTILITY branch below (issue 50). */
    if (!owner_win && (style & WS_POPUP) && (ex_style & WS_EX_TOOLWINDOW)
            && !(style & WS_CAPTION))
    {
        HWND active = get_active_window();
        if (active && active != data->hwnd)
        {
            HWND active_root = NtUserGetAncestor( active, GA_ROOT );
            Window active_win = X11DRV_get_whole_window( active_root );
            if (active_win)
            {
                /* Issue 81 + 82: do NOT set WM_TRANSIENT_FOR and do NOT fold
                 * this window into the active window's WM_HINTS window_group.
                 * KWin propagates _NET_WM_STATE_DEMANDS_ATTENTION both via
                 * window_group (issue 81: persistent frame) AND via the
                 * transient-parent (issue 82: frame while a menu popup is
                 * open).  Vanilla sets neither on ownerless TOOLWINDOWs and has
                 * neither problem; matching that here.  DComp popups still get
                 * their anchor via the dcomp_popup_parent_prop path above. */
                owner_from_heuristic = TRUE;
            }
            /* If the anchor (active window) is itself a DComp composition-swapchain
             * window — the continuously GL-presenting main window, e.g. KORG Trinity
             * standalone — this ownerless TOOLWINDOW is an in-plugin popup sitting
             * over it.  Mark it so the type logic below uses DROPDOWN_MENU instead
             * of UTILITY: the main window's present-driven self-reactivation steals
             * _NET_ACTIVE_WINDOW from an activatable (UTILITY) popup → focus fight →
             * flicker (same class as the #2 settings-popup regression, but these
             * popups carry no __wine_dcomp_popup_parent property).  Embedded plugin
             * GUIs anchor to the host window, which is NOT a DComp swapchain target,
             * so they stay UTILITY → unchanged (no embedded regression). */
            if (active_root && get_marker_prop( active_root, dcomp_swapchain_prop ))
                anchor_is_dcomp = TRUE;
        }
    }

    /* An owned WS_EX_APPWINDOW window has its own taskbar button on Windows.  Task
     * managers do not list a window that is transient for another one (KDE's
     * libtaskmanager, Plasma 5 X11 model and the Plasma 6 Wayland model through KWin's
     * parent window), but they do list a window that is transient for the root window:
     * a group transient (NETWM 7.3), which the window manager keeps above every window
     * of its group mapped before it -- the owner, which is made the group leader.  So
     * the window manager enforces the owner order itself, and never raises an owner
     * it was told to activate or that was clicked above the windows it owns.  Without
     * any transient hint (wine-dev issue 531) the driver could only restack the owner
     * after the window manager had raised it, visible as a flicker under KWin on
     * Wayland and leaving an owned window behind a maximised owner while it was being
     * moved (wine-dev issue 538).  Known cost: a group transient also stays above the
     * owned windows mapped before it, so an older sibling cannot be raised above a
     * younger one.
     *
     * KWin makes a group transient transient only for the group members it managed before
     * it (X11Window::checkGroup), never for a member that joins the group later.  An owned
     * window shown before its owner -- vatSys shows VSCS and ATIS behind its splash screen
     * and the main window after it -- would stay unrelated to the owner, which the window
     * manager then raises above it on every click (giang17/wine issue 29).  So while the
     * owner is hidden the window forms its own group, and it joins the owner's group when
     * the owner is shown (refresh_owned_group_hints): the changed WM_HINTS group makes KWin
     * regroup the window behind its owner, and the owner order holds from then on. */
    if (owner_win && owner && (ex_style & WS_EX_APPWINDOW))
    {
        if (NtUserGetWindowLongW( owner, GWL_STYLE ) & WS_VISIBLE) group_leader = owner_win;
        owner_win = root_window;
    }

    if (owner_win)
    {
        XSetTransientForHint( data->display, data->whole_window, owner_win );
        if (!owner_from_heuristic && owner_win != root_window) group_leader = owner_win;
        TRACE( "window %p/%lx, requesting WM_TRANSIENT_FOR %lx (owner %p, group %lx)\n", data->hwnd, data->whole_window,
               owner_win, owner, group_leader );
    }
    else if (data->whole_window && !data->zorder_transient_for)
    {
        /* The window has no owner, or lost the one it had (wine-dev issue 589). The
         * relation update_zorder_transient() gives an ownerless tool window stays.
         * set_wm_hints() also runs for a window without an X window (SetWindowIcons
         * after SetParent): Xlib exits the process on the BadWindow a delete on
         * window 0 returns, so only touch an existing window. */
        XDeleteProperty( data->display, data->whole_window, XA_WM_TRANSIENT_FOR );
    }

    /* Only use dialog type for owned popups. Metacity allows making fullscreen
     * only normal windows, and doesn't handle correctly TRANSIENT_FOR hint for
     * dialogs owned by fullscreen windows.
     */
    if (((style & WS_POPUP) || (ex_style & WS_EX_DLGMODALFRAME)) && owner)
        window_set_net_wm_window_type( data, XATOM__NET_WM_WINDOW_TYPE_DIALOG );
    else if ((style & WS_POPUP) && (ex_style & WS_EX_TOOLWINDOW) && !owner
            && !(style & WS_CAPTION))
    {
        /* The WS_CAPTION guard above keeps decorated app windows out of this
         * branch: FL Studio's ownerless WS_POPUP|WS_EX_TOOLWINDOW main container
         * (style 0x94ca0000) was wrongly tagged UTILITY here, which KDE treats as
         * an activation-coupled tool window and minimizes on every _NET_ACTIVE_-
         * WINDOW change → _NET_WM_STATE_HIDDEN → taskbar click no longer raises it
         * (issue 50).  Vanilla has no UTILITY branch and leaves it NORMAL; with
         * the guard such windows now fall through to NORMAL below, matching vanilla.
         * Only borderless popup menus (no WS_CAPTION) reach the UTILITY/DROPDOWN
         * logic this branch was written for.
         *
         * DComp dropdown popups (carry the popup-parent property from the dxgi
         * popup stack): use DROPDOWN_MENU so the WM treats them as transient,
         * non-activatable menus. UTILITY is an activatable window, which made KDE
         * pull each popup into the focus/stacking rotation → _NET_ACTIVE_WINDOW
         * conflicts → front/back restack loop (the dropdown "blink"). DROPDOWN_MENU
         * stays managed (no override_redirect → embedded-safe) but is excluded
         * from focus rotation.
         *
         * Third discriminator (embedded, per-process): THIS process hosts a DComp
         * plugin GUI (dxgi published __wine_dcomp_active_<pid> on the desktop).
         * In the embedded case (plugin in a Windows host under Wine) the in-plugin
         * popups anchor to the host window, not to a DComp swapchain — so neither
         * the popup-parent property nor anchor_is_dcomp fires, and they stayed
         * UTILITY → the same focus war among themselves (Trinity IFX list
         * flicker). This flag catches them: the in-plugin popups live in the same
         * process as the plugin GUI. Originally the name was session-wide
         * ("deliberately broad") and mis-typed borderless tool popups of unrelated
         * non-DComp processes as DROPDOWN_MENU while any DComp GUI was open
         * elsewhere — issue 74, repro scripts/repro-74-mixed-popup.sh. */
        if (get_marker_prop( data->hwnd, dcomp_popup_parent_prop ) || anchor_is_dcomp
                || get_marker_prop( NtUserGetDesktopWindow(), dcomp_active_prop() ))
            window_set_net_wm_window_type( data, XATOM__NET_WM_WINDOW_TYPE_DROPDOWN_MENU );
        else
            /* Issue 84: ownerless TOOLWINDOW popups of non-DComp apps (KM88
             * Editor, other pure-D2D/JUCE standalone editors) use NORMAL, not
             * UTILITY.  After the issue 82 fix these windows carry no
             * WM_TRANSIENT_FOR, so a UTILITY type gives KWin no stacking anchor
             * and the WM holds the window above normal windows → popups stay
             * topmost over unrelated focused windows.  Vanilla upstream has no
             * UTILITY branch here and leaves them NORMAL (no symptom).  Verified
             * xprop custom-vs-vanilla on KM88: across all ownerless TOOLWINDOW
             * children only _NET_WM_WINDOW_TYPE differs (UTILITY vs NORMAL);
             * transient_for, window_group and _NET_WM_STATE are identical.
             * DComp apps (Trinity standalone via anchor_is_dcomp, embedded IFX
             * popups via the desktop dcomp_active flag) still take DROPDOWN_MENU
             * above, so issue 2 / popup-flicker coverage is unchanged. */
            window_set_net_wm_window_type( data, XATOM__NET_WM_WINDOW_TYPE_NORMAL );
    }
    else
        window_set_net_wm_window_type( data, XATOM__NET_WM_WINDOW_TYPE_NORMAL );

    if ((wm_hints = XAllocWMHints()))
    {
        wm_hints->flags = InputHint | StateHint | WindowGroupHint;
        wm_hints->input = !use_take_focus && !(style & WS_DISABLED);
        wm_hints->initial_state = (style & WS_MINIMIZE) ? IconicState : NormalState;
        wm_hints->window_group = group_leader;
        if (data->icon_pixmap)
        {
            wm_hints->icon_pixmap = data->icon_pixmap;
            wm_hints->icon_mask = data->icon_mask;
            wm_hints->flags |= IconPixmapHint | IconMaskHint;
        }
        window_set_wm_hints( data, wm_hints );
        XFree( wm_hints );
    }

    window_set_net_wm_icon( data, data->icon_bits, data->icon_size );
}


/***********************************************************************
 *              set_initial_wm_hints
 *
 * Set the window manager hints that don't change over the lifetime of a window.
 */
static void set_initial_wm_hints( Display *display, Window window )
{
    long i;
    Atom protocols[3];
    Atom dndVersion = WINE_XDND_VERSION;
    XClassHint *class_hints;

    /* wm protocols */
    i = 0;
    protocols[i++] = x11drv_atom(WM_DELETE_WINDOW);
    protocols[i++] = x11drv_atom(_NET_WM_PING);
    if (use_take_focus) protocols[i++] = x11drv_atom(WM_TAKE_FOCUS);
    XChangeProperty( display, window, x11drv_atom(WM_PROTOCOLS),
                     XA_ATOM, 32, PropModeReplace, (unsigned char *)protocols, i );

    /* class hints */
    if ((class_hints = XAllocClassHint()))
    {
        class_hints->res_name = process_name;
        class_hints->res_class = process_name;
        XSetClassHint( display, window, class_hints );
        XFree( class_hints );
    }

    /* set the WM_CLIENT_MACHINE and WM_LOCALE_NAME properties */
    XSetWMProperties(display, window, NULL, NULL, NULL, 0, NULL, NULL, NULL);
    /* set the pid. together, these properties are needed so the window manager can kill us if we freeze */
    i = getpid();
    XChangeProperty(display, window, x11drv_atom(_NET_WM_PID),
                    XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&i, 1);

    XChangeProperty( display, window, x11drv_atom(XdndAware),
                     XA_ATOM, 32, PropModeReplace, (unsigned char*)&dndVersion, 1 );
}


/***********************************************************************
 *              make_owner_managed
 *
 * If the window is managed, make sure its owner window is too.
 */
static void make_owner_managed( HWND hwnd )
{
    static const UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE | SWP_NOREDRAW |
                              SWP_DEFERERASE | SWP_NOSENDCHANGING | SWP_STATECHANGED;
    HWND owner;

    if (!(owner = NtUserGetWindowRelative( hwnd, GW_OWNER ))) return;
    if (is_managed( owner )) return;

    NtUserSetWindowPos( owner, 0, 0, 0, 0, 0, flags );
}


/***********************************************************************
 *              set_wm_hints
 *
 * Set all the window manager hints for a window.
 */
static void set_wm_hints( struct x11drv_win_data *data )
{
    DWORD style, ex_style;

    if (data->hwnd == NtUserGetDesktopWindow())
    {
        /* force some styles for the desktop to get the correct decorations */
        style = WS_POPUP | WS_VISIBLE | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        ex_style = WS_EX_APPWINDOW;
    }
    else
    {
        style = NtUserGetWindowLongW( data->hwnd, GWL_STYLE );
        ex_style = NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE );
    }

    set_size_hints( data, style );
    set_mwm_hints( data, style, ex_style );
    set_style_hints( data, style, ex_style );
}


/***********************************************************************
 *              refresh_owned_group_hints
 *
 * The owner of windows this thread has mapped was shown or hidden.
 *
 * Group-transient WS_EX_APPWINDOW windows: rebuild their WM_HINTS, so that they join
 * the owner's window group behind it (or leave it while the owner is hidden), see
 * set_style_hints().
 *
 * Other owned windows are transient for the owner. KWin does not take that relation
 * up again when the owner is mapped again, also not when WM_TRANSIENT_FOR is written
 * again with the value it had, and then raises an activated owner above the windows
 * it owns (wine-dev issue 588). It does when the property was removed in between, so
 * remove it while the owner is hidden and set it again when the owner is shown.
 *
 * Bottom-up in the win32 Z-order, so that the join order keeps the sibling order the
 * window manager derives from it.
 */
static void refresh_owned_group_hints( HWND owner )
{
    HWND hwnd = NtUserGetWindowRelative( NtUserGetDesktopWindow(), GW_CHILD );
    BOOL owner_visible = (NtUserGetWindowLongW( owner, GWL_STYLE ) & WS_VISIBLE) != 0;

    if (hwnd) hwnd = NtUserGetWindowRelative( hwnd, GW_HWNDLAST );
    for (; hwnd; hwnd = NtUserGetWindowRelative( hwnd, GW_HWNDPREV ))
    {
        struct x11drv_win_data *data;
        BOOL appwindow;

        if (NtUserGetWindowRelative( hwnd, GW_OWNER ) != owner) continue;
        appwindow = (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_APPWINDOW) != 0;
        if (!(NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_VISIBLE)) continue;
        if (NtUserGetWindowThread( hwnd, NULL ) != GetCurrentThreadId()) continue; /* the hints go through the thread's display */
        if (!(data = get_win_data( hwnd ))) continue;
        if (data->whole_window && data->managed && !data->embedded && data->desired_state.wm_state != WithdrawnState)
        {
            if (appwindow || owner_visible)
            {
                TRACE( "owner %p shown or hidden, rebuilding the hints of owned window %p/%lx\n", owner, hwnd, data->whole_window );
                set_wm_hints( data );
            }
            else
            {
                TRACE( "owner %p hidden, dropping WM_TRANSIENT_FOR of owned window %p/%lx\n", owner, hwnd, data->whole_window );
                XDeleteProperty( data->display, data->whole_window, XA_WM_TRANSIENT_FOR );
            }
        }
        release_win_data( data );
    }
}


/***********************************************************************
 *     init_clip_window
 */
Window init_clip_window(void)
{
    struct x11drv_thread_data *data = x11drv_init_thread_data();
    Window clip_window = (Window)NtUserGetProp( NtUserGetDesktopWindow(), clip_window_prop );

    /* Follow the property instead of caching its first value for good: the
     * desktop window that carries it can be torn down and replaced -- switching
     * desktops in virtual desktop mode does exactly that -- and keeping the old
     * id would leave us grabbing and unmapping a window the server has already
     * destroyed, which is a fatal BadWindow. */
    if (clip_window && clip_window != data->clip_window)
    {
        data->clip_window = clip_window;
        XSelectInput( data->display, clip_window, StructureNotifyMask );
    }
    return data->clip_window;
}


/***********************************************************************
 *     window_set_user_time
 */
void window_set_user_time( struct x11drv_win_data *data, Time time, BOOL init )
{
    if (init && data->managed) NtUserSetProp( data->hwnd, focus_time_prop, (HANDLE)time );
    else if (!init && !time) time = 1; /* time == 0 has reserved semantics */

    if (init && !data->user_time == !time) return;
    if (!init && data->user_time == time) return;
    data->user_time = time;

    /* A window can legitimately have no X window of its own, the desktop window
     * in virtual desktop mode among them.  Setting a property on window 0 is a
     * BadWindow that none of the ignore_error() cases covers, so it reaches the
     * default handler and takes the whole process down -- a click on the desktop
     * background was enough to end the session. */
    if (!data->whole_window) return;

    TRACE( "window %p/%lx, requesting _NET_WM_USER_TIME %ld serial %lu\n", data->hwnd, data->whole_window,
           data->user_time, NextRequest( data->display ) );
    if (init && time) XDeleteProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_USER_TIME) );
    else XChangeProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_USER_TIME), XA_CARDINAL,
                          32, PropModeReplace, (unsigned char *)&time, 1 );
}

static void window_set_net_wm_fullscreen_monitors( struct x11drv_win_data *data, const struct monitor_indices *new_monitors )
{
    const struct monitor_indices *old_monitors = &data->pending_state.monitors;
    data->desired_state.monitors = *new_monitors;

    if (!(data->pending_state.net_wm_state & (1 << NET_WM_STATE_FULLSCREEN)) || is_virtual_desktop()) return; /* window isn't fullscreen, delay updating */
    if (data->state_locks) return; /* win32 state is being updated, delay the change */
    if (!data->whole_window || !data->managed || data->embedded) return; /* no window or not managed, nothing to update */
    if (!memcmp( old_monitors, new_monitors, sizeof(*new_monitors) )) return; /* states are the same, nothing to update */

    if (data->pending_state.wm_state == IconicState) return; /* window is iconic and may be mapped or not, don't update its state now */
    if (data->pending_state.wm_state == WithdrawnState)
    {
        memcpy( &data->pending_state.monitors, new_monitors, sizeof(*new_monitors) );
        TRACE( "window %p/%lx, requesting _NET_WM_FULLSCREEN_MONITORS %s serial %lu\n", data->hwnd, data->whole_window,
               debugstr_monitor_indices( new_monitors ), NextRequest( data->display ) );
        XChangeProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_FULLSCREEN_MONITORS),
                         XA_CARDINAL, 32, PropModeReplace, (unsigned char *)new_monitors->indices, 4 );
    }
    else
    {
        XEvent xev;

        xev.xclient.type = ClientMessage;
        xev.xclient.window = data->whole_window;
        xev.xclient.message_type = x11drv_atom(_NET_WM_FULLSCREEN_MONITORS);
        xev.xclient.serial = 0;
        xev.xclient.display = data->display;
        xev.xclient.send_event = True;
        xev.xclient.format = 32;
        xev.xclient.data.l[4] = 1;
        memcpy( xev.xclient.data.l, new_monitors->indices, sizeof(new_monitors->indices) );

        memcpy( &data->pending_state.monitors, new_monitors, sizeof(*new_monitors) );
        TRACE( "window %p/%lx, requesting _NET_WM_FULLSCREEN_MONITORS %s serial %lu\n", data->hwnd, data->whole_window,
               debugstr_monitor_indices( new_monitors ), NextRequest( data->display ) );
        XSendEvent( data->display, DefaultRootWindow( data->display ), False,
                    SubstructureRedirectMask | SubstructureNotifyMask, &xev );
    }

    /* assume it changes immediately, we don't track the property for now */
    memcpy( &data->current_state.monitors, new_monitors, sizeof(*new_monitors) );
}

/* Update _NET_WM_FULLSCREEN_MONITORS when _NET_WM_STATE_FULLSCREEN is set to support fullscreen
 * windows spanning multiple monitors */
static void update_net_wm_fullscreen_monitors( struct x11drv_win_data *data )
{
    struct monitor_indices monitors = {0};

    /* If the current display device handler cannot detect dynamic device changes, do not use
     * _NET_WM_FULLSCREEN_MONITORS because xinerama_get_fullscreen_monitors() may report wrong
     * indices because of stale xinerama monitor information */
    if (!X11DRV_DisplayDevices_SupportEventHandlers()) return;
    if (!xinerama_get_fullscreen_monitors( &data->rects.visible, &monitors.generation, monitors.indices )) return;
    window_set_net_wm_fullscreen_monitors( data, &monitors );
}

static void window_set_net_wm_state( struct x11drv_win_data *data, UINT new_state )
{
    UINT i, count, old_state = data->pending_state.net_wm_state;

    new_state &= x11drv_init_thread_data()->net_wm_state_mask;
    data->desired_state.net_wm_state = new_state;
    if (data->state_locks) return; /* win32 state is being updated, delay the change */
    if (!data->whole_window || !data->managed || data->embedded) return; /* no window or not managed, nothing to update */
    if (data->wm_state_serial) return; /* another WM_STATE update is pending, wait for it to complete */
    /* we ignore and override previous _NET_WM_STATE update requests */
    if (old_state == new_state) return; /* states are the same, nothing to update */

    /* win32u is applying a state change of the window manager (X11DRV_GetWindowStateUpdates) and
     * the application may place the window several times on the way: Electron answers SC_RESTORE
     * with a SetWindowPlacement to its own normal bounds before the rect of the window manager
     * is applied.  A request made from such an intermediate rect (fullscreen, if it covers the
     * monitor) reaches the window manager after the fact and is carried out against the final
     * state.  Only the result is requested, once the thread processes events again. */
    if (x11drv_thread_data()->wm_state_update_hwnd == data->hwnd)
    {
        TRACE( "window %p/%lx is applying a window manager state change, delaying request\n", data->hwnd, data->whole_window );
        return;
    }

    if (window_needs_net_wm_state_change_delay( data ))
    {
        TRACE( "window %p/%lx is updating config/_MOTIF_WM_HINTS, delaying request\n", data->hwnd, data->whole_window );
        return;
    }

    if (data->pending_state.wm_state == IconicState) return; /* window is iconic and may be mapped or not, don't update its state now */
    if (data->pending_state.wm_state == WithdrawnState)  /* set the _NET_WM_STATE atom directly */
    {
        Atom atoms[NB_NET_WM_STATES + 1];

        for (i = count = 0; i < NB_NET_WM_STATES; i++)
        {
            if (!(new_state & (1 << i))) continue;
            atoms[count++] = X11DRV_Atoms[net_wm_state_atoms[i] - FIRST_XATOM];
            if (net_wm_state_atoms[i] == XATOM__NET_WM_STATE_MAXIMIZED_VERT)
                atoms[count++] = x11drv_atom(_NET_WM_STATE_MAXIMIZED_HORZ);
        }

        data->pending_state.net_wm_state = new_state;
        data->wm_frame_changed = TRUE;
        data->net_wm_state_serial = NextRequest( data->display );
        TRACE( "window %p/%lx, requesting _NET_WM_STATE %#x serial %lu\n", data->hwnd, data->whole_window,
               data->pending_state.net_wm_state, data->net_wm_state_serial );
        XChangeProperty( data->display, data->whole_window, x11drv_atom(_NET_WM_STATE), XA_ATOM,
                         32, PropModeReplace, (unsigned char *)atoms, count );
    }
    else  /* ask the window manager to do it for us */
    {
        XEvent xev;

        xev.xclient.type = ClientMessage;
        xev.xclient.window = data->whole_window;
        xev.xclient.message_type = x11drv_atom(_NET_WM_STATE);
        xev.xclient.serial = 0;
        xev.xclient.display = data->display;
        xev.xclient.send_event = True;
        xev.xclient.format = 32;
        xev.xclient.data.l[3] = 1;
        xev.xclient.data.l[4] = 0;

        for (i = 0; i < NB_NET_WM_STATES; i++)
        {
            if (data->net_wm_state_serial) break; /* another _NET_WM_STATE update is pending, wait for it to complete */
            if (!((old_state ^ new_state) & (1 << i))) continue;

            xev.xclient.data.l[0] = (new_state & (1 << i)) ? _NET_WM_STATE_ADD : _NET_WM_STATE_REMOVE;
            xev.xclient.data.l[1] = X11DRV_Atoms[net_wm_state_atoms[i] - FIRST_XATOM];
            xev.xclient.data.l[2] = ((net_wm_state_atoms[i] == XATOM__NET_WM_STATE_MAXIMIZED_VERT) ?
                                     x11drv_atom(_NET_WM_STATE_MAXIMIZED_HORZ) : 0);

            data->pending_state.net_wm_state ^= (1 << i);
            data->wm_frame_changed = TRUE;
            if (i == NET_WM_STATE_MAXIMIZED) data->unmaximize_retry = !(new_state & (1 << i));
            data->net_wm_state_serial = NextRequest( data->display );
            TRACE( "window %p/%lx, requesting _NET_WM_STATE %#x serial %lu\n", data->hwnd, data->whole_window,
                   data->pending_state.net_wm_state, data->net_wm_state_serial );
            XSendEvent( data->display, DefaultRootWindow( data->display ), False,
                        SubstructureRedirectMask | SubstructureNotifyMask, &xev );
        }
    }
}

void window_clear_padding( struct x11drv_win_data *data )
{
    RECT rect, visible;

    visible = data->rects.visible;
    OffsetRect( &visible, -data->rects.visible.left, -data->rects.visible.top );

    rect = data->rects.window;
    OffsetRect( &rect, -data->rects.visible.left, -data->rects.visible.top );
    intersect_rect( &rect, &rect, &visible );

    if (rect.left > 0 || rect.top > 0 || rect.right < visible.right || rect.bottom < visible.bottom)
    {
        UINT width = visible.right - rect.right, height = visible.bottom - rect.bottom;
        GC gc;

        TRACE( "Clearing window %p/%lx padding visible %s, rect %s.\n", data->hwnd, data->whole_window,
               wine_dbgstr_rect( &visible ), wine_dbgstr_rect( &rect ) );

        gc = XCreateGC( data->display, data->whole_window, 0, NULL );
        XSetSubwindowMode( data->display, gc, IncludeInferiors );
        if (visible.right && rect.top) XFillRectangle( data->display, data->whole_window, gc, 0, 0, visible.right, rect.top );
        if (rect.left && visible.bottom) XFillRectangle( data->display, data->whole_window, gc, 0, 0, rect.left, visible.bottom );
        if (width && visible.bottom) XFillRectangle( data->display, data->whole_window, gc, rect.right, 0, width, visible.bottom );
        if (height && visible.right) XFillRectangle( data->display, data->whole_window, gc, 0, rect.bottom, visible.right, height );
        XFreeGC( data->display, gc );
    }
}

/* Win32 coordinates cannot express every position when the DPI of a window is scaled.  When win32u applies
 * the geometry the window manager chose, the visible rect comes back rounded.  Nothing has asked for another
 * place then, and requesting the rounded one starts an exchange that never ends with a window manager that
 * insists on its geometry, as KWin does for a maximized window. */
static BOOL is_rounded_wm_rect( struct x11drv_win_data *data, const RECT *rect )
{
    const RECT *wm_rect = &data->wm_rect;

    if (!data->wm_rect_error || !EqualRect( wm_rect, &data->pending_state.rect )) return FALSE;
    if (IsRectEmpty( &data->wm_rect_win32 ) &&
        abs( rect->left - wm_rect->left ) <= data->wm_rect_error && abs( rect->top - wm_rect->top ) <= data->wm_rect_error &&
        abs( rect->right - wm_rect->right ) <= data->wm_rect_error && abs( rect->bottom - wm_rect->bottom ) <= data->wm_rect_error)
        data->wm_rect_win32 = *rect;
    return !IsRectEmpty( rect ) && EqualRect( rect, &data->wm_rect_win32 );
}

static void window_set_config( struct x11drv_win_data *data, RECT rect, BOOL above )
{
    const RECT *old_rect = &data->pending_state.rect;
    BOOL old_above = data->pending_state.above;
    XWindowChanges changes;
    RECT *new_rect = &rect;
    UINT mask = 0;

    if (data->managed && is_rounded_wm_rect( data, &rect ))
    {
        TRACE( "window %p/%lx, %s is the rounded config %s of the window manager\n", data->hwnd, data->whole_window,
               wine_dbgstr_rect(&rect), wine_dbgstr_rect(old_rect) );
        rect = *old_rect;
    }

    /* only the size is allowed to change for the desktop window or systray docked windows */
    if (data->whole_window == root_window || data->embedded)
    {
        OffsetRect( new_rect, old_rect->left - new_rect->left, old_rect->top - new_rect->top );
    }

    data->desired_state.rect = *new_rect;
    data->desired_state.above = above;
    if (data->state_locks) return; /* win32 state is being updated, delay the change */
    if (!data->whole_window) return; /* no window, nothing to update */
    if (EqualRect( old_rect, new_rect ) && (old_above || !above || data->managed)) return; /* rects are the same, no need to be raised, nothing to update */
    if (window_needs_config_change_delay( data ))
    {
        TRACE( "window %p/%lx is updating _NET_WM_STATE/_MOTIF_WM_HINTS, delaying request\n", data->hwnd, data->whole_window );
        return;
    }

    if (old_rect->right - old_rect->left != new_rect->right - new_rect->left ||
        old_rect->bottom - old_rect->top != new_rect->bottom - new_rect->top)
    {
        changes.width = new_rect->right - new_rect->left;
        changes.height = new_rect->bottom - new_rect->top;
        /* if window rect is empty force size to 1x1 */
        if (changes.width <= 0 || changes.height <= 0) changes.width = changes.height = 1;
        if (changes.width > 65535) changes.width = 65535;
        if (changes.height > 65535) changes.height = 65535;
        mask |= CWWidth | CWHeight;
    }
    else
    {
        new_rect->right = new_rect->left + old_rect->right - old_rect->left;
        new_rect->bottom = new_rect->top + old_rect->bottom - old_rect->top;
    }

    if (old_rect->left != new_rect->left || old_rect->top != new_rect->top)
    {
        POINT pt = virtual_screen_to_root( new_rect->left, new_rect->top );
        changes.x = pt.x;
        changes.y = pt.y;
        mask |= CWX | CWY;
    }
    else
    {
        OffsetRect( new_rect, old_rect->left - new_rect->left, old_rect->top - new_rect->top );
    }

    if (above)
    {
        changes.stack_mode = Above;
        mask |= CWStackMode;
    }

    data->pending_state.rect = *new_rect;
    data->pending_state.above = above;
    data->configure_serial = NextRequest( data->display );
    data->configure_retry = data->wm_frame_changed;
    data->wm_frame_changed = FALSE;
    data->unmaximize_retry = FALSE;
    TRACE( "window %p/%lx, requesting config %s mask %#x above %u, serial %lu\n", data->hwnd, data->whole_window,
           wine_dbgstr_rect(new_rect), mask, above, data->configure_serial );
    XReconfigureWMWindow( data->display, data->whole_window, data->vis.screen, mask, &changes );

    if (mask & (CWWidth | CWHeight)) window_clear_padding( data );
}

/***********************************************************************
 *     update_net_wm_states
 */
static void update_net_wm_states( struct x11drv_win_data *data )
{
    static const UINT fullscreen_mask = (1 << NET_WM_STATE_MAXIMIZED) | (1 << NET_WM_STATE_FULLSCREEN);
    UINT style, ex_style, new_state = 0;

    if (data->embedded) return;
    if (data->whole_window == root_window)
    {
        if (is_virtual_desktop()) window_set_net_wm_state( data, is_desktop_fullscreen() ? (1 << NET_WM_STATE_FULLSCREEN) : 0 );
        return;
    }

    style = NtUserGetWindowLongW( data->hwnd, GWL_STYLE );
    if (style & WS_MINIMIZE) new_state |= data->desired_state.net_wm_state & fullscreen_mask;
    if (data->is_fullscreen)
    {
        if ((style & WS_MAXIMIZE) && (style & WS_CAPTION) == WS_CAPTION)
            new_state |= (1 << NET_WM_STATE_MAXIMIZED);
        else if (!(style & WS_MINIMIZE))
            new_state |= (1 << NET_WM_STATE_FULLSCREEN);
    }
    else if (style & WS_MAXIMIZE)
        new_state |= (1 << NET_WM_STATE_MAXIMIZED);

    /* A fullscreen state the window manager set on its own (KWin's fullscreen action on a
     * maximized window) has no win32 counterpart: the window stays maximized with its caption,
     * and the request above would ask for MAXIMIZED alone as soon as the fullscreen config is
     * applied, taking the window out of fullscreen again. Keep it while the window is maximized. */
    if (data->wm_fullscreen && (style & (WS_MAXIMIZE | WS_MINIMIZE)) == WS_MAXIMIZE && (style & WS_CAPTION) == WS_CAPTION)
        new_state |= (1 << NET_WM_STATE_FULLSCREEN);

    ex_style = NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE );
    if (ex_style & WS_EX_TOPMOST)
        new_state |= (1 << NET_WM_STATE_ABOVE);
    if (!data->add_taskbar)
    {
        if (data->skip_taskbar || (ex_style & WS_EX_NOACTIVATE)
            || (ex_style & WS_EX_TOOLWINDOW && !(ex_style & WS_EX_APPWINDOW)))
            new_state |= (1 << NET_WM_STATE_SKIP_TASKBAR) | (1 << NET_WM_STATE_SKIP_PAGER) | (1 << KDE_NET_WM_STATE_SKIP_SWITCHER);
        else if (!(ex_style & WS_EX_APPWINDOW) && NtUserGetWindowRelative( data->hwnd, GW_OWNER ))
            new_state |= (1 << NET_WM_STATE_SKIP_TASKBAR);
    }

    window_set_net_wm_state( data, new_state );
    update_net_wm_fullscreen_monitors( data );
}

/***********************************************************************
 *     read_net_wm_states
 */
UINT get_window_net_wm_state( Display *display, Window window, BOOL *hidden )
{
    Atom type, *state;
    int format;
    unsigned long i, j, count, remaining;
    UINT new_state = 0;
    BOOL maximized_horz = FALSE;

    /* _NET_WM_STATE_HIDDEN is the window manager's own state, never requested: reported apart from the rest */
    *hidden = FALSE;

    if (!XGetWindowProperty( display, window, x11drv_atom(_NET_WM_STATE), 0,
                             65536/sizeof(CARD32), False, XA_ATOM, &type, &format, &count,
                             &remaining, (unsigned char **)&state ))
    {
        if (type == XA_ATOM && format == 32)
        {
            for (i = 0; i < count; i++)
            {
                if (state[i] == x11drv_atom(_NET_WM_STATE_MAXIMIZED_HORZ))
                    maximized_horz = TRUE;
                if (state[i] == x11drv_atom(_NET_WM_STATE_HIDDEN))
                    *hidden = TRUE;
                for (j=0; j < NB_NET_WM_STATES; j++)
                {
                    if (state[i] == X11DRV_Atoms[net_wm_state_atoms[j] - FIRST_XATOM])
                    {
                        new_state |= 1 << j;
                    }
                }
            }
        }
        XFree( state );
    }

    if (!maximized_horz)
        new_state &= ~(1 << NET_WM_STATE_MAXIMIZED);

    return new_state;
}


/***********************************************************************
 *     set_xembed_flags
 */
static void set_xembed_flags( struct x11drv_win_data *data, unsigned long flags )
{
    unsigned long info[2];

    info[0] = 0; /* protocol version */
    info[1] = flags;
    XChangeProperty( data->display, data->whole_window, x11drv_atom(_XEMBED_INFO),
                     x11drv_atom(_XEMBED_INFO), 32, PropModeReplace, (unsigned char*)info, 2 );
}

static HWND get_visible_predecessor( HWND hwnd );
static void window_restack_below( struct x11drv_win_data *data, Window sibling );
static void raise_predecessors( struct x11drv_win_data *data );

/* whether set_style_hints() makes hwnd a group transient (WM_TRANSIENT_FOR = root) instead of transient for its owner */
static BOOL is_owned_appwindow( HWND hwnd )
{
    if (!NtUserGetWindowRelative( hwnd, GW_OWNER )) return FALSE;
    return (NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_APPWINDOW) != 0;
}

/* The window manager keeps the window in IconicState for a reason of its own, not because it was
 * minimized.  mutter hides a decorated X11 window, with IconicState, until its frames client
 * (mutter-x11-frames) has drawn the frame; while that client is slow, as when it has just been
 * started, the state reaches us before the window is shown.  It does the same for a window on another
 * workspace.  It sets _NET_WM_STATE_HIDDEN only for a window that is minimized (or whose ancestor is, or
 * in "show desktop"), as EWMH describes the state, and so does KWin for a minimized window.  Only a
 * window manager that supports _NET_WM_STATE_HIDDEN can tell the two apart. */
static BOOL window_is_iconic_not_minimized( struct x11drv_win_data *data )
{
    return data->current_state.wm_state == IconicState && data->wm_iconic && !data->wm_hidden &&
           is_net_supported( x11drv_atom(_NET_WM_STATE_HIDDEN) );
}

/* A full-screen window is activated when it is mapped even if it was shown without activation, for games
 * that rely on it.  Not so a popup of the application in the foreground, such as a menu drawn in a window
 * of the size of the screen: on Windows the main window keeps the activation when the popup is shown with
 * SW_SHOWNOACTIVATE (issue 752).  Such a popup has an owner or is a tool window; the full-screen window of
 * a game is neither. */
static BOOL is_noactivate_popup( HWND hwnd, HWND foreground )
{
    DWORD pid = 0, fg_pid = 0;

    if ((NtUserGetWindowLongW( hwnd, GWL_STYLE ) & (WS_POPUP | WS_CHILD)) != WS_POPUP) return FALSE;
    if (!NtUserGetWindowRelative( hwnd, GW_OWNER ) &&
        !(NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return FALSE;
    if (!foreground) return FALSE;
    NtUserGetWindowThread( hwnd, &pid );
    NtUserGetWindowThread( foreground, &fg_pid );
    return pid && pid == fg_pid;
}

static void window_set_wm_state( struct x11drv_win_data *data, UINT new_state, BOOL activate )
{
    UINT old_state = data->pending_state.wm_state;
    HWND foreground = NtUserGetForegroundWindow();

    data->desired_state.wm_state = new_state;
    data->desired_state.activate = activate;
    if (data->state_locks) return; /* win32 state is being updated, delay the change */
    if (!data->whole_window) return; /* no window, nothing to update */
    if (data->wm_state_serial && !data->current_state.wm_state != !data->pending_state.wm_state)
        return; /* another map/unmap WM_STATE update is pending, wait for it to complete */
    if (old_state == new_state) return; /* states are the same, nothing to update */

    /* The window manager shows such a window by itself.  A remap would make mutter manage the window
     * anew and wait for a new frame; the Win32 side was never minimized, there is nothing to restore. */
    if (data->managed && MAKELONG(old_state, new_state) == MAKELONG(IconicState, NormalState) &&
        window_is_iconic_not_minimized( data ))
    {
        TRACE( "window %p/%lx is kept iconic by the window manager, not minimized, waiting for it\n",
               data->hwnd, data->whole_window );
        return;
    }

    /* When transitioning a window from IconicState to NormalState and the window is managed, go
     * through WithdrawnState. This is needed because Mutter doesn't unmap windows when making
     * windows iconic/minimized as Mutter needs to support live preview for minimized windows. So on
     * Mutter, a window can be both iconic and mapped. If the window is mapped, then XMapWindow()
     * will have no effect according to the  XMapWindow() documentation. Thus we have to transition
     * to WithdrawnState first, then to NormalState */
    if (data->managed && MAKELONG(old_state, new_state) == MAKELONG(IconicState, NormalState))
    {
        /* Previous IconicState request is still pending, wait for it to complete so that there is no
         * unexpected IconicState WM_STATE notify that will override the NormalState soon to be queued */
        if (data->wm_state_serial) return;

        WARN( "window %p/%lx is iconic, remapping to workaround Mutter issues.\n", data->hwnd, data->whole_window );
        window_set_wm_state( data, WithdrawnState, FALSE );
        window_set_wm_state( data, NormalState, activate );
        return;
    }

    switch (MAKELONG(old_state, new_state))
    {
    case MAKELONG(WithdrawnState, IconicState):
    case MAKELONG(WithdrawnState, NormalState):
        remove_startup_notification( data );
        set_wm_hints( data );
        update_net_wm_states( data );
        sync_window_style( data );
        update_net_wm_fullscreen_monitors( data );
        break;
    case MAKELONG(IconicState, NormalState):
    case MAKELONG(NormalState, IconicState):
        set_wm_hints( data );
        break;
    }

    if (new_state == NormalState)
    {
        /* try forcing activation if the window is supposed to be foreground or if it is fullscreen */
        BOOL allow_focus;
        if (data->hwnd == foreground || (data->is_fullscreen && !is_noactivate_popup( data->hwnd, foreground )))
            activate = TRUE;
        allow_focus = activate;
        /* A window that is not the foreground window is mapped with _NET_WM_USER_TIME 0,
         * the freedesktop hint not to focus it on map.  The TApplication window of a Delphi
         * application is an ownerless WS_CAPTION window of size 0x0 at the centre of the
         * screen, mapped while the main form of the same process holds the foreground.  With
         * the hint on it KWin left FL Studio's main form behind the window that had the
         * focus before the start (issue 52).  Leave out the hint for such a window only: it
         * has no area, so the window manager cannot take the focus away from anything with
         * it.  'activate' stays unset; a Win32 activation of the TApplication window fights
         * the main form and hangs the application.  A window with an area keeps the hint as
         * in upstream: a second top-level window shown with SW_SHOWNOACTIVATE became the
         * foreground window under kwin_x11 without it (issue 773), and so did a tooltip
         * created without WS_POPUP (issue 744). */
        if (!allow_focus && foreground && data->managed && !data->embedded
                 && IsRectEmpty( &data->rects.window )
                 && (NtUserGetWindowLongW( data->hwnd, GWL_STYLE ) & WS_CAPTION) == WS_CAPTION
                 && !NtUserGetWindowRelative( data->hwnd, GW_OWNER ))
        {
            DWORD pid = 0, fg_pid = 0;
            NtUserGetWindowThread( data->hwnd, &pid );
            NtUserGetWindowThread( foreground, &fg_pid );
            if (pid && pid == fg_pid) allow_focus = TRUE;
        }
        window_set_user_time( data, allow_focus ? -1 : 0, TRUE );
    }

    data->pending_state.wm_state = new_state;
    data->pending_state.activate = activate;
    if (new_state == NormalState && old_state == WithdrawnState && is_owned_appwindow( data->hwnd ))
    {
        /* the win32 place to restore once the window manager has mapped the window */
        HWND prev = get_visible_predecessor( data->hwnd );
        data->map_predecessor = prev ? X11DRV_get_whole_window( prev ) : 0;
    }
    if (new_state == NormalState)
    {
        /* Windows flashes a taskbar button only when another process keeps the foreground */
        DWORD pid = 0, fg_pid = 0;
        if (foreground)
        {
            NtUserGetWindowThread( data->hwnd, &pid );
            NtUserGetWindowThread( foreground, &fg_pid );
        }
        data->noactivate_map = !activate || (pid && pid == fg_pid);
    }
    data->wm_state_serial = NextRequest( data->display );
    TRACE( "window %p/%lx, requesting WM_STATE %#x -> %#x serial %lu, foreground %p, activate %u\n", data->hwnd, data->whole_window,
           old_state, new_state, data->wm_state_serial, NtUserGetForegroundWindow(), activate );

    switch (MAKELONG(old_state, new_state))
    {
    case MAKELONG(WithdrawnState, IconicState):
    case MAKELONG(WithdrawnState, NormalState):
    case MAKELONG(IconicState, NormalState):
        if (data->embedded) set_xembed_flags( data, XEMBED_MAPPED );
        else XMapWindow( data->display, data->whole_window );
        break;
    case MAKELONG(NormalState, WithdrawnState):
    case MAKELONG(IconicState, WithdrawnState):
        if (data->embedded) set_xembed_flags( data, 0 );
        else if (!data->managed)
        {
            /* Sync gdi_display before unmapping so any pending surface flush
             * (XPutImage on gdi_display) from sibling DComp windows is
             * completed by the X server before it processes the unmap.
             * Without this, the X server may show stale backing-store content
             * for the exposed area beneath the unmapped window, producing a
             * 1-frame flash visible as popup/tooltip close flicker.
             * (Same pattern as destroy_whole_window which does XSync before
             * XDestroyWindow.)
             *
             * Intentionally unconditional for the unmanaged (override-redirect)
             * unmap path rather than gated on a DComp marker: the flush we are
             * waiting on belongs to *sibling* DComp windows, so a per-window
             * gate on the window being unmapped would miss the common case (a
             * plain tooltip/popup closing over a DComp plugin underneath) and
             * reintroduce the flash.  A correct gate would need a global
             * "DComp window mapped" indicator, which winex11 does not track; the
             * cost here is a single local X server round-trip on popup close,
             * which is not perceptible — not worth that machinery + regression
             * risk for a hot-path that is already limited to unmanaged unmaps. */
            XSync( gdi_display, False );
            XUnmapWindow( data->display, data->whole_window );
        }
        else XWithdrawWindow( data->display, data->whole_window, data->vis.screen );
        break;
    case MAKELONG(NormalState, IconicState):
        if (!data->embedded) XIconifyWindow( data->display, data->whole_window, data->vis.screen );
        break;
    }

    /* override redirect windows won't receive WM_STATE property changes */
    if (!data->managed) data->wm_state_serial = 0;
}

static void window_set_managed( struct x11drv_win_data *data, BOOL new_managed )
{
    XSetWindowAttributes attr = {.override_redirect = !new_managed};
    UINT wm_state = data->desired_state.wm_state, activate = data->desired_state.activate;
    BOOL old_managed = data->managed;

    if (!data->whole_window) return; /* no window, nothing to update */
    if (old_managed == new_managed) return; /* states are the same, nothing to update */
    if (!new_managed)
    {
        ERR( "Changing window to unmanaged is not supported\n" );
        return;
    }

    /* Flipping to managed can only go through a WM_STATE unmap/remap round-trip,
     * which yanks a mapped window off the screen and hands it to the window manager
     * mid-use.  An app that pokes its open dropdown with an activating no-op
     * SetWindowPos (NOSIZE|NOMOVE|NOZORDER without NOACTIVATE, a no-op on Windows)
     * thereby turns the popup into a WM-managed dialog under the pointer: it flashes,
     * eats the first click, and grows WM decorations.  The managed decision belongs to
     * map time — a mapped window keeps its mode until it is withdrawn, and the next
     * map re-evaluates it.
     *
     * data->managed deliberately stays FALSE, so a later WindowPosChanged on the same
     * mapped window asks again and is refused again; that is cheaper than the
     * unmap/remap round-trip it replaces.
     *
     * The legitimate flip paths are unaffected: make_window_embedded withdraws
     * explicitly before flipping, and create_desktop_win_data runs on freshly
     * allocated data — only X11DRV_WindowPosChanged reaches this with a mapped window.
     *
     * From shibco/ableton-linux patch 0039, written by shibco. */
    if (data->desired_state.wm_state != WithdrawnState)
    {
        WARN( "window %p/%lx is mapped, refusing to make it managed\n", data->hwnd, data->whole_window );
        return;
    }

    window_set_wm_state( data, WithdrawnState, FALSE ); /* no WM_STATE is pending, requested immediately */

    data->managed = new_managed;
    TRACE( "window %p/%lx, requesting override-redirect %u -> %u serial %lu\n", data->hwnd, data->whole_window,
           !old_managed, !new_managed, NextRequest( data->display ) );
    XChangeWindowAttributes( data->display, data->whole_window, CWOverrideRedirect, &attr );

    window_set_wm_state( data, wm_state, activate ); /* queue another WM_STATE request with the desired state */
}


static UINT window_update_client_state( struct x11drv_win_data *data )
{
    UINT old_style = NtUserGetWindowLongW( data->hwnd, GWL_STYLE ), new_style;

    if (!data->managed) return 0; /* unmanaged windows are managed by the Win32 side */
    if (data->desired_state.wm_state == WithdrawnState) return 0; /* ignore state changes on invisible windows */

    if (data->wm_state_serial) return 0; /* another WM_STATE update is pending, wait for it to complete */
    if (data->net_wm_state_serial) return 0; /* another _NET_WM_STATE update is pending, wait for it to complete */
    if (data->mwm_hints_serial) return 0; /* another MWM_HINT update is pending, wait for it to complete */
    if (data->configure_serial) return 0; /* another config update is pending, wait for it to complete */

    new_style = old_style & ~(WS_VISIBLE | WS_MINIMIZE | WS_MAXIMIZE);
    if (data->current_state.wm_state != WithdrawnState) new_style |= WS_VISIBLE;
    if (data->current_state.wm_state == IconicState) new_style |= WS_MINIMIZE;
    if (data->current_state.net_wm_state & (1 << NET_WM_STATE_MAXIMIZED)) new_style |= WS_MAXIMIZE;

    if ((old_style & WS_MINIMIZE) && !(new_style & WS_MINIMIZE))
    {
        if ((old_style & WS_CAPTION) == WS_CAPTION && (new_style & WS_MAXIMIZE))
        {
            if ((old_style & WS_MAXIMIZEBOX) && !(old_style & WS_DISABLED))
            {
                TRACE( "restoring to max %p/%lx\n", data->hwnd, data->whole_window );
                return SC_MAXIMIZE;
            }
        }
        else if (old_style & (WS_MINIMIZE | WS_MAXIMIZE))
        {
            BOOL activate = (old_style & (WS_MINIMIZE | WS_VISIBLE)) == (WS_MINIMIZE | WS_VISIBLE);
            TRACE( "restoring win %p/%lx\n", data->hwnd, data->whole_window );
            return MAKELONG(SC_RESTORE, activate);
        }
    }
    if (!(old_style & WS_MINIMIZE) && (new_style & WS_MINIMIZE))
    {
        if (window_is_iconic_not_minimized( data ))
        {
            TRACE( "window %p/%lx iconic without _NET_WM_STATE_HIDDEN, not minimized\n", data->hwnd, data->whole_window );
            return 0;
        }
        if ((old_style & WS_MINIMIZEBOX) && !(old_style & WS_DISABLED))
        {
            TRACE( "minimizing win %p/%lx\n", data->hwnd, data->whole_window );
            return SC_MINIMIZE;
        }
    }

    if (new_style & WS_MINIMIZE) return 0; /* window is still minimized, don't change maximized state */

    if ((old_style & WS_CAPTION) == WS_CAPTION || !data->is_fullscreen)
    {
        if ((new_style & WS_MAXIMIZE) && !(old_style & WS_MAXIMIZE))
        {
            TRACE( "window %p/%lx is maximized\n", data->hwnd, data->whole_window );
            return SC_MAXIMIZE;
        }
        if (!(new_style & WS_MAXIMIZE) && (old_style & WS_MAXIMIZE))
        {
            TRACE( "window %p/%lx is no longer maximized\n", data->hwnd, data->whole_window );
            return SC_RESTORE;
        }
    }

    return 0;
}

static UINT window_update_client_config( struct x11drv_win_data *data )
{
    static const UINT fullscreen_mask = (1 << NET_WM_STATE_MAXIMIZED) | (1 << NET_WM_STATE_FULLSCREEN);
    RECT rect, old_rect = data->rects.window, new_rect;
    unsigned long old_generation, generation;
    long old_monitors[4], monitors[4];
    BOOL was_moved, covers_monitor;
    UINT flags;

    if (!data->managed) return 0; /* unmanaged windows are managed by the Win32 side */
    if (is_virtual_desktop()) return 0; /* ignore window manager config changes in virtual desktop mode */
    if (data->desired_state.wm_state != NormalState) return 0; /* ignore config changes on invisible/minimized windows */

    /* A window manager moves a fullscreen window to the monitor origin, whatever position we
     * requested. An application that asks for a fullscreen rect sticking out of the monitor, to
     * keep its own non-client area off-screen, then ends up with win32 rects that no longer match
     * the X window: it is drawn where the window manager put it, but hit testing still uses the
     * position we recorded, and everything the application draws relative to its window origin is
     * offset by the difference (e.g. Ableton Live 12's menu bar is visible but not clickable). */
    /* Only once the window manager has made the window cover a monitor: until then its config is
     * the geometry from before the fullscreen request, not a move to the monitor origin. */
    covers_monitor = xinerama_get_fullscreen_monitors( &data->current_state.rect, &generation, monitors );
    was_moved = data->is_fullscreen && covers_monitor &&
                (data->current_state.rect.left != data->rects.visible.left ||
                 data->current_state.rect.top != data->rects.visible.top);

    if (data->wm_state_serial) return 0; /* another WM_STATE update is pending, wait for it to complete */
    /* A window manager may keep _NET_WM_STATE bits we asked it to clear: KWin keeps
     * _NET_WM_STATE_MAXIMIZED_VERT/HORZ set on a fullscreen window, so the request is never
     * acknowledged and its serial would block config updates for as long as the window stays
     * fullscreen. A move the window manager has already performed is final, apply it regardless. */
    if (data->net_wm_state_serial && !was_moved) return 0; /* another _NET_WM_STATE update is pending, wait for it to complete */
    if (data->mwm_hints_serial) return 0; /* another MWM_HINT update is pending, wait for it to complete */
    if (data->configure_serial) return 0; /* another config update is pending, wait for it to complete */
    /* win32 has the rect already, as close as its coordinates get */
    if (EqualRect( &data->current_state.rect, &data->wm_rect ) && is_rounded_wm_rect( data, &data->rects.visible )) return 0;

    /* Ignore fullscreen config changes when it's still on the same monitor. This is needed because
     * adding __NET_WM_STATE_FULLSCREEN will make WMs move the window to cover exactly the monitor
     * rect. If the application sets a visible rect slightly larger than the monitor rect and insists
     * on changing to the rect that it previously set when the rect is changed by the WM, then the
     * window rect will be repeatedly changed by the WM and the application, causing a flickering effect.
     * Only the size may differ that way: a window the window manager has moved needs to be synced,
     * or the win32 rects keep an origin the X window doesn't have. */
    if (data->is_fullscreen && !was_moved)
    {
        /* The window manager acknowledges _NET_WM_STATE_FULLSCREEN before it reconfigures the
         * window. In between all requests are complete and the current config is still the old
         * one; applying it would take the window out of fullscreen on the win32 side. */
        if (!covers_monitor && (data->current_state.net_wm_state & (1 << NET_WM_STATE_FULLSCREEN))) return 0;
        if (xinerama_get_fullscreen_monitors( &data->rects.visible, &old_generation, old_monitors )
            && xinerama_get_fullscreen_monitors( &data->current_state.rect, &generation, monitors )
            && !memcmp( old_monitors, monitors, sizeof(monitors) ))
            return 0;
    }

    flags = SWP_NOACTIVATE | SWP_NOZORDER;
    rect = new_rect = window_rect_from_visible( &data->rects, data->current_state.rect );
    if (new_rect.left == old_rect.left && new_rect.top == old_rect.top) flags |= SWP_NOMOVE;
    else OffsetRect( &rect, old_rect.left - new_rect.left, old_rect.top - new_rect.top );
    if (rect.right == old_rect.right && rect.bottom == old_rect.bottom) flags |= SWP_NOSIZE;
    else if (IsRectEmpty( &rect )) flags |= SWP_NOSIZE;

    /* don't sync win32 position for offscreen windows */
    if ((data->is_offscreen = !is_window_rect_mapped( &new_rect ))) flags |= SWP_NOMOVE;

    if ((flags & (SWP_NOSIZE | SWP_NOMOVE)) == (SWP_NOSIZE | SWP_NOMOVE)) return 0;

    /* avoid event feedback loops from window rect adjustments of maximized / fullscreen windows */
    if (data->current_state.net_wm_state & fullscreen_mask) flags |= SWP_NOSENDCHANGING;

    TRACE( "window %p/%lx config changed %s -> %s, flags %#x\n", data->hwnd, data->whole_window,
           wine_dbgstr_rect(&old_rect), wine_dbgstr_rect(&new_rect), flags );
    return flags;
}

static void window_request_desired_state( struct x11drv_win_data *data )
{
    window_set_wm_state( data, data->desired_state.wm_state, data->desired_state.activate );
    window_set_net_wm_state( data, data->desired_state.net_wm_state );
    window_set_net_wm_fullscreen_monitors( data, &data->desired_state.monitors );
    window_set_mwm_hints( data, &data->desired_state.mwm_hints );
    window_set_config( data, data->desired_state.rect, FALSE );
}

/***********************************************************************
 *      GetWindowStateUpdates   (X11DRV.@)
 */
BOOL X11DRV_GetWindowStateUpdates( HWND hwnd, UINT *state_cmd, UINT *swp_flags, RECT *rect, HWND *foreground )
{
    struct x11drv_thread_data *thread_data = x11drv_thread_data();
    struct x11drv_win_data *data;
    UINT dpi = NtUserGetDpiForWindow( hwnd ), raw_dpi = NtUserGetWinMonitorDpi( hwnd, MDT_RAW_DPI );
    HWND old_foreground, anchor;
    POINT frame_pt;

    if (!state_cmd)
    {
        if ((data = get_win_data( hwnd )))
        {
            if (!--data->state_locks) TRACE( "Unlocked window %p/%lx state\n", data->hwnd, data->whole_window );
            window_request_desired_state( data );
            release_win_data( data );
        }
        return FALSE;
    }

    *state_cmd = *swp_flags = 0;
    *foreground = 0;

    /* With no foreground window the desktop owner thread is responsible for the
     * sync (net_active_window_notify posts here in that case), but the change
     * comparison below must use the real (null) foreground: masking it with the
     * desktop makes a switch to a non-Wine window look like a no-op and the
     * foreground then never leaves the null state. */
    old_foreground = NtUserGetForegroundWindow();
    if (!(anchor = old_foreground)) anchor = NtUserGetDesktopWindow();
    /* A foreground window is given up to the active window of the window manager only when
     * _NET_ACTIVE_WINDOW has changed since this thread last compared the two.  That they
     * differ is not enough: a thread attached to the input of this one can make a window of
     * this thread the foreground window (SetFocus(), SetActiveWindow()), and the activation
     * request then goes out on the connection of that thread.  This thread has no request
     * pending, still knows the previous active window, and would take the foreground back
     * for it before the window manager has answered; the two threads then requested the
     * activation of the two windows in turn, and either window ended up as the foreground.
     * With no foreground window there is nothing to keep, and the active window is followed
     * as it is. */
    if (is_virtual_desktop() || NtUserGetWindowThread( anchor, NULL ) != GetCurrentThreadId())
        thread_data->net_active_window_changed = FALSE; /* the thread of the foreground window compares */
    else if ((thread_data->net_active_window_changed || !old_foreground) &&
             !window_has_pending_wm_state( anchor, NormalState ) && !window_is_reparenting( anchor ) &&
             !thread_data->net_active_window_serial)
    {
        Window net_active = thread_data->current_state.net_active_window;

        thread_data->net_active_window_changed = FALSE;
        *foreground = hwnd_from_window( thread_data->display, net_active );
        /* hwnd_from_window() resolves every X window it does not know to the desktop.  For a
         * foreign client that is what the switch means, but the window manager can also still
         * report a window that has been destroyed in the meantime: during the user32 win test
         * KWin named an X window of the test process that no longer existed, right before
         * reporting None.  Taken as a switch to a foreign client, it gave the desktop process
         * the foreground, and the test could not take it back (win.c:3240).  A report of a
         * window that no longer exists is stale; wait for the next one. */
        if (*foreground == NtUserGetDesktopWindow() && net_active != root_window &&
            !x_window_exists( thread_data->display, net_active ))
            *foreground = 0;
        if (*foreground == old_foreground) *foreground = 0;
    }

    if ((data = get_win_data( hwnd )))
    {
        BOOL follow;

        if (!data->state_locks++) TRACE( "Locked window %p/%lx state\n", data->hwnd, data->whole_window );
        if ((*state_cmd = window_update_client_state( data ))) data->wm_restored = FALSE;
        *swp_flags = window_update_client_config( data );
        if (*state_cmd) thread_data->wm_state_update_hwnd = hwnd;
        if (*swp_flags)
        {
            data->wm_rect = data->current_state.rect;
            SetRectEmpty( &data->wm_rect_win32 );
            /* half a unit of the window to win32 and half a pixel back, and a pixel for the frame in between */
            data->wm_rect_error = !dpi || dpi == raw_dpi ? 0 : (raw_dpi + 3 * dpi) / (2 * dpi);
        }
        *rect = window_rect_from_visible( &data->rects, data->current_state.rect );
        /* the pointer is on the frame of this window (X11DRV_LeaveNotify) and the window manager is
         * moving the window with it: move the position along, so that the WM_MOUSEMOVE the server
         * synthesizes after the move stays on the frame */
        if ((follow = *swp_flags && thread_data->pointer_left_hwnd == hwnd))
        {
            frame_pt.x = data->current_state.rect.left + thread_data->pointer_left_rel.x;
            frame_pt.y = data->current_state.rect.top + thread_data->pointer_left_rel.y;
            follow = PtInRect( rect, frame_pt );
        }
        release_win_data( data );
        if (follow)
        {
            INPUT input = {.type = INPUT_MOUSE};

            input.mi.dx = frame_pt.x;
            input.mi.dy = frame_pt.y;
            /* the server needs it before the window is moved, do not accumulate the motion */
            input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE_NOCOALESCE;
            TRACE( "hwnd %p moved by the window manager, pointer kept on its frame at %s\n", hwnd, wine_dbgstr_point(&frame_pt) );
            NtUserSendHardwareInput( hwnd, 0, &input, 0 );
        }
    }

    if (!*state_cmd && !*swp_flags && !*foreground) return FALSE;
    TRACE( "hwnd %p, returning state_cmd %#x, swp_flags %#x, rect %s, foreground %p\n",
           hwnd, *state_cmd, *swp_flags, wine_dbgstr_rect(rect), *foreground );
    return TRUE;
}

static BOOL handle_state_change( unsigned long serial, unsigned long *expect_serial, UINT size, const void *value,
                                 void *desired, void *pending, void *current, const char *expected,
                                 const char *prefix, const char *received, const char *reason )
{
    if (serial < *expect_serial) reason = "old ";
    if (reason)
    {
        WARN( "Ignoring %s%s%s%s\n", prefix, reason, received, expected );
        memcpy( current, value, size );
        return FALSE;
    }

    if (!*expect_serial && memcmp( current, value, size )) reason = "unexpected ";
    if (*expect_serial && memcmp( pending, value, size )) reason = "mismatch ";
    if (!reason) TRACE( "%s%s%s\n", prefix, received, expected );
    else
    {
        WARN( "%s%s%s%s\n", prefix, reason, received, expected );
        /* avoid requesting the same state again */
        memcpy( desired, value, size );
        memcpy( pending, value, size );
    }

    memcpy( current, value, size );
    *expect_serial = 0;
    return TRUE;
}

void window_wm_state_notify( struct x11drv_win_data *data, unsigned long serial, UINT value, Time time )
{
    UINT *desired = &data->desired_state.wm_state, *pending = &data->pending_state.wm_state, *current = &data->current_state.wm_state;
    unsigned long *expect_serial = &data->wm_state_serial;
    const char *reason = NULL, *expected, *received, *prefix;
    UINT old_state = *current, requested = *expect_serial ? *pending : *current;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "WM_STATE %#x/%lu", value, serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %#x/%lu", *pending, *expect_serial ) : "";
    /* ignore Metacity/Mutter transient NormalState during WithdrawnState <-> IconicState transitions */
    if (value == NormalState && *current + *pending == IconicState) reason = "transient ";
    /* an IconicState we did not ask for is the window manager's own, it stays so while the window is iconic */
    if (value != IconicState) data->wm_iconic = FALSE;
    else if (requested != IconicState) data->wm_iconic = TRUE;

    if (!handle_state_change( serial, expect_serial, sizeof(value), &value, desired, pending,
                              current, expected, prefix, received, reason ))
        return;
    /* the window follows when it handles the WM_WINE_WINDOW_STATE_CHANGED posted for this event */
    data->wm_restored = data->managed && requested == IconicState && value == NormalState;
    data->current_state.activate = data->pending_state.activate;
    data->reparenting = 0;
    data->unmaximize_retry = FALSE;

    /* An owned WS_EX_APPWINDOW window has no WM_TRANSIENT_FOR (set_style_hints), so a
     * window manager that maps it without activation stacks it below the active window
     * (KWin: restackWindowUnderActive).  Put it back at its win32 place, then the owner
     * below it. */
    if (old_state == WithdrawnState && *current == NormalState && data->managed && is_owned_appwindow( data->hwnd ))
    {
        HWND owner = NtUserGetAncestor( NtUserGetWindowRelative( data->hwnd, GW_OWNER ), GA_ROOT );
        Window owner_win = owner ? X11DRV_get_whole_window( owner ) : 0;

        if (data->map_predecessor && data->map_predecessor != owner_win)
            window_restack_below( data, data->map_predecessor );
        if (owner_win && (NtUserGetWindowLongW( owner, GWL_STYLE ) & WS_VISIBLE))
        {
            XEvent xev = {0};

            TRACE( "window %p/%lx mapped, restacking owner %p/%lx below it\n", data->hwnd, data->whole_window, owner, owner_win );
            xev.xclient.type = ClientMessage;
            xev.xclient.window = owner_win;
            xev.xclient.message_type = x11drv_atom(_NET_RESTACK_WINDOW);
            xev.xclient.send_event = True;
            xev.xclient.display = data->display;
            xev.xclient.format = 32;
            xev.xclient.data.l[0] = 1; /* source indication: normal application */
            xev.xclient.data.l[1] = data->whole_window;
            xev.xclient.data.l[2] = Below;
            XSendEvent( data->display, root_window, False, SubstructureRedirectMask | SubstructureNotifyMask, &xev );
        }
    }

    /* send any pending changes from the desired state */
    window_request_desired_state( data );

    if (data->current_state.wm_state == NormalState) NtUserSetProp( data->hwnd, focus_time_prop, (HANDLE)time );
    else if (!data->wm_state_serial) NtUserRemoveProp( data->hwnd, focus_time_prop );
}

/* win32u has applied the state change of the window manager, send what was held back meanwhile */
void window_flush_wm_state_update( HWND hwnd )
{
    struct x11drv_win_data *data;

    if (!(data = get_win_data( hwnd ))) return;
    window_set_wm_state( data, data->desired_state.wm_state, data->desired_state.activate );
    window_set_net_wm_state( data, data->desired_state.net_wm_state );
    window_set_mwm_hints( data, &data->desired_state.mwm_hints );
    window_set_config( data, data->desired_state.rect, FALSE );
    release_win_data( data );
}

void window_net_wm_state_notify( struct x11drv_win_data *data, unsigned long serial, UINT value )
{
    UINT *desired = &data->desired_state.net_wm_state, *pending = &data->pending_state.net_wm_state, *current = &data->current_state.net_wm_state;
    unsigned long *expect_serial = &data->net_wm_state_serial;
    UINT requested = *expect_serial ? *pending : *current;
    BOOL dropped = data->fullscreen_dropped_serial && serial >= data->fullscreen_dropped_serial;
    const char *expected, *received, *prefix;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "_NET_WM_STATE %#x/%lu", value, serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %#x/%lu", *pending, *expect_serial ) : "";

    if (!handle_state_change( serial, expect_serial, sizeof(value), &value, desired, pending,
                              current, expected, prefix, received, NULL ))
        return;
    if (value & (1 << NET_WM_STATE_MAXIMIZED)) data->unmaximize_retry = FALSE;
    /* a fullscreen state we did not ask for is the window manager's own, remember it until it is gone */
    if (!(value & (1 << NET_WM_STATE_FULLSCREEN)))
    {
        data->wm_fullscreen = FALSE;
        if (dropped) data->fullscreen_dropped_serial = 0;
    }
    else if (requested & (1 << NET_WM_STATE_FULLSCREEN)) /* nothing to do */;
    else if (dropped)
    {
        /* the answer to a fullscreen request we gave up on (X11DRV_WindowPosChanged) */
        TRACE( "window %p/%lx fullscreen from our dropped request %lu\n", data->hwnd, data->whole_window,
               data->fullscreen_dropped_serial );
    }
    else
    {
        TRACE( "window %p/%lx fullscreen set by the window manager\n", data->hwnd, data->whole_window );
        data->wm_fullscreen = TRUE;
    }

    /* send any pending changes from the desired state */
    window_request_desired_state( data );
}

void window_wm_hints_notify( struct x11drv_win_data *data, unsigned long serial, const XWMHints *value )
{
    XWMHints *desired = &data->desired_state.wm_hints, *pending = &data->pending_state.wm_hints, *current = &data->current_state.wm_hints;
    unsigned long *expect_serial = &data->wm_hints_serial;
    const char *expected, *received, *prefix;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "WM_HINTS %s/%lu", debugstr_wm_hints(value), serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %s/%lu", debugstr_wm_hints(pending), *expect_serial ) : "";

    handle_state_change( serial, expect_serial, sizeof(*value), value, desired, pending,
                         current, expected, prefix, received, NULL );
}

void window_mwm_hints_notify( struct x11drv_win_data *data, unsigned long serial, const MwmHints *value )
{
    MwmHints *desired = &data->desired_state.mwm_hints, *pending = &data->pending_state.mwm_hints, *current = &data->current_state.mwm_hints;
    unsigned long *expect_serial = &data->mwm_hints_serial;
    const char *expected, *received, *prefix;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "_MOTIF_WM_HINTS %s/%lu", debugstr_mwm_hints(value), serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %s/%lu", debugstr_mwm_hints(pending), *expect_serial ) : "";

    if (!handle_state_change( serial, expect_serial, sizeof(*value), value, desired, pending,
                              current, expected, prefix, received, NULL ))
        return;

    /* send any pending changes from the desired state */
    window_request_desired_state( data );
}

void window_wm_normal_hints_notify( struct x11drv_win_data *data, unsigned long serial, const XSizeHints *value )
{
    XSizeHints *desired = &data->desired_state.wm_normal_hints, *pending = &data->pending_state.wm_normal_hints, *current = &data->current_state.wm_normal_hints;
    unsigned long *expect_serial = &data->wm_normal_hints_serial;
    const char *expected, *received, *prefix;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "WM_NORMAL_HINTS %s/%lu", debugstr_size_hints(value), serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %s/%lu", debugstr_size_hints(pending), *expect_serial ) : "";

    handle_state_change( serial, expect_serial, sizeof(*value), value, desired, pending,
                         current, expected, prefix, received, NULL );
}

void window_configure_notify( struct x11drv_win_data *data, unsigned long serial, const RECT *value )
{
    RECT *desired = &data->desired_state.rect, *pending = &data->pending_state.rect, *current = &data->current_state.rect;
    unsigned long *expect_serial = &data->configure_serial;
    const char *expected, *received, *prefix;

    prefix = wine_dbg_sprintf( "window %p/%lx ", data->hwnd, data->whole_window );
    received = wine_dbg_sprintf( "config %s/%lu", wine_dbgstr_rect(value), serial );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %s/%lu", wine_dbgstr_rect(pending), *expect_serial ) : "";

    /* A window manager reconfigures the window on its own terms when the decorations or the
     * fullscreen state change. That event carries the serial of our configure request as soon
     * as the server has received the request, whether or not the window manager has processed
     * it, and would be taken for its answer. Ask once more instead of adopting it. */
    if (*expect_serial && serial >= *expect_serial && data->configure_retry && !EqualRect( value, pending ))
    {
        RECT rect = data->desired_state.rect;

        WARN( "%sconfig %s/%lu follows a frame change%s, requesting %s again\n", prefix,
              wine_dbgstr_rect(value), serial, expected, wine_dbgstr_rect(&rect) );
        data->configure_retry = FALSE;
        *current = *pending = *value;
        *expect_serial = 0;
        window_set_config( data, rect, FALSE );
        return;
    }

    /* An application that leaves the maximized state but keeps its window rect leaves nothing to
     * request, and the window manager then restores the size it remembers from before the
     * maximize (Dorico 5 re-applies a geometry it captured while maximized on every switch to
     * Engrave mode). Windows keeps the rect the application set. Ask for it once instead of
     * adopting the window manager's; the next config is adopted as before. A config that only
     * moves the window is the user dragging it, not the window manager restoring a size. */
    if (data->unmaximize_retry)
    {
        data->unmaximize_retry = FALSE;
        if (!*expect_serial && !data->is_fullscreen &&
            (value->right - value->left != desired->right - desired->left ||
             value->bottom - value->top != desired->bottom - desired->top))
        {
            RECT rect = *desired;

            WARN( "%sconfig %s/%lu follows an unmaximize, requesting %s again\n", prefix,
                  wine_dbgstr_rect(value), serial, wine_dbgstr_rect(&rect) );
            *current = *pending = *value;
            window_set_config( data, rect, FALSE );
            return;
        }
    }

    /* if we've delayed some config we want to continue with it, make sure handle_state_change doesn't overwrite it */
    if ((*expect_serial || window_needs_config_change_delay( data )) &&
        serial >= *expect_serial && !EqualRect( desired, pending ))
    {
        WARN( "%spreserving delayed config %s\n", prefix, wine_dbgstr_rect(desired) );
        desired = pending;
    }

    if (!handle_state_change( serial, expect_serial, sizeof(*value), value, desired, pending,
                              current, expected, prefix, received, NULL ))
        return;
    data->configure_retry = FALSE;
    data->pending_state.above = FALSE; /* allow requesting it again */

    /* send any pending changes from the desired state */
    window_request_desired_state( data );
}

void net_active_window_notify( unsigned long serial, Window value, Time time )
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    Window *desired = &data->desired_state.net_active_window, *pending = &data->pending_state.net_active_window, *current = &data->current_state.net_active_window;
    unsigned long *expect_serial = &data->net_active_window_serial;
    const char *expected, *received;
    HWND current_hwnd, pending_hwnd, foreground;

    current_hwnd = hwnd_from_window( data->display, value );
    pending_hwnd = hwnd_from_window( data->display, *pending );

    received = wine_dbg_sprintf( "_NET_ACTIVE_WINDOW %p/%lx serial %lu time %lu", current_hwnd, value, serial, time );
    expected = *expect_serial ? wine_dbg_sprintf( ", expected %p/%lx serial %lu", pending_hwnd, *pending, *expect_serial ) : "";
    if (!handle_state_change( serial, expect_serial, sizeof(value), &value, desired, pending,
                              current, expected, "", received, NULL ))
        return;

    /* When there is no foreground window this would become a thread message to
     * whichever x11drv thread noticed the change, where the ownership check in
     * X11DRV_GetWindowStateUpdates can never pass, so the foreground would stay
     * out of sync with X for good.  Post to the desktop window instead: its
     * owner thread passes that check through the same desktop fallback. */
    if (!(foreground = NtUserGetForegroundWindow())) foreground = NtUserGetDesktopWindow();
    /* the thread of the foreground window compares it with the new active window, see
     * X11DRV_GetWindowStateUpdates(); what another thread has seen is no reason for it */
    data->net_active_window_changed = NtUserGetWindowThread( foreground, NULL ) == GetCurrentThreadId();
    NtUserPostMessage( foreground, WM_WINE_WINDOW_STATE_CHANGED, 0, 0 );

    /* The window manager may restack before it confirms an activation we asked for (one
     * without NETWM group transients raises an activated owner over the owned windows);
     * the stacking check skips while X and win32 disagree on the active window, so repeat
     * it now that they agree. */
    net_client_list_stacking_notify();
}

/* whether hwnd is owned by owner, directly or through a chain of owners */
static BOOL is_owned_by( HWND hwnd, HWND owner )
{
    while ((hwnd = NtUserGetWindowRelative( hwnd, GW_OWNER )))
        if (hwnd == owner) return TRUE;
    return FALSE;
}

/* whether hwnd has an X window that the window manager doesn't manage */
static BOOL is_unmanaged_window( HWND hwnd )
{
    struct x11drv_win_data *data;
    XWindowAttributes attr;
    Display *display;
    Window window;
    BOOL ret;

    if ((data = get_win_data( hwnd )))
    {
        ret = data->whole_window && !data->managed;
        release_win_data( data );
        return ret;
    }

    /* a window of another process, which may also destroy it at any time */
    if (!(window = X11DRV_get_whole_window( hwnd )) || window == root_window) return FALSE;
    if (!(display = thread_init_display())) return FALSE;
    X11DRV_expect_error( display, host_window_error, NULL );
    ret = !XGetWindowAttributes( display, window, &attr ) || attr.override_redirect;
    if (X11DRV_check_error()) ret = TRUE;
    return ret;
}

/***********************************************************************
 *     get_visible_predecessor
 *
 * The visible window above hwnd in the win32 Z-order, not counting the popups
 * hwnd owns: win32 keeps them above their owner, and the window manager does
 * the same through WM_TRANSIENT_FOR, so they are no sibling to restack a
 * managed window below.  Owned WS_EX_APPWINDOW windows count: they are group
 * transients (set_style_hints), which only a window manager implementing NETWM
 * group transients keeps above the owner.  Same rule as get_visible_predecessor()
 * in win32u.
 *
 * Neither do windows the window manager doesn't manage, such as menus and their
 * shadows: it cannot stack anything relative to them.  KWin lowers a window it is
 * asked to stack below one of them behind the other windows of the application.
 */
static HWND get_visible_predecessor( HWND hwnd )
{
    HWND prev = NtUserGetWindowRelative( hwnd, GW_HWNDPREV );
    while (prev && (!(NtUserGetWindowLongW( prev, GWL_STYLE ) & WS_VISIBLE) ||
                    (is_owned_by( prev, hwnd ) && !is_owned_appwindow( prev )) ||
                    is_unmanaged_window( prev )))
        prev = NtUserGetWindowRelative( prev, GW_HWNDPREV );
    return prev;
}

/* whether update_zorder_transient() may make hwnd transient for main: an ownerless,
 * visible tool window of this process that sets no transient hint of its own and
 * does not own main.  A tool window has no taskbar entry, so being a transient
 * costs it none. */
static BOOL can_be_zorder_transient( HWND hwnd, HWND main )
{
    DWORD style, ex_style, pid;

    if (!hwnd || hwnd == main) return FALSE;
    if (NtUserGetWindowRelative( hwnd, GW_OWNER )) return FALSE;
    if (!NtUserGetWindowThread( hwnd, &pid ) || pid != GetCurrentProcessId()) return FALSE;
    style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
    ex_style = NtUserGetWindowLongW( hwnd, GWL_EXSTYLE );
    if ((style & (WS_VISIBLE | WS_CHILD)) != WS_VISIBLE) return FALSE;
    if ((ex_style & (WS_EX_TOOLWINDOW | WS_EX_APPWINDOW | WS_EX_TOPMOST)) != WS_EX_TOOLWINDOW) return FALSE;
    if (get_marker_prop( hwnd, dcomp_popup_parent_prop )) return FALSE;
    if (is_owned_by( main, hwnd )) return FALSE;
    return TRUE;
}

/***********************************************************************
 *     update_zorder_transient
 *
 * An application can keep an ownerless tool window above its main window
 * without WS_EX_TOPMOST, by placing the main window below it on every Z-order
 * change (Cubase's "Always on Top" for its Audio Performance monitor).  The
 * driver passes that order on as _NET_RESTACK_WINDOW, but KWin stacks the
 * active fullscreen window in a layer of its own, which no restack request
 * crosses, and the tool window ends up behind it.  A transient follows its main
 * window into that layer, so while the win32 order keeps such a tool window
 * directly above a managed window, make it transient for that window, and drop
 * the hint again when the order changes or the window is hidden.  prev is the
 * window's visible win32 predecessor, NULL when it has none or goes away.
 */
static void update_zorder_transient( struct x11drv_win_data *data, HWND prev )
{
    HWND old = data->zorder_transient_child, new = NULL;
    struct x11drv_win_data *other;

    if (prev && data->whole_window && data->managed && !data->embedded &&
        can_be_zorder_transient( prev, data->hwnd ))
        new = prev;

    if (old && old != new && (other = get_win_data( old )))
    {
        /* it may have been made transient for another window since */
        if (other->zorder_transient_for && other->zorder_transient_for == data->whole_window)
        {
            TRACE( "window %p/%lx, dropping WM_TRANSIENT_FOR %lx\n", old, other->whole_window, data->whole_window );
            if (other->whole_window) XDeleteProperty( data->display, other->whole_window, XA_WM_TRANSIENT_FOR );
            other->zorder_transient_for = 0;
        }
        release_win_data( other );
    }
    if (new)
    {
        if (!(other = get_win_data( new ))) new = NULL;
        else
        {
            if (!other->whole_window || !other->managed) new = NULL;
            else if (other->zorder_transient_for != data->whole_window)
            {
                TRACE( "window %p/%lx kept above %p/%lx, requesting WM_TRANSIENT_FOR\n", new, other->whole_window,
                       data->hwnd, data->whole_window );
                XSetTransientForHint( data->display, other->whole_window, data->whole_window );
                other->zorder_transient_for = data->whole_window;
            }
            release_win_data( other );
        }
    }
    data->zorder_transient_child = new;
}

/***********************************************************************
 *     net_client_list_stacking_notify
 *
 * The window manager restacked something.  Clicking an already active window
 * raises it under KWin without any activation Wine would hear about, so check
 * the foreground window of this thread against the win32 Z-order: if win32 keeps
 * it below a visible sibling (an application doing so from WM_WINDOWPOSCHANGING
 * never produces a Z-order change win32u could forward), ask for that order back.
 */
void net_client_list_stacking_notify(void)
{
    struct x11drv_win_data *data;
    HWND foreground, prev;

    if (is_virtual_desktop()) return;
    if (!(foreground = NtUserGetForegroundWindow())) return;
    if (NtUserGetWindowThread( foreground, NULL ) != GetCurrentThreadId()) return;

    if (!(prev = get_visible_predecessor( foreground ))) return;

    if (!(data = get_win_data( foreground ))) return;
    if (!data->whole_window || !data->managed || data->embedded) goto done;
    update_zorder_transient( data, prev );
    raise_predecessors( data );

done:
    release_win_data( data );
}

Window get_net_active_window( Display *display )
{
    unsigned long count, remaining;
    Window window = None, *value;
    int format;
    Atom type;

    if (!XGetWindowProperty( display, DefaultRootWindow( display ), x11drv_atom(_NET_ACTIVE_WINDOW), 0,
                             65536 / sizeof(Window), False, XA_WINDOW, &type, &format, &count,
                             &remaining, (unsigned char **)&value ))
    {
        if (type == XA_WINDOW && format == 32) window = *value;
        XFree( value );
    }

    return window;
}

void net_active_window_init( struct x11drv_thread_data *data )
{
    Window window = get_net_active_window( data->display );

    data->desired_state.net_active_window = window;
    data->pending_state.net_active_window = window;
    data->current_state.net_active_window = window;
}

static BOOL window_set_pending_activate( HWND hwnd, BOOL *withdrawn )
{
    struct x11drv_win_data *data;
    BOOL pending;

    if (!(data = get_win_data( hwnd ))) return FALSE;
    if ((pending = !!data->wm_state_serial)) data->pending_state.activate = TRUE;
    *withdrawn = data->pending_state.wm_state == WithdrawnState;
    release_win_data( data );

    return pending;
}

void set_net_active_window( HWND hwnd, HWND previous )
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    BOOL withdrawn = FALSE;
    Window window;
    XEvent xev;
    Time time = CurrentTime;

    if (!is_net_supported( x11drv_atom(_NET_ACTIVE_WINDOW) )) return;
    if (!(window = X11DRV_get_whole_window( hwnd ))) return;

    /* Send an approximate timestamp of the last processed message instead of 0:
     * mutter's focus-stealing prevention silently drops activation requests with
     * timestamp 0 (GNOME 50), which deadlocked the request state machine for the
     * rest of the session.  KWin does not filter on the timestamp, so this is
     * neutral there.  (The upstream patch additionally relaxes the early-return
     * to retry on a newer timestamp, but that triggers an activation ping-pong
     * under KWin that leaves windows unmovable, so the retry is omitted here.) */
    if (EVENT_x11_time_to_win32_time( 0 ))
        time = NtUserGetThreadState( UserThreadStateMessageTime ) - EVENT_x11_time_to_win32_time( 0 );

    if (data->pending_state.net_active_window == window) return;
    if (window_set_pending_activate( hwnd, &withdrawn )) return;

    xev.xclient.type = ClientMessage;
    xev.xclient.window = window;
    xev.xclient.message_type = x11drv_atom(_NET_ACTIVE_WINDOW);
    xev.xclient.serial = 0;
    xev.xclient.display = data->display;
    xev.xclient.send_event = True;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = 2; /* source: pager */
    xev.xclient.data.l[1] = time;
    xev.xclient.data.l[2] = X11DRV_get_whole_window( previous ); /* current active */
    xev.xclient.data.l[3] = 0;
    xev.xclient.data.l[4] = 0;

    data->net_active_window_serial = NextRequest( data->display );

    if (withdrawn)
    {
        /* workaround requesting activation of withdrawn windows which breaks some WM, assume the window will soon be mapped */
        WARN( "skipping _NET_ACTIVE_WINDOW for withdrawn window %p/%lx serial %lu\n", hwnd, window, data->net_active_window_serial );
        XNoOp( data->display );
        return;
    }
    data->pending_state.net_active_window = window;

    TRACE( "requesting _NET_ACTIVE_WINDOW %p/%lx serial %lu time %lu\n", hwnd, window, data->net_active_window_serial, time );
    XSendEvent( data->display, DefaultRootWindow( data->display ), False,
                SubstructureRedirectMask | SubstructureNotifyMask, &xev );
}

BOOL window_is_reparenting( HWND hwnd )
{
    struct x11drv_win_data *data;
    BOOL pending;

    if (!(data = get_win_data( hwnd ))) return FALSE;
    pending = !!data->reparenting;
    release_win_data( data );

    return pending;
}

BOOL window_has_pending_wm_state( HWND hwnd, UINT state )
{
    struct x11drv_win_data *data;
    BOOL pending;

    if (!(data = get_win_data( hwnd ))) return FALSE;
    if (state != -1 && data->desired_state.wm_state != state) pending = FALSE;
    else pending = !!data->wm_state_serial;
    release_win_data( data );

    return pending;
}

BOOL window_should_take_focus( HWND hwnd, Time time )
{
    Time focus_time = (UINT_PTR)NtUserGetProp( hwnd, focus_time_prop );
    return !focus_time || time > focus_time;
}

/***********************************************************************
 *     make_window_embedded
 */
void make_window_embedded( struct x11drv_win_data *data )
{
    /* the window cannot be mapped before being embedded */
    window_set_wm_state( data, WithdrawnState, FALSE );
    if (data->managed) WARN( "Window is already managed, should wait for WithdrawnState\n" );
    else window_set_managed( data, TRUE );
    data->embedded = TRUE;
    window_set_wm_state( data, NormalState, FALSE );
}


static void send_net_restack_window( Display *display, Window window, Window sibling, int detail )
{
    XEvent xev = {0};

    xev.xclient.type = ClientMessage;
    xev.xclient.window = window;
    xev.xclient.message_type = x11drv_atom(_NET_RESTACK_WINDOW);
    xev.xclient.serial = 0;
    xev.xclient.display = display;
    xev.xclient.send_event = True;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = sibling ? 1 : 2; /* source indication: normal application, or pager */
    xev.xclient.data.l[1] = sibling;
    xev.xclient.data.l[2] = detail;
    XSendEvent( display, root_window, False, SubstructureRedirectMask | SubstructureNotifyMask, &xev );
}


/***********************************************************************
 *     window_restack_below
 *
 * Ask the window manager to stack a managed window directly below one of its
 * siblings.  A ConfigureWindow request with CWSibling is refused with BadMatch
 * once the window manager has reparented both windows into their own frames,
 * so the only way to express a sibling-relative Z-order is the EWMH
 * _NET_RESTACK_WINDOW client message.  Nothing is tracked here: the window
 * manager may or may not restack, and it does not have to answer.
 */
static void window_restack_below( struct x11drv_win_data *data, Window sibling )
{
    if (!data->whole_window || !data->managed || data->embedded) return;
    if (data->pending_state.wm_state == WithdrawnState) return; /* the window manager doesn't know the window yet */
    if (sibling == data->whole_window) return;

    TRACE( "window %p/%lx, requesting restack below %lx\n", data->hwnd, data->whole_window, sibling );
    send_net_restack_window( data->display, data->whole_window, sibling, Below );
}


/***********************************************************************
 *     raise_predecessors
 *
 * The window manager raised the active window on its own.  Ask it to raise the windows
 * of this process that win32 has above that window as well, if one of them is stacked
 * below it.
 *
 * Lowering the window below its predecessor instead takes it away from the user:
 * KWin applies a restack request to an internal order, in which the predecessor still
 * has the place where it was last raised itself, whatever is shown because of
 * WM_TRANSIENT_FOR.  The window lands there, behind every window of another
 * application that came to the front since (giang17/wine issue 41).  And a request to
 * put the predecessor directly above the window must not be repeated: KWin 5 drops it
 * to the bottom when it is there already.  A raise without a sibling is safe to repeat.
 * KWin only takes that from a pager, and it is sent once per user input until the
 * stacking shows its effect.
 *
 * Windows with WM_TRANSIENT_FOR follow the window they are transient for.
 */
static void raise_predecessors( struct x11drv_win_data *data )
{
    unsigned long i, count, remaining, idx_window = ~0ul;
    struct x11drv_win_data *prev_data;
    Window window, *list = NULL;
    BOOL raise = FALSE;
    int format;
    HWND prev;
    Atom type;

    if (!data->whole_window || !data->managed || data->embedded) return;
    /* only when X and win32 agree on the active window: the window manager raises it once more when
     * it handles an activation request, net_active_window_notify() gets here when that is done */
    if (x11drv_thread_data()->current_state.net_active_window != data->whole_window) return;

    if (XGetWindowProperty( data->display, DefaultRootWindow( data->display ), x11drv_atom(_NET_CLIENT_LIST_STACKING),
                            0, 65536 / sizeof(CARD32), False, XA_WINDOW, &type, &format, &count,
                            &remaining, (unsigned char **)&list ))
        return;
    if (type != XA_WINDOW || format != 32) count = 0;
    for (i = 0; i < count; i++) /* bottom-to-top */
        if (list[i] == data->whole_window) idx_window = i;
    if (idx_window == ~0ul) goto done;

    for (prev = NtUserGetWindowRelative( data->hwnd, GW_HWNDPREV ); prev;
         prev = NtUserGetWindowRelative( prev, GW_HWNDPREV ))
    {
        if ((NtUserGetWindowLongW( prev, GWL_STYLE ) & (WS_VISIBLE | WS_MINIMIZE)) != WS_VISIBLE) continue;
        if (NtUserGetWindowRelative( prev, GW_OWNER ) && !is_owned_appwindow( prev )) continue;
        if (!(prev_data = get_win_data( prev ))) continue; /* not a window of this process */
        window = prev_data->managed && !prev_data->embedded ? prev_data->whole_window : 0;
        if (window && prev_data->zorder_transient_for == data->whole_window) window = 0;
        release_win_data( prev_data );

        for (i = 0; window && i < count; i++) if (list[i] == window) break;
        if (!window || i == count) continue;
        if (!raise)
        {
            if (i > idx_window) continue;
            if (data->raise_pending && data->raise_user_time == data->user_time) goto done;
            raise = TRUE; /* and all the windows above it, to keep their order */
        }
        TRACE( "window %p/%lx, requesting raise of %p/%lx\n", data->hwnd, data->whole_window, prev, window );
        send_net_restack_window( data->display, window, 0, Above );
    }
    data->raise_pending = raise;
    data->raise_user_time = data->user_time;

done:
    if (list) XFree( list );
}


/***********************************************************************
 *		sync_window_position
 *
 * Synchronize the X window position with the Windows one
 */
static void sync_window_position( struct x11drv_win_data *data, UINT swp_flags, const struct window_rects *old_rects )
{
    DWORD style = NtUserGetWindowLongW( data->hwnd, GWL_STYLE );
    DWORD ex_style = NtUserGetWindowLongW( data->hwnd, GWL_EXSTYLE );
    BOOL above = FALSE, raise_above = FALSE;
    RECT new_rect, window_rect;
    Window sibling = 0;

    if (data->managed && ((style & WS_MINIMIZE) || data->desired_state.wm_state == IconicState)) return;

    if (!(swp_flags & SWP_NOZORDER) || (swp_flags & (SWP_SHOWWINDOW | SWP_WINE_ZORDER_SYNC)))
    {
        /* find window that this one must be after */
        HWND prev = NtUserGetWindowRelative( data->hwnd, GW_HWNDPREV );
        while (prev && !(NtUserGetWindowLongW( prev, GWL_STYLE ) & WS_VISIBLE))
            prev = NtUserGetWindowRelative( prev, GW_HWNDPREV );
        if (!prev) above = TRUE;  /* top child */
        /* should use stack_mode Below but most window managers don't get it right */
        /* and Above with a sibling doesn't work so well either, so we ignore it */
        /* for managed windows the sibling-relative order goes out as _NET_RESTACK_WINDOW instead;
         * the window's own popups are no sibling there, the window manager keeps them above
         * (an unmanaged window must not be raised over them, so they still count for "top") */
        else if (data->managed) prev = get_visible_predecessor( data->hwnd );
        update_zorder_transient( data, prev );
        if (prev && data->managed)
        {
            /* after a raise by the window manager the windows above follow; so do those it keeps above by
             * itself (group transients, tool windows from update_zorder_transient), for any Z-order change */
            if ((swp_flags & SWP_WINE_ZORDER_SYNC) || is_owned_by( prev, data->hwnd ) ||
                prev == data->zorder_transient_child)
                raise_above = TRUE;
            else
                sibling = X11DRV_get_whole_window( prev );
        }
    }

    set_size_hints( data, style );
    set_mwm_hints( data, style, ex_style );
    update_net_wm_states( data );

    new_rect = data->rects.visible;

    /* For WS_CHILD windows with forced whole_window (non-desktop parent),
     * data->rects.visible is parent-relative but window_set_config passes
     * it through virtual_screen_to_root which expects screen coordinates.
     * Convert to screen coords so the X11 window position is correct. */
    if ((style & WS_CHILD) && data->whole_window)
    {
        HWND parent = NtUserGetAncestor( data->hwnd, GA_PARENT );
        if (parent && parent != NtUserGetDesktopWindow())
            NtUserMapWindowPoints( parent, 0, (POINT *)&new_rect, 2,
                    NtUserGetWinMonitorDpi( data->hwnd, MDT_RAW_DPI ) );
    }

    /* if the window has been moved offscreen by the window manager, we didn't tell the Win32 side about it */
    window_rect = window_rect_from_visible( old_rects, data->desired_state.rect );
    if (data->is_offscreen) OffsetRect( &new_rect, window_rect.left - old_rects->window.left,
                                        window_rect.top - old_rects->window.top );

    window_set_config( data, new_rect, above );
    if (raise_above) raise_predecessors( data );
    else if (sibling) window_restack_below( data, sibling );
}


/***********************************************************************
 *		move_window_bits
 *
 * Move the window bits when a window is moved.
 */
static void move_window_bits( HWND hwnd, Window window, const struct window_rects *old_rects,
                              const struct window_rects *new_rects, const RECT *valid_rects )
{
    RECT src_rect = valid_rects[1], dst_rect = valid_rects[0];
    HDC hdc_src, hdc_dst;
    INT code;
    HRGN rgn;
    HWND parent = 0;

    if (!window)
    {
        OffsetRect( &dst_rect, -new_rects->window.left, -new_rects->window.top );
        parent = NtUserGetAncestor( hwnd, GA_PARENT );
        hdc_src = NtUserGetDCEx( parent, 0, DCX_CACHE );
        hdc_dst = NtUserGetDCEx( hwnd, 0, DCX_CACHE | DCX_WINDOW );
    }
    else
    {
        OffsetRect( &dst_rect, -new_rects->client.left, -new_rects->client.top );
        /* make src rect relative to the old position of the window */
        OffsetRect( &src_rect, -old_rects->client.left, -old_rects->client.top );
        if (dst_rect.left == src_rect.left && dst_rect.top == src_rect.top) return;
        hdc_src = hdc_dst = NtUserGetDCEx( hwnd, 0, DCX_CACHE );
    }

    rgn = NtGdiCreateRectRgn( dst_rect.left, dst_rect.top, dst_rect.right, dst_rect.bottom );
    NtGdiExtSelectClipRgn( hdc_dst, rgn, RGN_COPY );
    NtGdiDeleteObjectApp( rgn );
    /* WS_CLIPCHILDREN doesn't exclude children from the window update
     * region, and ExcludeUpdateRgn call may inappropriately clip valid
     * child window contents from the copied parent window bits, but we
     * still want to avoid copying invalid window bits when possible.
     */
    if (!(NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_CLIPCHILDREN ))
        NtUserExcludeUpdateRgn( hdc_dst, hwnd );

    code = X11DRV_START_EXPOSURES;
    NtGdiExtEscape( hdc_dst, NULL, 0, X11DRV_ESCAPE, sizeof(code), (LPSTR)&code, 0, NULL );

    TRACE( "copying bits for win %p/%lx %s -> %s\n",
           hwnd, window, wine_dbgstr_rect(&src_rect), wine_dbgstr_rect(&dst_rect) );
    NtGdiBitBlt( hdc_dst, dst_rect.left, dst_rect.top,
                 dst_rect.right - dst_rect.left, dst_rect.bottom - dst_rect.top,
                 hdc_src, src_rect.left, src_rect.top, SRCCOPY, 0, 0 );

    rgn = 0;
    code = X11DRV_END_EXPOSURES;
    NtGdiExtEscape( hdc_dst, NULL, 0, X11DRV_ESCAPE, sizeof(code), (LPSTR)&code, sizeof(rgn), (LPSTR)&rgn );

    NtUserReleaseDC( hwnd, hdc_dst );
    if (hdc_src != hdc_dst) NtUserReleaseDC( parent, hdc_src );

    if (rgn)
    {
        if (!window)
        {
            /* map region to client rect since we are using DCX_WINDOW */
            NtGdiOffsetRgn( rgn, new_rects->window.left - new_rects->client.left,
                            new_rects->window.top - new_rects->client.top );
            NtUserRedrawWindow( hwnd, NULL, rgn, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_ALLCHILDREN );
        }
        else NtUserRedrawWindow( hwnd, NULL, rgn, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN );
        NtGdiDeleteObjectApp( rgn );
    }
}


/***********************************************************************
 *              get_dummy_parent
 *
 * Create a dummy parent window for child windows that don't have a true X11 parent.
 */
Window get_dummy_parent(void)
{
    static Window dummy_parent;

    if (!dummy_parent)
    {
        XSetWindowAttributes attrib;
        unsigned long opacity = 0;

        attrib.override_redirect = True;
        attrib.border_pixel = 0;
        attrib.colormap = default_colormap;

#ifdef HAVE_LIBXSHAPE
        {
            static XRectangle empty_rect;
            dummy_parent = XCreateWindow( gdi_display, root_window, 0, 0, 1, 1, 0,
                                          default_visual.depth, InputOutput, default_visual.visual,
                                          CWColormap | CWBorderPixel | CWOverrideRedirect, &attrib );
            XShapeCombineRectangles( gdi_display, dummy_parent, ShapeBounding, 0, 0, &empty_rect, 1,
                                     ShapeSet, YXBanded );
            XShapeCombineRectangles( gdi_display, dummy_parent, ShapeInput, 0, 0, &empty_rect, 1,
                                     ShapeSet, YXBanded );
        }
#else
        dummy_parent = XCreateWindow( gdi_display, root_window, -1, -1, 1, 1, 0, default_visual.depth,
                                      InputOutput, default_visual.visual,
                                      CWColormap | CWBorderPixel | CWOverrideRedirect, &attrib );
        WARN("Xshape support is not compiled in. Applications under XWayland may have poor performance.\n");
#endif
        XChangeProperty( gdi_display, dummy_parent, x11drv_atom(_NET_WM_WINDOW_OPACITY),
                         XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&opacity, 1 );
        XMapWindow( gdi_display, dummy_parent );
    }
    return dummy_parent;
}

static void client_window_events_enable( struct x11drv_win_data *data, Window client_window )
{
    XSaveContext( data->display, client_window, winContext, (char *)data->hwnd );
    XSync( data->display, False ); /* make sure client_window is known from data->display */
    XSelectInput( data->display, client_window, ExposureMask );
}

static void client_window_events_disable( struct x11drv_win_data *data, Window client_window )
{
    XSelectInput( data->display, client_window, 0 );
    XFlush( data->display ); /* make sure XSelectInput doesn't use client_window after this point */
    XDeleteContext( data->display, client_window, winContext );
}

/**********************************************************************
 *		set_expose_background_suppressed
 *
 * Temporarily stop the X server from painting the window background over
 * areas that get exposed in a top-level's X window.
 *
 * Windows taking the default path in get_window_attributes() have
 * background_pixel = 0, i.e. opaque black, and the server fills any exposed
 * area with it before the client can repaint.  Taking a client window off the
 * screen exposes everything it covered - for a GL/D3D top-level that is the
 * entire client area - so the whole window flashes black for a frame until the
 * new content arrives.  Callers wrap the requests that do this, so that the
 * server leaves the previously drawn content in place instead.
 *
 * This must stay a short bracket around those requests, never a permanent
 * state: the background is what keeps a window that is being resized larger
 * from showing stale screen content in the newly revealed area.
 */
void set_expose_background_suppressed( HWND hwnd, BOOL suppress )
{
    struct x11drv_win_data *data;

    if (!(data = get_win_data( hwnd ))) return;

    if (data->whole_window && data->black_expose_bg)
    {
        TRACE( "%p/%lx %s expose background\n", hwnd, data->whole_window,
               suppress ? "suppressing" : "restoring" );
        if (suppress) XSetWindowBackgroundPixmap( gdi_display, data->whole_window, None );
        else XSetWindowBackground( gdi_display, data->whole_window, 0 );
    }

    release_win_data( data );
}


/**********************************************************************
 *		detach_client_window
 */
void detach_client_window( struct x11drv_win_data *data, Window client_window )
{
    if (data->client_window != client_window || !client_window) return;

    TRACE( "%p/%lx detaching client window %lx\n", data->hwnd, data->whole_window, client_window );

    if (data->whole_window)
    {
        client_window_events_disable( data, client_window );

        /* Reparenting the client window away exposes its rectangle in whole_window,
         * and the server fills the exposed area with the black window background
         * before anybody repaints it.  Drop the background for this request so it
         * leaves the previously drawn content in place instead, and restore it right
         * after - a window resized larger needs the background, its newly revealed
         * area has never held any content.
         *
         * client_surface_update_offscreen() already brackets its whole transition,
         * but that bracket alone measurably does not cover this reparent, so keep
         * this one: without it the black frame comes back (issue 128). */
        if (data->black_expose_bg) XSetWindowBackgroundPixmap( gdi_display, data->whole_window, None );
        XReparentWindow( gdi_display, client_window, get_dummy_parent(), 0, 0 );
        if (data->black_expose_bg) XSetWindowBackground( gdi_display, data->whole_window, 0 );
    }

    data->client_window = 0;
}


/**********************************************************************
 *             attach_client_window
 */
void attach_client_window( struct x11drv_win_data *data, Window client_window )
{
    if (data->client_window == client_window || !client_window) return;

    TRACE( "%p/%lx attaching client window %lx\n", data->hwnd, data->whole_window, client_window );

    detach_client_window( data, data->client_window );

    if (data->whole_window)
    {
        client_window_events_enable( data, client_window );
        XReparentWindow( gdi_display, client_window, data->whole_window, data->rects.client.left - data->rects.visible.left,
                         data->rects.client.top - data->rects.visible.top );
    }

    data->client_window = client_window;
}


/**********************************************************************
 *      destroy_client_window
 */
void destroy_client_window( HWND hwnd, Window client_window )
{
    struct x11drv_win_data *data;

    TRACE( "%p destroying client window %lx\n", hwnd, client_window );

    if ((data = get_win_data( hwnd )))
    {
        if (data->client_window == client_window)
        {
            if (data->whole_window) client_window_events_disable( data, client_window );
            data->client_window = 0;
        }
        release_win_data( data );
    }

    XDestroyWindow( gdi_display, client_window );
}


/**********************************************************************
 *		create_client_window
 */
Window create_client_window( HWND hwnd, RECT client_rect, const XVisualInfo *visual, Colormap colormap,
                             BOOL offscreen )
{
    struct x11drv_win_data *data = get_win_data( hwnd ), dummy = {0};
    XSetWindowAttributes attr;
    Window parent, ret;
    int x, y, cx, cy;

    if (!data) data = &dummy; /* use a dummy window data for HWND_MESSAGE and foreign windows, to create an offscreen client window */

    /* A client window that is going to render offscreen never belongs under the
     * whole window: client_surface_update_offscreen() reparents it away as soon
     * as it looks at it.  Until then it sits attached, and an attached client
     * window is what makes X11DRV_CreateWindowSurface() hand the top-level over
     * to direct drawing - the window surface is dropped, and with it the surface
     * region that keeps the parent's background erase out of the client rects of
     * its pixel-format children.  Detaching the window then exposes the area it
     * covered, and the repaint of the whole tree that follows goes straight to
     * the X window, erase included: the children lose their content until they
     * present again (SynthEdit's MDI canvases while WPF recreates its D3D9
     * swapchain during a resize).  Create the window where it is going to stay. */
    if (offscreen) parent = get_dummy_parent();
    else
    {
        detach_client_window( data, data->client_window );
        parent = data->whole_window ? data->whole_window : get_dummy_parent();
    }

    attr.colormap = colormap;
    attr.bit_gravity = NorthWestGravity;
    attr.win_gravity = NorthWestGravity;
    attr.backing_store = NotUseful;
    attr.border_pixel = 0;

    x = client_rect.left;
    y = client_rect.top;
    cx = min( max( 1, client_rect.right - client_rect.left ), 65535 );
    cy = min( max( 1, client_rect.bottom - client_rect.top ), 65535 );

    XSync( gdi_display, False ); /* make sure whole_window is known from gdi_display */
    ret = XCreateWindow( gdi_display, parent, x, y, cx, cy, 0, visual->depth, InputOutput,
                         visual->visual, CWBitGravity | CWWinGravity |
                         CWBackingStore | CWColormap | CWBorderPixel, &attr );
    if (ret)
    {
        XMapWindow( gdi_display, ret );
        if (!offscreen)
        {
            data->client_window = ret;
            if (data->whole_window)
            {
                XFlush( gdi_display ); /* make sure client_window is created for XSelectInput */
                client_window_events_enable( data, ret );
            }
        }
        TRACE( "%p xwin %lx/%lx offscreen %u\n", data->hwnd, data->whole_window, ret, offscreen );
    }

    if (data != &dummy) release_win_data( data );
    return ret;
}


/* dwmapi records DwmExtendFrameIntoClientArea( margins = -1 ) as this property,
 * see update_window_argb_visual(). */
static const WCHAR dwm_glass_prop[] = {'_','_','w','i','n','e','_','d','w','m','_','g','l','a','s','s',0};

/**********************************************************************
 *		create_whole_window
 *
 * Create the whole X window for a given window
 */
static void create_whole_window( struct x11drv_win_data *data )
{
    int cx, cy, mask;
    XSetWindowAttributes attr;
    WCHAR text[1024];
    COLORREF key;
    BYTE alpha;
    DWORD layered_flags;
    HRGN win_rgn;
    POINT pos;

    if ((win_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0 )) &&
        NtUserGetWindowRgnEx( data->hwnd, win_rgn, 0 ) == ERROR)
    {
        NtGdiDeleteObjectApp( win_rgn );
        win_rgn = 0;
    }
    data->shaped = (win_rgn != 0);

    /* Pick the alpha capable visual up front when the window has already asked for
     * glass.  update_window_argb_visual() would otherwise do it later, and
     * set_window_visual() implements that by destroying and re-creating the X
     * window.  Landing in the middle of a drag, that leaves the window gone for
     * over a second - measured 27 of 80 samples without a drag window at all,
     * which is what the remaining flicker of issue 250 turned out to be.  The end
     * state is the same visual either way; deciding here only skips the
     * transition. */
    if (!data->embedded && !data->wants_argb && argb_visual.visualid
            && get_marker_prop( data->hwnd, dwm_glass_prop ))
    {
        TRACE( "window %p asked for DWM glass before creation, using an ARGB visual\n", data->hwnd );
        data->wants_argb = 1;
        data->dwm_alpha = 1;
        data->vis = argb_visual;
        data->use_alpha = TRUE;
    }

    if (data->vis.visualid != default_visual.visualid)
        data->whole_colormap = XCreateColormap( data->display, root_window, data->vis.visual, AllocNone );

    data->managed = is_window_managed( data->hwnd, SWP_NOACTIVATE, FALSE );
    mask = get_window_attributes( data, &attr ) | CWOverrideRedirect;
    attr.override_redirect = !data->managed;

    if (!(cx = data->rects.visible.right - data->rects.visible.left)) cx = 1;
    else if (cx > 65535) cx = 65535;
    if (!(cy = data->rects.visible.bottom - data->rects.visible.top)) cy = 1;
    else if (cy > 65535) cy = 65535;

    pos = virtual_screen_to_root( data->rects.visible.left, data->rects.visible.top );
    data->whole_window = XCreateWindow( data->display, root_window, pos.x, pos.y,
                                        cx, cy, 0, data->vis.depth, InputOutput,
                                        data->vis.visual, mask, &attr );
    if (!data->whole_window) goto done;
    SetRect( &data->current_state.rect, pos.x, pos.y, pos.x + cx, pos.y + cy );
    data->pending_state.rect = data->current_state.rect;
    data->desired_state.rect = data->current_state.rect;

    x11drv_xinput2_enable( data->display, data->whole_window );
    set_initial_wm_hints( data->display, data->whole_window );
    set_wm_hints( data );

    XSaveContext( data->display, data->whole_window, winContext, (char *)data->hwnd );
    NtUserSetProp( data->hwnd, whole_window_prop, (HANDLE)data->whole_window );
    NtUserSetProp( data->hwnd, visual_id_prop, (HANDLE)(ULONG_PTR)data->vis.visualid );

    /* set the window text */
    if (!NtUserInternalGetWindowText( data->hwnd, text, ARRAY_SIZE( text ))) text[0] = 0;
    sync_window_text( data->display, data->whole_window, text );

    /* set the window region */
    if (IsRectEmpty( &data->rects.window )) sync_empty_window_shape( data, NULL );
    else if (win_rgn) sync_window_region( data, win_rgn );

    /* set the window opacity */
    if (!NtUserGetLayeredWindowAttributes( data->hwnd, &key, &alpha, &layered_flags )) layered_flags = 0;
    sync_window_opacity( data->display, data->whole_window, alpha, layered_flags );
    sync_window_input_shape( data );

    /* give the window a visible default arrow cursor so that windows which
       never set a cursor of their own (e.g. cross-process embedded WebView2
       surfaces) don't end up blank once WM reparenting breaks the X11 cursor
       inheritance to the owner window */
    XDefineCursor( data->display, data->whole_window, get_default_cursor() );

    XFlush( data->display );  /* make sure the window exists before we start painting to it */

done:
    if (win_rgn) NtGdiDeleteObjectApp( win_rgn );
}


/**********************************************************************
 *		destroy_whole_window
 *
 * Destroy the whole X window for a given window.
 */
static void destroy_whole_window( struct x11drv_win_data *data, BOOL already_destroyed )
{
    TRACE( "win %p xwin %lx/%lx\n", data->hwnd, data->whole_window, data->client_window );

    if (!data->whole_window)
    {
        if (data->embedded) return;
    }
    else
    {
        if (!already_destroyed) detach_client_window( data, data->client_window );
        else if (data->client_window) client_window_events_disable( data, data->client_window );
        XDeleteContext( data->display, data->whole_window, winContext );
        if (!already_destroyed)
        {
            XSync( gdi_display, False ); /* make sure XReparentWindow requests have completed before destroying whole_window */
            XDestroyWindow( data->display, data->whole_window );
        }
    }
    if (data->whole_colormap) XFreeColormap( data->display, data->whole_colormap );
    data->whole_window = data->client_window = 0;
    data->whole_colormap = 0;
    data->managed = FALSE;

    memset( &data->desired_state, 0, sizeof(data->desired_state) );
    memset( &data->pending_state, 0, sizeof(data->pending_state) );
    memset( &data->current_state, 0, sizeof(data->current_state) );
    data->wm_state_serial = 0;
    data->net_wm_state_serial = 0;
    data->wm_hints_serial = 0;
    data->mwm_hints_serial = 0;
    data->wm_normal_hints_serial = 0;
    data->configure_serial = 0;
    data->net_wm_icon_serial = 0;
    data->wm_fullscreen = FALSE;
    data->wm_iconic = FALSE;
    data->wm_hidden = FALSE;
    data->fullscreen_dropped_serial = 0;
    data->reparenting = 0;

    if (data->xic)
    {
        XUnsetICFocus( data->xic );
        XDestroyIC( data->xic );
        data->xic = 0;
    }
    /* Outlook stops processing messages after destroying a dialog, so we need an explicit flush */
    XFlush( data->display );
    NtUserRemoveProp( data->hwnd, whole_window_prop );
    NtUserRemoveProp( data->hwnd, visual_id_prop );

    /* It's possible that we are in a different thread, when called from
     * set_window_visual, and about to recreate the window. In this case
     * just set a window flag to indicate the parent isn't valid and let
     * the thread eventually replace it with the proper one later on.
     */
    if (data->display != thread_init_display()) data->parent_invalid = 1;
    else if (data->parent)
    {
        host_window_release( data->parent );
        data->parent = NULL;
    }
}


/**********************************************************************
 *		set_window_visual
 *
 * Change the visual by destroying and recreating the X window if needed.
 */
void set_window_visual( struct x11drv_win_data *data, const XVisualInfo *vis, BOOL use_alpha )
{
    BOOL same_visual = (data->vis.visualid == vis->visualid);
    Window client_window = data->client_window;

    if (!data->use_alpha == !use_alpha && same_visual) return;
    data->use_alpha = use_alpha;

    if (same_visual) return;
    client_window = data->client_window;
    /* detach the client before re-creating whole_window */
    detach_client_window( data, client_window );
    destroy_whole_window( data, FALSE );
    data->vis = *vis;
    create_whole_window( data );
    /* attach the client back to the re-created whole_window */
    attach_client_window( data, client_window );
}


/**********************************************************************
 *              update_window_argb_visual
 *
 * Alpha capability is a property of the WINDOW, not a side effect of the last
 * API call that touched it.  DwmExtendFrameIntoClientArea( margins = -1 ) asks
 * for full glass, which on Windows makes the client area per-pixel alpha
 * capable and combines with an LWA_ALPHA constant opacity, and so does
 * DwmEnableBlurBehindWindow(), which Qt 6 calls for its transparent windows
 * (issue 779).  dwmapi records the
 * request as a window property; pick it up here and remember it in the window
 * data, so a later SetLayeredWindowAttributes cannot drop it again.
 *
 * The transition is one-way on purpose: set_window_visual() destroys and
 * re-creates the X window, which must not happen repeatedly while the window
 * is being dragged.  The bit is cleared in SetWindowStyle when WS_EX_LAYERED
 * changes, which is where layered attributes are reset anyway, and here once
 * the application has taken its request to the DWM back.
 */
void update_window_argb_visual( struct x11drv_win_data *data )
{
    if (data->dwm_alpha && !data->ulw_surface && !get_marker_prop( data->hwnd, dwm_glass_prop ))
    {
        TRACE( "window %p no longer asks for DWM glass\n", data->hwnd );
        data->dwm_alpha = 0;
        data->wants_argb = 0;
        set_window_visual( data, &default_visual, FALSE );
        return;
    }

    if (!data->wants_argb)
    {
        if (!get_marker_prop( data->hwnd, dwm_glass_prop )) return;
        TRACE( "window %p requested DWM glass, using an ARGB visual\n", data->hwnd );
        data->wants_argb = 1;
        data->dwm_alpha = 1;
    }

    if (!data->embedded && argb_visual.visualid) set_window_visual( data, &argb_visual, TRUE );
}


/*****************************************************************
 *		SetWindowText   (X11DRV.@)
 */
void X11DRV_SetWindowText( HWND hwnd, LPCWSTR text )
{
    Window win;

    if ((win = X11DRV_get_whole_window( hwnd )) && win != DefaultRootWindow(gdi_display))
    {
        Display *display = thread_init_display();
        sync_window_text( display, win, text );
        XFlush( display );
    }
}


/***********************************************************************
 *		SetWindowStyle   (X11DRV.@)
 *
 * Update the X state of a window to reflect a style change
 */
void X11DRV_SetWindowStyle( HWND hwnd, INT offset, STYLESTRUCT *style )
{
    struct x11drv_win_data *data;
    DWORD changed = style->styleNew ^ style->styleOld;
    BOOL flush = FALSE;

    if (hwnd == NtUserGetDesktopWindow()) return;
    if (!(data = get_win_data( hwnd ))) return;
    if (!data->whole_window) goto done;

    if (offset == GWL_STYLE && (changed & WS_DISABLED))
    {
        set_wm_hints( data );
        flush = TRUE;
    }

    if (offset == GWL_EXSTYLE)
    {
        if (changed & WS_EX_LAYERED) /* changing WS_EX_LAYERED resets attributes */
        {
            data->layered = FALSE;
            data->wants_argb = 0;
            data->dwm_alpha = 0;
            data->ulw_surface = 0;
            set_window_visual( data, &default_visual, FALSE );
            sync_window_opacity( data->display, data->whole_window, 0, 0 );
        }
        if (changed & WS_EX_TRANSPARENT) sync_window_style( data );
        flush = TRUE;
    }

    if (flush) XFlush( data->display );
done:
    release_win_data( data );
}


/***********************************************************************
 *		DestroyWindow   (X11DRV.@)
 */
void X11DRV_DestroyWindow( HWND hwnd )
{
    struct x11drv_thread_data *thread_data = x11drv_thread_data();
    struct x11drv_win_data *data;

    if (!(data = get_win_data( hwnd ))) return;

    update_zorder_transient( data, NULL );
    destroy_whole_window( data, FALSE );
    if (thread_data->last_focus == hwnd) thread_data->last_focus = 0;
    if (thread_data->last_xic_hwnd == hwnd) thread_data->last_xic_hwnd = 0;
    if (data->icon_pixmap) XFreePixmap( gdi_display, data->icon_pixmap );
    if (data->icon_mask) XFreePixmap( gdi_display, data->icon_mask );
    if (data->parent) host_window_release( data->parent );
    free( data->icon_bits );
    XDeleteContext( gdi_display, (XID)hwnd, win_data_context );
    release_win_data( data );
    free( data );
}


/***********************************************************************
 *		X11DRV_DestroyNotify
 */
BOOL X11DRV_DestroyNotify( HWND hwnd, XEvent *event )
{
    struct x11drv_win_data *data;
    BOOL embedded;

    if (!(data = get_win_data( hwnd ))) return FALSE;
    embedded = data->embedded;
    if (!embedded) FIXME( "window %p/%lx destroyed from the outside\n", hwnd, data->whole_window );

    destroy_whole_window( data, TRUE );
    release_win_data( data );
    if (embedded) send_message( hwnd, WM_CLOSE, 0, 0 );
    return TRUE;
}


/* initialize the desktop window id in the desktop manager process */
static BOOL create_desktop_win_data( Window win, HWND hwnd )
{
    struct x11drv_thread_data *thread_data = x11drv_thread_data();
    Display *display = thread_data->display;
    struct x11drv_win_data *data;

    if (!(data = alloc_win_data( display, hwnd ))) return FALSE;
    data->whole_window = win;
    window_set_managed( data, TRUE );
    NtUserSetProp( data->hwnd, whole_window_prop, (HANDLE)win );
    set_initial_wm_hints( display, win );
    if (is_desktop_fullscreen()) window_set_net_wm_state( data, (1 << NET_WM_STATE_FULLSCREEN) );
    release_win_data( data );
    if (thread_data->clip_window) XReparentWindow( display, thread_data->clip_window, win, 0, 0 );
    return TRUE;
}

/**********************************************************************
 *		SetDesktopWindow   (X11DRV.@)
 */
void X11DRV_SetDesktopWindow( HWND hwnd )
{
    unsigned int width, height;

    /* retrieve the real size of the desktop */
    SERVER_START_REQ( get_window_rectangles )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->relative = COORDS_CLIENT;
        wine_server_call( req );
        width  = reply->window.right;
        height = reply->window.bottom;
    }
    SERVER_END_REQ;

    if (!width && !height)  /* not initialized yet */
    {
        RECT rect = NtUserGetVirtualScreenRect( MDT_DEFAULT );

        /* Other processes use a non-empty desktop size as the signal that the
         * desktop window is ready, and then look up the X11 window on the
         * property. Publish the property first, or a process starting in
         * between would see the size without the property and silently keep
         * using the root window, ending up outside of the virtual desktop. */
        if (is_virtual_desktop()) NtUserSetProp( hwnd, whole_window_prop, (HANDLE)root_window );

        SERVER_START_REQ( set_window_pos )
        {
            req->handle        = wine_server_user_handle( hwnd );
            req->previous      = 0;
            req->swp_flags     = SWP_NOZORDER;
            req->window        = wine_server_rectangle( rect );
            req->client        = req->window;
            wine_server_call( req );
        }
        SERVER_END_REQ;

        if (!is_virtual_desktop()) return;
        if (!create_desktop_win_data( root_window, hwnd ))
        {
            ERR( "Failed to create virtual desktop window data\n" );
            NtUserRemoveProp( hwnd, whole_window_prop );
            root_window = DefaultRootWindow( gdi_display );
        }
    }
    else
    {
        Window win = (Window)NtUserGetProp( hwnd, whole_window_prop );
        if (win && win != root_window) X11DRV_init_desktop( win );
    }
}


#define WM_WINE_NOTIFY_ACTIVITY WM_USER
#define WM_WINE_DELETE_TAB      (WM_USER + 1)
#define WM_WINE_ADD_TAB         (WM_USER + 2)

/**********************************************************************
 *           DesktopWindowProc   (X11DRV.@)
 */
LRESULT X11DRV_DesktopWindowProc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_WINE_NOTIFY_ACTIVITY:
    {
        static ULONG last = 0;
        ULONG now = NtGetTickCount();
        /* calling XResetScreenSaver too often can cause performance
         * problems, so throttle it */
        if (now > last + 5000)
        {
            XResetScreenSaver( gdi_display );
            XFlush( gdi_display );
            last = now;
        }
        break;
    }
    case WM_WINE_DELETE_TAB:
        send_notify_message( (HWND)wp, WM_X11DRV_DELETE_TAB, 0, 0 );
        break;
    case WM_WINE_ADD_TAB:
        send_notify_message( (HWND)wp, WM_X11DRV_ADD_TAB, 0, 0 );
        break;
    }
    return NtUserMessageCall( hwnd, msg, wp, lp, 0, NtUserDefWindowProc, FALSE );
}

/**********************************************************************
 *		CreateWindow   (X11DRV.@)
 */
BOOL X11DRV_CreateWindow( HWND hwnd )
{
    if (hwnd == NtUserGetDesktopWindow())
    {
        struct x11drv_thread_data *data = x11drv_init_thread_data();
        XSetWindowAttributes attr;

        /* create the cursor clipping window */
        attr.override_redirect = TRUE;
        attr.event_mask = StructureNotifyMask | FocusChangeMask;
        data->clip_window = XCreateWindow( data->display, root_window, 0, 0, 1, 1, 0, 0,
                                           InputOnly, default_visual.visual,
                                           CWOverrideRedirect | CWEventMask, &attr );
        XFlush( data->display );
        NtUserSetProp( hwnd, clip_window_prop, (HANDLE)data->clip_window );
        X11DRV_DisplayDevices_RegisterEventHandlers();
    }
    return TRUE;
}


/***********************************************************************
 *		get_win_data
 *
 * Lock and return the X11 data structure associated with a window.
 * This takes the global win_data_mutex; despite the get/release naming
 * there is no per-window refcounting.
 */
struct x11drv_win_data *get_win_data( HWND hwnd )
{
    char *data;

    if (!hwnd) return NULL;
    pthread_mutex_lock( &win_data_mutex );
    if (!XFindContext( gdi_display, (XID)hwnd, win_data_context, &data ))
        return (struct x11drv_win_data *)data;
    pthread_mutex_unlock( &win_data_mutex );
    return NULL;
}


/***********************************************************************
 *		release_win_data
 *
 * Release the data returned by get_win_data.
 */
void release_win_data( struct x11drv_win_data *data )
{
    if (data) pthread_mutex_unlock( &win_data_mutex );
}

/* update the whole window parent host window, must be called from the window's owner thread */
void set_window_parent( struct x11drv_win_data *data, Window parent )
{
    if (!data->whole_window) return; /* only keep track of parent if we have a toplevel */
    TRACE( "window %p/%lx, parent %lx\n", data->hwnd, data->whole_window, parent );
    host_window_reparent( &data->parent, parent, data->whole_window );
    if (data->parent)
    {
        RECT rect = data->rects.visible;
        OffsetRect( &rect, -rect.left, -rect.top );
        host_window_configure_child( data->parent, data->whole_window, rect, FALSE );
    }
    data->parent_invalid = 0;
}


/***********************************************************************
 *		X11DRV_create_win_data
 *
 * Create an X11 data window structure for an existing window.
 */
static struct x11drv_win_data *X11DRV_create_win_data( HWND hwnd, const struct window_rects *rects )
{
    Display *display;
    struct x11drv_win_data *data;
    HWND parent;

    if (!(parent = NtUserGetAncestor( hwnd, GA_PARENT ))) return NULL;  /* desktop */

    /* don't create win data for HWND_MESSAGE windows */
    if (parent != NtUserGetDesktopWindow() && !NtUserGetAncestor( parent, GA_PARENT )) return NULL;

    if (NtUserGetWindowThread( hwnd, NULL ) != GetCurrentThreadId()) return NULL;

    display = thread_init_display();
    init_clip_window();  /* make sure the clip window is initialized in this thread */

    if (!(data = alloc_win_data( display, hwnd ))) return NULL;
    data->rects = *rects;

    if (parent == NtUserGetDesktopWindow())
    {
        create_whole_window( data );
        TRACE( "win %p/%lx window %s whole %s client %s\n",
               hwnd, data->whole_window, wine_dbgstr_rect( &data->rects.window ),
               wine_dbgstr_rect( &data->rects.visible ), wine_dbgstr_rect( &data->rects.client ));
    }
    return data;
}


/***********************************************************************
 *              SystrayDockInit   (X11DRV.@)
 */
void X11DRV_SystrayDockInit( HWND hwnd )
{
    Display *display;

    if (is_virtual_desktop()) return;

    systray_hwnd = hwnd;
    display = thread_init_display();
    if (DefaultScreen( display ) == 0)
        systray_atom = x11drv_atom(_NET_SYSTEM_TRAY_S0);
    else
    {
        char systray_buffer[29]; /* strlen(_NET_SYSTEM_TRAY_S4294967295)+1 */
        sprintf( systray_buffer, "_NET_SYSTEM_TRAY_S%u", DefaultScreen( display ) );
        systray_atom = XInternAtom( display, systray_buffer, False );
    }
    XSelectInput( display, root_window, StructureNotifyMask | PropertyChangeMask );
    XFlush( display );
}


/***********************************************************************
 *              SystrayDockClear   (X11DRV.@)
 */
void X11DRV_SystrayDockClear( HWND hwnd )
{
    Window win = X11DRV_get_whole_window( hwnd );
    if (win) XClearArea( gdi_display, win, 0, 0, 0, 0, True );
}


/***********************************************************************
 *              SystrayDockRemove   (X11DRV.@)
 */
BOOL X11DRV_SystrayDockRemove( HWND hwnd )
{
    struct x11drv_win_data *data;
    BOOL ret = FALSE;

    if ((data = get_win_data( hwnd )))
    {
        if ((ret = data->embedded))
        {
            window_set_wm_state( data, WithdrawnState, FALSE );
            XFlush( data->display );
        }
        release_win_data( data );
    }

    return ret;
}


/* find the X11 window owner the system tray selection */
static Window get_systray_selection_owner( Display *display )
{
    return XGetSelectionOwner( display, systray_atom );
}


static void get_systray_visual_info( Display *display, Window systray_window, XVisualInfo *info )
{
    XVisualInfo *list, template;
    VisualID *visual_id;
    Atom type;
    int format, num;
    unsigned long count, remaining;

    *info = default_visual;
    if (XGetWindowProperty( display, systray_window, x11drv_atom(_NET_SYSTEM_TRAY_VISUAL), 0,
                            65536/sizeof(CARD32), False, XA_VISUALID, &type, &format, &count,
                            &remaining, (unsigned char **)&visual_id ))
        return;

    if (type == XA_VISUALID && format == 32)
    {
        template.visualid = visual_id[0];
        if ((list = XGetVisualInfo( display, VisualIDMask, &template, &num )))
        {
            *info = list[0];
            TRACE_(systray)( "systray window %lx got visual %lx\n", systray_window, info->visualid );
            XFree( list );
        }
    }
    XFree( visual_id );
}


/***********************************************************************
 *              SystrayDockInsert   (X11DRV.@)
 */
BOOL X11DRV_SystrayDockInsert( HWND hwnd, UINT cx, UINT cy, void *icon )
{
    Display *display = thread_init_display();
    Window systray_window, window;
    XEvent ev;
    XVisualInfo visual;
    struct x11drv_win_data *data;

    if (!(systray_window = get_systray_selection_owner( display ))) return FALSE;

    get_systray_visual_info( display, systray_window, &visual );

    if (!(data = get_win_data( hwnd ))) return FALSE;
    set_window_visual( data, &visual, TRUE );
    make_window_embedded( data );
    window = data->whole_window;
    release_win_data( data );

    NtUserSetWindowPos( hwnd, NULL, 0, 0, 0, 0, SWP_NOSIZE|SWP_NOZORDER );
    NtUserShowWindow( hwnd, SW_SHOWNA );

    TRACE_(systray)( "icon window %p/%lx\n", hwnd, window );

    /* send the docking request message */
    ev.xclient.type = ClientMessage;
    ev.xclient.window = systray_window;
    ev.xclient.message_type = x11drv_atom( _NET_SYSTEM_TRAY_OPCODE );
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = CurrentTime;
    ev.xclient.data.l[1] = SYSTEM_TRAY_REQUEST_DOCK;
    ev.xclient.data.l[2] = window;
    ev.xclient.data.l[3] = 0;
    ev.xclient.data.l[4] = 0;
    XSendEvent( display, systray_window, False, NoEventMask, &ev );
    XFlush( display );

    return TRUE;
}


/***********************************************************************
 *		X11DRV_get_whole_window
 *
 * Return the X window associated with the full area of a window
 */
Window X11DRV_get_whole_window( HWND hwnd )
{
    struct x11drv_win_data *data = get_win_data( hwnd );
    Window ret;

    if (!data)
    {
        if (hwnd == NtUserGetDesktopWindow()) return root_window;
        return (Window)NtUserGetProp( hwnd, whole_window_prop );
    }
    ret = data->whole_window;
    release_win_data( data );
    return ret;
}


/***********************************************************************
 *		X11DRV_GetDC   (X11DRV.@)
 */
void X11DRV_GetDC( HDC hdc, HWND hwnd, HWND top, const RECT *win_rect,
                   const RECT *top_rect, DWORD flags )
{
    struct x11drv_escape_set_drawable escape;
    struct x11drv_win_data *data;
    int offset;

    escape.code = X11DRV_SET_DRAWABLE;
    escape.mode = IncludeInferiors;
    escape.drawable = 0;

    escape.dc_rect.left         = win_rect->left - top_rect->left;
    escape.dc_rect.top          = win_rect->top - top_rect->top;
    escape.dc_rect.right        = win_rect->right - top_rect->left;
    escape.dc_rect.bottom       = win_rect->bottom - top_rect->top;

    if ((data = get_win_data( top )))
    {
        escape.drawable = data->whole_window;
        escape.visual = data->vis;

        if ((offset = data->rects.window.left - data->rects.visible.left) > 0)
            OffsetRect( &escape.dc_rect, offset, 0 );
        if ((offset = data->rects.window.top - data->rects.visible.top) > 0)
            OffsetRect( &escape.dc_rect, 0, offset );

        /* special case: when repainting the root window, clip out top-level windows */
        if (top == hwnd && data->whole_window == root_window) escape.mode = ClipByChildren;
        release_win_data( data );
    }
    else
    {
        /* The top level belongs to another process; its X window was published
         * on whole_window_prop together with the id of the visual it was created
         * with.  Resolve that id instead of assuming the default visual: the
         * xrender picture format follows the DC's visual, and a format whose
         * depth differs from the drawable's makes XRenderCreatePicture fail with
         * BadMatch, a fatal X error.  WebView2's GPU process presents a
         * DirectComposition swapchain into its "Intermediate D3D Window", a
         * child of the browser process's tooltip top level, and that top level
         * carries a depth-32 ARGB visual (WS_EX_NOREDIRECTIONBITMAP); with the
         * depth-24 default format the GDI present's StretchBlt killed the GPU
         * process on the first tooltip.  XGetVisualInfo on a visual id is a
         * client-side lookup, no round trip. */
        VisualID visualid = (VisualID)(ULONG_PTR)NtUserGetProp( top, visual_id_prop );

        escape.drawable = X11DRV_get_whole_window( top );
        escape.visual = default_visual;
        if (visualid && visualid != default_visual.visualid)
        {
            XVisualInfo template = { .visualid = visualid };
            XVisualInfo *info;
            int count;

            if ((info = XGetVisualInfo( gdi_display, VisualIDMask, &template, &count )))
            {
                escape.visual = *info;
                XFree( info );
            }
            else WARN( "visual %lx of foreign top level %p not found, using the default\n", visualid, top );
        }
    }

    if (!escape.drawable) return; /* don't create a GC for foreign windows */
    NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(escape), (LPSTR)&escape, 0, NULL );
}


/***********************************************************************
 *		X11DRV_ReleaseDC  (X11DRV.@)
 */
void X11DRV_ReleaseDC( HWND hwnd, HDC hdc )
{
    struct x11drv_escape_set_drawable escape;

    escape.code = X11DRV_SET_DRAWABLE;
    escape.drawable = root_window;
    escape.mode = IncludeInferiors;
    escape.dc_rect = NtUserGetVirtualScreenRect( MDT_DEFAULT );
    OffsetRect( &escape.dc_rect, -2 * escape.dc_rect.left, -2 * escape.dc_rect.top );
    /* The DC is parked on the root window, which uses the default (depth-24)
     * visual.  Set it explicitly: escape.visual is otherwise left uninitialized
     * (stack garbage), and xrenderdrv_ExtEscape treats a non-NULL visual as a
     * real format to match.  Garbage that still matches the previous (possibly
     * depth-32) format would make the next XRenderCreatePicture on the root
     * drawable fail with BadMatch, a fatal X error. */
    escape.visual = default_visual;
    NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(escape), (LPSTR)&escape, 0, NULL );
}


/*************************************************************************
 *		ScrollDC   (X11DRV.@)
 */
BOOL X11DRV_ScrollDC( HDC hdc, INT dx, INT dy, HRGN update )
{
    RECT rect;
    BOOL ret;
    HRGN expose_rgn = 0;

    NtGdiGetAppClipBox( hdc, &rect );

    if (update)
    {
        INT code = X11DRV_START_EXPOSURES;
        NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(code), (LPSTR)&code, 0, NULL );

        ret = NtGdiBitBlt( hdc, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                           hdc, rect.left - dx, rect.top - dy, SRCCOPY, 0, 0 );

        code = X11DRV_END_EXPOSURES;
        NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(code), (LPSTR)&code,
                        sizeof(expose_rgn), (LPSTR)&expose_rgn );
        if (expose_rgn)
        {
            NtGdiCombineRgn( update, update, expose_rgn, RGN_OR );
            NtGdiDeleteObjectApp( expose_rgn );
        }
    }
    else ret = NtGdiBitBlt( hdc, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                            hdc, rect.left - dx, rect.top - dy, SRCCOPY, 0, 0 );

    return ret;
}


/***********************************************************************
 *		SetCapture  (X11DRV.@)
 */
void X11DRV_SetCapture( HWND hwnd, UINT flags, HWND previous )
{
    struct x11drv_thread_data *thread_data = x11drv_thread_data();
    struct x11drv_win_data *data;

    TRACE( "hwnd %p, flags %#x, previous %p\n", hwnd, flags, previous );

    if (!(flags & (GUI_INMOVESIZE | GUI_INMENUMODE))) return;

    if (hwnd)
    {
        if (!(data = get_win_data( hwnd ))) return;
        if (data->whole_window)
        {
            XGrabPointer( data->display, data->whole_window, False,
                          PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                          GrabModeAsync, GrabModeAsync, None, None, CurrentTime );
            XFlush( data->display );
            thread_data->grab_hwnd = data->hwnd;
        }
        release_win_data( data );
    }
    else if (previous)  /* release capture */
    {
        thread_data->grab_hwnd = NULL;
        if (!(data = get_win_data( previous ))) return;
        XUngrabPointer( data->display, CurrentTime );
        XFlush( data->display );
        release_win_data( data );
    }
}


/*****************************************************************
 *		SetParent   (X11DRV.@)
 */
void X11DRV_SetParent( HWND hwnd, HWND parent, HWND old_parent )
{
    struct x11drv_win_data *data;

    if (parent == old_parent) return;
    if (!(data = get_win_data( hwnd ))) return;
    if (data->embedded) goto done;

    if (parent != NtUserGetDesktopWindow()) /* a child window */
    {
        if (old_parent == NtUserGetDesktopWindow())
        {
            /* destroy the old X windows */
            destroy_whole_window( data, FALSE );
        }
    }
    else  /* new top level window */
    {
        create_whole_window( data );
    }
done:
    release_win_data( data );
}


/***********************************************************************
 *		WindowPosChanging   (X11DRV.@)
 */
BOOL X11DRV_WindowPosChanging( HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects )
{
    struct x11drv_win_data *data = get_win_data( hwnd );
    BOOL ret = FALSE;

    TRACE( "hwnd %p, swp_flags %#x, shaped %u, rects %s\n", hwnd, swp_flags, shaped, debugstr_window_rects( rects ) );

    if (!data && !(data = X11DRV_create_win_data( hwnd, rects ))) return FALSE; /* use default surface */
    data->shaped = shaped;

    ret = !!data->whole_window; /* use default surface if we don't have a window */
    release_win_data( data );

    return ret;
}

/***********************************************************************
 *      MoveWindowBits   (X11DRV.@)
 */
void X11DRV_MoveWindowBits( HWND hwnd, const struct window_rects *old_rects,
                            const struct window_rects *new_rects, const RECT *valid_rects )
{
    struct x11drv_win_data *data;
    Window window;

    if (!(data = get_win_data( hwnd ))) return;
    window = data->whole_window;
    release_win_data( data );

    /* if all that happened is that the whole window moved, copy everything */
    if (EqualRect( &valid_rects[0], &new_rects->window ) && EqualRect( &valid_rects[1], &old_rects->window ))
    {
        /* if we have an X window the bits will be moved by the X server */
        if (!window && (valid_rects[0].left - valid_rects[1].left || valid_rects[0].top - valid_rects[1].top))
            move_window_bits( hwnd, 0, old_rects, new_rects, valid_rects );
    }
    else
    {
        move_window_bits( hwnd, window, old_rects, new_rects, valid_rects );
    }
}

/***********************************************************************
 *      GetWindowStyleMasks   (X11DRV.@)
 */
BOOL X11DRV_GetWindowStyleMasks( HWND hwnd, UINT style, UINT ex_style, UINT *style_mask, UINT *ex_style_mask )
{
    unsigned long decor = get_mwm_decorations_for_style( style, ex_style );
    struct x11drv_win_data *data;

    if ((data = get_win_data( hwnd )))
    {
        if (!data->managed) decor = 0;
        release_win_data( data );
    }

    *style_mask = *ex_style_mask = 0;
    if (decor & MWM_DECOR_TITLE)
    {
        *style_mask |= WS_CAPTION;
        /* tool windows have the smaller caption, strip that one */
        *ex_style_mask |= WS_EX_TOOLWINDOW;
    }
    if (decor & MWM_DECOR_BORDER)
    {
        *style_mask |= WS_DLGFRAME | WS_THICKFRAME;
        *ex_style_mask |= WS_EX_DLGMODALFRAME;
    }

    return TRUE;
}


static BOOL get_desired_wm_state( DWORD style, const struct window_rects *rects )
{
    if (style & WS_VISIBLE)
    {
        if (style & WS_MINIMIZE) return IconicState;
        if (is_window_rect_mapped( &rects->window )) return NormalState;
    }
    return WithdrawnState;
}


/***********************************************************************
 *		WindowPosChanged   (X11DRV.@)
 */
void X11DRV_WindowPosChanged( HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                              const struct window_rects *new_rects, struct window_surface *surface )
{
    struct x11drv_win_data *data;
    UINT ex_style = NtUserGetWindowLongW( hwnd, GWL_EXSTYLE ), new_style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
    struct window_rects old_rects;
    BOOL is_managed, was_fullscreen, activate = !(swp_flags & SWP_NOACTIVATE), fullscreen = !!(swp_flags & WINE_SWP_FULLSCREEN);
    UINT wm_state;

    if ((is_managed = is_window_managed( hwnd, swp_flags, fullscreen ))) make_owner_managed( hwnd );

    if (!(data = get_win_data( hwnd ))) return;
    if (is_managed) window_set_managed( data, TRUE );

    old_rects = data->rects;
    was_fullscreen = data->is_fullscreen;
    if (!(new_style & WS_MINIMIZE) || is_virtual_desktop()) data->rects = *new_rects;
    data->is_fullscreen = fullscreen;
    data->is_resizable = !!(swp_flags & WINE_SWP_RESIZABLE);

    TRACE( "win %p/%lx new_rects %s style %08x flags %08x\n", hwnd, data->whole_window,
           debugstr_window_rects(new_rects), new_style, swp_flags );

    /* A window manager is free to silently ignore a _NET_WM_STATE request: KWin
     * for instance keeps _NET_WM_STATE_MAXIMIZED_VERT/HORZ set while a window is
     * fullscreen, so the request to remove it that we send when entering
     * fullscreen never changes the property and no PropertyNotify is generated.
     * The request then stays pending forever and net_wm_state_serial blocks every
     * later _NET_WM_STATE, config and _MOTIF_WM_HINTS update, leaving the window
     * fullscreen-sized and undecorated when the application leaves fullscreen
     * again (e.g. Ableton Live 12 on the second F11).  A fullscreen transition
     * makes the pending request obsolete, so drop it and resync from the state
     * the window manager actually reports. */
    if (data->net_wm_state_serial && was_fullscreen != data->is_fullscreen &&
        data->pending_state.net_wm_state != data->current_state.net_wm_state)
    {
        WARN( "win %p/%lx dropping unacknowledged _NET_WM_STATE %#x/%lu, resyncing to %#x\n",
              hwnd, data->whole_window, data->pending_state.net_wm_state,
              data->net_wm_state_serial, data->current_state.net_wm_state );
        /* the window manager may still act on the request: a fullscreen state that shows up at
         * or after its serial is ours, not the window manager's own */
        if ((data->pending_state.net_wm_state & ~data->current_state.net_wm_state) & (1 << NET_WM_STATE_FULLSCREEN))
            data->fullscreen_dropped_serial = data->net_wm_state_serial;
        data->net_wm_state_serial = 0;
        data->pending_state.net_wm_state = data->current_state.net_wm_state;
    }

    /* visible windows are only hidden after SWP_HIDEWINDOW is used */
    if (data->desired_state.wm_state != WithdrawnState && !(new_style & WS_VISIBLE) &&
        !(swp_flags & SWP_HIDEWINDOW))
    {
        WARN( "win %p/%lx not yet hidden, delaying unmapping\n", hwnd, data->whole_window );
        new_style |= WS_VISIBLE;
    }

    /* layered windows are mapped only once their attributes are set */
    if (data->desired_state.wm_state == WithdrawnState && (new_style & WS_VISIBLE) &&
        (ex_style & WS_EX_LAYERED) && !data->layered && !IsRectEmpty( &new_rects->window ))
    {
        WARN( "win %p/%lx is layered, delaying mapping\n", hwnd, data->whole_window );
        new_style &= ~WS_VISIBLE;
    }

    XFlush( gdi_display );  /* make sure painting is done before we move the window */

    if (!data->whole_window)
    {
        release_win_data( data );
        return;
    }

    /* don't change position if we are about to minimize or maximize a managed window */
    if (!(data->managed && (swp_flags & SWP_STATECHANGED) && (new_style & (WS_MINIMIZE|WS_MAXIMIZE))))
    {
        sync_window_position( data, swp_flags, &old_rects );
#ifdef HAVE_LIBXSHAPE
        if (IsRectEmpty( &old_rects.window ) != IsRectEmpty( &new_rects->window ))
            sync_empty_window_shape( data, surface );
        if (data->shaped)
        {
            int old_x_offset = old_rects.window.left - old_rects.visible.left;
            int old_y_offset = old_rects.window.top - old_rects.visible.top;
            int new_x_offset = new_rects->window.left - new_rects->visible.left;
            int new_y_offset = new_rects->window.top - new_rects->visible.top;
            if (old_x_offset != new_x_offset || old_y_offset != new_y_offset)
                XShapeOffsetShape( data->display, data->whole_window, ShapeBounding,
                                   new_x_offset - old_x_offset, new_y_offset - old_y_offset );
        }
#endif
    }

    /* a hidden window keeps no tool window transient for itself */
    if (!(new_style & WS_VISIBLE)) update_zorder_transient( data, NULL );
    wm_state = get_desired_wm_state( new_style, new_rects );
    /* The window manager has restored the window and the window has not handled that yet.  A position
     * change in between is not a request to minimize it again. */
    if (wm_state == IconicState && data->wm_restored && !data->wm_state_serial && !(swp_flags & SWP_STATECHANGED))
        TRACE( "window %p/%lx is being restored by the window manager, not iconifying\n", hwnd, data->whole_window );
    else
    {
        data->wm_restored = FALSE;
        window_set_wm_state( data, wm_state, activate );
    }
    if (!data->wm_state_serial && data->pending_state.wm_state != WithdrawnState)
    {
        if (swp_flags & (SWP_FRAMECHANGED | SWP_STATECHANGED)) set_wm_hints( data );
        update_net_wm_states( data );
    }
    if (fullscreen) window_clear_padding( data );

    /* if window was fullscreen and is being hidden, release cursor clipping */
    was_fullscreen &= data->desired_state.wm_state != NormalState;

    XFlush( data->display );  /* make sure changes are done before we start painting again */
    release_win_data( data );

    if (was_fullscreen) NtUserClipCursor( NULL );

    /* owned group transients join the group of a shown owner behind it, and leave it when the owner hides;
     * other owned windows are made transient for it again */
    if ((swp_flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) && !(new_style & WS_CHILD) &&
        NtUserGetAncestor( hwnd, GA_PARENT ) == NtUserGetDesktopWindow())
        refresh_owned_group_hints( hwnd );
}

/* check if the window icon should be hidden (i.e. moved off-screen) */
static BOOL hide_icon( struct x11drv_win_data *data )
{
    static const WCHAR trayW[] = {'S','h','e','l','l','_','T','r','a','y','W','n','d',0};
    UNICODE_STRING str = RTL_CONSTANT_STRING( trayW );

    if (data->managed) return TRUE;
    /* hide icons in desktop mode when the taskbar is active */
    if (!is_virtual_desktop()) return FALSE;
    return NtUserIsWindowVisible( NtUserFindWindowEx( 0, 0, &str, NULL, 0 ));
}

/***********************************************************************
 *           ShowWindow   (X11DRV.@)
 */
UINT X11DRV_ShowWindow( HWND hwnd, INT cmd, RECT *rect, UINT swp )
{
    int x, y;
    unsigned int width, height, border, depth;
    Window root, top;
    POINT pos;
    DWORD style = NtUserGetWindowLongW( hwnd, GWL_STYLE );
    struct x11drv_thread_data *thread_data = x11drv_thread_data();
    struct x11drv_win_data *data = get_win_data( hwnd );

    if (!data || !data->whole_window) goto done;
    if (style & WS_MINIMIZE)
    {
        if (((rect->left != -32000 || rect->top != -32000)) && hide_icon( data ))
        {
            OffsetRect( rect, -32000 - rect->left, -32000 - rect->top );
            swp &= ~(SWP_NOMOVE | SWP_NOCLIENTMOVE);
        }
        goto done;
    }
    if (!data->managed || data->desired_state.wm_state != NormalState) goto done;

    /* only fetch the new rectangle if the ShowWindow was a result of a window manager event */

    if (!thread_data->current_event || thread_data->current_event->xany.window != data->whole_window)
        goto done;

    if (thread_data->current_event->type != ConfigureNotify &&
        thread_data->current_event->type != PropertyNotify)
        goto done;

    TRACE( "win %p/%lx cmd %d at %s flags %08x\n",
           hwnd, data->whole_window, cmd, wine_dbgstr_rect(rect), swp );

    XGetGeometry( thread_data->display, data->whole_window,
                  &root, &x, &y, &width, &height, &border, &depth );
    XTranslateCoordinates( thread_data->display, data->whole_window, root, 0, 0, &x, &y, &top );
    pos = root_to_virtual_screen( x, y );
    SetRect( rect, pos.x, pos.y, pos.x + width, pos.y + height );
    *rect = window_rect_from_visible( &data->rects, *rect );
    swp &= ~(SWP_NOMOVE | SWP_NOCLIENTMOVE | SWP_NOSIZE | SWP_NOCLIENTSIZE);

done:
    release_win_data( data );
    return swp;
}


/**********************************************************************
 *		SetWindowIcons (X11DRV.@)
 */
void X11DRV_SetWindowIcons( HWND hwnd, HICON icon, const ICONINFO *ii, HICON icon_small, const ICONINFO *ii_small )
{
    struct x11drv_win_data *data;

    TRACE( "hwnd %p, icon %p, ii %p, icon_small %p, ii_small %p\n", hwnd, icon, ii, icon_small, ii_small );

    if (!(data = get_win_data( hwnd ))) return;
    set_window_icon_data( data, icon, ii, icon_small, ii_small );
    set_wm_hints( data );

    XFlush( data->display );
    release_win_data( data );
}


/***********************************************************************
 *		SetWindowRgn  (X11DRV.@)
 *
 * Assign specified region to window (for non-rectangular windows)
 */
void X11DRV_SetWindowRgn( HWND hwnd, HRGN hrgn, BOOL redraw )
{
    struct x11drv_win_data *data;

    if ((data = get_win_data( hwnd )))
    {
        sync_window_region( data, hrgn );
        release_win_data( data );
    }
    else if (X11DRV_get_whole_window( hwnd ))
    {
        send_message( hwnd, WM_X11DRV_SET_WIN_REGION, 0, 0 );
    }
}


/***********************************************************************
 *		SetLayeredWindowAttributes  (X11DRV.@)
 *
 * Set transparency attributes for a layered window.
 */
void X11DRV_SetLayeredWindowAttributes( HWND hwnd, COLORREF key, BYTE alpha, DWORD flags )
{
    struct x11drv_win_data *data = get_win_data( hwnd );

    if (data)
    {
        /* LWA_ALPHA is a constant opacity and says nothing about per-pixel
         * alpha; it must not undo the alpha capability the window already has.
         * sync_window_opacity() below is this call's actual job. */
        update_window_argb_visual( data );
        if (!data->wants_argb) set_window_visual( data, &default_visual, FALSE );

        if (data->whole_window)
        {
            sync_window_opacity( data->display, data->whole_window, alpha, flags );
            XFlush( data->display );
        }

        data->layered = TRUE;
        release_win_data( data );
    }
    else
    {
        Window win = X11DRV_get_whole_window( hwnd );
        if (win)
        {
            sync_window_opacity( gdi_display, win, alpha, flags );
            if (flags & LWA_COLORKEY)
                FIXME( "LWA_COLORKEY not supported on foreign process window %p\n", hwnd );
            XFlush( gdi_display );
        }
    }
}


/***********************************************************************
 *              UpdateLayeredWindow   (X11DRV.@)
 */
void X11DRV_UpdateLayeredWindow( HWND hwnd, BYTE alpha, UINT flags )
{
    struct x11drv_win_data *data;

    if (!(data = get_win_data( hwnd ))) return;

    if (data->whole_window)
    {
        sync_window_opacity( data->display, data->whole_window, alpha, flags );
        XFlush( data->display );
    }

    release_win_data( data );
}


/* Add a window to taskbar */
static void taskbar_add_tab( HWND hwnd )
{
    struct x11drv_win_data *data;

    TRACE("hwnd %p\n", hwnd);

    data = get_win_data( hwnd );
    if (!data)
        return;

    data->add_taskbar = TRUE;
    data->skip_taskbar = FALSE;
    update_net_wm_states( data );
    release_win_data( data );
}

/* Delete a window from taskbar */
static void taskbar_delete_tab( HWND hwnd )
{
    struct x11drv_win_data *data;

    TRACE("hwnd %p\n", hwnd);

    data = get_win_data( hwnd );
    if (!data)
        return;

    data->skip_taskbar = TRUE;
    data->add_taskbar = FALSE;
    update_net_wm_states( data );
    release_win_data( data );
}

/**********************************************************************
 *           X11DRV_WindowMessage   (X11DRV.@)
 */
LRESULT X11DRV_WindowMessage( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    struct x11drv_win_data *data;

    switch(msg)
    {
    case WM_X11DRV_UPDATE_CLIPBOARD:
        return update_clipboard( hwnd );
    case WM_X11DRV_SET_WIN_REGION:
        if ((data = get_win_data( hwnd )))
        {
            sync_window_region( data, (HRGN)1 );
            release_win_data( data );
        }
        return 0;
    case WM_X11DRV_DELETE_TAB:
        taskbar_delete_tab( hwnd );
        return 0;
    case WM_X11DRV_ADD_TAB:
        taskbar_add_tab( hwnd );
        return 0;
    case WM_X11DRV_XDND_DROP:
        xdnd_drop( hwnd, wp, lp );
        return 0;
    default:
        FIXME( "got window msg %x hwnd %p wp %lx lp %lx\n", msg, hwnd, (long)wp, lp );
        return 0;
    }
}


/***********************************************************************
 *              is_net_supported
 */
BOOL is_net_supported( Atom atom )
{
    struct x11drv_thread_data *data = x11drv_thread_data();
    BOOL supported;
    int i;

    for (i = 0; i < data->net_supported_count; i++)
        if (data->net_supported[i] == atom) break;
    supported = i < data->net_supported_count;

    return supported;
}


/***********************************************************************
 *              start_screensaver
 */
static LRESULT start_screensaver(void)
{
    if (!is_virtual_desktop())
    {
        const char *argv[3] = { "xdg-screensaver", "activate", NULL };
        int pid = __wine_unix_spawnvp( (char **)argv, FALSE );
        if (pid > 0)
        {
            TRACE( "started process %d\n", pid );
            return 0;
        }
    }
    return -1;
}


/***********************************************************************
 *           SysCommand   (X11DRV.@)
 *
 * Perform WM_SYSCOMMAND handling.
 */
LRESULT X11DRV_SysCommand( HWND hwnd, WPARAM wparam, LPARAM lparam, const POINT *pos )
{
    WPARAM hittest = wparam & 0x0f;
    int dir;
    struct x11drv_win_data *data;

    if (!(data = get_win_data( hwnd )))
    {
        if (wparam == SC_SCREENSAVE && hwnd == NtUserGetDesktopWindow()) return start_screensaver();
        return -1;
    }
    if (!data->whole_window || !data->managed || data->desired_state.wm_state == WithdrawnState) goto failed;

    switch (wparam & 0xfff0)
    {
    case SC_MOVE:
        if (!hittest) dir = _NET_WM_MOVERESIZE_MOVE_KEYBOARD;
        else dir = _NET_WM_MOVERESIZE_MOVE;
        break;
    case SC_SIZE:
        /* windows without WS_THICKFRAME are not resizable through the window manager */
        if (!(NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_THICKFRAME)) goto failed;

        switch (hittest)
        {
        case WMSZ_LEFT:        dir = _NET_WM_MOVERESIZE_SIZE_LEFT; break;
        case WMSZ_RIGHT:       dir = _NET_WM_MOVERESIZE_SIZE_RIGHT; break;
        case WMSZ_TOP:         dir = _NET_WM_MOVERESIZE_SIZE_TOP; break;
        case WMSZ_TOPLEFT:     dir = _NET_WM_MOVERESIZE_SIZE_TOPLEFT; break;
        case WMSZ_TOPRIGHT:    dir = _NET_WM_MOVERESIZE_SIZE_TOPRIGHT; break;
        case WMSZ_BOTTOM:      dir = _NET_WM_MOVERESIZE_SIZE_BOTTOM; break;
        case WMSZ_BOTTOMLEFT:  dir = _NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT; break;
        case WMSZ_BOTTOMRIGHT: dir = _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT; break;
        case 9:                dir = _NET_WM_MOVERESIZE_MOVE; break;
        default:               dir = _NET_WM_MOVERESIZE_SIZE_KEYBOARD; break;
        }
        break;

    case SC_KEYMENU:
        /* prevent a simple ALT press+release from activating the system menu,
         * as that can get confusing on managed windows */
        if ((WCHAR)lparam) goto failed;  /* got an explicit char */
        if (NtUserGetWindowLongPtrW( hwnd, GWLP_ID )) goto failed;  /* window has a real menu */
        if (!(NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_SYSMENU)) goto failed;  /* no system menu */
        TRACE( "ignoring SC_KEYMENU wp %lx lp %lx\n", (long)wparam, lparam );
        release_win_data( data );
        return 0;

    default:
        goto failed;
    }

    /* A maximized window is neither sized nor moved with the keyboard.  Dragging its
     * caption restores it under the pointer and moves it, on Windows as with the window
     * manager, which does both when asked to move a maximized window. */
    if ((NtUserGetWindowLongW( hwnd, GWL_STYLE ) & WS_MAXIMIZE) && dir != _NET_WM_MOVERESIZE_MOVE) goto failed;

    if (!is_net_supported( x11drv_atom(_NET_WM_MOVERESIZE) ))
    {
        TRACE( "_NET_WM_MOVERESIZE not supported\n" );
        goto failed;
    }

    release_win_data( data );
    move_resize_window( hwnd, dir, *pos );
    return 0;

failed:
    release_win_data( data );
    return -1;
}

/***********************************************************************
 *     window_drop_wm_demands_attention
 *
 * KWin flags every normal window it does not activate on map as demanding
 * attention (X11Window::manage).  A window that win32 showed without activation,
 * or that another window of the foreground process took the activation from,
 * does not flash on Windows, so take the state back once per map, unless
 * FlashWindowEx() asked for it.  wine-dev issue 532.
 */
void window_drop_wm_demands_attention( struct x11drv_win_data *data, Display *display, Window window )
{
    unsigned long i, count, remaining;
    BOOL found = FALSE;
    Atom type, *state;
    int format;
    XEvent xev;

    if (!data->noactivate_map || data->flashing || !data->managed) return;

    if (!XGetWindowProperty( display, window, x11drv_atom(_NET_WM_STATE), 0, 65536 / sizeof(CARD32), False,
                             XA_ATOM, &type, &format, &count, &remaining, (unsigned char **)&state ))
    {
        if (type == XA_ATOM && format == 32)
            for (i = 0; i < count; i++) if (state[i] == x11drv_atom(_NET_WM_STATE_DEMANDS_ATTENTION)) found = TRUE;
        XFree( state );
    }
    if (!found) return;

    TRACE( "window %p/%lx mapped without activation, dropping the window manager's demands-attention\n",
           data->hwnd, data->whole_window );
    data->noactivate_map = FALSE;
    xev.type = ClientMessage;
    xev.xclient.window = data->whole_window;
    xev.xclient.message_type = x11drv_atom( _NET_WM_STATE );
    xev.xclient.serial = 0;
    xev.xclient.display = data->display;
    xev.xclient.send_event = True;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = _NET_WM_STATE_REMOVE;
    xev.xclient.data.l[1] = x11drv_atom( _NET_WM_STATE_DEMANDS_ATTENTION );
    xev.xclient.data.l[2] = 0;
    xev.xclient.data.l[3] = 1;
    xev.xclient.data.l[4] = 0;
    XSendEvent( data->display, DefaultRootWindow( data->display ), False,
                SubstructureRedirectMask | SubstructureNotifyMask, &xev );
}

void X11DRV_FlashWindowEx( FLASHWINFO *pfinfo )
{
    struct x11drv_win_data *data = get_win_data( pfinfo->hwnd );
    XEvent xev;

    if (!data)
        return;

    if (data->pending_state.wm_state != WithdrawnState)
    {
        xev.type = ClientMessage;
        xev.xclient.window = data->whole_window;
        xev.xclient.message_type = x11drv_atom( _NET_WM_STATE );
        xev.xclient.serial = 0;
        xev.xclient.display = data->display;
        xev.xclient.send_event = True;
        xev.xclient.format = 32;
        data->flashing = !!pfinfo->dwFlags;
        xev.xclient.data.l[0] = pfinfo->dwFlags ?  _NET_WM_STATE_ADD : _NET_WM_STATE_REMOVE;
        xev.xclient.data.l[1] = x11drv_atom( _NET_WM_STATE_DEMANDS_ATTENTION );
        xev.xclient.data.l[2] = 0;
        xev.xclient.data.l[3] = 1;
        xev.xclient.data.l[4] = 0;

        XSendEvent( data->display, DefaultRootWindow( data->display ), False,
                    SubstructureNotifyMask, &xev );
        XFlush( data->display );
    }
    release_win_data( data );
}

void net_supported_init( struct x11drv_thread_data *data )
{
    unsigned long count, remaining;
    int format, i;
    Atom type;

    if (!XGetWindowProperty( data->display, DefaultRootWindow( data->display ), x11drv_atom(_NET_SUPPORTED), 0, 65536 / sizeof(CARD32),
                             False, XA_ATOM, &type, &format, &count, &remaining, (unsigned char **)&data->net_supported ))
        data->net_supported_count = get_property_size( format, count ) / sizeof(Atom);

    for (i = 0; i < NB_NET_WM_STATES; i++)
    {
        Atom atom = X11DRV_Atoms[net_wm_state_atoms[i] - FIRST_XATOM];
        if (is_net_supported( atom )) data->net_wm_state_mask |= (1 << i);
    }
}

void init_win_context(void)
{
    init_recursive_mutex( &win_data_mutex );

    winContext = XUniqueContext();
    win_data_context = XUniqueContext();
    host_window_context = XUniqueContext();
    cursor_context = XUniqueContext();
}
