/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_WRAP_ACPI_H
#define _LKPI_WRAP_ACPI_H
#include <lkpi/lkpi.h>

/* ACPICA's types, which Linux's acpi.h always has (r8152's MAC pass-through
 * reads a Dell dock's _AUXMAC); a module evaluates nothing: AE_NOT_FOUND. */
typedef u32 acpi_status;
typedef u32 acpi_object_type;
typedef u64 acpi_size;
typedef void* acpi_handle;
#define AE_OK 0
#define AE_NOT_FOUND 0x0005
#define ACPI_SUCCESS(s) ((s) == AE_OK)
#define ACPI_FAILURE(s) ((s) != AE_OK)
#define ACPI_ALLOCATE_BUFFER ((acpi_size)-1)
#define ACPI_TYPE_INTEGER 0x01
#define ACPI_TYPE_STRING 0x02
#define ACPI_TYPE_BUFFER 0x03
#define ACPI_TYPE_PACKAGE 0x04
struct acpi_buffer { acpi_size length; void* pointer; };
struct acpi_object_list { u32 count; union acpi_object* pointer; };
union acpi_object {
    acpi_object_type type;
    struct { acpi_object_type type; u64 value; } integer;
    struct { acpi_object_type type; u32 length; char* pointer; } string;
    struct { acpi_object_type type; u32 length; u8* pointer; } buffer;
    struct { acpi_object_type type; u32 count; union acpi_object* elements; } package;
};
static inline acpi_status acpi_evaluate_object(acpi_handle h, const char* path, struct acpi_object_list* args,
                                               struct acpi_buffer* out) {
    (void)h; (void)path; (void)args; (void)out;
    return AE_NOT_FOUND;
}
#endif
