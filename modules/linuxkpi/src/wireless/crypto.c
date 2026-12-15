// SPDX-License-Identifier: GPL-2.0
/*
 * The crypto transforms Wi-Fi needs (lkpi/crypto.h), synchronous and on
 * lib/crypto/aes.c: CCM (RFC 3610, as Linux's ccm(aes): iv[0] = L - 1, the
 * nonce after it), GCM (NIST SP 800-38D, 12-byte IV), CMAC (RFC 4493) and
 * CTR. Scatterlists are flattened into a buffer, worked on and copied back:
 * 802.11 frames are small.
 */
#include <lkpi/lkpi.h>
#include <crypto/aes.h>
#include <crypto/utils.h>

enum { LKPI_CCM = 0, LKPI_GCM = 1, LKPI_CMAC = 2, LKPI_CTR = 3 };   /* LKPI_SHA256 4: crypto.h */

/* crypto/memneq.c: compares without stopping at the first difference. */
noinline unsigned long __crypto_memneq(const void* a, const void* b, size_t size) {
    const u8 *x = (const u8*)a, *y = (const u8*)b;
    unsigned long d = 0;
    for (size_t i = 0; i < size; i++) d |= x[i] ^ y[i];
    return d;
}

/* ---- scatterlists ------------------------------------------------------------------ */
int sg_nents(struct scatterlist* sg) {
    int n = 0;
    for (; sg; sg = sg_next(sg)) n++;
    return n;
}

static size_t sg_copy(struct scatterlist* sgl, unsigned int nents, void* buf, size_t buflen, long skip, bool to_buffer) {
    size_t done = 0;
    struct scatterlist* sg = sgl;
    for (unsigned int i = 0; sg && i < nents && done < buflen; i++, sg = sg_next(sg)) {
        size_t len = sg->length;
        u8* p = (u8*)sg_virt(sg);
        if (skip >= (long)len) { skip -= len; continue; }
        p += skip;
        len -= skip;
        skip = 0;
        if (len > buflen - done) len = buflen - done;
        if (to_buffer) memcpy((u8*)buf + done, p, len);
        else memcpy(p, (const u8*)buf + done, len);
        done += len;
    }
    return done;
}

size_t sg_copy_to_buffer(struct scatterlist* sgl, unsigned int nents, void* buf, size_t buflen) {
    return sg_copy(sgl, nents, buf, buflen, 0, true);
}
size_t sg_copy_from_buffer(struct scatterlist* sgl, unsigned int nents, const void* buf, size_t buflen) {
    return sg_copy(sgl, nents, (void*)buf, buflen, 0, false);
}
size_t sg_pcopy_to_buffer(struct scatterlist* sgl, unsigned int nents, void* buf, size_t buflen, long skip) {
    return sg_copy(sgl, nents, buf, buflen, skip, true);
}
size_t sg_pcopy_from_buffer(struct scatterlist* sgl, unsigned int nents, const void* buf, size_t buflen, long skip) {
    return sg_copy(sgl, nents, (void*)buf, buflen, skip, false);
}

/* ---- transforms --------------------------------------------------------------------- */
static struct lkpi_crypto* crypto_new(const char* name, size_t size) {
    int kind;
    if (!strcmp(name, "ccm(aes)")) kind = LKPI_CCM;
    else if (!strcmp(name, "gcm(aes)")) kind = LKPI_GCM;
    else if (!strcmp(name, "cmac(aes)")) kind = LKPI_CMAC;
    else if (!strcmp(name, "ctr(aes)")) kind = LKPI_CTR;
    else if (!strcmp(name, "sha256")) kind = LKPI_SHA256;
    else {
        printk(KERN_WARNING "crypto: no transform %s\n", name);
        return (struct lkpi_crypto*)ERR_PTR(-ENOENT);
    }
    struct lkpi_crypto* c = (struct lkpi_crypto*)kzalloc(size, GFP_KERNEL);
    if (!c) return (struct lkpi_crypto*)ERR_PTR(-ENOMEM);
    c->aes = kzalloc(sizeof(struct crypto_aes_ctx), GFP_KERNEL);
    if (!c->aes) { kfree(c); return (struct lkpi_crypto*)ERR_PTR(-ENOMEM); }
    c->kind = kind;
    c->authsize = 16;
    return c;
}

static void crypto_free(struct lkpi_crypto* c) {
    if (IS_ERR_OR_NULL(c)) return;
    memzero_explicit(c->aes, sizeof(struct crypto_aes_ctx));
    kfree(c->aes);
    memzero_explicit(c, sizeof(*c));
    kfree(c);
}

static int crypto_setkey(struct lkpi_crypto* c, const u8* key, unsigned int keylen) {
    if (keylen > sizeof(c->key)) return -EINVAL;
    int r = aes_expandkey((struct crypto_aes_ctx*)c->aes, key, keylen);
    if (r) return r;
    memcpy(c->key, key, keylen);
    c->keylen = keylen;
    return 0;
}

static inline void aes_block(struct lkpi_crypto* c, u8* out, const u8* in) {
    aes_encrypt((const struct crypto_aes_ctx*)c->aes, out, in);
}

/* ---- CCM ----------------------------------------------------------------------------- */
/* CBC-MAC over B0, the associated data (with its length) and the message. */
static void ccm_mac(struct lkpi_crypto* c, const u8* iv, const u8* ad, unsigned int adlen, const u8* msg,
                    unsigned int msglen, unsigned int m, u8* mac) {
    const unsigned int l = iv[0] + 1;
    u8 b[16], x[16];
    memcpy(b, iv, 16);
    b[0] = (u8)((adlen ? 0x40 : 0) | (((m - 2) / 2) << 3) | (l - 1));
    unsigned int len = msglen;
    for (unsigned int i = 0; i < l; i++, len >>= 8) b[15 - i] = (u8)len;
    aes_block(c, x, b);
    if (adlen) {
        u8 blk[16] = { 0 };
        unsigned int pos = 2, used = 0;
        blk[0] = (u8)(adlen >> 8);
        blk[1] = (u8)adlen;
        while (used < adlen) {
            unsigned int n = min(16 - pos, adlen - used);
            memcpy(blk + pos, ad + used, n);
            used += n;
            pos += n;
            if (pos == 16 || used == adlen) {
                for (int i = 0; i < 16; i++) x[i] ^= blk[i];
                aes_block(c, x, x);
                memset(blk, 0, 16);
                pos = 0;
            }
        }
    }
    for (unsigned int off = 0; off < msglen; off += 16) {
        unsigned int n = min(16u, msglen - off);
        for (unsigned int i = 0; i < n; i++) x[i] ^= msg[off + i];
        aes_block(c, x, x);
    }
    memcpy(mac, x, m);
}

/* CTR with A_i = flags (L - 1), nonce, counter i. */
static void ccm_ctr(struct lkpi_crypto* c, const u8* iv, unsigned int counter, u8* data, unsigned int len) {
    const unsigned int l = iv[0] + 1;
    u8 a[16], s[16];
    memcpy(a, iv, 16);
    for (unsigned int off = 0; off < len; off += 16, counter++) {
        unsigned int v = counter;
        for (unsigned int i = 0; i < l; i++, v >>= 8) a[15 - i] = (u8)v;
        aes_block(c, s, a);
        unsigned int n = min(16u, len - off);
        for (unsigned int i = 0; i < n; i++) data[off + i] ^= s[i];
    }
}

/* ---- GCM ----------------------------------------------------------------------------- */
static void gf_mult(const u8* x, const u8* y, u8* z) {
    u8 v[16];
    memset(z, 0, 16);
    memcpy(v, y, 16);
    for (int i = 0; i < 128; i++) {
        if (x[i / 8] & (0x80 >> (i % 8)))
            for (int j = 0; j < 16; j++) z[j] ^= v[j];
        bool lsb = v[15] & 1;
        for (int j = 15; j > 0; j--) v[j] = (u8)((v[j] >> 1) | (v[j - 1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
}

static void ghash(const u8* h, const u8* data, unsigned int len, u8* y) {
    u8 t[16];
    for (unsigned int off = 0; off < len; off += 16) {
        unsigned int n = min(16u, len - off);
        for (unsigned int i = 0; i < n; i++) y[i] ^= data[off + i];
        gf_mult(y, h, t);
        memcpy(y, t, 16);
    }
}

static void gcm_ctr(struct lkpi_crypto* c, const u8* j0, u8* data, unsigned int len) {
    u8 cb[16], s[16];
    memcpy(cb, j0, 16);
    for (unsigned int off = 0; off < len; off += 16) {
        u32 ctr = get_unaligned_be32(cb + 12) + 1;
        put_unaligned_be32(ctr, cb + 12);
        aes_block(c, s, cb);
        unsigned int n = min(16u, len - off);
        for (unsigned int i = 0; i < n; i++) data[off + i] ^= s[i];
    }
}

static void gcm_tag(struct lkpi_crypto* c, const u8* j0, const u8* ad, unsigned int adlen, const u8* ct,
                    unsigned int ctlen, u8* tag) {
    u8 h[16] = { 0 }, y[16] = { 0 }, lens[16], s[16];
    aes_block(c, h, h);
    ghash(h, ad, adlen, y);
    ghash(h, ct, ctlen, y);
    put_unaligned_be64((u64)adlen * 8, lens);
    put_unaligned_be64((u64)ctlen * 8, lens + 8);
    ghash(h, lens, 16, y);
    aes_block(c, s, j0);
    for (int i = 0; i < 16; i++) tag[i] = s[i] ^ y[i];
}

/* ---- AEAD ---------------------------------------------------------------------------- */
struct crypto_aead* crypto_alloc_aead(const char* name, u32 type, u32 mask) {
    (void)type; (void)mask;
    struct lkpi_crypto* c = crypto_new(name, sizeof(struct crypto_aead));
    if (IS_ERR(c)) return (struct crypto_aead*)c;
    if (c->kind != LKPI_CCM && c->kind != LKPI_GCM) { crypto_free(c); return (struct crypto_aead*)ERR_PTR(-ENOENT); }
    return (struct crypto_aead*)c;
}
void crypto_free_aead(struct crypto_aead* tfm) { crypto_free(&tfm->c); }
int crypto_aead_setkey(struct crypto_aead* tfm, const u8* key, unsigned int keylen) { return crypto_setkey(&tfm->c, key, keylen); }
int crypto_aead_setauthsize(struct crypto_aead* tfm, unsigned int authsize) {
    if (authsize < 4 || authsize > 16 || (tfm->c.kind == LKPI_CCM && (authsize & 1))) return -EINVAL;
    tfm->c.authsize = authsize;
    return 0;
}

static int aead_run(struct aead_request* req, bool encrypt) {
    struct lkpi_crypto* c = &req->tfm->c;
    const unsigned int m = c->authsize;
    if (!encrypt && req->cryptlen < m) return -EINVAL;
    const unsigned int msglen = encrypt ? req->cryptlen : req->cryptlen - m;
    const unsigned int total = req->assoclen + req->cryptlen + (encrypt ? m : 0);
    u8* buf = (u8*)kmalloc(total ? total : 1, GFP_ATOMIC);
    if (!buf) return -ENOMEM;
    sg_copy_to_buffer(req->src, sg_nents(req->src), buf, req->assoclen + req->cryptlen);
    u8* ad = buf;
    u8* msg = buf + req->assoclen;
    u8 tag[16];
    int ret = 0;
    if (c->kind == LKPI_CCM) {
        if (req->iv[0] < 1 || req->iv[0] > 7) { kfree(buf); return -EINVAL; }
        if (encrypt) {
            ccm_mac(c, req->iv, ad, req->assoclen, msg, msglen, m, tag);
            ccm_ctr(c, req->iv, 0, tag, m);
            ccm_ctr(c, req->iv, 1, msg, msglen);
            memcpy(msg + msglen, tag, m);
        } else {
            u8 got[16];
            memcpy(got, msg + msglen, m);
            ccm_ctr(c, req->iv, 0, got, m);
            ccm_ctr(c, req->iv, 1, msg, msglen);
            ccm_mac(c, req->iv, ad, req->assoclen, msg, msglen, m, tag);
            if (crypto_memneq(tag, got, m)) ret = -EBADMSG;
        }
    } else {
        u8 j0[16];
        memcpy(j0, req->iv, 12);
        put_unaligned_be32(1, j0 + 12);
        if (encrypt) {
            gcm_ctr(c, j0, msg, msglen);
            gcm_tag(c, j0, ad, req->assoclen, msg, msglen, tag);
            memcpy(msg + msglen, tag, m);
        } else {
            gcm_tag(c, j0, ad, req->assoclen, msg, msglen, tag);
            if (crypto_memneq(tag, msg + msglen, m)) ret = -EBADMSG;
            else gcm_ctr(c, j0, msg, msglen);
        }
    }
    if (!ret) sg_copy_from_buffer(req->dst, sg_nents(req->dst), buf, req->assoclen + msglen + (encrypt ? m : 0));
    memzero_explicit(buf, total);
    kfree(buf);
    return ret;
}

int crypto_aead_encrypt(struct aead_request* req) { return aead_run(req, true); }
int crypto_aead_decrypt(struct aead_request* req) { return aead_run(req, false); }

/* ---- CMAC ---------------------------------------------------------------------------- */
struct cmac_state { u8 x[16]; u8 buf[16]; unsigned int len; };

/* ---- SHA-256 (FIPS 180-4) ------------------------------------------------------------ */
struct sha256_st { u32 h[8]; u64 count; u8 buf[64]; };
static const u32 sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
static inline u32 sha_ror(u32 x, int n) { return (x >> n) | (x << (32 - n)); }
static void sha256_block(struct sha256_st* s, const u8* p) {
    u32 w[64];
    for (int i = 0; i < 16; i++) w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        u32 s0 = sha_ror(w[i - 15], 7) ^ sha_ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = sha_ror(w[i - 2], 17) ^ sha_ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    u32 a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        u32 t1 = h + (sha_ror(e, 6) ^ sha_ror(e, 11) ^ sha_ror(e, 25)) + ((e & f) ^ (~e & g)) + sha256_k[i] + w[i];
        u32 t2 = (sha_ror(a, 2) ^ sha_ror(a, 13) ^ sha_ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha256_start(struct sha256_st* s) {
    static const u32 iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                               0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, iv, sizeof(iv));
    s->count = 0;
}
static void sha256_feed(struct sha256_st* s, const u8* data, unsigned int len) {
    while (len) {
        unsigned int at = (unsigned int)(s->count & 63), n = min(64 - at, len);
        memcpy(s->buf + at, data, n);
        s->count += n; data += n; len -= n;
        if (((at + n) & 63) == 0) sha256_block(s, s->buf);
    }
}
static void sha256_end(struct sha256_st* s, u8* out) {
    u64 bits = s->count * 8;
    static const u8 pad = 0x80;
    static const u8 zero[64];
    sha256_feed(s, &pad, 1);
    sha256_feed(s, zero, (unsigned int)((120 - (s->count & 63)) & 63));
    u8 len[8];
    for (int i = 0; i < 8; i++) len[i] = (u8)(bits >> (56 - 8 * i));
    sha256_feed(s, len, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (u8)(s->h[i] >> 24); out[4 * i + 1] = (u8)(s->h[i] >> 16);
        out[4 * i + 2] = (u8)(s->h[i] >> 8); out[4 * i + 3] = (u8)s->h[i];
    }
    memzero_explicit(s, sizeof(*s));
}

struct crypto_shash* crypto_alloc_shash(const char* name, u32 type, u32 mask) {
    (void)type; (void)mask;
    struct lkpi_crypto* c = crypto_new(name, sizeof(struct crypto_shash));
    if (IS_ERR(c)) return (struct crypto_shash*)c;
    if (c->kind != LKPI_CMAC && c->kind != LKPI_SHA256) { crypto_free(c); return (struct crypto_shash*)ERR_PTR(-ENOENT); }
    return (struct crypto_shash*)c;
}
void crypto_free_shash(struct crypto_shash* tfm) { crypto_free(&tfm->c); }
int crypto_shash_setkey(struct crypto_shash* tfm, const u8* key, unsigned int keylen) { return crypto_setkey(&tfm->c, key, keylen); }

int crypto_shash_init(struct shash_desc* desc) {
    BUILD_BUG_ON(sizeof(struct cmac_state) > LKPI_SHASH_STATE);
    BUILD_BUG_ON(sizeof(struct sha256_st) > LKPI_SHASH_STATE);
    if (desc->tfm->c.kind == LKPI_SHA256) {
        sha256_start((struct sha256_st*)desc->__ctx);
        return 0;
    }
    memset(desc->__ctx, 0, sizeof(struct cmac_state));
    return 0;
}

int crypto_shash_update(struct shash_desc* desc, const u8* data, unsigned int len) {
    struct cmac_state* st = (struct cmac_state*)desc->__ctx;
    struct lkpi_crypto* c = &desc->tfm->c;
    if (c->kind == LKPI_SHA256) {
        sha256_feed((struct sha256_st*)desc->__ctx, data, len);
        return 0;
    }
    while (len) {
        /* The last block is kept back for final, which pads or tweaks it. */
        if (st->len == 16) {
            for (int i = 0; i < 16; i++) st->x[i] ^= st->buf[i];
            aes_block(c, st->x, st->x);
            st->len = 0;
        }
        unsigned int n = min(16 - st->len, len);
        memcpy(st->buf + st->len, data, n);
        st->len += n;
        data += n;
        len -= n;
    }
    return 0;
}

static void cmac_double(u8* k) {
    u8 carry = k[0] & 0x80;
    for (int i = 0; i < 15; i++) k[i] = (u8)((k[i] << 1) | (k[i + 1] >> 7));
    k[15] = (u8)(k[15] << 1);
    if (carry) k[15] ^= 0x87;
}

int crypto_shash_final(struct shash_desc* desc, u8* out) {
    struct cmac_state* st = (struct cmac_state*)desc->__ctx;
    struct lkpi_crypto* c = &desc->tfm->c;
    if (c->kind == LKPI_SHA256) {
        sha256_end((struct sha256_st*)desc->__ctx, out);
        return 0;
    }
    u8 k[16] = { 0 };
    aes_block(c, k, k);
    cmac_double(k);
    if (st->len < 16) {
        cmac_double(k);
        st->buf[st->len] = 0x80;
        memset(st->buf + st->len + 1, 0, 15 - st->len);
    }
    for (int i = 0; i < 16; i++) st->x[i] ^= st->buf[i] ^ k[i];
    aes_block(c, out, st->x);
    memzero_explicit(st, sizeof(*st));
    return 0;
}

int crypto_shash_finup(struct shash_desc* desc, const u8* data, unsigned int len, u8* out) {
    crypto_shash_update(desc, data, len);
    return crypto_shash_final(desc, out);
}

int crypto_shash_digest(struct shash_desc* desc, const u8* data, unsigned int len, u8* out) {
    crypto_shash_init(desc);
    return crypto_shash_finup(desc, data, len, out);
}

int crypto_shash_tfm_digest(struct crypto_shash* tfm, const u8* data, unsigned int len, u8* out) {
    SHASH_DESC_ON_STACK(desc, tfm);
    desc->tfm = tfm;
    return crypto_shash_digest(desc, data, len, out);
}

/* ---- CTR ----------------------------------------------------------------------------- */
struct crypto_skcipher* crypto_alloc_skcipher(const char* name, u32 type, u32 mask) {
    (void)type; (void)mask;
    struct lkpi_crypto* c = crypto_new(name, sizeof(struct crypto_skcipher));
    if (IS_ERR(c)) return (struct crypto_skcipher*)c;
    if (c->kind != LKPI_CTR) { crypto_free(c); return (struct crypto_skcipher*)ERR_PTR(-ENOENT); }
    return (struct crypto_skcipher*)c;
}
void crypto_free_skcipher(struct crypto_skcipher* tfm) { crypto_free(&tfm->c); }
int crypto_skcipher_setkey(struct crypto_skcipher* tfm, const u8* key, unsigned int keylen) { return crypto_setkey(&tfm->c, key, keylen); }

int crypto_skcipher_encrypt(struct skcipher_request* req) {
    struct lkpi_crypto* c = &req->tfm->c;
    u8* buf = (u8*)kmalloc(req->cryptlen ? req->cryptlen : 1, GFP_ATOMIC);
    if (!buf) return -ENOMEM;
    sg_copy_to_buffer(req->src, sg_nents(req->src), buf, req->cryptlen);
    u8 ctr[16], s[16];
    memcpy(ctr, req->iv, 16);
    for (unsigned int off = 0; off < req->cryptlen; off += 16) {
        aes_block(c, s, ctr);
        unsigned int n = min(16u, req->cryptlen - off);
        for (unsigned int i = 0; i < n; i++) buf[off + i] ^= s[i];
        for (int i = 15; i >= 0 && ++ctr[i] == 0; i--) {
        }
    }
    sg_copy_from_buffer(req->dst, sg_nents(req->dst), buf, req->cryptlen);
    memzero_explicit(buf, req->cryptlen);
    kfree(buf);
    return 0;
}

int crypto_skcipher_decrypt(struct skcipher_request* req) { return crypto_skcipher_encrypt(req); }
