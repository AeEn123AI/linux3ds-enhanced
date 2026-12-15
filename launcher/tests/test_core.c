/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "boot_trace.h"
#include "clock_sync.h"
#include "crypto_util.h"
#include "distro.h"
#include "dtb_patch.h"
#include "luma_launch.h"
#include "net_dl.h"
#include "nwm_fw.h"
#include "sd_install.h"
#include "settings.h"
#include "ui.h"
#include "wifi_cfg.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass = 0;

#define RUN_TEST(fn) do { \
	fn(); \
	g_pass++; \
	printf("  [PASS] %s\n", #fn); \
} while (0)

static void make_tmpdir(char out[128])
{
	strcpy(out, "/tmp/l3ds-test-XXXXXX");
	assert(mkdtemp(out) != NULL);
}

static void write_str(const char *path, const char *s)
{
	assert(l3ds_write_file_atomic(path, s, strlen(s), NULL, 0) == 0);
}

static char *read_str(const char *path)
{
	FILE *f = fopen(path, "rb");
	assert(f != NULL);
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *b = malloc((size_t)sz + 1);
	assert(b != NULL);
	assert(fread(b, 1, (size_t)sz, f) == (size_t)sz);
	b[sz] = '\0';
	fclose(f);
	return b;
}

static void test_crypto_vectors(void)
{
	uint8_t d256[32];
	char hex[65];

	/* NIST SHA-256("") */
	l3ds_sha256("", 0, d256);
	l3ds_hex_encode(d256, 32, hex);
	assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

	/* NIST SHA-256("abc") */
	l3ds_sha256("abc", 3, d256);
	l3ds_hex_encode(d256, 32, hex);
	assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

	/* SHA-1("abc") */
	uint8_t d1[20];
	l3ds_sha1("abc", 3, d1);
	l3ds_hex_encode(d1, 20, hex);
	assert(strcmp(hex, "a9993e364706816aba3e25717850c26c9cd0d89d") == 0);

	/* IEEE 802.11i WPA-PSK test vector: pass="password", ssid="IEEE", 4096 iters */
	uint8_t psk[32];
	l3ds_pbkdf2_sha1((const uint8_t *)"password", 8,
			 (const uint8_t *)"IEEE", 4, 4096, psk, 32);
	l3ds_hex_encode(psk, 32, hex);
	assert(strcmp(hex, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e") == 0);

	/* CRC-16/ARC ("123456789") == 0xBB3D (matches libcrc crc_16) */
	assert(l3ds_crc16_arc("123456789", 9) == 0xBB3Du);
}

static void test_wifi_cfg_empty_and_malformed(void)
{
	uint8_t blk[L3DS_CFG_WIFI_BLOCK_SIZE];
	memset(blk, 0, sizeof(blk));
	L3dsWifiSlot sl;
	assert(l3ds_wifi_parse_cfg_slot(blk, sizeof(blk), 0, &sl) == 1);
	assert(!sl.valid);
	assert(l3ds_wifi_parse_cfg_slot(blk, 100, 0, &sl) == -1);
	assert(l3ds_wifi_parse_cfg_slot(blk, sizeof(blk), 3, &sl) == -1);
}

static void test_wifi_cfg_wpa2_verified_psk_and_static_proxy(void)
{
	L3dsWifiSlot in = {0};
	const char *ssid = "IEEE";
	const char *pass = "password";
	in.ssid_len = (uint8_t)strlen(ssid);
	memcpy(in.ssid, ssid, in.ssid_len);
	in.security = L3DS_SEC_WPA2_AES;
	in.passphrase_len = (uint8_t)strlen(pass);
	memcpy(in.passphrase, pass, in.passphrase_len);
	l3ds_pbkdf2_sha1((const uint8_t *)pass, 8, (const uint8_t *)ssid, 4,
			 4096, in.psk, 32);
	in.has_psk = true;
	in.use_dhcp = false;
	in.auto_dns = false;
	in.ip[0] = 192; in.ip[1] = 168; in.ip[2] = 1; in.ip[3] = 77;
	in.gateway[0] = 192; in.gateway[1] = 168; in.gateway[2] = 1; in.gateway[3] = 1;
	in.netmask[0] = 255; in.netmask[1] = 255; in.netmask[2] = 255; in.netmask[3] = 0;
	in.dns1[0] = 1; in.dns1[1] = 1; in.dns1[2] = 1; in.dns1[3] = 1;
	in.dns2[0] = 9; in.dns2[1] = 9; in.dns2[2] = 9; in.dns2[3] = 9;
	in.use_proxy = true;
	in.proxy_auth = true;
	in.proxy_port = 8080;
	strcpy(in.proxy_host, "proxy.lan");
	strcpy(in.proxy_user, "alfie");
	strcpy(in.proxy_pass, "s3cr3t");
	in.mtu = 1492;

	uint8_t blk[L3DS_CFG_WIFI_BLOCK_SIZE];
	assert(l3ds_wifi_encode_cfg_slot(&in, blk) == 0);

	L3dsWifiSlot out;
	assert(l3ds_wifi_parse_cfg_slot(blk, sizeof(blk), 0, &out) == 0);
	assert(out.valid && out.crc_ok && !out.from_wps);
	assert(out.has_psk && out.psk_verified);
	assert(strcmp(out.ssid_display, "IEEE") == 0);
	assert(!out.use_dhcp && !out.auto_dns);
	assert(out.ip[3] == 77 && out.gateway[3] == 1 && out.dns1[0] == 1 && out.dns2[0] == 9);
	assert(out.use_proxy && out.proxy_auth && out.proxy_port == 8080);
	assert(strcmp(out.proxy_host, "proxy.lan") == 0);
	assert(strcmp(out.proxy_user, "alfie") == 0);
	assert(strcmp(out.proxy_pass, "s3cr3t") == 0);
	assert(out.mtu == 1492);

	/* Corrupt one byte after CRC -> crc_ok must drop to false */
	blk[0x40F] ^= 1;
	L3dsWifiSlot badcrc;
	assert(l3ds_wifi_parse_cfg_slot(blk, sizeof(blk), 0, &badcrc) == 0);
	assert(!badcrc.crc_ok);

	/* Format wpa_supplicant.conf -> should emit raw 64-hex PSK, NOT plaintext "password" */
	L3dsWifiImport imp = {0};
	imp.slots[0] = out;
	imp.valid_count = 1;
	char wpa[2048];
	assert(l3ds_wifi_format_wpa_conf(&imp, L3DS_SLOT_SEL_ALL, NULL, "gb", wpa, sizeof(wpa)) == 1);
	assert(strstr(wpa, "country=GB") != NULL);
	assert(strstr(wpa, "ssid=\"IEEE\"") != NULL);
	assert(strstr(wpa, "psk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e") != NULL);
	assert(strstr(wpa, "\"password\"") == NULL);
	assert(strstr(wpa, "priority=3") != NULL);

	/* Net profiles */
	char np[1024];
	assert(l3ds_wifi_format_net_profiles(&imp, L3DS_SLOT_SEL_ALL, true, true, np, sizeof(np)) == 0);
	assert(strstr(np, "IEEE|0|192.168.1.77|255.255.255.0|192.168.1.1|0|1.1.1.1|9.9.9.9|1492|http://alfie:s3cr3t@proxy.lan:8080") != NULL);

	/* With proxy disabled, password must not appear */
	assert(l3ds_wifi_format_net_profiles(&imp, L3DS_SLOT_SEL_ALL, true, false, np, sizeof(np)) == 0);
	assert(strstr(np, "s3cr3t") == NULL);
}

static void test_wifi_cfg_wep_wps_escaping_and_priority(void)
{
	L3dsWifiImport imp = {0};

	/* Slot 0: WPS secondary network struct (0xAC), WEP-64 10-hex key */
	L3dsWifiSlot s0 = {0};
	s0.from_wps = true;
	const char *n0 = "My \"Quoted\"\\AP";
	s0.ssid_len = (uint8_t)strlen(n0);
	memcpy(s0.ssid, n0, s0.ssid_len);
	s0.security = L3DS_SEC_WEP_64;
	strcpy(s0.passphrase, "0123456789");
	s0.passphrase_len = 10;
	s0.use_dhcp = true;
	s0.auto_dns = true;
	uint8_t b0[L3DS_CFG_WIFI_BLOCK_SIZE];
	assert(l3ds_wifi_encode_cfg_slot(&s0, b0) == 0);
	assert(l3ds_wifi_parse_cfg_slot(b0, sizeof(b0), 0, &imp.slots[0]) == 0);
	assert(imp.slots[0].from_wps && imp.slots[0].crc_ok);

	/* Slot 1: Non-ASCII UTF-8 SSID, Open network */
	L3dsWifiSlot s1 = {0};
	const uint8_t n1[] = { 'C', 'a', 'f', 0xC3, 0xA9 };
	s1.ssid_len = sizeof(n1);
	memcpy(s1.ssid, n1, sizeof(n1));
	s1.security = L3DS_SEC_OPEN;
	s1.use_dhcp = true;
	s1.auto_dns = true;
	uint8_t b1[L3DS_CFG_WIFI_BLOCK_SIZE];
	assert(l3ds_wifi_encode_cfg_slot(&s1, b1) == 0);
	assert(l3ds_wifi_parse_cfg_slot(b1, sizeof(b1), 1, &imp.slots[1]) == 0);

	/* Slot 2: WPA-TKIP with unverified PSK -> falls back to escaped plaintext */
	L3dsWifiSlot s2 = {0};
	strcpy((char *)s2.ssid, "LegacyBox");
	s2.ssid_len = 9;
	s2.security = L3DS_SEC_WPA_TKIP;
	strcpy(s2.passphrase, "p@ss\"word\\1");
	s2.passphrase_len = (uint8_t)strlen(s2.passphrase);
	memset(s2.psk, 0xAB, 32); /* intentionally wrong PSK */
	s2.has_psk = true;
	s2.use_dhcp = true;
	s2.auto_dns = true;
	s2.mtu = 300; /* out of range -> clamped to 1400 */
	uint8_t b2[L3DS_CFG_WIFI_BLOCK_SIZE];
	assert(l3ds_wifi_encode_cfg_slot(&s2, b2) == 0);
	assert(l3ds_wifi_parse_cfg_slot(b2, sizeof(b2), 2, &imp.slots[2]) == 0);
	assert(!imp.slots[2].psk_verified);
	assert(imp.slots[2].mtu == 1400);
	imp.valid_count = 3;

	char wpa[4096];
	assert(l3ds_wifi_format_wpa_conf(&imp, L3DS_SLOT_SEL_ALL, NULL, "", wpa, sizeof(wpa)) == 3);
	assert(strstr(wpa, "ssid=\"My \\\"Quoted\\\"\\\\AP\"") != NULL);
	assert(strstr(wpa, "wep_key0=0123456789") != NULL);
	assert(strstr(wpa, "priority=3") != NULL);
	assert(strstr(wpa, "ssid=436166c3a9") != NULL);
	assert(strstr(wpa, "priority=2") != NULL);
	assert(strstr(wpa, "proto=WPA") != NULL);
	assert(strstr(wpa, "pairwise=TKIP") != NULL);
	assert(strstr(wpa, "psk=\"p@ss\\\"word\\\\1\"") != NULL);
	assert(strstr(wpa, "priority=1") != NULL);

	/* Single slot selection */
	assert(l3ds_wifi_format_wpa_conf(&imp, L3DS_SLOT_SEL_SLOT2, NULL, "", wpa, sizeof(wpa)) == 1);
	assert(strstr(wpa, "ssid=436166c3a9") != NULL);
	assert(strstr(wpa, "LegacyBox") == NULL);

	/* Manual override */
	L3dsWifiManual m = { .security = L3DS_SEC_WPA2_AES };
	strcpy(m.ssid, "IEEE");
	strcpy(m.passphrase, "password");
	assert(l3ds_wifi_format_wpa_conf(&imp, L3DS_SLOT_SEL_MANUAL, &m, "US", wpa, sizeof(wpa)) == 1);
	assert(strstr(wpa, "country=US") != NULL);
	assert(strstr(wpa, "psk=f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e") != NULL);
}

static void test_secret_redaction(void)
{
	char out[256];
	l3ds_redact_secrets("ssid=\"HomeWiFi\" psk=\"super\\\"secret\" ok", out, sizeof(out));
	assert(strstr(out, "HomeWiFi") != NULL);
	assert(strstr(out, "super") == NULL);
	assert(strstr(out, "psk=<redacted>") != NULL);

	l3ds_redact_secrets("psk=0123456789abcdef0123456789abcdef", out, sizeof(out));
	assert(strcmp(out, "psk=<redacted>") == 0);

	l3ds_redact_secrets("ROOT_PASSWORD=hunter2", out, sizeof(out));
	assert(strcmp(out, "ROOT_PASSWORD=<redacted>") == 0);

	l3ds_redact_secrets("wep_key0=DEADBEEF00", out, sizeof(out));
	assert(strcmp(out, "wep_key0=<redacted>") == 0);

	l3ds_redact_secrets("proxy=http://alice:topsecret@10.0.0.1:3128/test", out, sizeof(out));
	assert(strstr(out, "topsecret") == NULL);
	assert(strstr(out, "http://alice:<redacted>@10.0.0.1:3128/test") != NULL);
}

static void test_luma_checks_and_wrapper_tx(void)
{
	L3dsLumaStatus st;
	/* v13.3.3, v13.4, v13.5 accepted on SD */
	assert(l3ds_luma_check_release((13u << 24) | (3u << 16) | (3u << 8), 0x55D694FBu, true, true, &st));
	assert(l3ds_luma_check_release((13u << 24) | (4u << 16), 0xB3282131u, true, true, &st));
	assert(l3ds_luma_check_release((13u << 24) | (5u << 16), 0xA50BF165u, true, true, &st));
	/* Reject dev, CTRNAND, wrong commit, unknown version */
	assert(!l3ds_luma_check_release((13u << 24) | (4u << 16), 0xB3282131u, false, true, &st));
	assert(!l3ds_luma_check_release((13u << 24) | (4u << 16), 0xB3282131u, true, false, &st));
	assert(!l3ds_luma_check_release((13u << 24) | (4u << 16), 0x12345678u, true, true, &st));
	assert(!l3ds_luma_check_release((13u << 24) | (6u << 16), 0xA50BF165u, true, true, &st));

	char td[128], cfg[200], err[192];
	make_tmpdir(td);
	snprintf(cfg, sizeof(cfg), "%s/config.ini", td);

	/* UTF-8 BOM + CRLF + comment */
	write_str(cfg, "\xEF\xBB\xBF[misc]\r\nenable_external_firm_and_modules = 0\r\n"
		       "[boot]\r\nenable_external_firm_and_modules = 1 ; enabled\r\n");
	assert(l3ds_luma_check_ext_firm_config(cfg, err, sizeof(err)) == 0);

	write_str(cfg, "[boot]\nenable_external_firm_and_modules = 0\n");
	assert(l3ds_luma_check_ext_firm_config(cfg, err, sizeof(err)) != 0);

	write_str(cfg, "[boot]\nenable_external_firm_and_modules = 1\nenable_external_firm_and_modules = 1\n");
	assert(l3ds_luma_check_ext_firm_config(cfg, err, sizeof(err)) != 0);

	/* Wrapper transaction: build synthetic fake wrapper containing FIRM + L3DS-AGBW-V1-S3 */
	char luma_dir[160], linux_dir[160], wrap_src[200], active[200], backup[200];
	snprintf(luma_dir, sizeof(luma_dir), "%s/luma", td);
	snprintf(linux_dir, sizeof(linux_dir), "%s/linux", td);
	snprintf(wrap_src, sizeof(wrap_src), "%s/agb_n3ds.firm", td);
	snprintf(active, sizeof(active), "%s/agb.firm", luma_dir);
	snprintf(backup, sizeof(backup), "%s/agb.firm.linux3ds-old", luma_dir);

	uint8_t fake_wrap[2048];
	memset(fake_wrap, 0x11, sizeof(fake_wrap));
	memcpy(fake_wrap, "FIRM", 4);
	memcpy(fake_wrap + 0x500, "L3DS-AGBW-V1-S3", 15);
	assert(l3ds_write_file_atomic(wrap_src, fake_wrap, sizeof(fake_wrap), err, sizeof(err)) == 0);

	/* Case A: no pre-existing agb.firm */
	L3dsWrapperTx tx;
	assert(l3ds_wrapper_install(luma_dir, linux_dir, wrap_src, &tx, err, sizeof(err)) == 0);
	assert(!tx.backed_up_existing);
	assert(access(active, F_OK) == 0);
	assert(l3ds_wrapper_rollback(&tx, err, sizeof(err)) == 0);
	assert(access(active, F_OK) != 0);

	/* Case B: pre-existing foreign agb.firm is backed up and restored byte-for-byte */
	write_str(active, "FIRM_FOREIGN_USER_AGB_PAYLOAD_12345");
	assert(l3ds_wrapper_install(luma_dir, linux_dir, wrap_src, &tx, err, sizeof(err)) == 0);
	assert(tx.backed_up_existing);
	assert(l3ds_wrapper_is_ours(active));
	assert(access(backup, F_OK) == 0);

	/* Simulate crash recovery on next launcher startup */
	bool recovered = false;
	assert(l3ds_wrapper_recover(luma_dir, linux_dir, &recovered, err, sizeof(err)) == 0);
	assert(recovered);
	assert(access(backup, F_OK) != 0);
	char *restored = read_str(active);
	assert(strcmp(restored, "FIRM_FOREIGN_USER_AGB_PAYLOAD_12345") == 0);
	free(restored);

	/* Case C: recovery with no marker never deletes a foreign agb.firm */
	assert(l3ds_wrapper_recover(luma_dir, linux_dir, &recovered, err, sizeof(err)) == 0);
	assert(!recovered);
	assert(access(active, F_OK) == 0);

	/* Case D: recovery when NO backup exists (temp wrapper + marker backup=0) */
	assert(remove(active) == 0);
	assert(l3ds_wrapper_install(luma_dir, linux_dir, wrap_src, &tx, err, sizeof(err)) == 0);
	assert(!tx.backed_up_existing && access(backup, F_OK) != 0);
	assert(l3ds_wrapper_recover(luma_dir, linux_dir, &recovered, err, sizeof(err)) == 0);
	assert(recovered);
	assert(access(active, F_OK) != 0);
	assert(access(tx.marker_path, F_OK) != 0);

	/* Case E: leftover temp wrapper with NO marker and NO backup is still removed */
	assert(l3ds_copy_file_verified(wrap_src, active, NULL, err, sizeof(err)) == 0);
	assert(access(tx.marker_path, F_OK) != 0);
	assert(l3ds_wrapper_recover(luma_dir, linux_dir, &recovered, err, sizeof(err)) == 0);
	assert(recovered);
	assert(access(active, F_OK) != 0);

	/* Case F: leftover marker claiming backup=1 while backup file is gone still removes our wrapper */
	assert(l3ds_copy_file_verified(wrap_src, active, NULL, err, sizeof(err)) == 0);
	write_str(tx.marker_path, "sha256=0000000000000000000000000000000000000000000000000000000000000000\nbackup=1\n");
	assert(l3ds_wrapper_recover(luma_dir, linux_dir, &recovered, err, sizeof(err)) == 0);
	assert(recovered);
	assert(access(active, F_OK) != 0);
	assert(access(tx.marker_path, F_OK) != 0);

	/* Clean up tmp */
	char cmd[200];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", td);
	assert(system(cmd) == 0);
}

static void test_dtb_patch_real(void)
{
	const char *dtbs[2] = {
		"../../package/sd/linux/nintendo3ds_ctr.dtb",
		"../../package/sd/linux/nintendo3ds_ktr.dtb",
	};
	char td[128];
	make_tmpdir(td);

	for (int i = 0; i < 2; i++) {
		if (access(dtbs[i], R_OK) != 0)
			continue;
		char outp[200], err[128];
		snprintf(outp, sizeof(outp), "%s/out_%d.dtb", td, i);

		/* Grow bootargs */
		assert(l3ds_dtb_patch_file(dtbs[i], outp, 7, "VGA8x8",
					   "quiet custom_opt=42\ninjected",
					   err, sizeof(err)) == 0);
		FILE *f = fopen(outp, "rb");
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		uint8_t *buf = malloc((size_t)sz);
		assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
		fclose(f);
		char got[512];
		assert(l3ds_dtb_get_bootargs(buf, (size_t)sz, got, sizeof(got)) == 0);
		assert(strstr(got, "rdinit=/init") != NULL);
		assert(strstr(got, "loglevel=7") != NULL);
		assert(strstr(got, "panic=0") != NULL);
		assert(strstr(got, "fbcon=font:VGA8x8") != NULL);
		assert(strstr(got, "custom_opt=42") != NULL);
		assert(strchr(got, '\n') == NULL);
		free(buf);

		/* Verify external dtc/fdtget and check-safety.sh accept the patched DTB */
		char cmd[640];
		snprintf(cmd, sizeof(cmd),
			 "fdtget '%s' /chosen linux,initrd-start >/dev/null && "
			 "../../scripts/check-safety.sh dtb '%s' >/dev/null",
			 outp, outp);
		assert(system(cmd) == 0);

		/* Shrink bootargs back down */
		assert(l3ds_dtb_patch_file(dtbs[i], outp, 3, "", "", err, sizeof(err)) == 0);
		assert(system(cmd) == 0);
	}

	char cmd[200];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", td);
	assert(system(cmd) == 0);
}

static void test_nwm_build_and_validate(void)
{
	char td[128], sample[200], fw[200], cmd[640];
	make_tmpdir(td);
	snprintf(sample, sizeof(sample), "%s/nwm.app", td);
	snprintf(fw, sizeof(fw), "%s/fw.bin", td);
	snprintf(cmd, sizeof(cmd),
		 "python3 ../../tools/ar6014-fwextract/test_fwextract.py --make-sample '%s' '%s' >/dev/null",
		 sample, fw);
	assert(system(cmd) == 0);

	L3dsNwmInfo info;
	assert(l3ds_nwm_validate_file(sample, &info) == 0);
	assert(info.valid);
	assert(info.container_size > 88);

	/* Extract ExHeader + .code and reconstruct via l3ds_nwm_build_ncch */
	FILE *f = fopen(sample, "rb");
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *raw = malloc((size_t)sz);
	assert(fread(raw, 1, (size_t)sz, f) == (size_t)sz);
	fclose(f);

	uint32_t exefs_off = (uint32_t)(raw[0x1A0] | (raw[0x1A1] << 8) |
					(raw[0x1A2] << 16) | (raw[0x1A3] << 24)) * 0x200u;
	uint32_t code_rel = 0, code_sz = 0;
	for (int k = 0; k < 10; k++) {
		const uint8_t *e = raw + exefs_off + k * 16;
		if (memcmp(e, ".code\0\0\0", 8) == 0) {
			code_rel = (uint32_t)(e[8] | (e[9] << 8) | (e[10] << 16) | (e[11] << 24));
			code_sz = (uint32_t)(e[12] | (e[13] << 8) | (e[14] << 16) | (e[15] << 24));
			break;
		}
	}
	assert(code_sz > 0);
	uint8_t *rebuilt = NULL;
	size_t rebuilt_len = 0;
	assert(l3ds_nwm_build_ncch(NULL, raw + 0x200,
				   raw + exefs_off + 0x200 + code_rel, code_sz,
				   L3DS_TID_NWM_N3DS_SAFE,
				   &rebuilt, &rebuilt_len) == 0);
	L3dsNwmInfo info2;
	if (l3ds_nwm_validate_ncch(rebuilt, rebuilt_len, &info2) != 0) {
		fprintf(stderr, "validate rebuilt failed: %s\n", info2.error);
		assert(0);
	}
	assert(info2.valid && info2.title_id == L3DS_TID_NWM_N3DS_SAFE);
	assert(info2.container_size == info.container_size);
	/* v0.4.2: hashes used to compare launcher vs GodMode9 dumps */
	assert(strlen(info.fw_sha256) == 64 && strlen(info.code_sha256) == 64);
	assert(strcmp(info.fw_sha256, info2.fw_sha256) == 0);
	assert(strcmp(info.code_sha256, info2.code_sha256) == 0);
	assert(strcmp(info.fw_sha256, info.code_sha256) != 0);
	assert(strstr(l3ds_nwm_result_hint(0xE0C046F9u), "761") != NULL);
	assert(strstr(l3ds_nwm_result_hint(0xE0E046BEu), "702") != NULL);
	assert(strstr(l3ds_nwm_result_hint(0xD0401834u), "WouldBlock") != NULL);
	assert(strcmp(l3ds_nwm_result_hint(0x12345678u), "unknown") == 0);

	/* Clearing NoCrypto bit must fail validation */
	rebuilt[0x18F] &= ~0x04u;
	assert(l3ds_nwm_validate_ncch(rebuilt, rebuilt_len, &info2) != 0);

	free(rebuilt);
	free(raw);
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", td);
	assert(system(cmd) == 0);
}

static void test_sd_install_settings_and_uninstall(void)
{
	/* Strict path allowlist */
	assert(l3ds_sd_path_allowed("linux/zImage"));
	assert(l3ds_sd_path_allowed("luma/payloads/linux3ds_wifi.firm"));
	assert(l3ds_sd_path_allowed(L3DS_PAYLOAD_REL));
	assert(l3ds_sd_path_allowed("gm9/scripts/linux3ds_dump_nwm.gm9"));
	assert(!l3ds_sd_path_allowed("boot.firm"));
	assert(!l3ds_sd_path_allowed("boot9strap/boot9strap.firm"));
	assert(!l3ds_sd_path_allowed("luma/config.ini"));
	assert(!l3ds_sd_path_allowed("luma/payloads/GodMode9.firm"));
	assert(!l3ds_sd_path_allowed("linux/../boot.firm"));
	assert(!l3ds_sd_path_allowed("/linux/zImage"));

	char td[128], romfs[160], sd[160], p[384];
	make_tmpdir(td);
	snprintf(romfs, sizeof(romfs), "%s/romfs", td);
	snprintf(sd, sizeof(sd), "%s/sd", td);

	snprintf(p, sizeof(p), "%s/linux/zImage", romfs);
	write_str(p, "FAKE_ZIMAGE_V1");
	char sha_z[65];
	assert(l3ds_sha256_file(p, sha_z, NULL) == 0);

	snprintf(p, sizeof(p), "%s/linux/config.txt", romfs);
	write_str(p, "AUTO_TEST=1\n");
	char sha_c[65];
	assert(l3ds_sha256_file(p, sha_c, NULL) == 0);

	char manifest[512];
	snprintf(manifest, sizeof(manifest),
		 "VERSION 7.3.7-test1\n"
		 "FILE %s 14 update linux/zImage linux/zImage\n"
		 "FILE %s 12 keep linux/config.txt linux/config.txt\n",
		 sha_z, sha_c);
	snprintf(p, sizeof(p), "%s/manifest.txt", romfs);
	write_str(p, manifest);

	L3dsInstallResult r;
	assert(l3ds_sd_install_from_manifest(romfs, sd, false, NULL, NULL, &r) == 0);
	assert(r.files_updated == 2 && r.files_skipped == 0);

	/* Edit user's config.txt -> re-run must keep it and skip unchanged zImage */
	snprintf(p, sizeof(p), "%s/linux/config.txt", sd);
	write_str(p, "AUTO_TEST=0\n");
	assert(l3ds_sd_install_from_manifest(romfs, sd, false, NULL, NULL, &r) == 0);
	assert(r.files_updated == 0 && r.files_skipped == 2);
	char *uc = read_str(p);
	assert(strcmp(uc, "AUTO_TEST=0\n") == 0);
	free(uc);

	char ver[64];
	assert(l3ds_sd_files_up_to_date(romfs, sd, ver, sizeof(ver)));
	assert(strcmp(ver, "7.3.7-test1") == 0);

	/* Settings save/load roundtrip: password NOT written to launcher.ini */
	L3dsSettings s;
	l3ds_settings_defaults(&s);
	s.wifi_slot = L3DS_SLOT_SEL_SLOT2;
	strcpy(s.country, "GB");
	s.boot_mode = L3DS_BOOT_SHELL_ONLY;
	assert(s.shell_wifi == true);
	s.shell_wifi = false;
	s.log_level = 7;
	s.wifi_debug = 2;
	s.ssh_enable = false;
	strcpy(s.cmdline_extra, "debug=1");
	strcpy(s.root_password, "mySecretPw");

	char ini[256], ctxt[256];
	snprintf(ini, sizeof(ini), "%s/linux/launcher.ini", sd);
	snprintf(ctxt, sizeof(ctxt), "%s/linux/config.txt", sd);
	assert(l3ds_settings_save_ini(&s, ini) == 0);
	assert(l3ds_settings_export_config_txt(&s, NULL, ctxt) == 0);

	char *ini_body = read_str(ini);
	assert(strstr(ini_body, "mySecretPw") == NULL);
	free(ini_body);

	L3dsSettings s2;
	assert(l3ds_settings_load(&s2, ini, ctxt) == 0);
	assert(s2.wifi_slot == L3DS_SLOT_SEL_SLOT2);
	assert(strcmp(s2.country, "GB") == 0);
	assert(s2.boot_mode == L3DS_BOOT_SHELL_ONLY);
	assert(s2.shell_wifi == false);
	assert(s2.log_level == 7 && s2.wifi_debug == 2 && !s2.ssh_enable);
	char *ct_body = read_str(ctxt);
	assert(strstr(ct_body, "SHELL_WIFI=0") != NULL);
	free(ct_body);
	assert(strcmp(s2.cmdline_extra, "debug=1") == 0);
	assert(strcmp(s2.root_password, "mySecretPw") == 0);

	/* Last boot info + redacted log reader */
	char ldir[256];
	snprintf(ldir, sizeof(ldir), "%s/linux", sd);
	snprintf(p, sizeof(p), "%s/logs/latest.txt", ldir);
	write_str(p, "/mnt/sd/linux/logs/003\n");
	snprintf(p, sizeof(p), "%s/logs/003/summary.txt", ldir);
	write_str(p, "sdio=0x0271:0x0201\nfirmware=ok\nwlan0=ok\ndhcp=192.168.1.42\n");
	L3dsLastBootInfo lbi;
	l3ds_read_last_boot(ldir, &lbi);
	assert(lbi.found && strcmp(lbi.dir_name, "003") == 0);
	assert(strcmp(lbi.last_ip, "192.168.1.42") == 0);

	/* Uninstall preserving logs */
	snprintf(p, sizeof(p), "%s/boot.firm", sd);
	write_str(p, "KEEP_LUMA_BOOT_FIRM");
	int removed = 0;
	char err[128];
	assert(l3ds_sd_uninstall(sd, true, &removed, err, sizeof(err)) == 0);
	assert(removed > 0);
	assert(access(p, F_OK) == 0); /* boot.firm untouched! */
	snprintf(p, sizeof(p), "%s/logs/003/summary.txt", ldir);
	assert(access(p, F_OK) == 0); /* logs preserved! */
	snprintf(p, sizeof(p), "%s/zImage", ldir);
	assert(access(p, F_OK) != 0); /* zImage removed! */

	char cmd[200];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", td);
	assert(system(cmd) == 0);
}

struct mock_read_ctx {
	const uint8_t *data;
	size_t size;
	int mode; /* 0=strict full-size, 1=always E0C046F9, 2=short reads, 3=reject >64K */
	int calls;
};

static int32_t mock_read_fn(void *vctx, uint32_t *got, uint64_t off,
			    void *buf, uint32_t len)
{
	struct mock_read_ctx *c = (struct mock_read_ctx *)vctx;
	c->calls++;
	*got = 0;
	if (c->mode == 0) {
		/* Retail Process9 ExeFS rule: must read exact filesize from offset 0. */
		if (off != 0 || len != c->size)
			return (int32_t)0xE0C046F9u;
		memcpy(buf, c->data, len);
		*got = len;
		return 0;
	}
	if (c->mode == 1)
		return (int32_t)0xE0C046F9u;
	if (c->mode == 2) {
		uint32_t n = len > 30000u ? 30000u : len;
		if (off + n > c->size)
			return (int32_t)0xC8804478u;
		memcpy(buf, c->data + off, n);
		*got = n;
		return 0;
	}
	if (len > 0x10000u)
		return (int32_t)0xD8E007F2u;
	if (off + len > c->size)
		return (int32_t)0xC8804478u;
	memcpy(buf, c->data + off, len);
	*got = len;
	return 0;
}

static void put_slot(char *img, unsigned i, const char *txt)
{
	char *sec = img + (size_t)i * 512u;
	memset(sec, ' ', 512);
	memcpy(sec, L3DS_TRACE_MAGIC, 14);
	memcpy(sec + 14, txt, strlen(txt));
	sec[511] = '\n';
}

static void test_ui_modes(void)
{
	assert(l3ds_ui_parse("console") == L3DS_UI_CONSOLE);
	assert(l3ds_ui_parse("browser") == L3DS_UI_BROWSER);
	assert(l3ds_ui_parse("1") == L3DS_UI_BROWSER);
	assert(l3ds_ui_parse("desktop") == L3DS_UI_XFCE);
	assert(l3ds_ui_parse("XFCE") == L3DS_UI_XFCE);
	assert(l3ds_ui_parse("icewm") == L3DS_UI_ICEWM);
	assert(l3ds_ui_parse("bogus") == L3DS_UI_CONSOLE);
	assert(l3ds_ui_parse(NULL) == L3DS_UI_CONSOLE);
	for (int m = 0; m < L3DS_UI_COUNT; m++) {
		assert(l3ds_ui_parse(l3ds_ui_cfgval((L3dsUiMode)m)) == (L3dsUiMode)m);
		assert(strlen(l3ds_ui_label((L3dsUiMode)m)) <= 15); /* fits the menu */
	}
	assert(strcmp(l3ds_ui_label(L3DS_UI_XFCE), "Desktop (XFCE)") == 0);
	assert(strcmp(l3ds_ui_label(L3DS_UI_ICEWM), "Desktop (IceWM)") == 0);
	assert(l3ds_ui_is_desktop(L3DS_UI_XFCE) && l3ds_ui_is_desktop(L3DS_UI_ICEWM));
	assert(!l3ds_ui_is_desktop(L3DS_UI_BROWSER));

	/* survives the ini round trip and lands in config.txt */
	char dir[] = "/tmp/l3ds-ui-XXXXXX";
	assert(mkdtemp(dir));
	char ini[256], cfg[256];
	snprintf(ini, sizeof(ini), "%s/launcher.ini", dir);
	snprintf(cfg, sizeof(cfg), "%s/config.txt", dir);
	L3dsSettings s, r;
	l3ds_settings_defaults(&s);
	s.ui_mode = L3DS_UI_ICEWM;
	assert(l3ds_settings_save_ini(&s, ini) == 0);
	l3ds_settings_defaults(&r);
	l3ds_settings_load(&r, ini, NULL);
	assert(r.ui_mode == L3DS_UI_ICEWM);
	assert(l3ds_settings_export_config_txt(&s, NULL, cfg) == 0);
	FILE *f = fopen(cfg, "r");
	char buf[4096];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	buf[n] = 0;
	fclose(f);
	assert(strstr(buf, "UI_MODE=icewm\n"));
	unlink(ini);
	unlink(cfg);
	rmdir(dir);
}

static void test_boot_trace_roundtrip(void)
{
	size_t len = (size_t)L3DS_TRACE_SECTORS * 512u;
	char *img = malloc(len), *img2 = malloc(len), *out = malloc(32768);
	char summary[160];
	assert(img && img2 && out);
	assert(l3ds_boot_trace_image(img, len, "stage=00_PRE_FIRMLAUNCH n3ds=1\n", NULL, 0) == 0);
	for (unsigned i = 0; i < L3DS_TRACE_SECTORS; i++)
		assert(memcmp(img + (size_t)i * 512u, L3DS_TRACE_MAGIC, 14) == 0);
	/* fresh file: summary empty, ring absent */
	assert(l3ds_boot_trace_decode(img, len, out, 32768, summary, sizeof(summary)) == L3DS_TRACE_SECTORS);
	assert(strstr(out, "00_PRE_FIRMLAUNCH") != NULL);
	assert(strstr(out, "kernel log ring") == NULL);
	/* loader + watcher + ring as firm_linux_loader writes them */
	put_slot(img, 1, "stage=06_HANDOFF_LINUX mode=seamless argc=0 a11_ok=1\n");
	put_slot(img, 2, "stage=06_HANDOFF_LINUX mode=chainload argc=2 a11_ok=1\n");
	put_slot(img, 3, "watch=final ms=1234 kstage=30 hist=00102030 ring_total=99\n");
	put_slot(img, 4, "Booting Linux on physical CPU 0x0\nLinux version 7.3.7");
	put_slot(img, 5, " #4 SMP\nctr-boottrace: seamless boot\n");
	assert(l3ds_boot_trace_decode(img, len, out, 32768, summary, sizeof(summary)) > 0);
	assert(strstr(summary, "0x30") != NULL);
	assert(strstr(out, "setup_arch done") != NULL);
	assert(strstr(out, "Linux version 7.3.7") != NULL);
	assert(strstr(out, "mode=chainload") != NULL);
	/* re-arming keeps the chainload slot, wipes the seamless ones */
	assert(l3ds_boot_trace_image(img2, len, "stage=00_PRE_FIRMLAUNCH\n", img, len) == 0);
	assert(memcmp(img2 + 2 * 512, img + 2 * 512, 512) == 0);
	assert(strstr(img2 + 512, "slot=1 empty") != NULL);
	/* old single-sector file decodes too */
	assert(l3ds_boot_trace_decode(img, 512, out, 32768, summary, sizeof(summary)) == 1);
	/* panic flag */
	put_slot(img, 3, "watch=final ms=10 kstage=80000050 hist=0\n");
	assert(l3ds_boot_trace_decode(img, len, out, 32768, summary, sizeof(summary)) > 0);
	assert(strstr(summary, "PANIC") != NULL);
	/* v0.4.2 phase 2: SD mount failed, card given back, ARM9 retook it */
	put_slot(img, 3, "watch=phase2 ms=9000 kstage=8F hist=0 w2=23/47495645 c1=1 sgi=0\n");
	assert(l3ds_boot_trace_decode(img, len, out, 32768, summary, sizeof(summary)) > 0);
	assert(strstr(summary, "given back to ARM9") != NULL);
	assert(strstr(out, "retook-SD") != NULL && strstr(out, "kernel-gave-SD-back") != NULL);
	assert(strstr(out, "SD-reinit-FAILED") == NULL);
	free(img); free(img2); free(out);
}

static void test_nwm_read_all_strategy(void)
{
	const size_t sz = 0x31234u; /* > 64 KiB and unaligned to 0x200 */
	uint8_t *src = malloc(sz);
	assert(src != NULL);
	for (size_t i = 0; i < sz; i++)
		src[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);

	uint8_t *out = NULL;
	size_t out_len = 0;

	/* 1. Strict ExeFS whole-file read succeeds in exactly 1 call. */
	struct mock_read_ctx c0 = { src, sz, 0, 0 };
	assert(l3ds_nwm_read_all_cb(sz, mock_read_fn, &c0, &out, &out_len) == 0);
	assert(c0.calls == 1 && out_len == sz && memcmp(out, src, sz) == 0);
	free(out);

	/* 2. 0xE0C046F9 fails fast in 1 call without chunked retry. */
	struct mock_read_ctx c1 = { src, sz, 1, 0 };
	assert(l3ds_nwm_read_all_cb(sz, mock_read_fn, &c1, &out, &out_len) ==
	       (int32_t)0xE0C046F9u);
	assert(c1.calls == 1 && out == NULL && out_len == 0);

	/* 3. Short read continuation drains entire buffer. */
	struct mock_read_ctx c2 = { src, sz, 2, 0 };
	assert(l3ds_nwm_read_all_cb(sz, mock_read_fn, &c2, &out, &out_len) == 0);
	assert(c2.calls > 1 && out_len == sz && memcmp(out, src, sz) == 0);
	free(out);

	/* 4. Non-0xE0C046F9 error on full-size read falls back to 64 KiB chunks. */
	struct mock_read_ctx c3 = { src, sz, 3, 0 };
	assert(l3ds_nwm_read_all_cb(sz, mock_read_fn, &c3, &out, &out_len) == 0);
	assert(c3.calls == 5 && out_len == sz && memcmp(out, src, sz) == 0);
	free(out);

	/* 5. Zero and oversized (> 8 MiB) rejected without calling read_fn. */
	struct mock_read_ctx c4 = { src, sz, 0, 0 };
	assert(l3ds_nwm_read_all_cb(0, mock_read_fn, &c4, &out, &out_len) < 0);
	assert(l3ds_nwm_read_all_cb(9u << 20, mock_read_fn, &c4, &out, &out_len) < 0);
	assert(c4.calls == 0);

	free(src);
}

static void test_distro_urls_and_yaml(void)
{
	/* Catalog invariants (only Minimal and Alpine) */
	assert(L3DS_DISTRO_COUNT == 2);
	for (int i = 0; i < L3DS_DISTRO_COUNT; i++) {
		const L3dsDistroInfo *di = l3ds_distro_info((L3dsDistroId)i);
		assert(di->id == (L3dsDistroId)i);
		assert(di->img_mb <= L3DS_ALPINE_MAX_IMG_MB);
		assert(l3ds_distro_parse(di->ini_key) == (L3dsDistroId)i);
		assert(di->name[0] && di->hw_support[0] && di->ram_req[0] &&
		       di->sd_req_label[0] && di->dl_req_label[0]);
	}
	assert(!l3ds_distro_info(L3DS_DISTRO_MINIMAL)->needs_network);
	assert(l3ds_distro_info(L3DS_DISTRO_ALPINE)->needs_network);
	assert(l3ds_distro_info(L3DS_DISTRO_ALPINE)->img_mb == 1024u);
	assert(l3ds_distro_is_alpine(L3DS_DISTRO_ALPINE));
	assert(!l3ds_distro_is_alpine(L3DS_DISTRO_MINIMAL));

	/* Legacy values from older builds must map cleanly to Alpine and never crash */
	assert(l3ds_distro_parse("alpine") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("alpine-console") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("alpine-icewm") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("alpine-xfce") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("icewm") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("xfce") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("console") == L3DS_DISTRO_ALPINE);
	assert(l3ds_distro_parse("minimal") == L3DS_DISTRO_MINIMAL);
	assert(l3ds_distro_parse("unknown") == L3DS_DISTRO_MINIMAL);
	assert(l3ds_distro_parse(NULL) == L3DS_DISTRO_MINIMAL);
	assert(l3ds_distro_info((L3dsDistroId)2)->id == L3DS_DISTRO_MINIMAL);
	assert(l3ds_distro_info((L3dsDistroId)99)->id == L3DS_DISTRO_MINIMAL);

	/* Settings INI + config.txt roundtrip (including legacy saved files) */
	char dir[128];
	make_tmpdir(dir);
	char ini[256], cfg[256];
	snprintf(ini, sizeof(ini), "%s/launcher.ini", dir);
	snprintf(cfg, sizeof(cfg), "%s/config.txt", dir);
	L3dsSettings s, r;
	l3ds_settings_defaults(&s);
	s.distro = L3DS_DISTRO_ALPINE;
	assert(l3ds_settings_save_ini(&s, ini) == 0);
	l3ds_settings_defaults(&r);
	assert(l3ds_settings_load(&r, ini, NULL) == 0);
	assert(r.distro == L3DS_DISTRO_ALPINE);
	assert(l3ds_settings_export_config_txt(&s, NULL, cfg) == 0);
	char *ctxt = read_str(cfg);
	assert(strstr(ctxt, "DISTRO=alpine\n") != NULL);
	assert(strstr(ctxt, "ALPINE_IMG=alpine/rootfs.img\n") != NULL);
	assert(strstr(ctxt, "ALPINE_PROFILE=") == NULL);
	free(ctxt);
	/* Loading from config.txt alone also recovers Alpine */
	l3ds_settings_defaults(&r);
	assert(l3ds_settings_load(&r, NULL, cfg) == 0);
	assert(r.distro == L3DS_DISTRO_ALPINE);

	/* Legacy launcher.ini + config.txt that chose removed IceWM/XFCE options */
	write_str(ini, "[boot]\ndistro=alpine-xfce\n");
	write_str(cfg, "DISTRO=alpine\nALPINE_PROFILE=xfce\nALPINE_IMG=alpine/rootfs.img\n");
	l3ds_settings_defaults(&r);
	assert(l3ds_settings_load(&r, ini, cfg) == 0);
	assert(r.distro == L3DS_DISTRO_ALPINE);

	write_str(ini, "[boot]\ndistro=alpine-icewm\n");
	write_str(cfg, "DISTRO=alpine\nALPINE_PROFILE=icewm\n");
	l3ds_settings_defaults(&r);
	assert(l3ds_settings_load(&r, ini, cfg) == 0);
	assert(r.distro == L3DS_DISTRO_ALPINE);

	/* Strict HTTPS URL / mirror / branch / filename validation */
	assert(l3ds_distro_mirror_valid("https://dl-cdn.alpinelinux.org/alpine"));
	assert(!l3ds_distro_mirror_valid("http://dl-cdn.alpinelinux.org/alpine"));
	assert(!l3ds_distro_mirror_valid("https://example.com/../etc"));
	assert(!l3ds_distro_mirror_valid("https://example.com/a b"));
	assert(!l3ds_distro_mirror_valid("file:///etc/passwd"));
	assert(l3ds_distro_branch_valid("v3.25"));
	assert(!l3ds_distro_branch_valid("../v3.25"));
	assert(!l3ds_distro_branch_valid("edge"));
	assert(!l3ds_distro_branch_valid("v3"));
	assert(l3ds_distro_filename_safe("alpine-minirootfs-3.25.0-armhf.tar.gz"));
	assert(!l3ds_distro_filename_safe("../evil.tar.gz"));
	assert(!l3ds_distro_filename_safe("/etc/passwd"));
	assert(!l3ds_distro_filename_safe(".hidden"));

	char url[256];
	assert(l3ds_distro_url_releases("https://dl-cdn.alpinelinux.org/alpine/", "v3.25",
					url, sizeof(url)) == 0);
	assert(strcmp(url, "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/armhf/latest-releases.yaml") == 0);
	assert(l3ds_distro_url_minirootfs("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
					  "alpine-minirootfs-3.25.0-armhf.tar.gz", url, sizeof(url)) == 0);
	assert(strcmp(url, "https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/armhf/alpine-minirootfs-3.25.0-armhf.tar.gz") == 0);
	assert(l3ds_distro_url_minirootfs("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
					  "../evil.tar.gz", url, sizeof(url)) != 0);
	assert(l3ds_distro_url_apkindex("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
					"main", url, sizeof(url)) == 0);
	assert(strcmp(url, "https://dl-cdn.alpinelinux.org/alpine/v3.25/main/armhf/APKINDEX.tar.gz") == 0);
	assert(l3ds_distro_url_apkindex("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
					"community", url, sizeof(url)) != 0);
	assert(l3ds_distro_url_apkindex("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
					"testing", url, sizeof(url)) != 0);
	assert(l3ds_distro_url_apk("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
				   "main", "iw", "6.17-r0", url, sizeof(url)) == 0);
	assert(strcmp(url, "https://dl-cdn.alpinelinux.org/alpine/v3.25/main/armhf/iw-6.17-r0.apk") == 0);
	assert(l3ds_distro_url_apk("https://dl-cdn.alpinelinux.org/alpine", "v3.25",
				   "community", "xfwm4", "4.20.0-r1", url, sizeof(url)) != 0);

	/* latest-releases.yaml parsing */
	const char *yaml =
		"---\n"
		"-\n"
		"  title: \"Raspberry Pi\"\n"
		"  desc: |\n"
		"    First gen Pis.\n"
		"  branch: v3.25\n"
		"  arch: armhf\n"
		"  version: 3.25.0\n"
		"  flavor: alpine-rpi\n"
		"  file: alpine-rpi-3.25.0-armhf.tar.gz\n"
		"  size: 70532338\n"
		"  sha256: bde4a790f87f6aa49a0c80d3c7dc015f60b20aa439a3f51422e303926fcc2a37\n"
		"-\n"
		"  title: \"Mini root filesystem\"\n"
		"  desc: |\n"
		"    Minimal root filesystem.\n"
		"  branch: v3.25\n"
		"  arch: armhf\n"
		"  version: 3.25.0\n"
		"  flavor: alpine-minirootfs\n"
		"  file: alpine-minirootfs-3.25.0-armhf.tar.gz\n"
		"  size: 3453337\n"
		"  sha256: 9660D96882B489D5BB748BAED1375ACC57A24802F73C90315C87CCE20470FCA3\n";
	L3dsAlpineRelease rel;
	char err[128] = {0};
	assert(l3ds_alpine_parse_releases_yaml(yaml, strlen(yaml), &rel, err, sizeof(err)) == 0);
	assert(strcmp(rel.version, "3.25.0") == 0);
	assert(strcmp(rel.file, "alpine-minirootfs-3.25.0-armhf.tar.gz") == 0);
	assert(rel.size == 3453337ULL);
	assert(strcmp(rel.sha256, "9660d96882b489d5bb748baed1375acc57a24802f73c90315c87cce20470fca3") == 0);

	/* Reject YAML with traversal filename or bad sha256 */
	const char *bad_yaml =
		"-\n"
		"  arch: armhf\n"
		"  flavor: alpine-minirootfs\n"
		"  file: ../alpine-minirootfs-3.25.0-armhf.tar.gz\n"
		"  size: 3453337\n"
		"  sha256: 9660d96882b489d5bb748baed1375acc57a24802f73c90315c87cce20470fca3\n";
	assert(l3ds_alpine_parse_releases_yaml(bad_yaml, strlen(bad_yaml), &rel, err, sizeof(err)) != 0);

	unlink(ini); unlink(cfg); rmdir(dir);
}

static void test_distro_space_math(void)
{
	const uint64_t MiB = 1024ULL * 1024ULL;
	uint64_t need = 0;

	/* 512 MiB img + 10 MiB dl + 64 MiB headroom = 586 MiB */
	assert(l3ds_distro_calc_space(586ULL * MiB, 512u, 10ULL * MiB, 0, &need));
	assert(need == 586ULL * MiB);
	assert(!l3ds_distro_calc_space(586ULL * MiB - 1ULL, 512u, 10ULL * MiB, 0, &need));

	/* Existing 512 MiB image credit reduces net requirement to 74 MiB */
	assert(l3ds_distro_calc_space(74ULL * MiB, 512u, 10ULL * MiB, 512ULL * MiB, &need));
	assert(need == 74ULL * MiB);
	assert(!l3ds_distro_calc_space(73ULL * MiB, 512u, 10ULL * MiB, 512ULL * MiB, &need));

	/* FAT32 4 GiB safety cap: > 3584 MiB always rejected */
	assert(!l3ds_distro_calc_space(64ULL * 1024ULL * MiB, 4096u, 0, 0, &need));

	/* Live statvfs on /tmp */
	uint64_t fb = 0, tb = 0;
	assert(l3ds_sd_stat_space("/tmp", &fb, &tb) == 0);
	assert(tb > 0);
}

/* Mock HTTP transport for testing resume (206), 200-restart, 416, sha256 retry & cancel */
typedef struct {
	const uint8_t *payload;
	size_t payload_len;
	int mode;      /* 0=normal/206, 1=ignore Range (200), 2=416 on resume, 3=cancel mid-way, 4=bad payload */
	int calls;
	uint64_t last_resume_from;
} MockHttpCtx;

static int mock_http_fetch(const char *url, const char *ca_bundle_path,
			   const char *part_path, uint64_t resume_from,
			   L3dsDlProgressCb prog_cb, L3dsDlProgress *prog_state,
			   void *prog_ud, L3dsHttpResult *res, void *ud)
{
	(void)url; (void)ca_bundle_path; (void)prog_cb; (void)prog_state; (void)prog_ud;
	MockHttpCtx *m = (MockHttpCtx *)ud;
	m->calls++;
	m->last_resume_from = resume_from;
	memset(res, 0, sizeof(*res));

	if (m->mode == 2 && resume_from > 0) {
		res->http_status = 416;
		snprintf(res->error, sizeof(res->error), "HTTP 416");
		return -1;
	}
	if (m->mode == 3) {
		/* Write first half then report cancelled */
		size_t half = m->payload_len / 2u;
		FILE *f = fopen(part_path, "wb");
		assert(f != NULL);
		fwrite(m->payload, 1, half, f);
		fclose(f);
		res->cancelled = true;
		res->bytes_received = half;
		return 1;
	}
	if (m->mode == 4) {
		/* Corrupt payload on every call */
		FILE *f = fopen(part_path, "wb");
		assert(f != NULL);
		for (size_t i = 0; i < m->payload_len; i++)
			fputc(m->payload[i] ^ 0xFF, f);
		fclose(f);
		res->http_status = 200;
		res->bytes_received = m->payload_len;
		return 0;
	}
	if (m->mode == 0 && resume_from > 0 && resume_from < m->payload_len) {
		FILE *f = fopen(part_path, "ab");
		assert(f != NULL);
		size_t rem = m->payload_len - (size_t)resume_from;
		assert(fwrite(m->payload + resume_from, 1, rem, f) == rem);
		fclose(f);
		res->http_status = 206;
		res->bytes_received = rem;
		return 0;
	}
	/* Full 200 write */
	FILE *f = fopen(part_path, "wb");
	assert(f != NULL);
	assert(fwrite(m->payload, 1, m->payload_len, f) == m->payload_len);
	fclose(f);
	res->http_status = 200;
	res->bytes_received = m->payload_len;
	return 0;
}

static void test_downloader_resume_retry_and_sha256(void)
{
	char dir[128];
	make_tmpdir(dir);
	char ca[256], dst[256], part[280], err[192] = {0};
	snprintf(ca, sizeof(ca), "%s/cacert.pem", dir);
	write_str(ca, "-----BEGIN CERTIFICATE-----\nDUMMY\n-----END CERTIFICATE-----\n");

	uint8_t payload[8192];
	for (size_t i = 0; i < sizeof(payload); i++)
		payload[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
	uint8_t dig[32];
	char exp_sha[65], got_sha[65];
	l3ds_sha256(payload, sizeof(payload), dig);
	l3ds_hex_encode(dig, 32, exp_sha);

	MockHttpCtx m = { payload, sizeof(payload), 0, 0, 0 };
	L3dsNetTransport tr = { mock_http_fetch, &m };

	/* 1. Reject http:// and missing CA bundle without calling transport */
	snprintf(dst, sizeof(dst), "%s/f1.bin", dir);
	assert(l3ds_dl_file_with_transport(&tr, "http://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, NULL, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_ERR);
	assert(m.calls == 0);
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", "/tmp/does-not-exist-ca.pem",
					   dst, sizeof(payload), exp_sha, NULL, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_ERR);
	assert(m.calls == 0);

	/* 2. Cancel mid-transfer preserves .part, then next call resumes via HTTP 206 */
	m.mode = 3;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_CANCELLED);
	snprintf(part, sizeof(part), "%s.part", dst);
	struct stat st;
	assert(stat(part, &st) == 0 && (size_t)st.st_size == sizeof(payload) / 2u);

	m.mode = 0; m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_OK);
	assert(m.calls == 1 && m.last_resume_from == sizeof(payload) / 2u);
	assert(strcmp(got_sha, exp_sha) == 0);
	assert(stat(part, &st) != 0 && stat(dst, &st) == 0);

	/* 3. Already-verified file skips download completely (0 calls) */
	m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_OK);
	assert(m.calls == 0);

	/* 4. Corrupted .part fails SHA-256 on resume, then auto-retries cleanly from byte 0 */
	unlink(dst);
	uint8_t bad_prefix[1024];
	memset(bad_prefix, 0xAA, sizeof(bad_prefix));
	assert(l3ds_write_file_atomic(part, bad_prefix, sizeof(bad_prefix), NULL, 0) == 0);
	m.mode = 0; m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_OK);
	assert(m.calls == 2 && m.last_resume_from == 0 && strcmp(got_sha, exp_sha) == 0);

	/* 5. HTTP 416 on stale .part triggers clean retry from 0 */
	unlink(dst);
	assert(l3ds_write_file_atomic(part, payload, 512, NULL, 0) == 0);
	m.mode = 2; m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_OK);
	assert(m.calls == 2 && m.last_resume_from == 0);

	/* 6. Server ignoring Range (HTTP 200) cleanly truncates & succeeds */
	unlink(dst);
	assert(l3ds_write_file_atomic(part, payload, 512, NULL, 0) == 0);
	m.mode = 1; m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_OK);
	assert(m.calls == 1 && strcmp(got_sha, exp_sha) == 0);

	/* 7. Persistent SHA-256 mismatch fails closed and leaves no dst or .part */
	unlink(dst);
	m.mode = 4; m.calls = 0;
	assert(l3ds_dl_file_with_transport(&tr, "https://example.com/a", ca, dst,
					   sizeof(payload), exp_sha, got_sha, NULL, NULL, NULL,
					   err, sizeof(err)) == L3DS_DL_ERR);
	assert(stat(dst, &st) != 0 && stat(part, &st) != 0);

	unlink(ca); rmdir(dir);
}

/* Mock file-serving HTTPS transport for full l3ds_alpine_download() integration test */
typedef struct {
	const char *srv_root;
	int requests;
	int cancel_after; /* >0: return cancelled after N requests */
} MockMirrorCtx;

static int mock_mirror_fetch(const char *url, const char *ca_bundle_path,
			     const char *part_path, uint64_t resume_from,
			     L3dsDlProgressCb prog_cb, L3dsDlProgress *prog_state,
			     void *prog_ud, L3dsHttpResult *res, void *ud)
{
	(void)ca_bundle_path; (void)prog_cb; (void)prog_state; (void)prog_ud;
	MockMirrorCtx *mm = (MockMirrorCtx *)ud;
	memset(res, 0, sizeof(*res));
	mm->requests++;
	if (mm->cancel_after > 0 && mm->requests >= mm->cancel_after) {
		res->cancelled = true;
		return 1;
	}
	/* Map https://mock.local/alpine/<rel> -> <srv_root>/<rel> */
	const char *pfx = "https://mock.local/alpine/";
	if (strncmp(url, pfx, strlen(pfx)) != 0) {
		res->http_status = 404;
		return -1;
	}
	char src[512];
	snprintf(src, sizeof(src), "%s/%s", mm->srv_root, url + strlen(pfx));
	FILE *in = fopen(src, "rb");
	if (!in) {
		res->http_status = 404;
		snprintf(res->error, sizeof(res->error), "404 %.180s", src);
		return -1;
	}
	fseek(in, 0, SEEK_END);
	long sz = ftell(in);
	if (resume_from > 0 && resume_from < (uint64_t)sz) {
		fseek(in, (long)resume_from, SEEK_SET);
		res->http_status = 206;
	} else {
		fseek(in, 0, SEEK_SET);
		resume_from = 0;
		res->http_status = 200;
	}
	FILE *out = fopen(part_path, resume_from > 0 ? "ab" : "wb");
	assert(out != NULL);
	uint8_t buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		assert(fwrite(buf, 1, n, out) == n);
		res->bytes_received += n;
	}
	fclose(out);
	fclose(in);
	return 0;
}

static void test_apk_sig_verify_solver_and_alpine_download(void)
{
	char dir[128];
	make_tmpdir(dir);

	/* Build a real signed Alpine-format mirror using scripts/build-apk-repo.py */
	char cmd[4096];
	int rc = snprintf(
		cmd, sizeof(cmd),
		"python3 - '%s' <<'PY'\n"
		"import hashlib, json, os, subprocess, sys, tarfile, io\n"
		"d = sys.argv[1]\n"
		"srv = os.path.join(d, 'srv')\n"
		"os.makedirs(os.path.join(srv, 'v3.25/releases/armhf'), exist_ok=True)\n"
		"os.makedirs(os.path.join(d, 'keys'), exist_ok=True)\n"
		"os.makedirs(os.path.join(d, 'sd/linux'), exist_ok=True)\n"
		"# Create minirootfs.tar.gz (~600 KB) containing lib/apk/db/installed\n"
		"mini_path = os.path.join(srv, 'v3.25/releases/armhf/alpine-minirootfs-3.25.0-armhf.tar.gz')\n"
		"with tarfile.open(mini_path, 'w:gz') as tf:\n"
		"    inst = b'P:busybox\\nV:1.38.0-r9\\n\\nP:musl\\nV:1.2.6-r7\\n\\n'\n"
		"    ti = tarfile.TarInfo('lib/apk/db/installed'); ti.size = len(inst)\n"
		"    tf.addfile(ti, io.BytesIO(inst))\n"
		"    pad = os.urandom(600000)\n"
		"    ti2 = tarfile.TarInfo('usr/share/pad.bin'); ti2.size = len(pad)\n"
		"    tf.addfile(ti2, io.BytesIO(pad))\n"
		"msha = hashlib.sha256(open(mini_path, 'rb').read()).hexdigest()\n"
		"msz = os.path.getsize(mini_path)\n"
		"open(os.path.join(srv, 'v3.25/releases/armhf/latest-releases.yaml'), 'w').write(\n"
		"    f'---\\n-\\n  arch: armhf\\n  version: 3.25.0\\n  flavor: alpine-minirootfs\\n'"
		"    f'  file: alpine-minirootfs-3.25.0-armhf.tar.gz\\n  size: {msz}\\n  sha256: {msha}\\n')\n"
		"# Build signed main repo with all Console root pkgs + a transitive virtual so: dep\n"
		"specs = []\n"
		"pkgs = [\n"
		"    ('musl', '1.2.6-r7', [], ['so:libc.musl-armhf.so.1=1'], []),\n"
		"    ('busybox', '1.38.0-r9', ['so:libc.musl-armhf.so.1'], [], []),\n"
		"    ('libnl3', '3.11.0-r0', ['so:libc.musl-armhf.so.1'], ['so:libnl-3.so.200=3'], []),\n"
		"    ('openrc', '0.64.3-r1', ['so:libc.musl-armhf.so.1'], [], []),\n"
		"    ('busybox-openrc', '1.38.0-r9', ['openrc'], [], []),\n"
		"    ('wpa_supplicant', '2.12.2-r0', ['so:libnl-3.so.200'], [], []),\n"
		"    ('wpa_supplicant-openrc', '2.12.2-r0', ['openrc'], [], ['openrc', 'wpa_supplicant=2.12.2-r0']),\n"
		"    ('iw', '6.17-r0', ['so:libnl-3.so.200'], [], []),\n"
		"    ('wireless-regdb', '2025.10.07-r0', [], [], []),\n"
		"    ('dropbear', '2026.94-r0', ['so:libc.musl-armhf.so.1'], [], []),\n"
		"    ('dropbear-openrc', '2026.94-r0', ['dropbear', 'openrc'], [], []),\n"
		"    ('ca-certificates', '20261020-r0', [], [], []),\n"
		"    ('e2fsprogs', '1.47.4-r0', ['so:libc.musl-armhf.so.1'], [], []),\n"
		"    ('unused-doc', '1.0-r0', [], [], ['docs', 'wpa_supplicant=2.12.2-r0']),\n"
		"]\n"
		"for name, ver, deps, provs, iif in pkgs:\n"
		"    r = os.path.join(d, 'roots', name)\n"
		"    os.makedirs(os.path.join(r, 'usr/bin'), exist_ok=True)\n"
		"    open(os.path.join(r, 'usr/bin', name), 'wb').write(f'bin-{name}\\n'.encode())\n"
		"    specs.append({'pkgname': name, 'pkgver': ver, 'pkgdesc': name,\n"
		"                  'depends': deps, 'provides': provs, 'install_if': iif, 'root': r})\n"
		"mjson = os.path.join(d, 'manifest.json')\n"
		"json.dump(specs, open(mjson, 'w'))\n"
		"subprocess.run(['python3', '../../scripts/build-apk-repo.py',\n"
		"                '--manifest', mjson, '--out', os.path.join(srv, 'v3.25/main')], check=True)\n"
		"# Copy generated public key into keys_dir\n"
		"import shutil\n"
		"shutil.copy(os.path.join(srv, 'v3.25/main/linux3ds@local.rsa.pub'),\n"
		"            os.path.join(d, 'keys/linux3ds@local.rsa.pub'))\n"
		"PY",
		dir);
	assert(rc > 0 && (size_t)rc < sizeof(cmd));
	assert(system(cmd) == 0);

	char keys_dir[256], ca[256], sd_root[256], linux_dir[256], srv_root[256], err[220] = {0};
	snprintf(keys_dir, sizeof(keys_dir), "%s/keys", dir);
	snprintf(ca, sizeof(ca), "%s/cacert.pem", dir);
	snprintf(sd_root, sizeof(sd_root), "%s/sd", dir);
	snprintf(linux_dir, sizeof(linux_dir), "%s/sd/linux", dir);
	snprintf(srv_root, sizeof(srv_root), "%s/srv", dir);
	write_str(ca, "-----BEGIN CERTIFICATE-----\nDUMMY\n-----END CERTIFICATE-----\n");

	/* 1. Verify signed APKINDEX.tar.gz passes, and tampered copy fails */
	char idx_path[320], bad_idx[320];
	snprintf(idx_path, sizeof(idx_path), "%s/v3.25/main/armhf/APKINDEX.tar.gz", srv_root);
	snprintf(bad_idx, sizeof(bad_idx), "%s/bad-index.tar.gz", dir);
	assert(l3ds_apk_verify_index_file(idx_path, keys_dir, err, sizeof(err)) == 0);
	{
		FILE *f = fopen(idx_path, "rb");
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		uint8_t *b = malloc((size_t)sz);
		assert(fread(b, 1, (size_t)sz, f) == (size_t)sz);
		fclose(f);
		b[sz - 5] ^= 0x01; /* flip 1 bit in stream 1 */
		assert(l3ds_write_file_atomic(bad_idx, b, (size_t)sz, NULL, 0) == 0);
		free(b);
	}
	assert(l3ds_apk_verify_index_file(bad_idx, keys_dir, err, sizeof(err)) != 0);

	/* 2. Verify signed .apk passes, and tampered payload or wrong Q1 fails */
	char iw_path[320], bad_iw[320], iw_sha[65];
	snprintf(iw_path, sizeof(iw_path), "%s/v3.25/main/armhf/iw-6.17-r0.apk", srv_root);
	snprintf(bad_iw, sizeof(bad_iw), "%s/bad-iw.apk", dir);
	assert(l3ds_apk_verify_pkg_file(iw_path, keys_dir, NULL, iw_sha, err, sizeof(err)) == 0);
	assert(strlen(iw_sha) == 64);
	assert(l3ds_apk_verify_pkg_file(iw_path, keys_dir, "Q1AAAAAAAAAAAAAAAAAAAAAAAAAAA=",
					NULL, err, sizeof(err)) != 0);
	{
		FILE *f = fopen(iw_path, "rb");
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		uint8_t *b = malloc((size_t)sz);
		assert(fread(b, 1, (size_t)sz, f) == (size_t)sz);
		fclose(f);
		b[sz - 1] ^= 0x01; /* tamper Stream 2 datahash */
		assert(l3ds_write_file_atomic(bad_iw, b, (size_t)sz, NULL, 0) == 0);
		free(b);
	}
	assert(l3ds_apk_verify_pkg_file(bad_iw, keys_dir, NULL, NULL, err, sizeof(err)) != 0);

	/* 3. Dependency solver: resolves 9 roots + libnl3 + install_if wpa_supplicant-openrc;
	 * excludes busybox, musl, and unsatisfied unused-doc! */
	char mini_path[360];
	snprintf(mini_path, sizeof(mini_path),
		 "%s/v3.25/releases/armhf/alpine-minirootfs-3.25.0-armhf.tar.gz", srv_root);
	L3dsApkPlan plan;
	assert(l3ds_alpine_solve_deps(idx_path, mini_path, &plan, err, sizeof(err)) == 0);
	assert(plan.count == 11);
	bool saw_libnl3 = false, saw_musl = false, saw_wpa_rc = false, saw_doc = false;
	for (size_t i = 0; i < plan.count; i++) {
		if (strcmp(plan.items[i].name, "libnl3") == 0) saw_libnl3 = true;
		if (strcmp(plan.items[i].name, "musl") == 0) saw_musl = true;
		if (strcmp(plan.items[i].name, "wpa_supplicant-openrc") == 0) saw_wpa_rc = true;
		if (strcmp(plan.items[i].name, "unused-doc") == 0) saw_doc = true;
	}
	assert(saw_libnl3 && !saw_musl && saw_wpa_rc && !saw_doc);
	l3ds_apk_plan_free(&plan);

	/* 4. Full l3ds_alpine_download(): cancel mid-way, verify partial status, then resume! */
	MockMirrorCtx mm = { srv_root, 0, 6 }; /* cancel partway through packages */
	L3dsNetTransport tr = { mock_mirror_fetch, &mm };
	L3dsDlStatus dlrc = l3ds_alpine_download(&tr, sd_root, linux_dir, ca, keys_dir,
						 L3DS_DISTRO_ALPINE,
						 "https://mock.local/alpine", "v3.25",
						 false, NULL, NULL, err, sizeof(err));
	if (dlrc != L3DS_DL_CANCELLED)
		fprintf(stderr, "alpine dl cancel test failed (rc=%d): %s\n", (int)dlrc, err);
	assert(dlrc == L3DS_DL_CANCELLED);
	L3dsAlpineStatus ast;
	l3ds_alpine_probe_status(linux_dir, &ast);
	assert(!ast.img_installed && !ast.stage_ready && ast.stage_partial);

	/* Resume: completes remaining packages without re-downloading already-verified ones */
	mm.cancel_after = 0;
	mm.requests = 0;
	assert(l3ds_alpine_download(&tr, sd_root, linux_dir, ca, keys_dir,
				    L3DS_DISTRO_ALPINE,
				    "https://mock.local/alpine", "v3.25",
				    false, NULL, NULL, err, sizeof(err)) == L3DS_DL_OK);
	/* latest-releases.yaml (1) + remaining packages (< 14 total requests!) */
	assert(mm.requests < 14);
	l3ds_alpine_probe_status(linux_dir, &ast);
	assert(ast.stage_ready && strcmp(ast.staged_profile, "console") == 0);

	/* Verify SHA256SUMS written by launcher passes real sha256sum -c! */
	snprintf(cmd, sizeof(cmd), "cd '%s/alpine/stage' && sha256sum -c SHA256SUMS >/dev/null", linux_dir);
	assert(system(cmd) == 0);

	/* Cleanup temp tree */
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	assert(system(cmd) == 0);
}

static void test_distro_picker_render(void)
{
	L3dsAppState app;
	memset(&app, 0, sizeof(app));
	l3ds_settings_defaults(&app.settings);
	snprintf(app.model_name, sizeof(app.model_name), "N3DS XL");
	app.is_new3ds = true;
	app.sd_free_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;

	uint8_t *top_fb = calloc(L3DS_TOP_W * L3DS_SCR_H * 3, 1);
	uint8_t *bot_fb = calloc(L3DS_BOT_W * L3DS_SCR_H * 3, 1);
	assert(top_fb && bot_fb);
	L3dsSurface top = { top_fb, L3DS_TOP_W, L3DS_SCR_H };
	L3dsSurface bot = { bot_fb, L3DS_BOT_W, L3DS_SCR_H };

	for (int i = 0; i < L3DS_DISTRO_COUNT; i++) {
		l3ds_ui_render_distro_picker(&app, i, true, &top, &bot);
		l3ds_ui_render_distro_picker(&app, i, false, &top, &bot);
	}
	app.is_new3ds = false;
	app.sd_free_bytes = 128ULL * 1024ULL * 1024ULL;
	app.alpine.stage_partial = true;
	l3ds_ui_render_distro_picker(&app, L3DS_DISTRO_ALPINE, false, &top, &bot);
	/* Out-of-range selected index (e.g. legacy state) must clamp safely */
	l3ds_ui_render_distro_picker(&app, 3, false, &top, &bot);
	l3ds_ui_render_main(&app, L3DS_TAB_BOOT, 0, 0, &top, &bot);
	l3ds_ui_render_main(&app, L3DS_TAB_TOOLS, 0, 0, &top, &bot);

	free(top_fb);
	free(bot_fb);
}

static void test_clock_sync_and_tz_settings(void)
{
	/* 1. Horizon osGetTime() (ms since 1900-01-01) -> Unix seconds */
	assert(l3ds_clock_os_ms_to_unix_sec(0ULL) == -1);
	assert(l3ds_clock_os_ms_to_unix_sec(L3DS_EPOCH_1900_TO_1970_MS - 1ULL) == -1);
	assert(l3ds_clock_os_ms_to_unix_sec(L3DS_EPOCH_1900_TO_1970_MS) == 0);
	uint64_t os_2025 = L3DS_EPOCH_1900_TO_1970_MS + 1765812600ULL * 1000ULL + 450ULL;
	assert(l3ds_clock_os_ms_to_unix_sec(os_2025) == 1765812600LL);

	/* 2. CFG block 0x00030001 little-endian signed 64-bit ms decode (-3600000 ms = -1h) */
	uint8_t raw_neg1h[8] = { 0x80, 0x11, 0xC9, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
	int64_t dec_neg1h = l3ds_clock_decode_le64(raw_neg1h);
	assert(dec_neg1h == -3600000LL);
	bool ok = false;
	assert(l3ds_clock_offset_ms_to_sec(dec_neg1h, &ok) == -3600LL && ok);
	assert(l3ds_clock_offset_ms_to_sec(-3600600LL, &ok) == -3601LL && ok);
	assert(l3ds_clock_offset_ms_to_sec(3600400LL, &ok) == 3600LL && ok);
	assert(l3ds_clock_offset_ms_to_sec(3600500LL, &ok) == 3601LL && ok);
	assert(l3ds_clock_offset_ms_to_sec(L3DS_CLOCK_MAX_ABS_OFFSET_MS + 1000LL, &ok) == 0 && !ok);

	/* 3. Format and atomically write /linux/clock.txt */
	char td[128];
	make_tmpdir(td);
	L3dsClockSnapshot snap;
	memset(&snap, 0, sizeof(snap));
	snap.valid = true;
	snap.horizon_epoch = 1765812600LL;
	snap.offset_valid = true;
	snap.offset_ms = -3600000LL;
	snap.offset_sec = -3600LL;
	assert(l3ds_clock_write_sd(td, &snap) == 0);
	char cpath[200];
	snprintf(cpath, sizeof(cpath), "%s/clock.txt", td);
	char *ct = read_str(cpath);
	assert(ct != NULL);
	assert(strstr(ct, "HORIZON_EPOCH=1765812600\n") != NULL);
	assert(strstr(ct, "RTC_OFFSET_SEC=-3600\n") != NULL);
	assert(strstr(ct, "RTC_OFFSET_VALID=1\n") != NULL);
	free(ct);

	/* 4. Timezone sanitization + display label + settings roundtrip */
	char tz[64];
	l3ds_sanitize_timezone("", tz, sizeof(tz));
	assert(strcmp(tz, "UTC") == 0);
	l3ds_sanitize_timezone("../etc/passwd", tz, sizeof(tz));
	assert(strcmp(tz, "UTC") == 0);
	l3ds_sanitize_timezone("/etc/localtime", tz, sizeof(tz));
	assert(strcmp(tz, "UTC") == 0);
	l3ds_sanitize_timezone(" GMT0BST,M3.5.0/1,M10.5.0\r\n", tz, sizeof(tz));
	assert(strcmp(tz, "GMT0BST,M3.5.0/1,M10.5.0") == 0);
	assert(strcmp(l3ds_tz_display_label(tz), "UK (GMT/BST)") == 0);

	L3dsSettings s, s2;
	l3ds_settings_defaults(&s);
	assert(strcmp(s.timezone, "UTC") == 0);
	assert(s.ntp_enable == true);
	snprintf(s.timezone, sizeof(s.timezone), "GMT0BST,M3.5.0/1,M10.5.0");
	s.ntp_enable = false;

	char ini_p[200], cfg_p[200];
	snprintf(ini_p, sizeof(ini_p), "%s/launcher.ini", td);
	snprintf(cfg_p, sizeof(cfg_p), "%s/config.txt", td);
	assert(l3ds_settings_save_ini(&s, ini_p) == 0);
	assert(l3ds_settings_export_config_txt(&s, NULL, cfg_p) == 0);

	char *cfg_txt = read_str(cfg_p);
	assert(strstr(cfg_txt, "TIMEZONE=GMT0BST,M3.5.0/1,M10.5.0\n") != NULL);
	assert(strstr(cfg_txt, "NTP_ENABLE=0\n") != NULL);
	free(cfg_txt);

	assert(l3ds_settings_load(&s2, ini_p, cfg_p) == 0);
	assert(strcmp(s2.timezone, "GMT0BST,M3.5.0/1,M10.5.0") == 0);
	assert(s2.ntp_enable == false);

	/* Also verify config.txt-only load (no launcher.ini yet) */
	assert(l3ds_settings_load(&s2, NULL, cfg_p) == 0);
	assert(strcmp(s2.timezone, "GMT0BST,M3.5.0/1,M10.5.0") == 0);
	assert(s2.ntp_enable == false);

	char cmd[200];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", td);
	assert(system(cmd) == 0);
}

int main(void)
{
	printf("Running linux3ds-enhanced launcher host unit tests...\n");
	RUN_TEST(test_crypto_vectors);
	RUN_TEST(test_wifi_cfg_empty_and_malformed);
	RUN_TEST(test_wifi_cfg_wpa2_verified_psk_and_static_proxy);
	RUN_TEST(test_wifi_cfg_wep_wps_escaping_and_priority);
	RUN_TEST(test_secret_redaction);
	RUN_TEST(test_luma_checks_and_wrapper_tx);
	RUN_TEST(test_dtb_patch_real);
	RUN_TEST(test_nwm_build_and_validate);
	RUN_TEST(test_nwm_read_all_strategy);
	RUN_TEST(test_sd_install_settings_and_uninstall);
	RUN_TEST(test_boot_trace_roundtrip);
	RUN_TEST(test_ui_modes);
	RUN_TEST(test_distro_urls_and_yaml);
	RUN_TEST(test_distro_space_math);
	RUN_TEST(test_downloader_resume_retry_and_sha256);
	RUN_TEST(test_apk_sig_verify_solver_and_alpine_download);
	RUN_TEST(test_distro_picker_render);
	RUN_TEST(test_clock_sync_and_tz_settings);
	printf("All %d launcher core test suites PASSED.\n", g_pass);
	return 0;
}
