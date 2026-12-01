// DMR text messages (src/services/dmr_data.c, dmr_sms.c) against captured radios:
//   gcc -I../../src/services -o sms_test sms_test.c ../../src/services/dmr_data.c ../../src/services/dmr_sms.c \
//       ../../src/services/dmr_l2.c ../../src/services/crc.c && ./sms_test
// - a TYT MD-380 receiving a TMS message from 3147092 to 99 (md380tools applet/src/dmr.c dmr_sms_arrive_hook())
// - an AnyTone M-SMS "MOTO TEST" datagram (dmrgo v2/internal/appcapture TMS)
// - TMS PDUs of dmrgo's and ok-dmrlib's tests; AnyTone H-SMS "HYT TEST" (dmrgo appcapture)
// - UTF-16BE texts made by hand: an ETSI IP text (TS 102 361-3) and defined data of DD format 0x14
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "dmr_l2.h"
#include "dmr_data.h"
#include "dmr_sms.h"

static int failures;

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static int unhex(const char *h, uint8_t *out)
{
    int n = 0;
    while (h[0] && h[1]) {
        if (h[0] == ' ') {
            h++;
            continue;
        }
        unsigned v;
        sscanf(h, "%2x", &v);
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

static void dump(const char *what, const uint8_t *d, int n)
{
    printf("  %s:", what);
    for (int i = 0; i < n; i++) {
        printf(" %02x", d[i]);
    }
    printf("\n");
}

// the user data of a built packet: its blocks less the pad and the CRC-32 (checked); -1, with a FAIL naming the
// message, when it was not built or has no header, no block, or fewer octets than its pad and CRC-32
static int packet_data(bool built, const char *what, const dmr_data_tx_t *tx, uint8_t head[12], uint8_t out[512])
{
    char line[160];
    snprintf(line, sizeof(line), "%s built", what);
    check(built, line);
    int h = -1, n = 0;
    for (int i = 0; built && (i < tx->count); i++) {
        if (tx->burst[i].type == DMR_DATA_HEADER) {
            h = i;
        }
    }
    int blocks = tx->count - h - 1;
    if ((h < 0) || (blocks < 1) || ((blocks * 12) > 512)) {
        printf("FAIL  %s: no header and blocks to read (%d bursts, header at %d)\n", what, built ? tx->count : 0, h);
        failures++;
        return -1;
    }
    dmr_crc_ccitt_make(tx->burst[h].payload, 0xCCCC, head);
    for (int i = h + 1; i < tx->count; i++) {
        memcpy(&out[n], tx->burst[i].payload, 12);
        n += 12;
    }
    uint32_t c = out[n - 4] | (out[n - 3] << 8) | (out[n - 2] << 16) | ((uint32_t)out[n - 1] << 24);
    int pad = ((head[0] & 0x0F) == DMR_DPF_DEFINED) ? head[9] / 8 : (((head[0] & 0x10) ? 16 : 0) | (head[1] & 0x0F));
    if ((n - 4 - pad) < 0) {
        printf("FAIL  %s: %d octets of blocks, fewer than its pad %d and CRC-32\n", what, n, pad);
        failures++;
        return -1;
    }
    snprintf(line, sizeof(line), "%s: the CRC-32 of the blocks", what);
    check(dmr_crc32(out, n - 4) == c, line);
    return n - 4 - pad;
}

int main(void)
{
    uint8_t want[512], got[512], head[12];
    dmr_data_tx_t tx = {0};
    dmr_sms_rx_t rx;
    dmr_data_rx_t p;
    int n, wn;

    // 1. the MD-380's message, built
    dmr_ip_identification(3);
    n = packet_data(dmr_sms_build(&tx, DMR_SMS_MOTOROLA, 3147092, 99, false, "This is a test from kk4vcz!", 18, true),
                    "MD-380 message", &tx, head, got);
    check(tx.count == 2 + 1 + 8, "2 preambles, a header, 8 blocks");
    if ((n >= 0) && (tx.count == 2 + 1 + 8)) {
        wn = unhex("02 40 00 00 63 30 05 54 88 00 83 0c", want);
        check(memcmp(head, want, (size_t)wn) == 0, "the U_HEAD and its CRC 83 0C");
        dump("header", head, 12);
        wn = unhex("45 00 00 5c 00 03 00 00 40 11 5c a8 0c 30 05 54 0c 00 00 63 0f a7 0f a7 00 48 d1 dc 00 3e e0 00 "
                   "92 04 0d 00 0a 00 54 00 68 00 69 00 73 00 20 00 69 00 73 00 20 00 61 00 20 00 74 00 65 00 73 00 "
                   "74 00 20 00 66 00 72 00 6f 00 6d 00 20 00 6b 00 6b 00 34 00 76 00 63 00 7a 00 21 00 9e 21 5a 5c",
                   want);
        uint8_t all[8 * 12];
        for (int i = 0; i < 8; i++) {
            memcpy(&all[i * 12], tx.burst[3 + i].payload, 12);
        }
        int same = (wn == (int)sizeof(all)) && (memcmp(all, want, sizeof(all)) == 0);
        check(same, "the 8 blocks as the MD-380 received them (IP, UDP, TMS, CRC-32 9E 21 5A 5C)");
        if (!same) {
            dump("got ", all, (int)sizeof(all));
            dump("want", want, wn);
        }
        // ... and read back
        p = (dmr_data_rx_t){.dpf = head[0] & 0x0F, .sap = head[1] >> 4, .data = got, .length = n};
        memcpy(p.head, head, 12);
        check(dmr_sms_decode(&p, &rx) && !rx.ack && rx.ack_requested && (rx.seq == 18) &&
              !strcmp(rx.text, "This is a test from kk4vcz!"), "MD-380 message read");
        printf("  text \"%s\" seq %d\n", rx.text, rx.seq);
    }

    // 2. AnyTone M-SMS datagram read
    n = unhex("4500003a000d00004011a5260c2dedcf0c2dcf560fa70fa7002633b0001ca00081040d000a004d004f0054004f0020005400"
              "4500530054000000", got);
    p = (dmr_data_rx_t){.dpf = DMR_DPF_UNCONFIRMED, .sap = DMR_SAP_IP, .data = got, .length = n};
    check(dmr_sms_decode(&p, &rx) && !rx.ack_requested && (rx.seq == 1) && !strcmp(rx.text, "MOTO TEST"),
          "AnyTone M-SMS read");
    printf("  text \"%s\" seq %d\n", rx.text, rx.seq);

    // 3. TMS PDUs: dmrgo's "\r\nHello" seq 5 with ack; the acks of 5 and 53; each after a 28 octet IP and UDP header
    dmr_ip_identification(0);
    n = packet_data(dmr_sms_build(&tx, DMR_SMS_MOTOROLA, 1, 2, false, "Hello", 5, true), "Hello", &tx, head, got);
    wn = unhex("0012e00085040d000a00480065006c006c006f00", want);
    check((n == 28 + wn) && !memcmp(&got[28], want, (size_t)wn), "TMS PDU as dmrgo's");
    n = packet_data(dmr_sms_build_ack(&tx, 2, 1, 5), "ack 5", &tx, head, got);
    wn = unhex("00039f0005", want);
    check((n == 28 + wn) && !memcmp(&got[28], want, (size_t)wn), "TMS ack 5: 00 03 9F 00 05");
    if (n >= 0) {
        p = (dmr_data_rx_t){.dpf = DMR_DPF_UNCONFIRMED, .sap = DMR_SAP_IP, .data = got, .length = n};
        check(dmr_sms_decode(&p, &rx) && rx.ack && (rx.seq == 5), "ack 5 read");
    }
    n = packet_data(dmr_sms_build_ack(&tx, 2, 1, 53), "ack 53", &tx, head, got);
    wn = unhex("00049f009520", want);
    check((n == 28 + wn) && !memcmp(&got[28], want, (size_t)wn), "TMS ack 53: 00 04 9F 00 95 20 (ok-dmrlib)");

    // 4. H-SMS: AnyTone's capture read; ours built and read back
    n = unhex("4500 4800590054002000540045005300540000 00", got);
    p = (dmr_data_rx_t){.dpf = DMR_DPF_DEFINED, .sap = DMR_SAP_SHORT_DATA, .data = got, .length = n};
    p.head[8] = (uint8_t)(0x01 << 2 | 1);
    check(dmr_sms_decode(&p, &rx) && (rx.format == DMR_SMS_HYTERA) && !strcmp(rx.text, "HYT TEST"),
          "AnyTone H-SMS read");
    n = packet_data(dmr_sms_build(&tx, DMR_SMS_HYTERA, 3027527, 3027528, false, "\xe4\xbd\xa0\xe5\xa5\xbd 73", 0,
                                  false), "H-SMS", &tx, head, got);
    if (n >= 0) {
        p = (dmr_data_rx_t){.dpf = head[0] & 0x0F, .sap = head[1] >> 4, .data = got, .length = n};
        memcpy(p.head, head, 12);
        check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "\xe4\xbd\xa0\xe5\xa5\xbd 73"), "H-SMS 你好 73 back");
        dump("H-SMS header", head, 12);
    }

    // 5. "DMR" (AnyTone DMR standard) built and read back; an ETSI big endian text read
    n = packet_data(dmr_sms_build(&tx, DMR_SMS_DMR, 1, 9, true, "TG msg", 0, false), "DMR standard to TG 9", &tx,
                    head, got);
    if (n >= 24) {
        check((got[8] == 1) && (got[16] == 0xE1) && (got[22] == 0x13) && (got[23] == 0x98), "TTL 1, 225.x, port 5016");
        p = (dmr_data_rx_t){.dpf = head[0] & 0x0F, .sap = head[1] >> 4, .data = got, .length = n};
        check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "TG msg"), "DMR standard read back");
    } else {
        check(0, "DMR standard to TG 9: 24 octets of IP and UDP header at least");
    }
    // an ETSI IP text (TS 102 361-3, UDP 5016, UTF-16BE without CR LF) from 12.0.0.1 to 225.0.0.9, made by hand with
    // its IPv4 header checksum; and a defined data short data text of DD format 0x14 (UTF-16BE)
    n = unhex("45 00 00 26 00 00 00 00 01 11 cc bd 0c 00 00 01 e1 00 00 09 13 98 13 98 00 12 00 00 "
              "00 48 00 69 00 20 4f 60 59 7d", got);
    p = (dmr_data_rx_t){.dpf = DMR_DPF_UNCONFIRMED, .sap = DMR_SAP_IP, .data = got, .length = n};
    check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "Hi \xe4\xbd\xa0\xe5\xa5\xbd"), "ETSI UTF-16BE IP text read");
    printf("  text \"%s\"\n", rx.text);
    n = unhex("00 48 00 69 00 20 4f 60 59 7d", got);
    p = (dmr_data_rx_t){.dpf = DMR_DPF_DEFINED, .sap = DMR_SAP_SHORT_DATA, .data = got, .length = n};
    p.head[8] = (uint8_t)(0x14 << 2);
    check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "Hi \xe4\xbd\xa0\xe5\xa5\xbd"), "DD 0x14 UTF-16BE text read");

    // 6. the longest message: 140 characters in 34 bursts or fewer
    char longest[600] = "";
    for (int i = 0; i < 140; i++) {
        strcat(longest, "\xe4\xb8\xad"); // 中
    }
    n = packet_data(dmr_sms_build(&tx, DMR_SMS_MOTOROLA, 1, 2, false, longest, 0, true), "140 characters (TMS)", &tx,
                    head, got);
    check(tx.count <= DMR_DATA_TX_MAX, "140 characters fit (TMS)");
    printf("  %d bursts\n", tx.count);
    if (n >= 0) {
        p = (dmr_data_rx_t){.dpf = head[0] & 0x0F, .sap = head[1] >> 4, .data = got, .length = n};
        check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, longest), "140 characters read back whole");
    }
    strcat(longest, "x");
    check(!dmr_sms_build(&tx, DMR_SMS_MOTOROLA, 1, 2, false, longest, 0, true), "141 refused");
    check(dmr_sms_units("a\xe4\xb8\xad\xf0\x9f\x98\x80") == 4, "UTF-16 units: a 中 😀 = 4");

    // 7. va3bpf/OpenDMR#219: a UTF-8 text (DD 0x12) read up to its length: one block, 8 octets of data ending in
    // the lead octet C3, then their CRC-32 B9 BB DB CA, whose B9 must not complete it; with a length of 9, a
    // character ending there is whole
    unhex("61 62 63 64 65 20 23 c3 b9 bb db ca", got);
    p = (dmr_data_rx_t){.dpf = DMR_DPF_DEFINED, .sap = DMR_SAP_SHORT_DATA, .data = got, .length = 8};
    p.head[8] = (uint8_t)(0x12 << 2);
    check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "abcde #\xc3\x83"), "UTF-8 cut short: the lead octet as Latin-1");
    printf("  text \"%s\"\n", rx.text);
    p.length = 9;
    check(dmr_sms_decode(&p, &rx) && !strcmp(rx.text, "abcde #\xc3\xb9"), "UTF-8 character ending at the length");
    printf("  text \"%s\"\n", rx.text);

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures != 0;
}
