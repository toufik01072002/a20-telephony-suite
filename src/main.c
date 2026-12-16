#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "telephony.h"

static volatile sig_atomic_t g_running = 1;
static int g_srv_fd = -1;
static unsigned char g_mseq = 0;

static unsigned char next_mseq(void) {
    g_mseq++;
    if (g_mseq == 0 || g_mseq == 0xff) g_mseq = 1;
    return g_mseq;
}

struct telephony_state g_state = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .operator_name = "Recherche...",
    .call_state = "IDLE",
    .remote_number = ""
};

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
    if (g_srv_fd >= 0) {
        close(g_srv_fd);
        g_srv_fd = -1;
    }
}

void save_state_json(void) {
    pthread_mutex_lock(&g_state.lock);
    FILE *f = fopen(STATE_PATH ".tmp", "w");
    if (f) {
        fprintf(f,
            "{\"airplane\":%d,\"data_enabled\":%d,\"speaker\":%d,\"muted\":%d,"
            "\"signal\":%d,\"act\":%d,\"operator\":\"%s\",\"call_state\":\"%s\","
            "\"number\":\"%s\"}\n",
            g_state.airplane_mode, g_state.data_enabled, g_state.speaker_on,
            g_state.muted, g_state.signal_bars, g_state.act,
            g_state.operator_name, g_state.call_state, g_state.remote_number);
        fclose(f);
        rename(STATE_PATH ".tmp", STATE_PATH);
        chmod(STATE_PATH, 0666);
    }
    pthread_mutex_unlock(&g_state.lock);
}

static void log_cb(void *data, const char *msg) {
    (void)data;
    fprintf(stderr, "[samsung-ipc] %s\n", msg);
}

static void sync_modem_voice_audio(int active, int speaker) {
    struct ipc_snd_spkr_volume_ctrl_data vol;
    memset(&vol, 0, sizeof(vol));
    vol.type = speaker ? IPC_SND_VOLUME_TYPE_SPEAKER : IPC_SND_VOLUME_TYPE_VOICE;
    vol.volume = 5;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SND_SPKR_VOLUME_CTRL, IPC_TYPE_SET, &vol, sizeof(vol));

    struct ipc_snd_mic_mute_ctrl_data mute;
    memset(&mute, 0, sizeof(mute));
    mute.mute = active ? 0 : 1;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SND_MIC_MUTE_CTRL, IPC_TYPE_SET, &mute, sizeof(mute));

    struct ipc_snd_audio_path_ctrl_data path;
    memset(&path, 0, sizeof(path));
    path.path = speaker ? IPC_SND_AUDIO_PATH_SPEAKER : IPC_SND_AUDIO_PATH_HANDSET;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SND_AUDIO_PATH_CTRL, IPC_TYPE_SET, &path, sizeof(path));

    struct ipc_snd_clock_ctrl_data clk;
    memset(&clk, 0, sizeof(clk));
    clk.sync = active ? 1 : 0;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SND_CLOCK_CTRL, IPC_TYPE_EXEC, &clk, sizeof(clk));
}

static void handle_rx_message(struct ipc_message *resp) {
    int start_audio = 0, stop_audio = 0, speaker = 0, query_call_list = 0;

    fprintf(stderr, "[rx] cmd=0x%04x type=0x%02x aseq=0x%02x size=%zu",
            resp->command, resp->type, resp->aseq, resp->size);
    if (resp->data && resp->size > 0 && resp->command != IPC_DISP_RSSI_INFO) {
        size_t dump = resp->size > 24 ? 24 : resp->size;
        fprintf(stderr, " hex=");
        for (size_t i = 0; i < dump; i++)
            fprintf(stderr, "%02x", ((unsigned char *)resp->data)[i]);
    }
    fprintf(stderr, "\n");

    pthread_mutex_lock(&g_state.lock);
    switch (resp->command) {
        case IPC_DISP_ICON_INFO:
            if (resp->size >= sizeof(struct ipc_disp_icon_info_response_data))
                g_state.signal_bars = ((struct ipc_disp_icon_info_response_data *)resp->data)->rssi;
            break;

        case IPC_NET_SERVING_NETWORK:
            if (resp->size >= sizeof(struct ipc_net_serving_network_data)) {
                struct ipc_net_serving_network_data *d = resp->data;
                if (strncmp(d->plmn, "60302", 5) == 0)
                    snprintf(g_state.operator_name, sizeof(g_state.operator_name), "Djezzy");
                else
                    snprintf(g_state.operator_name, sizeof(g_state.operator_name), "%.6s", d->plmn);
            }
            break;

        case IPC_NET_REGIST:
            if (resp->size >= sizeof(struct ipc_net_regist_response_data))
                g_state.act = ((struct ipc_net_regist_response_data *)resp->data)->act;
            break;

        case IPC_CALL_INCOMING:
            fprintf(stderr, "[call] IPC_CALL_INCOMING recu!\n");
            snprintf(g_state.call_state, sizeof(g_state.call_state), "INCOMING");
            if (g_state.remote_number[0] == '\0')
                snprintf(g_state.remote_number, sizeof(g_state.remote_number), "Appel entrant");
            query_call_list = 1;
            break;

        case IPC_CALL_LIST: {
            unsigned int count = ipc_call_list_response_count_extract(resp->data, resp->size);
            fprintf(stderr, "[call] IPC_CALL_LIST count=%u\n", count);
            for (unsigned int i = 0; i < count; i++) {
                struct ipc_call_list_entry *entry = ipc_call_list_response_entry_extract(resp->data, resp->size, i);
                char *num = ipc_call_list_response_entry_number_extract(resp->data, resp->size, i);
                if (entry) {
                    fprintf(stderr, "[call] entry[%u] idx=%u dir=0x%02x status=0x%02x num=%s\n",
                            i, entry->idx, entry->direction, entry->status, num ? num : "");
                    if (num && num[0] != '\0')
                        snprintf(g_state.remote_number, sizeof(g_state.remote_number), "%s", num);
                    if (entry->direction == IPC_CALL_DIRECTION_MT &&
                        (entry->status == IPC_CALL_STATUS_WAITING || entry->status == IPC_CALL_STATUS_ALERTING)) {
                        snprintf(g_state.call_state, sizeof(g_state.call_state), "INCOMING");
                    }
                }
                if (num) free(num);
            }
            break;
        }

        case IPC_CALL_STATUS:
            if (resp->size >= sizeof(struct ipc_call_status_data)) {
                struct ipc_call_status_data *d = resp->data;
                fprintf(stderr, "[call] status=0x%02x reason=0x%02x state_actuel=%s\n",
                        d->status, d->reason, g_state.call_state);
                if (d->status == IPC_CALL_STATUS_CONNECTED) {
                    snprintf(g_state.call_state, sizeof(g_state.call_state), "ACTIVE");
                    start_audio = 1;
                    speaker = g_state.speaker_on;
                } else if (d->status == IPC_CALL_STATUS_RELEASED) {
                    snprintf(g_state.call_state, sizeof(g_state.call_state), "IDLE");
                    g_state.remote_number[0] = '\0';
                    stop_audio = 1;
                } else if (d->status == IPC_CALL_STATUS_WAITING ||
                           (strcmp(g_state.call_state, "IDLE") == 0 &&
                            (d->status == IPC_CALL_STATUS_DIALING || d->status == IPC_CALL_STATUS_ALERTING))) {
                    snprintf(g_state.call_state, sizeof(g_state.call_state), "INCOMING");
                    if (g_state.remote_number[0] == '\0')
                        snprintf(g_state.remote_number, sizeof(g_state.remote_number), "Appel entrant");
                    query_call_list = 1;
                }
            }
            break;

        case IPC_SMS_SEND_MSG:
            if (resp->size >= sizeof(struct ipc_sms_send_msg_response_data)) {
                struct ipc_sms_send_msg_response_data *s = resp->data;
                fprintf(stderr, "[sms] send_resp type=0x%02x ack=0x%04x id=%u\n",
                        s->type, s->ack, s->id);
            }
            break;

        case IPC_SMS_INCOMING_MSG:
            sms_handle_incoming(g_state.fmt_client, resp->data, resp->size);
            break;

        case IPC_GPRS_IP_CONFIGURATION:
            if (resp->size >= sizeof(struct ipc_gprs_ip_configuration_data)) {
                struct ipc_gprs_ip_configuration_data *ip = resp->data;
                char cmd[256];
                snprintf(cmd, sizeof(cmd),
                    "ip link set rmnet0 up && ip addr flush dev rmnet0 && "
                    "ip addr add %u.%u.%u.%u/32 dev rmnet0 && ip route add default dev rmnet0 && "
                    "printf 'nameserver %u.%u.%u.%u\\nnameserver %u.%u.%u.%u\\n' > /etc/resolv.conf",
                    ip->ip[0], ip->ip[1], ip->ip[2], ip->ip[3],
                    ip->dns1[0], ip->dns1[1], ip->dns1[2], ip->dns1[3],
                    ip->dns2[0], ip->dns2[1], ip->dns2[2], ip->dns2[3]);
                system(cmd);
            }
            break;

        default:
            break;
    }
    pthread_mutex_unlock(&g_state.lock);

    if (query_call_list) {
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_CALL_LIST, IPC_TYPE_GET, NULL, 0);
    }

    if (start_audio) {
        sync_modem_voice_audio(1, speaker);
        audio_hal_set_voice_call(1, speaker);
    } else if (stop_audio) {
        audio_hal_set_voice_call(0, 0);
        sync_modem_voice_audio(0, 0);
    }
    save_state_json();
}

static void handle_rfs_message(struct ipc_message *resp) {
    if (resp->command == IPC_RFS_NV_READ_ITEM &&
        resp->size >= sizeof(struct ipc_rfs_nv_read_item_request_data)) {
        struct ipc_rfs_nv_read_item_request_data *req = resp->data;
        struct ipc_rfs_nv_read_item_response_header hdr;
        memset(&hdr, 0, sizeof(hdr));
        void *nv_data = ipc_nv_data_read(g_state.rfs_client, req->length, req->offset);
        if (!nv_data) {
            hdr.confirm = 0;
            ipc_client_send(g_state.rfs_client, resp->aseq, IPC_RFS_NV_READ_ITEM, IPC_TYPE_NOTI, &hdr, sizeof(hdr));
            return;
        }
        hdr.confirm = 1;
        hdr.offset = req->offset;
        hdr.length = req->length;
        size_t sz = ipc_rfs_nv_data_item_size_setup(&hdr, nv_data, req->length);
        void *buf = ipc_rfs_nv_read_item_setup(&hdr, nv_data, req->length);
        if (buf && sz > 0) {
            ipc_client_send(g_state.rfs_client, resp->aseq, IPC_RFS_NV_READ_ITEM, IPC_TYPE_NOTI, buf, sz);
            free(buf);
        }
        free(nv_data);
    } else if (resp->command == IPC_RFS_NV_WRITE_ITEM &&
               resp->size >= sizeof(struct ipc_rfs_nv_write_item_request_header)) {
        struct ipc_rfs_nv_write_item_request_header *req = resp->data;
        struct ipc_rfs_nv_write_item_response_data ack;
        memset(&ack, 0, sizeof(ack));
        void *nv_data = ipc_rfs_nv_write_item_extract(resp->data, resp->size);
        if (nv_data && ipc_nv_data_write(g_state.rfs_client, nv_data, req->length, req->offset) == 0) {
            ack.confirm = 1;
            ack.offset = req->offset;
            ack.length = req->length;
        }
        ipc_client_send(g_state.rfs_client, resp->aseq, IPC_RFS_NV_WRITE_ITEM, IPC_TYPE_NOTI, &ack, sizeof(ack));
    }
}

static void *fmt_rx_loop(void *arg) {
    (void)arg;
    struct ipc_message resp;
    while (g_running) {
        if (ipc_client_poll(g_state.fmt_client, NULL, NULL) < 0) {
            usleep(50000);
            continue;
        }
        memset(&resp, 0, sizeof(resp));
        if (ipc_client_recv(g_state.fmt_client, &resp) == 0) {
            handle_rx_message(&resp);
            if (resp.data) free(resp.data);
        } else {
            usleep(20000);
        }
    }
    return NULL;
}

static void *rfs_rx_loop(void *arg) {
    (void)arg;
    struct ipc_message resp;
    while (g_running) {
        if (ipc_client_poll(g_state.rfs_client, NULL, NULL) < 0) {
            usleep(100000);
            continue;
        }
        memset(&resp, 0, sizeof(resp));
        if (ipc_client_recv(g_state.rfs_client, &resp) == 0) {
            handle_rfs_message(&resp);
            if (resp.data) free(resp.data);
        } else {
            usleep(50000);
        }
    }
    return NULL;
}

static void dial_number(const char *num) {
    struct ipc_call_outgoing_data req;
    memset(&req, 0, sizeof(req));
    if (ipc_call_outgoing_setup(&req, IPC_CALL_TYPE_VOICE,
                                IPC_CALL_IDENTITY_DEFAULT,
                                (num[0] == '+') ? IPC_CALL_PREFIX_INTL : IPC_CALL_PREFIX_NONE,
                                num) < 0) {
        fprintf(stderr, "Numero invalide ou impossible a encoder\n");
        return;
    }

    pthread_mutex_lock(&g_state.lock);
    snprintf(g_state.call_state, sizeof(g_state.call_state), "DIALING");
    snprintf(g_state.remote_number, sizeof(g_state.remote_number), "%s", num);
    pthread_mutex_unlock(&g_state.lock);

    audio_hal_set_voice_call(1, g_state.speaker_on);
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_CALL_OUTGOING, IPC_TYPE_EXEC, &req, sizeof(req));
    sync_modem_voice_audio(1, g_state.speaker_on);
}

static void toggle_data(int enable) {
    if (enable) {
        struct ipc_gprs_define_pdp_context_data pdp;
        memset(&pdp, 0, sizeof(pdp));
        pdp.enable = 1;
        pdp.cid = 1;
        pdp.magic = 0x02;
        strncpy((char *)pdp.apn, "djezzy.internet", sizeof(pdp.apn) - 1);
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_GPRS_DEFINE_PDP_CONTEXT, IPC_TYPE_SET, &pdp, sizeof(pdp));
        usleep(150000);
    }

    struct ipc_gprs_pdp_context_request_set_data r;
    memset(&r, 0, sizeof(r));
    r.enable = enable ? 1 : 0;
    r.cid = 1;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_GPRS_PDP_CONTEXT, IPC_TYPE_SET, &r, sizeof(r));

    if (!enable) system("ip link set rmnet0 down 2>/dev/null");
    g_state.data_enabled = enable ? 1 : 0;
}

static void process_cli_cmd(char *cmd) {
    cmd[strcspn(cmd, "\r\n")] = '\0';

    if (strncmp(cmd, "DIAL ", 5) == 0) {
        dial_number(cmd + 5);
    } else if (strncmp(cmd, "ANSWER", 6) == 0) {
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_CALL_ANSWER, IPC_TYPE_EXEC, NULL, 0);
        sync_modem_voice_audio(1, g_state.speaker_on);
        audio_hal_set_voice_call(1, g_state.speaker_on);
    } else if (strncmp(cmd, "HANGUP", 6) == 0) {
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_CALL_RELEASE, IPC_TYPE_EXEC, NULL, 0);
        audio_hal_set_voice_call(0, 0);
        sync_modem_voice_audio(0, 0);
        pthread_mutex_lock(&g_state.lock);
        snprintf(g_state.call_state, sizeof(g_state.call_state), "IDLE");
        g_state.remote_number[0] = '\0';
        pthread_mutex_unlock(&g_state.lock);
    } else if (strncmp(cmd, "SPEAKER ", 8) == 0) {
        int spk = atoi(cmd + 8);
        g_state.speaker_on = spk ? 1 : 0;
        if (strcmp(g_state.call_state, "ACTIVE") == 0 || strcmp(g_state.call_state, "DIALING") == 0) {
            sync_modem_voice_audio(1, g_state.speaker_on);
            audio_hal_set_voice_call(1, g_state.speaker_on);
        }
    } else if (strncmp(cmd, "MUTE ", 5) == 0) {
        int m = atoi(cmd + 5);
        g_state.muted = m ? 1 : 0;
        struct ipc_snd_mic_mute_ctrl_data val = { .mute = m ? 1 : 0 };
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SND_MIC_MUTE_CTRL, IPC_TYPE_SET, &val, sizeof(val));
        audio_hal_set_mute(g_state.muted);
    } else if (strncmp(cmd, "SMS ", 4) == 0) {
        char *sp = strchr(cmd + 4, ' ');
        if (sp) {
            *sp = '\0';
            sms_send_text(g_state.fmt_client, cmd + 4, sp + 1);
        }
    } else if (strncmp(cmd, "DATA ", 5) == 0) {
        toggle_data(atoi(cmd + 5));
    } else if (strncmp(cmd, "AIRPLANE ", 9) == 0) {
        int ap = atoi(cmd + 9);
        struct ipc_pwr_phone_state_request_data m = {
            .state = ap ? IPC_PWR_PHONE_STATE_REQUEST_LPM : IPC_PWR_PHONE_STATE_REQUEST_NORMAL
        };
        ipc_client_send(g_state.fmt_client, next_mseq(), IPC_PWR_PHONE_STATE, IPC_TYPE_EXEC, &m, sizeof(m));
        g_state.airplane_mode = ap ? 1 : 0;
    }
    save_state_json();
}

int main(void) {
    mkdir("/run", 0755);
    mkdir("/var/log", 0755);
    freopen("/var/log/a20-telephony.log", "a", stderr);
    setvbuf(stderr, NULL, _IONBF, 0);

    fprintf(stderr, "=== Demarrage a20-telephony-daemon ===\n");

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    audio_hal_init(MIXER_XML_PATH);

    g_state.fmt_client = ipc_client_create(IPC_CLIENT_TYPE_FMT);
    if (!g_state.fmt_client) {
        fprintf(stderr, "Erreur: ipc_client_create(FMT) a echoue\n");
        return 1;
    }
    ipc_client_log_callback_register(g_state.fmt_client, log_cb, NULL);
    if (ipc_client_data_create(g_state.fmt_client) < 0 || ipc_client_open(g_state.fmt_client) < 0) {
        fprintf(stderr, "Erreur: ouverture FMT a echoue\n");
        return 1;
    }

    g_state.rfs_client = ipc_client_create(IPC_CLIENT_TYPE_RFS);
    if (g_state.rfs_client) {
        ipc_client_log_callback_register(g_state.rfs_client, log_cb, NULL);
        if (ipc_client_data_create(g_state.rfs_client) == 0 &&
            ipc_client_open(g_state.rfs_client) == 0) {
            pthread_t rfs_tid;
            pthread_create(&rfs_tid, NULL, rfs_rx_loop, NULL);
            pthread_detach(rfs_tid);
        }
    }

    pthread_t fmt_tid;
    pthread_create(&fmt_tid, NULL, fmt_rx_loop, NULL);
    pthread_detach(fmt_tid);

    struct ipc_pwr_phone_state_request_data normal = {
        .state = IPC_PWR_PHONE_STATE_REQUEST_NORMAL
    };
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_PWR_PHONE_STATE, IPC_TYPE_EXEC, &normal, sizeof(normal));

    /* Activer le domaine CS+PS avec la structure complete libsamsung-ipc */
    struct ipc_net_service_domain_config_data dom;
    memset(&dom, 0, sizeof(dom));
    dom.domain = IPC_NET_SERVICE_DOMAIN_CS_PS;
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_NET_SERVICE_DOMAIN_CONFIG, IPC_TYPE_SET, &dom, sizeof(dom));

    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_SMS_DEVICE_READY, IPC_TYPE_SET, NULL, 0);
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_CALL_LIST, IPC_TYPE_GET, NULL, 0);
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_NET_SERVING_NETWORK, IPC_TYPE_GET, NULL, 0);
    ipc_client_send(g_state.fmt_client, next_mseq(), IPC_NET_REGIST, IPC_TYPE_GET, NULL, 0);

    if (system("ip -4 addr show rmnet0 2>/dev/null | grep -q 'inet '") == 0)
        g_state.data_enabled = 1;
    save_state_json();

    unlink(SOCK_PATH);
    g_srv_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);
    bind(g_srv_fd, (struct sockaddr *)&addr, sizeof(addr));
    chmod(SOCK_PATH, 0666);
    listen(g_srv_fd, 8);

    while (g_running) {
        int cli = accept(g_srv_fd, NULL, NULL);
        if (cli >= 0) {
            char buf[512] = {0};
            ssize_t n = read(cli, buf, sizeof(buf) - 1);
            if (n > 0) process_cli_cmd(buf);
            close(cli);
        }
    }

    audio_hal_set_voice_call(0, 0);
    sync_modem_voice_audio(0, 0);
    unlink(SOCK_PATH);
return 0;
}
