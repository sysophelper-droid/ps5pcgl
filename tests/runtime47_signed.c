/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#define SHA256 CC_SHA256
#else
#include <openssl/sha.h>
#endif

typedef int BOOL;
typedef unsigned char BYTE;
typedef uint32_t DWORD, ALG_ID;
typedef struct { DWORD cbData; BYTE *pbData; } CRYPT_ATTR_BLOB;
typedef struct { const char *pszObjId; DWORD cValue; CRYPT_ATTR_BLOB *rgValue; } CRYPT_ATTRIBUTE;
typedef struct { DWORD cAttr; CRYPT_ATTRIBUTE *rgAttr; } CRYPT_ATTRIBUTES;
typedef struct { CRYPT_ATTRIBUTES AuthAttrs; struct { ALG_ID pszObjId; } HashAlgorithm; } CMSG_SIGNER_INFO;
typedef CRYPT_ATTR_BLOB *HCRYPTMSG;
#define FALSE 0
#define CALG_SHA1 1
#define CALG_SHA_256 2
#define CALG_SHA_384 3
#define CALG_SHA_512 4
#define CertOIDToAlgId(oid) (oid)
#define szOID_RSA_messageDigest "1.2.840.113549.1.9.4"
#define CMSG_CONTENT_PARAM 2
static BOOL CryptMsgGetParam(HCRYPTMSG msg, DWORD param, DWORD index, BYTE *buf, DWORD *size)
{
    assert(param == CMSG_CONTENT_PARAM && !index);
    if (buf) {
        assert(*size >= msg->cbData);
        memcpy(buf, msg->pbData, msg->cbData);
    }
    *size = msg->cbData;
    return 1;
}
static BOOL CryptHashCertificate(int prov, ALG_ID alg, DWORD flags, const BYTE *data, DWORD len,
                                 BYTE *out, DWORD *size)
{
    assert(!prov && !flags && alg == CALG_SHA_256 && *size >= 32);
    *size = 32;
    return SHA256(data, len, out) != NULL;
}
#include "bindings.inc"

int main(void)
{
    BYTE cms[9792];
    assert(fread(cms, 1, sizeof(cms), stdin) == sizeof(cms));
    CRYPT_ATTR_BLOB content = {78, cms + 59}, digest = {34, cms + 5913};
    CRYPT_ATTRIBUTE attrs[] = {{szOID_RSA_messageDigest, 1, &digest}, {szOID_RSA_messageDigest, 1, &digest}};
    CMSG_SIGNER_INFO signer = {{1, attrs}, {CALG_SHA_256}};
    assert(codesign_digest(&content, &signer));
    cms[105] ^= 1;
    assert(!codesign_digest(&content, &signer));
    cms[105] ^= 1;
    signer.AuthAttrs.cAttr = 2;
    assert(!codesign_digest(&content, &signer));
    signer.AuthAttrs.cAttr = 1;
    for (size_t i = 0; i < 78; ++i) {
        content.cbData = i;
        assert(!codesign_digest(&content, &signer));
    }
    content.cbData = 78;
    for (size_t i = 128; i < 256; ++i) {
        content.pbData[1] = i;
        assert(!codesign_digest(&content, &signer));
    }
    /* The timestamp signs a digest of the original signature. */
    digest.pbData = cms + 6461;
    assert(matches_digest(&signer.AuthAttrs, CALG_SHA_256, cms + 5966, 256));
    cms[5966] ^= 1;
    assert(!matches_digest(&signer.AuthAttrs, CALG_SHA_256, cms + 5966, 256));
    return 0;
}
