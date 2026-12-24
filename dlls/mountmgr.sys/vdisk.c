/*
 * Virtual disks (attached disk images)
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

/* A handle from OpenVirtualDisk() is a handle to the mount manager device that was given an image with
 * IOCTL_MOUNTMGR_OPEN_VIRTUAL_DISK. The state lives here and not in virtdisk.dll, because an attachment
 * ends when its handle is closed, also by the end of the process, unless it was attached with
 * ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME; then it outlives the handle and a later handle on the same
 * image detaches it.
 *
 * As on Windows 10 every handle has an attachment of its own (the same image attached through two
 * handles gives two drives), a handle without one reports the device of another attachment of its image,
 * and it detaches one that no handle owns any more.
 */

#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "mountmgr.h"
#include "virtdisk.h"
#include "unixlib.h"

#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mountmgr);

struct virtual_disk;

struct attachment
{
    struct list           entry;
    FILE_ID_INFORMATION   id;         /* identity of the image file */
    HANDLE                image;      /* keeps the image from being written to or deleted */
    struct virtual_disk  *owner;      /* handle that attached it, NULL once that is closed */
    BOOL                  permanent;  /* outlives its handle */
    STORAGE_DEVICE_NUMBER devnum;
    char                  udi[32];    /* name of the volume in the device list */
    char                  loop[1];    /* loop device the image is mounted from */
};

struct virtual_disk
{
    ULONG                 access;     /* VIRTUAL_DISK_ACCESS_* */
    FILE_ID_INFORMATION   id;         /* identity of the image file */
    struct attachment    *attachment; /* attachment made through this handle */
    UNICODE_STRING        path;       /* NT path of the image */
};

static struct list attachments = LIST_INIT(attachments);

/* held for a whole operation, including the calls that mount and unmount */
static CRITICAL_SECTION vdisk_section;
static CRITICAL_SECTION_DEBUG critsect_debug =
{
    0, 0, &vdisk_section,
    { &critsect_debug.ProcessLocksList, &critsect_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": vdisk_section") }
};
static CRITICAL_SECTION vdisk_section = { &critsect_debug, -1, 0, 0, 0, 0 };

static struct attachment *find_attachment( const FILE_ID_INFORMATION *id, BOOL unowned )
{
    struct attachment *attachment;

    LIST_FOR_EACH_ENTRY( attachment, &attachments, struct attachment, entry )
    {
        if (unowned && attachment->owner) continue;
        if (!memcmp( &attachment->id, id, sizeof(*id) )) return attachment;
    }
    return NULL;
}

static void detach( struct attachment *attachment )
{
    struct detach_image_params params = { attachment->loop };

    TRACE( "%s %s\n", debugstr_a(attachment->udi), debugstr_a(attachment->loop) );

    remove_virtual_dvd( attachment->udi );
    MOUNTMGR_CALL( detach_image, &params );
    if (attachment->owner) attachment->owner->attachment = NULL;
    list_remove( &attachment->entry );
    NtClose( attachment->image );
    free( attachment );
}

/* open an image; one that is open for writing is refused, and nothing writes to it while it is attached */
static NTSTATUS open_image( UNICODE_STRING *path, HANDLE *image, FILE_ID_INFORMATION *id )
{
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    InitializeObjectAttributes( &attr, path, OBJ_CASE_INSENSITIVE, 0, NULL );
    if ((status = NtCreateFile( image, GENERIC_READ | SYNCHRONIZE, &attr, &io, NULL, 0, FILE_SHARE_READ, FILE_OPEN,
                                FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0 )))
        return status;
    if (!is_cd_image( *image )) status = STATUS_FILE_CORRUPT_ERROR;
    else status = NtQueryInformationFile( *image, &io, id, sizeof(*id), FileIdInformation );
    if (status) NtClose( *image );
    return status;
}

/* the unix path of an open image; the caller frees it */
static char *get_image_unix_path( HANDLE image )
{
    WINE_FILE_UNIX_NAME_INFORMATION *info;
    ULONG size = 256;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    char *path = NULL;

    for (;;)
    {
        if (!(info = malloc( size ))) return NULL;
        status = NtQueryInformationFile( image, &io, info, size, WineFileUnixNameInformation );
        if (status != STATUS_BUFFER_OVERFLOW) break;
        size = offsetof( WINE_FILE_UNIX_NAME_INFORMATION, Name[info->Length] );
        free( info );
    }
    if (!status && (path = malloc( info->Length + 1 )))
    {
        memcpy( path, info->Name, info->Length );
        path[info->Length] = 0;
    }
    free( info );
    return path;
}

static NTSTATUS open_virtual_disk( FILE_OBJECT *file, const struct mountmgr_virtual_disk *input, ULONG insize )
{
    struct virtual_disk *disk;
    NTSTATUS status;
    HANDLE image;
    ULONG len;

    if (insize < sizeof(*input)) return STATUS_INVALID_PARAMETER;
    len = (insize - offsetof( struct mountmgr_virtual_disk, path )) / sizeof(WCHAR);
    if (!wmemchr( input->path, 0, len )) return STATUS_INVALID_PARAMETER;
    if (file->FsContext) return STATUS_INVALID_PARAMETER;

    if (!(disk = calloc( 1, sizeof(*disk) ))) return STATUS_NO_MEMORY;
    if (!RtlDosPathNameToNtPathName_U( input->path, &disk->path, NULL, NULL ))
    {
        free( disk );
        return STATUS_OBJECT_PATH_NOT_FOUND;
    }
    /* the image is not kept open: the close of a handle arrives here some time after CloseHandle()
     * has returned, and the application may delete the image right then */
    if ((status = open_image( &disk->path, &image, &disk->id )))
    {
        RtlFreeUnicodeString( &disk->path );
        free( disk );
        return status;
    }
    NtClose( image );
    disk->access = input->access;
    file->FsContext = disk;
    TRACE( "%s access %#lx -> %p\n", debugstr_w(input->path), disk->access, disk );
    return STATUS_SUCCESS;
}

static NTSTATUS attach_virtual_disk( struct virtual_disk *disk, const struct mountmgr_virtual_disk *input,
                                     ULONG insize )
{
    static LONG count;
    char loop[256], device[256], mount_point[1024];
    struct attach_image_params params = { 0, loop, device, mount_point, sizeof(loop) };
    struct detach_image_params detach_params = { loop };
    struct attachment *attachment;
    FILE_ID_INFORMATION id;
    char *image_path;
    BOOL no_letter;
    NTSTATUS status;
    HANDLE image;
    GUID guid;

    C_ASSERT( sizeof(mount_point) >= sizeof(loop) && sizeof(device) == sizeof(loop) );

    if (insize < sizeof(*input)) return STATUS_INVALID_PARAMETER;
    /* an ISO image cannot be opened for ATTACH_RW */
    if (!(disk->access & VIRTUAL_DISK_ACCESS_ATTACH_RO)) return STATUS_ACCESS_DENIED;
    if (!(input->flags & ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY)) return STATUS_ACCESS_DENIED;
    if (disk->attachment) return STATUS_SHARING_VIOLATION;

    if ((status = open_image( &disk->path, &image, &id ))) return status;
    params.image = image;
    if ((status = MOUNTMGR_CALL( attach_image, &params )))
    {
        NtClose( image );
        return status;
    }
    if (!(attachment = calloc( 1, offsetof( struct attachment, loop[strlen( loop ) + 1] ) )))
    {
        MOUNTMGR_CALL( detach_image, &detach_params );
        NtClose( image );
        return STATUS_NO_MEMORY;
    }

    /* names of its own for the volume, as the image may be attached more than once */
    memset( &guid, 0, sizeof(guid) );
    guid.Data1 = 0x6b736964;  /* "disk" */
    guid.Data2 = InterlockedIncrement( &count );
    guid.Data3 = NtGetTickCount();
    memcpy( guid.Data4, &id.FileId, sizeof(guid.Data4) );
    snprintf( attachment->udi, sizeof(attachment->udi), "virtual-disk-%04x%04x", guid.Data2, guid.Data3 );

    no_letter = (input->flags & (ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER | ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST)) != 0;
    if (input->flags & ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST) FIXME( "NO_LOCAL_HOST is taken as NO_DRIVE_LETTER\n" );

    image_path = get_image_unix_path( image );
    status = add_virtual_dvd( attachment->udi, device, mount_point, &guid, image, image_path, no_letter,
                              &attachment->devnum );
    free( image_path );
    if (status)
    {
        MOUNTMGR_CALL( detach_image, &detach_params );
        NtClose( image );
        free( attachment );
        return status;
    }
    strcpy( attachment->loop, loop );
    attachment->id = disk->id = id;
    attachment->image = image;
    attachment->owner = disk;
    attachment->permanent = (input->flags & ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME) != 0;
    list_add_tail( &attachments, &attachment->entry );
    disk->attachment = attachment;
    TRACE( "%p: %s on %s, device number %lu\n", disk, debugstr_a(loop), debugstr_a(mount_point),
           attachment->devnum.DeviceNumber );
    return STATUS_SUCCESS;
}

static NTSTATUS detach_virtual_disk( struct virtual_disk *disk )
{
    struct attachment *attachment = disk->attachment;

    if (!attachment)
    {
        if (!(disk->access & VIRTUAL_DISK_ACCESS_DETACH)) return STATUS_ACCESS_DENIED;
        if (!(attachment = find_attachment( &disk->id, TRUE ))) return STATUS_DEVICE_NOT_READY;
    }
    detach( attachment );
    return STATUS_SUCCESS;
}

static NTSTATUS query_virtual_disk( struct virtual_disk *disk, struct mountmgr_virtual_disk *output,
                                    ULONG outsize, ULONG_PTR *info )
{
    struct attachment *attachment = disk->attachment;

    if (outsize < sizeof(*output)) return STATUS_INVALID_PARAMETER;
    if (!(disk->access & VIRTUAL_DISK_ACCESS_GET_INFO)) return STATUS_ACCESS_DENIED;
    if (!attachment && !(attachment = find_attachment( &disk->id, FALSE ))) return STATUS_DEVICE_DOES_NOT_EXIST;

    memset( output, 0, sizeof(*output) );
    output->device_type = attachment->devnum.DeviceType;
    output->device_number = attachment->devnum.DeviceNumber;
    *info = sizeof(*output);
    return STATUS_SUCCESS;
}

static void WINAPI virtual_disk_ioctl_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    IRP *irp = context;
    IO_STACK_LOCATION *irpsp = IoGetCurrentIrpStackLocation( irp );
    ULONG insize = irpsp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outsize = irpsp->Parameters.DeviceIoControl.OutputBufferLength;
    FILE_OBJECT *file = irpsp->FileObject;
    struct virtual_disk *disk;
    NTSTATUS status;

    irp->IoStatus.Information = 0;

    EnterCriticalSection( &vdisk_section );
    disk = file->FsContext;
    if (irpsp->Parameters.DeviceIoControl.IoControlCode == IOCTL_MOUNTMGR_OPEN_VIRTUAL_DISK)
        status = open_virtual_disk( file, irp->AssociatedIrp.SystemBuffer, insize );
    else if (!disk)
        status = STATUS_INVALID_PARAMETER;  /* not a handle of a virtual disk */
    else switch (irpsp->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_MOUNTMGR_ATTACH_VIRTUAL_DISK:
        status = attach_virtual_disk( disk, irp->AssociatedIrp.SystemBuffer, insize );
        break;
    case IOCTL_MOUNTMGR_DETACH_VIRTUAL_DISK:
        status = detach_virtual_disk( disk );
        break;
    case IOCTL_MOUNTMGR_QUERY_VIRTUAL_DISK:
        status = query_virtual_disk( disk, irp->AssociatedIrp.SystemBuffer, outsize, &irp->IoStatus.Information );
        break;
    default:
        status = STATUS_NOT_SUPPORTED;
        break;
    }
    LeaveCriticalSection( &vdisk_section );

    irp->IoStatus.Status = status;
    IoCompleteRequest( irp, IO_NO_INCREMENT );
}

/* the virtual disk ioctls take as long as mounting does, they are completed from the thread pool */
NTSTATUS virtual_disk_ioctl( IRP *irp )
{
    IO_STACK_LOCATION *irpsp = IoGetCurrentIrpStackLocation( irp );

    if (!irpsp->FileObject) return STATUS_INVALID_PARAMETER;
    if (!TrySubmitThreadpoolCallback( virtual_disk_ioctl_callback, irp, NULL )) return STATUS_NO_MEMORY;
    return (irp->IoStatus.Status = STATUS_PENDING);
}

static void WINAPI virtual_disk_close_callback( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct virtual_disk *disk = context;
    struct attachment *attachment;

    TRACE( "%p\n", disk );

    EnterCriticalSection( &vdisk_section );
    if ((attachment = disk->attachment))
    {
        if (attachment->permanent) attachment->owner = NULL;
        else detach( attachment );
    }
    LeaveCriticalSection( &vdisk_section );

    RtlFreeUnicodeString( &disk->path );
    free( disk );
}

/* the last handle of a virtual disk is closed; the server sends this after its ioctls are completed */
void virtual_disk_close( FILE_OBJECT *file )
{
    struct virtual_disk *disk = file->FsContext;

    file->FsContext = NULL;
    if (!TrySubmitThreadpoolCallback( virtual_disk_close_callback, disk, NULL ))
        virtual_disk_close_callback( NULL, disk );
}
