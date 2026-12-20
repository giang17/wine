/*
 * Copyright 2014 Henri Verbeet for CodeWeavers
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

#include "d2d1_private.h"
#include "wincodec.h"

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

static inline struct d2d_bitmap *impl_from_ID2D1Bitmap1(ID2D1Bitmap1 *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_bitmap, ID2D1Bitmap1_iface);
}

/* A multi-threaded factory serialises the objects it creates, not only its device
 * contexts: the bitmap methods below use the D3D11 immediate context of the device,
 * which is not thread-safe (DXVK's is not unless d3d11.enableContextLock), and run
 * on other threads than the drawing.  The device context calls hold the same lock. */
static CRITICAL_SECTION *d2d_bitmap_cs(const struct d2d_bitmap *bitmap)
{
    struct d2d_factory *factory = unsafe_impl_from_ID2D1Factory(bitmap->factory);
    return factory->factory_type == D2D1_FACTORY_TYPE_MULTI_THREADED ? &factory->cs : NULL;
}

/* Bytes per pixel of the formats a bitmap can be stored at a reduced size in: 8 bits per channel. */
static unsigned int d2d_bitmap_reduce_bpp(DXGI_FORMAT format)
{
    switch (format)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return 4;
        case DXGI_FORMAT_R8G8_UNORM:
            return 2;
        case DXGI_FORMAT_R8_UNORM:
        case DXGI_FORMAT_A8_UNORM:
            return 1;
        default:
            return 0;
    }
}

/* Fills dst with the area average of src, channel by channel. Either size may be the larger one along
 * either axis; every pixel of dst takes the part of src that falls on it. */
static BOOL d2d_bitmap_resample(const BYTE *src, UINT32 src_pitch, D2D1_SIZE_U src_size,
        BYTE *dst, UINT32 dst_pitch, D2D1_SIZE_U dst_size, unsigned int bpp)
{
    double rx = (double)src_size.width / dst_size.width, ry = (double)src_size.height / dst_size.height;
    unsigned int x, y, i, j, c, sx0, sx1, sy0, sy1;
    double x0, x1, y0, y1, w, v;
    float *row;

    if (!(row = malloc((size_t)src_size.width * bpp * sizeof(*row))))
        return FALSE;

    for (y = 0; y < dst_size.height; ++y)
    {
        y0 = y * ry;
        y1 = min((y + 1) * ry, (double)src_size.height);
        sy0 = y0;
        sy1 = min((unsigned int)ceil(y1), src_size.height);
        memset(row, 0, (size_t)src_size.width * bpp * sizeof(*row));
        for (j = sy0; j < sy1; ++j)
        {
            const BYTE *s = src + (size_t)j * src_pitch;

            w = (min(y1, j + 1.0) - max(y0, (double)j)) / (y1 - y0);
            for (i = 0; i < src_size.width * bpp; ++i)
                row[i] += s[i] * w;
        }

        for (x = 0; x < dst_size.width; ++x)
        {
            BYTE *d = dst + (size_t)y * dst_pitch + (size_t)x * bpp;

            x0 = x * rx;
            x1 = min((x + 1) * rx, (double)src_size.width);
            sx0 = x0;
            sx1 = min((unsigned int)ceil(x1), src_size.width);
            for (c = 0; c < bpp; ++c)
            {
                v = 0.0;
                for (i = sx0; i < sx1; ++i)
                    v += row[i * bpp + c] * (min(x1, i + 1.0) - max(x0, (double)i));
                v = v / (x1 - x0) + 0.5;
                d[c] = v >= 255.0 ? 255 : (BYTE)v;
            }
        }
    }

    free(row);
    return TRUE;
}

static HRESULT d2d_bitmap_unmap(struct d2d_bitmap *bitmap)
{
    ID3D11DeviceContext *context;
    ID3D11Device *device;

    CRITICAL_SECTION *cs = d2d_bitmap_cs(bitmap);

    if (cs) EnterCriticalSection(cs);
    if (!bitmap->mapped_resource.pData)
    {
        if (cs) LeaveCriticalSection(cs);
        return D2DERR_WRONG_STATE;
    }

    ID3D11Resource_GetDevice(bitmap->resource, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11DeviceContext_Unmap(context, bitmap->resource, 0);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);

    memset(&bitmap->mapped_resource, 0, sizeof(bitmap->mapped_resource));
    if (cs) LeaveCriticalSection(cs);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_QueryInterface(ID2D1Bitmap1 *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1Bitmap1)
            || IsEqualGUID(iid, &IID_ID2D1Bitmap)
            || IsEqualGUID(iid, &IID_ID2D1Image)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1Bitmap1_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_bitmap_AddRef(ID2D1Bitmap1 *iface)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);
    ULONG refcount = InterlockedIncrement(&bitmap->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);

    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_bitmap_Release(ID2D1Bitmap1 *iface)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);
    ULONG refcount = InterlockedDecrement(&bitmap->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);

    if (!refcount)
    {
        if (bitmap->srv)
            ID3D11ShaderResourceView_Release(bitmap->srv);
        if (bitmap->rtv)
            ID3D11RenderTargetView_Release(bitmap->rtv);
        if (bitmap->surface)
            IDXGISurface_Release(bitmap->surface);
        if (bitmap->color_context)
            ID2D1ColorContext_Release(bitmap->color_context);
        ID3D11Resource_Release(bitmap->resource);
        ID2D1Factory_Release(bitmap->factory);
        free(bitmap);
    }

    return refcount;
}

static void STDMETHODCALLTYPE d2d_bitmap_GetFactory(ID2D1Bitmap1 *iface, ID2D1Factory **factory)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = bitmap->factory);
}

static D2D1_SIZE_F * STDMETHODCALLTYPE d2d_bitmap_GetSize(ID2D1Bitmap1 *iface, D2D1_SIZE_F *size)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, size %p.\n", iface, size);

    size->width = bitmap->pixel_size.width / (bitmap->dpi_x / 96.0f);
    size->height = bitmap->pixel_size.height / (bitmap->dpi_y / 96.0f);
    return size;
}

static D2D1_SIZE_U * STDMETHODCALLTYPE d2d_bitmap_GetPixelSize(ID2D1Bitmap1 *iface, D2D1_SIZE_U *pixel_size)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, pixel_size %p.\n", iface, pixel_size);

    *pixel_size = bitmap->pixel_size;
    return pixel_size;
}

static D2D1_PIXEL_FORMAT * STDMETHODCALLTYPE d2d_bitmap_GetPixelFormat(ID2D1Bitmap1 *iface, D2D1_PIXEL_FORMAT *format)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, format %p.\n", iface, format);

    *format = bitmap->format;
    return format;
}

static void STDMETHODCALLTYPE d2d_bitmap_GetDpi(ID2D1Bitmap1 *iface, float *dpi_x, float *dpi_y)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, dpi_x %p, dpi_y %p.\n", iface, dpi_x, dpi_y);

    *dpi_x = bitmap->dpi_x;
    *dpi_y = bitmap->dpi_y;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_CopyFromBitmap(ID2D1Bitmap1 *iface,
        const D2D1_POINT_2U *dst_point, ID2D1Bitmap *bitmap, const D2D1_RECT_U *src_rect)
{
    struct d2d_bitmap *src_bitmap = unsafe_impl_from_ID2D1Bitmap(bitmap);
    struct d2d_bitmap *dst_bitmap = impl_from_ID2D1Bitmap1(iface);
    ID3D11DeviceContext *context;
    CRITICAL_SECTION *cs;
    ID3D11Device *device;
    D3D11_BOX box;

    TRACE("iface %p, dst_point %s, bitmap %p, src_rect %s.\n", iface,
            debug_d2d_point_2u(dst_point), bitmap, debug_d2d_rect_u(src_rect));

    if (d2d_bitmap_is_reduced(src_bitmap) || d2d_bitmap_is_reduced(dst_bitmap))
    {
        FIXME("Copying from or to a bitmap stored at a reduced size is not implemented.\n");
        return E_NOTIMPL;
    }

    if (src_rect)
    {
        box.left = src_rect->left;
        box.top = src_rect->top;
        box.front = 0;
        box.right = src_rect->right;
        box.bottom = src_rect->bottom;
        box.back = 1;
    }

    cs = d2d_bitmap_cs(dst_bitmap);
    if (cs) EnterCriticalSection(cs);
    ID3D11Resource_GetDevice(dst_bitmap->resource, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    ID3D11DeviceContext_CopySubresourceRegion(context, dst_bitmap->resource, 0,
            dst_point ? dst_point->x : 0, dst_point ? dst_point->y : 0, 0,
            src_bitmap->resource, 0, src_rect ? &box : NULL);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    if (cs) LeaveCriticalSection(cs);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_CopyFromRenderTarget(ID2D1Bitmap1 *iface,
        const D2D1_POINT_2U *dst_point, ID2D1RenderTarget *render_target, const D2D1_RECT_U *src_rect)
{
    ID2D1DeviceContext *device_context;
    ID2D1Bitmap *target_bitmap = NULL;
    ID2D1Image *target = NULL;
    HRESULT hr;

    TRACE("iface %p, dst_point %s, render_target %p, src_rect %s.\n", iface,
            debug_d2d_point_2u(dst_point), render_target, debug_d2d_rect_u(src_rect));

    if (FAILED(hr = ID2D1RenderTarget_QueryInterface(render_target, &IID_ID2D1DeviceContext,
            (void **)&device_context)))
    {
        return hr;
    }

    ID2D1DeviceContext_GetTarget(device_context, &target);
    ID2D1DeviceContext_Release(device_context);

    if (target)
    {
        ID2D1Image_QueryInterface(target, &IID_ID2D1Bitmap, (void **)&target_bitmap);
        ID2D1Image_Release(target);
    }

    if (!target_bitmap)
        return D2DERR_RECREATE_TARGET;

    hr = ID2D1Bitmap1_CopyFromBitmap(iface, dst_point, target_bitmap, src_rect);
    ID2D1Bitmap_Release(target_bitmap);

    return hr;
}

/* The rectangle of the texture the pixels of dst_rect fall on, rounded outwards, takes the area
 * average of the data. A partial update can therefore change texture pixels that are shared with
 * pixels outside dst_rect. */
static HRESULT d2d_bitmap_copy_from_memory_reduced(struct d2d_bitmap *bitmap, ID3D11DeviceContext *context,
        const D2D1_RECT_U *dst_rect, const void *src_data, UINT32 pitch)
{
    D2D1_SIZE_U pixel = bitmap->pixel_size, texture = bitmap->texture_size, src_size, dst_size;
    unsigned int bpp = d2d_bitmap_reduce_bpp(bitmap->format.format);
    D2D1_RECT_U r = {0, 0, pixel.width, pixel.height};
    UINT32 dst_pitch;
    D3D11_BOX box;
    BYTE *data;

    if (!src_data)
        return E_INVALIDARG;
    if (dst_rect)
        r = *dst_rect;
    r.right = min(r.right, pixel.width);
    r.bottom = min(r.bottom, pixel.height);
    if (r.left >= r.right || r.top >= r.bottom)
        return S_OK;

    box.left = (UINT64)r.left * texture.width / pixel.width;
    box.right = ((UINT64)r.right * texture.width + pixel.width - 1) / pixel.width;
    box.top = (UINT64)r.top * texture.height / pixel.height;
    box.bottom = ((UINT64)r.bottom * texture.height + pixel.height - 1) / pixel.height;
    box.front = 0;
    box.back = 1;

    src_size.width = r.right - r.left;
    src_size.height = r.bottom - r.top;
    dst_size.width = box.right - box.left;
    dst_size.height = box.bottom - box.top;
    dst_pitch = dst_size.width * bpp;
    if (!(data = malloc((size_t)dst_pitch * dst_size.height)))
        return E_OUTOFMEMORY;
    if (!d2d_bitmap_resample(src_data, pitch, src_size, data, dst_pitch, dst_size, bpp))
    {
        free(data);
        return E_OUTOFMEMORY;
    }
    ID3D11DeviceContext_UpdateSubresource(context, bitmap->resource, 0, &box, data, dst_pitch, 0);
    free(data);

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_CopyFromMemory(ID2D1Bitmap1 *iface,
        const D2D1_RECT_U *dst_rect, const void *src_data, UINT32 pitch)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);
    ID3D11DeviceContext *context;
    CRITICAL_SECTION *cs;
    ID3D11Device *device;
    HRESULT hr = S_OK;
    D3D11_BOX box;

    TRACE("iface %p, dst_rect %s, src_data %p, pitch %u.\n", iface, debug_d2d_rect_u(dst_rect),
            src_data, pitch);

    if (dst_rect)
    {
        box.left = dst_rect->left;
        box.top = dst_rect->top;
        box.front = 0;
        box.right = dst_rect->right;
        box.bottom = dst_rect->bottom;
        box.back = 1;
    }

    cs = d2d_bitmap_cs(bitmap);
    if (cs) EnterCriticalSection(cs);
    ID3D11Resource_GetDevice(bitmap->resource, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    if (d2d_bitmap_is_reduced(bitmap))
        hr = d2d_bitmap_copy_from_memory_reduced(bitmap, context, dst_rect, src_data, pitch);
    else
        ID3D11DeviceContext_UpdateSubresource(context, bitmap->resource, 0, dst_rect ? &box : NULL, src_data, pitch, 0);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    if (cs) LeaveCriticalSection(cs);

    return hr;
}

static void STDMETHODCALLTYPE d2d_bitmap_GetColorContext(ID2D1Bitmap1 *iface, ID2D1ColorContext **context)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, context %p.\n", iface, context);

    if ((*context = bitmap->color_context))
        ID2D1ColorContext_AddRef(*context);
}

static D2D1_BITMAP_OPTIONS STDMETHODCALLTYPE d2d_bitmap_GetOptions(ID2D1Bitmap1 *iface)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p.\n", iface);

    return bitmap->options;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_GetSurface(ID2D1Bitmap1 *iface, IDXGISurface **surface)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p, surface %p.\n", iface, surface);

    *surface = bitmap->surface;
    if (*surface)
        IDXGISurface_AddRef(*surface);

    return *surface ? S_OK : D2DERR_INVALID_CALL;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_Map(ID2D1Bitmap1 *iface, D2D1_MAP_OPTIONS options,
        D2D1_MAPPED_RECT *mapped_rect)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);
    D3D11_MAPPED_SUBRESOURCE mapped_resource;
    ID3D11DeviceContext *context;
    CRITICAL_SECTION *cs;
    ID3D11Device *device;
    D3D11_MAP map_type;
    HRESULT hr;

    TRACE("iface %p, options %#x, mapped_rect %p.\n", iface, options, mapped_rect);

    if (!(bitmap->options & D2D1_BITMAP_OPTIONS_CPU_READ))
        return E_INVALIDARG;

    if (options == D2D1_MAP_OPTIONS_READ)
        map_type = D3D11_MAP_READ;
    else if (options == D2D1_MAP_OPTIONS_WRITE)
        map_type = D3D11_MAP_WRITE;
    else if (options == (D2D1_MAP_OPTIONS_READ | D2D1_MAP_OPTIONS_WRITE))
        map_type = D3D11_MAP_READ_WRITE;
    else if (options == (D2D1_MAP_OPTIONS_WRITE | D2D1_MAP_OPTIONS_DISCARD))
        map_type = D3D11_MAP_WRITE_DISCARD;
    else
    {
        WARN("Invalid mapping options %#x.\n", options);
        return E_INVALIDARG;
    }

    cs = d2d_bitmap_cs(bitmap);
    if (cs) EnterCriticalSection(cs);
    if (bitmap->mapped_resource.pData)
    {
        if (cs) LeaveCriticalSection(cs);
        return D2DERR_WRONG_STATE;
    }

    ID3D11Resource_GetDevice(bitmap->resource, &device);
    ID3D11Device_GetImmediateContext(device, &context);
    if (SUCCEEDED(hr = ID3D11DeviceContext_Map(context, bitmap->resource, 0, map_type,
            0, &mapped_resource)))
    {
        bitmap->mapped_resource = mapped_resource;
    }
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    if (cs) LeaveCriticalSection(cs);

    if (FAILED(hr))
    {
        WARN("Failed to map resource, hr %#lx.\n", hr);
        return E_INVALIDARG;
    }

    mapped_rect->pitch = bitmap->mapped_resource.RowPitch;
    mapped_rect->bits  = bitmap->mapped_resource.pData;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE d2d_bitmap_Unmap(ID2D1Bitmap1 *iface)
{
    struct d2d_bitmap *bitmap = impl_from_ID2D1Bitmap1(iface);

    TRACE("iface %p.\n", iface);

    return d2d_bitmap_unmap(bitmap);
}

static const struct ID2D1Bitmap1Vtbl d2d_bitmap_vtbl =
{
    d2d_bitmap_QueryInterface,
    d2d_bitmap_AddRef,
    d2d_bitmap_Release,
    d2d_bitmap_GetFactory,
    d2d_bitmap_GetSize,
    d2d_bitmap_GetPixelSize,
    d2d_bitmap_GetPixelFormat,
    d2d_bitmap_GetDpi,
    d2d_bitmap_CopyFromBitmap,
    d2d_bitmap_CopyFromRenderTarget,
    d2d_bitmap_CopyFromMemory,
    d2d_bitmap_GetColorContext,
    d2d_bitmap_GetOptions,
    d2d_bitmap_GetSurface,
    d2d_bitmap_Map,
    d2d_bitmap_Unmap,
};

/* The formats bitmaps can be created in, with the alpha modes each takes and
 * whether it can be a target.  Also the answer
 * ID2D1DeviceContext::IsDxgiFormatSupported() gives, there for the format
 * alone.  Measured on Windows 10 for every DXGI format and alpha mode, with
 * and without D2D1_BITMAP_OPTIONS_TARGET (test_dxgi_format_support). */
static const struct
{
    D2D1_PIXEL_FORMAT format;
    BOOL target;
}
supported_formats[] =
{
    {{DXGI_FORMAT_R32G32B32A32_FLOAT,    D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_R32G32B32A32_FLOAT,    D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_R16G16B16A16_FLOAT,    D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_R16G16B16A16_FLOAT,    D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_R16G16B16A16_UNORM,    D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_R16G16B16A16_UNORM,    D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_R10G10B10A2_UNORM,     D2D1_ALPHA_MODE_PREMULTIPLIED}, FALSE},
    {{DXGI_FORMAT_R10G10B10A2_UNORM,     D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_R8G8B8A8_UNORM,        D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_R8G8B8A8_UNORM,        D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,   D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,   D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_R8G8_UNORM,            D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_R8_UNORM,              D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_A8_UNORM,              D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_A8_UNORM,              D2D1_ALPHA_MODE_STRAIGHT     }, TRUE },
    {{DXGI_FORMAT_BC1_UNORM,             D2D1_ALPHA_MODE_PREMULTIPLIED}, FALSE},
    {{DXGI_FORMAT_BC1_UNORM,             D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_BC2_UNORM,             D2D1_ALPHA_MODE_PREMULTIPLIED}, FALSE},
    {{DXGI_FORMAT_BC2_UNORM,             D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_BC3_UNORM,             D2D1_ALPHA_MODE_PREMULTIPLIED}, FALSE},
    {{DXGI_FORMAT_BC3_UNORM,             D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_B8G8R8A8_UNORM,        D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_B8G8R8A8_UNORM,        D2D1_ALPHA_MODE_IGNORE       }, TRUE },
    {{DXGI_FORMAT_B8G8R8X8_UNORM,        D2D1_ALPHA_MODE_IGNORE       }, FALSE},
    {{DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,   D2D1_ALPHA_MODE_PREMULTIPLIED}, TRUE },
    {{DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,   D2D1_ALPHA_MODE_IGNORE       }, TRUE },
};

static BOOL format_supported(const D2D1_PIXEL_FORMAT *format, D2D1_BITMAP_OPTIONS options)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(supported_formats); ++i)
    {
        if (supported_formats[i].format.format == format->format
                && supported_formats[i].format.alphaMode == format->alphaMode)
            return !(options & D2D1_BITMAP_OPTIONS_TARGET) || supported_formats[i].target;
    }

    return FALSE;
}

BOOL d2d_dxgi_format_supported(DXGI_FORMAT format)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(supported_formats); ++i)
    {
        if (supported_formats[i].format.format == format)
            return TRUE;
    }

    return FALSE;
}

static void d2d_bitmap_init(struct d2d_bitmap *bitmap, struct d2d_device_context *context,
        ID3D11Resource *resource, D2D1_SIZE_U size, const D2D1_BITMAP_PROPERTIES1 *desc)
{
    ID3D11Device *d3d_device;
    HRESULT hr;

    bitmap->ID2D1Bitmap1_iface.lpVtbl = &d2d_bitmap_vtbl;
    bitmap->refcount = 1;
    ID2D1Factory_AddRef(bitmap->factory = context->factory);
    ID3D11Resource_AddRef(bitmap->resource = resource);
    bitmap->pixel_size = size;
    bitmap->texture_size = size;
    bitmap->format = desc->pixelFormat;
    bitmap->dpi_x = desc->dpiX;
    bitmap->dpi_y = desc->dpiY;
    bitmap->options = desc->bitmapOptions;
    if (desc->colorContext)
        ID2D1ColorContext_AddRef(bitmap->color_context = desc->colorContext);

    if (d2d_device_context_is_dxgi_target(context))
        ID3D11Resource_QueryInterface(resource, &IID_IDXGISurface, (void **)&bitmap->surface);

    ID3D11Resource_GetDevice(resource, &d3d_device);
    if (bitmap->options & D2D1_BITMAP_OPTIONS_TARGET)
    {
        if (FAILED(hr = ID3D11Device_CreateRenderTargetView(d3d_device, resource, NULL, &bitmap->rtv)))
            WARN("Failed to create RTV, hr %#lx.\n", hr);
    }

    if (!(bitmap->options & D2D1_BITMAP_OPTIONS_CANNOT_DRAW))
    {
        if (FAILED(hr = ID3D11Device_CreateShaderResourceView(d3d_device, resource, NULL, &bitmap->srv)))
            WARN("Failed to create SRV, hr %#lx.\n", hr);
    }
    ID3D11Device_Release(d3d_device);

    if (bitmap->dpi_x == 0.0f && bitmap->dpi_y == 0.0f)
    {
        bitmap->dpi_x = 96.0f;
        bitmap->dpi_y = 96.0f;
    }
}

static BOOL check_bitmap_options(unsigned int options)
{
    switch (options)
    {
        case D2D1_BITMAP_OPTIONS_NONE:
        case D2D1_BITMAP_OPTIONS_TARGET:
        case D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW:
        case D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW | D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE:
        case D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE:
        case D2D1_BITMAP_OPTIONS_CANNOT_DRAW | D2D1_BITMAP_OPTIONS_CPU_READ:
            return TRUE;
        default:
            WARN("Invalid bitmap options %#x.\n", options);
            return FALSE;
    }
}

/* A drawable bitmap that is larger than the device can hold is stored in a texture that is reduced to
 * the limit along each axis that exceeds it; the data is averaged down. Drawing samples the texture with
 * normalised coordinates and shows the bitmap at its full size, at the resolution of the texture.
 * GL drivers that limit textures to 16384 pixels (Mesa) reject e.g. the 226x22826 filmstrips of
 * VSTGUI plug-ins with E_INVALIDARG, which left their knobs blank. Only tried after the full size
 * failed, so a device that holds the full size keeps it. */
static HRESULT d2d_bitmap_create_reduced_texture(struct d2d_device_context *context,
        D3D11_TEXTURE2D_DESC *texture_desc, D2D1_SIZE_U size, const void *src_data, UINT32 pitch,
        const D2D1_BITMAP_PROPERTIES1 *desc, D2D1_SIZE_U *texture_size, ID3D11Texture2D **texture)
{
    D3D11_SUBRESOURCE_DATA resource_data;
    D3D_FEATURE_LEVEL feature_level;
    HRESULT hr = E_INVALIDARG;
    unsigned int bpp, limit;
    D2D1_SIZE_U reduced;
    BYTE *data = NULL;
    static LONG once;

    if (desc->bitmapOptions != D2D1_BITMAP_OPTIONS_NONE || !(bpp = d2d_bitmap_reduce_bpp(desc->pixelFormat.format)))
        return hr;

    feature_level = ID3D11Device1_GetFeatureLevel(context->d3d_device);
    if (feature_level >= D3D_FEATURE_LEVEL_11_0)
        limit = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    else if (feature_level >= D3D_FEATURE_LEVEL_10_0)
        limit = 8192;
    else
        limit = 4096;

    for (; limit >= 2048; limit /= 2)
    {
        if (size.width <= limit && size.height <= limit)
            continue;

        reduced.width = min(size.width, limit);
        reduced.height = min(size.height, limit);
        texture_desc->Width = reduced.width;
        texture_desc->Height = reduced.height;
        if (src_data)
        {
            resource_data.SysMemPitch = reduced.width * bpp;
            resource_data.SysMemSlicePitch = 0;
            if (!(data = malloc((size_t)resource_data.SysMemPitch * reduced.height)))
                return E_OUTOFMEMORY;
            if (!d2d_bitmap_resample(src_data, pitch, size, data, resource_data.SysMemPitch, reduced, bpp))
            {
                free(data);
                return E_OUTOFMEMORY;
            }
            resource_data.pSysMem = data;
        }

        hr = ID3D11Device1_CreateTexture2D(context->d3d_device, texture_desc, src_data ? &resource_data : NULL, texture);
        free(data);
        data = NULL;
        if (SUCCEEDED(hr))
        {
            if (!InterlockedExchange(&once, 1))
                FIXME("Bitmap of %ux%u pixels exceeds the texture size of the device, stored at %ux%u.\n",
                        size.width, size.height, reduced.width, reduced.height);
            else
                WARN("Bitmap of %ux%u pixels exceeds the texture size of the device, stored at %ux%u.\n",
                        size.width, size.height, reduced.width, reduced.height);
            *texture_size = reduced;
            return hr;
        }
        if (hr != E_INVALIDARG)
            return hr;
    }

    return hr;
}

HRESULT d2d_bitmap_create(struct d2d_device_context *context, D2D1_SIZE_U size, const void *src_data,
        UINT32 pitch, const D2D1_BITMAP_PROPERTIES1 *desc, struct d2d_bitmap **bitmap)
{
    D3D11_SUBRESOURCE_DATA resource_data;
    D2D1_BITMAP_PROPERTIES1 bitmap_desc;
    D3D11_TEXTURE2D_DESC texture_desc;
    D2D1_SIZE_U texture_size = size;
    ID3D11Texture2D *texture;
    HRESULT hr;

    if (!format_supported(&desc->pixelFormat, desc->bitmapOptions))
    {
        WARN("Tried to create bitmap with unsupported format {%#x / %#x}.\n",
                desc->pixelFormat.format, desc->pixelFormat.alphaMode);
        return D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    }

    if (desc->dpiX == 0.0f && desc->dpiY == 0.0f)
    {
        bitmap_desc = *desc;
        bitmap_desc.dpiX = context->desc.dpiX;
        bitmap_desc.dpiY = context->desc.dpiY;
        desc = &bitmap_desc;
    }
    else if (desc->dpiX <= 0.0f || desc->dpiY <= 0.0f)
    {
        return E_INVALIDARG;
    }

    if (!check_bitmap_options(desc->bitmapOptions))
        return E_INVALIDARG;

    texture_desc.Width = size.width;
    texture_desc.Height = size.height;
    if (!texture_desc.Width || !texture_desc.Height)
        texture_desc.Width = texture_desc.Height = 1;
    texture_desc.MipLevels = 1;
    texture_desc.ArraySize = 1;
    texture_desc.Format = desc->pixelFormat.format;
    texture_desc.SampleDesc.Count = 1;
    texture_desc.SampleDesc.Quality = 0;
    texture_desc.Usage = D3D11_USAGE_DEFAULT;
    if (desc->bitmapOptions & D2D1_BITMAP_OPTIONS_CPU_READ)
        texture_desc.Usage = D3D11_USAGE_STAGING;
    texture_desc.BindFlags = 0;
    if (desc->bitmapOptions & D2D1_BITMAP_OPTIONS_TARGET)
        texture_desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (!(desc->bitmapOptions & D2D1_BITMAP_OPTIONS_CANNOT_DRAW))
        texture_desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    texture_desc.CPUAccessFlags = 0;
    if (desc->bitmapOptions & D2D1_BITMAP_OPTIONS_CPU_READ)
        texture_desc.CPUAccessFlags |= D3D11_CPU_ACCESS_READ;
    texture_desc.MiscFlags = 0;
    if (desc->bitmapOptions & D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE)
        texture_desc.MiscFlags |= D3D11_RESOURCE_MISC_GDI_COMPATIBLE;

    resource_data.pSysMem = src_data;
    resource_data.SysMemPitch = pitch;

    if (FAILED(hr = ID3D11Device1_CreateTexture2D(context->d3d_device, &texture_desc,
            src_data ? &resource_data : NULL, &texture))
            && (hr != E_INVALIDARG || FAILED(hr = d2d_bitmap_create_reduced_texture(context, &texture_desc,
            size, src_data, pitch, desc, &texture_size, &texture))))
    {
        ERR("Failed to create texture, hr %#lx.\n", hr);
        return hr;
    }

    if ((*bitmap = calloc(1, sizeof(**bitmap))))
    {
        d2d_bitmap_init(*bitmap, context, (ID3D11Resource *)texture, size, desc);
        (*bitmap)->texture_size = texture_size;
        TRACE("Created bitmap %p.\n", *bitmap);
    }
    ID3D11Texture2D_Release(texture);

    return *bitmap ? S_OK : E_OUTOFMEMORY;
}

unsigned int d2d_get_bitmap_options_for_surface(IDXGISurface *surface)
{
    D3D11_TEXTURE2D_DESC desc;
    unsigned int options = 0;
    ID3D11Texture2D *texture;

    if (FAILED(IDXGISurface_QueryInterface(surface, &IID_ID3D11Texture2D, (void **)&texture)))
        return 0;

    ID3D11Texture2D_GetDesc(texture, &desc);
    ID3D11Texture2D_Release(texture);

    if (desc.BindFlags & D3D11_BIND_RENDER_TARGET)
        options |= D2D1_BITMAP_OPTIONS_TARGET;
    if (!(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE))
        options |= D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (desc.MiscFlags & D3D11_RESOURCE_MISC_GDI_COMPATIBLE)
        options |= D2D1_BITMAP_OPTIONS_GDI_COMPATIBLE;
    if (desc.Usage == D3D11_USAGE_STAGING && desc.CPUAccessFlags & D3D11_CPU_ACCESS_READ)
        options |= D2D1_BITMAP_OPTIONS_CPU_READ;

    return options;
}

HRESULT d2d_bitmap_create_shared(struct d2d_device_context *context, REFIID iid, void *data,
        const D2D1_BITMAP_PROPERTIES1 *desc, struct d2d_bitmap **bitmap)
{
    D2D1_BITMAP_PROPERTIES1 d;

    if (IsEqualGUID(iid, &IID_ID2D1Bitmap))
    {
        struct d2d_bitmap *src_impl = unsafe_impl_from_ID2D1Bitmap(data);
        ID3D11Device *device;
        HRESULT hr = S_OK;

        if (src_impl->factory != context->factory)
        {
            hr = D2DERR_WRONG_FACTORY;
            goto failed;
        }

        ID3D11Resource_GetDevice(src_impl->resource, &device);
        ID3D11Device_Release(device);
        if (device != (ID3D11Device *)context->d3d_device)
        {
            hr = D2DERR_UNSUPPORTED_OPERATION;
            goto failed;
        }

        if (desc)
        {
            d = *desc;
            if (d.pixelFormat.format == DXGI_FORMAT_UNKNOWN)
                d.pixelFormat.format = src_impl->format.format;
            if (d.pixelFormat.alphaMode == D2D1_ALPHA_MODE_UNKNOWN)
                d.pixelFormat.alphaMode = src_impl->format.alphaMode;
        }
        else
        {
            d.pixelFormat = src_impl->format;
            d.dpiX = src_impl->dpi_x;
            d.dpiY = src_impl->dpi_y;
            d.bitmapOptions = src_impl->options;
            d.colorContext = NULL;
        }
        desc = &d;

        if (!format_supported(&desc->pixelFormat, desc->bitmapOptions))
        {
            WARN("Tried to create bitmap with unsupported format {%#x / %#x}.\n",
                    desc->pixelFormat.format, desc->pixelFormat.alphaMode);
            hr = D2DERR_UNSUPPORTED_PIXEL_FORMAT;
            goto failed;
        }

        if (!(*bitmap = calloc(1, sizeof(**bitmap))))
        {
            hr = E_OUTOFMEMORY;
            goto failed;
        }

        d2d_bitmap_init(*bitmap, context, src_impl->resource, src_impl->pixel_size, desc);
        (*bitmap)->texture_size = src_impl->texture_size;
        TRACE("Created bitmap %p.\n", *bitmap);

    failed:
        return hr;
    }

    if (IsEqualGUID(iid, &IID_IDXGISurface) || IsEqualGUID(iid, &IID_IDXGISurface1)
            || IsEqualGUID(iid, &IID_IDXGISurface2))
    {
        DXGI_SURFACE_DESC surface_desc;
        IDXGISurface *surface = data;
        ID3D11Resource *resource;
        D2D1_SIZE_U pixel_size;
        ID3D11Device *device;
        HRESULT hr;

        if (FAILED(IDXGISurface_QueryInterface(surface, &IID_ID3D11Resource, (void **)&resource)))
        {
            WARN("Failed to get d3d resource from dxgi surface.\n");
            return E_FAIL;
        }

        ID3D11Resource_GetDevice(resource, &device);
        ID3D11Device_Release(device);
        if (device != (ID3D11Device *)context->d3d_device)
        {
            ID3D11Resource_Release(resource);
            return D2DERR_UNSUPPORTED_OPERATION;
        }

        if (FAILED(hr = IDXGISurface_GetDesc(surface, &surface_desc)))
        {
            WARN("Failed to get surface desc, hr %#lx.\n", hr);
            ID3D11Resource_Release(resource);
            return hr;
        }

        if (!(*bitmap = calloc(1, sizeof(**bitmap))))
        {
            ID3D11Resource_Release(resource);
            return E_OUTOFMEMORY;
        }

        if (!desc)
        {
            memset(&d, 0, sizeof(d));
            d.pixelFormat.format = surface_desc.Format;
            d.bitmapOptions = d2d_get_bitmap_options_for_surface(surface);
        }
        else
        {
            d = *desc;
            if (d.pixelFormat.format == DXGI_FORMAT_UNKNOWN)
                d.pixelFormat.format = surface_desc.Format;
        }

        if (d.dpiX == 0.0f || d.dpiY == 0.0f)
        {
            if (d.dpiX == 0.0f)
                d.dpiX = context->desc.dpiX;
            if (d.dpiY == 0.0f)
                d.dpiY = context->desc.dpiY;
        }

        pixel_size.width = surface_desc.Width;
        pixel_size.height = surface_desc.Height;

        d2d_bitmap_init(*bitmap, context, resource, pixel_size, &d);
        ID3D11Resource_Release(resource);
        TRACE("Created bitmap %p.\n", *bitmap);

        return S_OK;
    }

    WARN("Unhandled interface %s.\n", debugstr_guid(iid));

    return E_INVALIDARG;
}

HRESULT d2d_bitmap_create_from_wic_bitmap(struct d2d_device_context *context, IWICBitmapSource *bitmap_source,
        const D2D1_BITMAP_PROPERTIES1 *desc, struct d2d_bitmap **bitmap)
{
    const D2D1_PIXEL_FORMAT *d2d_format;
    D2D1_BITMAP_PROPERTIES1 bitmap_desc;
    WICPixelFormatGUID wic_format;
    unsigned int bpp, data_size;
    D2D1_SIZE_U size;
    unsigned int i;
    WICRect rect;
    UINT32 pitch;
    HRESULT hr;
    void *data;

    static const struct
    {
        const WICPixelFormatGUID *wic;
        D2D1_PIXEL_FORMAT d2d;
    }
    format_lookup[] =
    {
        {&GUID_WICPixelFormat32bppPBGRA, {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}},
        {&GUID_WICPixelFormat32bppPRGBA, {DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}},
        {&GUID_WICPixelFormat32bppBGR,   {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}},
        {&GUID_WICPixelFormat32bppRGB,   {DXGI_FORMAT_R8G8B8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}},
    };

    if (FAILED(hr = IWICBitmapSource_GetSize(bitmap_source, &size.width, &size.height)))
    {
        WARN("Failed to get bitmap size, hr %#lx.\n", hr);
        return hr;
    }

    if (!desc)
    {
        bitmap_desc.pixelFormat.format = DXGI_FORMAT_UNKNOWN;
        bitmap_desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_UNKNOWN;
        bitmap_desc.dpiX = 0.0f;
        bitmap_desc.dpiY = 0.0f;
        bitmap_desc.bitmapOptions = 0;
        bitmap_desc.colorContext = NULL;
    }
    else
    {
        bitmap_desc = *desc;
    }

    if (FAILED(hr = IWICBitmapSource_GetPixelFormat(bitmap_source, &wic_format)))
    {
        WARN("Failed to get bitmap format, hr %#lx.\n", hr);
        return hr;
    }

    for (i = 0, d2d_format = NULL; i < ARRAY_SIZE(format_lookup); ++i)
    {
        if (IsEqualGUID(&wic_format, format_lookup[i].wic))
        {
            d2d_format = &format_lookup[i].d2d;
            break;
        }
    }

    if (!d2d_format)
    {
        WARN("Unsupported WIC bitmap format %s.\n", debugstr_guid(&wic_format));
        return D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    }

    if (bitmap_desc.pixelFormat.format == DXGI_FORMAT_UNKNOWN)
        bitmap_desc.pixelFormat.format = d2d_format->format;
    if (bitmap_desc.pixelFormat.alphaMode == D2D1_ALPHA_MODE_UNKNOWN)
        bitmap_desc.pixelFormat.alphaMode = d2d_format->alphaMode;

    switch (bitmap_desc.pixelFormat.format)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            bpp = 4;
            break;

        default:
            FIXME("Unhandled format %#x.\n", bitmap_desc.pixelFormat.format);
            return D2DERR_UNSUPPORTED_PIXEL_FORMAT;
    }

    pitch = ((bpp * size.width) + 15) & ~15;
    if (pitch / bpp < size.width)
        return E_OUTOFMEMORY;
    if (!(data = calloc(size.height, pitch)))
        return E_OUTOFMEMORY;
    data_size = size.height * pitch;

    rect.X = 0;
    rect.Y = 0;
    rect.Width = size.width;
    rect.Height = size.height;
    if (FAILED(hr = IWICBitmapSource_CopyPixels(bitmap_source, &rect, pitch, data_size, data)))
    {
        WARN("Failed to copy bitmap pixels, hr %#lx.\n", hr);
        free(data);
        return hr;
    }

    hr = d2d_bitmap_create(context, size, data, pitch, &bitmap_desc, bitmap);

    free(data);

    return hr;
}

struct d2d_bitmap *unsafe_impl_from_ID2D1Bitmap(ID2D1Bitmap *iface)
{
    if (!iface)
        return NULL;
    assert(iface->lpVtbl == (ID2D1BitmapVtbl *)&d2d_bitmap_vtbl);
    return CONTAINING_RECORD(iface, struct d2d_bitmap, ID2D1Bitmap1_iface);
}
