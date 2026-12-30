/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Test the Wine Softpub control flow using the pinned headers. The API
 * doubles model a missing anchor, a current clock and an expired signer. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "wintrust.h"
#include "mssip.h"
#include "softpub.h"
#include "codesign_roots.h"

#define WARN(...) ((void)0)
#define FIXME(...) ((void)0)
#define TRACE(...) ((void)0)
#define GetLastError() ERROR_INVALID_DATA
static int stores, engines, added, failed_add, bad_digest, bad_time, retries;
static DWORD initial_error, retry_error;
static CERT_CHAIN_CONTEXT ordinary, local;
static CMSG_CMS_SIGNER_INFO decoded;
static char system_root, collection, memory, engine, message;
static HCERTSTORE open_store(const char *provider)
{
    assert(provider == CERT_STORE_PROV_MEMORY || provider == CERT_STORE_PROV_COLLECTION);
    stores++;
    return provider == CERT_STORE_PROV_MEMORY ? &memory : &collection;
}
static int add(HCERTSTORE store, const BYTE *data, DWORD size)
{
    assert(store == &memory && added < 9 && data == codesign_roots[added].data);
    assert(size == codesign_roots[added].size);
    return ++added != failed_add;
}
static int collect(HCERTSTORE store, HCERTSTORE item)
{
    assert(store == &collection);
    assert(item == &message || item == &memory || item == &system_root);
    return 1;
}
static int create(CERT_CHAIN_ENGINE_CONFIG *cfg, HCERTCHAINENGINE *out)
{
    assert(cfg->hExclusiveRoot == &collection && !cfg->hRestrictedRoot && added == 9);
    *out = &engine;
    engines++;
    return 1;
}
static int get_chain(HCERTCHAINENGINE e, FILETIME *when, CERT_CHAIN_PARA *para,
                     DWORD flags, PCCERT_CHAIN_CONTEXT *out)
{
    if (e == &engine) {
        assert(engines == 1 && (flags & CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL));
        assert(para->RequestedUsage.Usage.cUsageIdentifier == 1);
        const char *usage = *para->RequestedUsage.Usage.rgpszUsageIdentifier;
        if (!strcmp(usage, szOID_PKIX_KP_TIMESTAMP_SIGNING)) {
            static CERT_CHAIN_CONTEXT tsa;
            tsa.TrustStatus.dwErrorStatus = bad_time == 3 ? CERT_TRUST_IS_UNTRUSTED_ROOT : 0;
            *out = &tsa;
            return 1;
        }
        ++retries;
        assert(!strcmp(usage, szOID_PKIX_KP_CODE_SIGNING));
        local.TrustStatus.dwErrorStatus = retry_error;
        if (when->dwLowDateTime != 2015) local.TrustStatus.dwErrorStatus |= CERT_TRUST_IS_NOT_TIME_VALID;
        local.cChain = 1;
        *out = &local;
    } else {
        ordinary.cChain = 1;
        ordinary.TrustStatus.dwErrorStatus = initial_error;
        *out = &ordinary;
    }
    return 1;
}
/* Separate failures at each link must suppress the historical time.
 * The signature primitive should see a little-endian copy of the bytes. */
static CERT_CONTEXT tsa_cert;
static int decode_counter(CMSG_CMS_SIGNER_INFO **out)
{
    static BYTE signature[4];
    memcpy(signature, "abcd", 4);
    decoded.EncryptedHash = (CRYPT_DATA_BLOB){4, signature};
    *out = &decoded;
    return 1;
}
static BOOL read_time(CMSG_CMS_SIGNER_INFO *info, FILETIME *when)
{
    assert(info == &decoded);
    *when = (FILETIME){bad_time == 2 ? 2030u : 2015u, 0};
    return bad_time != 1;
}
#define WINTRUST_GetTimeFromCounterSigner read_time
#define CertOIDToAlgId(...) CALG_SHA_256
#define matches_digest(...) (bad_time != 4)
#define CertFindCertificateInStore(...) (bad_time == 5 ? NULL : &tsa_cert)
#define CertFindExtension(...) (bad_time != 6)
#define CryptEncodeObjectEx(...) (bad_time != 7)
#define CryptAcquireContextW(...) 1
#define CryptImportPublicKeyInfo(...) 1
#define CryptCreateHash(...) 1
#define CryptHashData(...) 1
#define CryptVerifySignatureW(h,s,n,...) ((n) == 4 && !memcmp(s, "dcba", 4) && bad_time != 8)
#define CryptDestroyHash(...) ((void)0)
#define CryptDestroyKey(...) ((void)0)
#define CryptReleaseContext(...) ((void)0)
#define CertFreeCertificateContext(...) ((void)0)
#define CertOpenStore(p,...) open_store(p)
#define CertOpenSystemStoreW(...) (++stores, &system_root)
#define CertAddStoreToCollection(s,i,...) collect(s,i)
#define CertAddEncodedCertificateToStore(s,e,d,n,...) add(s,d,n)
#define CertCreateCertificateChainEngine create
#define CertCloseStore(...) ((void)--stores)
#define CertFreeCertificateChainEngine(e) ((void)--engines)
#define CertGetCertificateChain(e,c,t,s,p,f,r,o) get_chain(e,t,p,f,o)
#define CertFreeCertificateChain(...) ((void)0)
#define CryptDecodeObjectEx(a,b,c,d,e,f,g,h) decode_counter(g)
#define LocalFree(p) ((void)0)
#define GetSystemTimeAsFileTime(t) (*(t) = (FILETIME){2026, 0})
#define CompareFileTime(a,b) ((int)(a)->dwLowDateTime - (int)(b)->dwLowDateTime)
#define codesign_digest(...) (!bad_digest)
#define WINTRUST_CopyChain(...) 0
#include "engine.inc"

int main(void)
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2, generic = WINTRUST_ACTION_GENERIC_CHAIN_VERIFY;
    WINTRUST_DATA request = {sizeof(request)};
    SIP_INDIRECT_DATA image = {0};
    PROVDATA_SIP sip = {0};
    CRYPT_PROVIDER_DATA data = {0};
    CRYPT_PROVIDER_FUNCTIONS policy = {0};
    CRYPT_PROVIDER_SGNR signer = {0};
    CMSG_SIGNER_INFO sig = {0};
    CRYPT_ATTR_BLOB blob = {0};
    CRYPT_ATTRIBUTE timestamp = {szOID_RSA_counterSign, 1, &blob};
    HCERTSTORE store = &message;
    CERT_CHAIN_PARA para = {sizeof(para)};
    WTD_GENERIC_CHAIN_POLICY_CREATE_INFO info = {0};
    data.pgActionID = &action;
    data.pPDSip = &sip;
    data.pWintrustData = &request;
    data.chStores = 1;
    data.pahStores = &store;
    data.pasSigners = &signer;
    data.psPfns = &policy;
    signer.csCertChain = 1;
    signer.psSigner = &sig;
    request.dwUnionChoice = WTD_CHOICE_FILE;
    sip.psIndirectData = &image;
    image.Data.pszObjId = SPC_PE_IMAGE_DATA_OBJID;
    sig.UnauthAttrs = (CRYPT_ATTRIBUTES){1, &timestamp};
#define RUN(result, count) do { \
    added = retries = 0; \
    assert(WINTRUST_CreateChainForSigner(&data, 0, &info, &para) == (DWORD)(result)); \
    assert(!stores && !engines && retries == (count)); \
} while (0)
    RUN(0, 0);
    initial_error = CERT_TRUST_IS_UNTRUSTED_ROOT;
    RUN(0, 1);
    assert(signer.sftVerifyAsOf.dwLowDateTime == 2015);
    initial_error = CERT_TRUST_IS_PARTIAL_CHAIN;
    RUN(0, 1);
    retry_error = CERT_TRUST_IS_NOT_SIGNATURE_VALID;
    RUN(TRUST_E_CERT_SIGNATURE, 1);
    retry_error = CERT_TRUST_IS_UNTRUSTED_ROOT;
    RUN(CERT_E_UNTRUSTEDROOT, 1);
    retry_error = CERT_TRUST_IS_NOT_VALID_FOR_USAGE;
    RUN(CERT_E_WRONG_USAGE, 1);
    retry_error = 0;
    failed_add = 4;
    RUN(CERT_E_UNTRUSTEDROOT, 0);
    failed_add = 0;
    bad_digest = 1;
    RUN(TRUST_E_BAD_DIGEST, 0);
    bad_digest = 0;
    for (bad_time = 1; bad_time <= 8; ++bad_time) RUN(CERT_E_EXPIRED, 1);
    bad_time = 0;
    sig.UnauthAttrs.cAttr = 0;
    RUN(CERT_E_EXPIRED, 1);
    sig.UnauthAttrs.cAttr = 1;
    request.dwProvFlags = WTD_LIFETIME_SIGNING_FLAG;
    RUN(CERT_E_EXPIRED, 1);
    request.dwProvFlags = 0;
    /* No private engine on these paths. Normal final policy is external. */
    data.pgActionID = &generic;
    RUN(0, 0);
    data.pgActionID = &action;
    request.dwUnionChoice = WTD_CHOICE_CERT;
    RUN(0, 0);
    request.dwUnionChoice = WTD_CHOICE_CATALOG;
    RUN(0, 0);
    request.dwUnionChoice = WTD_CHOICE_FILE;
    info.hChainEngine = &system_root;
    RUN(0, 0);
    info.hChainEngine = NULL;
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    RUN(0, 0);
    para.RequestedUsage.Usage.cUsageIdentifier = 0;
    image.Data.pszObjId = "1.2.3";
    RUN(0, 0);
    return 0;
}
