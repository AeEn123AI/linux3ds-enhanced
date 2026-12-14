/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Distro catalog, HTTPS URL builders, Alpine latest-releases.yaml parser,
 * APKv2 RSA + SHA-256 streaming verifier, streaming APKINDEX dependency
 * solver, SD free-space math, and Alpine staging metadata writer.
 */
#include "distro.h"
#include "crypto_util.h"
#include "sd_install.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <zlib.h>

#ifdef __3DS__
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#else
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#endif

/* =========================================================================
 * Distro catalog
 * ========================================================================= */

static const L3dsDistroInfo k_distros[L3DS_DISTRO_COUNT] = {
	{
		.id = L3DS_DISTRO_MINIMAL,
		.ini_key = "minimal",
		.config_distro = "minimal",
		.alpine_profile = "",
		.name = "Minimal (Buildroot)",
		.tagline = "Built-in initramfs + squashfs (works offline)",
		.hw_support = "Old 3DS & New 3DS",
		.ram_req = "128 MB+ (Desktop: N3DS 256 MB)",
		.sd_req_label = "~35 MB (bundled)",
		.dl_req_label = "0 MB (offline)",
		.img_mb = 0,
		.est_dl_mb = 0,
		.needs_network = false,
		.needs_community_repo = false,
		.n3ds_only_desktop = false,
	},
	{
		.id = L3DS_DISTRO_ALPINE_CONSOLE,
		.ini_key = "alpine-console",
		.config_distro = "alpine",
		.alpine_profile = "console",
		.name = "Alpine Linux (Console)",
		.tagline = "armhf ext4 image, apk, OpenRC, WiFi, SSH, OSK",
		.hw_support = "Old 3DS & New 3DS",
		.ram_req = "128 MB+ (~15 MB idle)",
		.sd_req_label = "~580 MB (512 MB ext4)",
		.dl_req_label = "~8 MB (HTTPS)",
		.img_mb = 512,
		.est_dl_mb = 10,
		.needs_network = true,
		.needs_community_repo = false,
		.n3ds_only_desktop = false,
	},
	{
		.id = L3DS_DISTRO_ALPINE_ICEWM,
		.ini_key = "alpine-icewm",
		.config_distro = "alpine",
		.alpine_profile = "icewm",
		.name = "Alpine Linux (IceWM)",
		.tagline = "armhf ext4 + apk + IceWM + Thunar + NetSurf",
		.hw_support = "New 3DS rec. (O3DS console)",
		.ram_req = "256 MB rec. (~28 MB idle)",
		.sd_req_label = "~1.2 GB (1024 MB ext4)",
		.dl_req_label = "~125 MB (HTTPS)",
		.img_mb = 1024,
		.est_dl_mb = 130,
		.needs_network = true,
		.needs_community_repo = true,
		.n3ds_only_desktop = true,
	},
	{
		.id = L3DS_DISTRO_ALPINE_XFCE,
		.ini_key = "alpine-xfce",
		.config_distro = "alpine",
		.alpine_profile = "xfce",
		.name = "Alpine Linux (XFCE)",
		.tagline = "armhf ext4 + apk + Xfce 4.20 + Thunar + NetSurf",
		.hw_support = "New 3DS / New 2DS only",
		.ram_req = "256 MB (~39 MB idle)",
		.sd_req_label = "~1.2 GB (1024 MB ext4)",
		.dl_req_label = "~128 MB (HTTPS)",
		.img_mb = 1024,
		.est_dl_mb = 135,
		.needs_network = true,
		.needs_community_repo = true,
		.n3ds_only_desktop = true,
	},
};

const L3dsDistroInfo *l3ds_distro_info(L3dsDistroId id)
{
	if ((unsigned)id >= (unsigned)L3DS_DISTRO_COUNT)
		return &k_distros[L3DS_DISTRO_MINIMAL];
	return &k_distros[id];
}

L3dsDistroId l3ds_distro_parse(const char *s)
{
	if (!s || !*s)
		return L3DS_DISTRO_MINIMAL;
	if (strcasecmp(s, "alpine-console") == 0 || strcasecmp(s, "alpine") == 0 ||
	    strcasecmp(s, "console") == 0)
		return L3DS_DISTRO_ALPINE_CONSOLE;
	if (strcasecmp(s, "alpine-icewm") == 0 || strcasecmp(s, "icewm") == 0)
		return L3DS_DISTRO_ALPINE_ICEWM;
	if (strcasecmp(s, "alpine-xfce") == 0 || strcasecmp(s, "xfce") == 0)
		return L3DS_DISTRO_ALPINE_XFCE;
	return L3DS_DISTRO_MINIMAL;
}

bool l3ds_distro_is_alpine(L3dsDistroId id)
{
	return id == L3DS_DISTRO_ALPINE_CONSOLE ||
	       id == L3DS_DISTRO_ALPINE_ICEWM ||
	       id == L3DS_DISTRO_ALPINE_XFCE;
}

/* =========================================================================
 * Validation & HTTPS URL building
 * ========================================================================= */

bool l3ds_distro_mirror_valid(const char *mirror)
{
	if (!mirror || strncmp(mirror, "https://", 8) != 0)
		return false;
	const char *host = mirror + 8;
	if (*host == '\0' || *host == '/')
		return false;
	if (strstr(mirror, "..") != NULL)
		return false;
	for (const unsigned char *p = (const unsigned char *)mirror; *p; p++) {
		if (*p <= 0x20u || *p >= 0x7Fu || *p == '\\' || *p == '"' || *p == '\'' || *p == '?')
			return false;
	}
	return strlen(mirror) < 192;
}

bool l3ds_distro_branch_valid(const char *branch)
{
	if (!branch || branch[0] != 'v' || !isdigit((unsigned char)branch[1]))
		return false;
	bool saw_dot = false;
	size_t len = strlen(branch);
	if (len < 4 || len > 16)
		return false;
	for (size_t i = 1; i < len; i++) {
		unsigned char c = (unsigned char)branch[i];
		if (c == '.') {
			if (saw_dot || i + 1 >= len || !isdigit((unsigned char)branch[i + 1]))
				return false;
			saw_dot = true;
		} else if (!isdigit(c)) {
			return false;
		}
	}
	return saw_dot;
}

bool l3ds_distro_filename_safe(const char *name)
{
	if (!name || !*name || name[0] == '.')
		return false;
	if (strstr(name, "..") != NULL)
		return false;
	size_t len = strlen(name);
	if (len > 120)
		return false;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if (isalnum(c) || c == '.' || c == '-' || c == '_' || c == '+' || c == '@')
			continue;
		return false;
	}
	return true;
}

static bool repo_valid(const char *repo)
{
	return repo && (strcmp(repo, "main") == 0 || strcmp(repo, "community") == 0);
}

static void strip_trailing_slash(const char *in, char *out, size_t cap)
{
	size_t n = strlen(in);
	while (n > 8 && in[n - 1] == '/')
		n--;
	if (n >= cap)
		n = cap - 1;
	memcpy(out, in, n);
	out[n] = '\0';
}

int l3ds_distro_url_releases(const char *mirror, const char *branch,
			     char *out, size_t out_cap)
{
	if (!out || out_cap < 32 || !l3ds_distro_mirror_valid(mirror) ||
	    !l3ds_distro_branch_valid(branch))
		return -1;
	char base[200];
	strip_trailing_slash(mirror, base, sizeof(base));
	int n = snprintf(out, out_cap, "%s/%s/releases/%s/latest-releases.yaml",
			 base, branch, L3DS_ALPINE_ARCH);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

int l3ds_distro_url_minirootfs(const char *mirror, const char *branch,
			       const char *filename, char *out, size_t out_cap)
{
	if (!out || out_cap < 32 || !l3ds_distro_mirror_valid(mirror) ||
	    !l3ds_distro_branch_valid(branch) || !l3ds_distro_filename_safe(filename))
		return -1;
	size_t fl = strlen(filename);
	if (fl < 10 || strcmp(filename + fl - 7, ".tar.gz") != 0)
		return -1;
	char base[200];
	strip_trailing_slash(mirror, base, sizeof(base));
	int n = snprintf(out, out_cap, "%s/%s/releases/%s/%s",
			 base, branch, L3DS_ALPINE_ARCH, filename);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

int l3ds_distro_url_apkindex(const char *mirror, const char *branch,
			     const char *repo, char *out, size_t out_cap)
{
	if (!out || out_cap < 32 || !l3ds_distro_mirror_valid(mirror) ||
	    !l3ds_distro_branch_valid(branch) || !repo_valid(repo))
		return -1;
	char base[200];
	strip_trailing_slash(mirror, base, sizeof(base));
	int n = snprintf(out, out_cap, "%s/%s/%s/%s/APKINDEX.tar.gz",
			 base, branch, repo, L3DS_ALPINE_ARCH);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

int l3ds_distro_url_apk(const char *mirror, const char *branch,
			const char *repo, const char *pkg, const char *ver,
			char *out, size_t out_cap)
{
	if (!out || out_cap < 32 || !l3ds_distro_mirror_valid(mirror) ||
	    !l3ds_distro_branch_valid(branch) || !repo_valid(repo) ||
	    !l3ds_distro_filename_safe(pkg) || !l3ds_distro_filename_safe(ver))
		return -1;
	char base[200];
	strip_trailing_slash(mirror, base, sizeof(base));
	int n = snprintf(out, out_cap, "%s/%s/%s/%s/%s-%s.apk",
			 base, branch, repo, L3DS_ALPINE_ARCH, pkg, ver);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

/* =========================================================================
 * latest-releases.yaml parser
 * ========================================================================= */

static bool is_hex64(const char *s)
{
	if (!s || strlen(s) != 64)
		return false;
	for (size_t i = 0; i < 64; i++) {
		if (!isxdigit((unsigned char)s[i]))
			return false;
	}
	return true;
}

static char *trim_inplace(char *s)
{
	while (*s && isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = '\0';
	return s;
}

static void unquote_inplace(char *s)
{
	size_t n = strlen(s);
	if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
		       (s[0] == '\'' && s[n - 1] == '\''))) {
		memmove(s, s + 1, n - 2);
		s[n - 2] = '\0';
	}
}

static bool commit_release_entry(const char *flavor, const char *arch,
				 const L3dsAlpineRelease *cur,
				 L3dsAlpineRelease *out)
{
	if (strcmp(flavor, "alpine-minirootfs") != 0 ||
	    strcmp(arch, L3DS_ALPINE_ARCH) != 0)
		return false;
	if (!l3ds_distro_filename_safe(cur->file) ||
	    strncmp(cur->file, "alpine-minirootfs-", 18) != 0 ||
	    !is_hex64(cur->sha256) ||
	    cur->size < 512u * 1024u || cur->size > 64u * 1024u * 1024u)
		return false;
	size_t fl = strlen(cur->file);
	if (fl < 10 || strcmp(cur->file + fl - 7, ".tar.gz") != 0)
		return false;
	*out = *cur;
	for (size_t i = 0; i < 64; i++)
		out->sha256[i] = (char)tolower((unsigned char)out->sha256[i]);
	return true;
}

int l3ds_alpine_parse_releases_yaml(const char *yaml, size_t yaml_len,
				    L3dsAlpineRelease *out,
				    char *err, size_t err_cap)
{
	if (!yaml || yaml_len == 0 || !out) {
		if (err) snprintf(err, err_cap, "empty latest-releases.yaml");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	L3dsAlpineRelease cur;
	memset(&cur, 0, sizeof(cur));
	char flavor[64] = {0};
	char arch[32] = {0};
	bool in_desc = false;

	size_t pos = 0;
	while (pos < yaml_len) {
		size_t eol = pos;
		while (eol < yaml_len && yaml[eol] != '\n')
			eol++;
		size_t llen = eol - pos;
		if (llen > 0 && yaml[pos + llen - 1] == '\r')
			llen--;

		char line[256];
		size_t cp = llen < sizeof(line) - 1 ? llen : sizeof(line) - 1;
		memcpy(line, yaml + pos, cp);
		line[cp] = '\0';
		pos = (eol < yaml_len) ? (eol + 1) : yaml_len;

		/* New YAML list entry starts with "-" at column 0 */
		if (line[0] == '-' && (line[1] == '\0' || line[1] == ' ')) {
			if (commit_release_entry(flavor, arch, &cur, out))
				return 0;
			memset(&cur, 0, sizeof(cur));
			flavor[0] = '\0';
			arch[0] = '\0';
			in_desc = false;
			continue;
		}
		if (in_desc) {
			/* Multiline desc block is indented >= 4 spaces */
			if (line[0] == ' ' && line[1] == ' ' && line[2] == ' ' && line[3] == ' ')
				continue;
			in_desc = false;
		}
		if (line[0] != ' ' || line[1] != ' ' || line[2] == ' ')
			continue;

		char *p = trim_inplace(line);
		char *colon = strchr(p, ':');
		if (!colon)
			continue;
		*colon = '\0';
		char *k = trim_inplace(p);
		char *v = trim_inplace(colon + 1);
		unquote_inplace(v);

		if (strcmp(k, "desc") == 0 && strcmp(v, "|") == 0) {
			in_desc = true;
		} else if (strcmp(k, "flavor") == 0) {
			snprintf(flavor, sizeof(flavor), "%s", v);
		} else if (strcmp(k, "arch") == 0) {
			snprintf(arch, sizeof(arch), "%s", v);
		} else if (strcmp(k, "version") == 0) {
			snprintf(cur.version, sizeof(cur.version), "%s", v);
		} else if (strcmp(k, "file") == 0) {
			snprintf(cur.file, sizeof(cur.file), "%s", v);
		} else if (strcmp(k, "sha256") == 0) {
			snprintf(cur.sha256, sizeof(cur.sha256), "%s", v);
		} else if (strcmp(k, "size") == 0) {
			char *endp = NULL;
			unsigned long long sz = strtoull(v, &endp, 10);
			if (endp && *endp == '\0')
				cur.size = (uint64_t)sz;
		}
	}

	if (commit_release_entry(flavor, arch, &cur, out))
		return 0;

	if (err) snprintf(err, err_cap, "no valid alpine-minirootfs armhf entry in YAML");
	return -1;
}

/* =========================================================================
 * SD free space checks
 * ========================================================================= */

int l3ds_sd_stat_space(const char *sd_path, uint64_t *free_bytes, uint64_t *total_bytes)
{
	if (!sd_path || !*sd_path)
		return -1;
	char probe[128];
	size_t n = strlen(sd_path);
	if (n >= sizeof(probe) - 2)
		return -1;
	memcpy(probe, sd_path, n + 1);
	/* Ensure "sdmc:" becomes "sdmc:/" for statvfs on 3DS */
	if (n > 0 && probe[n - 1] == ':') {
		probe[n] = '/';
		probe[n + 1] = '\0';
	}
	struct statvfs st;
	if (statvfs(probe, &st) != 0)
		return -1;
	uint64_t bsz = (uint64_t)(st.f_frsize ? st.f_frsize : st.f_bsize);
	if (free_bytes)
		*free_bytes = bsz * (uint64_t)st.f_bavail;
	if (total_bytes)
		*total_bytes = bsz * (uint64_t)st.f_blocks;
	return 0;
}

bool l3ds_distro_calc_space(uint64_t free_bytes, uint32_t img_mb,
			    uint64_t download_bytes, uint64_t already_on_sd_bytes,
			    uint64_t *needed_bytes_out)
{
	if (img_mb > L3DS_ALPINE_MAX_IMG_MB) {
		if (needed_bytes_out) *needed_bytes_out = UINT64_MAX;
		return false;
	}
	uint64_t img_bytes = (uint64_t)img_mb * 1024ULL * 1024ULL;
	uint64_t headroom = (uint64_t)L3DS_SD_HEADROOM_MB * 1024ULL * 1024ULL;
	uint64_t gross = img_bytes + download_bytes + headroom;
	uint64_t net = (gross > already_on_sd_bytes) ? (gross - already_on_sd_bytes) : 0ULL;
	if (needed_bytes_out)
		*needed_bytes_out = net;
	return free_bytes >= net;
}

int l3ds_distro_check_space(const char *sd_path, L3dsDistroId id,
			    uint64_t exact_dl_bytes, uint64_t already_on_sd_bytes,
			    L3dsSpaceCheck *out, char *err, size_t err_cap)
{
	const L3dsDistroInfo *di = l3ds_distro_info(id);
	L3dsSpaceCheck local;
	if (!out) out = &local;
	memset(out, 0, sizeof(*out));

	if (l3ds_sd_stat_space(sd_path, &out->free_bytes, &out->total_bytes) != 0) {
		if (err) snprintf(err, err_cap, "cannot query SD free space (%s)", strerror(errno));
		return -1;
	}
	uint64_t dl = exact_dl_bytes ? exact_dl_bytes : ((uint64_t)di->est_dl_mb * 1024ULL * 1024ULL);
	out->enough = l3ds_distro_calc_space(out->free_bytes, di->img_mb, dl,
					     already_on_sd_bytes, &out->needed_bytes);
	if (!out->enough) {
		if (err) {
			unsigned need_mb = (unsigned)((out->needed_bytes + (1024ULL * 1024ULL - 1ULL)) /
						      (1024ULL * 1024ULL));
			unsigned have_mb = (unsigned)(out->free_bytes / (1024ULL * 1024ULL));
			snprintf(err, err_cap,
				 "Not enough SD free space: need %u MB, only %u MB free",
				 need_mb, have_mb);
		}
		return -1;
	}
	return 0;
}

/* =========================================================================
 * Base64 encoder (for Alpine Q1 SHA-1 checksums) & tar helpers
 * ========================================================================= */

static void base64_encode(const uint8_t *in, size_t len, char *out)
{
	static const char tbl[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t o = 0;
	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1 < len) v |= (uint32_t)in[i + 1] << 8;
		if (i + 2 < len) v |= (uint32_t)in[i + 2];
		out[o++] = tbl[(v >> 18) & 63u];
		out[o++] = tbl[(v >> 12) & 63u];
		out[o++] = (i + 1 < len) ? tbl[(v >> 6) & 63u] : '=';
		out[o++] = (i + 2 < len) ? tbl[v & 63u] : '=';
	}
	out[o] = '\0';
}

static size_t parse_tar_octal(const uint8_t *hdr, size_t len)
{
	size_t v = 0;
	for (size_t i = 0; i < len; i++) {
		if (hdr[i] == 0 || hdr[i] == ' ') {
			if (v > 0) break;
			continue;
		}
		if (hdr[i] < '0' || hdr[i] > '7')
			return 0;
		v = (v << 3) | (size_t)(hdr[i] - '0');
	}
	return v;
}

/* Find a named entry inside an uncompressed tar buffer. Returns 0 if found. */
static int tar_find_entry(const uint8_t *tar, size_t tar_len,
			  const char *want_prefix, bool exact,
			  char *found_name, size_t name_cap,
			  const uint8_t **data_out, size_t *size_out)
{
	size_t off = 0;
	while (off + 512 <= tar_len) {
		const uint8_t *hdr = tar + off;
		/* Zero block signals end-of-archive */
		bool all_zero = true;
		for (size_t i = 0; i < 512; i++) {
			if (hdr[i] != 0) { all_zero = false; break; }
		}
		if (all_zero)
			break;

		char name[256];
		size_t nl = 0;
		/* Check USTAR prefix field at offset 345 (155 bytes) */
		if (hdr[345] != '\0') {
			size_t pl = strnlen((const char *)(hdr + 345), 155);
			if (pl + 2 < sizeof(name)) {
				memcpy(name, hdr + 345, pl);
				name[pl++] = '/';
				nl = pl;
			}
		}
		size_t bl = strnlen((const char *)hdr, 100);
		if (nl + bl >= sizeof(name))
			bl = sizeof(name) - 1 - nl;
		memcpy(name + nl, hdr, bl);
		name[nl + bl] = '\0';

		size_t fsz = parse_tar_octal(hdr + 124, 12);
		char typeflag = (char)hdr[156];
		size_t data_off = off + 512;
		size_t blocks = (fsz + 511u) / 512u;
		size_t next_off = data_off + blocks * 512u;
		if (next_off > tar_len || next_off < data_off)
			return -1;

		/* Skip PAX extended header records ('x', 'g') */
		if (typeflag == '0' || typeflag == '\0') {
			const char *cmp = name;
			if (strncmp(cmp, "./", 2) == 0)
				cmp += 2;
			bool match = exact ? (strcmp(cmp, want_prefix) == 0)
					   : (strncmp(cmp, want_prefix, strlen(want_prefix)) == 0);
			if (match) {
				if (found_name && name_cap > 0)
					snprintf(found_name, name_cap, "%s", cmp);
				if (data_out) *data_out = tar + data_off;
				if (size_out) *size_out = fsz;
				return 0;
			}
		}
		off = next_off;
	}
	return -1;
}

/* =========================================================================
 * RSA PKCS#1 v1.5 signature verification (mbedTLS on 3DS, OpenSSL on host)
 * ========================================================================= */

static int verify_rsa_sig(const char *pubkey_path, bool is_sha256,
			  const uint8_t *digest, size_t digest_len,
			  const uint8_t *sig, size_t sig_len,
			  char *err, size_t err_cap)
{
#ifdef __3DS__
	mbedtls_pk_context pk;
	mbedtls_pk_init(&pk);
	int rc = mbedtls_pk_parse_public_keyfile(&pk, pubkey_path);
	if (rc != 0) {
		mbedtls_pk_free(&pk);
		if (err) snprintf(err, err_cap, "cannot load public key %s (-0x%X)",
				  pubkey_path, (unsigned)(-rc));
		return -1;
	}
	mbedtls_md_type_t md = is_sha256 ? MBEDTLS_MD_SHA256 : MBEDTLS_MD_SHA1;
	rc = mbedtls_pk_verify(&pk, md, digest, digest_len, sig, sig_len);
	mbedtls_pk_free(&pk);
	if (rc != 0) {
		if (err) snprintf(err, err_cap, "RSA signature verification failed (-0x%X)",
				  (unsigned)(-rc));
		return -1;
	}
	return 0;
#else
	FILE *kf = fopen(pubkey_path, "rb");
	if (!kf) {
		if (err) snprintf(err, err_cap, "cannot open public key %s", pubkey_path);
		return -1;
	}
	EVP_PKEY *pkey = PEM_read_PUBKEY(kf, NULL, NULL, NULL);
	fclose(kf);
	if (!pkey) {
		if (err) snprintf(err, err_cap, "invalid PEM public key %s", pubkey_path);
		return -1;
	}
	EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(pkey, NULL);
	int ok = 0;
	if (ctx &&
	    EVP_PKEY_verify_init(ctx) > 0 &&
	    EVP_PKEY_CTX_set_rsa_padding(ctx, RSA_PKCS1_PADDING) > 0 &&
	    EVP_PKEY_CTX_set_signature_md(ctx, is_sha256 ? EVP_sha256() : EVP_sha1()) > 0 &&
	    EVP_PKEY_verify(ctx, sig, sig_len, digest, digest_len) == 1) {
		ok = 1;
	}
	EVP_PKEY_CTX_free(ctx);
	EVP_PKEY_free(pkey);
	if (!ok) {
		if (err) snprintf(err, err_cap, "RSA signature verification failed");
		return -1;
	}
	return 0;
#endif
}

/* =========================================================================
 * Streaming APKv2 verifier (works for both APKINDEX.tar.gz and *.apk)
 * ========================================================================= */

/* Stream one gzip member from `f`, advancing `leftover` ring as needed,
 * hashing its exact compressed bytes into sha1/sha256/file_sha256, and
 * optionally capturing up to `out_cap` decompressed bytes. */
typedef struct {
	FILE *f;
	uint8_t buf[32768];
	size_t pos;
	size_t len;
	bool eof;
	L3dsSha256Ctx file_sha;
} ApkReader;

static size_t apk_reader_fill(ApkReader *r)
{
	if (r->pos < r->len)
		return r->len - r->pos;
	if (r->eof)
		return 0;
	size_t n = fread(r->buf, 1, sizeof(r->buf), r->f);
	if (n == 0) {
		r->eof = true;
		return 0;
	}
	l3ds_sha256_update(&r->file_sha, r->buf, n);
	r->pos = 0;
	r->len = n;
	return n;
}

typedef struct {
	uint8_t *raw;
	size_t len;
	size_t cap;
	bool collect;
	/* SHA-1 incremental over compressed stream bytes */
	uint8_t sha1_out[20];
	uint8_t sha256_out[32];
	uint64_t comp_len;
} StreamResult;

/* Minimal incremental SHA-1 using crypto_util's l3ds_sha1 or simple chunking:
 * since Stream 1 of an .apk is <10 KB and Stream 1 of APKINDEX is ~2 MB, we
 * implement a tiny 60-line streaming SHA-1 right here so we never need to hold
 * compressed Stream 1 in RAM. */
typedef struct {
	uint32_t h[5];
	uint64_t bitlen;
	uint8_t buf[64];
	size_t buflen;
} Sha1Ctx;

static inline uint32_t rol32(uint32_t v, unsigned n) { return (v << n) | (v >> (32u - n)); }

static void sha1_block(Sha1Ctx *c, const uint8_t blk[64])
{
	uint32_t w[80];
	for (int i = 0; i < 16; i++)
		w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
		       ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
	for (int i = 16; i < 80; i++)
		w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
	for (int i = 0; i < 80; i++) {
		uint32_t f, k;
		if (i < 20)      { f = (b & cc) | ((~b) & d); k = 0x5A827999u; }
		else if (i < 40) { f = b ^ cc ^ d;            k = 0x6ED9EBA1u; }
		else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; }
		else             { f = b ^ cc ^ d;            k = 0xCA62C1D6u; }
		uint32_t t = rol32(a, 5) + f + e + k + w[i];
		e = d; d = cc; cc = rol32(b, 30); b = a; a = t;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_init(Sha1Ctx *c)
{
	c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu;
	c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u;
	c->bitlen = 0; c->buflen = 0;
}

static void sha1_update(Sha1Ctx *c, const uint8_t *d, size_t n)
{
	while (n > 0) {
		size_t take = 64u - c->buflen;
		if (take > n) take = n;
		memcpy(c->buf + c->buflen, d, take);
		c->buflen += take;
		c->bitlen += (uint64_t)take * 8u;
		d += take; n -= take;
		if (c->buflen == 64u) {
			sha1_block(c, c->buf);
			c->buflen = 0;
		}
	}
}

static void sha1_final(Sha1Ctx *c, uint8_t out[20])
{
	c->buf[c->buflen++] = 0x80u;
	if (c->buflen > 56u) {
		memset(c->buf + c->buflen, 0, 64u - c->buflen);
		sha1_block(c, c->buf);
		c->buflen = 0;
	}
	memset(c->buf + c->buflen, 0, 56u - c->buflen);
	for (int i = 0; i < 8; i++)
		c->buf[56 + i] = (uint8_t)(c->bitlen >> (56 - i * 8));
	sha1_block(c, c->buf);
	for (int i = 0; i < 5; i++) {
		out[i * 4 + 0] = (uint8_t)(c->h[i] >> 24);
		out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
		out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
		out[i * 4 + 3] = (uint8_t)(c->h[i]);
	}
}

static int read_one_gzip_stream(ApkReader *r, bool collect_decomp, size_t max_decomp,
				StreamResult *sr)
{
	memset(sr, 0, sizeof(*sr));
	sr->collect = collect_decomp;

	z_stream zs;
	memset(&zs, 0, sizeof(zs));
	if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK)
		return -1;

	Sha1Ctx s1;
	L3dsSha256Ctx s256;
	sha1_init(&s1);
	l3ds_sha256_init(&s256);

	uint8_t discard[16384];
	int ret = Z_OK;
	while (ret != Z_STREAM_END) {
		if (zs.avail_in == 0) {
			if (apk_reader_fill(r) == 0) {
				inflateEnd(&zs);
				free(sr->raw);
				sr->raw = NULL;
				return -1;
			}
			zs.next_in = r->buf + r->pos;
			zs.avail_in = (uInt)(r->len - r->pos);
		}
		const uint8_t *in_start = zs.next_in;
		uInt avail_before = zs.avail_in;

		if (collect_decomp) {
			if (sr->len + 8192u > sr->cap) {
				size_t ncap = sr->cap ? sr->cap * 2u : 16384u;
				if (ncap > max_decomp)
					ncap = max_decomp;
				if (sr->len >= ncap) {
					inflateEnd(&zs);
					free(sr->raw);
					sr->raw = NULL;
					return -1;
				}
				uint8_t *nb = (uint8_t *)realloc(sr->raw, ncap);
				if (!nb) {
					inflateEnd(&zs);
					free(sr->raw);
					sr->raw = NULL;
					return -1;
				}
				sr->raw = nb;
				sr->cap = ncap;
			}
			zs.next_out = sr->raw + sr->len;
			zs.avail_out = (uInt)(sr->cap - sr->len);
			ret = inflate(&zs, Z_NO_FLUSH);
			sr->len = sr->cap - zs.avail_out;
		} else {
			zs.next_out = discard;
			zs.avail_out = sizeof(discard);
			ret = inflate(&zs, Z_NO_FLUSH);
		}

		size_t consumed = (size_t)(avail_before - zs.avail_in);
		if (consumed > 0) {
			sha1_update(&s1, in_start, consumed);
			l3ds_sha256_update(&s256, in_start, consumed);
			r->pos += consumed;
			sr->comp_len += consumed;
		}
		if (ret != Z_OK && ret != Z_STREAM_END) {
			inflateEnd(&zs);
			free(sr->raw);
			sr->raw = NULL;
			return -1;
		}
	}

	inflateEnd(&zs);
	sha1_final(&s1, sr->sha1_out);
	l3ds_sha256_final(&s256, sr->sha256_out);
	return 0;
}

static int verify_sig_stream(const StreamResult *s0, const StreamResult *s1,
			     const char *keys_dir, char *err, size_t err_cap)
{
	char signame[256] = {0};
	const uint8_t *sig = NULL;
	size_t sig_len = 0;
	if (tar_find_entry(s0->raw, s0->len, ".SIGN.RSA", false,
			   signame, sizeof(signame), &sig, &sig_len) != 0) {
		if (err) snprintf(err, err_cap, "missing .SIGN.RSA* signature in APK stream 0");
		return -1;
	}

	bool is_sha256 = false;
	const char *keyname = NULL;
	if (strncmp(signame, ".SIGN.RSA256.", 13) == 0) {
		is_sha256 = true;
		keyname = signame + 13;
	} else if (strncmp(signame, ".SIGN.RSA.", 10) == 0) {
		is_sha256 = false;
		keyname = signame + 10;
	} else {
		if (err) snprintf(err, err_cap, "unsupported APK signature algorithm: %s", signame);
		return -1;
	}

	size_t kl = strlen(keyname);
	if (!l3ds_distro_filename_safe(keyname) || kl < 9 ||
	    strcmp(keyname + kl - 8, ".rsa.pub") != 0) {
		if (err) snprintf(err, err_cap, "unsafe APK signing key name: %s", keyname);
		return -1;
	}
	if (sig_len < 128 || sig_len > 1024) {
		if (err) snprintf(err, err_cap, "invalid RSA signature length (%zu)", sig_len);
		return -1;
	}

	char keypath[320];
	snprintf(keypath, sizeof(keypath), "%s/%s", keys_dir, keyname);
	return verify_rsa_sig(keypath, is_sha256,
			      is_sha256 ? s1->sha256_out : s1->sha1_out,
			      is_sha256 ? 32u : 20u,
			      sig, sig_len, err, err_cap);
}

int l3ds_apk_verify_index_file(const char *index_path, const char *keys_dir,
			       char *err, size_t err_cap)
{
	if (!index_path || !keys_dir)
		return -1;
	FILE *f = fopen(index_path, "rb");
	if (!f) {
		if (err) snprintf(err, err_cap, "cannot open %s", index_path);
		return -1;
	}

	ApkReader *r = (ApkReader *)calloc(1, sizeof(*r));
	if (!r) { fclose(f); return -1; }
	r->f = f;
	l3ds_sha256_init(&r->file_sha);

	StreamResult s0, s1;
	memset(&s0, 0, sizeof(s0));
	memset(&s1, 0, sizeof(s1));

	int rc = -1;
	if (read_one_gzip_stream(r, true, 65536u, &s0) != 0) {
		if (err) snprintf(err, err_cap, "corrupt APKINDEX signature stream");
		goto out;
	}
	if (read_one_gzip_stream(r, false, 0, &s1) != 0) {
		if (err) snprintf(err, err_cap, "corrupt APKINDEX data stream");
		goto out;
	}
	/* Reject trailing garbage after stream 1 */
	if (apk_reader_fill(r) != 0) {
		if (err) snprintf(err, err_cap, "unexpected trailing bytes in APKINDEX.tar.gz");
		goto out;
	}
	rc = verify_sig_stream(&s0, &s1, keys_dir, err, err_cap);

out:
	free(s0.raw);
	free(s1.raw);
	free(r);
	fclose(f);
	return rc;
}

int l3ds_apk_verify_pkg_file(const char *apk_path, const char *keys_dir,
			     const char *expected_csum_q1,
			     char file_sha256_out[65],
			     char *err, size_t err_cap)
{
	if (!apk_path || !keys_dir)
		return -1;
	FILE *f = fopen(apk_path, "rb");
	if (!f) {
		if (err) snprintf(err, err_cap, "cannot open %s", apk_path);
		return -1;
	}

	ApkReader *r = (ApkReader *)calloc(1, sizeof(*r));
	if (!r) { fclose(f); return -1; }
	r->f = f;
	l3ds_sha256_init(&r->file_sha);

	StreamResult s0, s1;
	memset(&s0, 0, sizeof(s0));
	memset(&s1, 0, sizeof(s1));
	int rc = -1;

	/* Stream 0: RSA signature tar */
	if (read_one_gzip_stream(r, true, 65536u, &s0) != 0) {
		if (err) snprintf(err, err_cap, "corrupt APK signature stream");
		goto out;
	}
	/* Stream 1: control tar (.PKGINFO, scripts) */
	if (read_one_gzip_stream(r, true, 262144u, &s1) != 0) {
		if (err) snprintf(err, err_cap, "corrupt APK control stream");
		goto out;
	}
	/* 1. Verify RSA signature over Stream 1 compressed bytes */
	if (verify_sig_stream(&s0, &s1, keys_dir, err, err_cap) != 0)
		goto out;

	/* 2. Verify APKINDEX Q1 control checksum if supplied */
	if (expected_csum_q1 && *expected_csum_q1) {
		char got_q1[36] = "Q1";
		base64_encode(s1.sha1_out, 20u, got_q1 + 2);
		if (strcmp(got_q1, expected_csum_q1) != 0) {
			if (err) snprintf(err, err_cap, "APK control checksum mismatch");
			goto out;
		}
	}

	/* 3. Extract datahash from .PKGINFO */
	const uint8_t *pi = NULL;
	size_t pi_len = 0;
	if (tar_find_entry(s1.raw, s1.len, ".PKGINFO", true,
			   NULL, 0, &pi, &pi_len) != 0) {
		if (err) snprintf(err, err_cap, "APK missing .PKGINFO");
		goto out;
	}
	char expected_datahash[65] = {0};
	{
		size_t pos = 0;
		while (pos < pi_len) {
			size_t eol = pos;
			while (eol < pi_len && pi[eol] != '\n')
				eol++;
			size_t ll = eol - pos;
			if (ll > 11 && memcmp(pi + pos, "datahash = ", 11) == 0) {
				size_t hl = ll - 11;
				while (hl > 0 && (pi[pos + 11 + hl - 1] == '\r' ||
						  pi[pos + 11 + hl - 1] == ' '))
					hl--;
				if (hl == 64) {
					memcpy(expected_datahash, pi + pos + 11, 64);
					expected_datahash[64] = '\0';
					break;
				}
			}
			pos = (eol < pi_len) ? (eol + 1) : pi_len;
		}
	}
	if (!is_hex64(expected_datahash)) {
		if (err) snprintf(err, err_cap, "APK .PKGINFO missing valid datahash");
		goto out;
	}

	/* 4. Hash remaining raw bytes of Stream 2 (data tar.gz) without decompressing */
	L3dsSha256Ctx data_sha;
	l3ds_sha256_init(&data_sha);
	uint64_t s2_len = 0;
	while (apk_reader_fill(r) > 0) {
		size_t avail = r->len - r->pos;
		l3ds_sha256_update(&data_sha, r->buf + r->pos, avail);
		s2_len += avail;
		r->pos = r->len;
	}
	if (s2_len == 0) {
		if (err) snprintf(err, err_cap, "APK missing data stream");
		goto out;
	}
	uint8_t ddig[32];
	char got_datahash[65];
	l3ds_sha256_final(&data_sha, ddig);
	l3ds_hex_encode(ddig, 32u, got_datahash);
	if (strcasecmp(got_datahash, expected_datahash) != 0) {
		if (err) snprintf(err, err_cap, "APK datahash mismatch (corrupt payload)");
		goto out;
	}

	if (file_sha256_out) {
		uint8_t fdig[32];
		l3ds_sha256_final(&r->file_sha, fdig);
		l3ds_hex_encode(fdig, 32u, file_sha256_out);
	}
	rc = 0;

out:
	free(s0.raw);
	free(s1.raw);
	free(r);
	fclose(f);
	return rc;
}

/* =========================================================================
 * Profile package lists & streaming APKINDEX dependency solver
 * ========================================================================= */

static const char *const k_roots_console[] = {
	"openrc", "busybox-openrc",
	"wpa_supplicant", "iw", "wireless-regdb",
	"dropbear", "dropbear-openrc",
	"ca-certificates", "e2fsprogs",
	NULL
};

static const char *const k_roots_icewm[] = {
	"openrc", "busybox-openrc",
	"wpa_supplicant", "iw", "wireless-regdb",
	"dropbear", "dropbear-openrc",
	"ca-certificates", "e2fsprogs",
	"xvfb", "xkbcomp", "xprop", "dbus", "dbus-x11",
	"icewm", "xterm", "font-dejavu",
	"gtk+3.0", "thunar", "hicolor-icon-theme",
	"libxtst", "libxdamage", "libxfixes",
	"netsurf",
	NULL
};

static const char *const k_roots_xfce[] = {
	"openrc", "busybox-openrc",
	"wpa_supplicant", "iw", "wireless-regdb",
	"dropbear", "dropbear-openrc",
	"ca-certificates", "e2fsprogs",
	"xvfb", "xkbcomp", "xprop", "dbus", "dbus-x11",
	"xfwm4", "xfce4-panel", "xfdesktop", "xfce4-settings",
	"thunar", "xterm", "font-dejavu", "adwaita-icon-theme",
	"libxtst", "libxdamage", "libxfixes",
	"netsurf",
	NULL
};

const char *const *l3ds_alpine_profile_roots(L3dsDistroId id, size_t *count_out)
{
	const char *const *arr = k_roots_console;
	if (id == L3DS_DISTRO_ALPINE_ICEWM)
		arr = k_roots_icewm;
	else if (id == L3DS_DISTRO_ALPINE_XFCE)
		arr = k_roots_xfce;
	if (count_out) {
		size_t n = 0;
		while (arr[n]) n++;
		*count_out = n;
	}
	return arr;
}

void l3ds_apk_plan_free(L3dsApkPlan *plan)
{
	if (!plan) return;
	free(plan->items);
	memset(plan, 0, sizeof(*plan));
}

/* Compact string arena + indexed APKINDEX store (~5 MB RAM for all 25k pkgs) */
typedef struct {
	char *data;
	size_t used;
	size_t cap;
} StrArena;

static uint32_t arena_put(StrArena *a, const char *s, size_t len)
{
	if (a->used + len + 1u > a->cap) {
		size_t ncap = a->cap ? a->cap * 2u : (1024u * 1024u);
		while (ncap < a->used + len + 1u)
			ncap *= 2u;
		char *nd = (char *)realloc(a->data, ncap);
		if (!nd)
			return UINT32_MAX;
		a->data = nd;
		a->cap = ncap;
	}
	uint32_t off = (uint32_t)a->used;
	memcpy(a->data + off, s, len);
	a->data[off + len] = '\0';
	a->used += len + 1u;
	return off;
}

typedef struct {
	uint32_t name_off;
	uint32_t ver_off;
	uint32_t csum_off;
	uint32_t deps_off;
	uint32_t prov_off;
	uint32_t iif_off;   /* i: (install_if) tokens, UINT32_MAX = none */
	uint64_t size;
	uint32_t prio;
	uint8_t repo;       /* 0 = main, 1 = community */
	uint8_t state;      /* 0 = none, 1 = minirootfs, 2 = planned */
} IdxPkg;

typedef struct {
	uint32_t key_off;   /* offset into StrArena, UINT32_MAX = empty */
	int32_t pkg_idx;    /* best provider index, or head of prov chain */
	int32_t next;       /* next node in provider list */
} ProvNode;

typedef struct {
	StrArena arena;
	IdxPkg *pkgs;
	size_t pkg_cnt;
	size_t pkg_cap;
	/* Hash table: symbol string -> head index in prov_nodes (-1 = empty) */
	int32_t *ht_head;
	size_t ht_mask;
	ProvNode *pnodes;
	size_t pnode_cnt;
	size_t pnode_cap;
	/* Indices of packages that declare i: (install_if) */
	int32_t *iif_pkgs;
	size_t iif_cnt;
	size_t iif_cap;
} ApkDb;

static uint32_t fnv1a_str(const char *s, size_t len)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)s[i];
		h *= 16777619u;
	}
	return h;
}

static void apkdb_free(ApkDb *db)
{
	free(db->arena.data);
	free(db->pkgs);
	free(db->ht_head);
	free(db->pnodes);
	free(db->iif_pkgs);
	memset(db, 0, sizeof(*db));
}

static int apkdb_init(ApkDb *db)
{
	memset(db, 0, sizeof(*db));
	/* 65536 buckets fits ~40k unique package/soname/cmd tokens with low load */
	size_t buckets = 65536u;
	db->ht_head = (int32_t *)malloc(buckets * sizeof(int32_t));
	if (!db->ht_head)
		return -1;
	for (size_t i = 0; i < buckets; i++)
		db->ht_head[i] = -1;
	db->ht_mask = buckets - 1u;
	return 0;
}

static size_t strip_ver_op(const char *tok, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		char c = tok[i];
		if (c == '=' || c == '<' || c == '>' || c == '~')
			return i;
	}
	return len;
}

static int apkdb_add_provider_off(ApkDb *db, uint32_t koff, const char *sym, size_t slen, int32_t pkg_idx)
{
	if (slen == 0)
		return 0;
	uint32_t h = fnv1a_str(sym, slen) & (uint32_t)db->ht_mask;
	if (db->pnode_cnt >= db->pnode_cap) {
		size_t ncap = db->pnode_cap ? db->pnode_cap * 2u : 32768u;
		ProvNode *np = (ProvNode *)realloc(db->pnodes, ncap * sizeof(ProvNode));
		if (!np) return -1;
		db->pnodes = np;
		db->pnode_cap = ncap;
	}
	int32_t idx = (int32_t)db->pnode_cnt++;
	db->pnodes[idx].key_off = koff;
	db->pnodes[idx].pkg_idx = pkg_idx;
	db->pnodes[idx].next = db->ht_head[h];
	db->ht_head[h] = idx;
	return 0;
}

static int apkdb_add_provider(ApkDb *db, const char *sym, size_t slen, int32_t pkg_idx)
{
	if (slen == 0)
		return 0;
	uint32_t koff = arena_put(&db->arena, sym, slen);
	if (koff == UINT32_MAX)
		return -1;
	return apkdb_add_provider_off(db, koff, db->arena.data + koff, slen, pkg_idx);
}

static int apkdb_add_pkg(ApkDb *db, const IdxPkg *p)
{
	if (db->pkg_cnt >= db->pkg_cap) {
		size_t ncap = db->pkg_cap ? db->pkg_cap * 2u : 8192u;
		IdxPkg *np = (IdxPkg *)realloc(db->pkgs, ncap * sizeof(IdxPkg));
		if (!np) return -1;
		db->pkgs = np;
		db->pkg_cap = ncap;
	}
	int32_t idx = (int32_t)db->pkg_cnt++;
	db->pkgs[idx] = *p;

	/* Register exact package name using its existing arena offset (no realloc hazard) */
	const char *pname = db->arena.data + p->name_off;
	if (apkdb_add_provider_off(db, p->name_off, pname, strlen(pname), idx) != 0)
		return -1;

	/* Register every token in `p:` (provides) */
	if (p->prov_off != UINT32_MAX) {
		/* Copy prov offset before arena reallocs */
		char *pcopy = strdup(db->arena.data + p->prov_off);
		if (!pcopy) return -1;
		char *q = pcopy;
		while (*q) {
			while (*q == ' ') q++;
			if (!*q) break;
			char *t = q;
			while (*q && *q != ' ') q++;
			size_t tl = strip_ver_op(t, (size_t)(q - t));
			if (apkdb_add_provider(db, t, tl, idx) != 0) {
				free(pcopy);
				return -1;
			}
		}
		free(pcopy);
	}
	/* Record packages that carry i: (install_if) for reverse auto-selection */
	if (p->iif_off != UINT32_MAX) {
		if (db->iif_cnt >= db->iif_cap) {
			size_t ncap = db->iif_cap ? db->iif_cap * 2u : 2048u;
			int32_t *ni = (int32_t *)realloc(db->iif_pkgs, ncap * sizeof(int32_t));
			if (!ni) return -1;
			db->iif_pkgs = ni;
			db->iif_cap = ncap;
		}
		db->iif_pkgs[db->iif_cnt++] = idx;
	}
	return 0;
}

/* Line-by-line APKINDEX parser fed chunks from streaming tar inside Stream 1 */
typedef struct {
	ApkDb *db;
	uint8_t repo;
	IdxPkg cur;
	bool has_pkg;
	char line[8192];
	size_t llen;
	bool failed;
} IdxParseState;

static void idx_reset_cur(IdxParseState *ps)
{
	memset(&ps->cur, 0, sizeof(ps->cur));
	ps->cur.name_off = UINT32_MAX;
	ps->cur.ver_off = UINT32_MAX;
	ps->cur.csum_off = UINT32_MAX;
	ps->cur.deps_off = UINT32_MAX;
	ps->cur.prov_off = UINT32_MAX;
	ps->cur.iif_off = UINT32_MAX;
	ps->cur.repo = ps->repo;
	ps->has_pkg = false;
}

static void idx_commit(IdxParseState *ps)
{
	if (!ps->has_pkg || ps->failed)
		return;
	if (ps->cur.name_off != UINT32_MAX && ps->cur.ver_off != UINT32_MAX &&
	    ps->cur.csum_off != UINT32_MAX) {
		if (apkdb_add_pkg(ps->db, &ps->cur) != 0)
			ps->failed = true;
	}
	idx_reset_cur(ps);
}

static void idx_handle_line(IdxParseState *ps, const char *ln, size_t len)
{
	if (ps->failed)
		return;
	if (len == 0) {
		idx_commit(ps);
		return;
	}
	if (len < 2 || ln[1] != ':')
		return;
	const char *val = ln + 2;
	size_t vlen = len - 2;
	switch (ln[0]) {
	case 'P':
		ps->cur.name_off = arena_put(&ps->db->arena, val, vlen);
		if (ps->cur.name_off == UINT32_MAX) ps->failed = true;
		ps->has_pkg = true;
		break;
	case 'V':
		ps->cur.ver_off = arena_put(&ps->db->arena, val, vlen);
		if (ps->cur.ver_off == UINT32_MAX) ps->failed = true;
		break;
	case 'C':
		ps->cur.csum_off = arena_put(&ps->db->arena, val, vlen);
		if (ps->cur.csum_off == UINT32_MAX) ps->failed = true;
		break;
	case 'D':
		ps->cur.deps_off = arena_put(&ps->db->arena, val, vlen);
		if (ps->cur.deps_off == UINT32_MAX) ps->failed = true;
		break;
	case 'p':
		ps->cur.prov_off = arena_put(&ps->db->arena, val, vlen);
		if (ps->cur.prov_off == UINT32_MAX) ps->failed = true;
		break;
	case 'i':
		if (vlen > 0) {
			ps->cur.iif_off = arena_put(&ps->db->arena, val, vlen);
			if (ps->cur.iif_off == UINT32_MAX) ps->failed = true;
		}
		break;
	case 'S': {
		char tmp[32];
		size_t cp = vlen < sizeof(tmp) - 1 ? vlen : sizeof(tmp) - 1;
		memcpy(tmp, val, cp); tmp[cp] = '\0';
		ps->cur.size = (uint64_t)strtoull(tmp, NULL, 10);
		break;
	}
	case 'k': {
		char tmp[16];
		size_t cp = vlen < sizeof(tmp) - 1 ? vlen : sizeof(tmp) - 1;
		memcpy(tmp, val, cp); tmp[cp] = '\0';
		ps->cur.prio = (uint32_t)strtoul(tmp, NULL, 10);
		break;
	}
	default:
		break;
	}
}

static void idx_feed_bytes(IdxParseState *ps, const uint8_t *buf, size_t n)
{
	for (size_t i = 0; i < n && !ps->failed; i++) {
		char c = (char)buf[i];
		if (c == '\n') {
			if (ps->llen > 0 && ps->line[ps->llen - 1] == '\r')
				ps->llen--;
			ps->line[ps->llen] = '\0';
			idx_handle_line(ps, ps->line, ps->llen);
			ps->llen = 0;
		} else if (ps->llen + 1 < sizeof(ps->line)) {
			ps->line[ps->llen++] = c;
		}
	}
}

/* Stream a tar.gz file (starting at gzip member `target_member`: 1 for
 * APKINDEX.tar.gz, 0 for minirootfs.tar.gz) and invoke `on_bytes` for the
 * single tar entry named `want_file`. Uses ~48 KB RAM regardless of file size. */
typedef void (*TarStreamCb)(const uint8_t *data, size_t len, void *ud);

static int stream_targz_member(const char *path, int skip_gzip_members,
			       const char *want_file,
			       TarStreamCb on_bytes, void *ud)
{
	FILE *f = fopen(path, "rb");
	if (!f) return -1;

	uint8_t *inbuf = (uint8_t *)malloc(16384);
	uint8_t *outbuf = (uint8_t *)malloc(16384);
	if (!inbuf || !outbuf) {
		free(inbuf); free(outbuf); fclose(f);
		return -1;
	}

	z_stream zs;
	memset(&zs, 0, sizeof(zs));
	if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
		free(inbuf); free(outbuf); fclose(f);
		return -1;
	}

	int cur_member = 0;
	/* Streaming tar state */
	uint8_t hdr[512];
	size_t hdr_got = 0;
	uint64_t entry_rem = 0;
	uint64_t pad_rem = 0;
	bool entry_match = false;
	bool found_any = false;
	int rc = 0;

	for (;;) {
		if (zs.avail_in == 0) {
			size_t n = fread(inbuf, 1, 16384, f);
			if (n == 0) break;
			zs.next_in = inbuf;
			zs.avail_in = (uInt)n;
		}
		zs.next_out = outbuf;
		zs.avail_out = 16384;
		int zret = inflate(&zs, Z_NO_FLUSH);
		size_t produced = 16384u - zs.avail_out;

		if (cur_member == skip_gzip_members && produced > 0) {
			size_t off = 0;
			while (off < produced) {
				if (entry_rem > 0) {
					size_t take = produced - off;
					if (take > entry_rem) take = (size_t)entry_rem;
					if (entry_match)
						on_bytes(outbuf + off, take, ud);
					off += take;
					entry_rem -= take;
				} else if (pad_rem > 0) {
					size_t take = produced - off;
					if (take > pad_rem) take = (size_t)pad_rem;
					off += take;
					pad_rem -= take;
				} else {
					size_t need = 512u - hdr_got;
					size_t take = produced - off;
					if (take > need) take = need;
					memcpy(hdr + hdr_got, outbuf + off, take);
					hdr_got += take;
					off += take;
					if (hdr_got == 512u) {
						hdr_got = 0;
						bool z = true;
						for (int i = 0; i < 512; i++)
							if (hdr[i] != 0) { z = false; break; }
						if (z) {
							entry_match = false;
							continue;
						}
						char name[256];
						size_t nl = 0;
						if (hdr[345] != '\0') {
							size_t pl = strnlen((const char *)(hdr + 345), 155);
							if (pl + 2 < sizeof(name)) {
								memcpy(name, hdr + 345, pl);
								name[pl++] = '/';
								nl = pl;
							}
						}
						size_t bl = strnlen((const char *)hdr, 100);
						if (nl + bl >= sizeof(name))
							bl = sizeof(name) - 1 - nl;
						memcpy(name + nl, hdr, bl);
						name[nl + bl] = '\0';

						const char *cmp = name;
						if (strncmp(cmp, "./", 2) == 0) cmp += 2;
						size_t fsz = parse_tar_octal(hdr + 124, 12);
						char tf = (char)hdr[156];
						entry_rem = fsz;
						pad_rem = (512u - (fsz % 512u)) % 512u;
						entry_match = ((tf == '0' || tf == '\0') &&
							       strcmp(cmp, want_file) == 0);
						if (entry_match)
							found_any = true;
					}
				}
			}
		}

		if (zret == Z_STREAM_END) {
			if (cur_member == skip_gzip_members)
				break;
			cur_member++;
			if (inflateReset(&zs) != Z_OK) { rc = -1; break; }
		} else if (zret != Z_OK) {
			rc = -1;
			break;
		}
	}

	inflateEnd(&zs);
	free(inbuf);
	free(outbuf);
	fclose(f);
	return (rc == 0 && found_any) ? 0 : -1;
}

static void idx_tar_cb(const uint8_t *data, size_t len, void *ud)
{
	idx_feed_bytes((IdxParseState *)ud, data, len);
}

/* Mark packages already present in minirootfs's lib/apk/db/installed.
 * When ver != NULL, require exact version match so if the online repo has a
 * newer security update for a minirootfs package that a new dep requires,
 * our solver stages the updated .apk rather than failing offline apk add. */
typedef struct {
	ApkDb *db;
	char line[256];
	size_t llen;
	char cur_pkg[128];
	char cur_ver[64];
} MiniMarkState;

static void mark_mini_pkg(ApkDb *db, const char *name, size_t len, const char *ver)
{
	uint32_t h = fnv1a_str(name, len) & (uint32_t)db->ht_mask;
	for (int32_t n = db->ht_head[h]; n >= 0; n = db->pnodes[n].next) {
		const char *k = db->arena.data + db->pnodes[n].key_off;
		if (strlen(k) == len && memcmp(k, name, len) == 0) {
			IdxPkg *p = &db->pkgs[db->pnodes[n].pkg_idx];
			const char *pn = db->arena.data + p->name_off;
			if (strlen(pn) == len && memcmp(pn, name, len) == 0) {
				if (!ver || !*ver ||
				    strcmp(db->arena.data + p->ver_off, ver) == 0)
					p->state = 1; /* already installed in minirootfs */
			}
		}
	}
}

static void mini_commit(MiniMarkState *ms)
{
	if (ms->cur_pkg[0])
		mark_mini_pkg(ms->db, ms->cur_pkg, strlen(ms->cur_pkg),
			      ms->cur_ver[0] ? ms->cur_ver : NULL);
	ms->cur_pkg[0] = '\0';
	ms->cur_ver[0] = '\0';
}

static void mini_tar_cb(const uint8_t *data, size_t len, void *ud)
{
	MiniMarkState *ms = (MiniMarkState *)ud;
	for (size_t i = 0; i < len; i++) {
		char c = (char)data[i];
		if (c == '\n') {
			if (ms->llen == 0) {
				mini_commit(ms);
			} else if (ms->llen > 2 && ms->line[1] == ':') {
				size_t vl = ms->llen - 2;
				if (ms->line[0] == 'P') {
					if (vl >= sizeof(ms->cur_pkg)) vl = sizeof(ms->cur_pkg) - 1;
					memcpy(ms->cur_pkg, ms->line + 2, vl);
					ms->cur_pkg[vl] = '\0';
				} else if (ms->line[0] == 'V') {
					if (vl >= sizeof(ms->cur_ver)) vl = sizeof(ms->cur_ver) - 1;
					memcpy(ms->cur_ver, ms->line + 2, vl);
					ms->cur_ver[vl] = '\0';
				}
			}
			ms->llen = 0;
		} else if (c != '\r' && ms->llen + 1 < sizeof(ms->line)) {
			ms->line[ms->llen++] = c;
		}
	}
}

/* Check whether any active (installed or planned) package provides `sym` */
static bool is_sym_active(const ApkDb *db, const char *sym, size_t slen)
{
	uint32_t h = fnv1a_str(sym, slen) & (uint32_t)db->ht_mask;
	for (int32_t n = db->ht_head[h]; n >= 0; n = db->pnodes[n].next) {
		const char *k = db->arena.data + db->pnodes[n].key_off;
		if (strlen(k) == slen && memcmp(k, sym, slen) == 0) {
			if (db->pkgs[db->pnodes[n].pkg_idx].state != 0)
				return true;
		}
	}
	return false;
}

/* Evaluate an APKINDEX `i:` (install_if) expression against active packages */
static bool iif_satisfied(const ApkDb *db, int32_t pi)
{
	const IdxPkg *pkg = &db->pkgs[pi];
	if (pkg->iif_off == UINT32_MAX)
		return false;
	const char *p = db->arena.data + pkg->iif_off;
	int tokens = 0;
	while (*p) {
		while (*p == ' ') p++;
		if (!*p) break;
		const char *t = p;
		while (*p && *p != ' ') p++;
		size_t tl = (size_t)(p - t);
		bool neg = false;
		if (tl > 0 && t[0] == '!') {
			neg = true;
			t++;
			tl--;
		}
		tl = strip_ver_op(t, tl);
		if (tl == 0)
			continue;
		tokens++;
		bool active = is_sym_active(db, t, tl);
		if (neg ? active : !active)
			return false;
	}
	if (tokens == 0)
		return false;
	/* Also skip if this package explicitly conflicts (!sym) with an active pkg */
	if (pkg->deps_off != UINT32_MAX) {
		const char *d = db->arena.data + pkg->deps_off;
		while (*d) {
			while (*d == ' ') d++;
			if (!*d) break;
			const char *t = d;
			while (*d && *d != ' ') d++;
			size_t tl = (size_t)(d - t);
			if (tl > 1 && t[0] == '!') {
				size_t cl = strip_ver_op(t + 1, tl - 1);
				if (cl > 0 && is_sym_active(db, t + 1, cl))
					return false;
			}
		}
	}
	return true;
}

/* Pick the best provider package for dependency token `sym[0..slen)` */
static int32_t pick_provider(const ApkDb *db, const char *sym, size_t slen, bool *already_sat)
{
	*already_sat = false;
	uint32_t h = fnv1a_str(sym, slen) & (uint32_t)db->ht_mask;
	int32_t best = -1;

	for (int32_t n = db->ht_head[h]; n >= 0; n = db->pnodes[n].next) {
		const char *k = db->arena.data + db->pnodes[n].key_off;
		if (strlen(k) != slen || memcmp(k, sym, slen) != 0)
			continue;
		int32_t pi = db->pnodes[n].pkg_idx;
		const IdxPkg *p = &db->pkgs[pi];
		if (p->state != 0) {
			*already_sat = true;
			return pi;
		}
		if (best < 0) {
			best = pi;
			continue;
		}
		const IdxPkg *bp = &db->pkgs[best];
		const char *pn = db->arena.data + p->name_off;
		const char *bn = db->arena.data + bp->name_off;
		bool p_exact = (strlen(pn) == slen && memcmp(pn, sym, slen) == 0);
		bool b_exact = (strlen(bn) == slen && memcmp(bn, sym, slen) == 0);
		if (p_exact != b_exact) {
			if (p_exact) best = pi;
			continue;
		}
		if (p->prio != bp->prio) {
			if (p->prio > bp->prio) best = pi;
			continue;
		}
		if (p->repo != bp->repo) {
			if (p->repo < bp->repo) best = pi; /* prefer main over community */
			continue;
		}
		size_t pl = strlen(pn), bl = strlen(bn);
		if (pl != bl) {
			if (pl < bl) best = pi;
			continue;
		}
		if (strcmp(pn, bn) < 0)
			best = pi;
	}
	return best;
}

static int plan_push(L3dsApkPlan *plan, const ApkDb *db, int32_t pi)
{
	if (plan->count >= plan->cap) {
		size_t ncap = plan->cap ? plan->cap * 2u : 64u;
		L3dsApkPlanItem *ni = (L3dsApkPlanItem *)realloc(
			plan->items, ncap * sizeof(L3dsApkPlanItem));
		if (!ni) return -1;
		plan->items = ni;
		plan->cap = ncap;
	}
	const IdxPkg *p = &db->pkgs[pi];
	L3dsApkPlanItem *it = &plan->items[plan->count++];
	memset(it, 0, sizeof(*it));
	snprintf(it->repo, sizeof(it->repo), "%s", p->repo == 0 ? "main" : "community");
	snprintf(it->name, sizeof(it->name), "%s", db->arena.data + p->name_off);
	snprintf(it->ver, sizeof(it->ver), "%s", db->arena.data + p->ver_off);
	snprintf(it->csum_q1, sizeof(it->csum_q1), "%s", db->arena.data + p->csum_off);
	it->size = p->size;
	plan->total_bytes += p->size;
	return 0;
}

int l3ds_alpine_solve_deps(const char *main_index_tgz,
			   const char *comm_index_tgz,
			   const char *minirootfs_tgz,
			   L3dsDistroId id,
			   L3dsApkPlan *plan,
			   char *err, size_t err_cap)
{
	if (!main_index_tgz || !plan)
		return -1;
	memset(plan, 0, sizeof(*plan));

	ApkDb db;
	if (apkdb_init(&db) != 0) {
		if (err) snprintf(err, err_cap, "out of memory initializing APKINDEX DB");
		return -1;
	}

	IdxParseState *ps = (IdxParseState *)calloc(1, sizeof(*ps));
	if (!ps) {
		apkdb_free(&db);
		return -1;
	}

	/* Load main APKINDEX (stream 1 of APKINDEX.tar.gz) */
	ps->db = &db;
	ps->repo = 0;
	idx_reset_cur(ps);
	if (stream_targz_member(main_index_tgz, 1, "APKINDEX", idx_tar_cb, ps) != 0 || ps->failed) {
		free(ps);
		apkdb_free(&db);
		if (err) snprintf(err, err_cap, "failed parsing main APKINDEX.tar.gz");
		return -1;
	}
	idx_commit(ps);

	/* Load community APKINDEX if provided */
	if (comm_index_tgz && *comm_index_tgz) {
		ps->repo = 1;
		ps->llen = 0;
		idx_reset_cur(ps);
		if (stream_targz_member(comm_index_tgz, 1, "APKINDEX", idx_tar_cb, ps) != 0 || ps->failed) {
			free(ps);
			apkdb_free(&db);
			if (err) snprintf(err, err_cap, "failed parsing community APKINDEX.tar.gz");
			return -1;
		}
		idx_commit(ps);
	}
	free(ps);

	/* Mark packages already installed inside minirootfs.tar.gz */
	if (minirootfs_tgz && *minirootfs_tgz) {
		MiniMarkState ms;
		memset(&ms, 0, sizeof(ms));
		ms.db = &db;
		(void)stream_targz_member(minirootfs_tgz, 0, "lib/apk/db/installed",
					  mini_tar_cb, &ms);
		mini_commit(&ms);
	} else {
		/* Fallback seed if minirootfs path omitted in unit tests */
		static const char *const base_mini[] = {
			"alpine-baselayout", "alpine-baselayout-data", "alpine-keys",
			"alpine-release", "apk-tools", "busybox", "busybox-binsh",
			"ca-certificates-bundle", "libapk", "libcrypto3", "libssl3",
			"musl", "musl-utils", "scanelf", "ssl_client", "zlib", NULL
		};
		for (int i = 0; base_mini[i]; i++)
			mark_mini_pkg(&db, base_mini[i], strlen(base_mini[i]), NULL);
	}

	/* BFS transitive closure */
	size_t qcap = 512, qhead = 0, qtail = 0;
	int32_t *queue = (int32_t *)malloc(qcap * sizeof(int32_t));
	if (!queue) {
		apkdb_free(&db);
		return -1;
	}

	size_t nroots = 0;
	const char *const *roots = l3ds_alpine_profile_roots(id, &nroots);
	for (size_t i = 0; i < nroots; i++) {
		bool sat = false;
		int32_t pi = pick_provider(&db, roots[i], strlen(roots[i]), &sat);
		if (sat)
			continue;
		if (pi < 0) {
			free(queue);
			apkdb_free(&db);
			l3ds_apk_plan_free(plan);
			if (err) snprintf(err, err_cap, "package '%s' not found in APKINDEX", roots[i]);
			return -1;
		}
		db.pkgs[pi].state = 2;
		if (plan_push(plan, &db, pi) != 0) {
			free(queue); apkdb_free(&db); l3ds_apk_plan_free(plan);
			return -1;
		}
		queue[qtail++] = pi;
	}

	/* Fixed-point loop: BFS transitive deps + reverse `i:` (install_if) triggers */
	for (;;) {
		while (qhead < qtail) {
			int32_t cur_pi = queue[qhead++];
			uint32_t doff = db.pkgs[cur_pi].deps_off;
			if (doff == UINT32_MAX)
				continue;
			const char *p = db.arena.data + doff;
			while (*p) {
				while (*p == ' ') p++;
				if (!*p) break;
				const char *t = p;
				while (*p && *p != ' ') p++;
				size_t tl = (size_t)(p - t);
				if (tl == 0 || t[0] == '!')
					continue; /* conflict, not a dependency */
				tl = strip_ver_op(t, tl);
				if (tl == 0)
					continue;
				bool sat = false;
				int32_t dep_pi = pick_provider(&db, t, tl, &sat);
				if (sat)
					continue;
				if (dep_pi < 0) {
					char miss[80];
					size_t ml = tl < sizeof(miss) - 1 ? tl : sizeof(miss) - 1;
					memcpy(miss, t, ml); miss[ml] = '\0';
					free(queue);
					apkdb_free(&db);
					l3ds_apk_plan_free(plan);
					if (err) snprintf(err, err_cap, "unresolved Alpine dependency: %s", miss);
					return -1;
				}
				db.pkgs[dep_pi].state = 2;
				if (plan_push(plan, &db, dep_pi) != 0) {
					free(queue); apkdb_free(&db); l3ds_apk_plan_free(plan);
					return -1;
				}
				if (qtail >= qcap) {
					qcap *= 2u;
					int32_t *nq = (int32_t *)realloc(queue, qcap * sizeof(int32_t));
					if (!nq) {
						free(queue); apkdb_free(&db); l3ds_apk_plan_free(plan);
						return -1;
					}
					queue = nq;
				}
				queue[qtail++] = dep_pi;
			}
		}

		/* Check reverse `i:` (install_if) triggers (e.g., wpa_supplicant-openrc,
		 * ifupdown-ng-wifi, dbus-openrc) that apk automatically selects. */
		bool added_iif = false;
		for (size_t i = 0; i < db.iif_cnt; i++) {
			int32_t pi = db.iif_pkgs[i];
			if (db.pkgs[pi].state != 0)
				continue;
			if (!iif_satisfied(&db, pi))
				continue;
			db.pkgs[pi].state = 2;
			if (plan_push(plan, &db, pi) != 0) {
				free(queue); apkdb_free(&db); l3ds_apk_plan_free(plan);
				return -1;
			}
			if (qtail >= qcap) {
				qcap *= 2u;
				int32_t *nq = (int32_t *)realloc(queue, qcap * sizeof(int32_t));
				if (!nq) {
					free(queue); apkdb_free(&db); l3ds_apk_plan_free(plan);
					return -1;
				}
				queue = nq;
			}
			queue[qtail++] = pi;
			added_iif = true;
		}
		if (!added_iif)
			break;
	}

	free(queue);
	apkdb_free(&db);
	return 0;
}

/* =========================================================================
 * Staging metadata writer & SD status probing
 * ========================================================================= */

int l3ds_alpine_write_stage_meta(const char *stage_dir,
				 L3dsDistroId id,
				 const char *mirror,
				 const char *branch,
				 const L3dsAlpineRelease *rel,
				 const char *main_index_sha256,
				 const char *comm_index_sha256,
				 const L3dsApkPlan *plan,
				 char *err, size_t err_cap)
{
	if (!stage_dir || !rel || !plan || !main_index_sha256)
		return -1;
	const L3dsDistroInfo *di = l3ds_distro_info(id);

	/* 1. Build SHA256SUMS covering every staged file */
	size_t cap = (plan->count + 8u) * 160u;
	char *sums = (char *)malloc(cap);
	if (!sums) {
		if (err) snprintf(err, err_cap, "out of memory writing SHA256SUMS");
		return -1;
	}
	size_t pos = 0;
	int w = snprintf(sums + pos, cap - pos, "%s  minirootfs.tar.gz\n", rel->sha256);
	if (w > 0) pos += (size_t)w;
	w = snprintf(sums + pos, cap - pos, "%s  repo/main/%s/APKINDEX.tar.gz\n",
		     main_index_sha256, L3DS_ALPINE_ARCH);
	if (w > 0) pos += (size_t)w;
	if (comm_index_sha256 && *comm_index_sha256) {
		w = snprintf(sums + pos, cap - pos, "%s  repo/community/%s/APKINDEX.tar.gz\n",
			     comm_index_sha256, L3DS_ALPINE_ARCH);
		if (w > 0) pos += (size_t)w;
	}
	for (size_t i = 0; i < plan->count; i++) {
		const L3dsApkPlanItem *it = &plan->items[i];
		if (!is_hex64(it->sha256)) {
			free(sums);
			if (err) snprintf(err, err_cap, "missing SHA-256 for %s", it->name);
			return -1;
		}
		w = snprintf(sums + pos, cap - pos, "%s  repo/%s/%s/%s-%s.apk\n",
			     it->sha256, it->repo, L3DS_ALPINE_ARCH, it->name, it->ver);
		if (w < 0 || pos + (size_t)w >= cap) {
			free(sums);
			if (err) snprintf(err, err_cap, "SHA256SUMS buffer overflow");
			return -1;
		}
		pos += (size_t)w;
	}

	char path[320];
	snprintf(path, sizeof(path), "%s/SHA256SUMS", stage_dir);
	if (l3ds_write_file_atomic(path, sums, pos, err, err_cap) != 0) {
		free(sums);
		return -1;
	}
	free(sums);

	/* 2. Build root package list for install.conf */
	size_t nroots = 0;
	const char *const *roots = l3ds_alpine_profile_roots(id, &nroots);
	char pkglist[768] = {0};
	size_t ppos = 0;
	for (size_t i = 0; i < nroots; i++) {
		int pw = snprintf(pkglist + ppos, sizeof(pkglist) - ppos, "%s%s",
				  i ? " " : "", roots[i]);
		if (pw > 0 && ppos + (size_t)pw < sizeof(pkglist))
			ppos += (size_t)pw;
	}

	char conf[1536];
	int cl = snprintf(
		conf, sizeof(conf),
		"# linux3ds-enhanced Alpine Linux staging manifest\n"
		"PROFILE=%s\n"
		"ALPINE_BRANCH=%s\n"
		"ALPINE_VERSION=%s\n"
		"MIRROR=%s\n"
		"IMG_REL=%s\n"
		"IMG_MB=%u\n"
		"MINIROOTFS_FILE=minirootfs.tar.gz\n"
		"MINIROOTFS_SHA256=%s\n"
		"PACKAGES=%s\n",
		di->alpine_profile,
		branch,
		rel->version[0] ? rel->version : branch,
		mirror,
		L3DS_ALPINE_IMG_REL,
		(unsigned)di->img_mb,
		rel->sha256,
		pkglist);
	if (cl < 0 || (size_t)cl >= sizeof(conf)) {
		if (err) snprintf(err, err_cap, "install.conf buffer overflow");
		return -1;
	}
	snprintf(path, sizeof(path), "%s/install.conf", stage_dir);
	return l3ds_write_file_atomic(path, conf, (size_t)cl, err, err_cap);
}

void l3ds_alpine_probe_status(const char *linux_dir, L3dsAlpineStatus *out)
{
	if (!out) return;
	memset(out, 0, sizeof(*out));
	if (!linux_dir || !*linux_dir) return;

	char p[320];
	struct stat st;
	snprintf(p, sizeof(p), "%s/%s", linux_dir, L3DS_ALPINE_IMG_REL);
	if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= (64LL * 1024LL * 1024LL)) {
		out->img_installed = true;
		out->img_bytes = (uint64_t)st.st_size;
	}

	snprintf(p, sizeof(p), "%s/alpine/stage/install.conf", linux_dir);
	FILE *f = fopen(p, "rb");
	if (f) {
		out->stage_ready = true;
		char line[128];
		while (fgets(line, sizeof(line), f)) {
			if (strncmp(line, "PROFILE=", 8) == 0) {
				char *v = trim_inplace(line + 8);
				snprintf(out->staged_profile, sizeof(out->staged_profile), "%s", v);
				break;
			}
		}
		fclose(f);
	} else {
		snprintf(p, sizeof(p), "%s/alpine/stage", linux_dir);
		DIR *d = opendir(p);
		if (d) {
			struct dirent *ent;
			while ((ent = readdir(d)) != NULL) {
				if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
					out->stage_partial = true;
					break;
				}
			}
			closedir(d);
		}
	}
}

static void rm_tree(const char *path)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return;
	if (!S_ISDIR(st.st_mode)) {
		(void)remove(path);
		return;
	}
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		char child[384];
		snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		rm_tree(child);
	}
	closedir(d);
	(void)rmdir(path);
}

int l3ds_alpine_clean_stage(const char *linux_dir)
{
	if (!linux_dir || !*linux_dir)
		return -1;
	char p[320];
	snprintf(p, sizeof(p), "%s/alpine/stage", linux_dir);
	rm_tree(p);
	return 0;
}

int l3ds_alpine_remove_install(const char *linux_dir)
{
	if (!linux_dir || !*linux_dir)
		return -1;
	char p[320];
	snprintf(p, sizeof(p), "%s/alpine", linux_dir);
	rm_tree(p);
	return 0;
}
