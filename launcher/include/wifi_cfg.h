/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef L3DS_WIFI_CFG_H
#define L3DS_WIFI_CFG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define L3DS_WIFI_SLOT_COUNT 3
#define L3DS_CFG_WIFI_BLOCK_BASE 0x00080000u
#define L3DS_CFG_WIFI_BLOCK_SIZE 0xC00u
#define L3DS_CFG_WIFI_CRC_LEN 0x410u

/* AP crypto key types (3dbrew Nintendo Zone / Config Savegame). */
typedef enum {
	L3DS_SEC_OPEN = 0,
	L3DS_SEC_WEP_64 = 1,
	L3DS_SEC_WEP_128 = 2,
	L3DS_SEC_WEP_152 = 3,
	L3DS_SEC_WPA_TKIP = 4,
	L3DS_SEC_WPA2_TKIP = 5,
	L3DS_SEC_WPA_AES = 6,
	L3DS_SEC_WPA2_AES = 7,
} L3dsWifiSecType;

typedef enum {
	L3DS_WIFI_SRC_NONE = 0,
	L3DS_WIFI_SRC_CFG,
	L3DS_WIFI_SRC_ACI_SSID_ONLY,
	L3DS_WIFI_SRC_SD_TEST_CFG,
} L3dsWifiSource;

typedef enum {
	L3DS_SLOT_SEL_ALL = 0,   /* All valid Horizon slots, priority 3/2/1 */
	L3DS_SLOT_SEL_SLOT1 = 1,
	L3DS_SLOT_SEL_SLOT2 = 2,
	L3DS_SLOT_SEL_SLOT3 = 3,
	L3DS_SLOT_SEL_MANUAL = 4,
} L3dsWifiSlotSelection;

typedef struct {
	bool valid;
	bool from_wps;           /* Parsed from second network struct at 0xAC */
	bool crc_ok;             /* True if CRC-16 at 0x02 matches bytes 0x04..0x413 */
	bool ssid_only;          /* True if only SSID was available (ac:i fallback) */
	uint8_t slot_index;      /* 0, 1, or 2 */
	uint8_t ssid[32];
	uint8_t ssid_len;
	char ssid_display[36];   /* Printable/sanitized SSID for UI/logs */
	uint8_t security;        /* L3dsWifiSecType */
	char passphrase[65];     /* Plaintext passphrase/WEP key (NEVER LOG!) */
	uint8_t passphrase_len;
	uint8_t psk[32];         /* Raw PBKDF2-HMAC-SHA1 key (NEVER LOG!) */
	bool has_psk;
	bool psk_verified;       /* True if PBKDF2(passphrase, ssid) == psk */

	/* IP / DNS settings */
	bool use_dhcp;
	bool auto_dns;
	uint8_t ip[4];
	uint8_t gateway[4];
	uint8_t netmask[4];
	uint8_t dns1[4];
	uint8_t dns2[4];

	/* Proxy settings */
	bool use_proxy;
	bool proxy_auth;
	uint16_t proxy_port;
	char proxy_host[49];
	char proxy_user[33];
	char proxy_pass[33];     /* NEVER LOG! */

	uint16_t mtu;            /* 576..1500, default 1400 */
} L3dsWifiSlot;

typedef struct {
	L3dsWifiSlot slots[L3DS_WIFI_SLOT_COUNT];
	int valid_count;
	L3dsWifiSource source;
	uint32_t last_result;
	char status_msg[128];
} L3dsWifiImport;

typedef struct {
	char ssid[33];
	char passphrase[65];     /* NEVER LOG! */
	uint8_t security;        /* L3dsWifiSecType */
} L3dsWifiManual;

const char *l3ds_wifi_sec_name(uint8_t sec);

/* Parse one 0xC00-byte 3DS CFG WiFi slot block (0x00080000..0x00080002).
 * Returns 0 on valid configured slot, 1 if slot is empty/unset, -1 on error. */
int l3ds_wifi_parse_cfg_slot(const uint8_t *block, size_t block_len,
			     uint8_t slot_index, L3dsWifiSlot *out);

/* Build a valid 0xC00-byte CFG WiFi slot block (used by host tests & fixtures). */
int l3ds_wifi_encode_cfg_slot(const L3dsWifiSlot *slot,
			      uint8_t block[L3DS_CFG_WIFI_BLOCK_SIZE]);

/* Read Horizon's saved WiFi slots strictly READ-ONLY (CFG -> ac:i -> optional
 * SD test fixture cfg_slot{0,1,2}.bin when CFG has no valid slots). */
int l3ds_wifi_read_console(L3dsWifiImport *out, const char *sd_linux_dir);

/* Read console country code (2-letter ASCII, e.g. "GB") read-only via CFGU.
 * Returns true if a valid two-letter code was found. */
bool l3ds_wifi_read_country(char out_cc[4]);

/* Generate wpa_supplicant.conf text into caller buffer.
 * Returns number of networks written (>=0), or -1 on error / truncation. */
int l3ds_wifi_format_wpa_conf(const L3dsWifiImport *imp,
			      L3dsWifiSlotSelection selection,
			      const L3dsWifiManual *manual,
			      const char *country,
			      char *out, size_t out_cap);

/* Format /linux/net_profiles.conf (static IP, DNS, MTU, proxy per SSID).
 * NEVER logged. Returns 0 on success, -1 on error. */
int l3ds_wifi_format_net_profiles(const L3dsWifiImport *imp,
				  L3dsWifiSlotSelection selection,
				  bool apply_static_ip,
				  bool apply_proxy,
				  char *out, size_t out_cap);

/* Format IPv4 helper ("a.b.c.d"). */
void l3ds_format_ipv4(const uint8_t ip[4], char out[16]);

/* Pick the primary selected slot (for static IP / proxy preview), or NULL. */
const L3dsWifiSlot *l3ds_wifi_primary_slot(const L3dsWifiImport *imp,
					   L3dsWifiSlotSelection selection);

/* Redact sensitive credentials (psk=, wep_key, password=, ROOT_PASSWORD=,
 * proxy user:pass@) from a single log/display line. */
void l3ds_redact_secrets(const char *in, char *out, size_t out_cap);

/* Clear all sensitive key material from structs. */
void l3ds_wifi_import_clear(L3dsWifiImport *imp);
void l3ds_wifi_manual_clear(L3dsWifiManual *m);

#endif
