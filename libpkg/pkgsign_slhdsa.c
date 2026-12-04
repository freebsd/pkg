/*-
 * Copyright (c) 2026 Gordon Tetlow <gordon@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/stat.h>
#include <sys/param.h>
#include <sys/uio.h>

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include "pkg.h"
#include "private/event.h"
#include "private/pkg.h"
#include "private/pkgsign.h"

#if OPENSSL_VERSION_NUMBER >= 0x30500000L

/*
 * The slhdsa signer covers the whole SLH-DSA (FIPS 205) family.  The parameter
 * set is a property of the key, not of the signer: SLH-DSA keys carry it in
 * their algorithm identifier, so the "$PKGSIGN:slhdsa$" tag in a signature
 * never needs to name it.  Verification uses the parameter set of the trusted
 * public key (from PUBKEY, or a cert matched against FINGERPRINTS), and the
 * signature has no say in it.
 *
 * This lets the parameter set used for new keys change without breaking
 * repositories signed with older keys: SLHDSA_DEFAULT_ALG only selects what
 * pkg key --create generates, while every parameter set listed in
 * slhdsa_algs[] keeps verifying.  Keys of any other type are refused, so the
 * signer can not be used to smuggle in an unrelated algorithm.
 */
#define	SLHDSA_DEFAULT_ALG	"SLH-DSA-SHA2-256s"

static const char *const slhdsa_algs[] = {
	"SLH-DSA-SHA2-128s",
	"SLH-DSA-SHA2-128f",
	"SLH-DSA-SHA2-192s",
	"SLH-DSA-SHA2-192f",
	"SLH-DSA-SHA2-256s",
	"SLH-DSA-SHA2-256f",
	"SLH-DSA-SHAKE-128s",
	"SLH-DSA-SHAKE-128f",
	"SLH-DSA-SHAKE-192s",
	"SLH-DSA-SHAKE-192f",
	"SLH-DSA-SHAKE-256s",
	"SLH-DSA-SHAKE-256f",
};

struct slhdsa_sign_ctx {
	struct pkgsign_ctx sctx;
	EVP_PKEY *key;
};

/* Grab the slhdsa context from a pkgsign_ctx. */
#define	SLHDSA_CTX(c)	((struct slhdsa_sign_ctx *)(c))

/*
 * Return the SLH-DSA parameter set of pkey, or NULL if pkey is not a key of
 * one of the accepted parameter sets.
 */
static const char *
slhdsa_key_alg(EVP_PKEY *pkey)
{

	for (size_t i = 0; i < NELEM(slhdsa_algs); i++) {
		if (EVP_PKEY_is_a(pkey, slhdsa_algs[i]))
			return (slhdsa_algs[i]);
	}
	return (NULL);
}

static int
_load_private_key(struct slhdsa_sign_ctx *keyinfo)
{
	FILE *fp;

	if ((fp = fopen(keyinfo->sctx.path, "re")) == NULL)
		return (EPKG_FATAL);

	keyinfo->key = PEM_read_PrivateKey(fp, 0, keyinfo->sctx.pw_cb,
	    __DECONST(char *, keyinfo->sctx.path));
	fclose(fp);
	if (keyinfo->key == NULL)
		return (EPKG_FATAL);

	if (slhdsa_key_alg(keyinfo->key) == NULL) {
		pkg_emit_error("%s: not an SLH-DSA key (%s)",
		    keyinfo->sctx.path, EVP_PKEY_get0_type_name(keyinfo->key));
		EVP_PKEY_free(keyinfo->key);
		keyinfo->key = NULL;
		return (EPKG_FATAL);
	}

	pkg_dbg(PKG_DBG_VERIFY, 1, "loaded priv key: %s (%s)",
	    keyinfo->sctx.path, slhdsa_key_alg(keyinfo->key));

	return (EPKG_OK);
}

static EVP_PKEY *
_load_public_key_buf(unsigned char *cert, int certlen)
{
	EVP_PKEY *pkey;
	BIO *bp;
	char errbuf[1024];

	bp = BIO_new_mem_buf((void *)cert, certlen);
	if (bp == NULL) {
		pkg_emit_error("error allocating public key bio: %s",
		    ERR_error_string(ERR_get_error(), errbuf));
		return (NULL);
	}

	pkey = PEM_read_bio_PUBKEY(bp, NULL, NULL, NULL);
	if (pkey == NULL) {
		pkg_emit_error("error reading public key: %s",
		    ERR_error_string(ERR_get_error(), errbuf));
		BIO_free(bp);
		return (NULL);
	}

	BIO_free(bp);
	return (pkey);
}

struct slhdsa_verify_cbdata {
	unsigned char *key;
	size_t keylen;
	unsigned char *sig;
	size_t siglen;
};

/*
 * Like the rsa and mldsa signers, we sign the hex encoding of the digest
 * rather than the raw digest, so that signing_command (which is handed the hex
 * digest) and local key signing produce signatures that verify the same way.
 */
static int
slhdsa_verify_cb(int fd, void *ud)
{
	struct slhdsa_verify_cbdata *cbdata = ud;
	char *sha512;
	char errbuf[1024];
	const char *alg;
	EVP_PKEY *pkey = NULL;
	EVP_PKEY_CTX *ctx = NULL;
	EVP_SIGNATURE *sig_alg = NULL;
	int ret, rc = EPKG_FATAL;

	sha512 = pkg_checksum_fd(fd, PKG_HASH_TYPE_SHA512_HEX);
	if (sha512 == NULL)
		return (EPKG_FATAL);

	pkg_dbg(PKG_DBG_VERIFY, 1, "verify sha512=\"%s\"", sha512);

	pkey = _load_public_key_buf(cbdata->key, cbdata->keylen);
	if (pkey == NULL) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "cannot load key");
		goto out;
	}

	/* The trusted key, never the signature, selects the parameter set. */
	alg = slhdsa_key_alg(pkey);
	if (alg == NULL) {
		pkg_emit_error("slhdsa: not an SLH-DSA public key (%s)",
		    EVP_PKEY_get0_type_name(pkey));
		goto out;
	}
	pkg_dbg(PKG_DBG_VERIFY, 1, "verify with %s", alg);

	ctx = EVP_PKEY_CTX_new_from_pkey(NULL, pkey, NULL);
	if (ctx == NULL) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "cannot init context");
		goto out;
	}

	sig_alg = EVP_SIGNATURE_fetch(NULL, alg, NULL);
	if (sig_alg == NULL) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "cannot fetch %s: %s", alg,
		    ERR_error_string(ERR_get_error(), errbuf));
		goto out;
	}

	if (EVP_PKEY_verify_message_init(ctx, sig_alg, NULL) <= 0) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "cannot init verify: %s",
		    ERR_error_string(ERR_get_error(), errbuf));
		goto out;
	}

	ret = EVP_PKEY_verify(ctx, cbdata->sig, cbdata->siglen,
	    (unsigned char *)sha512,
	    pkg_checksum_type_size(PKG_HASH_TYPE_SHA512_HEX) - 1);
	if (ret <= 0) {
		if (ret < 0)
			pkg_dbg(PKG_DBG_VERIFY, 1, "verify: %s",
			    ERR_error_string(ERR_get_error(), errbuf));
		pkg_emit_error("slhdsa signature verification failure");
		goto out;
	}

	rc = EPKG_OK;
out:
	EVP_SIGNATURE_free(sig_alg);
	EVP_PKEY_CTX_free(ctx);
	EVP_PKEY_free(pkey);
	free(sha512);
	return (rc);
}

static int
slhdsa_verify_cert(const struct pkgsign_ctx *sctx __unused, unsigned char *key,
    size_t keylen, unsigned char *sig, size_t siglen, int fd)
{
	struct slhdsa_verify_cbdata cbdata;

	(void)lseek(fd, 0, SEEK_SET);

	cbdata.key = key;
	cbdata.keylen = keylen;
	cbdata.sig = sig;
	cbdata.siglen = siglen;

	return (pkg_emit_sandbox_call(slhdsa_verify_cb, fd, &cbdata));
}

static int
slhdsa_verify(const struct pkgsign_ctx *sctx __unused, const char *keypath,
    unsigned char *sig, size_t sig_len, int fd)
{
	int ret;
	struct slhdsa_verify_cbdata cbdata;
	char *key_buf;
	off_t key_len;

	if (file_to_buffer(keypath, &key_buf, &key_len) != EPKG_OK) {
		pkg_emit_errno("slhdsa_verify", "cannot read key");
		return (EPKG_FATAL);
	}

	(void)lseek(fd, 0, SEEK_SET);

	cbdata.key = (unsigned char *)key_buf;
	cbdata.keylen = key_len;
	cbdata.sig = sig;
	cbdata.siglen = sig_len;

	ret = pkg_emit_sandbox_call(slhdsa_verify_cb, fd, &cbdata);
	free(key_buf);

	return (ret);
}

static int
slhdsa_sign_data(struct pkgsign_ctx *sctx, const unsigned char *msg,
    size_t msgsz, unsigned char **sigret, size_t *siglen)
{
	char errbuf[1024];
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);
	EVP_PKEY_CTX *ctx = NULL;
	EVP_SIGNATURE *sig_alg = NULL;
	int rc = EPKG_FATAL;

	if (keyinfo->key == NULL && _load_private_key(keyinfo) != EPKG_OK) {
		pkg_emit_error("can't load key from %s", keyinfo->sctx.path);
		return (EPKG_FATAL);
	}

	ctx = EVP_PKEY_CTX_new_from_pkey(NULL, keyinfo->key, NULL);
	if (ctx == NULL)
		goto out;

	sig_alg = EVP_SIGNATURE_fetch(NULL, slhdsa_key_alg(keyinfo->key),
	    NULL);
	if (sig_alg == NULL)
		goto out;

	if (EVP_PKEY_sign_message_init(ctx, sig_alg, NULL) <= 0)
		goto out;

	/* Determine buffer length */
	if (EVP_PKEY_sign(ctx, NULL, siglen, msg, msgsz) <= 0)
		goto out;
	*sigret = xcalloc(1, *siglen);

	/* Now do the signing */
	if (EVP_PKEY_sign(ctx, *sigret, siglen, msg, msgsz) <= 0) {
		free(*sigret);
		*sigret = NULL;
		goto out;
	}

	assert(*siglen < INT_MAX);
	rc = EPKG_OK;
out:
	if (rc != EPKG_OK) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "%s: %s", keyinfo->sctx.path,
		    ERR_error_string(ERR_get_error(), errbuf));
		pkg_emit_error("%s: signing failed", keyinfo->sctx.path);
	}
	EVP_SIGNATURE_free(sig_alg);
	EVP_PKEY_CTX_free(ctx);
	return (rc);
}

static int
slhdsa_sign(struct pkgsign_ctx *sctx, const char *path, unsigned char **sigret,
    size_t *siglen)
{
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);
	char *sha512;
	int ret;

	if (access(keyinfo->sctx.path, R_OK) == -1) {
		pkg_emit_errno("access", keyinfo->sctx.path);
		return (EPKG_FATAL);
	}

	sha512 = pkg_checksum_file(path, PKG_HASH_TYPE_SHA512_HEX);
	if (sha512 == NULL)
		return (EPKG_FATAL);

	pkg_dbg(PKG_DBG_VERIFY, 1, "sign file=%s sha512=%s", path, sha512);

	ret = slhdsa_sign_data(sctx, (unsigned char *)sha512, strlen(sha512),
	    sigret, siglen);

	free(sha512);

	return (ret);
}

static int
slhdsa_generate(struct pkgsign_ctx *sctx, const struct iovec *iov __unused,
    int niov)
{
	char errbuf[1024];
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);
	const char *path = sctx->path;
	EVP_PKEY_CTX *ctx;
	EVP_PKEY *pkey;
	FILE *fp;
	int rc;

	if (niov != 0)
		return (EPKG_FATAL);

	fp = fopen(path, "we");
	if (fp == NULL) {
		pkg_emit_errno("fopen write", path);
		return (EPKG_FATAL);
	}

	if (fchmod(fileno(fp), 0400) != 0) {
		pkg_emit_errno("fchmod", path);
		fclose(fp);
		return (EPKG_FATAL);
	}

	pkey = NULL;
	rc = EPKG_FATAL;
	ctx = EVP_PKEY_CTX_new_from_name(NULL, SLHDSA_DEFAULT_ALG, NULL);
	if (ctx == NULL)
		goto out;

	if (EVP_PKEY_keygen_init(ctx) <= 0)
		goto out;

	if (EVP_PKEY_keygen(ctx, &pkey) <= 0)
		goto out;

	if (PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, 0, NULL) <= 0)
		goto out;

	rc = EPKG_OK;
	if (keyinfo->key != NULL)
		EVP_PKEY_free(keyinfo->key);
	keyinfo->key = pkey;
out:
	if (rc != EPKG_OK) {
		pkg_dbg(PKG_DBG_VERIFY, 1, "%s: %s", path,
		    ERR_error_string(ERR_get_error(), errbuf));
		pkg_emit_error("%s: error generating private key", path);

		/* keyinfo claims the pkey on success for any future operations. */
		EVP_PKEY_free(pkey);
	}

	fclose(fp);
	if (rc != EPKG_OK)
		unlink(path);
	EVP_PKEY_CTX_free(ctx);
	return (rc);
}

static int
slhdsa_keyinfo(struct pkgsign_ctx *sctx, struct iovec **iov, int *niov)
{
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);
	struct iovec *kiov;

	if (keyinfo->key == NULL && _load_private_key(keyinfo) != EPKG_OK) {
		pkg_emit_error("can't load key from %s", sctx->path);
		return (EPKG_FATAL);
	}

	/* Names are static, values are freed by the caller. */
	kiov = xcalloc(2, sizeof(*kiov));
	kiov[0].iov_base = __DECONST(char *, "Parameter set");
	kiov[0].iov_len = strlen(kiov[0].iov_base);
	kiov[1].iov_base = xstrdup(slhdsa_key_alg(keyinfo->key));
	kiov[1].iov_len = strlen(kiov[1].iov_base);

	*iov = kiov;
	*niov = 2;
	return (EPKG_OK);
}

static int
slhdsa_pubkey(struct pkgsign_ctx *sctx, char **pubkey, size_t *pubkeylen)
{
	char errbuf[1024];
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);
	BIO *bp;

	if (keyinfo->key == NULL && _load_private_key(keyinfo) != EPKG_OK) {
		pkg_emit_error("can't load key from %s", sctx->path);
		return (EPKG_FATAL);
	}

	bp = BIO_new(BIO_s_mem());
	if (bp == NULL) {
		pkg_emit_error("error allocating public key bio: %s",
		    ERR_error_string(ERR_get_error(), errbuf));
		return (EPKG_FATAL);
	}

	BIO_set_close(bp, BIO_NOCLOSE);

	if (PEM_write_bio_PUBKEY(bp, keyinfo->key) <= 0) {
		pkg_emit_error("error writing public key: %s",
		    ERR_error_string(ERR_get_error(), errbuf));
		BIO_free(bp);
		return (EPKG_FATAL);
	}

	*pubkeylen = BIO_get_mem_data(bp, pubkey);
	BIO_free(bp);
	return (EPKG_OK);
}

static pkg_checksum_type_t
slhdsa_get_digest(struct pkgsign_ctx *sctx __unused)
{

	return (PKG_HASH_TYPE_SHA512_HEX);
}

static void
slhdsa_free(struct pkgsign_ctx *sctx)
{
	struct slhdsa_sign_ctx *keyinfo = SLHDSA_CTX(sctx);

	EVP_PKEY_free(keyinfo->key);
}

const struct pkgsign_ops pkgsign_slhdsa = {
	.pkgsign_ctx_size = sizeof(struct slhdsa_sign_ctx),
	.pkgsign_free = slhdsa_free,

	.pkgsign_sign = slhdsa_sign,
	.pkgsign_verify = slhdsa_verify,
	.pkgsign_verify_cert = slhdsa_verify_cert,

	.pkgsign_generate = slhdsa_generate,
	.pkgsign_keyinfo = slhdsa_keyinfo,
	.pkgsign_pubkey = slhdsa_pubkey,
	.pkgsign_sign_data = slhdsa_sign_data,

	.pkgsign_get_digest = slhdsa_get_digest,
};
#endif	/* OPENSSL_VERSION_NUMBER >= 0x30500000L */
