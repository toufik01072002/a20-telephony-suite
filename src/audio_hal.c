#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <alsa/asoundlib.h>
#include <alsa/pcm.h>
#include "telephony.h"

static pthread_t g_pcm_thread;
static volatile int g_voice_pcm_running = 0;

static void alsa_set_ctl(const char *name, const char *val_str) {
    snd_ctl_t *ctl = NULL;
    snd_ctl_elem_id_t *id;
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *val;

    if (snd_ctl_open(&ctl, "hw:0", 0) < 0) return;

    snd_ctl_elem_id_alloca(&id);
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&val);

    snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id, name);
    snd_ctl_elem_info_set_id(info, id);

    if (snd_ctl_elem_info(ctl, info) < 0) {
        snd_ctl_close(ctl);
        return;
    }

    snd_ctl_elem_value_set_id(val, id);
    snd_ctl_elem_type_t type = snd_ctl_elem_info_get_type(info);
    unsigned int count = snd_ctl_elem_info_get_count(info);

    if (type == SND_CTL_ELEM_TYPE_BOOLEAN || type == SND_CTL_ELEM_TYPE_INTEGER) {
        long v = strtol(val_str, NULL, 10);
        for (unsigned int i = 0; i < count; i++)
            snd_ctl_elem_value_set_integer(val, i, v);
    } else if (type == SND_CTL_ELEM_TYPE_ENUMERATED) {
        unsigned int items = snd_ctl_elem_info_get_items(info);
        for (unsigned int item = 0; item < items; item++) {
            snd_ctl_elem_info_set_item(info, item);
            if (snd_ctl_elem_info(ctl, info) == 0) {
                if (strcmp(snd_ctl_elem_info_get_item_name(info), val_str) == 0) {
                    for (unsigned int i = 0; i < count; i++)
                        snd_ctl_elem_value_set_enumerated(val, i, item);
                    break;
                }
            }
        }
    }

    snd_ctl_elem_write(ctl, val);
    snd_ctl_close(ctl);
}

void audio_hal_apply_path(const char *path_name) {
    fprintf(stderr, "[audio_hal] Chemin demande: %s\n", path_name);
}

int audio_hal_init(const char *xml_path) {
    (void)xml_path;
    fprintf(stderr, "[audio_hal] Initialisation matrice Calliope A205W (hw:0)\n");
    return 0;
}

static snd_pcm_t *open_cap_pcm(const char *dev) {
    snd_pcm_t *pcm = NULL;
    int err = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
    if (err < 0) {
        fprintf(stderr, "[audio_hal] snd_pcm_open(%s) echoue: %s\n", dev, snd_strerror(err));
        return NULL;
    }
    if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE,
                           SND_PCM_ACCESS_RW_INTERLEAVED, 2, 16000, 1, 80000) < 0) {
        fprintf(stderr, "[audio_hal] snd_pcm_set_params(%s) echoue\n", dev);
        snd_pcm_close(pcm);
        return NULL;
    }
    snd_pcm_prepare(pcm);
    snd_pcm_start(pcm);
    return pcm;
}

/* Maintient les widgets DAPM Calliope actifs via hw:0,10 et hw:0,11 (identique a voice-audio.sh) */
static void *voice_pcm_keepalive(void *arg) {
    (void)arg;
    snd_pcm_t *pcm10 = open_cap_pcm("hw:0,10");
    snd_pcm_t *pcm11 = open_cap_pcm("hw:0,11");
    short buf[640 * 2];

    while (g_voice_pcm_running) {
        if (pcm10) {
            snd_pcm_sframes_t r = snd_pcm_readi(pcm10, buf, 640);
            if (r < 0 && r != -EAGAIN) {
                snd_pcm_recover(pcm10, (int)r, 1);
                snd_pcm_start(pcm10);
            }
        }
        if (pcm11) {
            snd_pcm_sframes_t r = snd_pcm_readi(pcm11, buf, 640);
            if (r < 0 && r != -EAGAIN) {
                snd_pcm_recover(pcm11, (int)r, 1);
                snd_pcm_start(pcm11);
            }
        }
        usleep(15000);
    }

    if (pcm10) {
        snd_pcm_drop(pcm10);
        snd_pcm_close(pcm10);
    }
    if (pcm11) {
        snd_pcm_drop(pcm11);
        snd_pcm_close(pcm11);
    }
    return NULL;
}

void audio_hal_set_voice_call(int active, int speaker) {
    if (g_voice_pcm_running) {
        g_voice_pcm_running = 0;
        pthread_join(g_pcm_thread, NULL);
        usleep(50000);
    }

    if (active) {
        fprintf(stderr, "[audio_hal] Activation voix Calliope (%s)\n", speaker ? "SPEAKER" : "HANDSET");
        system("killall -STOP pipewire wireplumber 2>/dev/null || true");

        /* 1. Matrice DSP Calliope (IN_CALL + ASRC vocal) */
        alsa_set_ctl("ABOX Audio Mode", "IN_CALL");
        alsa_set_ctl("ABOX SPUS ASRC0", "On");
        alsa_set_ctl("ABOX SPUM ASRC2", "On");
        alsa_set_ctl("ABOX ERAP info DSM On", "0");
        alsa_set_ctl("ABOX UAIF SPK0", "SIFS0");
        alsa_set_ctl("ABOX UAIF SPK2", "SIFS2");
        alsa_set_ctl("ABOX UAIF SPK3", "SIFS1");
        alsa_set_ctl("ABOX SPUS OUT7", "SIFS1");
        alsa_set_ctl("ABOX SIFS1", "SPUS OUT7");
        alsa_set_ctl("ABOX NSRC1", "UAIF0");
        alsa_set_ctl("ABOX NSRC3", "UAIF3");

        /* 2. Micros MIC1 + MIC2 */
        alsa_set_ctl("ADCL Mixer MIC1L Switch", "1");
        alsa_set_ctl("ADCR Mixer MIC2R Switch", "1");
        alsa_set_ctl("MIC1 Boost Volume", "2");
        alsa_set_ctl("MIC1 MIC1 On", "1");
        alsa_set_ctl("MIC2 MIC2 On", "1");

        /* 3. Sortie Speaker (SMA1301) vs Handset (COD3035 EP) */
        alsa_set_ctl("AVC Bypass Mode", "1");
        alsa_set_ctl("DAC Gain", "150");
        alsa_set_ctl("DAC Soft Mute", "0");
        alsa_set_ctl("Force AMP Power Down", "0");

        if (speaker) {
            alsa_set_ctl("ABOX Sound Type", "SPEAKER");
            alsa_set_ctl("ABOX ERAP info Bypass On", "1");
            alsa_set_ctl("EP EP On", "0");
            alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "0");
            alsa_set_ctl("Speaker Volume", "119");
        } else {
            alsa_set_ctl("ABOX Sound Type", "VOICE");
            alsa_set_ctl("ABOX ERAP info Bypass On", "0");
            alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "1");
            alsa_set_ctl("Earphone Volume", "10");
            alsa_set_ctl("EP EP On", "1");
        }

        g_voice_pcm_running = 1;
        pthread_create(&g_pcm_thread, NULL, voice_pcm_keepalive, NULL);
    } else {
        fprintf(stderr, "[audio_hal] Restauration audio MEDIA SMA1301\n");
        alsa_set_ctl("ABOX Audio Mode", "NORMAL");
        alsa_set_ctl("MIC1 MIC1 On", "0");
        alsa_set_ctl("MIC2 MIC2 On", "0");
        alsa_set_ctl("ADCL Mixer MIC1L Switch", "0");
        alsa_set_ctl("ADCR Mixer MIC2R Switch", "0");
        alsa_set_ctl("EP EP On", "0");
        alsa_set_ctl("AVC Bypass Mode", "0");
        alsa_set_ctl("DAC Gain", "55");
        alsa_set_ctl("ABOX Sound Type", "DEFAULT");
        alsa_set_ctl("ABOX SPUS ASRC0", "Off");
        alsa_set_ctl("ABOX SPUM ASRC2", "Off");
        alsa_set_ctl("ABOX SPUS OUT0", "SIFS1");
        alsa_set_ctl("ABOX SIFS1", "SPUS OUT0");
        alsa_set_ctl("ABOX UAIF SPK3", "SIFS1");
        alsa_set_ctl("Force AMP Power Down", "0");
        alsa_set_ctl("Speaker Mute Switch(1:muted_0:un)", "0");
        alsa_set_ctl("DAC Soft Mute", "0");
        alsa_set_ctl("Speaker Volume", "119");
        system("killall -CONT pipewire wireplumber 2>/dev/null || true");
    }
}

void audio_hal_set_mute(int mute) {
    alsa_set_ctl("MIC1 MIC1 On", mute ? "0" : "1");
    alsa_set_ctl("MIC2 MIC2 On", mute ? "0" : "1");
}
