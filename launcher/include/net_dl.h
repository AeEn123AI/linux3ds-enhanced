/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * HTTPS downloader with real TLS certificate verification (3ds-curl +
 * 3ds-mbedtls on 3DS), resume support (HTTP Range / 206), SHA-256 verification,
 * and Alpine distro staging orchestration.
 *
 * SECURITY INVARIANTS:
 * - HTTPS only (http:// and non-HTTPS redirects are unconditionally rejected).
 * - CURLOPT_SSL_VERIFYPEER=1 and CURLOPT_SSL_VERIFYHOST=2 are ALWAYS enabled
 *   with a bundled CA bundle (never disabled).
 * - On 3DS, sslcInit(0) MUST succeed so mbedtls_hardware_poll() uses real
 *   hardware RNG rather than an uninitialized handle.
 * - Downloads write only to <dst>.part, verify SHA-256 / RSA signature, and
 *   atomically rename into <dst> (strictly inside allowed SD paths).
 */
#ifndef L3DS_NET_DL_H
#define L3DS_NET_DL_H

#include "distro.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	const char *phase;       /* e.g. "Downloading packages" */
	const char *item;        /* current filename */
	int file_index;          /* 1-based current file */
	int file_total;          /* total files in phase */
	uint64_t file_done;      /* bytes downloaded for current file */
	uint64_t file_total_b;   /* expected bytes for current file (0 if unknown) */
	uint64_t overall_done;   /* total bytes completed across plan */
	uint64_t overall_total;  /* total bytes expected across plan */
	uint32_t speed_bps;      /* approximate bytes/sec */
} L3dsDlProgress;

/* Progress callback; return false to request clean cancellation. */
typedef bool (*L3dsDlProgressCb)(const L3dsDlProgress *p, void *userdata);

typedef enum {
	L3DS_DL_OK = 0,
	L3DS_DL_CANCELLED = 1,
	L3DS_DL_ERR = -1,
} L3dsDlStatus;

/* Abstract HTTP GET-to-file transport (implemented by 3ds-curl on 3DS and
 * mockable in host unit tests to verify resume, 200-vs-206, retry, sha256). */
typedef struct {
	int http_status;          /* 200, 206, 404, 416, etc. */
	uint64_t bytes_received;  /* bytes written during this request */
	bool cancelled;
	char error[192];
} L3dsHttpResult;

typedef int (*L3dsHttpFetchFn)(const char *url,
			       const char *ca_bundle_path,
			       const char *part_path,
			       uint64_t resume_from,
			       L3dsDlProgressCb prog_cb,
			       L3dsDlProgress *prog_state,
			       void *prog_ud,
			       L3dsHttpResult *res,
			       void *transport_ud);

typedef struct {
	L3dsHttpFetchFn fetch;
	void *userdata;
} L3dsNetTransport;

/* Initialize/tear down 3DS networking (ac + ssl:C RNG + soc:U + libcurl).
 * Safe no-op on host builds. Only called when an online download starts;
 * Minimal offline mode never invokes this. */
int l3ds_net_init(char *err, size_t err_cap);
void l3ds_net_exit(void);

/* Resolve bundled CA certificate bundle path (romfs:/ssl/cacert.pem, fallback
 * <linux_dir>/cacert.pem). Returns 0 if a non-empty file exists. */
int l3ds_net_find_ca_bundle(const char *romfs_root, const char *linux_dir,
			    char *out, size_t out_cap);

/* Default 3ds-curl + 3ds-mbedtls HTTPS transport (compiled on __3DS__). */
L3dsNetTransport l3ds_net_default_transport(void);

/* Download a single HTTPS URL to `dst_path` with:
 *   - strict https:// enforcement & non-empty CA bundle check
 *   - partial file `<dst_path>.part` with HTTP Range resume (206 append,
 *     200 restart, 416 clean restart)
 *   - optional exact `expected_sha256` verification + 1 automatic clean retry
 *     if a resumed partial file fails verification
 *   - atomic rename `<dst_path>.part` -> `<dst_path>`
 */
L3dsDlStatus l3ds_dl_file_with_transport(const L3dsNetTransport *tr,
					 const char *url,
					 const char *ca_bundle_path,
					 const char *dst_path,
					 uint64_t expected_size,
					 const char *expected_sha256,
					 char sha256_out[65],
					 L3dsDlProgressCb cb,
					 L3dsDlProgress *prog,
					 void *cb_ud,
					 char *err, size_t err_cap);

/* High-level Alpine Linux downloader & verifier:
 *   1. Checks SD free space (estimated, then exact after solving deps)
 *   2. Downloads latest-releases.yaml -> parses minirootfs filename/size/sha256
 *   3. Downloads & SHA-256 verifies minirootfs tarball (with resume)
 *   4. Downloads & RSA-verifies main (and community if needed) APKINDEX.tar.gz
 *   5. Solves package closure from signed APKINDEXes
 *   6. Downloads every .apk (skipping already-verified files, resuming partials),
 *      verifying RSA signature + APKINDEX C: hash + datahash + full SHA-256
 *   7. Atomically writes stage/SHA256SUMS and stage/install.conf
 */
L3dsDlStatus l3ds_alpine_download(const L3dsNetTransport *tr,
				  const char *sd_root,
				  const char *linux_dir,
				  const char *ca_bundle_path,
				  const char *keys_dir,
				  L3dsDistroId id,
				  const char *mirror,
				  const char *branch,
				  bool clean_retry,
				  L3dsDlProgressCb cb,
				  void *cb_ud,
				  char *err, size_t err_cap);

#endif
