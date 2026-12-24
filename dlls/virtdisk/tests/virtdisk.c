/*
 * Copyright 2018 Gijs Vermeulen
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
#include "windef.h"
#include "initguid.h"
#include "virtdisk.h"
#include "wine/test.h"

static DWORD (WINAPI *pGetStorageDependencyInformation)(HANDLE,GET_STORAGE_DEPENDENCY_FLAG,ULONG,STORAGE_DEPENDENCY_INFO*,ULONG*);
static DWORD (WINAPI *pAttachVirtualDisk)(HANDLE handle, PSECURITY_DESCRIPTOR sd, ATTACH_VIRTUAL_DISK_FLAG flags, ULONG specific_flags,
                                          ATTACH_VIRTUAL_DISK_PARAMETERS *param, OVERLAPPED *overlapped);
static DWORD (WINAPI *pDetachVirtualDisk)(HANDLE handle, DETACH_VIRTUAL_DISK_FLAG flags, ULONG specific_flags);
static DWORD (WINAPI *pGetVirtualDiskPhysicalPath)(HANDLE handle, ULONG *size, WCHAR *path);
static DWORD (WINAPI *pOpenVirtualDisk)(PVIRTUAL_STORAGE_TYPE,PCWSTR,VIRTUAL_DISK_ACCESS_MASK,OPEN_VIRTUAL_DISK_FLAG,POPEN_VIRTUAL_DISK_PARAMETERS,PHANDLE);

static void test_GetStorageDependencyInformation(void)
{
    DWORD ret;
    HANDLE handle;
    STORAGE_DEPENDENCY_INFO *info;
    ULONG size;

    handle = CreateFileA("C:", 0, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
    ok(handle != INVALID_HANDLE_VALUE, "Expected a handle\n");

    size = sizeof(STORAGE_DEPENDENCY_INFO);
    info = malloc(size);

    ret = pGetStorageDependencyInformation(handle, GET_STORAGE_DEPENDENCY_FLAG_DISK_HANDLE, 0, info, 0);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);

    ret = pGetStorageDependencyInformation(handle, GET_STORAGE_DEPENDENCY_FLAG_DISK_HANDLE, size, NULL, 0);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);

    free(info);
    CloseHandle(handle);
}

static void test_OpenVirtualDisk(void)
{
    DWORD ret;
    HANDLE handle;
    VIRTUAL_STORAGE_TYPE stgtype;
    OPEN_VIRTUAL_DISK_PARAMETERS param;
    static const WCHAR vdisk[] = L"test.vhd";

    ret = pOpenVirtualDisk(NULL, NULL, VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, NULL, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);

    stgtype.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    stgtype.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;
    ret = pOpenVirtualDisk(&stgtype, NULL, VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, NULL, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);

    param.Version = OPEN_VIRTUAL_DISK_VERSION_3;
    ret = pOpenVirtualDisk(&stgtype, vdisk, VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, &param, &handle);
    ok((ret == ERROR_INVALID_PARAMETER) || (ret == ERROR_FILE_NOT_FOUND), "Expected ERROR_INVALID_PARAMETER or ERROR_FILE_NOT_FOUND (>= Win 10), got %ld\n", ret);

    param.Version = OPEN_VIRTUAL_DISK_VERSION_2;
    ret = pOpenVirtualDisk(&stgtype, vdisk, VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, &param, &handle);
    ok((ret == ERROR_INVALID_PARAMETER) || (ret == ERROR_FILE_NOT_FOUND), "Expected ERROR_INVALID_PARAMETER or ERROR_FILE_NOT_FOUND (>= Win 8), got %ld\n", ret);

    param.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    ret = pOpenVirtualDisk(&stgtype, vdisk, 0xffffff, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);

    ret = pOpenVirtualDisk(&stgtype, vdisk, VIRTUAL_DISK_ACCESS_NONE, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_FILE_NOT_FOUND, "Expected ERROR_FILE_NOT_FOUND, got %ld\n", ret);
}

/* the values are those of Windows 10 22H2 */
static void test_iso_image(void)
{
    static const ULONG read_access = VIRTUAL_DISK_ACCESS_ATTACH_RO | VIRTUAL_DISK_ACCESS_DETACH | VIRTUAL_DISK_ACCESS_GET_INFO;
    WCHAR temp_path[MAX_PATH], name[MAX_PATH], path[MAX_PATH];
    OPEN_VIRTUAL_DISK_PARAMETERS param = { OPEN_VIRTUAL_DISK_VERSION_1 };
    ATTACH_VIRTUAL_DISK_PARAMETERS attach_param = { ATTACH_VIRTUAL_DISK_VERSION_1 };
    VIRTUAL_STORAGE_TYPE stgtype;
    char buffer[4096];
    HANDLE handle, file;
    ULONG size;
    DWORD ret, written;
    int i;

    stgtype.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    stgtype.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;

    GetTempPathW(ARRAY_SIZE(temp_path), temp_path);
    GetTempFileNameW(temp_path, L"vdk", 0, name);
    DeleteFileW(name);

    handle = (HANDLE)0xdeadbeef;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_FILE_NOT_FOUND, "Expected ERROR_FILE_NOT_FOUND, got %ld\n", ret);
    ok(handle == (HANDLE)0xdeadbeef, "handle was set to %p\n", handle);

    /* a directory, without the backslash at its end */
    lstrcpyW(path, temp_path);
    if (path[0] && path[lstrlenW(path) - 1] == '\\') path[lstrlenW(path) - 1] = 0;
    ret = pOpenVirtualDisk(&stgtype, path, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_ACCESS_DENIED, "Expected ERROR_ACCESS_DENIED for a directory, got %ld\n", ret);

    /* a file without a file system is refused when it is opened */
    file = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "failed to create %s\n", wine_dbgstr_w(name));
    memset(buffer, 0x5a, sizeof(buffer));
    for (i = 0; i < 64; i++) WriteFile(file, buffer, sizeof(buffer), &written, NULL);
    CloseHandle(file);

    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_FILE_CORRUPT, "Expected ERROR_FILE_CORRUPT, got %ld\n", ret);
    ok(handle == (HANDLE)0xdeadbeef, "handle was set to %p\n", handle);

    /* an ISO image cannot be opened for writing, and there are no flags for it */
    ret = pOpenVirtualDisk(&stgtype, name, VIRTUAL_DISK_ACCESS_ATTACH_RW, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
    ret = pOpenVirtualDisk(&stgtype, name, VIRTUAL_DISK_ACCESS_ALL, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NO_PARENTS, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
    param.Version = OPEN_VIRTUAL_DISK_VERSION_UNSCPECIFIED;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
    param.Version = OPEN_VIRTUAL_DISK_VERSION_2;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
    param.Version = OPEN_VIRTUAL_DISK_VERSION_1;

    /* without a type the provider follows from the name, .tmp has none */
    stgtype.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_VIRTDISK_PROVIDER_NOT_FOUND, "Expected ERROR_VIRTDISK_PROVIDER_NOT_FOUND, got %#lx\n", ret);
    stgtype.DeviceId = 7;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_VIRTDISK_PROVIDER_NOT_FOUND, "Expected ERROR_VIRTDISK_PROVIDER_NOT_FOUND, got %#lx\n", ret);
    stgtype.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_VHD;
    ret = pOpenVirtualDisk(&stgtype, name, read_access, OPEN_VIRTUAL_DISK_FLAG_NONE, &param, &handle);
    ok(ret == ERROR_FILE_CORRUPT, "Expected ERROR_FILE_CORRUPT, got %ld\n", ret);

    /* handles that are not virtual disks */
    if (pAttachVirtualDisk && pDetachVirtualDisk && pGetVirtualDiskPhysicalPath)
    {
        ret = pAttachVirtualDisk(NULL, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, &attach_param, NULL);
        ok(ret == ERROR_INVALID_HANDLE, "Expected ERROR_INVALID_HANDLE, got %ld\n", ret);
        ret = pDetachVirtualDisk(NULL, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok(ret == ERROR_INVALID_HANDLE, "Expected ERROR_INVALID_HANDLE, got %ld\n", ret);
        size = sizeof(path);
        ret = pGetVirtualDiskPhysicalPath(NULL, &size, path);
        ok(ret == ERROR_INVALID_HANDLE, "Expected ERROR_INVALID_HANDLE, got %ld\n", ret);

        file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(file != INVALID_HANDLE_VALUE, "failed to open %s\n", wine_dbgstr_w(name));
        ret = pAttachVirtualDisk(file, NULL, ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY, 0, &attach_param, NULL);
        ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
        ret = pDetachVirtualDisk(file, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
        size = sizeof(path);
        ret = pGetVirtualDiskPhysicalPath(file, &size, path);
        ok(ret == ERROR_INVALID_PARAMETER, "Expected ERROR_INVALID_PARAMETER, got %ld\n", ret);
        CloseHandle(file);
    }
    else win_skip("AttachVirtualDisk is not available\n");

    DeleteFileW(name);
}

START_TEST(virtdisk)
{
    HMODULE module = LoadLibraryA("virtdisk.dll");
    if(!module)
    {
        win_skip("virtdisk.dll not installed\n");
        return;
    }

    pGetStorageDependencyInformation = (void *)GetProcAddress( module, "GetStorageDependencyInformation" );
    pOpenVirtualDisk = (void *)GetProcAddress( module, "OpenVirtualDisk" );
    pAttachVirtualDisk = (void *)GetProcAddress( module, "AttachVirtualDisk" );
    pDetachVirtualDisk = (void *)GetProcAddress( module, "DetachVirtualDisk" );
    pGetVirtualDiskPhysicalPath = (void *)GetProcAddress( module, "GetVirtualDiskPhysicalPath" );

    if (pGetStorageDependencyInformation)
        test_GetStorageDependencyInformation();
    else
        win_skip("GetStorageDependencyInformation is not available\n");

    if (pOpenVirtualDisk)
    {
        test_OpenVirtualDisk();
        test_iso_image();
    }
    else
        win_skip("OpenVirtualDisk is not available\n");
}
