/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LKPI_VERIFICATION_H
#define _LKPI_VERIFICATION_H
#include <lkpi/lkpi.h>
#define VERIFY_USE_SECONDARY_KEYRING ((struct key*)1UL)
#define VERIFY_USE_PLATFORM_KEYRING ((struct key*)2UL)
struct key;
enum key_being_used_for { VERIFYING_MODULE_SIGNATURE, VERIFYING_FIRMWARE_SIGNATURE, VERIFYING_KEXEC_PE_SIGNATURE,
                          VERIFYING_KEY_SIGNATURE, VERIFYING_KEY_SELF_SIGNATURE, VERIFYING_UNSPECIFIED_SIGNATURE,
                          NR__KEY_BEING_USED_FOR };
static inline int verify_pkcs7_signature(const void* data, size_t len, const void* raw_pkcs7, size_t pkcs7_len,
                                         struct key* trusted_keys, enum key_being_used_for usage,
                                         int (*view_content)(void* ctx, const void* data, size_t len, size_t asn1hdrlen),
                                         void* ctx) {
    return -ENOKEY;
}
#endif
