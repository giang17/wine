/*
 * Window painting functions
 *
 * Copyright 1993, 1994, 1995, 2001, 2004, 2005, 2008 Alexandre Julliard
 * Copyright 1996, 1997, 1999 Alex Korobka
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

#include <assert.h>
#include <pthread.h>
#include "ntstatus.h"
#include "ntgdi_private.h"
#include "ntuser_private.h"
#include "wine/opengl_driver.h"
#include "wine/server.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(win);

static const struct ratio no_dpi;

struct dce
{
    struct list entry;         /* entry in global DCE list */
    HDC         hdc;
    HWND        hwnd;
    HRGN        clip_rgn;
    UINT        flags;
    LONG        count;         /* usage count; 0 or 1 for cache DCEs, always 1 for window DCEs,
                                  always >= 1 for class DCEs */
};

static struct list dce_list = LIST_INIT(dce_list);

#define DCE_CACHE_SIZE 64

static struct list window_surfaces = LIST_INIT( window_surfaces );
static pthread_mutex_t surfaces_lock = PTHREAD_MUTEX_INITIALIZER;

/* A background erase that reaches the screen before the repaint that follows it
 * shows as a flicker: erase_now() paints the erase synchronously from
 * set_window_pos(), the repaint only arrives with the next WM_PAINT, and any
 * surface flush in between hands the erased state to the compositor on its own.
 * Remember the surface an erase went to and hold its flushes back while the
 * window's thread still has paint work queued, for a bounded time. */
static BOOL get_update_flags( HWND hwnd, HWND *child, UINT *flags );
static void flush_window_surface( struct window_surface *surface, BOOL compose );
static pthread_mutex_t erase_hold_lock = PTHREAD_MUTEX_INITIALIZER;
static struct window_surface *erase_hold_surface;  /* identity only, never dereferenced */
static DWORD erase_hold_until;
#define ERASE_HOLD_MS 500

/*******************************************************************
 * Dummy window surface for windows that shouldn't get painted.
 */

static void dummy_surface_set_clip( struct window_surface *window_surface, const RECT *rects, UINT count )
{
    /* nothing to do */
}

static BOOL dummy_surface_flush( struct window_surface *window_surface, const RECT *rect, const RECT *dirty,
                                 const BITMAPINFO *color_info, const void *color_bits, BOOL shape_changed,
                                 const BITMAPINFO *shape_info, const void *shape_bits )
{
    /* nothing to do */
    return TRUE;
}

static void dummy_surface_destroy( struct window_surface *window_surface )
{
    /* nothing to do */
}

static const struct window_surface_funcs dummy_surface_funcs =
{
    .size = 0, /* never allocated */
    .set_clip = dummy_surface_set_clip,
    .flush = dummy_surface_flush,
    .destroy = dummy_surface_destroy
};

struct window_surface dummy_surface =
{
    .funcs = &dummy_surface_funcs,
    .ref = 1,
    .rect = {.right = 1, .bottom = 1},
    .mutex = PTHREAD_MUTEX_INITIALIZER,
};

/*******************************************************************
 * Off-screen window surface.
 */

static void offscreen_window_surface_set_clip( struct window_surface *surface, const RECT *rects, UINT count )
{
}

static BOOL offscreen_window_surface_flush( struct window_surface *surface, const RECT *rect, const RECT *dirty,
                                            const BITMAPINFO *color_info, const void *color_bits, BOOL shape_changed,
                                            const BITMAPINFO *shape_info, const void *shape_bits )
{
    return TRUE;
}

static void offscreen_window_surface_destroy( struct window_surface *surface )
{
}

static const struct window_surface_funcs offscreen_window_surface_funcs =
{
    .size = sizeof(struct window_surface),
    .set_clip = offscreen_window_surface_set_clip,
    .flush = offscreen_window_surface_flush,
    .destroy = offscreen_window_surface_destroy
};

static void create_offscreen_window_surface( HWND hwnd, const RECT *surface_rect, struct window_surface **window_surface )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    struct window_surface *previous;
    BITMAPINFO *info = (BITMAPINFO *)buffer;

    TRACE( "hwnd %p, surface_rect %s, window_surface %p.\n", hwnd, wine_dbgstr_rect( surface_rect ), window_surface );

    /* check that old surface is an offscreen_window_surface, or release it */
    if ((previous = *window_surface) && previous->funcs == &offscreen_window_surface_funcs) return;

    memset( info, 0, sizeof(*info) );
    info->bmiHeader.biSize        = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth       = surface_rect->right;
    info->bmiHeader.biHeight      = -surface_rect->bottom; /* top-down */
    info->bmiHeader.biPlanes      = 1;
    info->bmiHeader.biBitCount    = 32;
    info->bmiHeader.biSizeImage   = get_dib_image_size( info );
    info->bmiHeader.biCompression = BI_RGB;

    *window_surface = window_surface_create( &offscreen_window_surface_funcs, hwnd, surface_rect, info, 0 );

    if (previous) window_surface_release( previous );
}

struct scaled_surface
{
    struct window_surface  header;
    struct window_surface *target_surface;
    UINT                   dpi;
    struct ratio           scale;
};

static struct scaled_surface *get_scaled_surface( struct window_surface *window_surface )
{
    return CONTAINING_RECORD( window_surface, struct scaled_surface, header );
}

static void scaled_surface_set_clip( struct window_surface *window_surface, const RECT *rects, UINT count )
{
    struct scaled_surface *surface = get_scaled_surface( window_surface );
    HRGN hrgn = map_dpi_region( window_surface->clip_region, surface->dpi * surface->scale.den, surface->scale.num );
    window_surface_set_clip( surface->target_surface, hrgn );
    if (hrgn) NtGdiDeleteObjectApp( hrgn );
}

static BOOL scaled_surface_flush( struct window_surface *window_surface, const RECT *rect, const RECT *dirty,
                                  const BITMAPINFO *color_info, const void *color_bits, BOOL shape_changed,
                                  const BITMAPINFO *shape_info, const void *shape_bits )
{
    struct scaled_surface *surface = get_scaled_surface( window_surface );
    RECT src = *dirty, dst;
    HDC hdc_dst, hdc_src;

    src.left &= ~7;
    src.top &= ~7;
    src.right = (src.right + 7) & ~7;
    src.bottom = (src.bottom + 7) & ~7;

    dst = map_dpi_rect( src, surface->dpi * surface->scale.den, surface->scale.num );

    hdc_dst = NtGdiCreateCompatibleDC( 0 );
    hdc_src = NtGdiCreateCompatibleDC( 0 );

    NtGdiSelectBitmap( hdc_src, window_surface->color_bitmap );
    NtGdiSelectBitmap( hdc_dst, surface->target_surface->color_bitmap );

    /* FIXME: implement HALFTONE with alpha for layered surfaces */
    if (!window_surface->alpha_mask) set_stretch_blt_mode( hdc_dst, STRETCH_HALFTONE );

    NtGdiStretchBlt( hdc_dst, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                     hdc_src, src.left, src.top, src.right - src.left, src.bottom - src.top,
                     SRCCOPY, 0 );

    NtGdiDeleteObjectApp( hdc_dst );
    NtGdiDeleteObjectApp( hdc_src );

    window_surface_lock( surface->target_surface );
    add_bounds_rect( &surface->target_surface->bounds, &dst );
    window_surface_unlock( surface->target_surface );

    if (shape_changed)
    {
        HRGN hrgn = map_dpi_region( window_surface->shape_region, surface->dpi * surface->scale.den, surface->scale.num );
        window_surface_set_shape( surface->target_surface, hrgn );
        if (hrgn) NtGdiDeleteObjectApp( hrgn );

        window_surface_set_layered( surface->target_surface, window_surface->color_key,
                                    window_surface->alpha_bits, window_surface->alpha_mask );
    }

    flush_window_surface( surface->target_surface, FALSE ); /* the stretched bits hold the layered children */
    return TRUE;
}

static void scaled_surface_destroy( struct window_surface *window_surface )
{
    struct scaled_surface *surface = get_scaled_surface( window_surface );
    window_surface_release( surface->target_surface );
}

static const struct window_surface_funcs scaled_surface_funcs =
{
    .size = sizeof(struct scaled_surface),
    .set_clip = scaled_surface_set_clip,
    .flush = scaled_surface_flush,
    .destroy = scaled_surface_destroy
};

static void scaled_surface_set_target( struct scaled_surface *surface, struct window_surface *target, struct ratio scale )
{
    if (surface->target_surface) window_surface_release( surface->target_surface );
    window_surface_add_ref( (surface->target_surface = target) );
    surface->scale = scale;
}

static struct window_surface *scaled_surface_create( HWND hwnd, const RECT *surface_rect, UINT dpi, struct ratio scale,
                                                     struct window_surface *target_surface )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    struct window_surface *window_surface;
    struct scaled_surface *surface;

    memset( info, 0, sizeof(*info) );
    info->bmiHeader.biSize        = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth       = surface_rect->right;
    info->bmiHeader.biHeight      = -surface_rect->bottom; /* top-down */
    info->bmiHeader.biPlanes      = 1;
    info->bmiHeader.biBitCount    = 32;
    info->bmiHeader.biSizeImage   = get_dib_image_size( info );
    info->bmiHeader.biCompression = BI_RGB;

    if ((window_surface = window_surface_create( &scaled_surface_funcs, hwnd, surface_rect, info, 0 )))
    {
        surface = get_scaled_surface( window_surface );
        surface->dpi = dpi;
        scaled_surface_set_target( surface, target_surface, scale );
    }

    return window_surface;
}

static RECT get_surface_rect( RECT rect )
{
    OffsetRect( &rect, -rect.left, -rect.top );

    rect.left &= ~127;
    rect.top  &= ~127;
    rect.right  = max( rect.left + 128, (rect.right + 127) & ~127 );
    rect.bottom = max( rect.top + 128, (rect.bottom + 127) & ~127 );

    return rect;
}

void create_window_surface( HWND hwnd, BOOL create_layered, const RECT *surface_rect, struct ratio scale,
                            struct window_surface **window_surface )
{
    struct window_surface *previous, *driver_surface;
    UINT dpi = get_dpi_for_window( hwnd );
    RECT monitor_rect;

    monitor_rect = get_surface_rect( map_dpi_rect( *surface_rect, dpi * scale.den, scale.num ) );
    if ((driver_surface = get_driver_window_surface( *window_surface, scale )))
    {
        /* reuse the underlying driver surface only if it also matches the target monitor rect */
        if (EqualRect( &driver_surface->rect, &monitor_rect )) window_surface_add_ref( driver_surface );
        else window_surface_add_ref( (driver_surface = &dummy_surface) );
    }

    if (!user_driver->pCreateWindowSurface( hwnd, create_layered, &monitor_rect, &driver_surface ))
    {
        if (driver_surface) window_surface_release( driver_surface );
        if (*window_surface)
        {
            /* create an offscreen window surface if the driver doesn't implement CreateWindowSurface */
            create_offscreen_window_surface( hwnd, surface_rect, window_surface );
        }
        return;
    }

    if (!driver_surface || (dpi == scale.num && scale.den == 1))
    {
        if (*window_surface) window_surface_release( *window_surface );
        *window_surface = driver_surface;
        return;
    }

    /* reuse previous scaling surface, update its target to the driver surface */
    if ((previous = *window_surface) && previous->funcs == &scaled_surface_funcs)
    {
        struct scaled_surface *surface = get_scaled_surface( previous );
        scaled_surface_set_target( surface, driver_surface, scale );
        window_surface_release( driver_surface );
        return;
    }
    if (previous) window_surface_release( previous );

    *window_surface = scaled_surface_create( hwnd, surface_rect, dpi, scale, driver_surface );
    window_surface_release( driver_surface );
}

struct window_surface *get_driver_window_surface( struct window_surface *surface, struct ratio scale )
{
    if (!surface || surface == &dummy_surface) return surface;
    if (surface->funcs != &scaled_surface_funcs) return surface;
    if (memcmp( &get_scaled_surface( surface )->scale, &scale, sizeof(scale) )) return &dummy_surface;
    return get_scaled_surface( surface )->target_surface;
}

/* window surface common helpers */

static UINT get_color_component( UINT color, UINT mask )
{
    int shift;
    for (shift = 0; !(mask & 1); shift++) mask >>= 1;
    return (color * mask / 255) << shift;
}

static COLORREF get_color_key( const BITMAPINFO *info, COLORREF color_key )
{
    if (color_key == CLR_INVALID) return CLR_INVALID;
    if (info->bmiHeader.biBitCount <= 8) return CLR_INVALID;
    if (color_key & (1 << 24)) /* PALETTEINDEX */ return 0;
    if (color_key >> 16 == 0x10ff) /* DIBINDEX */ return 0;

    if (info->bmiHeader.biCompression == BI_BITFIELDS)
    {
        UINT *masks = (UINT *)info->bmiColors;
        return get_color_component( GetRValue( color_key ), masks[0] ) |
               get_color_component( GetGValue( color_key ), masks[1] ) |
               get_color_component( GetBValue( color_key ), masks[2] );
    }

    return (GetRValue( color_key ) << 16) | (GetGValue( color_key ) << 8) | GetBValue( color_key );
}

static void set_surface_shape_rect( BYTE *bits, UINT stride, const RECT *rect )
{
    BYTE *begin = bits + rect->top * stride, *end = bits + rect->bottom * stride;
    UINT l = rect->left / 8, l_mask, r = rect->right / 8, r_mask;

    /* 1bpp bitmaps use MSB for lowest X */
    l_mask = (1 << (8 - (rect->left & 7))) - 1;
    r_mask = (1 << (8 - (rect->right & 7))) - 1;
    if (r_mask == 0xff) { r--; r_mask = 0; } /* avoid writing to the next byte */

    if (rect->right - rect->left == 8 * stride) memset( begin, 0xff, end - begin );
    else if (l == r) for (bits = begin; bits < end; bits += stride) bits[l] |= l_mask & r_mask;
    else if (l < r)
    {
        for (bits = begin; bits < end; bits += stride)
        {
            bits[l] |= l_mask;
            memset( bits + l + 1, 0xff, r - l - 1 );
            bits[r] |= ~r_mask;
        }
    }
}

static void *window_surface_get_shape( struct window_surface *surface, BITMAPINFO *info )
{
    struct bitblt_coords coords = {0};
    struct gdi_image_bits gdi_bits;
    BITMAPOBJ *bmp;

    if (!(bmp = GDI_GetObjPtr( surface->shape_bitmap, NTGDI_OBJ_BITMAP ))) return NULL;
    get_image_from_bitmap( bmp, info, &gdi_bits, &coords );
    GDI_ReleaseObj( surface->shape_bitmap );

    return gdi_bits.ptr;
}

static BYTE shape_from_alpha_mask( UINT32 *bits, UINT32 alpha_mask, UINT32 alpha )
{
    BYTE i, bit, mask = 0;
    for (i = 0, bit = 7; i < 8; i++, bit--) mask |= ((bits[i] & alpha_mask) == alpha) << bit;
    return ~mask;
}

static BYTE shape_from_color_key_16( UINT16 *bits, UINT16 color_mask, UINT16 color_key )
{
    BYTE i, bit, mask = 0;
    for (i = 0, bit = 7; i < 8; i++, bit--) mask |= ((bits[i] & color_mask) == color_key) << bit;
    return ~mask;
}

static BYTE shape_from_color_key_32( UINT32 *bits, UINT32 color_mask, UINT32 color_key )
{
    BYTE i, bit, mask = 0;
    for (i = 0, bit = 7; i < 8; i++, bit--) mask |= ((bits[i] & color_mask) == color_key) << bit;
    return ~mask;
}

static BOOL set_surface_shape( struct window_surface *surface, const RECT *rect, const RECT *dirty,
                               const BITMAPINFO *color_info, void *color_bits )
{
    UINT width, height, x, y, shape_stride, color_stride, alpha_mask = surface->alpha_mask;
    char shape_buf[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *shape_info = (BITMAPINFO *)shape_buf;
    COLORREF color_key = surface->color_key;
    void *shape_bits, *old_shape = NULL;
    RECT *shape_rect, tmp_rect;
    WINEREGION *data;
    BOOL ret, is_new;

    width = color_info->bmiHeader.biWidth;
    height = abs( color_info->bmiHeader.biHeight );
    assert( !(width & 7) ); /* expect 1bpp bitmap to be aligned on bytes */

    if ((is_new = !surface->shape_bitmap)) surface->shape_bitmap = NtGdiCreateBitmap( width, height, 1, 1, NULL );
    if (!(shape_bits = window_surface_get_shape( surface, shape_info ))) return FALSE;

    if (!is_new)
    {
        old_shape = malloc( shape_info->bmiHeader.biSizeImage );
        memcpy( old_shape, shape_bits, shape_info->bmiHeader.biSizeImage );
    }

    color_stride = color_info->bmiHeader.biSizeImage / height;
    shape_stride = shape_info->bmiHeader.biSizeImage / abs( shape_info->bmiHeader.biHeight );

    if (!surface->shape_region) set_surface_shape_rect( shape_bits, shape_stride, dirty );
    else if ((data = GDI_GetObjPtr( surface->shape_region, NTGDI_OBJ_REGION )))
    {
        if (EqualRect( rect, dirty )) memset( shape_bits, 0, shape_info->bmiHeader.biSizeImage );
        for (shape_rect = data->rects; shape_rect < data->rects + data->numRects; shape_rect++)
        {
            if (!intersect_rect( &tmp_rect, shape_rect, dirty )) continue;
            set_surface_shape_rect( shape_bits, shape_stride, &tmp_rect );
        }
        GDI_ReleaseObj( surface->shape_region );
    }

    switch (color_info->bmiHeader.biBitCount)
    {
    case 16:
    {
        UINT *masks = (UINT *)color_info->bmiColors, color_mask;
        BYTE *shape = shape_bits, *color = color_bits;

        if (color_key == CLR_INVALID) color_mask = 0;
        else color_mask = masks[0] | masks[1] | masks[2];
        if (!color_mask) break;

        color += dirty->top * color_stride;
        shape += dirty->top * shape_stride;

        for (y = dirty->top; y < dirty->bottom; y++, color += color_stride, shape += shape_stride)
        {
            for (x = dirty->left; x < dirty->right; x += 8)
            {
                shape[x / 8] &= shape_from_color_key_16( (UINT16 *)color + x, color_mask, color_key );
            }
        }
        break;
    }
    case 24: case 32:
    {
        BYTE *shape = shape_bits, *color = color_bits;
        UINT color_mask, alpha = 0;

        if (color_key == CLR_INVALID) color_mask = 0;
        else if (color_info->bmiHeader.biCompression == BI_RGB) color_mask = 0xffffff;
        else
        {
            UINT *masks = (UINT *)color_info->bmiColors;
            color_mask = masks[0] | masks[1] | masks[2];
        }
        if (!alpha_mask && !color_mask) break;
        if (!alpha_mask) alpha = -1;

        color += dirty->top * color_stride;
        shape += dirty->top * shape_stride;

        for (y = dirty->top; y < dirty->bottom; y++, color += color_stride, shape += shape_stride)
        {
            for (x = dirty->left; x < dirty->right; x += 8)
            {
                shape[x / 8] &= shape_from_alpha_mask( (UINT32 *)color + x, alpha_mask, alpha );
                shape[x / 8] &= shape_from_color_key_32( (UINT32 *)color + x, color_mask, color_key );
            }
        }
        break;
    }
    }

    ret = is_new || memcmp( old_shape, shape_bits, shape_info->bmiHeader.biSizeImage );
    free( old_shape );
    return ret;
}

static BOOL clear_surface_shape( struct window_surface *surface )
{
    if (!surface->shape_bitmap) return FALSE;
    NtGdiDeleteObjectApp( surface->shape_bitmap );
    surface->shape_bitmap = 0;
    return TRUE;
}

static BOOL update_surface_shape( struct window_surface *surface, const RECT *rect, const RECT *dirty,
                                  const BITMAPINFO *color_info, void *color_bits )
{
    if (surface == &dummy_surface) return FALSE;

    if (surface->shape_region || surface->alpha_mask || surface->color_key != CLR_INVALID)
        return set_surface_shape( surface, rect, dirty, color_info, color_bits );
    else
        return clear_surface_shape( surface );
}

static void *window_surface_get_color( struct window_surface *surface, BITMAPINFO *info )
{
    struct bitblt_coords coords = {0};
    struct gdi_image_bits gdi_bits;
    BITMAPOBJ *bmp;

    if (surface == &dummy_surface)
    {
        static BITMAPINFOHEADER header = {.biSize = sizeof(header), .biWidth = 1, .biHeight = 1,
                                          .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB};
        static DWORD dummy_data;

        info->bmiHeader = header;
        return &dummy_data;
    }

    if (!(bmp = GDI_GetObjPtr( surface->color_bitmap, NTGDI_OBJ_BITMAP ))) return NULL;
    get_image_from_bitmap( bmp, info, &gdi_bits, &coords );
    GDI_ReleaseObj( surface->color_bitmap );

    return gdi_bits.ptr;
}

struct window_surface *window_surface_create( const struct window_surface_funcs *funcs, HWND hwnd,
                                              const RECT *rect, BITMAPINFO *info, HBITMAP bitmap )
{
    struct window_surface *surface;

    if (!(surface = calloc( 1, funcs->size ))) return NULL;
    surface->funcs = funcs;
    surface->ref = 1;
    surface->hwnd = hwnd;
    surface->rect = *rect;
    surface->color_key = CLR_INVALID;
    surface->alpha_bits = -1;
    surface->alpha_mask = 0;
    reset_bounds( &surface->bounds );

    if (!bitmap) bitmap = NtGdiCreateDIBSection( 0, NULL, 0, info, DIB_RGB_COLORS, 0, 0, 0, NULL );
    if (!(surface->color_bitmap = bitmap))
    {
        free( surface );
        return NULL;
    }

    pthread_mutex_init( &surface->mutex, NULL );

    memset( window_surface_get_color( surface, info ), 0x00, info->bmiHeader.biSizeImage );

    TRACE( "created surface %p for hwnd %p rect %s\n", surface, hwnd, wine_dbgstr_rect( &surface->rect ) );
    return surface;
}

void window_surface_add_ref( struct window_surface *surface )
{
    InterlockedIncrement( &surface->ref );
}

void window_surface_release( struct window_surface *surface )
{
    ULONG ret = InterlockedDecrement( &surface->ref );
    if (!ret)
    {
        if (surface != &dummy_surface) pthread_mutex_destroy( &surface->mutex );
        if (surface->clip_region) NtGdiDeleteObjectApp( surface->clip_region );
        if (surface->color_bitmap) NtGdiDeleteObjectApp( surface->color_bitmap );
        if (surface->shape_bitmap) NtGdiDeleteObjectApp( surface->shape_bitmap );
        surface->funcs->destroy( surface );
        if (surface != &dummy_surface) free( surface );
    }
}

void window_surface_lock( struct window_surface *surface )
{
    if (surface == &dummy_surface) return;
    pthread_mutex_lock( &surface->mutex );
}

void window_surface_unlock( struct window_surface *surface )
{
    if (surface == &dummy_surface) return;
    pthread_mutex_unlock( &surface->mutex );
}

/* an erase_now() erase went to the window's surface: hold that surface's flushes
 * until the repaint has been queued out, see erase_hold_surface */
static void hold_surface_after_erase( HWND hwnd )
{
    struct window_surface *surface;
    HWND root = NtUserGetAncestor( hwnd, GA_ROOT );
    WND *win;

    if (!(win = get_win_ptr( root )) || win == WND_DESKTOP || win == WND_OTHER_PROCESS) return;
    surface = win->surface;
    release_win_ptr( win );
    if (!surface || surface == &dummy_surface) return;

    pthread_mutex_lock( &erase_hold_lock );
    erase_hold_surface = surface;
    erase_hold_until = NtGetTickCount() + ERASE_HOLD_MS;
    pthread_mutex_unlock( &erase_hold_lock );
}

/* does the window or any window below it still have an update region? */
static BOOL window_tree_needs_paint( HWND hwnd )
{
    UINT flags = UPDATE_PAINT | UPDATE_INTERNALPAINT | UPDATE_ALLCHILDREN;
    HWND child = 0;

    return get_update_flags( hwnd, &child, &flags ) && flags;
}

static BOOL surface_flush_held( struct window_surface *surface )
{
    BOOL held = FALSE;

    pthread_mutex_lock( &erase_hold_lock );
    if (erase_hold_surface == surface)
    {
        if ((int)(NtGetTickCount() - erase_hold_until) >= 0) erase_hold_surface = NULL;
        /* a non-client area is validated before WM_NCPAINT is sent, so a paint
         * message still being handled on this thread counts as queued work too */
        else if (!get_user_thread_info()->paint_depth && !window_tree_needs_paint( surface->hwnd ))
            erase_hold_surface = NULL;
        else held = TRUE;
    }
    pthread_mutex_unlock( &erase_hold_lock );
    return held;
}

/* A child window that was given a bitmap through UpdateLayeredWindow() shows that bitmap over
 * everything its top-level window draws, and nothing of its own GDI output (measured on
 * Windows 10: over the parent's current content also when the parent has WS_CLIPCHILDREN,
 * over a sibling that is above it in the Z order, and the DC of the parent does not return
 * the bitmap).  The bitmap is kept here and composed over the bits of the top-level's
 * surface while they are flushed; the surface itself never holds it.
 * A child of another process below a top-level window of this one is in the list too: the
 * server tells of it, and its bitmap is a view of the section that the other process draws
 * into (update_foreign_layered_child()). */
struct layered_child
{
    struct list   entry;
    HWND          hwnd;
    HWND          toplevel;    /* for a window of another process: the top-level window that was told of it */
    UINT          serial;      /* for a window of another process: serial of the section behind dib */
    HWND          parent;
    RECT          rect;        /* window rect relative to the parent's client area */
    BOOL          visible;
    UINT          flags;       /* ULW_* flags */
    BLENDFUNCTION blend;
    COLORREF      key;
    int           width;
    int           height;
    HBITMAP       dib;         /* DIB section holding bits */
    DWORD        *bits;        /* top-down, 32 bpp */
};

struct layered_saved
{
    struct list entry;
    RECT        rect;
    DWORD       bits[1];
};

static struct list layered_children = LIST_INIT( layered_children );
static pthread_mutex_t layered_children_lock = PTHREAD_MUTEX_INITIALIZER;
static LONG layered_children_count;

static struct layered_child *find_layered_child( HWND hwnd )
{
    struct layered_child *child;

    LIST_FOR_EACH_ENTRY( child, &layered_children, struct layered_child, entry )
        if (child->hwnd == hwnd) return child;
    return NULL;
}

/* visible part of the client area of a layered child's parent in screen coordinates, with the
 * top-level window whose surface it is drawn to and the screen rectangle of that surface */
static RGNDATA *get_layered_parent_region( HWND parent, HWND *top_win, RECT *top_rect, RECT *client_rect )
{
    RGNDATA *data = NULL;
    NTSTATUS status;
    size_t size = 256;

    do
    {
        if (!(data = malloc( sizeof(*data) + size - 1 ))) return NULL;

        SERVER_START_REQ( get_visible_region )
        {
            req->window = wine_server_user_handle( parent );
            req->flags  = 0;
            wine_server_set_reply( req, data->Buffer, size );
            if (!(status = wine_server_call( req )))
            {
                data->rdh.dwSize   = sizeof(data->rdh);
                data->rdh.iType    = RDH_RECTANGLES;
                data->rdh.nCount   = wine_server_reply_size( reply ) / sizeof(RECT);
                data->rdh.nRgnSize = wine_server_reply_size( reply );
                *top_win     = wine_server_ptr_handle( reply->top_win );
                *top_rect    = wine_server_get_rect( reply->top_rect );
                *client_rect = wine_server_get_rect( reply->win_rect );
            }
            else size = reply->total_size;
        }
        SERVER_END_REQ;
        if (status)
        {
            free( data );
            data = NULL;
        }
    } while (status == STATUS_BUFFER_OVERFLOW);

    return data;
}

static inline DWORD blend_layered_pixel( DWORD dst, DWORD src, const struct layered_child *child, DWORD key )
{
    UINT r = (src >> 16) & 0xff, g = (src >> 8) & 0xff, b = src & 0xff, a = 255;

    if ((child->flags & ULW_COLORKEY) && (src & 0xffffff) == key) return dst;
    if (child->flags & ULW_ALPHA)
    {
        UINT alpha = child->blend.SourceConstantAlpha;

        if (child->blend.AlphaFormat & AC_SRC_ALPHA) a = src >> 24;
        if (alpha != 255)
        {
            r = (r * alpha + 127) / 255;
            g = (g * alpha + 127) / 255;
            b = (b * alpha + 127) / 255;
            a = (a * alpha + 127) / 255;
        }
        if (a != 255)
        {
            r = min( 255, r + (((dst >> 16) & 0xff) * (255 - a) + 127) / 255 );
            g = min( 255, g + (((dst >> 8) & 0xff) * (255 - a) + 127) / 255 );
            b = min( 255, b + ((dst & 0xff) * (255 - a) + 127) / 255 );
        }
    }
    return (dst & 0xff000000) | (r << 16) | (g << 8) | b;
}

static inline DWORD *get_surface_row( const BITMAPINFO *info, void *bits, int y )
{
    int height = abs( info->bmiHeader.biHeight );
    if (info->bmiHeader.biHeight > 0) y = height - 1 - y;
    return (DWORD *)bits + y * info->bmiHeader.biWidth;
}

/* blend the layered children of a top-level window over the dirty part of its surface bits;
 * the pixels they cover are saved and put back by restore_layered_children() after the flush */
static void compose_layered_children( struct window_surface *surface, const RECT *dirty, const BITMAPINFO *info,
                                      void *bits, struct list *saved_list )
{
    RECT surface_rect = { 0, 0, info->bmiHeader.biWidth, abs( info->bmiHeader.biHeight ) };
    struct layered_child *child;

    if (!ReadNoFence( &layered_children_count )) return;
    if (info->bmiHeader.biBitCount != 32) return;
    if (info->bmiHeader.biCompression == BI_BITFIELDS)
    {
        const DWORD *masks = (const DWORD *)info->bmiColors;
        if (masks[0] != 0xff0000 || masks[1] != 0x00ff00 || masks[2] != 0x0000ff) return;
    }
    else if (info->bmiHeader.biCompression != BI_RGB) return;

    pthread_mutex_lock( &layered_children_lock );
    LIST_FOR_EACH_ENTRY( child, &layered_children, struct layered_child, entry )
    {
        DWORD key = (GetRValue( child->key ) << 16) | (GetGValue( child->key ) << 8) | GetBValue( child->key );
        RECT top_rect, client_rect, child_rect, *rects;
        RGNDATA *data;
        HWND top_win;
        UINT i;

        if (!child->visible || !child->bits) continue;
        if (!(data = get_layered_parent_region( child->parent, &top_win, &top_rect, &client_rect ))) continue;
        if (top_win != surface->hwnd)
        {
            free( data );
            continue;
        }

        /* the child in the coordinates of the surface bits */
        child_rect = child->rect;
        OffsetRect( &child_rect, client_rect.left - top_rect.left, client_rect.top - top_rect.top );
        child_rect.right = min( child_rect.right, child_rect.left + child->width );
        child_rect.bottom = min( child_rect.bottom, child_rect.top + child->height );

        rects = (RECT *)data->Buffer;
        for (i = 0; i < data->rdh.nCount; i++)
        {
            struct layered_saved *saved;
            RECT rect = rects[i];
            int x, y, width;

            OffsetRect( &rect, -top_rect.left, -top_rect.top );
            if (!intersect_rect( &rect, &rect, &child_rect )) continue;
            if (!intersect_rect( &rect, &rect, dirty )) continue;
            if (!intersect_rect( &rect, &rect, &surface_rect )) continue;

            width = rect.right - rect.left;
            if (!(saved = malloc( offsetof( struct layered_saved, bits[width * (rect.bottom - rect.top)] ) ))) continue;
            saved->rect = rect;
            list_add_head( saved_list, &saved->entry );

            for (y = rect.top; y < rect.bottom; y++)
            {
                DWORD *dst = get_surface_row( info, bits, y ) + rect.left;
                const DWORD *src = child->bits + (y - child_rect.top) * child->width + rect.left - child_rect.left;

                memcpy( saved->bits + (y - rect.top) * width, dst, width * sizeof(*dst) );
                for (x = 0; x < width; x++) dst[x] = blend_layered_pixel( dst[x], src[x], child, key );
            }
        }
        free( data );
    }
    pthread_mutex_unlock( &layered_children_lock );
}

static void restore_layered_children( const BITMAPINFO *info, void *bits, struct list *saved_list )
{
    struct layered_saved *saved, *next;

    /* newest first: a pixel covered by two children was saved twice */
    LIST_FOR_EACH_ENTRY_SAFE( saved, next, saved_list, struct layered_saved, entry )
    {
        int y, width = saved->rect.right - saved->rect.left;

        for (y = saved->rect.top; y < saved->rect.bottom; y++)
            memcpy( get_surface_row( info, bits, y ) + saved->rect.left,
                    saved->bits + (y - saved->rect.top) * width, width * sizeof(DWORD) );
        list_remove( &saved->entry );
        free( saved );
    }
}

/* keep the bitmap of a layered child window; bits holds width x height top-down 32 bpp pixels,
 * of which the rows and columns of rect have changed */
BOOL set_layered_child_bitmap( HWND hwnd, const DWORD *bits, int width, int height, const RECT *rect,
                               COLORREF key, const BLENDFUNCTION *blend, UINT flags )
{
    struct layered_child *child;
    RECT update = *rect;
    DWORD *new_bits = NULL;
    int y;

    pthread_mutex_lock( &layered_children_lock );
    if (!(child = find_layered_child( hwnd )))
    {
        if (!(child = calloc( 1, sizeof(*child) )))
        {
            pthread_mutex_unlock( &layered_children_lock );
            return FALSE;
        }
        child->hwnd = hwnd;
        list_add_tail( &layered_children, &child->entry );
        InterlockedIncrement( &layered_children_count );
    }
    if (!child->bits || child->width != width || child->height != height)
    {
        BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB }};
        HBITMAP dib;

        /* a DIB section, so that the bitmap can be blended over a client surface's frames too,
         * see window_compose_layered_windows() */
        if (!(dib = NtGdiCreateDIBSection( 0, NULL, 0, &info, DIB_RGB_COLORS, 0, 0, 0, (void **)&new_bits )))
        {
            pthread_mutex_unlock( &layered_children_lock );
            return FALSE;
        }
        if (child->dib) NtGdiDeleteObjectApp( child->dib );
        child->dib = dib;
        child->bits = new_bits;
        child->width = width;
        child->height = height;
        SetRect( &update, 0, 0, width, height );
    }
    for (y = update.top; y < update.bottom; y++)
        memcpy( child->bits + y * width + update.left, bits + y * width + update.left,
                (update.right - update.left) * sizeof(*bits) );
    child->key = key;
    child->blend = *blend;
    child->flags = flags;
    pthread_mutex_unlock( &layered_children_lock );
    return TRUE;
}

/* where a layered child window is: its parent, its window rect in the parent's client area */
void set_layered_child_pos( HWND hwnd, HWND parent, const RECT *rect, BOOL visible )
{
    struct layered_child *child;

    pthread_mutex_lock( &layered_children_lock );
    if ((child = find_layered_child( hwnd )))
    {
        child->parent = parent;
        child->rect = *rect;
        child->visible = visible;
    }
    pthread_mutex_unlock( &layered_children_lock );
}

void remove_layered_child( HWND hwnd )
{
    struct layered_child *child;

    if (!ReadNoFence( &layered_children_count )) return;
    pthread_mutex_lock( &layered_children_lock );
    if ((child = find_layered_child( hwnd )))
    {
        list_remove( &child->entry );
        InterlockedDecrement( &layered_children_count );
        if (child->dib) NtGdiDeleteObjectApp( child->dib );
        free( child );
    }
    pthread_mutex_unlock( &layered_children_lock );
}

/* add the place of a layered child window to the bounds of the surface of its top-level
 * window; returns that surface, if this process has it */
static struct window_surface *invalidate_layered_child_surface( HWND hwnd, HWND *toplevel )
{
    struct window_surface *surface = NULL;
    RECT rect, top_rect, client_rect, surface_rect;
    struct layered_child *child;
    HWND parent = 0, top_win;
    RGNDATA *data;
    WND *win;

    *toplevel = 0;
    if (!ReadNoFence( &layered_children_count )) return NULL;
    pthread_mutex_lock( &layered_children_lock );
    if ((child = find_layered_child( hwnd )))
    {
        parent = child->parent;
        rect = child->rect;
    }
    pthread_mutex_unlock( &layered_children_lock );
    if (!parent) return NULL;

    if (!(data = get_layered_parent_region( parent, &top_win, &top_rect, &client_rect ))) return NULL;
    free( data );
    OffsetRect( &rect, client_rect.left - top_rect.left, client_rect.top - top_rect.top );
    *toplevel = top_win;

    if (!(win = get_win_ptr( top_win )) || win == WND_DESKTOP || win == WND_OTHER_PROCESS) return NULL;
    if ((surface = win->surface)) window_surface_add_ref( surface );
    release_win_ptr( win );
    if (!surface) return NULL;

    if (surface == &dummy_surface)
    {
        window_surface_release( surface );
        return NULL;
    }
    window_surface_lock( surface );
    surface_rect = surface->rect;
    OffsetRect( &surface_rect, -surface_rect.left, -surface_rect.top );
    if (intersect_rect( &rect, &rect, &surface_rect )) add_bounds_rect( &surface->bounds, &rect );
    window_surface_unlock( surface );
    return surface;
}

/* the place of a layered child window has to be sent to the screen again */
void invalidate_layered_child( HWND hwnd, BOOL flush )
{
    struct window_surface *surface;
    HWND toplevel;

    surface = invalidate_layered_child_surface( hwnd, &toplevel );

    /* a window that presents through a client surface shows the bitmap over its frames, which
     * it composes when it presents (window_compose_layered_windows()): one that draws on demand
     * has to present its last frame again */
    if (toplevel) present_client_surfaces( toplevel );

    if (!surface) return;
    if (flush) window_surface_flush( surface );
    window_surface_release( surface );
}

/***********************************************************************
 *           update_foreign_layered_child
 *
 * A child window of another process that shows a layered bitmap below a top-level window of
 * this process has a new bitmap, another place, or is gone (the server sends
 * WM_WINE_UPDATELAYEREDCHILD to the top-level window, notify_layered_bitmap()).  That process
 * cannot reach the surface: the bitmap is composed here, as for a child of this process.
 */
void update_foreign_layered_child( HWND toplevel, HWND hwnd )
{
    struct window_surface *old_surface;
    struct layered_child *child;
    UINT serial = 0, flags = 0, blend = 0;
    HWND old_toplevel, parent = 0;
    BOOL known, found, visible = FALSE;
    int width = 0, height = 0;
    HANDLE mapping = 0;
    DWORD *bits = NULL;
    COLORREF key = 0;
    HBITMAP dib = 0;
    RECT rect = {0};

    old_surface = invalidate_layered_child_surface( hwnd, &old_toplevel );  /* the old place */

    pthread_mutex_lock( &layered_children_lock );
    if ((known = (child = find_layered_child( hwnd )) != NULL)) serial = child->serial;
    pthread_mutex_unlock( &layered_children_lock );

    SERVER_START_REQ( get_window_layered_bitmap )
    {
        req->handle = wine_server_user_handle( hwnd );
        req->serial = serial;
        if ((found = !wine_server_call( req )))
        {
            mapping = wine_server_ptr_handle( reply->mapping );
            serial  = reply->serial;
            width   = reply->width;
            height  = reply->height;
            flags   = reply->flags;
            key     = reply->color_key;
            blend   = reply->blend;
            parent  = wine_server_ptr_handle( reply->parent );
            rect    = wine_server_get_rect( reply->window );
            visible = reply->visible;
        }
    }
    SERVER_END_REQ;

    if (mapping)
    {
        BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB }};

        /* the pixels are those of the other process: it draws, this one reads */
        dib = NtGdiCreateDIBSection( 0, mapping, 0, &info, DIB_RGB_COLORS, 0, 0, 0, (void **)&bits );
        NtClose( mapping );
        if (!dib) found = FALSE;
    }

    pthread_mutex_lock( &layered_children_lock );
    child = find_layered_child( hwnd );
    if (found && !child && dib && (child = calloc( 1, sizeof(*child) )))
    {
        child->hwnd = hwnd;
        list_add_tail( &layered_children, &child->entry );
        InterlockedIncrement( &layered_children_count );
    }
    if (found && child)
    {
        if (dib)
        {
            if (child->dib) NtGdiDeleteObjectApp( child->dib );
            child->dib = dib;
            child->bits = bits;
            child->width = width;
            child->height = height;
            child->serial = serial;
            dib = 0;
        }
        child->toplevel = toplevel;
        child->parent = parent;
        child->rect = rect;
        child->visible = visible;
        child->flags = flags;
        child->key = key;
        memcpy( &child->blend, &blend, sizeof(child->blend) );
    }
    else if (child)
    {
        list_remove( &child->entry );
        InterlockedDecrement( &layered_children_count );
        if (child->dib) NtGdiDeleteObjectApp( child->dib );
        free( child );
        child = NULL;
    }
    found = child != NULL;
    pthread_mutex_unlock( &layered_children_lock );
    if (dib) NtGdiDeleteObjectApp( dib );

    /* a window that shows a layered bitmap is not clipped out of the surface region, any other
     * window of another process is */
    if (known != found) update_surface_region( toplevel );

    if (found) invalidate_layered_child( hwnd, TRUE );
    if (old_surface)
    {
        if (!found && old_toplevel) present_client_surfaces( old_toplevel );
        window_surface_flush( old_surface );  /* nothing left to do if it was flushed above */
        window_surface_release( old_surface );
    }
}

/* a top-level window is gone, and with it the windows of other processes below it */
void remove_foreign_layered_children( HWND toplevel )
{
    struct layered_child *child, *next;

    if (!ReadNoFence( &layered_children_count )) return;
    pthread_mutex_lock( &layered_children_lock );
    LIST_FOR_EACH_ENTRY_SAFE( child, next, &layered_children, struct layered_child, entry )
    {
        if (child->toplevel != toplevel) continue;
        list_remove( &child->entry );
        InterlockedDecrement( &layered_children_count );
        if (child->dib) NtGdiDeleteObjectApp( child->dib );
        free( child );
    }
    pthread_mutex_unlock( &layered_children_lock );
}

/* is the layered window above hwnd: a descendant of hwnd, or a descendant of a sibling of hwnd
 * or of one of its ancestors that lies above it in the Z order */
static BOOL is_layered_window_above( HWND layered, HWND hwnd, HWND toplevel )
{
    HWND ancestor, parent, ptr, next;

    if (NtUserIsChild( hwnd, layered )) return TRUE;
    for (ancestor = hwnd; ancestor && ancestor != toplevel; ancestor = parent)
    {
        parent = NtUserGetAncestor( ancestor, GA_PARENT );
        for (ptr = layered; ptr && ptr != toplevel; ptr = next)
        {
            if ((next = NtUserGetAncestor( ptr, GA_PARENT )) == parent) break;
        }
        if (!ptr || ptr == toplevel) continue;
        if (ptr == ancestor) return FALSE;
        /* siblings: the layered one is above if ancestor follows it */
        for (next = NtUserGetWindowRelative( ptr, GW_HWNDNEXT ); next; next = NtUserGetWindowRelative( next, GW_HWNDNEXT ))
            if (next == ancestor) return TRUE;
        return FALSE;
    }
    return FALSE;
}

/***********************************************************************
 *           window_compose_layered_windows
 *
 * Blend the bitmaps of the visible layered child windows that lie above hwnd over hdc, whose
 * origin is the top left corner of the client area of hwnd.  A window that presents through a
 * client surface draws past the window surface, where the bitmaps are composed when it is
 * flushed; its driver calls this for each frame, so that the bitmaps show over the frame as
 * the DWM does on Windows.  With hdc NULL only tells whether there is anything to blend.
 */
BOOL window_compose_layered_windows( HWND hwnd, HDC hdc )
{
    struct layered_child *child;
    HWND toplevel, list[16];
    UINT dpi, count = 0, i;
    RECT client;
    HDC hdc_src;

    BOOL found = FALSE;

    if (!ReadNoFence( &layered_children_count )) return FALSE;
    if (!(toplevel = NtUserGetAncestor( hwnd, GA_ROOT ))) return FALSE;

    pthread_mutex_lock( &layered_children_lock );
    LIST_FOR_EACH_ENTRY( child, &layered_children, struct layered_child, entry )
        if (child->visible && child->dib && count < ARRAY_SIZE(list)) list[count++] = child->hwnd;
    pthread_mutex_unlock( &layered_children_lock );

    for (i = 0; i < count; i++)
    {
        if (NtUserGetAncestor( list[i], GA_ROOT ) != toplevel || !is_layered_window_above( list[i], hwnd, toplevel ))
            list[i] = 0;
        else found = TRUE;
    }
    if (!found || !hdc) return found;

    dpi = NtUserGetWinMonitorDpi( hwnd, MDT_RAW_DPI );
    if (!NtUserGetClientRect( hwnd, &client, dpi )) return TRUE;
    NtUserMapWindowPoints( hwnd, 0, (POINT *)&client, 2, dpi );
    if (!(hdc_src = NtGdiCreateCompatibleDC( 0 ))) return TRUE;

    pthread_mutex_lock( &layered_children_lock );
    for (i = 0; i < count; i++)
    {
        RECT rect;
        HBITMAP old;
        int width, height;

        if (!list[i] || !(child = find_layered_child( list[i] )) || !child->visible || !child->dib) continue;
        if (!NtUserGetWindowRect( child->hwnd, &rect, dpi )) continue;
        OffsetRect( &rect, -client.left, -client.top );
        width = rect.right - rect.left;
        height = rect.bottom - rect.top;

        old = NtGdiSelectBitmap( hdc_src, child->dib );
        if (child->flags & ULW_COLORKEY)
            NtGdiTransparentBlt( hdc, rect.left, rect.top, width, height, hdc_src, 0, 0,
                                 child->width, child->height, child->key );
        else if (child->flags & ULW_ALPHA)
            NtGdiAlphaBlend( hdc, rect.left, rect.top, width, height, hdc_src, 0, 0,
                             child->width, child->height, MAKEFOURCC( child->blend.BlendOp, child->blend.BlendFlags,
                                         child->blend.SourceConstantAlpha, child->blend.AlphaFormat ), 0 );
        else
            NtGdiStretchBlt( hdc, rect.left, rect.top, width, height, hdc_src, 0, 0,
                             child->width, child->height, SRCCOPY, 0 );
        NtGdiSelectBitmap( hdc_src, old );
    }
    pthread_mutex_unlock( &layered_children_lock );
    NtGdiDeleteObjectApp( hdc_src );
    return TRUE;
}

static void flush_window_surface( struct window_surface *surface, BOOL compose )
{
    char color_buf[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    char shape_buf[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *color_info = (BITMAPINFO *)color_buf;
    BITMAPINFO *shape_info = (BITMAPINFO *)shape_buf;
    RECT dirty = surface->rect, bounds;
    void *color_bits;

    if (surface_flush_held( surface ))
    {
        TRACE( "holding flush of hwnd %p, surface %p: repaint still pending\n", surface->hwnd, surface );
        return;
    }

    window_surface_lock( surface );

    /* align bounds / dirty rect to help with 1bpp shape bitmap updates */
    bounds.left = surface->bounds.left & ~7;
    bounds.top = surface->bounds.top;
    bounds.right = (surface->bounds.right + 7) & ~7;
    bounds.bottom = surface->bounds.bottom;

    OffsetRect( &dirty, -dirty.left, -dirty.top );

    if (intersect_rect( &dirty, &dirty, &bounds ) && (color_bits = window_surface_get_color( surface, color_info )))
    {
        BOOL shape_changed = update_surface_shape( surface, &surface->rect, &dirty, color_info, color_bits );
        void *shape_bits = window_surface_get_shape( surface, shape_info );

        struct list saved = LIST_INIT( saved );

        TRACE( "Flushing hwnd %p, surface %p %s, bounds %s, dirty %s\n", surface->hwnd, surface,
               wine_dbgstr_rect( &surface->rect ), wine_dbgstr_rect( &surface->bounds ), wine_dbgstr_rect( &dirty ) );

        if (compose) compose_layered_children( surface, &dirty, color_info, color_bits, &saved );
        if (surface->funcs->flush( surface, &surface->rect, &dirty, color_info, color_bits,
                                   shape_changed, shape_info, shape_bits ))
            reset_bounds( &surface->bounds );
        restore_layered_children( color_info, color_bits, &saved );
    }

    window_surface_unlock( surface );
}

void window_surface_flush( struct window_surface *surface )
{
    flush_window_surface( surface, TRUE );
}

void window_surface_set_layered( struct window_surface *surface, COLORREF color_key, UINT alpha_bits, UINT alpha_mask )
{
    char color_buf[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *color_info = (BITMAPINFO *)color_buf;
    void *color_bits;

    window_surface_lock( surface );
    if ((color_bits = window_surface_get_color( surface, color_info )))
    {
        color_key = get_color_key( color_info, color_key );
        if (color_key != surface->color_key)
        {
            surface->color_key = color_key;
            surface->bounds = surface->rect;
        }
        if (alpha_bits != surface->alpha_bits)
        {
            surface->alpha_bits = alpha_bits;
            surface->bounds = surface->rect;
        }
        if (alpha_mask != surface->alpha_mask)
        {
            surface->alpha_mask = alpha_mask;
            surface->bounds = surface->rect;
        }
    }
    window_surface_unlock( surface );
}

void window_surface_set_clip( struct window_surface *surface, HRGN clip_region )
{
    window_surface_lock( surface );

    if (!clip_region && surface->clip_region)
    {
        TRACE( "hwnd %p, surface %p %s, clearing clip region\n", surface->hwnd, surface,
               wine_dbgstr_rect( &surface->rect ) );

        NtGdiDeleteObjectApp( surface->clip_region );
        surface->clip_region = 0;
        surface->funcs->set_clip( surface, NULL, 0 );
    }
    else if (clip_region && !NtGdiEqualRgn( clip_region, surface->clip_region ))
    {
        static const RECT empty;
        WINEREGION *data;

        TRACE( "hwnd %p, surface %p %s, setting clip region %p\n", surface->hwnd, surface,
               wine_dbgstr_rect( &surface->rect ), clip_region );

        if (!surface->clip_region) surface->clip_region = NtGdiCreateRectRgn( 0, 0, 0, 0 );
        NtGdiCombineRgn( surface->clip_region, clip_region, 0, RGN_COPY );

        if ((data = GDI_GetObjPtr( clip_region, NTGDI_OBJ_REGION )))
        {
            if (!data->numRects) surface->funcs->set_clip( surface, &empty, 1 );
            else surface->funcs->set_clip( surface, data->rects, data->numRects );
            GDI_ReleaseObj( clip_region );
        }
    }

    window_surface_unlock( surface );
}

void window_surface_set_shape( struct window_surface *surface, HRGN shape_region )
{
    window_surface_lock( surface );

    if (!shape_region && surface->shape_region)
    {
        NtGdiDeleteObjectApp( surface->shape_region );
        surface->shape_region = 0;
        surface->bounds = surface->rect;
    }
    else if (shape_region && !NtGdiEqualRgn( shape_region, surface->shape_region ))
    {
        if (!surface->shape_region) surface->shape_region = NtGdiCreateRectRgn( 0, 0, 0, 0 );
        NtGdiCombineRgn( surface->shape_region, shape_region, 0, RGN_COPY );
        surface->bounds = surface->rect;
    }

    window_surface_unlock( surface );

    window_surface_flush( surface );
}

/*******************************************************************
 *           register_window_surface
 *
 * Register a window surface in the global list, possibly replacing another one.
 */
void register_window_surface( struct window_surface *old, struct window_surface *new )
{
    if (old == &dummy_surface) old = NULL;
    if (new == &dummy_surface) new = NULL;
    if (old == new) return;
    pthread_mutex_lock( &surfaces_lock );
    if (old) list_remove( &old->entry );
    if (new) list_add_tail( &window_surfaces, &new->entry );
    pthread_mutex_unlock( &surfaces_lock );
}

/*******************************************************************
 *           flush_window_surfaces
 *
 * Flush pending output from all window surfaces.
 */
void flush_window_surfaces( BOOL idle )
{
    static DWORD last_idle;
    DWORD now;
    struct window_surface *surface;

    pthread_mutex_lock( &surfaces_lock );
    now = NtGetTickCount();
    if (idle) last_idle = now;
    /* if not idle, we only flush if there's evidence that the app never goes idle */
    else if ((int)(now - last_idle) < 50) goto done;

    LIST_FOR_EACH_ENTRY( surface, &window_surfaces, struct window_surface, entry )
        window_surface_flush( surface );
    user_driver->pFlushDisplay();
done:
    pthread_mutex_unlock( &surfaces_lock );
}

/***********************************************************************
 *           dump_rdw_flags
 */
static void dump_rdw_flags(UINT flags)
{
    TRACE("flags:");
    if (flags & RDW_INVALIDATE) TRACE(" RDW_INVALIDATE");
    if (flags & RDW_INTERNALPAINT) TRACE(" RDW_INTERNALPAINT");
    if (flags & RDW_ERASE) TRACE(" RDW_ERASE");
    if (flags & RDW_VALIDATE) TRACE(" RDW_VALIDATE");
    if (flags & RDW_NOINTERNALPAINT) TRACE(" RDW_NOINTERNALPAINT");
    if (flags & RDW_NOERASE) TRACE(" RDW_NOERASE");
    if (flags & RDW_NOCHILDREN) TRACE(" RDW_NOCHILDREN");
    if (flags & RDW_ALLCHILDREN) TRACE(" RDW_ALLCHILDREN");
    if (flags & RDW_UPDATENOW) TRACE(" RDW_UPDATENOW");
    if (flags & RDW_ERASENOW) TRACE(" RDW_ERASENOW");
    if (flags & RDW_FRAME) TRACE(" RDW_FRAME");
    if (flags & RDW_NOFRAME) TRACE(" RDW_NOFRAME");

#define RDW_FLAGS \
    (RDW_INVALIDATE | \
     RDW_INTERNALPAINT | \
     RDW_ERASE | \
     RDW_VALIDATE | \
     RDW_NOINTERNALPAINT | \
     RDW_NOERASE | \
     RDW_NOCHILDREN | \
     RDW_ALLCHILDREN | \
     RDW_UPDATENOW | \
     RDW_ERASENOW | \
     RDW_FRAME | \
     RDW_NOFRAME)

    if (flags & ~RDW_FLAGS) TRACE(" %04x", flags & ~RDW_FLAGS);
    TRACE("\n");
#undef RDW_FLAGS
}

/***********************************************************************
 *           window_clips_clients
 *
 * Whether this window has already been marked as owning client surfaces.
 *
 * The server learns about a custom pixel format asynchronously: for a window
 * that belongs to another thread, set_window_pixel_format() only posts
 * WM_WINE_UPDATEWINDOWSTATE and returns.  A thread that sets the format and
 * then immediately fetches a DC gets a visible region computed while the
 * server still reports paint_flags 0, so that DC is bound to the parent
 * window surface - while the surface region the server hands out a moment
 * later already excludes the window.  Everything painted through that DC is
 * then clipped away by the surface flush, silently and at full cost.  The
 * flag is set synchronously and lives in this process, so ask it directly.
 *
 * This only applies to a DC that would be bound to an ancestor's surface; see
 * the top_win check below.
 */
static BOOL window_clips_clients( HWND hwnd, HWND top_win )
{
    WND *win;
    BOOL ret;

    /* Only when the DC would be bound to an ancestor's surface.  That is the
     * case this flag guards against: as soon as the server learns about the
     * pixel format it subtracts this window's client rect from the ancestor's
     * surface region, so everything painted through such a DC is clipped away.
     * A window that would be given its own surface is not in that race - it
     * loses or keeps that surface in the same apply_window_pos() that tells the
     * server, and forcing it to direct drawing in the meantime throws away the
     * one paint that arrives before the server has caught up. */
    if (hwnd == top_win) return FALSE;

    win = get_win_ptr( hwnd );
    if (!win || win == WND_DESKTOP || win == WND_OTHER_PROCESS) return FALSE;
    ret = !!win->clip_clients;
    release_win_ptr( win );
    return ret;
}

/***********************************************************************
 *           window_presents_offscreen
 *
 * Whether a client surface presents into this child window by copying an
 * offscreen client window into the top-level (set_window_present_offscreen()).
 *
 * The DCs of a window with a pixel format draw straight into the X drawable of
 * the top-level instead of the window surface - harmless while the GL or Vulkan
 * client window sits attached on top and covers that output.  A child renders
 * offscreen, though, and its frame reaches the top-level only through the copy
 * of each present; whatever GDI draws through such a DC in between, typically
 * the erase that RedrawWindow(RDW_ERASE) brings after every resize step, then
 * paints over the presented frame until the next present.  vatSys's map control
 * went blank for most of a drag resize this way (wine-dev issue 549: 312 of 1801
 * frames blank, 0 on Windows 10, where the presented frame stays).  Bound to the
 * top-level surface instead, that output lands in surface bits the flush leaves
 * alone, since the server keeps the client area of a pixel format child out of
 * the surface region (clip_pixel_format_children()).
 *
 * Only a window that has actually presented this way qualifies.  A window whose
 * content is GDI drawing, e.g. a Direct2D target delivered through GDI with a
 * swap chain on the same window, keeps direct drawing (window_clips_clients()).
 */
static BOOL window_presents_offscreen( HWND hwnd, HWND top_win )
{
    WND *win;
    BOOL ret;

    if (hwnd == top_win) return FALSE;
    win = get_win_ptr( hwnd );
    if (!win || win == WND_DESKTOP || win == WND_OTHER_PROCESS) return FALSE;
    ret = !!win->present_offscreen;
    release_win_ptr( win );
    return ret;
}

/***********************************************************************
 *           update_visible_region
 *
 * Set the visible region and X11 drawable for the DC associated to
 * a given window.
 */
static void update_visible_region( struct dce *dce )
{
    struct window_surface *surface = NULL;
    NTSTATUS status;
    HRGN vis_rgn = 0;
    HWND top_win = 0;
    DWORD flags = dce->flags;
    DWORD paint_flags = 0;
    size_t size = 256;
    RECT win_rect, top_rect;
    WND *win;

    /* don't clip siblings if using parent clip region */
    if (flags & DCX_PARENTCLIP) flags &= ~DCX_CLIPSIBLINGS;

    /* fetch the visible region from the server */
    do
    {
        RGNDATA *data = malloc( sizeof(*data) + size - 1 );
        if (!data) return;

        SERVER_START_REQ( get_visible_region )
        {
            req->window  = wine_server_user_handle( dce->hwnd );
            req->flags   = flags;
            wine_server_set_reply( req, data->Buffer, size );
            if (!(status = wine_server_call( req )))
            {
                size_t reply_size = wine_server_reply_size( reply );
                data->rdh.dwSize   = sizeof(data->rdh);
                data->rdh.iType    = RDH_RECTANGLES;
                data->rdh.nCount   = reply_size / sizeof(RECT);
                data->rdh.nRgnSize = reply_size;
                vis_rgn = NtGdiExtCreateRegion( NULL, data->rdh.dwSize + data->rdh.nRgnSize, data );
                top_win     = wine_server_ptr_handle( reply->top_win );
                win_rect    = wine_server_get_rect( reply->win_rect );
                top_rect    = wine_server_get_rect( reply->top_rect );
                paint_flags = reply->paint_flags;
            }
            else size = reply->total_size;
        }
        SERVER_END_REQ;
        free( data );
    } while (status == STATUS_BUFFER_OVERFLOW);

    if (status || !vis_rgn) return;

    if (dce->clip_rgn) NtGdiCombineRgn( vis_rgn, vis_rgn, dce->clip_rgn,
                                        (flags & DCX_INTERSECTRGN) ? RGN_AND : RGN_DIFF );

    /* A window below one that presents by copying each frame into the top-level's
     * drawable, and does not clip its children, is covered by those frames: the
     * server keeps it out of the surface region, non-client area included, and its
     * output goes where the frames are.  GDI then reads the presented frame as it does
     * on Windows, where the blit model puts both into the same redirection
     * surface, and an XOR output inverts the frame - a caret in such a child
     * showed as a white column while its HideCaret()/ShowCaret() pairs cancel
     * on Windows, since the surface held nothing but its initial colour.  A
     * window with a client surface of its own keeps the rules below. */
    if ((paint_flags & SET_WINPOS_PRESENT_COVERED) && !window_clips_clients( dce->hwnd, top_win ))
    {
        TRACE( "hwnd %p is below a window that presents by copy, drawing to the drawable of %p\n", dce->hwnd, top_win );
        surface = NULL;
    }
    /* don't use a surface to paint the client area of OpenGL windows */
    else if (!(((paint_flags & SET_WINPOS_PIXEL_FORMAT) || window_clips_clients( dce->hwnd, top_win )) &&
          user_driver->dc_funcs.pPutImage) || (flags & DCX_WINDOW) ||
        window_presents_offscreen( dce->hwnd, top_win ))
    {
        win = get_win_ptr( top_win );
        if (win && win != WND_DESKTOP && win != WND_OTHER_PROCESS)
        {
            surface = win->surface;
            if (surface) window_surface_add_ref( surface );
            release_win_ptr( win );
        }
    }

    if (surface)
    {
        user_driver->pGetDC( dce->hdc, dce->hwnd, top_win, &win_rect, &top_rect, flags );
        set_visible_region( dce->hdc, vis_rgn, &win_rect, &top_rect, surface, 0, no_dpi );
        window_surface_release( surface );
    }
    else
    {
        struct ratio scale = get_win_monitor_scale( top_win );
        RECT window_rect, toplevel_rect;
        UINT dpi;

        dpi = get_dpi_for_window( top_win );

        window_rect = map_rect_virt_to_raw( win_rect, dpi );
        toplevel_rect = map_rect_virt_to_raw( top_rect, dpi );
        user_driver->pGetDC( dce->hdc, dce->hwnd, top_win, &window_rect, &toplevel_rect, flags );

        SetRectEmpty( &top_rect );
        set_visible_region( dce->hdc, vis_rgn, &win_rect, &top_rect, NULL, dpi, scale );
    }
}

/***********************************************************************
 *           release_dce
 */
static void release_dce( struct dce *dce )
{
    if (!dce->hwnd) return;  /* already released */

    set_visible_region( dce->hdc, 0, &dummy_surface.rect, &dummy_surface.rect, &dummy_surface, 0, no_dpi );
    user_driver->pReleaseDC( dce->hwnd, dce->hdc );

    if (dce->clip_rgn) NtGdiDeleteObjectApp( dce->clip_rgn );
    dce->clip_rgn = 0;
    dce->hwnd     = 0;
    dce->flags   &= DCX_CACHE;
}

/***********************************************************************
 *           delete_clip_rgn
 */
static void delete_clip_rgn( struct dce *dce )
{
    if (!dce->clip_rgn) return;  /* nothing to do */

    dce->flags &= ~(DCX_EXCLUDERGN | DCX_INTERSECTRGN);
    NtGdiDeleteObjectApp( dce->clip_rgn );
    dce->clip_rgn = 0;

    /* make it dirty so that the vis rgn gets recomputed next time */
    set_dce_flags( dce->hdc, DCHF_INVALIDATEVISRGN );
}

/***********************************************************************
 *           delete_dce
 */
BOOL delete_dce( struct dce *dce )
{
    BOOL ret = TRUE;

    TRACE( "hdc = %p\n", dce->hdc );

    user_lock();
    if (!(dce->flags & DCX_CACHE))
    {
        WARN("Application trying to delete an owned DC %p\n", dce->hdc);
        ret = FALSE;
    }
    else
    {
        list_remove( &dce->entry );
        if (dce->clip_rgn) NtGdiDeleteObjectApp( dce->clip_rgn );
        free( dce );
    }
    user_unlock();
    return ret;
}

/***********************************************************************
 *           update_dc
 *
 * Make sure the DC vis region is up to date.
 * This function may need user lock so the GDI lock should _not_
 * be held when calling it.
 */
void update_dc( DC *dc )
{
    if (!dc->dirty) return;
    dc->dirty = 0;
    if (dc->dce)
    {
        if (dc->dce->count) update_visible_region( dc->dce );
        else /* non-fatal but shouldn't happen */
            WARN("DC is not in use!\n");
    }
}

/***********************************************************************
 *           alloc_dce
 *
 * Allocate a new DCE.
 */
static struct dce *alloc_dce(void)
{
    struct dce *dce;

    if (!(dce = malloc( sizeof(*dce) ))) return NULL;
    if (!(dce->hdc = NtGdiOpenDCW( NULL, NULL, NULL, 0, TRUE, 0, NULL, NULL )))
    {
        free( dce );
        return 0;
    }
    dce->hwnd      = 0;
    dce->clip_rgn  = 0;
    dce->flags     = 0;
    dce->count     = 1;

    set_dc_dce( dce->hdc, dce );
    return dce;
}

/***********************************************************************
 *           get_window_dce
 */
static struct dce *get_window_dce( HWND hwnd )
{
    struct dce *dce;
    WND *win = get_win_ptr( hwnd );

    if (!win || win == WND_OTHER_PROCESS || win == WND_DESKTOP) return NULL;

    dce = win->dce;
    if (!dce && (dce = get_class_dce( win->class )))
    {
        win->dce = dce;
        dce->count++;
    }
    release_win_ptr( win );

    if (!dce)  /* try to allocate one */
    {
        struct dce *dce_to_free = NULL;
        LONG class_style = get_class_long( hwnd, GCL_STYLE, FALSE );

        if (class_style & CS_CLASSDC)
        {
            if (!(dce = alloc_dce())) return NULL;

            win = get_win_ptr( hwnd );
            if (win && win != WND_OTHER_PROCESS && win != WND_DESKTOP)
            {
                if (win->dce)  /* another thread beat us to it */
                {
                    dce_to_free = dce;
                    dce = win->dce;
                }
                else if ((win->dce = set_class_dce( win->class, dce )) != dce)
                {
                    dce_to_free = dce;
                    dce = win->dce;
                    dce->count++;
                }
                else
                {
                    dce->count++;
                    list_add_tail( &dce_list, &dce->entry );
                }
                release_win_ptr( win );
            }
            else dce_to_free = dce;
        }
        else if (class_style & CS_OWNDC)
        {
            if (!(dce = alloc_dce())) return NULL;

            win = get_win_ptr( hwnd );
            if (win && win != WND_OTHER_PROCESS && win != WND_DESKTOP)
            {
                if (win->dwStyle & WS_CLIPCHILDREN) dce->flags |= DCX_CLIPCHILDREN;
                if (win->dwStyle & WS_CLIPSIBLINGS) dce->flags |= DCX_CLIPSIBLINGS;
                if (win->dce)  /* another thread beat us to it */
                {
                    dce_to_free = dce;
                    dce = win->dce;
                }
                else
                {
                    win->dce = dce;
                    dce->hwnd = hwnd;
                    list_add_tail( &dce_list, &dce->entry );
                }
                release_win_ptr( win );
            }
            else dce_to_free = dce;
        }

        if (dce_to_free)
        {
            set_dc_dce( dce_to_free->hdc, NULL );
            NtGdiDeleteObjectApp( dce_to_free->hdc );
            free( dce_to_free );
            if (dce_to_free == dce)
                dce = NULL;
        }
    }
    return dce;
}

/***********************************************************************
 *           free_dce
 *
 * Free a class or window DCE.
 */
void free_dce( struct dce *dce, HWND hwnd, struct list *drawables )
{
    struct dce *dce_to_free = NULL;

    user_lock();

    if (dce)
    {
        if (!--dce->count)
        {
            release_dce( dce );
            list_remove( &dce->entry );
            dce_to_free = dce;
        }
        else if (dce->hwnd == hwnd)
        {
            release_dce( dce );
        }
    }

    /* now check for cache DCEs */

    if (hwnd)
    {
        LIST_FOR_EACH_ENTRY( dce, &dce_list, struct dce, entry )
        {
            if (dce->hwnd != hwnd) continue;
            if (!(dce->flags & DCX_CACHE)) break;

            release_dce( dce );
            if (dce->count)
            {
                WARN( "GetDC() without ReleaseDC() for window %p\n", hwnd );
                dce->count = 0;
                set_dc_pixel_format_internal( dce->hdc, 0, drawables );
                set_dce_flags( dce->hdc, DCHF_DISABLEDC );
            }
        }
    }

    user_unlock();

    if (dce_to_free)
    {
        set_dc_dce( dce_to_free->hdc, NULL );
        NtGdiDeleteObjectApp( dce_to_free->hdc );
        free( dce_to_free );
    }
}

BOOL is_cache_dc( HDC hdc )
{
    BOOL ret = FALSE;
    struct dce *dce;

    user_lock();
    if ((dce = get_dc_dce( hdc ))) ret = !!(dce->flags & DCX_CACHE);
    user_unlock();

    return ret;
}

/***********************************************************************
 *           make_dc_dirty
 *
 * Mark the associated DC as dirty to force a refresh of the visible region
 */
static void make_dc_dirty( struct dce *dce )
{
    if (!dce->count)
    {
        /* Don't bother with visible regions of unused DCEs */
        TRACE("purged %p hwnd %p\n", dce->hdc, dce->hwnd);
        release_dce( dce );
    }
    else
    {
        /* Set dirty bits in the hDC and DCE structs */
        TRACE("fixed up %p hwnd %p\n", dce->hdc, dce->hwnd);
        set_dce_flags( dce->hdc, DCHF_INVALIDATEVISRGN );
    }
}

/***********************************************************************
 *           invalidate_dce
 *
 * It is called from SetWindowPos() - we have to
 * mark as dirty all busy DCEs for windows that have pWnd->parent as
 * an ancestor and whose client rect intersects with specified update
 * rectangle. In addition, pWnd->parent DCEs may need to be updated if
 * DCX_CLIPCHILDREN flag is set.
 */
void invalidate_dce( WND *win, const RECT *old_rect )
{
    UINT context;
    struct dce *dce;

    if (!win->parent) return;

    context = set_thread_dpi_awareness_context( get_window_dpi_awareness_context( win->handle ) );

    TRACE( "%p parent %p, old_rect %s\n", win->handle, win->parent, wine_dbgstr_rect( old_rect ) );

    /* walk all DCEs and fixup non-empty entries */

    LIST_FOR_EACH_ENTRY( dce, &dce_list, struct dce, entry )
    {
        if (!dce->hwnd) continue;

        TRACE( "%p: hwnd %p dcx %08x %s %s\n", dce->hdc, dce->hwnd, dce->flags,
               (dce->flags & DCX_CACHE) ? "Cache" : "Owned", dce->count ? "InUse" : "" );

        if ((dce->hwnd == win->parent) && !(dce->flags & DCX_CLIPCHILDREN))
            continue;  /* child window positions don't bother us */

        /* if DCE window is a child of hwnd, it has to be invalidated */
        if (dce->hwnd == win->handle || is_child( win->handle, dce->hwnd ))
        {
            make_dc_dirty( dce );
            continue;
        }

        /* otherwise check if the window rectangle intersects this DCE window */
        if (win->parent == dce->hwnd || is_child( win->parent, dce->hwnd ))
        {
            RECT tmp, new_window_rect, old_window_rect;
            struct window_rects rects;

            /* get the parent client-relative old/new window rects */
            get_window_rects( win->handle, COORDS_PARENT, &rects, get_thread_dpi() );
            old_window_rect = old_rect ? *old_rect : rects.window;
            new_window_rect = rects.window;

            /* get the DCE window rect in client-relative coordinates */
            get_window_rects( dce->hwnd, COORDS_CLIENT, &rects, get_thread_dpi() );
            if (win->parent != dce->hwnd)
            {
                /* map the window rects from parent client-relative to DCE window client-relative coordinates */
                map_window_points( win->parent, dce->hwnd, (POINT *)&new_window_rect, 2, get_thread_dpi() );
                map_window_points( win->parent, dce->hwnd, (POINT *)&old_window_rect, 2, get_thread_dpi() );
            }

            /* check if any of the window rects intersects with the DCE window rect */
            if (intersect_rect( &tmp, &rects.window, &old_window_rect )) make_dc_dirty( dce );
            else if (intersect_rect( &tmp, &rects.window, &new_window_rect )) make_dc_dirty( dce );
        }
    }
    set_thread_dpi_awareness_context( context );
}

/***********************************************************************
 *           release_dc
 */
static INT release_dc( HWND hwnd, HDC hdc, BOOL end_paint )
{
    struct list drawables = LIST_INIT( drawables );
    struct dce *dce;
    BOOL ret = FALSE;

    TRACE( "%p %p\n", hwnd, hdc );

    user_lock();
    dce = get_dc_dce( hdc );
    if (dce && dce->count && dce->hwnd)
    {
        if (!(dce->flags & DCX_NORESETATTRS)) set_dce_flags( dce->hdc, DCHF_RESETDC );
        if (end_paint || (dce->flags & DCX_CACHE)) delete_clip_rgn( dce );
        if (dce->flags & DCX_CACHE)
        {
            dce->count = 0;
            set_dc_pixel_format_internal( hdc, 0, &drawables );
            set_dce_flags( dce->hdc, DCHF_DISABLEDC );
        }
        ret = TRUE;
    }
    user_unlock();

    /* issue-250: a cache DC drops its drawable on every ReleaseDC, and
     * the next GetDC then has to build a whole new X client window.  An
     * application that redraws per frame while dragging does that once a frame --
     * measured 54 new client windows during a 20 s drag, and the child being
     * swapped underneath is what makes the dragged bitmap drop out.  Park the
     * drawable on its window instead so the next DC can pick it up.  With
     * WINE_ARGB_PIXFMT=0 this is exactly release_opengl_drawables(). */
    {
        struct opengl_drawable *drawable, *next;

        LIST_FOR_EACH_ENTRY_SAFE( drawable, next, &drawables, struct opengl_drawable, entry )
        {
            list_remove( &drawable->entry );
            release_dc_opengl_drawable( drawable );
        }
    }
    if (ret) user_driver->pFlushDisplay();
    return ret;
}

/* Does a window of another process sit above this one?  Only local lookups:
 * the walk ends at the first foreign window, and the parent of a window of
 * this process is read from its own WND. */
static BOOL has_foreign_ancestor( HWND hwnd )
{
    HWND desktop = get_desktop_window();

    while ((hwnd = NtUserGetAncestor( hwnd, GA_PARENT )) && hwnd != desktop)
        if (!is_current_process_window( hwnd )) return TRUE;
    return FALSE;
}

/***********************************************************************
 *           NtUserGetDCEx (win32u.@)
 */
HDC WINAPI NtUserGetDCEx( HWND hwnd, HRGN clip_rgn, DWORD flags )
{
    const DWORD clip_flags = DCX_PARENTCLIP | DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN | DCX_WINDOW;
    const DWORD user_flags = clip_flags | DCX_NORESETATTRS; /* flags that can be set by user */
    BOOL update_vis_rgn = TRUE;
    struct dce *dce;
    HWND parent;
    DWORD window_style = get_window_long( hwnd, GWL_STYLE );

    if (!hwnd) hwnd = get_desktop_window();
    else hwnd = get_full_window_handle( hwnd );

    TRACE( "hwnd %p, clip_rgn %p, flags %08x\n", hwnd, clip_rgn, flags );

    if (!is_window(hwnd)) return 0;

    /* fixup flags */

    if (flags & (DCX_WINDOW | DCX_PARENTCLIP)) flags |= DCX_CACHE;

    if (flags & DCX_USESTYLE)
    {
        flags &= ~(DCX_CLIPCHILDREN | DCX_CLIPSIBLINGS | DCX_PARENTCLIP);

        if (window_style & WS_CLIPSIBLINGS) flags |= DCX_CLIPSIBLINGS;

        if (!(flags & DCX_WINDOW))
        {
            if (get_class_long( hwnd, GCL_STYLE, FALSE ) & CS_PARENTDC) flags |= DCX_PARENTCLIP;

            if (window_style & WS_CLIPCHILDREN && !(window_style & WS_MINIMIZE))
                flags |= DCX_CLIPCHILDREN;
        }
    }

    if (flags & DCX_WINDOW) flags &= ~DCX_CLIPCHILDREN;

    parent = NtUserGetAncestor( hwnd, GA_PARENT );
    if (!parent || (parent == get_desktop_window()))
        flags = (flags & ~DCX_PARENTCLIP) | DCX_CLIPSIBLINGS;

    /* it seems parent clip is ignored when clipping siblings or children */
    if (flags & (DCX_CLIPSIBLINGS | DCX_CLIPCHILDREN)) flags &= ~DCX_PARENTCLIP;

    if( flags & DCX_PARENTCLIP )
    {
        DWORD parent_style = get_window_long( parent, GWL_STYLE );
        if( (window_style & WS_VISIBLE) && (parent_style & WS_VISIBLE) )
        {
            flags &= ~DCX_CLIPCHILDREN;
            if (parent_style & WS_CLIPSIBLINGS) flags |= DCX_CLIPSIBLINGS;
        }
    }

    /* find a suitable DCE */

    if ((flags & DCX_CACHE) || !(dce = get_window_dce( hwnd )))
    {
        struct dce *dceEmpty = NULL, *dceUnused = NULL, *found = NULL;
        unsigned int count = 0;

        /* Strategy: First, we attempt to find a non-empty but unused DCE with
         * compatible flags. Next, we look for an empty entry. If the cache is
         * full we have to purge one of the unused entries.
         */
        user_lock();
        LIST_FOR_EACH_ENTRY( dce, &dce_list, struct dce, entry )
        {
            if (!(dce->flags & DCX_CACHE)) break;
            count++;
            if (dce->count) continue;
            dceUnused = dce;
            if (!dce->hwnd) dceEmpty = dce;
            else if ((dce->hwnd == hwnd) && !((dce->flags ^ flags) & clip_flags))
            {
                TRACE( "found valid %p hwnd %p, flags %08x\n", dce->hdc, hwnd, dce->flags );
                found = dce;
                update_vis_rgn = FALSE;
                break;
            }
        }
        if (!found) found = dceEmpty;
        if (!found && count >= DCE_CACHE_SIZE) found = dceUnused;

        dce = found;
        if (dce)
        {
            dce->count = 1;
            set_dce_flags( dce->hdc, DCHF_ENABLEDC );
        }
        user_unlock();

        /* if there's no dce empty or unused, allocate a new one */
        if (!dce)
        {
            if (!(dce = alloc_dce())) return 0;
            dce->flags = DCX_CACHE;
            user_lock();
            list_add_head( &dce_list, &dce->entry );
            user_unlock();
        }
    }
    else
    {
        flags |= DCX_NORESETATTRS;
        if (dce->hwnd != hwnd)
        {
            /* we should free dce->clip_rgn here, but Windows apparently doesn't */
            dce->flags &= ~(DCX_EXCLUDERGN | DCX_INTERSECTRGN);
            dce->clip_rgn = 0;
        }
        else update_vis_rgn = FALSE; /* updated automatically, via DCHook() */
    }

    if (flags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN))
    {
        /* if the extra clip region has changed, get rid of the old one */
        if (dce->clip_rgn != clip_rgn || ((flags ^ dce->flags) & (DCX_INTERSECTRGN | DCX_EXCLUDERGN)))
            delete_clip_rgn( dce );
        dce->clip_rgn = clip_rgn;
        if (!dce->clip_rgn) dce->clip_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0 );
        dce->flags |= flags & (DCX_INTERSECTRGN | DCX_EXCLUDERGN);
        update_vis_rgn = TRUE;
    }

    if (get_window_long( hwnd, GWL_EXSTYLE ) & WS_EX_LAYOUTRTL)
        NtGdiSetLayout( dce->hdc, -1, LAYOUT_RTL );

    dce->hwnd = hwnd;
    dce->flags = (dce->flags & ~user_flags) | (flags & user_flags);

    /* cross-process invalidation is not supported yet, so always update the vis rgn */
    if (!is_current_process_window( hwnd )) update_vis_rgn = TRUE;
    /* The same holds for a window of this process below a window of another
     * process: invalidate_dce() runs in the process that moves a window, so
     * a move of that foreign ancestor never marks the owned DC here dirty, and
     * its visible region and device origin stay where the ancestor was.  A
     * blit through it lands at the old position while the window has moved on
     * (issue 387: a DirectComposition target in a WebView2 process, hosted as
     * a child of a plugin window that FL Studio drags around). */
    else if (!update_vis_rgn && has_foreign_ancestor( hwnd )) update_vis_rgn = TRUE;

    if (set_dce_flags( dce->hdc, DCHF_VALIDATEVISRGN )) update_vis_rgn = TRUE;  /* DC was dirty */

    if (update_vis_rgn) update_visible_region( dce );

    TRACE( "(%p,%p,0x%x): returning %p%s\n", hwnd, clip_rgn, flags, dce->hdc,
           update_vis_rgn ? " (updated)" : "" );
    return dce->hdc;
}

/***********************************************************************
 *           NtUserReleaseDC (win32u.@)
 */
INT WINAPI NtUserReleaseDC( HWND hwnd, HDC hdc )
{
    return release_dc( hwnd, hdc, FALSE );
}

/***********************************************************************
 *           NtUserGetDC (win32u.@)
 */
HDC WINAPI NtUserGetDC( HWND hwnd )
{
    if (!hwnd) return NtUserGetDCEx( 0, 0, DCX_CACHE | DCX_WINDOW );
    return NtUserGetDCEx( hwnd, 0, DCX_USESTYLE );
}

/***********************************************************************
 *           NtUserGetWindowDC (win32u.@)
 */
HDC WINAPI NtUserGetWindowDC( HWND hwnd )
{
    return NtUserGetDCEx( hwnd, 0, DCX_USESTYLE | DCX_WINDOW );
}

/**********************************************************************
 *           NtUserWindowFromDC (win32u.@)
 */
HWND WINAPI NtUserWindowFromDC( HDC hdc )
{
    struct dce *dce;
    HWND hwnd = 0;

    user_lock();
    dce = get_dc_dce( hdc );
    if (dce) hwnd = dce->hwnd;
    user_unlock();
    return hwnd;
}

/***********************************************************************
 *           get_update_region
 *
 * Return update region (in screen coordinates) for a window.
 */
static HRGN get_update_region( HWND hwnd, UINT *flags, HWND *child )
{
    HRGN hrgn = 0;
    NTSTATUS status;
    RGNDATA *data;
    size_t size = 256;

    do
    {
        if (!(data = malloc( sizeof(*data) + size - 1 )))
        {
            RtlSetLastWin32Error( ERROR_OUTOFMEMORY );
            return 0;
        }

        SERVER_START_REQ( get_update_region )
        {
            req->window     = wine_server_user_handle( hwnd );
            req->from_child = wine_server_user_handle( child ? *child : 0 );
            req->flags      = *flags;
            wine_server_set_reply( req, data->Buffer, size );
            if (!(status = wine_server_call( req )))
            {
                size_t reply_size = wine_server_reply_size( reply );
                data->rdh.dwSize   = sizeof(data->rdh);
                data->rdh.iType    = RDH_RECTANGLES;
                data->rdh.nCount   = reply_size / sizeof(RECT);
                data->rdh.nRgnSize = reply_size;
                hrgn = NtGdiExtCreateRegion( NULL, data->rdh.dwSize + data->rdh.nRgnSize, data );
                if (child) *child = wine_server_ptr_handle( reply->child );
                *flags = reply->flags;
            }
            else size = reply->total_size;
        }
        SERVER_END_REQ;
        free( data );
    } while (status == STATUS_BUFFER_OVERFLOW);

    if (status) RtlSetLastWin32Error( RtlNtStatusToDosError(status) );
    return hrgn;
}

/***********************************************************************
 *           redraw_window_rects
 *
 * Redraw part of a window.
 */
static BOOL redraw_window_rects( HWND hwnd, UINT flags, const RECT *rects, UINT count )
{
    BOOL ret;

    if (!(flags & (RDW_INVALIDATE|RDW_VALIDATE|RDW_INTERNALPAINT|RDW_NOINTERNALPAINT)))
        return TRUE;  /* nothing to do */

    SERVER_START_REQ( redraw_window )
    {
        req->window = wine_server_user_handle( hwnd );
        req->flags  = flags;
        wine_server_add_data( req, rects, count * sizeof(RECT) );
        ret = !wine_server_call_err( req );
    }
    SERVER_END_REQ;
    return ret;
}

/***********************************************************************
 *           get_update_flags
 *
 * Get only the update flags, not the update region.
 */
static BOOL get_update_flags( HWND hwnd, HWND *child, UINT *flags )
{
    BOOL ret;

    SERVER_START_REQ( get_update_region )
    {
        req->window     = wine_server_user_handle( hwnd );
        req->from_child = wine_server_user_handle( child ? *child : 0 );
        req->flags      = *flags | UPDATE_NOREGION;
        if ((ret = !wine_server_call_err( req )))
        {
            if (child) *child = wine_server_ptr_handle( reply->child );
            *flags = reply->flags;
        }
    }
    SERVER_END_REQ;
    return ret;
}

/***********************************************************************
 *           send_ncpaint
 *
 * Send a WM_NCPAINT message if needed, and return the resulting update region (in screen coords).
 * Helper for erase_now and BeginPaint.
 */
static HRGN send_ncpaint( HWND hwnd, HWND *child, UINT *flags )
{
    HRGN whole_rgn = get_update_region( hwnd, flags, child );
    HRGN client_rgn = 0;
    DWORD style;

    if (child) hwnd = *child;

    if (hwnd == get_desktop_window()) return whole_rgn;

    if (whole_rgn)
    {
        struct window_rects rects;
        UINT context;
        RECT update;
        INT type;

        context = set_thread_dpi_awareness_context( get_window_dpi_awareness_context( hwnd ));

        /* check if update rgn overlaps with nonclient area */
        type = NtGdiGetRgnBox( whole_rgn, &update );
        get_window_rects( hwnd, COORDS_SCREEN, &rects, get_thread_dpi() );

        if ((*flags & UPDATE_NONCLIENT) ||
            update.left < rects.client.left || update.top < rects.client.top ||
            update.right > rects.client.right || update.bottom > rects.client.bottom)
        {
            client_rgn = NtGdiCreateRectRgn( rects.client.left, rects.client.top, rects.client.right, rects.client.bottom );
            NtGdiCombineRgn( client_rgn, client_rgn, whole_rgn, RGN_AND );

            /* check if update rgn contains complete nonclient area */
            if (type == SIMPLEREGION && EqualRect( &rects.window, &update ))
            {
                NtGdiDeleteObjectApp( whole_rgn );
                whole_rgn = (HRGN)1;
            }
        }
        else
        {
            client_rgn = whole_rgn;
            whole_rgn = 0;
        }

        if (whole_rgn) /* NOTE: WM_NCPAINT allows wParam to be 1 */
        {
            if (*flags & UPDATE_NONCLIENT)
            {
                /* Mark standard scroll bars as not painted before sending WM_NCPAINT */
                style = get_window_long( hwnd, GWL_STYLE );
                if (style & WS_HSCROLL)
                    set_standard_scroll_painted( hwnd, SB_HORZ, FALSE );
                if (style & WS_VSCROLL)
                    set_standard_scroll_painted( hwnd, SB_VERT, FALSE );

                get_user_thread_info()->paint_depth++;
                send_message( hwnd, WM_NCPAINT, (WPARAM)whole_rgn, 0 );
                get_user_thread_info()->paint_depth--;
            }
            if (whole_rgn > (HRGN)1) NtGdiDeleteObjectApp( whole_rgn );
        }
        set_thread_dpi_awareness_context( context );
    }
    return client_rgn;
}

/***********************************************************************
 *           send_erase
 *
 * Send a WM_ERASEBKGND message if needed, and optionally return the DC for painting.
 * If a DC is requested, the region is selected into it. In all cases the region is deleted.
 * Helper for erase_now and BeginPaint.
 */
static BOOL send_erase( HWND hwnd, UINT flags, HRGN client_rgn,
                        RECT *clip_rect, HDC *hdc_ret )
{
    BOOL need_erase = (flags & UPDATE_DELAYED_ERASE) != 0;
    HDC hdc = 0;
    RECT dummy;

    if (!clip_rect) clip_rect = &dummy;
    if (hdc_ret || (flags & UPDATE_ERASE))
    {
        UINT dcx_flags = DCX_INTERSECTRGN | DCX_USESTYLE;
        if (is_iconic(hwnd)) dcx_flags |= DCX_WINDOW;

        if ((hdc = NtUserGetDCEx( hwnd, client_rgn, dcx_flags )))
        {
            INT type = NtGdiGetAppClipBox( hdc, clip_rect );

            if (flags & UPDATE_ERASE)
            {
                /* don't erase if the clip box is empty */
                if (type != NULLREGION)
                {
                    get_user_thread_info()->paint_depth++;
                    need_erase = !send_message( hwnd, WM_ERASEBKGND, (WPARAM)hdc, 0 );
                    get_user_thread_info()->paint_depth--;
                    /* erase_now() path: the repaint only comes with the next WM_PAINT */
                    if (!hdc_ret) hold_surface_after_erase( hwnd );
                }
            }
            if (!hdc_ret) release_dc( hwnd, hdc, TRUE );
        }

        if (hdc_ret) *hdc_ret = hdc;
    }
    if (!hdc) NtGdiDeleteObjectApp( client_rgn );
    return need_erase;
}

/***********************************************************************
 *           move_window_bits
 *
 * Move the window bits when a window is resized, or moved within a parent window.
 */
void move_window_bits( HWND hwnd, const struct window_rects *rects, const RECT *valid_rects )
{
    RECT dst = valid_rects[0], src = valid_rects[1];

    if (src.left - rects->visible.left != dst.left - rects->visible.left ||
        src.top - rects->visible.top != dst.top - rects->visible.top)
    {
        UINT flags = UPDATE_NOCHILDREN | UPDATE_CLIPCHILDREN;
        HRGN rgn = get_update_region( hwnd, &flags, NULL );
        HDC hdc = NtUserGetDCEx( hwnd, rgn, DCX_CACHE | DCX_WINDOW | DCX_EXCLUDERGN );

        TRACE( "copying %s -> %s\n", wine_dbgstr_rect( &src ), wine_dbgstr_rect( &dst ));
        OffsetRect( &src, -rects->window.left, -rects->window.top );
        OffsetRect( &dst, -rects->window.left, -rects->window.top );

        NtGdiStretchBlt( hdc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                         hdc, src.left, src.top, src.right - src.left, src.bottom - src.top, SRCCOPY, 0 );
        NtUserReleaseDC( hwnd, hdc );
    }
}


/***********************************************************************
 *           inherit_window_surface_bits
 *
 * Carry the pixels of a window surface over to its successor.
 *
 * Unlike move_window_bits_surface this deliberately does not exclude the update
 * region.  It is not scheduling a repaint, it is filling a buffer that has just
 * been allocated and is about to be flushed, and the update region covers
 * exactly the part the application has not drawn yet - which is the part that
 * would otherwise reach the screen as the surface fill colour.
 */
void inherit_window_surface_bits( HWND hwnd, const RECT *window_rect, struct window_surface *old_surface,
                                  const RECT *old_visible_rect, const RECT *rects )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    HDC hdc = NtUserGetDCEx( hwnd, 0, DCX_CACHE | DCX_WINDOW );
    RECT dst = rects[0], src = rects[1];
    void *bits;

    if (!hdc) return;

    TRACE( "inheriting %s -> %s\n", wine_dbgstr_rect( &src ), wine_dbgstr_rect( &dst ) );
    OffsetRect( &src, -old_visible_rect->left, -old_visible_rect->top );
    OffsetRect( &dst, -window_rect->left, -window_rect->top );

    window_surface_lock( old_surface );
    if ((bits = window_surface_get_color( old_surface, info )))
        NtGdiSetDIBitsToDeviceInternal( hdc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                                        src.left - old_surface->rect.left, old_surface->rect.bottom - src.bottom,
                                        0, old_surface->rect.bottom - old_surface->rect.top,
                                        bits, info, DIB_RGB_COLORS, 0, 0, FALSE, NULL );
    window_surface_unlock( old_surface );
    NtUserReleaseDC( hwnd, hdc );
}


/* Whether the window's client area belongs to a client surface (a pixel format
 * has been set on it), see set_window_pixel_format(). */
static BOOL window_owns_client_area( HWND hwnd )
{
    WND *win = get_win_ptr( hwnd );
    BOOL ret;

    if (!win || win == WND_DESKTOP || win == WND_OTHER_PROCESS) return FALSE;
    ret = !!win->clip_clients;
    release_win_ptr( win );
    return ret;
}

/***********************************************************************
 *           move_window_bits_surface
 *
 * Move the window bits from a previous window surface when its surface is recreated.
 */
void move_window_bits_surface( HWND hwnd, const RECT *window_rect, struct window_surface *old_surface,
                               const RECT *old_visible_rect, const RECT *valid_rects )
{
    char buffer[FIELD_OFFSET( BITMAPINFO, bmiColors[256] )];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    UINT flags = UPDATE_NOCHILDREN | UPDATE_CLIPCHILDREN;
    HRGN rgn = get_update_region( hwnd, &flags, NULL );
    HDC hdc = NtUserGetDCEx( hwnd, rgn, DCX_CACHE | DCX_WINDOW | DCX_EXCLUDERGN );
    RECT client;
    void *bits;

    RECT dst = valid_rects[0];
    RECT src = valid_rects[1];

    TRACE( "copying %s -> %s\n", wine_dbgstr_rect( &src ), wine_dbgstr_rect( &dst ));
    OffsetRect( &src, -old_visible_rect->left, -old_visible_rect->top );
    OffsetRect( &dst, -window_rect->left, -window_rect->top );

    /* The client area of a window that owns a client surface is not the old
     * surface's to carry over.  The switch from a window surface to direct
     * drawing happens in the first window position change after that client
     * surface was attached, the window DC draws over the attached client window
     * (IncludeInferiors in winex11), and the copy then lands on top of a frame
     * the application may already have presented into it: Dorico 6's Qt popups,
     * top levels drawn through a composition swapchain, came up black in one of
     * four openings whenever the first GL swap won the race against this copy.
     * Only the non-client area has anything to carry over. */
    if (window_owns_client_area( hwnd ) &&
        get_client_rect_rel( hwnd, COORDS_WINDOW, &client, get_dpi_for_window( hwnd ) ))
    {
        TRACE( "excluding client area %s of %p from the copy\n", wine_dbgstr_rect( &client ), hwnd );
        NtGdiExcludeClipRect( hdc, client.left, client.top, client.right, client.bottom );
    }

    window_surface_lock( old_surface );
    bits = window_surface_get_color( old_surface, info );
    NtGdiSetDIBitsToDeviceInternal( hdc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                                    src.left - old_surface->rect.left, old_surface->rect.bottom - src.bottom,
                                    0, old_surface->rect.bottom - old_surface->rect.top,
                                    bits, info, DIB_RGB_COLORS, 0, 0, FALSE, NULL );
    window_surface_unlock( old_surface );
    NtUserReleaseDC( hwnd, hdc );
}


/***********************************************************************
 *           NtUserBeginPaint (win32u.@)
 */
HDC WINAPI NtUserBeginPaint( HWND hwnd, PAINTSTRUCT *ps )
{
    HRGN hrgn;
    HDC hdc;
    BOOL erase;
    RECT rect;
    UINT flags = UPDATE_NONCLIENT | UPDATE_ERASE | UPDATE_PAINT | UPDATE_INTERNALPAINT | UPDATE_NOCHILDREN;

    NtUserHideCaret( hwnd );

    if (!(hrgn = send_ncpaint( hwnd, NULL, &flags ))) return 0;

    erase = send_erase( hwnd, flags, hrgn, &rect, &hdc );

    TRACE( "hdc = %p box = (%s), fErase = %d\n", hdc, wine_dbgstr_rect(&rect), erase );

    if (!ps)
    {
        release_dc( hwnd, hdc, TRUE );
        return 0;
    }
    ps->fErase = erase;
    ps->rcPaint = rect;
    ps->hdc = hdc;
    return hdc;
}

/***********************************************************************
 *           NtUserEndPaint (win32u.@)
 */
BOOL WINAPI NtUserEndPaint( HWND hwnd, const PAINTSTRUCT *ps )
{
    /* Release the DC before showing the caret.  The caret is drawn through
     * the window's own DC when the class has CS_OWNDC, and until the DC is
     * released its visible region is still clipped to the update region of
     * this paint, while NtUserBeginPaint() hid the caret before that clip was
     * set.  A caret that reaches beyond the update region was then restored
     * only inside it, and the next paint inverted the rest again. */
    if (ps) release_dc( hwnd, ps->hdc, TRUE );
    NtUserShowCaret( hwnd );
    flush_window_surfaces( FALSE );
    return !!ps;
}

/***********************************************************************
 *           erase_now
 *
 * Implementation of RDW_ERASENOW behavior.
 */
void erase_now( HWND hwnd, UINT rdw_flags )
{
    HWND child = 0;
    HRGN hrgn;
    BOOL need_erase = FALSE;

    /* loop while we find a child to repaint */
    for (;;)
    {
        UINT flags = UPDATE_NONCLIENT | UPDATE_ERASE;

        if (rdw_flags & RDW_NOCHILDREN) flags |= UPDATE_NOCHILDREN;
        else if (rdw_flags & RDW_ALLCHILDREN) flags |= UPDATE_ALLCHILDREN;
        if (need_erase) flags |= UPDATE_DELAYED_ERASE;

        if (!(hrgn = send_ncpaint( hwnd, &child, &flags ))) break;
        need_erase = send_erase( child, flags, hrgn, NULL, NULL );

        if (!flags) break;  /* nothing more to do */
        if ((rdw_flags & RDW_NOCHILDREN) && !need_erase) break;
    }
}

/***********************************************************************
 *           update_now
 *
 * Implementation of RDW_UPDATENOW behavior.
 */
static void update_now( HWND hwnd, UINT rdw_flags )
{
    HWND child = 0;

    /* desktop window never gets WM_PAINT, only WM_ERASEBKGND */
    if (hwnd == get_desktop_window()) erase_now( hwnd, rdw_flags | RDW_NOCHILDREN );

    /* loop while we find a child to repaint */
    for (;;)
    {
        UINT flags = UPDATE_PAINT | UPDATE_INTERNALPAINT;

        if (rdw_flags & RDW_NOCHILDREN) flags |= UPDATE_NOCHILDREN;
        else if (rdw_flags & RDW_ALLCHILDREN) flags |= UPDATE_ALLCHILDREN;

        if (!get_update_flags( hwnd, &child, &flags )) break;
        if (!flags) break;  /* nothing more to do */

        send_message( child, WM_PAINT, 0, 0 );
        if (rdw_flags & RDW_NOCHILDREN) break;
    }
}

/***********************************************************************
 *           NtUserRedrawWindow (win32u.@)
 */
BOOL WINAPI NtUserRedrawWindow( HWND hwnd, const RECT *rect, HRGN hrgn, UINT flags )
{
    static const RECT empty;
    BOOL ret;

    if (TRACE_ON(win))
    {
        if (hrgn)
        {
            RECT r;
            NtGdiGetRgnBox( hrgn, &r );
            TRACE( "%p region %p box %s ", hwnd, hrgn, wine_dbgstr_rect(&r) );
        }
        else if (rect)
            TRACE( "%p rect %s ", hwnd, wine_dbgstr_rect(rect) );
        else
            TRACE( "%p whole window ", hwnd );

        dump_rdw_flags(flags);
    }

    /* process pending expose events before painting */
    if (flags & RDW_UPDATENOW) check_for_events( QS_PAINT );

    if (rect && !hrgn)
    {
        RECT ordered = *rect;

        order_rect( &ordered );
        if (IsRectEmpty( &ordered )) ordered = empty;
        ret = redraw_window_rects( hwnd, flags, &ordered, 1 );
    }
    else if (!hrgn)
    {
        ret = redraw_window_rects( hwnd, flags, NULL, 0 );
    }
    else  /* need to build a list of the region rectangles */
    {
        DWORD size;
        RGNDATA *data;

        if (!(size = NtGdiGetRegionData( hrgn, 0, NULL ))) return FALSE;
        if (!(data = malloc( size ))) return FALSE;
        NtGdiGetRegionData( hrgn, size, data );
        if (!data->rdh.nCount)  /* empty region -> use a single all-zero rectangle */
            ret = redraw_window_rects( hwnd, flags, &empty, 1 );
        else
            ret = redraw_window_rects( hwnd, flags, (const RECT *)data->Buffer, data->rdh.nCount );
        free( data );
    }

    if (!hwnd) hwnd = get_desktop_window();

    if (flags & RDW_UPDATENOW) update_now( hwnd, flags );
    else if (flags & RDW_ERASENOW) erase_now( hwnd, flags );

    return ret;
}

/***********************************************************************
 *           NtUserValidateRect (win32u.@)
 */
BOOL WINAPI NtUserValidateRect( HWND hwnd, const RECT *rect )
{
    UINT flags = RDW_VALIDATE;

    if (!hwnd)
    {
        flags = RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_ERASENOW;
        rect = NULL;
    }

    return NtUserRedrawWindow( hwnd, rect, 0, flags );
}

/***********************************************************************
 *           NtUserValidateRgn (win32u.@)
 */
BOOL WINAPI NtUserValidateRgn( HWND hwnd, HRGN hrgn )
{
    if (!hwnd)
    {
        RtlSetLastWin32Error( ERROR_INVALID_WINDOW_HANDLE );
        return FALSE;
    }

    return NtUserRedrawWindow( hwnd, NULL, hrgn, RDW_VALIDATE );
}

/***********************************************************************
 *           NtUserGetUpdateRgn (win32u.@)
 */
INT WINAPI NtUserGetUpdateRgn( HWND hwnd, HRGN hrgn, BOOL erase )
{
    INT retval = ERROR;
    UINT flags = UPDATE_NOCHILDREN, context;
    HRGN update_rgn;

    context = set_thread_dpi_awareness_context( get_window_dpi_awareness_context( hwnd ));

    if (erase) flags |= UPDATE_NONCLIENT | UPDATE_ERASE;

    if ((update_rgn = send_ncpaint( hwnd, NULL, &flags )))
    {
        retval = NtGdiCombineRgn( hrgn, update_rgn, 0, RGN_COPY );
        if (send_erase( hwnd, flags, update_rgn, NULL, NULL ))
        {
            flags = UPDATE_DELAYED_ERASE;
            get_update_flags( hwnd, NULL, &flags );
        }
        /* map region to client coordinates */
        map_window_region( 0, hwnd, hrgn );
    }
    set_thread_dpi_awareness_context( context );
    return retval;
}

/***********************************************************************
 *           NtUserGetUpdateRect (win32u.@)
 */
BOOL WINAPI NtUserGetUpdateRect( HWND hwnd, RECT *rect, BOOL erase )
{
    UINT flags = UPDATE_NOCHILDREN;
    HRGN update_rgn;
    BOOL need_erase;

    if (erase) flags |= UPDATE_NONCLIENT | UPDATE_ERASE;

    if (!(update_rgn = send_ncpaint( hwnd, NULL, &flags ))) return FALSE;

    if (rect && NtGdiGetRgnBox( update_rgn, rect ) != NULLREGION)
    {
        HDC hdc = NtUserGetDCEx( hwnd, 0, DCX_USESTYLE );
        DWORD layout = NtGdiSetLayout( hdc, -1, 0 );  /* map_window_points mirrors already */
        UINT win_dpi = get_dpi_for_window( hwnd );
        map_window_points( 0, hwnd, (POINT *)rect, 2, win_dpi );
        *rect = map_dpi_rect( *rect, win_dpi, get_thread_dpi() );
        NtGdiTransformPoints( hdc, (POINT *)rect, (POINT *)rect, 2, NtGdiDPtoLP );
        NtGdiSetLayout( hdc, -1, layout );
        NtUserReleaseDC( hwnd, hdc );
    }
    need_erase = send_erase( hwnd, flags, update_rgn, NULL, NULL );

    /* check if we still have an update region */
    flags = UPDATE_PAINT | UPDATE_NOCHILDREN;
    if (need_erase) flags |= UPDATE_DELAYED_ERASE;
    return get_update_flags( hwnd, NULL, &flags ) && (flags & UPDATE_PAINT);
}

/***********************************************************************
 *           NtUserExcludeUpdateRgn (win32u.@)
 */
INT WINAPI NtUserExcludeUpdateRgn( HDC hdc, HWND hwnd )
{
    HRGN update_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0 );
    INT ret = NtUserGetUpdateRgn( hwnd, update_rgn, FALSE );

    if (ret != ERROR)
    {
        UINT context;
        POINT pt;

        context = set_thread_dpi_awareness_context( get_window_dpi_awareness_context( hwnd ));
        NtGdiGetDCPoint( hdc, NtGdiGetDCOrg, &pt );
        map_window_points( 0, hwnd, &pt, 1, get_thread_dpi() );
        NtGdiOffsetRgn( update_rgn, -pt.x, -pt.y );
        ret = NtGdiExtSelectClipRgn( hdc, update_rgn, RGN_DIFF );
        set_thread_dpi_awareness_context( context );
    }
    NtGdiDeleteObjectApp( update_rgn );
    return ret;
}

/***********************************************************************
 *           NtUserInvalidateRgn (win32u.@)
 */
BOOL WINAPI NtUserInvalidateRgn( HWND hwnd, HRGN hrgn, BOOL erase )
{
    if (!hwnd)
    {
        RtlSetLastWin32Error( ERROR_INVALID_WINDOW_HANDLE );
        return FALSE;
    }

    return NtUserRedrawWindow( hwnd, NULL, hrgn, RDW_INVALIDATE | (erase ? RDW_ERASE : 0) );
}

/***********************************************************************
 *           NtUserInvalidateRect (win32u.@)
 */
BOOL WINAPI NtUserInvalidateRect( HWND hwnd, const RECT *rect, BOOL erase )
{
    UINT flags = RDW_INVALIDATE | (erase ? RDW_ERASE : 0);

    if (!hwnd)
    {
        flags = RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_ERASENOW;
        rect = NULL;
    }

    return NtUserRedrawWindow( hwnd, rect, 0, flags );
}

/***********************************************************************
 *           NtUserLockWindowUpdate (win32u.@)
 */
BOOL WINAPI NtUserLockWindowUpdate( HWND hwnd )
{
    static HWND locked_hwnd;

    FIXME( "(%p), partial stub!\n", hwnd );

    if (!hwnd)
    {
        locked_hwnd = NULL;
        return TRUE;
    }
    return !InterlockedCompareExchangePointer( (void **)&locked_hwnd, hwnd, 0 );
}

/*************************************************************************
 *             fix_caret
 *
 * Helper for NtUserScrollWindowEx:
 * If the return value is 0, no special caret handling is necessary.
 * Otherwise the return value is the handle of the window that owns the
 * caret. Its caret needs to be hidden during the scroll operation and
 * moved to new_caret_pos if move_caret is TRUE.
 */
static HWND fix_caret( HWND hwnd, const RECT *scroll_rect, INT dx, INT dy,
                       UINT flags, BOOL *move_caret, POINT *new_caret_pos )
{
    RECT rect, mapped_caret;
    GUITHREADINFO info;

    info.cbSize = sizeof(info);
    if (!NtUserGetGUIThreadInfo( GetCurrentThreadId(), &info )) return 0;
    if (!info.hwndCaret) return 0;

    mapped_caret = info.rcCaret;
    if (info.hwndCaret == hwnd)
    {
        /* The caret needs to be moved along with scrolling even if it's
         * outside the visible area. Otherwise, when the caret is scrolled
         * out from the view, the position won't get updated anymore and
         * the caret will never scroll back again. */
        *move_caret = TRUE;
        new_caret_pos->x = info.rcCaret.left + dx;
        new_caret_pos->y = info.rcCaret.top + dy;
    }
    else
    {
        *move_caret = FALSE;
        if (!(flags & SW_SCROLLCHILDREN) || !is_child( hwnd, info.hwndCaret ))
            return 0;
        map_window_points( info.hwndCaret, hwnd, (POINT *)&mapped_caret, 2, get_thread_dpi() );
    }

    /* If the caret is not in the src/dest rects, all is fine done. */
    if (!intersect_rect( &rect, scroll_rect, &mapped_caret ))
    {
        rect = *scroll_rect;
        OffsetRect( &rect, dx, dy );
        if (!intersect_rect( &rect, &rect, &mapped_caret ))
            return 0;
    }

    /* Indicate that the caret needs to be updated during the scrolling. */
    return info.hwndCaret;
}

/*************************************************************************
 *           NtUserScrollWindowEx (win32u.@)
 *
 * Note: contrary to what the doc says, pixels that are scrolled from the
 *      outside of clipRect to the inside are NOT painted.
 */
INT WINAPI NtUserScrollWindowEx( HWND hwnd, INT dx, INT dy, const RECT *rect,
                                 const RECT *clip_rect, HRGN update_rgn,
                                 RECT *update_rect, UINT flags )
{
    BOOL update = update_rect || update_rgn || flags & (SW_INVALIDATE | SW_ERASE);
    BOOL own_rgn = TRUE, move_caret = FALSE;
    HRGN temp_rgn, winupd_rgn = 0;
    INT retval = NULLREGION;
    HWND caret_hwnd = NULL;
    POINT new_caret_pos;
    RECT rc, cliprc;
    int rdw_flags;
    HDC hdc;

    TRACE( "%p, %d,%d update_rgn=%p update_rect = %p %s %04x\n",
           hwnd, dx, dy, update_rgn, update_rect, wine_dbgstr_rect(rect), flags );
    TRACE( "clip_rect = %s\n", wine_dbgstr_rect(clip_rect) );
    if (flags & ~(SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE | SW_NODCCACHE))
        FIXME( "some flags (%04x) are unhandled\n", flags );

    rdw_flags = (flags & SW_ERASE) && (flags & SW_INVALIDATE) ?
        RDW_INVALIDATE | RDW_ERASE  : RDW_INVALIDATE;

    hwnd = get_full_window_handle( hwnd );

    if (!is_window_drawable( hwnd, TRUE ))
        SetRectEmpty( &rc );
    else
        get_client_rect( hwnd, &rc, get_thread_dpi() );

    if (clip_rect) intersect_rect( &cliprc, &rc, clip_rect );
    else cliprc = rc;

    if (rect) intersect_rect( &rc, &rc, rect );
    if (update_rgn) own_rgn = FALSE;
    else if (update) update_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0 );

    new_caret_pos.x = new_caret_pos.y = 0;

    if (!IsRectEmpty( &cliprc ) && (dx || dy))
    {
        DWORD style = get_window_long( hwnd, GWL_STYLE );
        DWORD dcxflags = 0;

        caret_hwnd = fix_caret( hwnd, &rc, dx, dy, flags, &move_caret, &new_caret_pos );
        if (caret_hwnd) NtUserHideCaret( caret_hwnd );

        if (!(flags & SW_NODCCACHE)) dcxflags |= DCX_CACHE;
        if (style & WS_CLIPSIBLINGS) dcxflags |= DCX_CLIPSIBLINGS;
        if (get_class_long( hwnd, GCL_STYLE, FALSE ) & CS_PARENTDC) dcxflags |= DCX_PARENTCLIP;
        if (!(flags & SW_SCROLLCHILDREN) && (style & WS_CLIPCHILDREN))
            dcxflags |= DCX_CLIPCHILDREN;
        hdc = NtUserGetDCEx( hwnd, 0, dcxflags);
        if (hdc)
        {
            NtUserScrollDC( hdc, dx, dy, &rc, &cliprc, update_rgn, update_rect );
            NtUserReleaseDC( hwnd, hdc );
            if (!update) NtUserRedrawWindow( hwnd, NULL, update_rgn, rdw_flags );
        }

        /* If the windows has an update region, this must be scrolled as well.
         * Keep a copy in winupd_rgn to be added to hrngUpdate at the end. */
        temp_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0 );
        retval = NtUserGetUpdateRgn( hwnd, temp_rgn, FALSE );
        if (retval != NULLREGION)
        {
            HRGN clip_rgn = NtGdiCreateRectRgn( cliprc.left, cliprc.top,
                                                cliprc.right, cliprc.bottom );
            if (!own_rgn)
            {
                winupd_rgn = NtGdiCreateRectRgn( 0, 0, 0, 0);
                NtGdiCombineRgn( winupd_rgn, temp_rgn, 0, RGN_COPY);
            }
            NtGdiOffsetRgn( temp_rgn, dx, dy );
            NtGdiCombineRgn( temp_rgn, temp_rgn, clip_rgn, RGN_AND );
            if (!own_rgn) NtGdiCombineRgn( winupd_rgn, winupd_rgn, temp_rgn, RGN_OR );
            NtUserRedrawWindow( hwnd, NULL, temp_rgn, rdw_flags );

           /*
            * Catch the case where the scrolling amount exceeds the size of the
            * original window. This generated a second update area that is the
            * location where the original scrolled content would end up.
            * This second region is not returned by the ScrollDC and sets
            * ScrollWindowEx apart from just a ScrollDC.
            *
            * This has been verified with testing on windows.
            */
            if (abs( dx ) > abs( rc.right - rc.left ) || abs( dy ) > abs( rc.bottom - rc.top ))
            {
                NtGdiSetRectRgn( temp_rgn, rc.left + dx, rc.top + dy, rc.right+dx, rc.bottom + dy );
                NtGdiCombineRgn( temp_rgn, temp_rgn, clip_rgn, RGN_AND );
                NtGdiCombineRgn( update_rgn, update_rgn, temp_rgn, RGN_OR );

                if (update_rect)
                {
                    RECT temp_rect;
                    NtGdiGetRgnBox( temp_rgn, &temp_rect );
                    union_rect( update_rect, update_rect, &temp_rect );
                }

                if (!own_rgn) NtGdiCombineRgn( winupd_rgn, winupd_rgn, temp_rgn, RGN_OR );
            }
            NtGdiDeleteObjectApp( clip_rgn );
        }
        NtGdiDeleteObjectApp( temp_rgn );
    }
    else
    {
        /* nothing was scrolled */
        if (!own_rgn) NtGdiSetRectRgn( update_rgn, 0, 0, 0, 0 );
        SetRectEmpty( update_rect );
    }

    if (flags & SW_SCROLLCHILDREN)
    {
        HWND *list = list_window_children( hwnd );
        if (list)
        {
            RECT r, dummy;
            int i;

            for (i = 0; list[i]; i++)
            {
                get_window_rect_rel( list[i], COORDS_PARENT, &r, get_thread_dpi() );
                if (!rect || intersect_rect( &dummy, &r, rect ))
                    NtUserSetWindowPos( list[i], 0, r.left + dx, r.top  + dy, 0, 0,
                                        SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE |
                                        SWP_NOREDRAW | SWP_DEFERERASE );
            }
            free( list );
        }
    }

    if (flags & (SW_INVALIDATE | SW_ERASE))
        NtUserRedrawWindow( hwnd, NULL, update_rgn, rdw_flags |
                            ((flags & SW_SCROLLCHILDREN) ? RDW_ALLCHILDREN : 0 ) );

    if (winupd_rgn)
    {
        NtGdiCombineRgn( update_rgn, update_rgn, winupd_rgn, RGN_OR );
        NtGdiDeleteObjectApp( winupd_rgn );
    }

    if (move_caret) NtUserSetCaretPos( new_caret_pos.x, new_caret_pos.y );
    if (caret_hwnd) NtUserShowCaret( caret_hwnd );
    if (own_rgn && update_rgn) NtGdiDeleteObjectApp( update_rgn );

    return retval;
}

/************************************************************************
 *           NtUserPrintWindow (win32u.@)
 */
BOOL WINAPI NtUserPrintWindow( HWND hwnd, HDC hdc, UINT flags )
{
    RECT rect = {0};
    HDC hwnd_dc;

    TRACE( "hwnd %p, hdc %p, flags %#x\n", hwnd, hdc, flags );

    if (flags & PW_RENDERFULLCONTENT)
        WARN( "PW_RENDERFULLCONTENT is unsupported.\n" );

    if (!is_window( hwnd ) || flags & ~(PW_CLIENTONLY | PW_RENDERFULLCONTENT))
        return FALSE;

    if (flags & PW_CLIENTONLY)
        NtUserGetClientRect( hwnd, &rect, NtUserGetDpiForWindow( hwnd ) );
    else
        NtUserGetWindowRect( hwnd, &rect, NtUserGetDpiForWindow( hwnd ) );

    if (is_window_visible( hwnd ))
    {
        NtUserRedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW );
        hwnd_dc = flags & PW_CLIENTONLY ? NtUserGetDC( hwnd ) : NtUserGetWindowDC( hwnd );
        NtGdiBitBlt( hdc, 0, 0, rect.right - rect.left, rect.bottom - rect.top, hwnd_dc, 0, 0, SRCCOPY, 0, 0 );
        NtUserReleaseDC( hwnd, hwnd_dc );
    }
    else
    {
        NtGdiPatBlt( hdc, 0, 0, rect.right - rect.left, rect.bottom - rect.top, BLACKNESS );
    }

    return TRUE;
}
