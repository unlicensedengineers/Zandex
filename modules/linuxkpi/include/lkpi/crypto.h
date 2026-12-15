/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Scatterlists and the part of Linux's crypto API Wi-Fi uses, synchronous:
 * AEADs "ccm(aes)" and "gcm(aes)", the hash "cmac(aes)" and the cipher
 * "ctr(aes)", on lib/crypto/aes.c (src/crypto.c). A scatterlist entry is a
 * plain buffer: struct page* is the page's own address (lkpi/net.h).
 */
#ifndef _LKPI_CRYPTO_H
#define _LKPI_CRYPTO_H
#include <linux/crypto.h>

/* ---- scatterlists ---------------------------------------------------------- */
#define SG_CHAIN 0x01UL
#define SG_END 0x02UL
struct scatterlist {
    unsigned long page_link; /* SG_CHAIN / SG_END marks; a chain's next list above them */
    unsigned int offset;
    unsigned int length;
    dma_addr_t dma_address;
    unsigned int dma_length;
    void* lkpi_buf;
};
struct sg_table { struct scatterlist* sgl; unsigned int nents; unsigned int orig_nents; };
#define sg_is_chain(sg) ((sg)->page_link & SG_CHAIN)
#define sg_is_last(sg) ((sg)->page_link & SG_END)
#define sg_chain_ptr(sg) ((struct scatterlist*)((sg)->page_link & ~(SG_CHAIN | SG_END)))
#define sg_dma_address(sg) ((sg)->dma_address)
#define sg_dma_len(sg) ((sg)->dma_length)
static inline void sg_mark_end(struct scatterlist* sg) { sg->page_link |= SG_END; sg->page_link &= ~SG_CHAIN; }
static inline void sg_unmark_end(struct scatterlist* sg) { sg->page_link &= ~SG_END; }
static inline void sg_init_table(struct scatterlist* sgl, unsigned int nents) {
    memset(sgl, 0, sizeof(*sgl) * nents);
    sg_mark_end(&sgl[nents - 1]);
}
static inline void sg_set_buf(struct scatterlist* sg, const void* buf, unsigned int buflen) {
    sg->lkpi_buf = (void*)buf;
    sg->offset = 0;
    sg->length = buflen;
}
static inline void sg_set_page(struct scatterlist* sg, struct page* page, unsigned int len, unsigned int offset) {
    sg->lkpi_buf = page_address(page);
    sg->offset = offset;
    sg->length = len;
}
static inline struct page* sg_page(struct scatterlist* sg) { return (struct page*)sg->lkpi_buf; }
static inline void* sg_virt(struct scatterlist* sg) { return (char*)sg->lkpi_buf + sg->offset; }
static inline void sg_init_one(struct scatterlist* sg, const void* buf, unsigned int buflen) {
    sg_init_table(sg, 1);
    sg_set_buf(sg, buf, buflen);
}
static inline void sg_chain(struct scatterlist* prv, unsigned int prv_nents, struct scatterlist* sgl) {
    prv[prv_nents - 1].page_link = ((unsigned long)sgl | SG_CHAIN) & ~SG_END;
}
static inline struct scatterlist* sg_next(struct scatterlist* sg) {
    if (sg_is_last(sg)) return NULL;
    sg++;
    if (sg_is_chain(sg)) sg = sg_chain_ptr(sg);
    return sg;
}
#define for_each_sg(sglist, sg, nr, __i) for (__i = 0, sg = (sglist); __i < (nr); __i++, sg = sg_next(sg))
int sg_nents(struct scatterlist* sg);
size_t sg_copy_to_buffer(struct scatterlist* sgl, unsigned int nents, void* buf, size_t buflen);
size_t sg_copy_from_buffer(struct scatterlist* sgl, unsigned int nents, const void* buf, size_t buflen);
size_t sg_pcopy_to_buffer(struct scatterlist* sgl, unsigned int nents, void* buf, size_t buflen, long skip);
size_t sg_pcopy_from_buffer(struct scatterlist* sgl, unsigned int nents, const void* buf, size_t buflen, long skip);

/* ---- transforms ------------------------------------------------------------ */
struct crypto_tfm { u32 crt_flags; };
struct lkpi_cipher_ctx;
/* One transform type for all three kinds; kind says which. */
struct lkpi_crypto {
    struct crypto_tfm base;
    int kind;          /* LKPI_CCM, LKPI_GCM, LKPI_CMAC, LKPI_CTR, LKPI_SHA256 */
    unsigned int authsize;
    unsigned int keylen;
    u8 key[32];
    void* aes;         /* struct crypto_aes_ctx */
};
struct crypto_aead { struct lkpi_crypto c; };
struct crypto_shash { struct lkpi_crypto c; };
struct crypto_skcipher { struct lkpi_crypto c; };
struct crypto_cipher { struct lkpi_crypto c; };

typedef void (*crypto_completion_t)(void* req, int err);
struct crypto_async_request { u32 flags; crypto_completion_t complete; void* data; };

struct aead_request {
    struct crypto_async_request base;
    struct crypto_aead* tfm;
    unsigned int assoclen;
    unsigned int cryptlen;
    u8* iv;
    struct scatterlist* src;
    struct scatterlist* dst;
    void* __ctx[] CRYPTO_MINALIGN_ATTR;
};
struct skcipher_request {
    struct crypto_async_request base;
    struct crypto_skcipher* tfm;
    unsigned int cryptlen;
    u8* iv;
    struct scatterlist* src;
    struct scatterlist* dst;
    void* __ctx[] CRYPTO_MINALIGN_ATTR;
};
#define LKPI_SHA256 4      /* the one plain hash (r8152 checks its firmware with it) */
#define LKPI_SHASH_STATE 112
struct shash_desc {
    struct crypto_shash* tfm;
    void* __ctx[] CRYPTO_MINALIGN_ATTR;
};
#define HASH_MAX_DESCSIZE LKPI_SHASH_STATE
#define SHASH_DESC_ON_STACK(shash, ctx)                                              \
    char __##shash##_desc[sizeof(struct shash_desc) + LKPI_SHASH_STATE] __aligned(8); \
    struct shash_desc* shash = (struct shash_desc*)__##shash##_desc

struct crypto_aead* crypto_alloc_aead(const char* name, u32 type, u32 mask);
void crypto_free_aead(struct crypto_aead* tfm);
int crypto_aead_setkey(struct crypto_aead* tfm, const u8* key, unsigned int keylen);
int crypto_aead_setauthsize(struct crypto_aead* tfm, unsigned int authsize);
static inline unsigned int crypto_aead_authsize(struct crypto_aead* tfm) { return tfm->c.authsize; }
static inline unsigned int crypto_aead_reqsize(struct crypto_aead* tfm) { (void)tfm; return 0; }
static inline unsigned int crypto_aead_ivsize(struct crypto_aead* tfm) { return tfm->c.kind == 1 ? 12 : 16; }
static inline struct crypto_tfm* crypto_aead_tfm(struct crypto_aead* tfm) { return &tfm->c.base; }
static inline void aead_request_set_tfm(struct aead_request* req, struct crypto_aead* tfm) { req->tfm = tfm; }
static inline void aead_request_set_callback(struct aead_request* req, u32 flags, crypto_completion_t c, void* d) {
    req->base.flags = flags; req->base.complete = c; req->base.data = d; }
static inline void aead_request_set_crypt(struct aead_request* req, struct scatterlist* src, struct scatterlist* dst,
                                          unsigned int cryptlen, u8* iv) {
    req->src = src; req->dst = dst; req->cryptlen = cryptlen; req->iv = iv; }
static inline void aead_request_set_ad(struct aead_request* req, unsigned int assoclen) { req->assoclen = assoclen; }
static inline struct aead_request* aead_request_alloc(struct crypto_aead* tfm, gfp_t gfp) {
    struct aead_request* r = (struct aead_request*)kzalloc(sizeof(*r), gfp);
    if (r) r->tfm = tfm;
    return r;
}
static inline void aead_request_free(struct aead_request* req) { kfree(req); }
int crypto_aead_encrypt(struct aead_request* req);
int crypto_aead_decrypt(struct aead_request* req);

struct crypto_shash* crypto_alloc_shash(const char* name, u32 type, u32 mask);
void crypto_free_shash(struct crypto_shash* tfm);
int crypto_shash_setkey(struct crypto_shash* tfm, const u8* key, unsigned int keylen);
static inline unsigned int crypto_shash_digestsize(struct crypto_shash* tfm) { return tfm->c.kind == LKPI_SHA256 ? 32 : 16; }
static inline unsigned int crypto_shash_descsize(struct crypto_shash* tfm) { (void)tfm; return LKPI_SHASH_STATE; }
int crypto_shash_init(struct shash_desc* desc);
int crypto_shash_update(struct shash_desc* desc, const u8* data, unsigned int len);
int crypto_shash_final(struct shash_desc* desc, u8* out);
int crypto_shash_finup(struct shash_desc* desc, const u8* data, unsigned int len, u8* out);
int crypto_shash_digest(struct shash_desc* desc, const u8* data, unsigned int len, u8* out);
int crypto_shash_tfm_digest(struct crypto_shash* tfm, const u8* data, unsigned int len, u8* out);
static inline void shash_desc_zero(struct shash_desc* desc) { memset(desc, 0, sizeof(*desc) + LKPI_SHASH_STATE); }

struct crypto_skcipher* crypto_alloc_skcipher(const char* name, u32 type, u32 mask);
void crypto_free_skcipher(struct crypto_skcipher* tfm);
int crypto_skcipher_setkey(struct crypto_skcipher* tfm, const u8* key, unsigned int keylen);
static inline unsigned int crypto_skcipher_ivsize(struct crypto_skcipher* tfm) { (void)tfm; return 16; }
static inline struct skcipher_request* skcipher_request_alloc(struct crypto_skcipher* tfm, gfp_t gfp) {
    struct skcipher_request* r = (struct skcipher_request*)kzalloc(sizeof(*r), gfp);
    if (r) r->tfm = tfm;
    return r;
}
static inline void skcipher_request_free(struct skcipher_request* req) { kfree(req); }
static inline void skcipher_request_set_tfm(struct skcipher_request* req, struct crypto_skcipher* tfm) { req->tfm = tfm; }
static inline void skcipher_request_set_callback(struct skcipher_request* req, u32 flags, crypto_completion_t c, void* d) {
    req->base.flags = flags; req->base.complete = c; req->base.data = d; }
static inline void skcipher_request_set_crypt(struct skcipher_request* req, struct scatterlist* src,
                                              struct scatterlist* dst, unsigned int cryptlen, void* iv) {
    req->src = src; req->dst = dst; req->cryptlen = cryptlen; req->iv = (u8*)iv; }
#define SKCIPHER_REQUEST_ON_STACK(name, tfm)                                             \
    struct skcipher_request __##name##_req = { .tfm = (tfm) };                           \
    struct skcipher_request* name = &__##name##_req
static inline void skcipher_request_zero(struct skcipher_request* req) { memset(req, 0, sizeof(*req)); }
int crypto_skcipher_encrypt(struct skcipher_request* req);
int crypto_skcipher_decrypt(struct skcipher_request* req);

#define crypto_has_aead(name, type, mask) 1
#endif
