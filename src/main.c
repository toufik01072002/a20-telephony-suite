#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <samsung-ipc.h>

#define SOCK_PATH  "/run/telephony.sock"
#define STATE_PATH "/run/telephony_state.json"

struct modem_state {
    struct ipc_client *client;
    pthread_mutex_t lock;
    int airplane_mode;
    int data_enabled;
    int signal_bars;
    int act;
    char operator_name[64];
    char call_state[32];
};

static struct modem_state g_state = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .operator_name = "Recherche...",
    .call_state = "IDLE"
};

static void save_state_json(void) {
    pthread_mutex_lock(&g_state.lock);
    FILE *f = fopen(STATE_PATH ".tmp", "w");
    if (f) {
        fprintf(f,
            "{\"airplane\":%d,\"data_enabled\":%d,\"signal\":%d,"
            "\"act\":%d,\"operator\":\"%s\",\"call_state\":\"%s\"}\n",
            g_state.airplane_mode, g_state.data_enabled, g_state.signal_bars,
            g_state.act, g_state.operator_name, g_state.call_state);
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

static void handle_rx_message(struct ipc_message *resp) {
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
            snprintf(g_state.call_state, sizeof(g_state.call_state), "INCOMING");
            break;
        case IPC_CALL_STATUS:
            if (resp->size >= sizeof(struct ipc_call_status_data)) {
                struct ipc_call_status_data *d = resp->data;
                if (d->status == IPC_CALL_STATUS_CONNECTED)
                    snprintf(g_state.call_state, sizeof(g_state.call_state), "ACTIVE");
                else if (d->status == IPC_CALL_STATUS_RELEASED)
                    snprintf(g_state.call_state, sizeof(g_state.call_state), "IDLE");
            }
            break;
        default:
            break;
    }
    pthread_mutex_unlock(&g_state.lock);
    save_state_json();
}

static void *rx_loop(void *arg) {
    (void)arg;
    struct ipc_message resp;
    while (1) {
        memset(&resp, 0, sizeof(resp));
        if (ipc_client_recv(g_state.client, &resp) == 0) {
            handle_rx_message(&resp);
            if (resp.data) free(resp.data);
        } else {
            usleep(50000);
        }
    }
    return NULL;
}

static void process_cli_cmd(const char *cmd) {
    if (strncmp(cmd, "AIRPLANE 1", 10) == 0) {
        struct ipc_pwr_phone_state_request_data m = { .state = IPC_PWR_PHONE_STATE_REQUEST_LPM };
        ipc_client_send(g_state.client, 0, IPC_PWR_PHONE_STATE, IPC_TYPE_EXEC, &m, sizeof(m));
        g_state.airplane_mode = 1;
    } else if (strncmp(cmd, "AIRPLANE 0", 10) == 0) {
        struct ipc_pwr_phone_state_request_data m = { .state = IPC_PWR_PHONE_STATE_REQUEST_NORMAL };
        ipc_client_send(g_state.client, 0, IPC_PWR_PHONE_STATE, IPC_TYPE_EXEC, &m, sizeof(m));
        g_state.airplane_mode = 0;
    } else if (strncmp(cmd, "DATA 1", 6) == 0) {
        struct ipc_gprs_pdp_context_request_set_data r = { .enable = 1, .cid = 1 };
        ipc_client_send(g_state.client, 0, IPC_GPRS_PDP_CONTEXT, IPC_TYPE_SET, &r, sizeof(r));
        g_state.data_enabled = 1;
    } else if (strncmp(cmd, "DATA 0", 6) == 0) {
        struct ipc_gprs_pdp_context_request_set_data r = { .enable = 0, .cid = 1 };
        ipc_client_send(g_state.client, 0, IPC_GPRS_PDP_CONTEXT, IPC_TYPE_SET, &r, sizeof(r));
        g_state.data_enabled = 0;
    } else if (strncmp(cmd, "ANSWER", 6) == 0) {
        ipc_client_send(g_state.client, 0, IPC_CALL_ANSWER, IPC_TYPE_EXEC, NULL, 0);
    } else if (strncmp(cmd, "HANGUP", 6) == 0) {
        ipc_client_send(g_state.client, 0, IPC_CALL_RELEASE, IPC_TYPE_EXEC, NULL, 0);
    }
    save_state_json();
}

int main(void) {
    mkdir("/run", 0755);
    g_state.client = ipc_client_create(IPC_CLIENT_TYPE_FMT);
    if (!g_state.client) return 1;
    ipc_client_log_callback_register(g_state.client, log_cb, NULL);
    if (ipc_client_open(g_state.client) < 0) return 1;

    pthread_t tid;
    pthread_create(&tid, NULL, rx_loop, NULL);
    save_state_json();

    unlink(SOCK_PATH);
    int srv = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    strncpy(addr.sun_path, SOCK_PATH, sizeof(addr.sun_path) - 1);
    bind(srv, (struct sockaddr *)&addr, sizeof(addr));
    chmod(SOCK_PATH, 0666);
    listen(srv, 5);

    while (1) {
        int c = accept(srv, NULL, NULL);
        if (c >= 0) {
            char buf[256] = {0};
            if (read(c, buf, sizeof(buf) - 1) > 0) process_cli_cmd(buf);
            close(c);
        }
    }
    return 0;
}
