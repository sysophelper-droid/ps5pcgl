/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_CRYPTO_H
#define PS5PCGL_STEAM_CRYPTO_H
#include <stddef.h>
#include <stdint.h>
/* Steam "symmetric decrypt" used for depot chunks and manifest filenames:
 * the first 16 bytes are the IV encrypted with AES-256-ECB, the rest is
 * AES-256-CBC with PKCS#7 padding. Writes at most in_size-16 bytes.
 * 0 on success with *out_size set; -1 on malformed input or bad padding. */
int steam_symm_decrypt(const unsigned char key[32],const unsigned char *in,size_t in_size,unsigned char *out,size_t out_capacity,size_t *out_size);
/* The same in place: buf (size bytes) is decrypted, the plaintext is buf[*offset..*offset+*out_size)
 * (offset 16). 0 or -1 as above; buf contents are destroyed either way. */
int steam_symm_decrypt_inplace(const unsigned char key[32],unsigned char *buf,size_t size,size_t *offset,size_t *out_size);
/* Steam's Adler-32 variant: standard algorithm with an initial value of 0
 * (not 1), as used for depot chunk checksums. */
uint32_t steam_adler32(const unsigned char *data,size_t size);
/* SHA-1 of a buffer; 0 on success. */
int steam_sha1(const unsigned char *data,size_t size,unsigned char digest[20]);
/* Lowercase hex of n bytes into out (2n+1 bytes). */
void steam_hex(const unsigned char *data,size_t n,char *out);
#endif
