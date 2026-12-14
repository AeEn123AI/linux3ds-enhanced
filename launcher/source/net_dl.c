/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * HTTPS downloader (3ds-curl + 3ds-mbedtls on 3DS) with strict TLS certificate
 * verification, HTTP Range resume, clean retry on corruption, SHA-256 and
 * Alpine RSA signature verification, and Alpine staging orchestration.
 */
#include "net_dl.h"
#include "crypto_util.h"
#include "sd_install.h"
#include "settings.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __3DS__
#include <3ds.h>
#include <curl/curl.h>
#include <malloc.h>

#define L3DS_SOC_ALIGN 0x1000u
#define L3DS_SOC_BUFSZ 0x100000u /* 1 MiB socket buffer */

static bool g_net_ready = false;
static u32 *g_soc_buf = NULL;
static bool g_ac_init = false;
static bool g_sslc_init = false;
static bool g_soc_init = false;
static bool g_curl_init = false;

int l3ds_net_init(char *err, size_t err_cap)
{
	if (g_net_ready)
		return 0;

	Result res = acInit();
	if (R_FAILED(res)) {
		if (err) snprintf(err, err_cap, "acInit failed (0x%08lX)", (unsigned long)res);
		return -1;
	}
	g_ac_init = true;

	u32 wifi_status = 0;
	res = ACU_GetWifiStatus(&wifi_status);
	if (R_FAILED(res) || wifi_status == 0) {
		l3ds_net_exit();
		if (err) snprintf(err, err_cap,
				  "No 3DS WiFi connection. Connect in System Settings or pick Minimal (offline).");
		return -1;
	}

	/* CRITICAL: 3ds-mbedtls's mbedtls_hardware_poll() calls sslcGenerateRandomData()
	 * directly without calling sslcInit(). Fail closed if ssl:C cannot initialize so
	 * TLS never runs without real hardware entropy. */
	res = sslcInit(0);
	if (R_FAILED(res)) {
		l3ds_net_exit();
		if (err) snprintf(err, err_cap,
				  "sslcInit failed (0x%08lX): refusing TLS without hardware RNG",
				  (unsigned long)res);
		return -1;
	}
	g_sslc_init = true;

	g_soc_buf = (u32 *)memalign(L3DS_SOC_ALIGN, L3DS_SOC_BUFSZ);
	if (!g_soc_buf) {
		l3ds_net_exit();
		if (err) snprintf(err, err_cap, "out of memory allocating 1 MB socket buffer");
		return -1;
	}

	res = socInit(g_soc_buf, L3DS_SOC_BUFSZ);
	if (R_FAILED(res)) {
		l3ds_net_exit();
		if (err) snprintf(err, err_cap, "socInit failed (0x%08lX)", (unsigned long)res);
		return -1;
	}
	g_soc_init = true;

	if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
		l3ds_net_exit();
		if (err) snprintf(err, err_cap, "curl_global_init failed");
		return -1;
	}
	g_curl_init = true;
	g_net_ready = true;
	return 0;
}

void l3ds_net_exit(void)
{
	if (g_curl_init) {
		curl_global_cleanup();
		g_curl_init = false;
	}
	if (g_soc_init) {
		socExit();
		g_soc_init = false;
	}
	if (g_soc_buf) {
		free(g_soc_buf);
		g_soc_buf = NULL;
	}
	if (g_sslc_init) {
		sslcExit();
		g_sslc_init = false;
	}
	if (g_ac_init) {
		acExit();
		g_ac_init = false;
	}
	g_net_ready = false;
}

typedef struct {
	CURL *curl;
	const char *part_path;
	uint64_t resume_from;
	uint64_t base_overall;
	FILE *fp;
	bool opened;
	bool write_err;
	int http_code;
	uint64_t written;
	L3dsDlProgressCb prog_cb;
	L3dsDlProgress *prog;
	void *prog_ud;
	bool cancelled;
	uint64_t last_cb_ms;
	uint64_t start_ms;
} CurlWriteCtx;

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud)
{
	CurlWriteCtx *ctx = (CurlWriteCtx *)ud;
	size_t n = size * nmemb;
	if (n == 0)
		return 0;

	if (!ctx->opened) {
		long code = 0;
		curl_easy_getinfo(ctx->curl, CURLINFO_RESPONSE_CODE, &code);
		ctx->http_code = (int)code;
		if (code != 200 && code != 206) {
			/* Do not clobber .part with an HTTP error page */
			ctx->write_err = true;
			return 0;
		}
		if (code == 206 && ctx->resume_from > 0) {
			ctx->fp = fopen(ctx->part_path, "ab");
		} else {
			/* Server sent full 200 response: restart cleanly from byte 0 */
			ctx->resume_from = 0;
			ctx->fp = fopen(ctx->part_path, "wb");
		}
		if (!ctx->fp) {
			ctx->write_err = true;
			return 0;
		}
		ctx->opened = true;
	}

	if (fwrite(ptr, 1, n, ctx->fp) != n) {
		ctx->write_err = true;
		return 0;
	}
	ctx->written += n;
	return n;
}

static int curl_xfer_cb(void *ud, curl_off_t dltotal, curl_off_t dlnow,
			curl_off_t ultotal, curl_off_t ulnow)
{
	(void)ultotal;
	(void)ulnow;
	CurlWriteCtx *ctx = (CurlWriteCtx *)ud;
	if (!ctx->prog_cb || !ctx->prog)
		return 0;

	uint64_t now = osGetTime();
	if (ctx->last_cb_ms != 0 && now - ctx->last_cb_ms < 100u && dlnow < dltotal)
		return 0;
	ctx->last_cb_ms = now;

	uint64_t got = ctx->resume_from + (uint64_t)(dlnow > 0 ? dlnow : 0);
	uint64_t tot = (dltotal > 0) ? (ctx->resume_from + (uint64_t)dltotal)
				     : ctx->prog->file_total_b;
	ctx->prog->file_done = got;
	if (tot > 0)
		ctx->prog->file_total_b = tot;
	ctx->prog->overall_done = ctx->base_overall + got;
	uint64_t elapsed_ms = (now > ctx->start_ms) ? (now - ctx->start_ms) : 1u;
	ctx->prog->speed_bps = (uint32_t)(((uint64_t)(dlnow > 0 ? dlnow : 0) * 1000ULL) / elapsed_ms);

	if (!ctx->prog_cb(ctx->prog, ctx->prog_ud)) {
		ctx->cancelled = true;
		return 1; /* causes CURLE_ABORTED_BY_CALLBACK */
	}
	return 0;
}

static int curl_fetch_3ds(const char *url,
			  const char *ca_bundle_path,
			  const char *part_path,
			  uint64_t resume_from,
			  L3dsDlProgressCb prog_cb,
			  L3dsDlProgress *prog_state,
			  void *prog_ud,
			  L3dsHttpResult *res,
			  void *transport_ud)
{
	(void)transport_ud;
	memset(res, 0, sizeof(*res));

	if (!url || strncmp(url, "https://", 8) != 0) {
		snprintf(res->error, sizeof(res->error), "refused non-HTTPS URL");
		return -1;
	}
	if (!ca_bundle_path || !*ca_bundle_path) {
		snprintf(res->error, sizeof(res->error), "missing CA bundle path");
		return -1;
	}

	CURL *curl = curl_easy_init();
	if (!curl) {
		snprintf(res->error, sizeof(res->error), "curl_easy_init failed");
		return -1;
	}

	CurlWriteCtx wctx;
	memset(&wctx, 0, sizeof(wctx));
	wctx.curl = curl;
	wctx.part_path = part_path;
	wctx.resume_from = resume_from;
	wctx.base_overall = prog_state ? prog_state->overall_done : 0;
	wctx.prog_cb = prog_cb;
	wctx.prog = prog_state;
	wctx.prog_ud = prog_ud;
	wctx.start_ms = osGetTime();

	char errbuf[CURL_ERROR_SIZE];
	errbuf[0] = '\0';

	/* Strict HTTPS + real TLS verification with bundled CA list (NEVER off!) */
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
	curl_easy_setopt(curl, CURLOPT_CAINFO, ca_bundle_path);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
	curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "linux3ds-enhanced/" L3DS_LAUNCHER_VERSION);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_xfer_cb);
	curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &wctx);
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

	if (resume_from > 0)
		curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)resume_from);

	CURLcode cc = curl_easy_perform(curl);

	long code = 0;
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
	res->http_status = (int)code;
	res->bytes_received = wctx.written;
	res->cancelled = wctx.cancelled;

	if (wctx.fp) {
		fflush(wctx.fp);
		int fd = fileno(wctx.fp);
		if (fd >= 0) (void)fsync(fd);
		if (fclose(wctx.fp) != 0)
			wctx.write_err = true;
		wctx.fp = NULL;
	}
	curl_easy_cleanup(curl);

	if (wctx.cancelled || cc == CURLE_ABORTED_BY_CALLBACK) {
		res->cancelled = true;
		snprintf(res->error, sizeof(res->error), "Download cancelled by user");
		return 1;
	}
	if (cc != CURLE_OK) {
		if (cc == CURLE_PEER_FAILED_VERIFICATION ||
		    cc == CURLE_SSL_CACERT_BADFILE ||
		    cc == CURLE_SSL_CONNECT_ERROR) {
			snprintf(res->error, sizeof(res->error),
				 "TLS verify failed (%s). Check 3DS date/time in System Settings!",
				 errbuf[0] ? errbuf : curl_easy_strerror(cc));
		} else if (code == 416) {
			snprintf(res->error, sizeof(res->error), "HTTP 416 range mismatch");
		} else {
			snprintf(res->error, sizeof(res->error), "HTTPS error: %s",
				 errbuf[0] ? errbuf : curl_easy_strerror(cc));
		}
		return -1;
	}
	if (wctx.write_err || (code != 200 && code != 206)) {
		snprintf(res->error, sizeof(res->error), "HTTP %ld or SD write failed", code);
		return -1;
	}
	return 0;
}

L3dsNetTransport l3ds_net_default_transport(void)
{
	L3dsNetTransport t = { curl_fetch_3ds, NULL };
	return t;
}

#else /* Host build: networking provided via injectable transport in tests */

int l3ds_net_init(char *err, size_t err_cap)
{
	(void)err;
	(void)err_cap;
	return 0;
}

void l3ds_net_exit(void)
{
}

L3dsNetTransport l3ds_net_default_transport(void)
{
	L3dsNetTransport t = { NULL, NULL };
	return t;
}

#endif /* __3DS__ */

/* =========================================================================
 * CA bundle discovery
 * ========================================================================= */

static bool file_nonempty(const char *path, uint64_t *size_out)
{
	struct stat st;
	if (!path || !*path || stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
		return false;
	if (size_out) *size_out = (uint64_t)st.st_size;
	return true;
}

int l3ds_net_find_ca_bundle(const char *romfs_root, const char *linux_dir,
			    char *out, size_t out_cap)
{
	if (!out || out_cap < 32)
		return -1;
	char cand[256];
	if (romfs_root && *romfs_root) {
		snprintf(cand, sizeof(cand), "%s/ssl/cacert.pem", romfs_root);
		if (file_nonempty(cand, NULL)) {
			snprintf(out, out_cap, "%s", cand);
			return 0;
		}
	}
	if (linux_dir && *linux_dir) {
		snprintf(cand, sizeof(cand), "%s/cacert.pem", linux_dir);
		if (file_nonempty(cand, NULL)) {
			snprintf(out, out_cap, "%s", cand);
			return 0;
		}
	}
	return -1;
}

/* =========================================================================
 * Single-file HTTPS download with resume, clean retry & SHA-256 check
 * ========================================================================= */

static int ensure_parent(const char *path)
{
	char tmp[320];
	snprintf(tmp, sizeof(tmp), "%s", path);
	char *slash = strrchr(tmp, '/');
	if (!slash || slash == tmp || (slash > tmp && slash[-1] == ':'))
		return 0;
	*slash = '\0';
	return l3ds_mkdir_p(tmp);
}

static int atomic_promote(const char *part_path, const char *dst_path)
{
#ifdef __3DS__
	(void)remove(dst_path);
	return rename(part_path, dst_path);
#else
	if (rename(part_path, dst_path) == 0)
		return 0;
	if (errno == EEXIST) {
		(void)remove(dst_path);
		return rename(part_path, dst_path);
	}
	return -1;
#endif
}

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
					 char *err, size_t err_cap)
{
	if (!tr || !tr->fetch || !url || !dst_path) {
		if (err) snprintf(err, err_cap, "invalid download arguments");
		return L3DS_DL_ERR;
	}
	if (strncmp(url, "https://", 8) != 0) {
		if (err) snprintf(err, err_cap, "refused non-HTTPS URL: %s", url);
		return L3DS_DL_ERR;
	}
	if (!file_nonempty(ca_bundle_path, NULL)) {
		if (err) snprintf(err, err_cap, "missing bundled TLS CA certificates");
		return L3DS_DL_ERR;
	}
	if (ensure_parent(dst_path) != 0) {
		if (err) snprintf(err, err_cap, "cannot create directory for %s", dst_path);
		return L3DS_DL_ERR;
	}

	/* If destination already exists and matches expected SHA-256, skip download */
	if (expected_sha256 && strlen(expected_sha256) == 64) {
		uint64_t cur_sz = 0;
		char cur_sha[65];
		if (file_nonempty(dst_path, &cur_sz) &&
		    (expected_size == 0 || cur_sz == expected_size) &&
		    l3ds_sha256_file(dst_path, cur_sha, NULL) == 0 &&
		    strcasecmp(cur_sha, expected_sha256) == 0) {
			if (sha256_out) memcpy(sha256_out, cur_sha, 65);
			return L3DS_DL_OK;
		}
	}

	char part_path[340];
	int pn = snprintf(part_path, sizeof(part_path), "%s.part", dst_path);
	if (pn < 0 || (size_t)pn >= sizeof(part_path)) {
		if (err) snprintf(err, err_cap, "destination path too long");
		return L3DS_DL_ERR;
	}

	/* Up to 2 attempts: attempt 0 may resume from existing .part; if resume
	 * gets 416 or fails size/SHA-256 verification, attempt 1 restarts cleanly
	 * from byte 0. */
	for (int attempt = 0; attempt < 2; attempt++) {
		uint64_t resume_from = 0;
		uint64_t part_sz = 0;
		if (attempt == 0 && file_nonempty(part_path, &part_sz)) {
			if (expected_size == 0 || part_sz < expected_size) {
				resume_from = part_sz;
			} else if (expected_size > 0 && part_sz == expected_size) {
				/* Complete .part left behind before rename — verify directly! */
				char psha[65];
				size_t gsz = 0;
				if (l3ds_sha256_file(part_path, psha, &gsz) == 0 &&
				    (uint64_t)gsz == expected_size &&
				    (!expected_sha256 || !*expected_sha256 ||
				     strcasecmp(psha, expected_sha256) == 0)) {
					if (atomic_promote(part_path, dst_path) != 0) {
						if (err) snprintf(err, err_cap, "rename failed");
						return L3DS_DL_ERR;
					}
					if (sha256_out) memcpy(sha256_out, psha, 65);
					return L3DS_DL_OK;
				}
				(void)remove(part_path);
			} else {
				/* Oversized stale .part */
				(void)remove(part_path);
			}
		} else if (attempt > 0) {
			(void)remove(part_path);
		}

		if (prog) {
			prog->file_done = resume_from;
			prog->file_total_b = expected_size;
		}

		L3dsHttpResult hres;
		int frc = tr->fetch(url, ca_bundle_path, part_path, resume_from,
				    cb, prog, cb_ud, &hres, tr->userdata);
		if (hres.cancelled || frc == 1) {
			if (err) snprintf(err, err_cap, "Download cancelled (partial file kept for resume)");
			return L3DS_DL_CANCELLED;
		}
		if (frc != 0) {
			if (attempt == 0 && resume_from > 0 && hres.http_status == 416) {
				/* Stale Range: delete .part and retry cleanly from 0 */
				(void)remove(part_path);
				continue;
			}
			if (err) snprintf(err, err_cap, "%s",
					  hres.error[0] ? hres.error : "HTTPS download failed");
			return L3DS_DL_ERR;
		}

		/* Verify exact size and SHA-256 of completed .part */
		char got_sha[65];
		size_t got_sz = 0;
		if (l3ds_sha256_file(part_path, got_sha, &got_sz) != 0) {
			(void)remove(part_path);
			if (err) snprintf(err, err_cap, "cannot read downloaded file for SHA-256");
			return L3DS_DL_ERR;
		}
		bool size_ok = (expected_size == 0 || (uint64_t)got_sz == expected_size);
		bool sha_ok = (!expected_sha256 || !*expected_sha256 ||
			       strcasecmp(got_sha, expected_sha256) == 0);
		if (!size_ok || !sha_ok) {
			(void)remove(part_path);
			if (attempt == 0 && resume_from > 0) {
				/* Corrupted resumed file -> clean retry from byte 0 */
				continue;
			}
			if (err) snprintf(err, err_cap,
					  !sha_ok ? "SHA-256 mismatch on downloaded file"
						  : "downloaded file size mismatch");
			return L3DS_DL_ERR;
		}

		if (atomic_promote(part_path, dst_path) != 0) {
			if (err) snprintf(err, err_cap, "cannot move verified file into place");
			return L3DS_DL_ERR;
		}
		if (sha256_out) memcpy(sha256_out, got_sha, 65);
		return L3DS_DL_OK;
	}

	if (err) snprintf(err, err_cap, "download failed after retry");
	return L3DS_DL_ERR;
}

/* =========================================================================
 * High-level Alpine Linux downloader & verifier
 * ========================================================================= */

static bool emit_phase(L3dsDlProgressCb cb, L3dsDlProgress *p, void *ud,
		       const char *phase, const char *item, int idx, int tot)
{
	p->phase = phase;
	p->item = item;
	p->file_index = idx;
	p->file_total = tot;
	if (!cb) return true;
	return cb(p, ud);
}

static uint64_t existing_img_bytes(const char *linux_dir)
{
	char p[320];
	struct stat st;
	snprintf(p, sizeof(p), "%s/%s", linux_dir, L3DS_ALPINE_IMG_REL);
	if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0)
		return (uint64_t)st.st_size;
	return 0;
}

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
				  char *err, size_t err_cap)
{
	if (!l3ds_distro_is_alpine(id)) {
		if (err) snprintf(err, err_cap, "selected distro does not require download");
		return L3DS_DL_ERR;
	}
	if (!mirror || !*mirror) mirror = L3DS_ALPINE_DEFAULT_MIRROR;
	if (!branch || !*branch) branch = L3DS_ALPINE_DEFAULT_BRANCH;
	if (!l3ds_distro_mirror_valid(mirror) || !l3ds_distro_branch_valid(branch)) {
		if (err) snprintf(err, err_cap, "invalid HTTPS mirror or Alpine branch");
		return L3DS_DL_ERR;
	}

	const L3dsDistroInfo *di = l3ds_distro_info(id);
	if (clean_retry)
		(void)l3ds_alpine_clean_stage(linux_dir);

	/* 1. Initial SD free-space check (using estimated download size) */
	uint64_t reusable = existing_img_bytes(linux_dir);
	L3dsSpaceCheck sc;
	if (l3ds_distro_check_space(sd_root, id, 0, reusable, &sc, err, err_cap) != 0)
		return L3DS_DL_ERR;

	char stage_dir[280], main_dir[320], comm_dir[320];
	snprintf(stage_dir, sizeof(stage_dir), "%s/alpine/stage", linux_dir);
	snprintf(main_dir, sizeof(main_dir), "%s/repo/main/%s", stage_dir, L3DS_ALPINE_ARCH);
	snprintf(comm_dir, sizeof(comm_dir), "%s/repo/community/%s", stage_dir, L3DS_ALPINE_ARCH);
	if (l3ds_mkdir_p(main_dir) != 0 ||
	    (di->needs_community_repo && l3ds_mkdir_p(comm_dir) != 0)) {
		if (err) snprintf(err, err_cap, "cannot create /linux/alpine/stage on SD");
		return L3DS_DL_ERR;
	}

	L3dsDlProgress prog;
	memset(&prog, 0, sizeof(prog));
	prog.overall_total = (uint64_t)di->est_dl_mb * 1024ULL * 1024ULL;

	/* 2. Download latest-releases.yaml */
	char url[320], yaml_path[320];
	if (l3ds_distro_url_releases(mirror, branch, url, sizeof(url)) != 0) {
		if (err) snprintf(err, err_cap, "failed building releases URL");
		return L3DS_DL_ERR;
	}
	snprintf(yaml_path, sizeof(yaml_path), "%s/latest-releases.yaml", stage_dir);
	(void)remove(yaml_path); /* always fetch fresh release manifest */
	if (!emit_phase(cb, &prog, cb_ud, "1/5 Fetching release list", "latest-releases.yaml", 1, 1))
		return L3DS_DL_CANCELLED;

	L3dsDlStatus st = l3ds_dl_file_with_transport(tr, url, ca_bundle_path, yaml_path,
						      0, NULL, NULL, cb, &prog, cb_ud, err, err_cap);
	if (st != L3DS_DL_OK)
		return st;

	/* Read and parse latest-releases.yaml */
	FILE *yf = fopen(yaml_path, "rb");
	if (!yf) {
		if (err) snprintf(err, err_cap, "cannot read downloaded latest-releases.yaml");
		return L3DS_DL_ERR;
	}
	fseek(yf, 0, SEEK_END);
	long ysz = ftell(yf);
	fseek(yf, 0, SEEK_SET);
	if (ysz <= 0 || ysz > 262144) {
		fclose(yf);
		if (err) snprintf(err, err_cap, "latest-releases.yaml size invalid");
		return L3DS_DL_ERR;
	}
	char *ybuf = (char *)malloc((size_t)ysz + 1u);
	if (!ybuf || fread(ybuf, 1, (size_t)ysz, yf) != (size_t)ysz) {
		free(ybuf); fclose(yf);
		if (err) snprintf(err, err_cap, "failed reading latest-releases.yaml");
		return L3DS_DL_ERR;
	}
	fclose(yf);
	ybuf[ysz] = '\0';

	L3dsAlpineRelease rel;
	if (l3ds_alpine_parse_releases_yaml(ybuf, (size_t)ysz, &rel, err, err_cap) != 0) {
		free(ybuf);
		return L3DS_DL_ERR;
	}
	free(ybuf);

	/* 3. Download & SHA-256 verify official Alpine armhf minirootfs */
	char mini_path[320];
	snprintf(mini_path, sizeof(mini_path), "%s/minirootfs.tar.gz", stage_dir);
	if (l3ds_distro_url_minirootfs(mirror, branch, rel.file, url, sizeof(url)) != 0) {
		if (err) snprintf(err, err_cap, "invalid minirootfs URL");
		return L3DS_DL_ERR;
	}
	if (!emit_phase(cb, &prog, cb_ud, "2/5 Downloading Alpine base", rel.file, 1, 1))
		return L3DS_DL_CANCELLED;

	st = l3ds_dl_file_with_transport(tr, url, ca_bundle_path, mini_path,
					 rel.size, rel.sha256, NULL, cb, &prog, cb_ud, err, err_cap);
	if (st != L3DS_DL_OK)
		return st;
	prog.overall_done += rel.size;

	/* 4. Download & RSA-verify main (and community) APKINDEX.tar.gz */
	char main_idx_path[340], comm_idx_path[340];
	char main_idx_sha[65] = {0}, comm_idx_sha[65] = {0};
	snprintf(main_idx_path, sizeof(main_idx_path), "%s/APKINDEX.tar.gz", main_dir);
	comm_idx_path[0] = '\0';

	int idx_total = di->needs_community_repo ? 2 : 1;
	if (!emit_phase(cb, &prog, cb_ud, "3/5 Fetching signed package index", "main/APKINDEX.tar.gz", 1, idx_total))
		return L3DS_DL_CANCELLED;

	if (l3ds_distro_url_apkindex(mirror, branch, "main", url, sizeof(url)) != 0)
		return L3DS_DL_ERR;
	/* Always verify cached APKINDEX signature, or download fresh */
	if (l3ds_apk_verify_index_file(main_idx_path, keys_dir, NULL, 0) != 0) {
		(void)remove(main_idx_path);
		st = l3ds_dl_file_with_transport(tr, url, ca_bundle_path, main_idx_path,
						 0, NULL, main_idx_sha, cb, &prog, cb_ud, err, err_cap);
		if (st != L3DS_DL_OK)
			return st;
		if (l3ds_apk_verify_index_file(main_idx_path, keys_dir, err, err_cap) != 0) {
			(void)remove(main_idx_path);
			return L3DS_DL_ERR;
		}
	} else {
		if (l3ds_sha256_file(main_idx_path, main_idx_sha, NULL) != 0)
			return L3DS_DL_ERR;
	}

	if (di->needs_community_repo) {
		snprintf(comm_idx_path, sizeof(comm_idx_path), "%s/APKINDEX.tar.gz", comm_dir);
		if (!emit_phase(cb, &prog, cb_ud, "3/5 Fetching signed package index",
				"community/APKINDEX.tar.gz", 2, idx_total))
			return L3DS_DL_CANCELLED;
		if (l3ds_distro_url_apkindex(mirror, branch, "community", url, sizeof(url)) != 0)
			return L3DS_DL_ERR;
		if (l3ds_apk_verify_index_file(comm_idx_path, keys_dir, NULL, 0) != 0) {
			(void)remove(comm_idx_path);
			st = l3ds_dl_file_with_transport(tr, url, ca_bundle_path, comm_idx_path,
							 0, NULL, comm_idx_sha, cb, &prog, cb_ud, err, err_cap);
			if (st != L3DS_DL_OK)
				return st;
			if (l3ds_apk_verify_index_file(comm_idx_path, keys_dir, err, err_cap) != 0) {
				(void)remove(comm_idx_path);
				return L3DS_DL_ERR;
			}
		} else {
			if (l3ds_sha256_file(comm_idx_path, comm_idx_sha, NULL) != 0)
				return L3DS_DL_ERR;
		}
	}

	/* 5. Solve package dependency closure from verified APKINDEX(es) */
	if (!emit_phase(cb, &prog, cb_ud, "4/5 Resolving dependencies", di->alpine_profile, 1, 1))
		return L3DS_DL_CANCELLED;

	L3dsApkPlan plan;
	if (l3ds_alpine_solve_deps(main_idx_path,
				   comm_idx_path[0] ? comm_idx_path : NULL,
				   mini_path, id, &plan, err, err_cap) != 0)
		return L3DS_DL_ERR;

	/* Exact SD free-space check subtracting packages already verified on SD */
	uint64_t already_pkg_bytes = 0;
	for (size_t i = 0; i < plan.count; i++) {
		char ap[512];
		snprintf(ap, sizeof(ap), "%s/repo/%s/%s/%s-%s.apk",
			 stage_dir, plan.items[i].repo, L3DS_ALPINE_ARCH,
			 plan.items[i].name, plan.items[i].ver);
		uint64_t sz = 0;
		if (file_nonempty(ap, &sz) && sz == plan.items[i].size)
			already_pkg_bytes += sz;
	}
	if (l3ds_distro_check_space(sd_root, id, plan.total_bytes,
				    reusable + already_pkg_bytes, &sc, err, err_cap) != 0) {
		l3ds_apk_plan_free(&plan);
		return L3DS_DL_ERR;
	}

	/* 6. Download & cryptographically verify every .apk package */
	prog.overall_done = rel.size;
	prog.overall_total = rel.size + plan.total_bytes;

	for (size_t i = 0; i < plan.count; i++) {
		L3dsApkPlanItem *it = &plan.items[i];
		char ap[512], label[128];
		snprintf(ap, sizeof(ap), "%s/repo/%s/%s/%s-%s.apk",
			 stage_dir, it->repo, L3DS_ALPINE_ARCH, it->name, it->ver);
		snprintf(label, sizeof(label), "%s-%s.apk", it->name, it->ver);

		if (!emit_phase(cb, &prog, cb_ud, "5/5 Downloading & verifying .apk",
				label, (int)(i + 1), (int)plan.count)) {
			l3ds_apk_plan_free(&plan);
			return L3DS_DL_CANCELLED;
		}

		/* Resume fast path: skip already-present .apk if RSA + C: + datahash verify */
		uint64_t cur_sz = 0;
		if (file_nonempty(ap, &cur_sz) && cur_sz == it->size &&
		    l3ds_apk_verify_pkg_file(ap, keys_dir, it->csum_q1,
					     it->sha256, NULL, 0) == 0) {
			prog.overall_done += it->size;
			continue;
		}

		if (l3ds_distro_url_apk(mirror, branch, it->repo, it->name, it->ver,
					url, sizeof(url)) != 0) {
			l3ds_apk_plan_free(&plan);
			if (err) snprintf(err, err_cap, "invalid package URL for %s", it->name);
			return L3DS_DL_ERR;
		}

		/* Download + full Alpine RSA/Q1/datahash check (with 1 clean retry on sig/hash fail) */
		bool pkg_ok = false;
		for (int attempt = 0; attempt < 2; attempt++) {
			if (attempt > 0) {
				char part[528];
				snprintf(part, sizeof(part), "%s.part", ap);
				(void)remove(part);
				(void)remove(ap);
			}
			uint64_t save_done = prog.overall_done;
			st = l3ds_dl_file_with_transport(tr, url, ca_bundle_path, ap,
							 it->size, NULL, NULL,
							 cb, &prog, cb_ud, err, err_cap);
			prog.overall_done = save_done;
			if (st != L3DS_DL_OK) {
				l3ds_apk_plan_free(&plan);
				return st;
			}
			if (l3ds_apk_verify_pkg_file(ap, keys_dir, it->csum_q1,
						     it->sha256, err, err_cap) == 0) {
				pkg_ok = true;
				break;
			}
			(void)remove(ap);
		}
		if (!pkg_ok) {
			l3ds_apk_plan_free(&plan);
			return L3DS_DL_ERR;
		}
		prog.overall_done += it->size;
	}

	/* 7. Atomically write stage/SHA256SUMS and stage/install.conf */
	if (l3ds_alpine_write_stage_meta(stage_dir, id, mirror, branch, &rel,
					 main_idx_sha,
					 comm_idx_sha[0] ? comm_idx_sha : NULL,
					 &plan, err, err_cap) != 0) {
		l3ds_apk_plan_free(&plan);
		return L3DS_DL_ERR;
	}

	l3ds_apk_plan_free(&plan);
	return L3DS_DL_OK;
}
