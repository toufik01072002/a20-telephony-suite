#ifndef TELEPHONY_H
#define TELEPHONY_H

#include <pthread.h>
#include <samsung-ipc.h>

#define SOCK_PATH       "/run/telephony.sock"
#define STATE_PATH      "/run/telephony_state.json"
#define SMS_LOG_PATH    "/var/lib/telephony/sms_history.json"
#define MIXER_XML_PATH  "/etc/telephony/mixer_paths.xml"

struct telephony_state {
    struct ipc_client *fmt_client;
    struct ipc_client *rfs_client;
    pthread_mutex_t lock;

    int airplane_mode;
    int data_enabled;
    int speaker_on;
    int muted;
    int signal_bars;
    int act;                /* 2G / 3G / LTE */
    char operator_name[64];
    char call_state[32];    /* IDLE, DIALING, INCOMING, ACTIVE */
    char remote_number[64];
};

extern struct telephony_state g_state;

void save_state_json(void);

/* Audio HAL basé directement sur mixer_paths.xml d'Android */
int audio_hal_init(const char *xml_path);
void audio_hal_apply_path(const char *path_name);
void audio_hal_set_voice_call(int active, int speaker);
void audio_hal_set_mute(int mute);

/* Module SMS PDU */
int sms_send_text(struct ipc_client *client, const char *number, const char *text);
void sms_handle_incoming(struct ipc_client *client, const void *data, size_t size);

#endif
