/*
 * Copyright 2017 Louis Lenders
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

#include <stdarg.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "winioctl.h"
#define WINE_MOUNTMGR_EXTENSIONS
#include "ddk/mountmgr.h"
#include "virtdisk.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(virtdisk);

DWORD WINAPI GetStorageDependencyInformation(HANDLE obj, GET_STORAGE_DEPENDENCY_FLAG flags, ULONG size, STORAGE_DEPENDENCY_INFO *info, ULONG *used)
{
    ULONG temp_size = sizeof(STORAGE_DEPENDENCY_INFO);

    FIXME("(%p, 0x%x, %lu, %p, %p): stub\n", obj, flags, size, info, used);

    if (used) *used = temp_size;

    if (!info || !size)
        return ERROR_INVALID_PARAMETER;

    if (size < temp_size)
        return ERROR_INSUFFICIENT_BUFFER;

    info->NumberEntries = 0;

    return ERROR_SUCCESS;
}

/* The handle of a virtual disk is a handle to the mount manager, which keeps the state and attaches the
 * image (dlls/mountmgr.sys/vdisk.c). Only ISO images are supported. */

static DWORD virtual_disk_ioctl( HANDLE handle, ULONG code, void *in, ULONG in_size, void *out, ULONG out_size )
{
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    status = NtDeviceIoControlFile( handle, NULL, NULL, NULL, &io, code, in, in_size, out, out_size );
    switch (status)
    {
    case STATUS_SUCCESS:
        return ERROR_SUCCESS;
    case STATUS_NOT_SUPPORTED:           /* a handle that is not from OpenVirtualDisk() */
    case STATUS_INVALID_DEVICE_REQUEST:
        return ERROR_INVALID_PARAMETER;
    case STATUS_NOT_IMPLEMENTED:         /* the host cannot attach images */
        return ERROR_CALL_NOT_IMPLEMENTED;
    default:
        return RtlNtStatusToDosError( status );
    }
}

DWORD WINAPI OpenVirtualDisk(VIRTUAL_STORAGE_TYPE *type, const WCHAR *path, VIRTUAL_DISK_ACCESS_MASK mask, OPEN_VIRTUAL_DISK_FLAG flags,
                             OPEN_VIRTUAL_DISK_PARAMETERS *param, HANDLE *handle)
{
    struct mountmgr_virtual_disk *input;
    ULONG version = param ? param->Version : OPEN_VIRTUAL_DISK_VERSION_1;
    ULONG access, len, size;
    const WCHAR *ext;
    HANDLE mgr;
    DWORD ret;
    BOOL iso;

    TRACE("(%p, %s, %#x, %#x, %p, %p)\n", type, wine_dbgstr_w(path), mask, flags, param, handle);

    if (!type || !path || !handle)
        return ERROR_INVALID_PARAMETER;

    switch (version)
    {
    case OPEN_VIRTUAL_DISK_VERSION_1:
        if (mask & ~VIRTUAL_DISK_ACCESS_ALL) return ERROR_INVALID_PARAMETER;
        access = mask;
        break;
    case OPEN_VIRTUAL_DISK_VERSION_2:
    case OPEN_VIRTUAL_DISK_VERSION_3:
        /* these have no access mask */
        if (mask) return ERROR_INVALID_PARAMETER;
        access = VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_DETACH | VIRTUAL_DISK_ACCESS_GET_INFO;
        break;
    default:
        return ERROR_INVALID_PARAMETER;
    }

    switch (type->DeviceId)
    {
    case VIRTUAL_STORAGE_TYPE_DEVICE_ISO:
        iso = TRUE;
        break;
    case VIRTUAL_STORAGE_TYPE_DEVICE_VHD:
    case VIRTUAL_STORAGE_TYPE_DEVICE_VHDX:
        iso = FALSE;
        break;
    case VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN:
        /* the provider follows from the name */
        ext = wcsrchr( path, '.' );
        if (ext && !wcsicmp( ext, L".iso" )) iso = TRUE;
        else if (ext && (!wcsicmp( ext, L".vhd" ) || !wcsicmp( ext, L".vhdx" ) ||
                         !wcsicmp( ext, L".avhd" ) || !wcsicmp( ext, L".avhdx" ))) iso = FALSE;
        else return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;
        break;
    default:
        return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;
    }

    if (!iso)
    {
        char buffer[512] = {0};
        LARGE_INTEGER pos;
        HANDLE file;
        DWORD read;

        if (flags & ~(OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS | OPEN_VIRTUAL_DISK_FLAG_BLANK_FILE))
            return ERROR_INVALID_PARAMETER;
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_EXISTING, 0, 0 );
        if (file == INVALID_HANDLE_VALUE) return GetLastError();
        /* a VHDX file begins with its signature, a VHD file ends with a footer */
        ReadFile( file, buffer, 8, &read, NULL );
        if (memcmp( buffer, "vhdxfile", 8 ))
        {
            pos.QuadPart = -512;
            if (!SetFilePointerEx( file, pos, NULL, FILE_END ) || !ReadFile( file, buffer, 512, &read, NULL ) ||
                read < 8 || memcmp( buffer, "conectix", 8 ))
            {
                CloseHandle( file );
                return ERROR_FILE_CORRUPT;
            }
        }
        CloseHandle( file );
        FIXME("VHD images are not supported\n");
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    /* an ISO image is read only and has no parents */
    if (flags) return ERROR_INVALID_PARAMETER;
    if (access & (VIRTUAL_DISK_ACCESS_ATTACH_RW | VIRTUAL_DISK_ACCESS_CREATE | VIRTUAL_DISK_ACCESS_METAOPS))
        return ERROR_INVALID_PARAMETER;

    if (!(len = GetFullPathNameW( path, 0, NULL, NULL ))) return GetLastError();
    size = offsetof( struct mountmgr_virtual_disk, path[len] );
    if (!(input = calloc( 1, size ))) return ERROR_OUTOFMEMORY;
    input->access = access;
    GetFullPathNameW( path, len, input->path, NULL );

    mgr = CreateFileW( MOUNTMGR_DOS_DEVICE_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, 0 );
    if (mgr == INVALID_HANDLE_VALUE)
    {
        free( input );
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    ret = virtual_disk_ioctl( mgr, IOCTL_MOUNTMGR_OPEN_VIRTUAL_DISK, input, size, NULL, 0 );
    free( input );
    if (ret) CloseHandle( mgr );
    else *handle = mgr;
    return ret;
}

DWORD WINAPI AttachVirtualDisk(HANDLE handle, PSECURITY_DESCRIPTOR sd, ATTACH_VIRTUAL_DISK_FLAG flags, ULONG specific_flags,
                               ATTACH_VIRTUAL_DISK_PARAMETERS *param, OVERLAPPED *overlapped)
{
    struct mountmgr_virtual_disk input = { .flags = flags };

    TRACE("(%p, %p, %#x, %#lx, %p, %p)\n", handle, sd, flags, specific_flags, param, overlapped);

    if (flags & ~(ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER |
                  ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME | ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST |
                  ATTACH_VIRTUAL_DISK_FLAG_NO_SECURITY_DESCRIPTOR))
        return ERROR_INVALID_PARAMETER;
    if (param && param->Version != ATTACH_VIRTUAL_DISK_VERSION_1 && param->Version != 2)
        return ERROR_INVALID_PARAMETER;

    if (sd) FIXME("security descriptor %p is ignored\n", sd);
    /* the image is attached when this returns */
    if (overlapped) FIXME("attaching synchronously\n");

    return virtual_disk_ioctl( handle, IOCTL_MOUNTMGR_ATTACH_VIRTUAL_DISK, &input, sizeof(input), NULL, 0 );
}

DWORD WINAPI DetachVirtualDisk(HANDLE handle, DETACH_VIRTUAL_DISK_FLAG flags, ULONG specific_flags)
{
    TRACE("(%p, %#x, %#lx)\n", handle, flags, specific_flags);

    if (flags) return ERROR_INVALID_PARAMETER;

    return virtual_disk_ioctl( handle, IOCTL_MOUNTMGR_DETACH_VIRTUAL_DISK, NULL, 0, NULL, 0 );
}

DWORD WINAPI GetVirtualDiskPhysicalPath(HANDLE handle, ULONG *size, WCHAR *path)
{
    struct mountmgr_virtual_disk output;
    WCHAR buffer[32];
    ULONG needed;
    DWORD ret;

    TRACE("(%p, %p, %p)\n", handle, size, path);

    if (!size) return ERROR_INVALID_PARAMETER;

    if ((ret = virtual_disk_ioctl( handle, IOCTL_MOUNTMGR_QUERY_VIRTUAL_DISK, NULL, 0, &output, sizeof(output) )))
        return ret;

    swprintf( buffer, ARRAY_SIZE(buffer), L"\\\\.\\CDROM%u", output.device_number );
    needed = (wcslen( buffer ) + 1) * sizeof(WCHAR);
    if (*size < needed)
    {
        *size = needed;
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (!path) return ERROR_INVALID_PARAMETER;
    memcpy( path, buffer, needed );
    *size = needed;
    return ERROR_SUCCESS;
}
