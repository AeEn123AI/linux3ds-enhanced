/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Versioned SD card file installer and uninstall helper.
 * Writes strictly inside allowed SD paths: linux/, luma/payloads/, gm9/scripts/.
 * Never writes /boot.firm, boot9strap, /luma/config.ini, or NAND.
 */
#include "sd_install.h"
#include "crypto_util.h"
#include "luma_launch.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int ensure_parent_dir(const char *path)
{
	char tmp[320];
	snprintf(tmp, sizeof(tmp), "%s", path);
	char *slash = strrchr(tmp, '/');
	if (!slash || slash == tmp)
		return 0;
	/* Handle "sdmc:/foo" without stripping past "sdmc:/" */
	if (slash > tmp && slash[-1] == ':')
		return 0;
	*slash = '\0';
	return l3ds_mkdir_p(tmp);
}

int l3ds_mkdir_p(const char *path)
{
	if (!path || !*path)
		return -1;
	char tmp[320];
	size_t len = strlen(path);
	if (len >= sizeof(tmp))
		return -1;
	memcpy(tmp, path, len + 1);
	while (len > 1 && tmp[len - 1] == '/' && tmp[len - 2] != ':')
		tmp[--len] = '\0';

	char *start = tmp;
	char *colon = strstr(tmp, ":/");
	if (colon)
		start = colon + 2;
	else if (tmp[0] == '/')
		start = tmp + 1;

	for (char *p = start; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			struct stat st;
			if (stat(tmp, &st) != 0) {
				if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
					return -1;
			} else if (!S_ISDIR(st.st_mode)) {
				return -1;
			}
			*p = '/';
		}
	}
	struct stat st;
	if (stat(tmp, &st) != 0) {
		if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
			return -1;
	} else if (!S_ISDIR(st.st_mode)) {
		return -1;
	}
	return 0;
}

static int replace_file(const char *tmp_path, const char *dst_path)
{
#ifdef __3DS__
	/* Horizon FSUSER_RenameFile fails if destination exists. */
	(void)remove(dst_path);
	return rename(tmp_path, dst_path);
#else
	if (rename(tmp_path, dst_path) == 0)
		return 0;
	if (errno == EEXIST) {
		(void)remove(dst_path);
		return rename(tmp_path, dst_path);
	}
	return -1;
#endif
}

int l3ds_write_file_atomic(const char *path, const void *data, size_t len,
			   char *err, size_t err_cap)
{
	if (!path || !*path || (!data && len > 0)) {
		if (err) snprintf(err, err_cap, "invalid write arguments");
		return -1;
	}
	if (ensure_parent_dir(path) != 0) {
		if (err) snprintf(err, err_cap, "mkdir failed: %s", strerror(errno));
		return -1;
	}
	char tmp[340];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		if (err) snprintf(err, err_cap, "path too long");
		return -1;
	}
	(void)remove(tmp);

	FILE *f = fopen(tmp, "wb");
	if (!f) {
		if (err) snprintf(err, err_cap, "cannot create %s: %s", tmp, strerror(errno));
		return -1;
	}
	if (len > 0 && fwrite(data, 1, len, f) != len) {
		int e = errno;
		fclose(f);
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "write error: %s", strerror(e ? e : EIO));
		return -1;
	}
	if (fflush(f) != 0) {
		int e = errno;
		fclose(f);
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "flush error: %s", strerror(e ? e : EIO));
		return -1;
	}
	int fd = fileno(f);
	if (fd >= 0)
		(void)fsync(fd);
	if (fclose(f) != 0) {
		int e = errno;
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "close error: %s", strerror(e ? e : EIO));
		return -1;
	}
	if (replace_file(tmp, path) != 0) {
		int e = errno;
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "rename failed: %s", strerror(e ? e : EIO));
		return -1;
	}
	return 0;
}

int l3ds_copy_file_verified(const char *src, const char *dst,
			    char sha_out[65], char *err, size_t err_cap)
{
	static uint8_t buf[32768];
	if (ensure_parent_dir(dst) != 0) {
		if (err) snprintf(err, err_cap, "cannot create dir for %s", dst);
		return -1;
	}
	char tmp[340];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		if (err) snprintf(err, err_cap, "path too long");
		return -1;
	}

	FILE *in = fopen(src, "rb");
	if (!in) {
		if (err) snprintf(err, err_cap, "cannot open %s: %s", src, strerror(errno));
		return -1;
	}
	(void)remove(tmp);
	FILE *out = fopen(tmp, "wb");
	if (!out) {
		int e = errno;
		fclose(in);
		if (err) snprintf(err, err_cap, "cannot create %s: %s", tmp, strerror(e));
		return -1;
	}

	L3dsSha256Ctx ctx;
	l3ds_sha256_init(&ctx);
	size_t expected_size = 0;
	bool ok = true;
	for (;;) {
		size_t r = fread(buf, 1, sizeof(buf), in);
		if (r > 0) {
			l3ds_sha256_update(&ctx, buf, r);
			if (fwrite(buf, 1, r, out) != r) {
				ok = false;
				break;
			}
			expected_size += r;
		}
		if (r < sizeof(buf)) {
			if (ferror(in))
				ok = false;
			break;
		}
	}
	if (ok && fflush(out) != 0)
		ok = false;
	if (ok) {
		int fd = fileno(out);
		if (fd >= 0)
			(void)fsync(fd);
	}
	if (fclose(out) != 0)
		ok = false;
	fclose(in);

	if (!ok) {
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "copy failed for %s", dst);
		return -1;
	}

	uint8_t digest[L3DS_SHA256_LEN];
	char src_hex[L3DS_SHA256_HEX_LEN];
	char dst_hex[L3DS_SHA256_HEX_LEN];
	l3ds_sha256_final(&ctx, digest);
	l3ds_hex_encode(digest, sizeof(digest), src_hex);

	size_t got_size = 0;
	if (l3ds_sha256_file(tmp, dst_hex, &got_size) != 0 ||
	    got_size != expected_size ||
	    strcmp(src_hex, dst_hex) != 0) {
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "SHA-256 verify failed for %s", dst);
		return -1;
	}

	if (replace_file(tmp, dst) != 0) {
		(void)remove(tmp);
		if (err) snprintf(err, err_cap, "rename failed for %s", dst);
		return -1;
	}
	if (sha_out)
		memcpy(sha_out, src_hex, 65);
	return 0;
}

bool l3ds_sd_path_allowed(const char *sd_rel)
{
	if (!sd_rel || !*sd_rel || sd_rel[0] == '/')
		return false;
	if (strstr(sd_rel, "..") != NULL || strchr(sd_rel, '\\') != NULL)
		return false;
	if (strncmp(sd_rel, "linux/", 6) == 0 && sd_rel[6] != '\0')
		return true;
	if (strncmp(sd_rel, "luma/payloads/", 14) == 0) {
		const char *base = sd_rel + 14;
		if (strchr(base, '/') != NULL)
			return false;
		size_t bl = strlen(base);
		if (strcmp(base, "GodMode9.firm") == 0)
			return false;
		return bl > 5 && strcmp(base + bl - 5, ".firm") == 0;
	}
	if (strncmp(sd_rel, "gm9/scripts/", 12) == 0) {
		const char *base = sd_rel + 12;
		if (strchr(base, '/') != NULL)
			return false;
		size_t bl = strlen(base);
		return bl > 4 && strcmp(base + bl - 4, ".gm9") == 0;
	}
	return false;
}

typedef struct {
	char sha256[65];
	size_t size;
	bool keep_if_exists;
	char romfs_rel[128];
	char sd_rel[128];
} ManifestEntry;

static int parse_manifest(const char *manifest_path,
			  char *version_out, size_t version_cap,
			  ManifestEntry *entries, int max_entries)
{
	FILE *f = fopen(manifest_path, "rb");
	if (!f)
		return -1;
	char line[512];
	int count = 0;
	if (version_out && version_cap > 0)
		version_out[0] = '\0';

	while (fgets(line, sizeof(line), f)) {
		size_t l = strlen(line);
		while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
			line[--l] = '\0';
		if (line[0] == '\0' || line[0] == '#')
			continue;
		if (strncmp(line, "VERSION ", 8) == 0) {
			if (version_out && version_cap > 0)
				snprintf(version_out, version_cap, "%s", line + 8);
			continue;
		}
		if (strncmp(line, "FILE ", 5) == 0 && count < max_entries) {
			char mode[16] = {0};
			unsigned long sz = 0;
			ManifestEntry *e = &entries[count];
			memset(e, 0, sizeof(*e));
			if (sscanf(line + 5, "%64s %lu %15s %127s %127s",
				   e->sha256, &sz, mode, e->romfs_rel, e->sd_rel) == 5) {
				if (!l3ds_sd_path_allowed(e->sd_rel) ||
				    strstr(e->romfs_rel, "..") != NULL) {
					fclose(f);
					return -2;
				}
				e->size = (size_t)sz;
				e->keep_if_exists = (strcmp(mode, "keep") == 0);
				count++;
			}
		}
	}
	fclose(f);
	return count;
}

static void join_path(const char *root, const char *rel, char *out, size_t cap)
{
	size_t rl = strlen(root);
	bool has_slash = (rl > 0 && root[rl - 1] == '/');
	snprintf(out, cap, "%s%s%s", root, has_slash ? "" : "/", rel);
}

bool l3ds_sd_files_up_to_date(const char *romfs_root, const char *sd_root,
			      char *ver_out, size_t ver_cap)
{
	char mpath[280];
	join_path(romfs_root, "manifest.txt", mpath, sizeof(mpath));
	ManifestEntry entries[32];
	int n = parse_manifest(mpath, ver_out, ver_cap, entries, 32);
	if (n <= 0)
		return false;

	/* Fast path: check saved version marker + verify all files exist */
	for (int i = 0; i < n; i++) {
		char dst[320];
		join_path(sd_root, entries[i].sd_rel, dst, sizeof(dst));
		struct stat st;
		if (stat(dst, &st) != 0 || !S_ISREG(st.st_mode))
			return false;
		if (entries[i].keep_if_exists)
			continue;
		/* DTB files may have patched /chosen/bootargs (slightly different size);
		 * check version marker for those, exact size for immutable binaries. */
		size_t dl = strlen(entries[i].sd_rel);
		bool is_dtb = (dl > 4 && strcmp(entries[i].sd_rel + dl - 4, ".dtb") == 0);
		if (!is_dtb && (size_t)st.st_size != entries[i].size)
			return false;
	}

	char stamp_path[320];
	join_path(sd_root, "linux/.bundle_version", stamp_path, sizeof(stamp_path));
	FILE *sf = fopen(stamp_path, "rb");
	if (!sf)
		return false;
	char stamp[64] = {0};
	if (fgets(stamp, sizeof(stamp), sf)) {
		size_t sl = strlen(stamp);
		while (sl > 0 && (stamp[sl - 1] == '\n' || stamp[sl - 1] == '\r'))
			stamp[--sl] = '\0';
	}
	fclose(sf);
	return (ver_out && ver_out[0] != '\0') ? (strcmp(stamp, ver_out) == 0) : (stamp[0] != '\0');
}

int l3ds_sd_install_from_manifest(const char *romfs_root, const char *sd_root,
				  bool force, L3dsProgressCb cb, void *userdata,
				  L3dsInstallResult *res)
{
	L3dsInstallResult local;
	if (!res)
		res = &local;
	memset(res, 0, sizeof(*res));

	char mpath[280];
	join_path(romfs_root, "manifest.txt", mpath, sizeof(mpath));
	ManifestEntry entries[32];
	int n = parse_manifest(mpath, res->bundle_version,
			       sizeof(res->bundle_version), entries, 32);
	if (n == -2) {
		snprintf(res->error, sizeof(res->error),
			 "manifest rejected: disallowed SD path");
		return -1;
	}
	if (n <= 0) {
		snprintf(res->error, sizeof(res->error),
			 "missing or empty romfs manifest");
		return -1;
	}

	for (int i = 0; i < n; i++) {
		const ManifestEntry *e = &entries[i];
		char src[320], dst[320];
		join_path(romfs_root, e->romfs_rel, src, sizeof(src));
		join_path(sd_root, e->sd_rel, dst, sizeof(dst));
		res->files_checked++;

		if (cb)
			cb(e->sd_rel, i, n, userdata);

		struct stat st;
		bool exists = (stat(dst, &st) == 0 && S_ISREG(st.st_mode));
		if (exists && e->keep_if_exists) {
			res->files_skipped++;
			continue;
		}
		if (exists && !force && (size_t)st.st_size == e->size) {
			char cur_hex[65];
			if (l3ds_sha256_file(dst, cur_hex, NULL) == 0 &&
			    strcmp(cur_hex, e->sha256) == 0) {
				res->files_skipped++;
				continue;
			}
		}

		char got_hex[65];
		if (l3ds_copy_file_verified(src, dst, got_hex,
					    res->error, sizeof(res->error)) != 0)
			return -1;
		if (strcmp(got_hex, e->sha256) != 0) {
			snprintf(res->error, sizeof(res->error),
				 "bundled %s checksum mismatch", e->romfs_rel);
			return -1;
		}
		res->files_updated++;
	}

	if (cb)
		cb("done", n, n, userdata);

	/* linux3ds-enhanced rename: the chainloader payload used to be called
	 * linux3ds_wifi.firm. Remove that old copy of our own payload so Luma's
	 * START menu does not list two entries. Nothing else is touched. */
	{
		char legacy[320];
		join_path(sd_root, L3DS_LEGACY_PAYLOAD_REL, legacy, sizeof(legacy));
		struct stat lst;
		if (stat(legacy, &lst) == 0 && S_ISREG(lst.st_mode) && remove(legacy) == 0)
			res->files_updated++;
		join_path(sd_root, "README-linux3ds-wifi.txt", legacy, sizeof(legacy));
		(void)remove(legacy);
	}

	/* Record installed bundle version stamp */
	if (res->bundle_version[0] != '\0') {
		char stamp_path[320], content[80];
		join_path(sd_root, "linux/.bundle_version", stamp_path, sizeof(stamp_path));
		int cl = snprintf(content, sizeof(content), "%s\n", res->bundle_version);
		(void)l3ds_write_file_atomic(stamp_path, content, (size_t)cl, NULL, 0);
	}
	return 0;
}

static int remove_tree(const char *path, int *removed_count)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return 0;
	if (!S_ISDIR(st.st_mode)) {
		if (remove(path) == 0 && removed_count)
			(*removed_count)++;
		return 0;
	}
	DIR *d = opendir(path);
	if (!d)
		return -1;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
			continue;
		char child[384];
		snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		(void)remove_tree(child, removed_count);
	}
	closedir(d);
	if (rmdir(path) == 0 && removed_count)
		(*removed_count)++;
	return 0;
}

int l3ds_sd_uninstall(const char *sd_root, bool keep_logs,
		      int *removed_count, char *err, size_t err_cap)
{
	int count = 0;
	char luma_dir[280], linux_dir[280];
	join_path(sd_root, "luma", luma_dir, sizeof(luma_dir));
	join_path(sd_root, "linux", linux_dir, sizeof(linux_dir));

	/* 1. Always recover/restore any temporary /luma/agb.firm first */
	bool rec = false;
	if (l3ds_wrapper_recover(luma_dir, linux_dir, &rec, err, err_cap) != 0)
		return -1;
	if (rec)
		count++;

	/* 2. Remove our chainloader payload and GM9 fallback script only */
	static const char *const single_files[] = {
		L3DS_PAYLOAD_REL,
		L3DS_LEGACY_PAYLOAD_REL,
		"gm9/scripts/linux3ds_dump_nwm.gm9",
		"README-linux3ds-enhanced.txt",
		"README-linux3ds-wifi.txt",
	};
	for (size_t i = 0; i < sizeof(single_files) / sizeof(single_files[0]); i++) {
		char p[320];
		join_path(sd_root, single_files[i], p, sizeof(p));
		if (remove(p) == 0)
			count++;
	}

	/* 3. Remove /linux contents (optionally preserving /linux/logs) */
	if (keep_logs) {
		DIR *d = opendir(linux_dir);
		if (d) {
			struct dirent *ent;
			while ((ent = readdir(d)) != NULL) {
				if (strcmp(ent->d_name, ".") == 0 ||
				    strcmp(ent->d_name, "..") == 0 ||
				    strcmp(ent->d_name, "logs") == 0)
					continue;
				char child[600];
				snprintf(child, sizeof(child), "%s/%s",
					 linux_dir, ent->d_name);
				(void)remove_tree(child, &count);
			}
			closedir(d);
		}
	} else {
		(void)remove_tree(linux_dir, &count);
	}

	if (removed_count)
		*removed_count = count;
	return 0;
}
