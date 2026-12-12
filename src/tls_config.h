/* SPDX-License-Identifier: GPL-3.0-or-later
 * Client TLS 1.2 ECDHE/ECDSA or RSA + AES-GCM; public CA verification. AES-CBC is enabled for Steam
 * depot data (manifest filenames, chunks), not for TLS cipher suites. Based on the feature selection in
 * Mbed TLS configs/config-suite-b.h (Apache-2.0 OR GPL-2.0-or-later).
 */
#ifndef PS5PCGL_TLS_CONFIG_H
#define PS5PCGL_TLS_CONFIG_H
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_PLATFORM_GMTIME_R_ALT
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_RSA_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_SHA1_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_GCM_C
#define MBEDTLS_MD_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_AES_ROM_TABLES
/* Hardware AES (chunk AES-256-CBC and TLS AES-GCM dominate download CPU time). The PS5 target
 * (clang -target x86_64-sie-ps5, Zen 2) predefines __AES__/__PCLMUL__, so AES-NI intrinsics are
 * compiled in and used unconditionally (no CPUID probe, no software fallback). Apple arm64 hosts
 * use the ARMv8 Crypto Extensions (always present there); other hosts keep the software tables. */
#if defined(__x86_64__) && defined(__AES__) && defined(__PCLMUL__)
#define MBEDTLS_AESNI_C
#define MBEDTLS_AES_USE_HARDWARE_ONLY
#elif defined(__aarch64__) && defined(__ARM_FEATURE_AES) && defined(__APPLE__)
#define MBEDTLS_AESCE_C
#endif
#define MBEDTLS_MPI_MAX_SIZE 512
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ENTROPY_MAX_SOURCES 2
#define MBEDTLS_SSL_IN_CONTENT_LEN 16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096
#endif
