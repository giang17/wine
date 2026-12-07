/*
 * Copyright 2021 Piotr Caban for CodeWeavers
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

#include <malloc.h>
#include <stdarg.h>

#include "msvcrt.h"
#include "windef.h"
#include "winternl.h"
#include "wine/debug.h"
#include "details.h"

/* ETW event category GUIDs of the Concurrency Runtime, exported as data;
 * the values were read from the exports of concrt140.dll on Windows 10 22H2. */
const GUID AgentEventGuid = {0xb9b5b78c, 0x0713, 0x4898, {0xa2, 0x1a, 0xc6, 0x79, 0x49, 0xdc, 0xed, 0x07}};
const GUID ChoreEventGuid = {0x7e854ec7, 0xcdc4, 0x405a, {0xb5, 0xb2, 0xaa, 0xf7, 0xc9, 0xe7, 0xd4, 0x0c}};
const GUID ConcRTEventGuid = {0x72b14a7d, 0x704c, 0x423e, {0x92, 0xf8, 0x7e, 0x6d, 0x64, 0xbc, 0xb9, 0x2a}};
const GUID ConcRT_ProviderGuid = {0xf7b697a3, 0x4db5, 0x4d3b, {0xbe, 0x71, 0xc4, 0xd2, 0x84, 0xe6, 0x59, 0x2f}};
const GUID ContextEventGuid = {0x5727a00f, 0x50be, 0x4519, {0x82, 0x56, 0xf7, 0x69, 0x98, 0x71, 0xfe, 0xcb}};
const GUID LockEventGuid = {0x79a60dc6, 0x5fc8, 0x4952, {0xa4, 0x1c, 0x11, 0x63, 0xae, 0xec, 0x5e, 0xb8}};
const GUID PPLParallelForEventGuid = {0x31c8da6b, 0x6165, 0x4042, {0x8b, 0x92, 0x94, 0x9e, 0x31, 0x5f, 0x4d, 0x84}};
const GUID PPLParallelForeachEventGuid = {0x5cb7d785, 0x9d66, 0x465d, {0xba, 0xe1, 0x46, 0x11, 0x06, 0x1b, 0x54, 0x34}};
const GUID PPLParallelInvokeEventGuid = {0xd1b5b133, 0xec3d, 0x49f4, {0x98, 0xa3, 0x46, 0x4d, 0x1a, 0x9e, 0x46, 0x82}};
const GUID ResourceManagerEventGuid = {0x2718d25b, 0x5bf5, 0x4479, {0x8e, 0x88, 0xba, 0xbc, 0x64, 0xbd, 0xbf, 0xca}};
const GUID ScheduleGroupEventGuid = {0xe8a3bf1f, 0xa86b, 0x4390, {0x9c, 0x60, 0x53, 0x90, 0xb9, 0x69, 0xd2, 0x2c}};
const GUID SchedulerEventGuid = {0xe2091f8a, 0x1e0a, 0x4731, {0x84, 0xa2, 0x0d, 0xd5, 0x7c, 0x8a, 0x52, 0x61}};
const GUID VirtualProcessorEventGuid = {0x2f27805f, 0x1676, 0x4ecc, {0x96, 0xfa, 0x7e, 0xb0, 0x9d, 0x44, 0x30, 0x2f}};

WINE_DEFAULT_DEBUG_CHANNEL(concrt);

CREATE_TYPE_INFO_VTABLE
CREATE_EXCEPTION_OBJECT(exception)

static HMODULE msvcp140;

extern const vtable_ptr exception_vtable;

void (__cdecl *_Xmem)(void);
void (__cdecl *_Xout_of_range)(const char*);

void* __cdecl operator_new(size_t size)
{
    void *retval;
    int freed;

    do
    {
        retval = malloc(size);
        if (retval)
        {
            TRACE("(%Iu) returning %p\n", size, retval);
            return retval;
        }
        freed = _callnewh(size);
    } while (freed);

    TRACE("(%Iu) out of memory\n", size);
    _Xmem();
    return NULL;
}

void __cdecl operator_delete(void *mem)
{
    free(mem);
}

typedef exception runtime_error;
extern const vtable_ptr runtime_error_vtable;

DEFINE_THISCALL_WRAPPER(runtime_error_copy_ctor,8)
runtime_error * __thiscall runtime_error_copy_ctor(runtime_error *this, const runtime_error *rhs)
{
    return __exception_copy_ctor(this, rhs, &runtime_error_vtable);
}

typedef exception range_error;
extern const vtable_ptr range_error_vtable;

DEFINE_THISCALL_WRAPPER(range_error_copy_ctor,8)
range_error * __thiscall range_error_copy_ctor(range_error *this, const range_error *rhs)
{
    return __exception_copy_ctor(this, rhs, &range_error_vtable);
}

__ASM_BLOCK_BEGIN(vtables)
__ASM_VTABLE(runtime_error,
        VTABLE_ADD_FUNC(exception_vector_dtor)
        VTABLE_ADD_FUNC(exception_what));
__ASM_VTABLE(range_error,
        VTABLE_ADD_FUNC(exception_vector_dtor)
        VTABLE_ADD_FUNC(exception_what));
__ASM_BLOCK_END

DEFINE_CXX_TYPE( exception, exception_dtor )
DEFINE_RTTI_DATA(runtime_error, 0, ".?AVruntime_error@std@@", exception_rtti_base_descriptor)
DEFINE_CXX_TYPE(runtime_error, exception_dtor, exception_cxx_type_info)
DEFINE_RTTI_DATA(range_error, 0, ".?AVrange_error@std@@", runtime_error_rtti_base_descriptor,
        exception_rtti_base_descriptor)
DEFINE_CXX_TYPE(range_error, exception_dtor, runtime_error_cxx_type_info, exception_cxx_type_info)

void DECLSPEC_NORETURN throw_range_error(const char *str)
{
    range_error e;
    __exception_ctor(&e, str, &range_error_vtable);
    _CxxThrowException(&e, &range_error_exception_type);
}

void DECLSPEC_NORETURN throw_exception(const char* msg)
{
    exception e;
    __exception_ctor(&e, msg, &exception_vtable);
    _CxxThrowException(&e, &exception_exception_type);
}

static BOOL init_cxx_funcs(void)
{
    msvcp140 = LoadLibraryA("msvcp140.dll");
    if (!msvcp140)
    {
        FIXME("Failed to load msvcp140.dll\n");
        return FALSE;
    }

    _Xmem = (void*)GetProcAddress(msvcp140, "?_Xbad_alloc@std@@YAXXZ");
    _Xout_of_range = (void*)GetProcAddress(msvcp140, sizeof(void*) > sizeof(int) ?
            "?_Xout_of_range@std@@YAXPEBD@Z" : "?_Xout_of_range@std@@YAXPBD@Z");
    if (!_Xmem || !_Xout_of_range)
    {
        FreeLibrary(msvcp140);
        return FALSE;
    }

    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
   switch (reason)
   {
   case DLL_PROCESS_ATTACH:
       if (!init_cxx_funcs()) return FALSE;
       INIT_RTTI(exception, inst);
       INIT_RTTI(range_error, inst);
       INIT_RTTI(runtime_error, inst);
       INIT_RTTI(type_info, inst);

       INIT_CXX_TYPE(exception, inst);
       INIT_CXX_TYPE(runtime_error, inst);
       INIT_CXX_TYPE(range_error, inst);
       msvcrt_init_concurrency(inst);
       init_concurrency_details(inst);
       break;
   case DLL_PROCESS_DETACH:
       if (reserved) break;
       FreeLibrary(msvcp140);
       break;
   }
   return TRUE;
}
