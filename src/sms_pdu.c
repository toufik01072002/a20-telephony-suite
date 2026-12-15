#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <sys/stat.h>
#include "telephony.h"

static void append_sms_json(const char *dir, const char *number, const char *text) {
    mkdir("/var/lib/telephony", 0755);
    FILE *f = fopen(SMS_LOG_PATH, "a");
    if (!f) return;
    time_t now = time(NULL);
    char esc[512];
    size_t j = 0;
    for (size_t i = 0; text[i] && j < sizeof(esc) - 2; i++) {
        if (text[i] == '"' || text[i] == '\\') esc[j++] = '\\';
        esc[j++] = (text[i] == '\n') ? ' ' : text[i];
    }
    esc[j] = '\0';
    fprintf(f, "{\"ts\":%ld,\"dir\":\"%s\",\"num\":\"%s\",\"text\":\"%s\"}\n",
            (long)now, dir, number, esc);
    fclose(f);
    chmod(SMS_LOG_PATH, 0666);
}

static int encode_semi_octets(const char *num, unsigned char *out, int *num_digits) {
    char digits[32];
    int n = 0;
    for (int i = 0; num[i] && n < 24; i++) {
        if (isdigit((unsigned char)num[i])) digits[n++] = num[i];
    }
    *num_digits = n;
    int bytes = (n + 1) / 2;
    for (int i = 0; i < bytes; i++) {
        unsigned char d1 = digits[i * 2] - '0';
        unsigned char d2 = (i * 2 + 1 < n) ? (digits[i * 2 + 1] - '0') : 0x0F;
        out[i] = (d2 << 4) | d1;
    }
    return bytes;
}

static int pack_gsm7(const char *txt, unsigned char *out, int *septet_len) {
    int len = (int)strlen(txt);
    if (len > 160) len = 160;
    *septet_len = len;
    int out_idx = 0, bit_offset = 0;
    memset(out, 0, 160);
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)txt[i] & 0x7F;
        out[out_idx] |= (c << bit_offset);
        if (bit_offset > 1) {
            out[out_idx + 1] |= (c >> (8 - bit_offset));
        }
        bit_offset += 7;
        if (bit_offset >= 8) {
            bit_offset -= 8;
            out_idx++;
        }
    }
    return (len * 7 + 7) / 8;
}

static void unpack_gsm7(const unsigned char *in, int septet_len, char *out) {
    int in_idx = 0, bit_offset = 0;
    for (int i = 0; i < septet_len && i < 160; i++) {
        unsigned char c = (in[in_idx] >> bit_offset) & 0x7F;
        if (bit_offset > 1) {
            c |= (in[in_idx + 1] << (8 - bit_offset)) & 0x7F;
        }
        out[i] = (c >= 32 && c < 127) ? (char)c : ' ';
        bit_offset += 7;
        if (bit_offset >= 8) {
            bit_offset -= 8;
            in_idx++;
        }
    }
    out[septet_len < 160 ? septet_len : 160] = '\0';
}

int sms_send_text(struct ipc_client *client, const char *number, const char *text) {
    /* SMSC Djezzy Algerie : +213770000050 */
    const unsigned char djezzy_smsc[] = { 0x91, 0x12, 0x73, 0x07, 0x00, 0x00, 0x05 };

    unsigned char tpdu[200];
    memset(tpdu, 0, sizeof(tpdu));
    int tpos = 0;

    tpdu[tpos++] = 0x11; /* SMS-SUBMIT + VP relative */
    tpdu[tpos++] = 0x00; /* TP-MR */

    int num_digits = 0;
    int num_bytes = encode_semi_octets(number, &tpdu[tpos + 2], &num_digits);
    tpdu[tpos++] = (unsigned char)num_digits;
    tpdu[tpos++] = (number[0] == '+') ? 0x91 : 0x81;
    tpos += num_bytes;

    tpdu[tpos++] = 0x00; /* TP-PID */
    tpdu[tpos++] = 0x00; /* TP-DCS: GSM 7-bit */
    tpdu[tpos++] = 0xAA; /* TP-VP: 4 jours */

    int septets = 0;
    int packed_len = pack_gsm7(text, &tpdu[tpos + 1], &septets);
    tpdu[tpos++] = (unsigned char)septets;
    tpos += packed_len;

    /* Aligné sur libsamsung-ril/sms.c (ligne 121: IPC_SMS_TYPE_OUTGOING + ordre tpdu/smsc) */
    struct ipc_sms_send_msg_request_header hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.type = IPC_SMS_TYPE_OUTGOING;
    hdr.msg_type = IPC_SMS_MSG_TYPE_SINGLE;

    size_t frame_sz = ipc_sms_send_msg_size_setup(&hdr, tpdu, (size_t)tpos, djezzy_smsc, sizeof(djezzy_smsc));
    void *frame = ipc_sms_send_msg_setup(&hdr, tpdu, (size_t)tpos, djezzy_smsc, sizeof(djezzy_smsc));
    if (!frame || frame_sz == 0) {
        fprintf(stderr, "[sms_pdu] Echec construction trame IPC_SMS_SEND_MSG\n");
        return -1;
    }

    append_sms_json("OUT", number, text);
    int rc = ipc_client_send(client, 0, IPC_SMS_SEND_MSG, IPC_TYPE_EXEC, frame, frame_sz);
    free(frame);
    return rc;
}

void sms_handle_incoming(struct ipc_client *client, const void *data, size_t size) {
    if (size <= sizeof(struct ipc_sms_incoming_msg_header)) return;
    const struct ipc_sms_incoming_msg_header *hdr = data;
    const unsigned char *pdu = (const unsigned char *)data + sizeof(*hdr);
    size_t pdu_len = size - sizeof(*hdr);

    size_t pos = 0;
    if (pos >= pdu_len) return;
    unsigned char smsc_len = pdu[pos++];
    pos += smsc_len;
    if (pos + 2 >= pdu_len) return;

    pos++;
    unsigned char oa_digits = pdu[pos++];
    unsigned char oa_type = pdu[pos++];
    int oa_bytes = (oa_digits + 1) / 2;
    if (pos + oa_bytes + 10 >= pdu_len) return;

    char sender[32] = {0};
    int s_idx = 0;
    if ((oa_type & 0x70) == 0x10) sender[s_idx++] = '+';
    for (int i = 0; i < oa_bytes && s_idx < 30; i++) {
        unsigned char b = pdu[pos + i];
        sender[s_idx++] = '0' + (b & 0x0F);
        if (((b >> 4) & 0x0F) != 0x0F && s_idx < 30)
            sender[s_idx++] = '0' + ((b >> 4) & 0x0F);
    }
    pos += oa_bytes;

    pos++;
    unsigned char dcs = pdu[pos++];
    pos += 7;
    if (pos >= pdu_len) return;

    unsigned char udl = pdu[pos++];
    char msg_text[256] = {0};
    if (dcs == 0x08) {
        int chars = udl / 2;
        if (chars > 250) chars = 250;
        for (int i = 0; i < chars && (pos + i * 2 + 1) < pdu_len; i++) {
            unsigned short u = (pdu[pos + i * 2] << 8) | pdu[pos + i * 2 + 1];
            msg_text[i] = (u >= 32 && u < 127) ? (char)u : '?';
        }
    } else {
        unpack_gsm7(&pdu[pos], udl, msg_text);
    }

    append_sms_json("IN", sender, msg_text);

    struct ipc_sms_deliver_report_request_data rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = IPC_SMS_TYPE_STATUS_REPORT;
    rep.id = hdr->id;
    ipc_client_send(client, 0, IPC_SMS_DELIVER_REPORT, IPC_TYPE_EXEC, &rep, sizeof(rep));
}
