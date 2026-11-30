/*
 * X11 graphics driver initialisation functions
 *
 * Copyright 1996 Alexandre Julliard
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
#include <string.h>
#include <dlfcn.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "x11drv.h"
#include "xcomposite.h"
#ifdef SONAME_LIBXDAMAGE
#include <X11/extensions/Xdamage.h>
#endif
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(x11drv);

Display *gdi_display;  /* display to use for all GDI functions */

static int palette_size;

static Pixmap stock_bitmap_pixmap;  /* phys bitmap for the default stock bitmap */

static pthread_once_t init_once = PTHREAD_ONCE_INIT;

static const struct user_driver_funcs x11drv_funcs;
static const struct gdi_dc_funcs *xrender_funcs;


void init_recursive_mutex( pthread_mutex_t *mutex )
{
    pthread_mutexattr_t attr;

    pthread_mutexattr_init( &attr );
    pthread_mutexattr_settype( &attr, PTHREAD_MUTEX_RECURSIVE );
    pthread_mutex_init( mutex, &attr );
    pthread_mutexattr_destroy( &attr );
}


/**********************************************************************
 *	     device_init
 *
 * Perform initializations needed upon creation of the first device.
 */
static void device_init(void)
{
    /* Initialize XRender */
    xrender_funcs = X11DRV_XRender_Init();

    /* Init Xcursor */
    X11DRV_Xcursor_Init();

    palette_size = X11DRV_PALETTE_Init();

    stock_bitmap_pixmap = XCreatePixmap( gdi_display, root_window, 1, 1, 1 );
}


static X11DRV_PDEVICE *create_x11_physdev( Drawable drawable )
{
    X11DRV_PDEVICE *physDev;

    pthread_once( &init_once, device_init );

    if (!(physDev = calloc( 1, sizeof(*physDev) ))) return NULL;

    physDev->drawable = drawable;
    physDev->gc = XCreateGC( gdi_display, drawable, 0, NULL );
    XSetGraphicsExposures( gdi_display, physDev->gc, False );
    XSetSubwindowMode( gdi_display, physDev->gc, IncludeInferiors );
    XFlush( gdi_display );
    return physDev;
}

/**********************************************************************
 *	     X11DRV_CreateDC
 */
static BOOL X11DRV_CreateDC( PHYSDEV *pdev, LPCWSTR device, LPCWSTR output, const DEVMODEW* initData )
{
    X11DRV_PDEVICE *physDev = create_x11_physdev( root_window );

    if (!physDev) return FALSE;

    physDev->depth         = default_visual.depth;
    physDev->color_shifts  = &X11DRV_PALETTE_default_shifts;
    physDev->dc_rect       = NtUserGetVirtualScreenRect( MDT_DEFAULT );
    OffsetRect( &physDev->dc_rect, -physDev->dc_rect.left, -physDev->dc_rect.top );
    push_dc_driver( pdev, &physDev->dev, &x11drv_funcs.dc_funcs );
    if (xrender_funcs && !xrender_funcs->pCreateDC( pdev, device, output, initData )) return FALSE;
    return TRUE;
}


/**********************************************************************
 *	     X11DRV_CreateCompatibleDC
 */
static BOOL X11DRV_CreateCompatibleDC( PHYSDEV orig, PHYSDEV *pdev )
{
    X11DRV_PDEVICE *physDev = create_x11_physdev( stock_bitmap_pixmap );

    if (!physDev) return FALSE;

    physDev->depth  = 1;
    SetRect( &physDev->dc_rect, 0, 0, 1, 1 );
    push_dc_driver( pdev, &physDev->dev, &x11drv_funcs.dc_funcs );
    if (orig) return TRUE;  /* we already went through Xrender if we have an orig device */
    if (xrender_funcs && !xrender_funcs->pCreateCompatibleDC( NULL, pdev )) return FALSE;
    return TRUE;
}


/**********************************************************************
 *	     X11DRV_DeleteDC
 */
static BOOL X11DRV_DeleteDC( PHYSDEV dev )
{
    X11DRV_PDEVICE *physDev = get_x11drv_dev( dev );

    XFreeGC( gdi_display, physDev->gc );
    free( physDev );
    return TRUE;
}


void add_device_bounds( X11DRV_PDEVICE *dev, const RECT *rect )
{
    RECT rc;

    if (!dev->bounds) return;
    if (dev->region && NtGdiGetRgnBox( dev->region, &rc ))
    {
        if (intersect_rect( &rc, &rc, rect )) add_bounds_rect( dev->bounds, &rc );
    }
    else add_bounds_rect( dev->bounds, rect );
}

/***********************************************************************
 *           X11DRV_SetBoundsRect
 */
static UINT X11DRV_SetBoundsRect( PHYSDEV dev, RECT *rect, UINT flags )
{
    X11DRV_PDEVICE *pdev = get_x11drv_dev( dev );

    if (flags & DCB_DISABLE) pdev->bounds = NULL;
    else if (flags & DCB_ENABLE) pdev->bounds = rect;
    return DCB_RESET;  /* we don't have device-specific bounds */
}


/***********************************************************************
 *           GetDeviceCaps    (X11DRV.@)
 */
static INT X11DRV_GetDeviceCaps( PHYSDEV dev, INT cap )
{
    switch(cap)
    {
    case SIZEPALETTE:
        return palette_size;
    default:
        dev = GET_NEXT_PHYSDEV( dev, pGetDeviceCaps );
        return dev->funcs->pGetDeviceCaps( dev, cap );
    }
}


/***********************************************************************
 *           SelectFont
 */
static HFONT X11DRV_SelectFont( PHYSDEV dev, HFONT hfont, UINT *aa_flags )
{
    if (default_visual.depth <= 8) *aa_flags = GGO_BITMAP;  /* no anti-aliasing on <= 8bpp */
    dev = GET_NEXT_PHYSDEV( dev, pSelectFont );
    return dev->funcs->pSelectFont( dev, hfont, aa_flags );
}

static BOOL get_surface_rect( HWND hwnd, RECT *rect, UINT dpi )
{
    if (!NtUserGetPresentRect( hwnd, rect, dpi ) && !NtUserGetClientRect( hwnd, rect, dpi )) return FALSE;
    OffsetRect( rect, -rect->left, -rect->top );
    return TRUE;
}

static BOOL needs_client_window_clipping( HWND hwnd )
{
    RECT rect, client;
    UINT ret = 0;
    HRGN region;
    HDC hdc;

    if (NtUserGetPresentRect( hwnd, &client, 0 )) return FALSE;
    if (!NtUserGetClientRect( hwnd, &client, NtUserGetDpiForWindow( hwnd ) )) return FALSE;
    OffsetRect( &client, -client.left, -client.top );

    if (!(hdc = NtUserGetDCEx( hwnd, 0, DCX_CACHE | DCX_USESTYLE ))) return FALSE;
    if ((region = NtGdiCreateRectRgn( 0, 0, 0, 0 )))
    {
        ret = NtGdiGetRandomRgn( hdc, region, SYSRGN );
        if (ret > 0 && (ret = NtGdiGetRgnBox( region, &rect )) < NULLREGION) ret = 0;
        if (ret == SIMPLEREGION && EqualRect( &rect, &client )) ret = 0;
        NtGdiDeleteObjectApp( region );
    }
    NtUserReleaseDC( hwnd, hdc );

    return ret > 0;
}

/* Does the window's content arrive through UpdateLayeredWindow()? */
static BOOL has_ulw_surface( HWND hwnd )
{
    struct x11drv_win_data *data;
    BOOL ret;

    if (!(data = get_win_data( hwnd ))) return FALSE;
    ret = data->ulw_surface;
    release_win_data( data );
    return ret;
}

BOOL needs_offscreen_rendering( HWND hwnd, BOOL vulkan )
{
    static const WCHAR dcomp_target_propW[] =
        {'_','_','w','i','n','e','_','d','c','o','m','p','_','t','a','r','g','e','t',0};
    static const WCHAR d3d_hwnd_target_propW[] =
        {'_','_','w','i','n','e','_','d','3','d','_','h','w','n','d','_','t','a','r','g','e','t',0};

    if (NtUserGetDpiForWindow( hwnd ) != NtUserGetWinMonitorDpi( hwnd, MDT_RAW_DPI )) return TRUE; /* needs DPI scaling */
    /* A window painted through UpdateLayeredWindow() shows its window surface.  A
     * client window that a Direct3D swap chain put on it covers that surface and
     * shows whatever it last presented: WPF renders a popup (menu, tooltip, combo
     * box drop-down) through Direct3D 9, reads the frame back and hands it to
     * UpdateLayeredWindow(), and never presents again.  Attached to the top-level,
     * the client window then shows a stale frame or undefined pixmap content -
     * SynthEdit 1.5's menus came up as a copy of the screen below them or black
     * (WineHQ bug 60173 has the same for every WPF menu).  Render it offscreen:
     * the surface is what is shown, and a present blits over it only while the
     * application still presents. */
    if (has_ulw_surface( hwnd )) return TRUE;
    if (NtUserGetAncestor( hwnd, GA_PARENT ) != NtUserGetDesktopWindow())
    {
        /* DComp target windows render via their own BitBlt path (comp_dc → GetDC),
         * not through the GL client_surface.  Offscreen XComposite compositing is
         * unnecessary and causes flicker when popups open/close over the plugin.
         *
         * NB: this keys off __wine_dcomp_target (set by dcomp/device.c for the
         * IDCompositionTarget COM-API BitBlt path), deliberately NOT off
         * __wine_dcomp_swapchain (set by dxgi/factory.c for the composition-
         * swapchain blit path).  The two markers denote distinct rendering
         * subsystems, not the same window — neither producer sets the other's
         * property.  The swapchain blit path presents through its own GDI route,
         * so swapchain-only windows are not expected to need the offscreen skip
         * and are left on the normal compositing path.  Do not "unify" the two
         * markers here without a verified swapchain-child test case: it would
         * change the offscreen decision for currently-working windows. */
        if (get_marker_prop( hwnd, dcomp_target_propW )) return FALSE;
        /* ID2D1HwndRenderTarget windows (e.g. VSTGUI plugins with DComp disabled)
         * render via wined3d's swapchain_blit_gdi to the HWND DC, but the GDI
         * present path never triggers client_surface_present.  When the window
         * is offscreen-redirected the rendered pixels are stuck in an X11
         * pixmap that nothing blits to the toplevel — result is a black plugin
         * window until external events (window move, mouse hover) kick a
         * repaint.  Skip offscreen for these windows so the plugin's X11 child
         * is attached directly to the parent and visible without a composite
         * trigger.
         *
         * Not for a Vulkan surface: a Vulkan swap chain (DXVK, wined3d's Vulkan
         * renderer) presents through client_surface_present(), which blits an
         * offscreen window to the top-level.  Attached, the window stayed
         * black - vatSys's strip bays with DXVK, while its map, a child without
         * the property, rendered. */
        if (!vulkan && get_marker_prop( hwnd, d3d_hwnd_target_propW )) return FALSE;
        return TRUE; /* child window, needs compositing */
    }
    if (NtUserGetWindowRelative( hwnd, GW_CHILD )) return needs_client_window_clipping( hwnd ); /* window has children, needs compositing */
    /* A top-level that is not visible has no mapped X window, and an unmapped window
     * has no backing store: what GL renders into it is undefined, and reading it back
     * picks up the clear colour or a stale frame of another window - the same undefined
     * pixmap content the comment in client_surface_update_offscreen() describes for a
     * re-parent.  HALion Sonic renders the Anima 3D wavetable view into a hidden 260x151
     * top-level ("OGLWnd") and reads it back with glReadPixels to paint it into the
     * editor through Direct2D; on Windows a hidden window still has a valid backbuffer,
     * under X11 it does not, so the view showed a stale desktop frame upside down (GL
     * rows run bottom-up) or a flat clear colour, and never updated (issue 341).
     * Render offscreen instead: get_dummy_parent() maps its dummy window, so a client
     * window redirected there has a valid pixmap. */
    if (!NtUserIsWindowVisible( hwnd )) return TRUE;
    return FALSE;
}

void set_dc_drawable( HDC hdc, Drawable drawable, const RECT *rect, int mode )
{
    struct x11drv_escape_set_drawable escape =
    {
        .code = X11DRV_SET_DRAWABLE,
        .drawable = drawable,
        .dc_rect = *rect,
        .mode = mode,
    };
    XWindowAttributes attr;

    /* Report the drawable's visual so xrenderdrv_ExtEscape can pick an XRender
     * picture format matching the drawable's depth.  Without it the DC keeps the
     * root window's depth-24 format (a display DC opened via NtGdiOpenDCW starts
     * on the root format); binding that DC to a depth-32 drawable - e.g. a
     * layered top-level window that hosts an OpenGL plugin editor being presented
     * via X11DRV_client_surface_present - makes XRenderCreatePicture fail with
     * BadMatch, a fatal X error that takes the whole host down.  XGetWindowAttributes
     * fails for non-window drawables such as GLX pbuffers; leave the visual zeroed
     * in that case so xrender keeps the current format. */
    if (XGetWindowAttributes( gdi_display, drawable, &attr ) && attr.class != InputOnly)
    {
        escape.visual.visual        = attr.visual;
        escape.visual.visualid      = XVisualIDFromVisual( attr.visual );
        escape.visual.screen        = XScreenNumberOfScreen( attr.screen );
        escape.visual.depth         = attr.depth;
        escape.visual.class         = attr.visual->class;
        escape.visual.red_mask      = attr.visual->red_mask;
        escape.visual.green_mask    = attr.visual->green_mask;
        escape.visual.blue_mask     = attr.visual->blue_mask;
        escape.visual.colormap_size = attr.visual->map_entries;
        escape.visual.bits_per_rgb  = attr.visual->bits_per_rgb;
    }
    NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(escape), (LPSTR)&escape, 0, NULL );
}

Drawable get_dc_drawable( HDC hdc, RECT *rect )
{
    struct x11drv_escape_get_drawable escape = {.code = X11DRV_GET_DRAWABLE};
    NtGdiExtEscape( hdc, NULL, 0, X11DRV_ESCAPE, sizeof(escape), (LPSTR)&escape, sizeof(escape), (LPSTR)&escape );
    *rect = escape.dc_rect;
    return escape.drawable;
}

HRGN get_dc_monitor_region( HWND hwnd, HDC hdc )
{
    HRGN region;

    if (!(region = NtGdiCreateRectRgn( 0, 0, 0, 0 ))) return 0;
    if (NtGdiGetRandomRgn( hdc, region, SYSRGN | NTGDI_RGN_MONITOR_DPI ) > 0) return region;
    NtGdiDeleteObjectApp( region );
    return 0;
}

static const struct client_surface_funcs x11drv_client_surface_funcs;

struct x11drv_client_surface
{
    struct client_surface client;
    XWindowChanges changes;
    Colormap colormap;
    Window window;
    RECT rect;

    HDC hdc_src;
    HDC hdc_dst;
    HDC hdc_compose;       /* frame and layered windows above it are put together here, see present */
    Pixmap compose_pixmap;
    int compose_width;
    int compose_height;
    Window depth_window;   /* top-level window whose depth is in window_depth */
    int window_depth;
    LONG redirected;  /* XCompositeRedirectWindow() is in effect on the client window */

    struct list entry;   /* in client_surfaces_x11 */
    LONG listed;
    LONG blit_pending;   /* an offscreen present blit went to the top-level since the last VisibilityNotify */
    LONG reblitting;     /* x11drv_client_surface_reblit() is presenting this surface */
    LONG offscreen_hidden; /* the surface renders offscreen only because its window is not visible */
    LONG presented;      /* an offscreen frame has been copied to the top-level window */
    BOOL vulkan;         /* a Vulkan surface, created without a pixel format */
    XID damage;          /* XDamage object on the offscreen client window, see x11drv_client_surface_wait() */
    BOOL damage_missed;  /* the last wait timed out, wait again only once a damage event is seen */
};

/* every x11drv client surface, so that a top-level's VisibilityNotify can find
 * the offscreen surfaces presenting into it, see x11drv_client_surface_reblit() */
static struct list client_surfaces_x11 = LIST_INIT( client_surfaces_x11 );
static pthread_mutex_t client_surfaces_x11_lock = PTHREAD_MUTEX_INITIALIZER;

static void client_surface_free_compose( struct x11drv_client_surface *surface );

static struct x11drv_client_surface *impl_from_client_surface( struct client_surface *client )
{
    return CONTAINING_RECORD( client, struct x11drv_client_surface, client );
}

static void client_surface_untrack_damage( struct x11drv_client_surface *surface );

static void x11drv_client_surface_destroy( struct client_surface *client )
{
    struct x11drv_client_surface *surface = impl_from_client_surface( client );
    HWND hwnd = client->hwnd;

    TRACE( "%s\n", debugstr_client_surface( client ) );

    if (InterlockedExchange( &surface->listed, FALSE ))
    {
        pthread_mutex_lock( &client_surfaces_x11_lock );
        list_remove( &surface->entry );
        pthread_mutex_unlock( &client_surfaces_x11_lock );
    }

    /* destroy the window before its colormap: freeing a colormap that is still
     * installed in a live window leaves the server holding it until the window
     * goes away, and the id is then already invalid by the time anything else
     * touches it -- a BadColor from the default error handler would be fatal */
    client_surface_untrack_damage( surface );
    if (surface->window) destroy_client_window( hwnd, surface->window );
    if (surface->colormap != default_colormap) XFreeColormap( gdi_display, surface->colormap );
    if (surface->hdc_dst) NtGdiDeleteObjectApp( surface->hdc_dst );
    if (surface->hdc_src) NtGdiDeleteObjectApp( surface->hdc_src );
    client_surface_free_compose( surface );
}

static void x11drv_client_surface_detach( struct client_surface *client )
{
    struct x11drv_client_surface *surface = impl_from_client_surface( client );
    Window client_window = surface->window;
    struct x11drv_win_data *data;
    HWND hwnd = client->hwnd;

    TRACE( "%s\n", debugstr_client_surface( client ) );

    if ((data = get_win_data( hwnd )))
    {
        detach_client_window( data, client_window );
        release_win_data( data );
    }
}

/* returns whether the surface only moved */
static BOOL client_surface_update_geometry( HWND hwnd, struct x11drv_client_surface *surface )
{
    UINT dpi = NtUserGetDpiForWindow( hwnd ); /* use window DPI here, DPI scaling is handled through offscreen presentation */
    HWND origin = hwnd, toplevel = NtUserGetAncestor( hwnd, GA_ROOT );
    XWindowChanges changes = surface->changes;
    struct x11drv_win_data *data;
    int mask = 0;
    RECT rect;

    if (NtUserGetPresentRect( hwnd, &rect, dpi )) OffsetRect( &rect, -rect.left, -rect.top );
    else if (!NtUserGetClientRect( hwnd, &rect, dpi )) return FALSE;
    else NtUserMapWindowPoints( origin, toplevel, (POINT *)&rect, 2, dpi );

    if ((data = get_win_data( toplevel )))
    {
        OffsetRect( &rect, data->rects.client.left - data->rects.visible.left,
                    data->rects.client.top - data->rects.visible.top );
        release_win_data( data );
    }

    changes.x = rect.left;
    changes.y = rect.top;
    changes.width  = min( max( 1, rect.right - rect.left ), 65535 );
    changes.height = min( max( 1, rect.bottom - rect.top ), 65535 );
    OffsetRect( &rect, -rect.left, -rect.top );
    surface->rect = rect;

    if (changes.x != surface->changes.x) mask |= CWX;
    if (changes.y != surface->changes.y) mask |= CWY;
    if (changes.width != surface->changes.width) mask |= CWWidth;
    if (changes.height != surface->changes.height) mask |= CWHeight;
    if (!mask) return FALSE;

    surface->changes = changes;
    TRACE( "client window %p/%lx, requesting position %d,%d size %d,%d mask %#x\n", hwnd,
           surface->window, changes.x, changes.y, changes.width, changes.height, mask );
    XConfigureWindow( gdi_display, surface->window, mask, &changes );
    return !(mask & (CWWidth | CWHeight));
}

/* A host Vulkan present returns before its frame has reached the composite-
 * redirected client window of an offscreen surface: on NVIDIA the window holds the
 * new frame 4 to 9 ms later, and vkWaitForPresentKHR() or vkQueueWaitIdle() return
 * before that.  The present blit then copies the previous frame, and an application
 * that presents only when something changes stays one frame behind until it
 * presents again (vatSys strip windows with DXVK, giang17/wine issue 27).  The
 * GL path waits for its swap before the blit (glXWaitForSbcOML(), eglWaitClient());
 * for Vulkan the X server says when the frame has landed: the window is damaged. */
#ifdef SONAME_LIBXDAMAGE
static int ignore_x_error( Display *display, XErrorEvent *event, void *arg );

static typeof(XDamageQueryExtension) *pXDamageQueryExtension;
static typeof(XDamageCreate) *pXDamageCreate;
static typeof(XDamageDestroy) *pXDamageDestroy;
static typeof(XDamageSubtract) *pXDamageSubtract;
static int damage_event_base;
static BOOL use_damage;

static void load_damage(void)
{
    int error_base;
    void *handle;

    if (!(handle = dlopen( SONAME_LIBXDAMAGE, RTLD_NOW ))) return;
#define LOAD(f) if (!(p##f = dlsym( handle, #f ))) return
    LOAD( XDamageQueryExtension );
    LOAD( XDamageCreate );
    LOAD( XDamageDestroy );
    LOAD( XDamageSubtract );
#undef LOAD
    use_damage = pXDamageQueryExtension( gdi_display, &damage_event_base, &error_base );
    TRACE( "XDamage %s, event base %d\n", use_damage ? "available" : "not available", damage_event_base );
}

static void client_surface_track_damage( struct x11drv_client_surface *surface )
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;

    pthread_once( &once, load_damage );
    if (!use_damage || !surface->vulkan || surface->damage) return;
    surface->damage = pXDamageCreate( gdi_display, surface->window, XDamageReportNonEmpty );
    TRACE( "%s damage %#lx on window %lx\n", debugstr_client_surface( &surface->client ), surface->damage, surface->window );
}

static Bool is_surface_damage( Display *display, XEvent *event, XPointer arg )
{
    return event->type == damage_event_base + XDamageNotify && ((XDamageNotifyEvent *)event)->damage == (Damage)arg;
}

static ULONGLONG monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * (ULONGLONG)1000 + ts.tv_nsec / 1000000;
}

/* Nobody reads events from gdi_display, the damage events of every surface stay in
 * its queue until the render thread of that surface takes them.  Before the host
 * present the damage of earlier frames is dropped and the region emptied, so that
 * the event after it is the one of this frame. */
static void x11drv_client_surface_wait( struct client_surface *client, BOOL presented )
{
    static const unsigned int timeout = 100; /* ms, the blit goes out anyway */
    struct x11drv_client_surface *surface = impl_from_client_surface( client );
    ULONGLONG start = monotonic_ms();
    BOOL found = FALSE;
    XEvent event;

    if (!surface->damage) return;

    if (!presented)
    {
        while (XCheckIfEvent( gdi_display, &event, is_surface_damage, (XPointer)surface->damage )) found = TRUE;
        pXDamageSubtract( gdi_display, surface->damage, None, None );
        XSync( gdi_display, False );
        while (XCheckIfEvent( gdi_display, &event, is_surface_damage, (XPointer)surface->damage )) found = TRUE;
        if (found && surface->damage_missed)
        {
            TRACE( "%s damage events are back\n", debugstr_client_surface( client ) );
            surface->damage_missed = FALSE;
        }
        return;
    }

    if (surface->damage_missed) return;

    for (;;)
    {
        struct pollfd pfd = {.fd = ConnectionNumber( gdi_display ), .events = POLLIN};

        if ((found = XCheckIfEvent( gdi_display, &event, is_surface_damage, (XPointer)surface->damage ))) break;
        if (monotonic_ms() - start >= timeout) break;
        /* another thread may move the event into the queue while this one sleeps, keep the slices short */
        poll( &pfd, 1, 1 );
    }

    if (found)
        TRACE( "%s frame landed after %u ms\n", debugstr_client_surface( client ), (unsigned int)(monotonic_ms() - start) );
    else
    {
        WARN( "%s no damage event within %u ms, presenting without waiting\n", debugstr_client_surface( client ), timeout );
        surface->damage_missed = TRUE;
    }
}

static void client_surface_untrack_damage( struct x11drv_client_surface *surface )
{
    if (!surface->damage) return;
    X11DRV_expect_error( gdi_display, ignore_x_error, NULL );
    pXDamageDestroy( gdi_display, surface->damage );
    X11DRV_check_error();
    surface->damage = 0;
}
#else
static void client_surface_track_damage( struct x11drv_client_surface *surface ) {}
static void client_surface_untrack_damage( struct x11drv_client_surface *surface ) {}
#define x11drv_client_surface_wait NULL
#endif

/* set a client surface up for offscreen rendering: presenting it then blits the
 * composite-redirected client window into the top-level through hdc_src/hdc_dst */
static void client_surface_redirect_offscreen( struct x11drv_client_surface *surface )
{
    static const WCHAR displayW[] = {'D','I','S','P','L','A','Y', 0};
    UNICODE_STRING device_str = RTL_CONSTANT_STRING(displayW);

    surface->hdc_dst = NtGdiOpenDCW( &device_str, NULL, NULL, 0, TRUE, NULL, NULL, NULL );
    surface->hdc_src = NtGdiOpenDCW( &device_str, NULL, NULL, 0, TRUE, NULL, NULL, NULL );
    set_dc_drawable( surface->hdc_src, surface->window, &surface->rect, IncludeInferiors );
#ifdef SONAME_LIBXCOMPOSITE
    /* A second Manual redirect of the same window is a BadAccess, and an X error
     * on gdi_display that is not ignored takes the process down: redirect once. */
    if (usexcomposite && !InterlockedExchange( &surface->redirected, TRUE ))
        pXCompositeRedirectWindow( gdi_display, surface->window, CompositeRedirectManual );
#endif
    client_surface_track_damage( surface );
}

static int ignore_x_error( Display *display, XErrorEvent *event, void *arg )
{
    return 1;
}

/* copy the content of a viewable client window into a pixmap of the same depth,
 * see client_surface_update_offscreen() */
static Pixmap client_surface_save_content( struct x11drv_client_surface *surface, GC *gc, RECT *rect )
{
    XWindowAttributes attr;
    Pixmap pixmap = 0;

    X11DRV_expect_error( gdi_display, ignore_x_error, NULL );
    if (XGetWindowAttributes( gdi_display, surface->window, &attr ) && attr.map_state == IsViewable
        && attr.width > 0 && attr.height > 0)
    {
        if ((pixmap = XCreatePixmap( gdi_display, surface->window, attr.width, attr.height, attr.depth )))
        {
            *gc = XCreateGC( gdi_display, pixmap, 0, NULL );
            XSetSubwindowMode( gdi_display, *gc, IncludeInferiors );
            XSetGraphicsExposures( gdi_display, *gc, False );
            XCopyArea( gdi_display, surface->window, pixmap, *gc, 0, 0, attr.width, attr.height, 0, 0 );
            SetRect( rect, 0, 0, attr.width, attr.height );
        }
    }
    if (X11DRV_check_error())
    {
        if (pixmap)
        {
            XFreeGC( gdi_display, *gc );
            XFreePixmap( gdi_display, pixmap );
        }
        pixmap = 0;
    }
    TRACE( "%s window %lx -> pixmap %lx\n", debugstr_client_surface( &surface->client ), surface->window, pixmap );
    return pixmap;
}

static void client_surface_update_offscreen( HWND hwnd, struct x11drv_client_surface *surface )
{
    BOOL offscreen = needs_offscreen_rendering( hwnd, surface->vulkan ), was_hidden;
    struct x11drv_win_data *data;
    Pixmap saved = 0;
    GC saved_gc = NULL;
    RECT saved_rect;

    /* A top-level renders offscreen while a child clips its client area, and
     * that answer can change with the focus: Studio Pro's Add Tracks dialog
     * shows its inline EDIT only while it has the focus, so every focus change
     * re-parented the GL client window between offscreen and attached.  Each
     * re-parent leaves the window's pixmap undefined on NVIDIA - black, or a
     * stale frame of another window - and nothing presents again until the
     * application draws (issue 291).  Once a top-level has gone offscreen,
     * keep it there for the lifetime of the client surface: the blit it pays
     * per present is what it paid while it had the focus anyway.
     *
     * A window that renders offscreen only because it is not visible is not that
     * case: it makes the transition back exactly once, when it is shown, instead
     * of flipping with the focus.  Latching it would put every GL top-level whose
     * client surface exists before its ShowWindow on the blit path for good, so
     * remember why the surface went offscreen and let this one return (issue 341). */
    was_hidden = InterlockedExchange( &surface->offscreen_hidden,
                                      offscreen && !NtUserIsWindowVisible( hwnd ) );
    if (!offscreen && InterlockedCompareExchange( &surface->client.offscreen, 0, 0 )
        && NtUserGetAncestor( hwnd, GA_PARENT ) == NtUserGetDesktopWindow() && !was_hidden)
    {
        TRACE( "%s stays offscreen\n", debugstr_client_surface( &surface->client ) );
        offscreen = TRUE;
    }

    TRACE( "%s offscreen %u\n", debugstr_client_surface( &surface->client ), offscreen );

    if (InterlockedExchange( &surface->client.offscreen, offscreen ) == offscreen)
    {
        if (!offscreen && (data = get_win_data( hwnd )))
        {
            attach_client_window( data, surface->window );
            release_win_data( data );
        }
        return;
    }

    /* Going offscreen takes the client window off the screen twice: the composite
     * redirect below removes it from the parent's rendering, and detach_client_window()
     * then reparents it away.  Both expose the area it covered in the top-level's X
     * window, which the server fills with the opaque black window background before
     * the offscreen content is blitted in - a black flash over the whole client area
     * for a GL/D3D top-level (issue 128: Ableton Live 12 switching the Learn View
     * panel on makes the window need offscreen rendering and lands here).  Suppress
     * the background across both requests and restore it right after. */
    if (offscreen) set_expose_background_suppressed( hwnd, TRUE );

    /* Moving the client window under the dummy parent and redirecting it leaves
     * its pixmap undefined on NVIDIA: the frame the application last drew is
     * gone, and every present blit until it draws again copies that undefined
     * content over the top-level (issue 308: Studio Pro's Studio Assistant,
     * whose D3D swapchain exists before the EDIT that makes the window render
     * offscreen).  Keep a copy of the window's content across the move and put
     * it back into the redirected window, so the blits carry the last frame. */
    if (offscreen) saved = client_surface_save_content( surface, &saved_gc, &saved_rect );

    if (!offscreen)
    {
#ifdef SONAME_LIBXCOMPOSITE
        if (usexcomposite && InterlockedExchange( &surface->redirected, FALSE ))
            pXCompositeUnredirectWindow( gdi_display, surface->window, CompositeRedirectManual );
#endif
        if (surface->hdc_dst)
        {
            NtGdiDeleteObjectApp( surface->hdc_dst );
            surface->hdc_dst = NULL;
        }
        if (surface->hdc_src)
        {
            NtGdiDeleteObjectApp( surface->hdc_src );
            surface->hdc_src = NULL;
        }
        client_surface_free_compose( surface );
    }
    else client_surface_redirect_offscreen( surface );

    if ((data = get_win_data( hwnd )))
    {
        if (offscreen) detach_client_window( data, surface->window );
        else attach_client_window( data, surface->window );
        release_win_data( data );
    }

    if (saved)
    {
        XCopyArea( gdi_display, saved, surface->window, saved_gc, 0, 0,
                   saved_rect.right - saved_rect.left, saved_rect.bottom - saved_rect.top, 0, 0 );
        XFreeGC( gdi_display, saved_gc );
        XFreePixmap( gdi_display, saved );
        TRACE( "restored %s content from pixmap %lx\n", debugstr_client_surface( &surface->client ), saved );
    }

    if (offscreen) set_expose_background_suppressed( hwnd, FALSE );

    /* An application that only draws on demand does not draw again after the
     * move on its own: Studio Pro's main window, whose Assistant panel makes it
     * render offscreen, stayed black until the pointer hovered a control.  Ask
     * for a repaint, as a change of client window does (see
     * X11DRV_client_surface_present()).  The move back leaves the client window's
     * content just as undefined, and since issue 341 a hidden window actually
     * makes that transition, so ask in both directions - control only reaches
     * here when the offscreen state really changed. */
    NtUserRedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_ALLCHILDREN );
}

static void X11DRV_client_surface_present( struct client_surface *client, HDC hdc );

static void x11drv_client_surface_update( struct client_surface *client )
{
    struct x11drv_client_surface *surface = impl_from_client_surface( client );
    HWND hwnd = client->hwnd;
    BOOL moved;
    HDC hdc;

    TRACE( "%s\n", debugstr_client_surface( client ) );

    /* The surface is on the client surface list before its X window exists
     * (client_surface_create() publishes it, the window is created after).  An
     * update that gets here in between has nothing to work on - and would
     * redirect the window a second time once it appears, see
     * client_surface_redirect_offscreen(). */
    if (!surface->window) return;

    moved = client_surface_update_geometry( hwnd, surface );
    client_surface_update_offscreen( hwnd, surface );

    /* the last frame of an offscreen surface is only in the top-level window, where the surface
     * was: copy it again, an application that draws on demand does not draw after a move */
    if (!moved || !InterlockedCompareExchange( &surface->presented, 0, 0 )) return;
    if (!InterlockedCompareExchange( &client->offscreen, 0, 0 )) return;
    if (!(hdc = NtUserGetDCEx( hwnd, 0, DCX_CACHE | DCX_USESTYLE ))) return;
    X11DRV_client_surface_present( client, hdc );
    NtUserReleaseDC( hwnd, hdc );
}

/* Track which client window a top-level was last presented through, so a switch
 * to a different (and therefore still empty) one can be noticed.  See the comment
 * in X11DRV_client_surface_present(). */
static BOOL last_presented_changed( HWND hwnd, Window client_window )
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    static struct { HWND hwnd; Window window; } last[32];
    BOOL changed = FALSE;
    unsigned int i;

    pthread_mutex_lock( &mutex );
    for (i = 0; i < ARRAY_SIZE(last); i++) if (!last[i].hwnd || last[i].hwnd == hwnd) break;
    if (i < ARRAY_SIZE(last))
    {
        changed = last[i].hwnd == hwnd && last[i].window != client_window;
        last[i].hwnd = hwnd;
        last[i].window = client_window;
    }
    pthread_mutex_unlock( &mutex );

    return changed;
}

static void client_surface_free_compose( struct x11drv_client_surface *surface )
{
    if (surface->hdc_compose) NtGdiDeleteObjectApp( surface->hdc_compose );
    if (surface->compose_pixmap) XFreePixmap( gdi_display, surface->compose_pixmap );
    surface->hdc_compose = NULL;
    surface->compose_pixmap = 0;
    surface->compose_width = surface->compose_height = 0;
}

/* blit the frame into a pixmap, blend the layered windows above the client window over it and
 * blit the result to the top-level; FALSE when the top-level's depth is not the default one (an
 * XRender picture of the default format on a pixmap of another depth would be a BadMatch, see
 * set_dc_drawable()) or the pixmap cannot be created */
static BOOL client_surface_compose( struct x11drv_client_surface *surface, Window window, int width, int height )
{
    static const WCHAR displayW[] = {'D','I','S','P','L','A','Y', 0};
    UNICODE_STRING device_str = RTL_CONSTANT_STRING(displayW);
    RECT rect = { 0, 0, width, height };

    if (width <= 0 || height <= 0) return FALSE;
    if (surface->depth_window != window)
    {
        XWindowAttributes attr;
        surface->window_depth = XGetWindowAttributes( gdi_display, window, &attr ) ? attr.depth : 0;
        surface->depth_window = window;
    }
    if (surface->window_depth != default_visual.depth) return FALSE;

    if (surface->compose_width != width || surface->compose_height != height)
    {
        client_surface_free_compose( surface );
        if (!(surface->compose_pixmap = XCreatePixmap( gdi_display, window, width, height, surface->window_depth )))
            return FALSE;
        if (!(surface->hdc_compose = NtGdiOpenDCW( &device_str, NULL, NULL, 0, TRUE, NULL, NULL, NULL )))
        {
            client_surface_free_compose( surface );
            return FALSE;
        }
        {
            /* not set_dc_drawable(): XGetWindowAttributes() on a pixmap is a BadWindow; with no
             * visual the DC keeps the default format, which is the pixmap's depth here */
            struct x11drv_escape_set_drawable escape =
            {
                .code = X11DRV_SET_DRAWABLE,
                .drawable = surface->compose_pixmap,
                .dc_rect = rect,
                .mode = IncludeInferiors,
            };
            NtGdiExtEscape( surface->hdc_compose, NULL, 0, X11DRV_ESCAPE, sizeof(escape), (LPSTR)&escape, 0, NULL );
        }
        surface->compose_width = width;
        surface->compose_height = height;
    }

    NtGdiStretchBlt( surface->hdc_compose, 0, 0, width, height,
                     surface->hdc_src, 0, 0, surface->rect.right, surface->rect.bottom, SRCCOPY, 0 );
    window_compose_layered_windows( surface->client.hwnd, surface->hdc_compose );
    NtGdiBitBlt( surface->hdc_dst, 0, 0, width, height, surface->hdc_compose, 0, 0, SRCCOPY, 0, 0 );
    return TRUE;
}

static void X11DRV_client_surface_present( struct client_surface *client, HDC hdc )
{
    struct x11drv_client_surface *surface = impl_from_client_surface( client );
    HWND hwnd = client->hwnd, toplevel = NtUserGetAncestor( hwnd, GA_ROOT );
    struct x11drv_win_data *data;
    RECT rect_dst, rect;
    Drawable window;
    HRGN region;

    TRACE( "%s\n", debugstr_client_surface( client ) );

    if (!surface->window) return; /* not created yet, see x11drv_client_surface_update() */

    client_surface_update_geometry( hwnd, surface );
    client_surface_update_offscreen( hwnd, surface );

    if (!hdc) return;
    if (!surface->hdc_dst) return; /* non-offscreen, GL presents directly */
    window = X11DRV_get_whole_window( toplevel );

    if (NtUserGetPresentRect( toplevel, &rect_dst, -1 /* raw dpi */ ))
    {
        region = 0; /* window is exclusive fullscreen, ignore everything else */
        if (toplevel != hwnd) return; /* toplevel is exclusive fullscreen, don't present */
        OffsetRect( &rect_dst, -rect_dst.left, -rect_dst.top );
    }
    else
    {
        region = get_dc_monitor_region( hwnd, hdc ); /* otherwise use the window region for clipping rules */
        if (!NtUserGetClientRect( hwnd, &rect_dst, NtUserGetWinMonitorDpi( hwnd, MDT_RAW_DPI ) )) goto done;
        NtUserMapWindowPoints( hwnd, toplevel, (POINT *)&rect_dst, 2, NtUserGetWinMonitorDpi( hwnd, MDT_RAW_DPI ) );
    }

    if ((data = get_win_data( toplevel )))
    {
        OffsetRect( &rect_dst, data->rects.client.left - data->rects.visible.left,
                    data->rects.client.top - data->rects.visible.top );
        release_win_data( data );
    }

    if (get_dc_drawable( surface->hdc_dst, &rect ) != window || !EqualRect( &rect, &rect_dst ))
        set_dc_drawable( surface->hdc_dst, window, &rect_dst, IncludeInferiors );
    if (region) NtGdiExtSelectClipRgn( surface->hdc_dst, region, RGN_COPY );

    /* A client surface that has just replaced the one this window was presenting
     * through has never been drawn into: it is a fresh X window, so its content is
     * the black window background.  The blit below puts that black over the whole
     * top-level, and only the parts a later window-surface flush happens to cover
     * come back - anything outside the flush's dirty rectangle stays black until
     * something forces a repaint (issue 175: SynthEdit's toolbar row and parameter
     * panel after opening and closing a menu, because the SetWindowPos that closes
     * it carries SWP_NOREDRAW and no repaint is ever asked for).
     *
     * Ask the application to repaint when the presented client window changes, which
     * is what resizing the window by hand does to heal it. */
    if (last_presented_changed( hwnd, surface->window ))
        NtUserRedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN );

    /* Layered windows above it show over the frame (window_compose_layered_windows()).  Put the
     * two together offscreen and send the result in one blit: blended over the window, the
     * compositor sometimes shows the frame without them, for one frame -- the popups of iZotope
     * Aurora blinked 40 times in 30 s while the mouse moved over them. */
    if (!window_compose_layered_windows( hwnd, NULL ) ||
        !client_surface_compose( surface, window, rect_dst.right - rect_dst.left, rect_dst.bottom - rect_dst.top ))
    {
        NtGdiStretchBlt( surface->hdc_dst, 0, 0, rect_dst.right - rect_dst.left, rect_dst.bottom - rect_dst.top,
                         surface->hdc_src, 0, 0, surface->rect.right, surface->rect.bottom, SRCCOPY, 0 );
        window_compose_layered_windows( hwnd, surface->hdc_dst );
    }
    XFlush( gdi_display );
    InterlockedExchange( &surface->presented, TRUE );

    /* The top-level may not be viewable yet - the window manager is still
     * mapping its frame - and the server then drops the blit.  Remember that
     * one went out, so the VisibilityNotify that follows can repeat it. */
    if (!InterlockedCompareExchange( &surface->reblitting, 0, 0 ))
        InterlockedExchange( &surface->blit_pending, TRUE );

done:
    if (region) NtGdiDeleteObjectApp( region );
}

static const struct client_surface_funcs x11drv_client_surface_funcs =
{
    .destroy = x11drv_client_surface_destroy,
    .detach = x11drv_client_surface_detach,
    .update = x11drv_client_surface_update,
    .present = X11DRV_client_surface_present,
    .wait = x11drv_client_surface_wait,
};

static int visual_class_alloc( int class )
{
    return class == PseudoColor || class == GrayScale || class == DirectColor ? AllocAll : AllocNone;
}

Window x11drv_client_surface_create( HWND hwnd, int format, struct client_surface **client )
{
    struct x11drv_client_surface *surface;
    XVisualInfo visual = default_visual;
    Colormap colormap;
    BOOL offscreen;

    if (format && !visual_from_pixel_format( format, &visual )) return None;

    if (visual.visualid == default_visual.visualid) colormap = default_colormap;
    else colormap = XCreateColormap( gdi_display, get_dummy_parent(), visual.visual, visual_class_alloc( visual.class ) );
    if (!colormap) return None;

    if (!(surface = client_surface_create( sizeof(*surface), &x11drv_client_surface_funcs, hwnd ))) goto failed;
    surface->colormap = colormap;
    surface->vulkan = !format;

    if (!get_surface_rect( hwnd, &surface->rect, NtUserGetDpiForWindow( hwnd ) )) goto failed;

    /* Decide up front whether the window is going to render offscreen, so that
     * it is never attached to the top-level only to be taken away again at the
     * next update, see create_client_window(). */
    offscreen = needs_offscreen_rendering( hwnd, surface->vulkan );
    /* Mark the surface offscreen before the window exists: a concurrent
     * client_surface_update_offscreen() then takes its "unchanged" path instead
     * of setting the window up for offscreen rendering itself, alongside the
     * setup below. */
    if (offscreen) InterlockedExchange( &surface->client.offscreen, TRUE );
    if (!(surface->window = create_client_window( hwnd, surface->rect, &visual, colormap, offscreen ))) goto failed;
    if (offscreen) client_surface_redirect_offscreen( surface );

    TRACE( "Created %s for client window %lx\n", debugstr_client_surface( &surface->client ), surface->window );

    pthread_mutex_lock( &client_surfaces_x11_lock );
    list_add_tail( &client_surfaces_x11, &surface->entry );
    InterlockedExchange( &surface->listed, TRUE );
    pthread_mutex_unlock( &client_surfaces_x11_lock );

    *client = &surface->client;
    return surface->window;

failed:
    if (surface) client_surface_release( &surface->client );
    else if (colormap != default_colormap) XFreeColormap( gdi_display, colormap );
    return None;
}

/* A top-level has just become viewable.  An offscreen client surface below it
 * that presented while the top-level was not viewable yet - the window manager
 * was still mapping its frame - had that blit dropped by the server, and nothing
 * presents again until the application draws a new frame: the window comes up
 * black until the pointer hovers a control (issue 290, Studio Pro's Add Tracks
 * dialog).  The frame is still in the client window, so repeat the blit. */
void x11drv_client_surface_reblit( HWND toplevel )
{
    struct x11drv_client_surface *surface, *pending[16];
    unsigned int i, count = 0;

    if (!X11DRV_get_whole_window( toplevel )) return;

    pthread_mutex_lock( &client_surfaces_x11_lock );
    LIST_FOR_EACH_ENTRY( surface, &client_surfaces_x11, struct x11drv_client_surface, entry )
    {
        if (count == ARRAY_SIZE(pending)) break;
        if (!surface->client.hwnd || !surface->hdc_dst) continue;
        if (!InterlockedCompareExchange( &surface->client.offscreen, 0, 0 )) continue;
        if (!InterlockedCompareExchange( &surface->blit_pending, 0, 0 )) continue;
        client_surface_add_ref( &surface->client );
        pending[count++] = surface;
    }
    pthread_mutex_unlock( &client_surfaces_x11_lock );

    for (i = 0; i < count; i++)
    {
        surface = pending[i];
        if (surface->client.hwnd && NtUserGetAncestor( surface->client.hwnd, GA_ROOT ) == toplevel)
        {
            /* A window painted through UpdateLayeredWindow() shows its window
             * surface, and its own swap chain's client window holds the frame
             * from before the switch - or, once the window has been resized,
             * the undefined content of a reallocated redirected pixmap.  WPF
             * presents that swap chain once at start-up and then only hands
             * frames to UpdateLayeredWindow(); the blit it left pending was
             * repeated on the VisibilityNotify that follows a resize, over the
             * surface flushed a moment before, and the parts no later flush
             * covered stayed that way (NinjaTrader's welcome window with its
             * top-left corner cut away, issue 513).  Drop the pending blit:
             * the surface flush, not a replay of that frame, is what repaints
             * the window.  A child's swap chain inside such a window is real
             * content and is repeated as before. */
            if (surface->client.hwnd == toplevel && has_ulw_surface( toplevel ))
            {
                TRACE( "not repeating the present blit of %s: top-level %p shows UpdateLayeredWindow() content\n",
                       debugstr_client_surface( &surface->client ), toplevel );
                InterlockedExchange( &surface->blit_pending, FALSE );
            }
            else
            {
                TRACE( "repeating the present blit of %s for top-level %p\n",
                       debugstr_client_surface( &surface->client ), toplevel );
                InterlockedExchange( &surface->reblitting, TRUE );
                InterlockedExchange( &surface->blit_pending, FALSE );
                client_surface_present( &surface->client );
                InterlockedExchange( &surface->reblitting, FALSE );
            }
        }
        client_surface_release( &surface->client );
    }
}

/**********************************************************************
 *           ExtEscape  (X11DRV.@)
 */
static INT X11DRV_ExtEscape( PHYSDEV dev, INT escape, INT in_count, LPCVOID in_data,
                             INT out_count, LPVOID out_data )
{
    X11DRV_PDEVICE *physDev = get_x11drv_dev( dev );

    switch(escape)
    {
    case QUERYESCSUPPORT:
        if (in_data && in_count >= sizeof(DWORD))
        {
            switch (*(const INT *)in_data)
            {
            case X11DRV_ESCAPE:
                return TRUE;
            }
        }
        break;

    case X11DRV_ESCAPE:
        if (in_data && in_count >= sizeof(enum x11drv_escape_codes))
        {
            switch(*(const enum x11drv_escape_codes *)in_data)
            {
            case X11DRV_SET_DRAWABLE:
                if (in_count >= sizeof(struct x11drv_escape_set_drawable))
                {
                    const struct x11drv_escape_set_drawable *data = in_data;
                    physDev->dc_rect = data->dc_rect;
                    physDev->drawable = data->drawable;
                    XFreeGC( gdi_display, physDev->gc );
                    physDev->gc = XCreateGC( gdi_display, physDev->drawable, 0, NULL );
                    XSetGraphicsExposures( gdi_display, physDev->gc, False );
                    XSetSubwindowMode( gdi_display, physDev->gc, data->mode );
                    TRACE( "SET_DRAWABLE hdc %p drawable %lx dc_rect %s\n",
                           dev->hdc, physDev->drawable, wine_dbgstr_rect(&physDev->dc_rect) );
                    return TRUE;
                }
                break;
            case X11DRV_FLUSH_DISPLAY:
                /* Push everything queued for this DC out to the server now
                 * (issue 206).  GdiFlush() only drains Wine's own GDI batch;
                 * the resulting X requests then still sit in Xlib's client-side
                 * buffer until something forces them out.  A compositor that
                 * paints into a window another process presents to has to be
                 * sure its drawing has left the client, or a swap lands in
                 * between and the frame shows the window without it. */
                XFlush( gdi_display );
                return TRUE;
            case X11DRV_SYNC_DISPLAY:
                /* Like the above, but also waits until the server has processed
                 * the requests.  That closes the window between "sent" and
                 * "executed" in which a swap can still land ahead of us -- the
                 * measured difference between the two is ~1.5 pp of frames
                 * (issue 206).  Costs a round trip, but transfers no image, so
                 * it should be cheaper than reading a pixel back. */
                XSync( gdi_display, False );
                return TRUE;
            case X11DRV_GET_DRAWABLE:
                if (out_count >= sizeof(struct x11drv_escape_get_drawable))
                {
                    struct x11drv_escape_get_drawable *data = out_data;
                    data->drawable = physDev->drawable;
                    data->dc_rect = physDev->dc_rect;
                    return TRUE;
                }
                break;
            case X11DRV_START_EXPOSURES:
                XSetGraphicsExposures( gdi_display, physDev->gc, True );
                physDev->exposures = 0;
                return TRUE;
            case X11DRV_END_EXPOSURES:
                if (out_count >= sizeof(HRGN))
                {
                    HRGN hrgn = 0, tmp = 0;

                    XSetGraphicsExposures( gdi_display, physDev->gc, False );
                    if (physDev->exposures)
                    {
                        for (;;)
                        {
                            XEvent event;

                            XWindowEvent( gdi_display, physDev->drawable, ~0, &event );
                            if (event.type == NoExpose) break;
                            if (event.type == GraphicsExpose)
                            {
                                DWORD layout;
                                RECT rect;

                                rect.left   = event.xgraphicsexpose.x - physDev->dc_rect.left;
                                rect.top    = event.xgraphicsexpose.y - physDev->dc_rect.top;
                                rect.right  = rect.left + event.xgraphicsexpose.width;
                                rect.bottom = rect.top + event.xgraphicsexpose.height;
                                if (NtGdiGetDCDword( dev->hdc, NtGdiGetLayout, &layout ) &&
                                    (layout & LAYOUT_RTL))
                                    mirror_rect( &physDev->dc_rect, &rect );

                                TRACE( "got %s count %d\n", wine_dbgstr_rect(&rect),
                                       event.xgraphicsexpose.count );

                                if (!tmp) tmp = NtGdiCreateRectRgn( rect.left, rect.top,
                                                                    rect.right, rect.bottom );
                                else NtGdiSetRectRgn( tmp, rect.left, rect.top, rect.right, rect.bottom );
                                if (hrgn) NtGdiCombineRgn( hrgn, hrgn, tmp, RGN_OR );
                                else
                                {
                                    hrgn = tmp;
                                    tmp = 0;
                                }
                                if (!event.xgraphicsexpose.count) break;
                            }
                            else
                            {
                                ERR( "got unexpected event %d\n", event.type );
                                break;
                            }
                        }
                        if (tmp) NtGdiDeleteObjectApp( tmp );
                    }
                    *(HRGN *)out_data = hrgn;
                    return TRUE;
                }
                break;
            default:
                break;
            }
        }
        break;
    }
    return 0;
}


static const struct user_driver_funcs x11drv_funcs =
{
    .dc_funcs.pArc = X11DRV_Arc,
    .dc_funcs.pChord = X11DRV_Chord,
    .dc_funcs.pCreateCompatibleDC = X11DRV_CreateCompatibleDC,
    .dc_funcs.pCreateDC = X11DRV_CreateDC,
    .dc_funcs.pDeleteDC = X11DRV_DeleteDC,
    .dc_funcs.pEllipse = X11DRV_Ellipse,
    .dc_funcs.pExtEscape = X11DRV_ExtEscape,
    .dc_funcs.pExtFloodFill = X11DRV_ExtFloodFill,
    .dc_funcs.pFillPath = X11DRV_FillPath,
    .dc_funcs.pGetDeviceCaps = X11DRV_GetDeviceCaps,
    .dc_funcs.pGetDeviceGammaRamp = X11DRV_GetDeviceGammaRamp,
    .dc_funcs.pGetImage = X11DRV_GetImage,
    .dc_funcs.pGetNearestColor = X11DRV_GetNearestColor,
    .dc_funcs.pGetSystemPaletteEntries = X11DRV_GetSystemPaletteEntries,
    .dc_funcs.pGradientFill = X11DRV_GradientFill,
    .dc_funcs.pLineTo = X11DRV_LineTo,
    .dc_funcs.pPaintRgn = X11DRV_PaintRgn,
    .dc_funcs.pPatBlt = X11DRV_PatBlt,
    .dc_funcs.pPie = X11DRV_Pie,
    .dc_funcs.pPolyPolygon = X11DRV_PolyPolygon,
    .dc_funcs.pPolyPolyline = X11DRV_PolyPolyline,
    .dc_funcs.pPutImage = X11DRV_PutImage,
    .dc_funcs.pRealizeDefaultPalette = X11DRV_RealizeDefaultPalette,
    .dc_funcs.pRealizePalette = X11DRV_RealizePalette,
    .dc_funcs.pRectangle = X11DRV_Rectangle,
    .dc_funcs.pRoundRect = X11DRV_RoundRect,
    .dc_funcs.pSelectBrush = X11DRV_SelectBrush,
    .dc_funcs.pSelectFont = X11DRV_SelectFont,
    .dc_funcs.pSelectPen = X11DRV_SelectPen,
    .dc_funcs.pSetBoundsRect = X11DRV_SetBoundsRect,
    .dc_funcs.pSetDCBrushColor = X11DRV_SetDCBrushColor,
    .dc_funcs.pSetDCPenColor = X11DRV_SetDCPenColor,
    .dc_funcs.pSetDeviceClipping = X11DRV_SetDeviceClipping,
    .dc_funcs.pSetDeviceGammaRamp = X11DRV_SetDeviceGammaRamp,
    .dc_funcs.pSetPixel = X11DRV_SetPixel,
    .dc_funcs.pStretchBlt = X11DRV_StretchBlt,
    .dc_funcs.pStrokeAndFillPath = X11DRV_StrokeAndFillPath,
    .dc_funcs.pStrokePath = X11DRV_StrokePath,
    .dc_funcs.pUnrealizePalette = X11DRV_UnrealizePalette,
    .dc_funcs.priority = GDI_PRIORITY_GRAPHICS_DRV,

    .pActivateKeyboardLayout = X11DRV_ActivateKeyboardLayout,
    .pBeep = X11DRV_Beep,
    .pGetKeyNameText = X11DRV_GetKeyNameText,
    .pMapVirtualKeyEx = X11DRV_MapVirtualKeyEx,
    .pToUnicodeEx = X11DRV_ToUnicodeEx,
    .pVkKeyScanEx = X11DRV_VkKeyScanEx,
    .pNotifyIMEStatus = X11DRV_NotifyIMEStatus,
    .pSetIMECompositionRect = X11DRV_SetIMECompositionRect,
    .pDestroyCursorIcon = X11DRV_DestroyCursorIcon,
    .pSetCursor = X11DRV_SetCursor,
    .pGetCursorPos = X11DRV_GetCursorPos,
    .pSetCursorPos = X11DRV_SetCursorPos,
    .pClipCursor = X11DRV_ClipCursor,
    .pSystrayDockInit = X11DRV_SystrayDockInit,
    .pSystrayDockInsert = X11DRV_SystrayDockInsert,
    .pSystrayDockClear = X11DRV_SystrayDockClear,
    .pSystrayDockRemove = X11DRV_SystrayDockRemove,
    .pChangeDisplaySettings = X11DRV_ChangeDisplaySettings,
    .pUpdateDisplayDevices = X11DRV_UpdateDisplayDevices,
    .pCreateDesktop = X11DRV_CreateDesktop,
    .pCreateWindow = X11DRV_CreateWindow,
    .pDesktopWindowProc = X11DRV_DesktopWindowProc,
    .pDestroyWindow = X11DRV_DestroyWindow,
    .pFlashWindowEx = X11DRV_FlashWindowEx,
    .pGetDC = X11DRV_GetDC,
    .pFlushDisplay = X11DRV_FlushDisplay,
    .pProcessEvents = X11DRV_ProcessEvents,
    .pReleaseDC = X11DRV_ReleaseDC,
    .pScrollDC = X11DRV_ScrollDC,
    .pSetCapture = X11DRV_SetCapture,
    .pSetDesktopWindow = X11DRV_SetDesktopWindow,
    .pActivateWindow = X11DRV_ActivateWindow,
    .pSetLayeredWindowAttributes = X11DRV_SetLayeredWindowAttributes,
    .pSetParent = X11DRV_SetParent,
    .pSetWindowIcons = X11DRV_SetWindowIcons,
    .pSetWindowRgn = X11DRV_SetWindowRgn,
    .pSetWindowStyle = X11DRV_SetWindowStyle,
    .pSetWindowText = X11DRV_SetWindowText,
    .pShowWindow = X11DRV_ShowWindow,
    .pSysCommand = X11DRV_SysCommand,
    .pClipboardWindowProc = X11DRV_ClipboardWindowProc,
    .pUpdateClipboard = X11DRV_UpdateClipboard,
    .pUpdateLayeredWindow = X11DRV_UpdateLayeredWindow,
    .pWindowMessage = X11DRV_WindowMessage,
    .pWindowPosChanging = X11DRV_WindowPosChanging,
    .pGetWindowStyleMasks = X11DRV_GetWindowStyleMasks,
    .pGetWindowStateUpdates = X11DRV_GetWindowStateUpdates,
    .pCreateWindowSurface = X11DRV_CreateWindowSurface,
    .pMoveWindowBits = X11DRV_MoveWindowBits,
    .pWindowPosChanged = X11DRV_WindowPosChanged,
    .pSystemParametersInfo = X11DRV_SystemParametersInfo,
    .pWintabProc = X11DRV_WintabProc,
    .pVulkanInit = X11DRV_VulkanInit,
    .pOpenGLInit = X11DRV_OpenGLInit,
    .pThreadDetach = X11DRV_ThreadDetach,
    .pSetRawKeyboardSink = X11DRV_SetRawKeyboardSink,
};


void init_user_driver(void)
{
    __wine_set_user_driver( &x11drv_funcs, WINE_GDI_DRIVER_VERSION );
}
