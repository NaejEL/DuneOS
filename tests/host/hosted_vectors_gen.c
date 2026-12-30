/*
 * Writes hosted_vectors.h: messages packed by Espressif's own esp_hosted_rpc.pb-c.c and protobuf-c, the
 * referee of hosted_rpc.c. Run by hand, once, with the sources of esp_hosted 2.11.7 (not in this
 * repository); every name and address in it is made up:
 *   S=<esp_hosted>/common; gcc -w -I$S/proto -I$S/protobuf-c hosted_vectors_gen.c \
 *       $S/proto/esp_hosted_rpc.pb-c.c $S/protobuf-c/protobuf-c/protobuf-c.c -o gen && ./gen > hosted_vectors.h
 */
#include "esp_hosted_rpc.pb-c.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ProtobufCBinaryData bin(const void *p, size_t n) { return (ProtobufCBinaryData){ .data = (uint8_t *)p, .len = n }; }
static ProtobufCBinaryData text(const char *s)          { return bin(s, strlen(s) + 1); }

static void emit(const char *name, Rpc *m)
{
    static uint8_t buf[4096];
    size_t n = rpc__pack(m, buf);
    printf("static const uint8_t %s[] = {", name);
    for (size_t i = 0; i < n; i++) printf("%s0x%02x,", i % 16 ? " " : "\n    ", buf[i]);
    printf("\n};\n\n");
}

#define REQ(name, number, field, TYPE, init, ...) do {                             \
        Rpc m = RPC__INIT; TYPE b = init; m.msg_id = number; m.uid = 7;                          \
        m.payload_case = (Rpc__PayloadCase)number; m.field = &b; __VA_ARGS__; emit(name, &m); } while (0)
#define RESP(name, number, field, TYPE, init, ...) do {                            \
        Rpc m = RPC__INIT; TYPE b = init; m.msg_type = RPC_TYPE__Resp; m.msg_id = number; m.uid = 7; \
        m.payload_case = (Rpc__PayloadCase)number; m.field = &b; __VA_ARGS__; emit(name, &m); } while (0)
#define EVENT(name, number, field, TYPE, init, ...) do {                           \
        Rpc m = RPC__INIT; TYPE b = init; m.msg_type = RPC_TYPE__Event; m.msg_id = number; \
        m.payload_case = (Rpc__PayloadCase)number; m.field = &b; __VA_ARGS__; emit(name, &m); } while (0)

/* Espressif's host leaves msg_type out, and the body of a request that has no argument: read in a capture of its
 * dialogue with a C6 on 2.3.2. */
static const uint8_t k_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, k_mac2[6] = { 0x02, 0, 0, 0, 0, 1 };

static void requests(void)
{
    REQ("req_get_mac", 257, req_get_mac_address, RpcReqGetMacAddress, RPC__REQ__GET_MAC_ADDRESS__INIT);
    REQ("req_get_mac_ap", 257, req_get_mac_address, RpcReqGetMacAddress, RPC__REQ__GET_MAC_ADDRESS__INIT, b.mode = 1);
    REQ("req_set_mode", 260, req_set_wifi_mode, RpcReqSetMode, RPC__REQ__SET_MODE__INIT, b.mode = 3);
    REQ("req_power_save", 270, req_wifi_set_ps, RpcReqSetPs, RPC__REQ__SET_PS__INIT, b.type = 1);
    { Rpc m = RPC__INIT; m.msg_id = 280; m.uid = 7; emit("req_start", &m); }
    { Rpc m = RPC__INIT; m.msg_id = 282; m.uid = 7; emit("req_connect", &m); }
    REQ("req_records", 289, req_wifi_scan_get_ap_records, RpcReqWifiScanGetApRecords,
        RPC__REQ__WIFI_SCAN_GET_AP_RECORDS__INIT, b.number = 20);
    REQ("req_storage", 313, req_wifi_set_storage, RpcReqWifiSetStorage, RPC__REQ__WIFI_SET_STORAGE__INIT, b.storage = 1);
    REQ("req_version", 350, req_get_coprocessor_fwversion, RpcReqGetCoprocessorFwVersion,
        RPC__REQ__GET_COPROCESSOR_FW_VERSION__INIT);

    static uint8_t image[300];
    for (size_t i = 0; i < sizeof image; i++) image[i] = (uint8_t)(i * 7);
    REQ("req_update_write", 273, req_ota_write, RpcReqOTAWrite, RPC__REQ__OTAWRITE__INIT, b.ota_data = bin(image, sizeof image));

    /* ESP-IDF 6.1.1's WIFI_INIT_CONFIG_DEFAULT() on a P4 with a C6, as rpc_req.c copies it */
    WifiInitConfig ic = WIFI_INIT_CONFIG__INIT;
    ic.static_rx_buf_num = 4;    ic.dynamic_rx_buf_num = 8;  ic.tx_buf_type = 1;     ic.dynamic_tx_buf_num = 8;
    ic.rx_mgmt_buf_num = 5;      ic.nvs_enable = 0;          ic.beacon_max_len = 752; ic.mgmt_sbuf_num = 8;
    ic.feature_caps = 0x9a1;     ic.sta_disconnected_pm = 1; ic.espnow_max_encrypt_num = 7;
    ic.tx_hetb_queue_num = 3;    ic.magic = 0x1f2f3f4f;
    REQ("req_init", 278, req_wifi_init, RpcReqWifiInit, RPC__REQ__WIFI_INIT__INIT, b.cfg = &ic);

    WifiConfig        cfg = WIFI_CONFIG__INIT;
    WifiStaConfig     sta = WIFI_STA_CONFIG__INIT;
    WifiScanThreshold th  = WIFI_SCAN_THRESHOLD__INIT;
    WifiPmfConfig     pmf = WIFI_PMF_CONFIG__INIT;
    cfg.u_case = WIFI_CONFIG__U_STA; cfg.sta = &sta; sta.threshold = &th; sta.pmf_cfg = &pmf;
    sta.ssid = text("duneos-test"); sta.password = text("made-up passphrase 1"); th.authmode = 3;
    REQ("req_station", 284, req_wifi_set_config, RpcReqWifiSetConfig, RPC__REQ__WIFI_SET_CONFIG__INIT, b.cfg = &cfg);
    sta.password = text(""); th.authmode = 0; sta.ssid = text("a name of thirty-two characters!");
    REQ("req_station_open", 284, req_wifi_set_config, RpcReqWifiSetConfig, RPC__REQ__WIFI_SET_CONFIG__INIT, b.cfg = &cfg);

    WifiConfig    acfg = WIFI_CONFIG__INIT;
    WifiApConfig  ap = WIFI_AP_CONFIG__INIT;
    WifiPmfConfig apmf = WIFI_PMF_CONFIG__INIT;
    acfg.u_case = WIFI_CONFIG__U_AP; acfg.ap = &ap; ap.pmf_cfg = &apmf;
    ap.ssid = text("duneos-ap"); ap.password = text("made-up passphrase 2"); ap.ssid_len = 9; ap.channel = 6;
    ap.authmode = 3; ap.max_connection = 4; ap.pairwise_cipher = 4; apmf.capable = 1;
    REQ("req_ap", 284, req_wifi_set_config, RpcReqWifiSetConfig, RPC__REQ__WIFI_SET_CONFIG__INIT, b.iface = 1, b.cfg = &acfg);

    WifiScanConfig        sc = WIFI_SCAN_CONFIG__INIT;
    WifiScanTime          st = WIFI_SCAN_TIME__INIT;
    WifiActiveScanTime    ac = WIFI_ACTIVE_SCAN_TIME__INIT;
    WifiScanChannelBitmap ch = WIFI_SCAN_CHANNEL_BITMAP__INIT;
    sc.scan_time = &st; st.active = &ac; sc.channel_bitmap = &ch; sc.show_hidden = 1; sc.scan_type = 1;
    REQ("req_scan", 286, req_wifi_scan_start, RpcReqWifiScanStart, RPC__REQ__WIFI_SCAN_START__INIT, b.block = 1);
    REQ("req_survey", 286, req_wifi_scan_start, RpcReqWifiScanStart, RPC__REQ__WIFI_SCAN_START__INIT,
        b.config = &sc, b.block = 1, b.config_set = 1);
}

/* As the firmware fills a record: the country and the 802.11ax part always there. */
static void record(WifiApRecord *r, WifiCountry *cc, WifiHeApInfo *he, const uint8_t *mac, const char *ssid, int ch,
                   int rssi, int auth)
{
    *r  = (WifiApRecord)WIFI_AP_RECORD__INIT;
    *cc = (WifiCountry)WIFI_COUNTRY__INIT;
    *he = (WifiHeApInfo)WIFI_HE_AP_INFO__INIT;
    r->bssid = bin(mac, 6); r->ssid = text(ssid); r->primary = ch; r->rssi = rssi; r->authmode = auth;
    r->pairwise_cipher = 4; r->group_cipher = 4; r->bitmask = 0x17; r->country = cc; r->he_ap = he; r->bandwidth = 1;
    cc->cc = bin("FR", 3); cc->schan = 1; cc->nchan = 13; he->bitmask = 5;
}

static void replies(void)
{
    RESP("resp_ok", 536, resp_wifi_start, RpcRespWifiStart, RPC__RESP__WIFI_START__INIT);
    RESP("resp_not_connected", 550, resp_wifi_sta_get_ap_info, RpcRespWifiStaGetApInfo,
         RPC__RESP__WIFI_STA_GET_AP_INFO__INIT, b.resp = 0x300f);
    RESP("resp_failed", 536, resp_wifi_start, RpcRespWifiStart, RPC__RESP__WIFI_START__INIT, b.resp = -1);
    RESP("resp_mac", 513, resp_get_mac_address, RpcRespGetMacAddress, RPC__RESP__GET_MAC_ADDRESS__INIT, b.mac = bin(k_mac, 6));
    RESP("resp_channel", 558, resp_wifi_get_channel, RpcRespWifiGetChannel, RPC__RESP__WIFI_GET_CHANNEL__INIT, b.primary = 11);
    RESP("resp_count", 544, resp_wifi_scan_get_ap_num, RpcRespWifiScanGetApNum, RPC__RESP__WIFI_SCAN_GET_AP_NUM__INIT, b.number = 3);
    RESP("resp_version", 606, resp_get_coprocessor_fwversion, RpcRespGetCoprocessorFwVersion,
         RPC__RESP__GET_COPROCESSOR_FW_VERSION__INIT, b.major1 = 2, b.minor1 = 3, b.patch1 = 2);
    { Rpc m = RPC__INIT; m.msg_type = RPC_TYPE__Resp; m.msg_id = 512; m.uid = 7; emit("resp_unknown", &m); }

    WifiApRecord r[3], *pr[3] = { &r[0], &r[1], &r[2] };
    WifiCountry  cc[3];
    WifiHeApInfo he[3];
    record(&r[0], &cc[0], &he[0], k_mac, "duneos-test", 6, -41, 3);
    record(&r[1], &cc[1], &he[1], k_mac2, "", 11, -88, 0);
    record(&r[2], &cc[2], &he[2], k_mac2, "a name of thirty-two characters!", 13, -60, 7);
    RESP("resp_records", 545, resp_wifi_scan_get_ap_records, RpcRespWifiScanGetApRecords,
         RPC__RESP__WIFI_SCAN_GET_AP_RECORDS__INIT, b.number = 3, b.n_ap_records = 3, b.ap_records = pr);
    RESP("resp_station_ap", 550, resp_wifi_sta_get_ap_info, RpcRespWifiStaGetApInfo,
         RPC__RESP__WIFI_STA_GET_AP_INFO__INIT, b.ap_record = &r[0]);

    WifiStaInfo si[4], *ps[4];
    WifiStaList list = WIFI_STA_LIST__INIT;
    static uint8_t zero[6];
    for (int i = 0; i < 4; i++) {
        si[i] = (WifiStaInfo)WIFI_STA_INFO__INIT;
        si[i].mac = bin(i == 0 ? k_mac : i == 1 ? k_mac2 : zero, 6); si[i].rssi = -50 - i; ps[i] = &si[i];
    }
    list.n_sta = 4; list.sta = ps; list.num = 2;
    RESP("resp_stations", 567, resp_wifi_ap_get_sta_list, RpcRespWifiApGetStaList, RPC__RESP__WIFI_AP_GET_STA_LIST__INIT, b.sta_list = &list);
}

static void events(void)
{
    WifiEventStaScanDone sd = WIFI_EVENT_STA_SCAN_DONE__INIT;
    sd.status = 1; sd.number = 4; sd.scan_id = 129;
    EVENT("event_scan_broken_off", 774, event_sta_scan_done, RpcEventStaScanDone, RPC__EVENT__STA_SCAN_DONE__INIT, b.scan_done = &sd);
    WifiEventStaConnected c = WIFI_EVENT_STA_CONNECTED__INIT;
    c.ssid = text("duneos-test"); c.ssid_len = 11; c.bssid = bin(k_mac, 6); c.channel = 6; c.authmode = 3; c.aid = 2;
    EVENT("event_connected", 775, event_sta_connected, RpcEventStaConnected, RPC__EVENT__STA_CONNECTED__INIT, b.sta_connected = &c);
    WifiEventStaDisconnected d = WIFI_EVENT_STA_DISCONNECTED__INIT;
    d.ssid = text("duneos-test"); d.ssid_len = 11; d.bssid = bin(k_mac, 6); d.reason = 201; d.rssi = -128;
    EVENT("event_disconnected", 776, event_sta_disconnected, RpcEventStaDisconnected, RPC__EVENT__STA_DISCONNECTED__INIT, b.sta_disconnected = &d);
    EVENT("event_wifi", 773, event_wifi_event_no_args, RpcEventWifiEventNoArgs, RPC__EVENT__WIFI_EVENT_NO_ARGS__INIT, b.event_id = 2);
    EVENT("event_joined", 771, event_ap_sta_connected, RpcEventAPStaConnected, RPC__EVENT__AP__STA_CONNECTED__INIT, b.mac = bin(k_mac, 6), b.aid = 1);
    EVENT("event_left", 772, event_ap_sta_disconnected, RpcEventAPStaDisconnected, RPC__EVENT__AP__STA_DISCONNECTED__INIT, b.mac = bin(k_mac2, 6), b.aid = 1, b.reason = 8);
}

int main(void)
{
    printf("#pragma once\n/* Written by hosted_vectors_gen.c from Espressif's own encoder. Do not edit. */\n#include <stdint.h>\n\n");
    requests();
    replies();
    events();
    return 0;
}
