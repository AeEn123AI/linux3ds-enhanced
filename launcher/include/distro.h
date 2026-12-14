/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Distro catalog, URL construction, Alpine latest-releases.yaml / APKINDEX
 * parsing, dependency resolution, APKv2 RSA + SHA-256 verification, SD free
 * space checks, and staging metadata for linux3ds-enhanced.
 *
 * Pure C (no libctru calls) so every security-sensitive parser and verifier
 * runs under host ASan/UBSan unit tests as well as on 3DS hardware.
 */
#ifndef L3DS_DISTRO_H
#define L3DS_DISTRO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define L3DS_ALPINE_DEFAULT_MIRROR "https://dl-cdn.alpinelinux.org/alpine"
#define L3DS_ALPINE_DEFAULT_BRANCH "v3.25"
#define L3DS_ALPINE_ARCH           "armhf"
#define L3DS_ALPINE_IMG_REL        "alpine/rootfs.img"
#define L3DS_ALPINE_MIN_IMG_MB     256u
#define L3DS_ALPINE_MAX_IMG_MB     3584u /* safely under FAT32 4 GiB - 1 limit */
#define L3DS_SD_HEADROOM_MB        64u

typedef enum {
	L3DS_DISTRO_MINIMAL = 0,        /* Built-in Buildroot initramfs (offline) */
	L3DS_DISTRO_ALPINE_CONSOLE = 1, /* Alpine armhf ext4: console + WiFi + SSH + OSK */
	L3DS_DISTRO_ALPINE_ICEWM = 2,   /* Alpine armhf ext4: + Xvfb + IceWM + NetSurf */
	L3DS_DISTRO_ALPINE_XFCE = 3,    /* Alpine armhf ext4: + Xvfb + Xfce 4.20 + NetSurf */
	L3DS_DISTRO_COUNT = 4
} L3dsDistroId;

typedef struct {
	L3dsDistroId id;
	const char *ini_key;         /* saved in launcher.ini */
	const char *config_distro;   /* "minimal" or "alpine" for config.txt */
	const char *alpine_profile;  /* "", "console", "icewm", "xfce" */
	const char *name;            /* short menu label */
	const char *tagline;         /* one-line summary */
	const char *hw_support;      /* Old/New 3DS support string */
	const char *ram_req;         /* RAM requirement string */
	const char *sd_req_label;    /* human-readable SD space */
	const char *dl_req_label;    /* human-readable download size */
	uint32_t img_mb;             /* ext4 image size in MiB (0 for minimal) */
	uint32_t est_dl_mb;          /* approximate download size in MiB */
	bool needs_network;
	bool needs_community_repo;
	bool n3ds_only_desktop;      /* true if desktop needs 256 MB (New 3DS) */
} L3dsDistroInfo;

/* Lookup distro metadata (clamps out-of-range id to L3DS_DISTRO_MINIMAL). */
const L3dsDistroInfo *l3ds_distro_info(L3dsDistroId id);
L3dsDistroId l3ds_distro_parse(const char *s);
bool l3ds_distro_is_alpine(L3dsDistroId id);

/* Validate an HTTPS mirror URL (strictly https://, no whitespace/control/traversal). */
bool l3ds_distro_mirror_valid(const char *mirror);

/* Validate an Alpine branch string (e.g. "v3.25", no traversal/shell chars). */
bool l3ds_distro_branch_valid(const char *branch);

/* Validate a safe relative filename (no '/', '..', '\\', control chars). */
bool l3ds_distro_filename_safe(const char *name);

/* URL builders (return 0 on success, -1 on invalid input or buffer overflow). */
int l3ds_distro_url_releases(const char *mirror, const char *branch,
			     char *out, size_t out_cap);
int l3ds_distro_url_minirootfs(const char *mirror, const char *branch,
			       const char *filename, char *out, size_t out_cap);
int l3ds_distro_url_apkindex(const char *mirror, const char *branch,
			     const char *repo, char *out, size_t out_cap);
int l3ds_distro_url_apk(const char *mirror, const char *branch,
			const char *repo, const char *pkg, const char *ver,
			char *out, size_t out_cap);

/* Parsed alpine-minirootfs armhf entry from latest-releases.yaml. */
typedef struct {
	char version[32];      /* e.g. "3.25.0" */
	char file[96];         /* e.g. "alpine-minirootfs-3.25.0-armhf.tar.gz" */
	char sha256[65];       /* lowercase 64-hex */
	uint64_t size;         /* exact file size in bytes */
} L3dsAlpineRelease;

/* Parse latest-releases.yaml for flavor="alpine-minirootfs" & arch="armhf".
 * Returns 0 on success, -1 if missing or malformed. */
int l3ds_alpine_parse_releases_yaml(const char *yaml, size_t yaml_len,
				    L3dsAlpineRelease *out,
				    char *err, size_t err_cap);

/* SD card free-space inspection and required-space math. */
typedef struct {
	uint64_t free_bytes;
	uint64_t total_bytes;
	uint64_t needed_bytes;
	bool enough;
} L3dsSpaceCheck;

int l3ds_sd_stat_space(const char *sd_path, uint64_t *free_bytes, uint64_t *total_bytes);

/* Pure space calculation (unit-testable without real filesystem). */
bool l3ds_distro_calc_space(uint64_t free_bytes, uint32_t img_mb,
			    uint64_t download_bytes, uint64_t already_on_sd_bytes,
			    uint64_t *needed_bytes_out);

int l3ds_distro_check_space(const char *sd_path, L3dsDistroId id,
			    uint64_t exact_dl_bytes, uint64_t already_on_sd_bytes,
			    L3dsSpaceCheck *out, char *err, size_t err_cap);

/* Cryptographic verification of Alpine APKv2 files against official Alpine
 * public RSA keys in `keys_dir` (e.g. romfs:/keys or repo alpine/keys).
 * Uses mbedTLS on 3DS and OpenSSL on host builds. */

/* Verify APKINDEX.tar.gz RSA signature (Stream 0 over Stream 1 compressed bytes).
 * Returns 0 if valid, -1 on any format/key/signature error. */
int l3ds_apk_verify_index_file(const char *index_path, const char *keys_dir,
			       char *err, size_t err_cap);

/* Verify an individual .apk package file:
 *   1. Stream 0 RSA signature over Stream 1 compressed bytes against keys_dir
 *   2. Stream 1 SHA-1 Q1 base64 matches expected_csum_q1 (if non-NULL)
 *   3. Stream 2 SHA-256 matches datahash in Stream 1 .PKGINFO
 *   4. Computes full-file SHA-256 into file_sha256_out (if non-NULL)
 * Returns 0 if ALL checks pass, -1 otherwise. */
int l3ds_apk_verify_pkg_file(const char *apk_path, const char *keys_dir,
			     const char *expected_csum_q1,
			     char file_sha256_out[65],
			     char *err, size_t err_cap);

/* Resolved package download item from signed APKINDEX(es). */
typedef struct {
	char repo[16];     /* "main" or "community" */
	char name[64];
	char ver[48];
	char csum_q1[40];  /* "Q1..." base64 SHA-1 of control stream */
	uint64_t size;     /* exact .apk size in bytes */
	char sha256[65];   /* filled once downloaded & verified */
} L3dsApkPlanItem;

typedef struct {
	L3dsApkPlanItem *items;
	size_t count;
	size_t cap;
	uint64_t total_bytes;
} L3dsApkPlan;

void l3ds_apk_plan_free(L3dsApkPlan *plan);

/* Root packages requested for each Alpine profile (NULL-terminated array). */
const char *const *l3ds_alpine_profile_roots(L3dsDistroId id, size_t *count_out);

/* Resolve full transitive dependency closure from signed main (and optional
 * community) APKINDEX.tar.gz files, excluding packages already installed in
 * `minirootfs_tgz_path` (reads lib/apk/db/installed from the verified tarball).
 * Returns 0 on success, -1 on error. */
int l3ds_alpine_solve_deps(const char *main_index_tgz,
			   const char *comm_index_tgz,
			   const char *minirootfs_tgz,
			   L3dsDistroId id,
			   L3dsApkPlan *plan,
			   char *err, size_t err_cap);

/* Write stage/SHA256SUMS and stage/install.conf atomically for initramfs
 * first-boot provisioning. */
int l3ds_alpine_write_stage_meta(const char *stage_dir,
				 L3dsDistroId id,
				 const char *mirror,
				 const char *branch,
				 const L3dsAlpineRelease *rel,
				 const char *main_index_sha256,
				 const char *comm_index_sha256,
				 const L3dsApkPlan *plan,
				 char *err, size_t err_cap);

/* Probe Alpine installation state on SD card. */
typedef struct {
	bool img_installed;      /* /linux/alpine/rootfs.img present */
	uint64_t img_bytes;
	bool stage_ready;        /* /linux/alpine/stage/install.conf present */
	bool stage_partial;      /* /linux/alpine/stage/ has partial downloads */
	char staged_profile[16]; /* profile from stage/install.conf if staged */
} L3dsAlpineStatus;

void l3ds_alpine_probe_status(const char *linux_dir, L3dsAlpineStatus *out);

/* Delete partial/staged files under <linux_dir>/alpine/stage (for Clean Retry). */
int l3ds_alpine_clean_stage(const char *linux_dir);

/* Delete installed ext4 image <linux_dir>/alpine/rootfs.img + stage. */
int l3ds_alpine_remove_install(const char *linux_dir);

#endif
