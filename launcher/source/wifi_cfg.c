/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Read-only Nintendo 3DS Horizon WiFi slot parser and wpa_supplicant.conf
 * generator. Block layout follows 3dbrew "Config Savegame" (blocks 0x00080000,
 * 0x00080001, 0x00080002, 0xC00 bytes each).
 *
 * NAND SAFETY: This file NEVER calls any CFG_Set*, CFG_Update*, or CFGI_*
 * write/delete/format functions. All console reads are strictly read-only.
 */
#include "wifi_cfg.h"
#include "crypto_util.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#ifdef __3DS__
#include <3ds.h>
#endif

/* Offsets within each 0x88-byte Network sub-structure */
#define NET_OFF_IS_SET     0x00u
#define NET_OFF_USE        0x01u
#define NET_OFF_INDEX      0x02u
#define NET_OFF_SSID       0x04u
#define NET_OFF_SSID_LEN   0x24u
#define NET_OFF_CRYPTO     0x25u
#define NET_OFF_PASSPHRASE 0x28u
#define NET_OFF_PSK        0x68u
#define NET_STRUCT_SIZE    0x88u

/* Offsets within each 0xC00-byte WiFi slot block */
#define SLOT_OFF_CRC16      0x002u
#define SLOT_OFF_NET1       0x004u
#define SLOT_OFF_NET2       0x0ACu
#define SLOT_OFF_DHCP       0x340u
#define SLOT_OFF_AUTO_DNS   0x341u
#define SLOT_OFF_IP         0x344u
#define SLOT_OFF_GW         0x348u
#define SLOT_OFF_MASK       0x34Cu
#define SLOT_OFF_DNS1       0x350u
#define SLOT_OFF_DNS2       0x354u
#define SLOT_OFF_PROXY_EN   0x368u
#define SLOT_OFF_PROXY_AUTH 0x369u
#define SLOT_OFF_PROXY_PORT 0x36Au
#define SLOT_OFF_PROXY_HOST 0x36Cu
#define SLOT_OFF_PROXY_USER 0x3D0u
#define SLOT_OFF_PROXY_PASS 0x3F0u
#define SLOT_OFF_MTU        0x412u

static inline uint16_t le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline void put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)(v >> 8);
}

static bool is_all_zero(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (p[i] != 0)
			return false;
	}
	return true;
}

static bool is_hex_str(const char *s, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (!isxdigit((unsigned char)s[i]))
			return false;
	}
	return len > 0;
}

static bool is_printable_ascii_bytes(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] < 0x20u || p[i] > 0x7Eu)
			return false;
	}
	return true;
}

static void make_ssid_display(const uint8_t *ssid, uint8_t len, char out[36])
{
	size_t o = 0;
	for (uint8_t i = 0; i < len && o < 32; i++) {
		uint8_t c = ssid[i];
		out[o++] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '?';
	}
	out[o] = '\0';
}

static void copy_cstr_bounded(const uint8_t *src, size_t field_size,
			      char *dst, size_t dst_cap)
{
	size_t n = 0;
	while (n < field_size && n + 1 < dst_cap && src[n] != '\0') {
		uint8_t c = src[n];
		/* Strip control chars / newlines to prevent config injection */
		if (c == '\r' || c == '\n')
			break;
		dst[n++] = (char)c;
	}
	dst[n] = '\0';
}

const char *l3ds_wifi_sec_name(uint8_t sec)
{
	switch (sec) {
	case L3DS_SEC_OPEN:      return "Open";
	case L3DS_SEC_WEP_64:    return "WEP-64";
	case L3DS_SEC_WEP_128:   return "WEP-128";
	case L3DS_SEC_WEP_152:   return "WEP-152";
	case L3DS_SEC_WPA_TKIP:  return "WPA-TKIP";
	case L3DS_SEC_WPA2_TKIP: return "WPA2-TKIP";
	case L3DS_SEC_WPA_AES:   return "WPA-AES";
	case L3DS_SEC_WPA2_AES:  return "WPA2-AES";
	default:                 return "Unknown";
	}
}

static bool net_struct_usable(const uint8_t *net)
{
	uint8_t is_set = net[NET_OFF_IS_SET];
	uint8_t ssid_len = net[NET_OFF_SSID_LEN];
	uint8_t crypto = net[NET_OFF_CRYPTO];
	if (is_set == 0 || ssid_len == 0 || ssid_len > 32 || crypto > 7)
		return false;
	return !is_all_zero(net + NET_OFF_SSID, ssid_len);
}

int l3ds_wifi_parse_cfg_slot(const uint8_t *block, size_t block_len,
			     uint8_t slot_index, L3dsWifiSlot *out)
{
	if (!block || !out || block_len < L3DS_CFG_WIFI_BLOCK_SIZE ||
	    slot_index >= L3DS_WIFI_SLOT_COUNT)
		return -1;

	l3ds_memzero(out, sizeof(*out));
	out->slot_index = slot_index;

	if (is_all_zero(block, L3DS_CFG_WIFI_BLOCK_SIZE))
		return 1;

	uint16_t stored_crc = le16(block + SLOT_OFF_CRC16);
	uint16_t calc_crc = l3ds_crc16_arc(block + SLOT_OFF_NET1,
					   L3DS_CFG_WIFI_CRC_LEN);
	out->crc_ok = (stored_crc == calc_crc);

	const uint8_t *n1 = block + SLOT_OFF_NET1;
	const uint8_t *n2 = block + SLOT_OFF_NET2;
	bool n1_ok = net_struct_usable(n1);
	bool n2_ok = net_struct_usable(n2);
	const uint8_t *chosen = NULL;

	if (n1_ok && n1[NET_OFF_USE]) {
		chosen = n1;
		out->from_wps = false;
	} else if (n2_ok && n2[NET_OFF_USE]) {
		chosen = n2;
		out->from_wps = true;
	} else if (n1_ok) {
		chosen = n1;
		out->from_wps = false;
	} else if (n2_ok) {
		chosen = n2;
		out->from_wps = true;
	} else {
		return 1; /* empty / unset slot */
	}

	out->ssid_len = chosen[NET_OFF_SSID_LEN];
	memcpy(out->ssid, chosen + NET_OFF_SSID, out->ssid_len);
	make_ssid_display(out->ssid, out->ssid_len, out->ssid_display);
	out->security = chosen[NET_OFF_CRYPTO];

	/* Passphrase field is 0x40 bytes without guaranteed trailing NUL. */
	size_t plen = 0;
	while (plen < 64 && chosen[NET_OFF_PASSPHRASE + plen] != '\0')
		plen++;
	memcpy(out->passphrase, chosen + NET_OFF_PASSPHRASE, plen);
	out->passphrase[plen] = '\0';
	out->passphrase_len = (uint8_t)plen;

	memcpy(out->psk, chosen + NET_OFF_PSK, 32);
	out->has_psk = !is_all_zero(out->psk, 32);

	/* For WPA/WPA2, verify the cached 32-byte PBKDF2-SHA1 key when both
	 * passphrase and PSK are populated. */
	if (out->security >= L3DS_SEC_WPA_TKIP && out->has_psk &&
	    out->passphrase_len >= 8 && out->passphrase_len <= 63) {
		uint8_t check[32];
		l3ds_pbkdf2_sha1((const uint8_t *)out->passphrase,
				 out->passphrase_len,
				 out->ssid, out->ssid_len,
				 4096, check, sizeof(check));
		out->psk_verified = (memcmp(check, out->psk, 32) == 0);
		l3ds_memzero(check, sizeof(check));
	}

	/* IP / DNS settings */
	out->use_dhcp = (block[SLOT_OFF_DHCP] != 0);
	out->auto_dns = (block[SLOT_OFF_AUTO_DNS] != 0);
	memcpy(out->ip, block + SLOT_OFF_IP, 4);
	memcpy(out->gateway, block + SLOT_OFF_GW, 4);
	memcpy(out->netmask, block + SLOT_OFF_MASK, 4);
	memcpy(out->dns1, block + SLOT_OFF_DNS1, 4);
	memcpy(out->dns2, block + SLOT_OFF_DNS2, 4);

	/* Sanity: if DHCP=0 but IP is 0.0.0.0, treat as DHCP to avoid blackholing */
	if (!out->use_dhcp && is_all_zero(out->ip, 4))
		out->use_dhcp = true;

	/* Proxy settings */
	out->use_proxy = (block[SLOT_OFF_PROXY_EN] != 0);
	out->proxy_auth = (block[SLOT_OFF_PROXY_AUTH] != 0);
	out->proxy_port = le16(block + SLOT_OFF_PROXY_PORT);
	copy_cstr_bounded(block + SLOT_OFF_PROXY_HOST, 0x30,
			  out->proxy_host, sizeof(out->proxy_host));
	copy_cstr_bounded(block + SLOT_OFF_PROXY_USER, 0x20,
			  out->proxy_user, sizeof(out->proxy_user));
	copy_cstr_bounded(block + SLOT_OFF_PROXY_PASS, 0x20,
			  out->proxy_pass, sizeof(out->proxy_pass));
	if (out->use_proxy && out->proxy_host[0] == '\0')
		out->use_proxy = false;
	if (out->proxy_port == 0)
		out->proxy_port = 8080;

	/* MTU: 3DS range is 576..1500, default 1400 */
	uint16_t mtu = le16(block + SLOT_OFF_MTU);
	out->mtu = (mtu >= 576 && mtu <= 1500) ? mtu : 1400;

	out->valid = true;
	return 0;
}

int l3ds_wifi_encode_cfg_slot(const L3dsWifiSlot *slot,
			      uint8_t block[L3DS_CFG_WIFI_BLOCK_SIZE])
{
	if (!slot || !block || slot->ssid_len == 0 || slot->ssid_len > 32 ||
	    slot->security > 7)
		return -1;

	memset(block, 0, L3DS_CFG_WIFI_BLOCK_SIZE);
	uint8_t *net = block + (slot->from_wps ? SLOT_OFF_NET2 : SLOT_OFF_NET1);
	net[NET_OFF_IS_SET] = 1;
	net[NET_OFF_USE] = 1;
	net[NET_OFF_INDEX] = slot->from_wps ? 1 : 0;
	memcpy(net + NET_OFF_SSID, slot->ssid, slot->ssid_len);
	net[NET_OFF_SSID_LEN] = slot->ssid_len;
	net[NET_OFF_CRYPTO] = slot->security;

	size_t plen = slot->passphrase_len;
	if (plen > 64)
		plen = 64;
	memcpy(net + NET_OFF_PASSPHRASE, slot->passphrase, plen);
	if (slot->has_psk)
		memcpy(net + NET_OFF_PSK, slot->psk, 32);

	block[SLOT_OFF_DHCP] = slot->use_dhcp ? 1 : 0;
	block[SLOT_OFF_AUTO_DNS] = slot->auto_dns ? 1 : 0;
	memcpy(block + SLOT_OFF_IP, slot->ip, 4);
	memcpy(block + SLOT_OFF_GW, slot->gateway, 4);
	memcpy(block + SLOT_OFF_MASK, slot->netmask, 4);
	memcpy(block + SLOT_OFF_DNS1, slot->dns1, 4);
	memcpy(block + SLOT_OFF_DNS2, slot->dns2, 4);

	block[SLOT_OFF_PROXY_EN] = slot->use_proxy ? 1 : 0;
	block[SLOT_OFF_PROXY_AUTH] = slot->proxy_auth ? 1 : 0;
	put_le16(block + SLOT_OFF_PROXY_PORT, slot->proxy_port ? slot->proxy_port : 1);
	snprintf((char *)(block + SLOT_OFF_PROXY_HOST), 0x30, "%.47s", slot->proxy_host);
	snprintf((char *)(block + SLOT_OFF_PROXY_USER), 0x20, "%.31s", slot->proxy_user);
	snprintf((char *)(block + SLOT_OFF_PROXY_PASS), 0x20, "%.31s", slot->proxy_pass);

	uint16_t mtu = (slot->mtu >= 576 && slot->mtu <= 1500) ? slot->mtu : 1400;
	put_le16(block + SLOT_OFF_MTU, mtu);

	uint16_t crc = l3ds_crc16_arc(block + SLOT_OFF_NET1, L3DS_CFG_WIFI_CRC_LEN);
	put_le16(block + SLOT_OFF_CRC16, crc);
	return 0;
}

static int try_load_sd_test_cfg(L3dsWifiImport *out, const char *sd_linux_dir)
{
	if (!sd_linux_dir || !*sd_linux_dir)
		return 0;

	uint8_t block[L3DS_CFG_WIFI_BLOCK_SIZE];
	int found = 0;
	for (uint8_t i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
		char path[280];
		snprintf(path, sizeof(path), "%s/cfg_slot%u.bin", sd_linux_dir, i);
		FILE *f = fopen(path, "rb");
		if (!f)
			continue;
		size_t n = fread(block, 1, sizeof(block), f);
		fclose(f);
		if (n == sizeof(block) &&
		    l3ds_wifi_parse_cfg_slot(block, n, i, &out->slots[i]) == 0)
			found++;
	}
	l3ds_memzero(block, sizeof(block));
	if (found > 0) {
		out->valid_count = found;
		out->source = L3DS_WIFI_SRC_SD_TEST_CFG;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "Loaded %d test CFG slot(s) from SD", found);
	}
	return found;
}

int l3ds_wifi_read_console(L3dsWifiImport *out, const char *sd_linux_dir)
{
	if (!out)
		return -1;
	l3ds_wifi_import_clear(out);

#ifdef __3DS__
	uint8_t block[L3DS_CFG_WIFI_BLOCK_SIZE];
	bool any_cfg_ok = false;
	Result last_res = 0;

	if (R_SUCCEEDED(cfguInit())) {
		for (uint8_t i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
			memset(block, 0, sizeof(block));
			u32 blk_id = L3DS_CFG_WIFI_BLOCK_BASE + i;
			/* Strictly READ-ONLY: block 0x00080000..2 has flags 0xC (4|8). */
			Result res = CFG_GetConfigInfoBlk8(sizeof(block), blk_id, block);
			if (R_FAILED(res))
				res = CFG_GetConfigInfoBlk4(sizeof(block), blk_id, block);
			if (R_SUCCEEDED(res)) {
				any_cfg_ok = true;
				if (l3ds_wifi_parse_cfg_slot(block, sizeof(block), i,
							     &out->slots[i]) == 0)
					out->valid_count++;
			} else {
				last_res = res;
			}
		}
		cfguExit();
	}
	l3ds_memzero(block, sizeof(block));
	out->last_result = (uint32_t)last_res;

	if (out->valid_count > 0) {
		out->source = L3DS_WIFI_SRC_CFG;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "Imported %d WiFi slot(s) from 3DS CFG", out->valid_count);
		return 0;
	}

	/* Optional SD test fixture fallback (e.g. Azahar emulator testing without real slots) */
	if (try_load_sd_test_cfg(out, sd_linux_dir) > 0)
		return 0;

	if (any_cfg_ok) {
		out->source = L3DS_WIFI_SRC_CFG;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "No saved WiFi slots found in 3DS settings");
		return 0;
	}

	/* Fallback: try ac:i read-only SSID enumeration so user sees slot names */
	if (R_SUCCEEDED(acInit())) {
		for (uint8_t i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
			if (R_FAILED(ACI_LoadNetworkSetting(i)))
				continue;
			char ssid[33];
			memset(ssid, 0, sizeof(ssid));
			if (R_SUCCEEDED(ACI_GetNetworkWirelessEssidSecuritySsid(ssid)) &&
			    ssid[0] != '\0') {
				L3dsWifiSlot *sl = &out->slots[i];
				sl->valid = true;
				sl->ssid_only = true;
				sl->slot_index = i;
				sl->ssid_len = (uint8_t)strnlen(ssid, 32);
				memcpy(sl->ssid, ssid, sl->ssid_len);
				make_ssid_display(sl->ssid, sl->ssid_len, sl->ssid_display);
				sl->use_dhcp = true;
				sl->auto_dns = true;
				sl->mtu = 1400;
				out->valid_count++;
			}
		}
		acExit();
	}
	if (out->valid_count > 0) {
		out->source = L3DS_WIFI_SRC_ACI_SSID_ONLY;
		snprintf(out->status_msg, sizeof(out->status_msg),
			 "CFG denied (0x%08lX); ac:i gave SSID(s) only - set manual key",
			 (unsigned long)out->last_result);
		return 0;
	}

	snprintf(out->status_msg, sizeof(out->status_msg),
		 "CFG read failed (0x%08lX) - use Manual WiFi entry",
		 (unsigned long)out->last_result);
	return -1;
#else
	if (try_load_sd_test_cfg(out, sd_linux_dir) > 0)
		return 0;
	snprintf(out->status_msg, sizeof(out->status_msg),
		 "No CFG slots available on host");
	return 0;
#endif
}

bool l3ds_wifi_read_country(char out_cc[4])
{
	out_cc[0] = '\0';
#ifdef __3DS__
	if (R_FAILED(cfguInit()))
		return false;

	/* Block 0x000B0000 (4 bytes): [0]=subregion, [1]=region?, [2]=sub, [3]=country code ID */
	u8 info[4] = {0};
	bool ok = false;
	if (R_SUCCEEDED(CFGU_GetConfigInfoBlk2(sizeof(info), 0x000B0000u, info)) &&
	    info[3] != 0) {
		u16 str = 0;
		if (R_SUCCEEDED(CFGU_GetCountryCodeString(info[3], &str))) {
			char c0 = (char)(str & 0xFFu);
			char c1 = (char)((str >> 8) & 0xFFu);
			if (c0 >= 'A' && c0 <= 'Z' && c1 >= 'A' && c1 <= 'Z') {
				out_cc[0] = c0;
				out_cc[1] = c1;
				out_cc[2] = '\0';
				ok = true;
			}
		}
	}
	cfguExit();
	return ok;
#else
	return false;
#endif
}

typedef struct {
	char *buf;
	size_t cap;
	size_t len;
	bool overflow;
} StrBuf;

static void sb_appendf(StrBuf *sb, const char *fmt, ...)
{
	if (sb->overflow)
		return;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(sb->buf + sb->len, sb->cap - sb->len, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sb->cap - sb->len) {
		sb->overflow = true;
		return;
	}
	sb->len += (size_t)n;
}

static void sb_append_quoted_escaped(StrBuf *sb, const char *s, size_t len)
{
	sb_appendf(sb, "\"");
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\')
			sb_appendf(sb, "\\%c", c);
		else if (c >= 0x20u && c <= 0x7Eu)
			sb_appendf(sb, "%c", c);
		else
			sb_appendf(sb, "\\x%02x", c);
	}
	sb_appendf(sb, "\"");
}

static void sb_append_ssid(StrBuf *sb, const uint8_t *ssid, size_t len)
{
	if (is_printable_ascii_bytes(ssid, len)) {
		sb_appendf(sb, "\tssid=");
		sb_append_quoted_escaped(sb, (const char *)ssid, len);
		sb_appendf(sb, "\n");
	} else {
		/* Arbitrary UTF-8 / binary SSID as unquoted hex for wpa_supplicant */
		char hex[65];
		l3ds_hex_encode(ssid, len, hex);
		sb_appendf(sb, "\tssid=%s\n", hex);
	}
}

static bool append_wep_key(StrBuf *sb, const char *key, size_t len, uint8_t sec)
{
	size_t need_ascii = 5, need_hex = 10;
	if (sec == L3DS_SEC_WEP_128) {
		need_ascii = 13; need_hex = 26;
	} else if (sec == L3DS_SEC_WEP_152) {
		need_ascii = 16; need_hex = 32;
	}
	if (len == 0)
		return false;

	sb_appendf(sb, "\tkey_mgmt=NONE\n");
	if ((len == need_hex || len == 10 || len == 26 || len == 32) &&
	    is_hex_str(key, len)) {
		sb_appendf(sb, "\twep_key0=%.*s\n", (int)len, key);
	} else if (len == need_ascii || len == 5 || len == 13 || len == 16) {
		sb_appendf(sb, "\twep_key0=");
		sb_append_quoted_escaped(sb, key, len);
		sb_appendf(sb, "\n");
	} else if (is_hex_str(key, len)) {
		sb_appendf(sb, "\twep_key0=%.*s\n", (int)len, key);
	} else {
		sb_appendf(sb, "\twep_key0=");
		sb_append_quoted_escaped(sb, key, len);
		sb_appendf(sb, "\n");
	}
	sb_appendf(sb, "\twep_tx_keyidx=0\n");
	return true;
}

static bool append_slot_network(StrBuf *sb, const L3dsWifiSlot *sl, int priority)
{
	if (!sl->valid || sl->ssid_len == 0 || sl->ssid_only)
		return false;

	if (sl->security >= L3DS_SEC_WPA_TKIP && !sl->has_psk &&
	    sl->passphrase_len == 0)
		return false;
	if ((sl->security >= L3DS_SEC_WEP_64 && sl->security <= L3DS_SEC_WEP_152) &&
	    sl->passphrase_len == 0)
		return false;

	sb_appendf(sb, "# 3DS Connection %u (%s%s%s)\n",
		   (unsigned)(sl->slot_index + 1u),
		   l3ds_wifi_sec_name(sl->security),
		   sl->from_wps ? ", WPS" : "",
		   sl->crc_ok ? "" : ", CRC-warn");
	sb_appendf(sb, "network={\n");
	sb_append_ssid(sb, sl->ssid, sl->ssid_len);
	sb_appendf(sb, "\tscan_ssid=1\n");

	switch (sl->security) {
	case L3DS_SEC_OPEN:
		sb_appendf(sb, "\tkey_mgmt=NONE\n");
		break;
	case L3DS_SEC_WEP_64:
	case L3DS_SEC_WEP_128:
	case L3DS_SEC_WEP_152:
		append_wep_key(sb, sl->passphrase, sl->passphrase_len, sl->security);
		break;
	case L3DS_SEC_WPA_TKIP:
	case L3DS_SEC_WPA2_TKIP:
	case L3DS_SEC_WPA_AES:
	case L3DS_SEC_WPA2_AES:
		sb_appendf(sb, "\tkey_mgmt=WPA-PSK\n");
		if (sl->security == L3DS_SEC_WPA_TKIP) {
			sb_appendf(sb, "\tproto=WPA\n\tpairwise=TKIP\n\tgroup=TKIP\n");
		} else if (sl->security == L3DS_SEC_WPA2_TKIP) {
			sb_appendf(sb, "\tproto=RSN\n\tpairwise=TKIP\n\tgroup=TKIP\n");
		} else if (sl->security == L3DS_SEC_WPA_AES) {
			sb_appendf(sb, "\tproto=WPA\n\tpairwise=CCMP TKIP\n\tgroup=CCMP TKIP\n");
		} else {
			sb_appendf(sb, "\tproto=RSN\n\tpairwise=CCMP\n\tgroup=CCMP TKIP\n");
		}
		/* Prefer raw 64-hex PBKDF2 PSK when verified or when only PSK is
		 * present (faster on ARM11 and avoids writing plaintext passphrase). */
		if (sl->has_psk && (sl->psk_verified || sl->passphrase_len == 0)) {
			char hex[65];
			l3ds_hex_encode(sl->psk, 32, hex);
			sb_appendf(sb, "\tpsk=%s\n", hex);
			l3ds_memzero(hex, sizeof(hex));
		} else if (sl->passphrase_len == 64 &&
			   is_hex_str(sl->passphrase, 64)) {
			sb_appendf(sb, "\tpsk=%s\n", sl->passphrase);
		} else {
			sb_appendf(sb, "\tpsk=");
			sb_append_quoted_escaped(sb, sl->passphrase,
						 sl->passphrase_len);
			sb_appendf(sb, "\n");
		}
		break;
	default:
		return false;
	}

	if (priority > 0)
		sb_appendf(sb, "\tpriority=%d\n", priority);
	sb_appendf(sb, "}\n\n");
	return true;
}

int l3ds_wifi_format_wpa_conf(const L3dsWifiImport *imp,
			      L3dsWifiSlotSelection selection,
			      const L3dsWifiManual *manual,
			      const char *country,
			      char *out, size_t out_cap)
{
	if (!out || out_cap < 128)
		return -1;

	StrBuf sb = { .buf = out, .cap = out_cap, .len = 0, .overflow = false };
	sb_appendf(&sb, "# Generated automatically by Linux 3DS launcher.\n");
	sb_appendf(&sb, "# WARNING: Contains WiFi credentials - never share this file.\n");
	sb_appendf(&sb, "ctrl_interface=/run/wpa_supplicant\n");
	if (country && isalpha((unsigned char)country[0]) &&
	    isalpha((unsigned char)country[1]) && country[2] == '\0') {
		sb_appendf(&sb, "country=%c%c\n",
			   toupper((unsigned char)country[0]),
			   toupper((unsigned char)country[1]));
	}
	sb_appendf(&sb, "\n");

	int count = 0;
	if (selection == L3DS_SLOT_SEL_MANUAL) {
		if (manual && manual->ssid[0] != '\0') {
			L3dsWifiSlot tmp;
			memset(&tmp, 0, sizeof(tmp));
			tmp.valid = true;
			tmp.crc_ok = true;
			tmp.slot_index = 0;
			tmp.ssid_len = (uint8_t)strnlen(manual->ssid, 32);
			memcpy(tmp.ssid, manual->ssid, tmp.ssid_len);
			tmp.security = manual->security;
			tmp.passphrase_len = (uint8_t)strnlen(manual->passphrase, 64);
			memcpy(tmp.passphrase, manual->passphrase, tmp.passphrase_len);
			tmp.passphrase[tmp.passphrase_len] = '\0';
			/* Precompute 32-byte PSK for 8..63-char WPA passphrases */
			if (tmp.security >= L3DS_SEC_WPA_TKIP &&
			    tmp.passphrase_len >= 8 && tmp.passphrase_len <= 63) {
				l3ds_pbkdf2_sha1((const uint8_t *)tmp.passphrase,
						 tmp.passphrase_len,
						 tmp.ssid, tmp.ssid_len,
						 4096, tmp.psk, 32);
				tmp.has_psk = true;
				tmp.psk_verified = true;
			}
			if (append_slot_network(&sb, &tmp, 10))
				count++;
			l3ds_memzero(&tmp, sizeof(tmp));
		}
	} else if (imp) {
		if (selection == L3DS_SLOT_SEL_ALL) {
			for (int i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
				if (append_slot_network(&sb, &imp->slots[i],
							L3DS_WIFI_SLOT_COUNT - i))
					count++;
			}
		} else {
			int idx = (int)selection - 1;
			if (idx >= 0 && idx < L3DS_WIFI_SLOT_COUNT) {
				if (append_slot_network(&sb, &imp->slots[idx], 10))
					count++;
			}
		}
	}

	if (sb.overflow) {
		l3ds_memzero(out, out_cap);
		return -1;
	}
	return count;
}

void l3ds_format_ipv4(const uint8_t ip[4], char out[16])
{
	snprintf(out, 16, "%u.%u.%u.%u",
		 (unsigned)ip[0], (unsigned)ip[1],
		 (unsigned)ip[2], (unsigned)ip[3]);
}

const L3dsWifiSlot *l3ds_wifi_primary_slot(const L3dsWifiImport *imp,
					   L3dsWifiSlotSelection selection)
{
	if (!imp || selection == L3DS_SLOT_SEL_MANUAL)
		return NULL;
	if (selection >= L3DS_SLOT_SEL_SLOT1 && selection <= L3DS_SLOT_SEL_SLOT3) {
		const L3dsWifiSlot *s = &imp->slots[(int)selection - 1];
		return s->valid ? s : NULL;
	}
	for (int i = 0; i < L3DS_WIFI_SLOT_COUNT; i++) {
		if (imp->slots[i].valid && !imp->slots[i].ssid_only)
			return &imp->slots[i];
	}
	return NULL;
}

int l3ds_wifi_format_net_profiles(const L3dsWifiImport *imp,
				  L3dsWifiSlotSelection selection,
				  bool apply_static_ip,
				  bool apply_proxy,
				  char *out, size_t out_cap)
{
	if (!out || out_cap < 128)
		return -1;
	StrBuf sb = { .buf = out, .cap = out_cap, .len = 0, .overflow = false };
	sb_appendf(&sb, "# Per-SSID IP/DNS/MTU/proxy profiles from 3DS settings.\n");
	sb_appendf(&sb, "# Format: ssid|dhcp|ip|mask|gw|auto_dns|dns1|dns2|mtu|proxy_url\n");

	if (imp && selection != L3DS_SLOT_SEL_MANUAL) {
		int start = (selection == L3DS_SLOT_SEL_ALL) ? 0 : ((int)selection - 1);
		int end = (selection == L3DS_SLOT_SEL_ALL) ? L3DS_WIFI_SLOT_COUNT : (start + 1);
		for (int i = start; i < end && i < L3DS_WIFI_SLOT_COUNT; i++) {
			const L3dsWifiSlot *s = &imp->slots[i];
			if (!s->valid || s->ssid_only)
				continue;
			/* Skip SSIDs with '|' so delimiter stays unambiguous */
			if (memchr(s->ssid, '|', s->ssid_len) != NULL)
				continue;
			bool dhcp = !apply_static_ip || s->use_dhcp;
			bool autodns = !apply_static_ip || s->auto_dns;
			char ip[16], mask[16], gw[16], d1[16], d2[16];
			l3ds_format_ipv4(s->ip, ip);
			l3ds_format_ipv4(s->netmask, mask);
			l3ds_format_ipv4(s->gateway, gw);
			l3ds_format_ipv4(s->dns1, d1);
			l3ds_format_ipv4(s->dns2, d2);

			sb_appendf(&sb, "%s|%d|%s|%s|%s|%d|%s|%s|%u|",
				   s->ssid_display,
				   dhcp ? 1 : 0, ip, mask, gw,
				   autodns ? 1 : 0, d1, d2,
				   (unsigned)s->mtu);
			if (apply_proxy && s->use_proxy && s->proxy_host[0] != '\0') {
				if (s->proxy_auth && s->proxy_user[0] != '\0') {
					sb_appendf(&sb, "http://%s:%s@%s:%u",
						   s->proxy_user, s->proxy_pass,
						   s->proxy_host, (unsigned)s->proxy_port);
				} else {
					sb_appendf(&sb, "http://%s:%u",
						   s->proxy_host, (unsigned)s->proxy_port);
				}
			}
			sb_appendf(&sb, "\n");
		}
	}

	if (sb.overflow) {
		l3ds_memzero(out, out_cap);
		return -1;
	}
	return 0;
}

static bool match_key_ci(const char *s, const char *key, size_t *klen)
{
	size_t n = strlen(key);
	if (strncasecmp(s, key, n) == 0 && s[n] == '=') {
		*klen = n + 1;
		return true;
	}
	return false;
}

void l3ds_redact_secrets(const char *in, char *out, size_t out_cap)
{
	if (!out || out_cap == 0)
		return;
	if (!in) {
		out[0] = '\0';
		return;
	}

	static const char *const secret_keys[] = {
		"ROOT_PASSWORD",
		"passphrase",
		"password",
		"proxy_pass",
		"wep_key0",
		"wep_key1",
		"wep_key2",
		"wep_key3",
		"psk",
		"pmk",
		"ptk",
		"gtk",
	};

	size_t o = 0;
	const char *p = in;
	while (*p && o + 1 < out_cap) {
		/* Redact credentials inside http://user:pass@host or https://... */
		if (strncasecmp(p, "http://", 7) == 0 ||
		    strncasecmp(p, "https://", 8) == 0) {
			size_t slen = (p[4] == 's' || p[4] == 'S') ? 8 : 7;
			const char *auth = p + slen;
			const char *at = strpbrk(auth, "@/ \t\r\n");
			if (at && *at == '@') {
				const char *colon = memchr(auth, ':', (size_t)(at - auth));
				if (colon) {
					size_t pre = (size_t)((colon + 1) - p);
					if (o + pre + 11 < out_cap) {
						memcpy(out + o, p, pre);
						o += pre;
						memcpy(out + o, "<redacted>", 10);
						o += 10;
						p = at;
						continue;
					}
				}
			}
		}

		/* Only match key= at start of line or after delimiter */
		bool boundary = (p == in) ||
				(!isalnum((unsigned char)p[-1]) && p[-1] != '_');
		bool hit = false;
		if (boundary) {
			for (size_t k = 0; k < sizeof(secret_keys) / sizeof(secret_keys[0]); k++) {
				size_t klen = 0;
				if (match_key_ci(p, secret_keys[k], &klen)) {
					size_t copy = klen;
					if (o + copy >= out_cap)
						copy = out_cap - 1 - o;
					memcpy(out + o, p, copy);
					o += copy;
					p += klen;
					const char *tag = "<redacted>";
					size_t tlen = strlen(tag);
					if (o + tlen < out_cap) {
						memcpy(out + o, tag, tlen);
						o += tlen;
					}
					/* Skip the secret value (quoted or unquoted to whitespace/newline) */
					if (*p == '"' || *p == '\'') {
						char q = *p++;
						while (*p && *p != q && *p != '\n' && *p != '\r') {
							if (*p == '\\' && p[1])
								p++;
							p++;
						}
						if (*p == q)
							p++;
					} else {
						while (*p && *p != ' ' && *p != '\t' &&
						       *p != '\n' && *p != '\r' && *p != ';')
							p++;
					}
					hit = true;
					break;
				}
			}
		}
		if (!hit)
			out[o++] = *p++;
	}
	out[o] = '\0';
}

void l3ds_wifi_import_clear(L3dsWifiImport *imp)
{
	if (imp)
		l3ds_memzero(imp, sizeof(*imp));
}

void l3ds_wifi_manual_clear(L3dsWifiManual *m)
{
	if (m)
		l3ds_memzero(m, sizeof(*m));
}
